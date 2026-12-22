//! Server admin service (management-api §4, ADR-014). The command line calls this today; the admin pages will
//! call the same functions. Typed emails are hashed at once and never stored, logged or returned.

use chrono::{DateTime, Duration, Utc};
use serde::Serialize;
use sqlx::PgPool;
use uuid::Uuid;

use crate::crypto;
use crate::error::{AppError, AppResult};
use crate::numbers;

pub const FIRST_LOGIN_VALID: Duration = Duration::hours(72);
pub const RESET_VALID: Duration = Duration::hours(24);

/// A token to hand to a parent, shown once.
pub struct Handover {
    pub household_id: Uuid,
    pub code: String,
    pub expires_at: DateTime<Utc>,
}

impl Handover {
    pub fn link(&self, public_url: &str) -> String {
        format!("{}/welcome/{}", public_url.trim_end_matches('/'), self.code)
    }
}

#[derive(Serialize)]
pub struct AccountSummary {
    pub number: String,
    pub kind: String,
    pub enabled: bool,
}

#[derive(Serialize)]
pub struct HouseholdSummary {
    pub id: Uuid,
    pub created_at: DateTime<Utc>,
    pub parents: i64,
    pub parents_pending: i64,
    pub accounts: Vec<AccountSummary>,
}

fn validate_email(email: &str) -> AppResult<()> {
    let e = crypto::normalise_email(email);
    let ok = e.len() <= 254 && e.split_once('@').is_some_and(|(l, d)| !l.is_empty() && d.contains('.'));
    if ok { Ok(()) } else { Err(AppError::bad("invalid_email", "that doesn't look like an email address")) }
}

// Verifies: DS-MGT-001 (management-api) [FR-MGT-025] (first admin made on the command line)
pub async fn add_admin(pool: &PgPool, username: &str, password: &str) -> AppResult<Uuid> {
    crate::auth::check_new_password(password)?;
    let id = Uuid::new_v4();
    let res = sqlx::query("INSERT INTO app.admins (id, username, password_hash) VALUES ($1, $2, $3)")
        .bind(id)
        .bind(username.trim().to_lowercase())
        .bind(crypto::hash_password(password))
        .execute(pool)
        .await;
    match res {
        Ok(_) => Ok(id),
        Err(sqlx::Error::Database(e)) if e.is_unique_violation() => {
            Err(AppError::conflict("admin_exists", "that admin username is taken"))
        }
        Err(sqlx::Error::Database(e)) if e.is_check_violation() => {
            Err(AppError::bad("invalid_username", "2–32 characters: a–z, 0–9, '.', '_' or '-'"))
        }
        Err(e) => Err(e.into()),
    }
}

// Verifies: DS-MGT-001 (management-api) [FR-MGT-022] (household + first parent; single-use first-login token)
pub async fn add_household(
    pool: &PgPool,
    pepper: &[u8; 32],
    email: &str,
    admin_id: Option<Uuid>,
) -> AppResult<Handover> {
    validate_email(email)?;
    let lookup = crypto::email_lookup(pepper, email);
    let (household_id, parent_id) = (Uuid::new_v4(), Uuid::new_v4());
    let token = crypto::new_token();
    let expires_at = Utc::now() + FIRST_LOGIN_VALID;

    let mut tx = pool.begin().await?;
    sqlx::query("INSERT INTO app.households (id) VALUES ($1)").bind(household_id).execute(&mut *tx).await?;
    let res = sqlx::query("INSERT INTO app.parents (id, household_id, email_lookup) VALUES ($1, $2, $3)")
        .bind(parent_id)
        .bind(household_id)
        .bind(&lookup[..])
        .execute(&mut *tx)
        .await;
    if let Err(sqlx::Error::Database(e)) = &res
        && e.is_unique_violation()
    {
        return Err(AppError::conflict("email_in_use", "a parent already signs in with that email"));
    }
    res?;
    insert_setup_token(&mut tx, &token.hash, parent_id, "first_login", expires_at, admin_id).await?;
    tx.commit().await?;
    tracing::info!(%household_id, admin = ?admin_id, "admin: household added");
    Ok(Handover { household_id, code: token.code, expires_at })
}

