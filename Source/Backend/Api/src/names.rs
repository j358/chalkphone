//! Each household's own names for the accounts it can see: its own phones and contacts, and accounts linked to
//! them (FR-MGT-019). Names are encrypted with the household key, which only a live session holds
//! (account-data-protection §3); the server never logs them and only the household's parents see them.

use std::collections::BTreeMap;

use serde::Serialize;
use sqlx::{PgConnection, PgPool, Postgres};
use uuid::Uuid;

use crate::crypto::{self, Key};
use crate::error::{AppError, AppResult};
use crate::numbers;

pub const MAX_NAME: usize = 40;

#[derive(Serialize)]
pub struct Names {
    /// True when this session has no household key: names can't be read or set until a parent shares it.
    pub locked: bool,
    pub names: BTreeMap<String, String>,
}

/// Binds a name's ciphertext to its household, account and column, so it can't be moved to another row.
fn aad(household: Uuid, number: &str) -> Vec<u8> {
    [household.as_bytes().as_slice(), number.as_bytes(), b"|account_names.name_ct"].concat()
}

/// Trimmed; 1 to 40 characters; no control characters.
// Verifies: DS-MGT-001 (management-api) [FR-MGT-019] (a name is short plain text)
pub fn clean(name: &str) -> AppResult<String> {
    let n = name.trim();
    if n.is_empty() {
        return Err(AppError::bad("invalid_name", "a name needs at least one character"));
    }
    if n.chars().count() > MAX_NAME {
        return Err(AppError::bad("invalid_name", format!("use at most {MAX_NAME} characters")));
    }
    if n.chars().any(char::is_control) {
        return Err(AppError::bad("invalid_name", "a name can't hold line breaks or tabs"));
    }
    Ok(n.to_string())
}

fn key(hk: Option<&Key>) -> AppResult<&Key> {
    hk.ok_or_else(|| AppError::conflict("names_locked", "names are locked until another parent shares the household key"))
}

/// Whether the household may name this account: one of its own, or one linked to one of its own.
async fn visible<'e>(ex: impl sqlx::Executor<'e, Database = Postgres>, household: Uuid, number: &str) -> AppResult<bool> {
    let (ok,): (bool,) = sqlx::query_as(
        "SELECT EXISTS (SELECT 1 FROM app.accounts WHERE number = $1 AND household_id = $2)
             OR EXISTS (SELECT 1 FROM app.links l
                          JOIN app.accounts m ON m.number IN (l.a_number, l.b_number) AND m.household_id = $2
                         WHERE $1 IN (l.a_number, l.b_number) AND m.number <> $1)",
    )
    .bind(number)
    .bind(household)
    .fetch_one(ex)
    .await?;
    Ok(ok)
}

// Verifies: DS-SEC-003 (account-data-protection) [FR-MGT-019, FR-SEC-016] (names decrypted only with the session's key)
pub async fn list(pool: &PgPool, household: Uuid, hk: Option<&Key>) -> AppResult<Names> {
    let Some(hk) = hk else { return Ok(Names { locked: true, names: BTreeMap::new() }) };
    let rows: Vec<(String, Vec<u8>)> = sqlx::query_as(
        "SELECT number, name_ct FROM app.account_names WHERE household_id = $1 AND name_ct IS NOT NULL",
    )
    .bind(household)
    .fetch_all(pool)
    .await?;
    let mut names = BTreeMap::new();
    for (number, ct) in rows {
        match crypto::open(hk, &ct, &aad(household, &number)).and_then(|p| String::from_utf8(p.to_vec()).ok()) {
            Some(name) => {
                names.insert(number, name);
            }
            // Only the number goes in the log, never a name.
            None => tracing::warn!(%household, %number, "a name didn't decrypt with this household key; showing the number"),
        }
    }
    Ok(Names { locked: false, names })
}

/// Sets (or, with `None`, clears) this household's name for an account it can see.
// Verifies: DS-SEC-003 (account-data-protection) [FR-MGT-019, FR-SEC-016] (stored only encrypted, bound to its row)
// Verifies: DS-MGT-001 (management-api) [FR-MGT-003, FR-MGT-004] (parents name their phones and contacts)
pub async fn set(
    conn: &mut PgConnection,
    household: Uuid,
    hk: Option<&Key>,
    number: &str,
    name: Option<&str>,
) -> AppResult<()> {
    let hk = key(hk)?;
    if !numbers::is_number(number) {
        return Err(AppError::NotFound);
    }
    let name = name.map(clean).transpose()?;
    if !visible(&mut *conn, household, number).await? {
        return Err(AppError::NotFound);
    }
    match name {
        Some(n) => {
            sqlx::query(
                "INSERT INTO app.account_names (household_id, number, name_ct) VALUES ($1, $2, $3)
                 ON CONFLICT (household_id, number) DO UPDATE SET name_ct = $3",
            )
            .bind(household)
            .bind(number)
            .bind(crypto::seal(hk, n.as_bytes(), &aad(household, number)))
            .execute(&mut *conn)
            .await?;
        }
        None => {
            sqlx::query("DELETE FROM app.account_names WHERE household_id = $1 AND number = $2")
                .bind(household)
                .bind(number)
                .execute(&mut *conn)
                .await?;
        }
    }
    Ok(())
}
