//! Parent sign-in and the first-login / reset links an admin hands out (account-data-protection §2–3).

use sqlx::PgPool;
use uuid::Uuid;

use crate::crypto::{self, Key};
use crate::error::{AppError, AppResult};
use crate::session::SessionStore;

pub const MIN_PASSWORD: usize = 10;
const MAX_PASSWORD: usize = 256;

pub fn check_new_password(password: &str) -> AppResult<()> {
    let n = password.chars().count();
    if n < MIN_PASSWORD {
        return Err(AppError::bad("weak_password", format!("use at least {MIN_PASSWORD} characters")));
    }
    if n > MAX_PASSWORD {
        return Err(AppError::bad("long_password", format!("use at most {MAX_PASSWORD} characters")));
    }
    Ok(())
}

fn hash_of(code: &str) -> AppResult<[u8; 32]> {
    crypto::token_hash(code).ok_or(AppError::NotFound)
}

/// `first_login` or `reset`, if the token is live.
pub async fn setup_kind(pool: &PgPool, code: &str) -> AppResult<String> {
    let row: Option<(String,)> =
        sqlx::query_as("SELECT purpose FROM app.setup_tokens WHERE token_hash = $1 AND expires_at > now()")
            .bind(&hash_of(code)?[..])
            .fetch_optional(pool)
            .await?;
    row.map(|r| r.0).ok_or(AppError::NotFound)
}

/// Uses a first-login or reset token to set the parent's password.
///
/// First login makes the household key, unless another parent already holds one (then this parent's names stay
/// locked until a parent shares the key). A reset makes a new key, clears every name of the household and the
/// other parents' copies of the old key, and ends the household's sessions.
// Verifies: DS-SEC-003 (account-data-protection) [FR-MGT-020, FR-MGT-021, FR-MGT-022] (first login makes the key; reset clears names)
pub async fn complete_setup(pool: &PgPool, sessions: &SessionStore, code: &str, password: &str) -> AppResult<()> {
    check_new_password(password)?;
    let mut tx = pool.begin().await?;
    let row: Option<(Uuid, Uuid, String)> = sqlx::query_as(
        "SELECT t.parent_id, p.household_id, t.purpose
           FROM app.setup_tokens t JOIN app.parents p ON p.id = t.parent_id
          WHERE t.token_hash = $1 AND t.expires_at > now()
            FOR UPDATE OF t",
    )
    .bind(&hash_of(code)?[..])
    .fetch_optional(&mut *tx)
    .await?;
    let (parent_id, household_id, purpose) = row.ok_or(AppError::NotFound)?;
    sqlx::query("DELETE FROM app.setup_tokens WHERE parent_id = $1").bind(parent_id).execute(&mut *tx).await?;

    let salt = crypto::random_bytes::<16>();
    let kek = crypto::derive_kek(password, &salt);
    let wrapped = if purpose == "reset" {
        sqlx::query("UPDATE app.account_names SET name_ct = NULL WHERE household_id = $1")
            .bind(household_id)
            .execute(&mut *tx)
            .await?;
        sqlx::query("UPDATE app.parents SET name_ct = NULL, wrapped_hk = NULL WHERE household_id = $1")
            .bind(household_id)
            .execute(&mut *tx)
            .await?;
        Some(crypto::wrap_key(&kek, &crypto::new_key(), &parent_id))
    } else {
        let (others_hold_key,): (bool,) = sqlx::query_as(
            "SELECT EXISTS (SELECT 1 FROM app.parents WHERE household_id = $1 AND id <> $2 AND wrapped_hk IS NOT NULL)",
        )
        .bind(household_id)
        .bind(parent_id)
        .fetch_one(&mut *tx)
        .await?;
        (!others_hold_key).then(|| crypto::wrap_key(&kek, &crypto::new_key(), &parent_id))
    };
    sqlx::query("UPDATE app.parents SET password_hash = $2, kek_salt = $3, wrapped_hk = $4 WHERE id = $1")
        .bind(parent_id)
        .bind(crypto::hash_password(password))
        .bind(&salt[..])
        .bind(wrapped)
        .execute(&mut *tx)
        .await?;
    tx.commit().await?;
    if purpose == "reset" {
        sessions.remove_household(household_id);
    }
    tracing::info!(%household_id, %parent_id, purpose = %purpose, "parent password set");
    Ok(())
}

pub struct SignedIn {
    pub parent_id: Uuid,
    pub household_id: Uuid,
    pub hk: Option<Key>,
}

/// Unknown email and wrong password give the same error after one argon2 check each.
// Verifies: DS-MGT-001 (management-api) [FR-MGT-001, FR-SEC-003] (email + password; uniform failure)
pub async fn sign_in(pool: &PgPool, pepper: &[u8; 32], email: &str, password: &str) -> AppResult<SignedIn> {
    type Row = (Uuid, Uuid, Option<String>, Option<Vec<u8>>, Option<Vec<u8>>);
    let row: Option<Row> = sqlx::query_as(
        "SELECT id, household_id, password_hash, kek_salt, wrapped_hk FROM app.parents WHERE email_lookup = $1",
    )
    .bind(&crypto::email_lookup(pepper, email)[..])
    .fetch_optional(pool)
    .await?;
    let invalid = || AppError::bad("invalid_credentials", "email or password is wrong");
    let Some((parent_id, household_id, Some(hash), Some(salt), wrapped)) = row else {
        crypto::verify_dummy(password);
        return Err(invalid());
    };
    if !crypto::verify_password(&hash, password) {
        return Err(invalid());
    }
    let hk = wrapped.and_then(|w| crypto::unwrap_key(&crypto::derive_kek(password, &salt), &w, &parent_id));
    Ok(SignedIn { parent_id, household_id, hk })
}