async fn insert_setup_token(
    tx: &mut sqlx::Transaction<'_, sqlx::Postgres>,
    hash: &[u8; 32],
    parent_id: Uuid,
    purpose: &str,
    expires_at: DateTime<Utc>,
    admin_id: Option<Uuid>,
) -> sqlx::Result<()> {
    // One live token per parent: a new one replaces any earlier link.
    sqlx::query("DELETE FROM app.setup_tokens WHERE parent_id = $1").bind(parent_id).execute(&mut **tx).await?;
    sqlx::query(
        "INSERT INTO app.setup_tokens (token_hash, parent_id, purpose, expires_at, created_by_admin)
         VALUES ($1, $2, $3, $4, $5)",
    )
    .bind(&hash[..])
    .bind(parent_id)
    .bind(purpose)
    .bind(expires_at)
    .bind(admin_id)
    .execute(&mut **tx)
    .await?;
    Ok(())
}

async fn parent_by_email(pool: &PgPool, pepper: &[u8; 32], email: &str) -> AppResult<(Uuid, Uuid, bool)> {
    let row: Option<(Uuid, Uuid, bool)> = sqlx::query_as(
        "SELECT id, household_id, password_hash IS NOT NULL FROM app.parents WHERE email_lookup = $1",
    )
    .bind(&crypto::email_lookup(pepper, email)[..])
    .fetch_optional(pool)
    .await?;
    row.ok_or(AppError::NotFound)
}

/// A reset link for a parent who has signed in before; a first-login link again for one who hasn't.
// Verifies: DS-MGT-001 (management-api) [FR-MGT-021] (admin issues a single-use reset link; no email sent)
pub async fn reset_parent(
    pool: &PgPool,
    pepper: &[u8; 32],
    email: &str,
    admin_id: Option<Uuid>,
) -> AppResult<Handover> {
    let (parent_id, household_id, active) = parent_by_email(pool, pepper, email).await?;
    let (purpose, valid) = if active { ("reset", RESET_VALID) } else { ("first_login", FIRST_LOGIN_VALID) };
    let token = crypto::new_token();
    let expires_at = Utc::now() + valid;
    let mut tx = pool.begin().await?;
    insert_setup_token(&mut tx, &token.hash, parent_id, purpose, expires_at, admin_id).await?;
    tx.commit().await?;
    tracing::info!(%household_id, %parent_id, purpose, admin = ?admin_id, "admin: setup token issued");
    Ok(Handover { household_id, code: token.code, expires_at })
}

// Verifies: DS-MGT-001 (management-api) [FR-MGT-024] (never a household's last parent)
pub async fn remove_parent(pool: &PgPool, pepper: &[u8; 32], email: &str, admin_id: Option<Uuid>) -> AppResult<()> {
    let (parent_id, household_id, _) = parent_by_email(pool, pepper, email).await?;
    let mut tx = pool.begin().await?;
    sqlx::query("SELECT 1 FROM app.households WHERE id = $1 FOR UPDATE").bind(household_id).execute(&mut *tx).await?;
    let (count,): (i64,) = sqlx::query_as("SELECT count(*) FROM app.parents WHERE household_id = $1")
        .bind(household_id)
        .fetch_one(&mut *tx)
        .await?;
    if count <= 1 {
        return Err(AppError::conflict("last_parent", "that is the household's last parent; remove the household"));
    }
    sqlx::query("DELETE FROM app.parents WHERE id = $1").bind(parent_id).execute(&mut *tx).await?;
    tx.commit().await?;
    tracing::info!(%household_id, %parent_id, admin = ?admin_id, "admin: parent removed");
    Ok(())
}

// Verifies: DS-MGT-001 (management-api) [FR-MGT-023] (household and all it owns go in one transaction)
pub async fn remove_household(pool: &PgPool, household_id: Uuid, admin_id: Option<Uuid>) -> AppResult<()> {
    // Cascades remove accounts (and, by trigger, their Asterisk rows), parents, names, grants, links,
    // speed dials, share links, invites and tokens. Numbers stay in app.numbers.
    let n = sqlx::query("DELETE FROM app.households WHERE id = $1").bind(household_id).execute(pool).await?;
    if n.rows_affected() == 0 {
        return Err(AppError::NotFound);
    }
    tracing::info!(%household_id, admin = ?admin_id, "admin: household removed");
    Ok(())
}

/// Turns any account off or on, whichever household owns it (tls-and-srtp §5).
// Verifies: DS-SEC-002 (tls-front-door) [FR-SEC-004] (the admin can turn off any account)
pub async fn set_account_enabled(pool: &PgPool, number: &str, enabled: bool, admin_id: Option<Uuid>) -> AppResult<()> {
    if !numbers::is_number(number) {
        return Err(AppError::bad("invalid_number", "numbers have 4 to 7 digits"));
    }
    let n = sqlx::query("UPDATE app.accounts SET enabled = $2 WHERE number = $1")
        .bind(number)
        .bind(enabled)
        .execute(pool)
        .await?;
    if n.rows_affected() == 0 {
        return Err(AppError::NotFound);
    }
    tracing::info!(number, enabled, admin = ?admin_id, "admin: account turned {}", if enabled { "on" } else { "off" });
    Ok(())
}

// Verifies: DS-MGT-001 (management-api) [FR-MGT-026] (routing data only: no names, no emails)
pub async fn list_households(pool: &PgPool, filter: Option<Uuid>) -> AppResult<Vec<HouseholdSummary>> {
    let rows: Vec<(Uuid, DateTime<Utc>, i64, i64)> = sqlx::query_as(
        "SELECT h.id, h.created_at,
                count(p.id) FILTER (WHERE p.password_hash IS NOT NULL),
                count(p.id) FILTER (WHERE p.password_hash IS NULL)
           FROM app.households h LEFT JOIN app.parents p ON p.household_id = h.id
          WHERE $1::uuid IS NULL OR h.id = $1
          GROUP BY h.id ORDER BY h.created_at",
    )
    .bind(filter)
    .fetch_all(pool)
    .await?;
    let accounts: Vec<(Uuid, String, String, bool)> = sqlx::query_as(
        "SELECT household_id, number, kind, enabled FROM app.accounts
          WHERE $1::uuid IS NULL OR household_id = $1 ORDER BY kind DESC, number",
    )
    .bind(filter)
    .fetch_all(pool)
    .await?;
    Ok(rows
        .into_iter()
        .map(|(id, created_at, parents, parents_pending)| HouseholdSummary {
            id,
            created_at,
            parents,
            parents_pending,
            accounts: accounts
                .iter()
                .filter(|a| a.0 == id)
                .map(|a| AccountSummary { number: a.1.clone(), kind: a.2.clone(), enabled: a.3 })
                .collect(),
        })
        .collect())
}

pub async fn find_by_number(pool: &PgPool, number: &str) -> AppResult<Uuid> {
    if !numbers::is_number(number) {
        return Err(AppError::bad("invalid_number", "numbers have 4 to 7 digits"));
    }
    let row: Option<(Uuid,)> = sqlx::query_as("SELECT household_id FROM app.accounts WHERE number = $1")
        .bind(number)
        .fetch_optional(pool)
        .await?;
    row.map(|r| r.0).ok_or(AppError::NotFound)
}

pub async fn find_by_email(pool: &PgPool, pepper: &[u8; 32], email: &str) -> AppResult<Uuid> {
    Ok(parent_by_email(pool, pepper, email).await?.1)
}
