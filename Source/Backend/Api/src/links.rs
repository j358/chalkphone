//! Share links and the links they make between households (management-api §3, FR-MGT-013 to FR-MGT-018).
//!
//! A share link offers one account and that account's side of the pair: whether it may call the account it
//! gets linked to (`can_call`) and whether it accepts calls from it (`can_receive`). It reveals the offered
//! number and those two directions, nothing about the household. A parent of another household accepts it
//! once, within 7 days, choosing one of their own accounts and its side; that makes the link and both sides'
//! grants in one transaction. The suggested name travels in the link's `#fragment` and never reaches the
//! server (FR-MGT-016).

use chrono::{DateTime, Utc};
use serde::Serialize;
use sqlx::PgPool;
use uuid::Uuid;

use crate::accounts;
use crate::crypto::{self, Key};
use crate::names;
use crate::error::{AppError, AppResult};

pub const SHARE_LINK_DAYS: i32 = 7;

#[derive(Serialize)]
pub struct ShareLinkMade {
    pub code: String,
    pub expires_at: DateTime<Utc>,
}

/// What a share link offers. `can_call` and `can_receive` are the offered account's side.
#[derive(Serialize)]
pub struct ShareLinkView {
    pub number: String,
    pub can_call: bool,
    pub can_receive: bool,
    pub expires_at: DateTime<Utc>,
    /// Set when the signed-in household already accepted it (FR-MGT-018).
    pub accepted: Option<Accepted>,
}

#[derive(Serialize)]
pub struct Accepted {
    pub link_id: i64,
    pub mine: String,
    /// Whether the offered account was named in the same step. Always false when reopening.
    pub named: bool,
}

#[derive(Serialize, sqlx::FromRow)]
pub struct Link {
    pub id: i64,
    pub mine: String,
    pub mine_kind: String,
    pub theirs: String,
    pub created_at: DateTime<Utc>,
    /// Whether a call from my account to theirs connects now, with both sides' grants.
    pub i_call: bool,
    pub they_call: bool,
}

fn hash_of(code: &str) -> AppResult<[u8; 32]> {
    crypto::token_hash(code).ok_or(AppError::NotFound)
}

// Verifies: DS-MGT-001 (management-api) [FR-MGT-013, FR-MGT-014] (offer an own account and its directions; 7 days)
pub async fn make(
    pool: &PgPool,
    household: Uuid,
    number: &str,
    can_call: bool,
    can_receive: bool,
) -> AppResult<ShareLinkMade> {
    accounts::owned_kind(pool, household, number).await?;
    if !can_call && !can_receive {
        return Err(AppError::bad("no_direction", "offer calling, being called, or both"));
    }
    // Expired, unaccepted links link nothing; sweep them while we're here.
    sqlx::query("DELETE FROM app.share_links WHERE accepted_by_household IS NULL AND expires_at <= now()")
        .execute(pool)
        .await?;
    let token = crypto::new_token();
    let (expires_at,): (DateTime<Utc>,) = sqlx::query_as(
        "INSERT INTO app.share_links (token_hash, offered_number, offered_can_call, offered_can_receive, expires_at)
         VALUES ($1, $2, $3, $4, now() + make_interval(days => $5)) RETURNING expires_at",
    )
    .bind(&token.hash[..])
    .bind(number)
    .bind(can_call)
    .bind(can_receive)
    .bind(SHARE_LINK_DAYS)
    .fetch_one(pool)
    .await?;
    Ok(ShareLinkMade { code: token.code, expires_at })
}

type ShareRow = (String, Uuid, bool, bool, DateTime<Utc>, bool, Option<Uuid>, Option<i64>);

const SHARE_ROW: &str = "SELECT s.offered_number, a.household_id, s.offered_can_call, s.offered_can_receive,
                                s.expires_at, s.expires_at > now(), s.accepted_by_household, s.link_id
                           FROM app.share_links s JOIN app.accounts a ON a.number = s.offered_number
                          WHERE s.token_hash = $1";

fn own_household() -> AppError {
    AppError::conflict("own_household", "this link offers one of your own accounts; send it to the other household")
}

/// What a link offers, to a parent of another household. Expired, used by someone else, or unknown all read
/// as not found, so a link reveals nothing once it can't be accepted.
// Verifies: DS-MGT-001 (management-api) [FR-MGT-014, FR-MGT-018] (number and directions only; reopenable by the acceptor)
pub async fn view(pool: &PgPool, household: Uuid, code: &str) -> AppResult<ShareLinkView> {
    let row: Option<ShareRow> = sqlx::query_as(SHARE_ROW).bind(&hash_of(code)?[..]).fetch_optional(pool).await?;
    let (number, offered_household, can_call, can_receive, expires_at, live, accepted_by, link_id) =
        row.ok_or(AppError::NotFound)?;
    let accepted = match (accepted_by, link_id) {
        (Some(h), Some(id)) if h == household => {
            let (a, b): (String, String) = sqlx::query_as("SELECT a_number, b_number FROM app.links WHERE id = $1")
                .bind(id)
                .fetch_one(pool)
                .await?;
            Some(Accepted { link_id: id, mine: if a == number { b } else { a }, named: false })
        }
        (Some(_), _) | (None, Some(_)) => return Err(AppError::NotFound),
        (None, None) if !live => return Err(AppError::NotFound),
        (None, None) if offered_household == household => return Err(own_household()),
        (None, None) => None,
    };
    Ok(ShareLinkView { number, can_call, can_receive, expires_at, accepted })
}

/// Links the offered account with `mine`, setting both sides as offered and as chosen here.
// Verifies: DS-MGT-001 (management-api) [FR-MGT-014, FR-MGT-015] (once, by another household, with its side, in one step)
pub async fn accept(
    pool: &PgPool,
    household: Uuid,
    hk: Option<&Key>,
    code: &str,
    mine: &str,
    (can_call, can_receive): (bool, bool),
    name: Option<&str>,
) -> AppResult<Accepted> {
    accounts::owned_kind(pool, household, mine).await?;
    // A bad name refuses the whole step, so nothing is linked half-named. A locked household links unnamed.
    let name = name.map(names::clean).transpose()?.filter(|_| hk.is_some());
    let mut tx = pool.begin().await?;
    let row: Option<ShareRow> = sqlx::query_as(&format!("{SHARE_ROW} FOR UPDATE OF s"))
        .bind(&hash_of(code)?[..])
        .fetch_optional(&mut *tx)
        .await?;
    let (theirs, offered_household, their_call, their_receive, _, live, accepted_by, _) =
        row.ok_or(AppError::NotFound)?;
    if accepted_by.is_some() || !live {
        return Err(AppError::NotFound);
    }
    if offered_household == household {
        return Err(own_household());
    }
    let (a, b) = if *mine < *theirs { (mine, theirs.as_str()) } else { (theirs.as_str(), mine) };
    let link: Option<(i64,)> = sqlx::query_as(
        "INSERT INTO app.links (a_number, b_number) VALUES ($1, $2) ON CONFLICT DO NOTHING RETURNING id",
    )
    .bind(a)
    .bind(b)
    .fetch_optional(&mut *tx)
    .await?;
    let (link_id,) = link.ok_or_else(|| AppError::conflict("already_linked", "these two accounts are already linked"))?;
    for (owner, other, call, receive) in [(theirs.as_str(), mine, their_call, their_receive), (mine, &theirs, can_call, can_receive)] {
        sqlx::query(
            "INSERT INTO app.grants (owner_number, other_number, can_call, can_receive) VALUES ($1, $2, $3, $4)
             ON CONFLICT (owner_number, other_number) DO UPDATE SET can_call = $3, can_receive = $4",
        )
        .bind(owner)
        .bind(other)
        .bind(call)
        .bind(receive)
        .execute(&mut *tx)
        .await?;
    }
    sqlx::query("UPDATE app.share_links SET accepted_by_household = $2, link_id = $3 WHERE token_hash = $1")
        .bind(&hash_of(code)?[..])
        .bind(household)
        .bind(link_id)
        .execute(&mut *tx)
        .await?;
    let named = name.is_some();
    if let Some(n) = name {
        names::set(&mut tx, household, hk, &theirs, Some(&n)).await?;
    }
    tx.commit().await?;
    tracing::info!(%household, link_id, named, "share link accepted");
    Ok(Accepted { link_id, mine: mine.to_string(), named })
}

/// The household's links, each from its own side.
// Verifies: DS-MGT-001 (management-api) [FR-MGT-017] (either household sees and can remove the link)
pub async fn list(pool: &PgPool, household: Uuid) -> AppResult<Vec<Link>> {
    Ok(sqlx::query_as(
        "SELECT l.id, m.number AS mine, m.kind AS mine_kind, t.number AS theirs, l.created_at,
                EXISTS (SELECT 1 FROM app.v_can_call c WHERE c.caller = m.number AND c.callee = t.number)
                AND EXISTS (SELECT 1 FROM app.v_can_receive r WHERE r.callee = t.number AND r.caller = m.number) AS i_call,
                EXISTS (SELECT 1 FROM app.v_can_call c WHERE c.caller = t.number AND c.callee = m.number)
                AND EXISTS (SELECT 1 FROM app.v_can_receive r WHERE r.callee = m.number AND r.caller = t.number) AS they_call
           FROM app.links l
           JOIN app.accounts m ON m.number IN (l.a_number, l.b_number) AND m.household_id = $1
           JOIN app.accounts t ON t.number IN (l.a_number, l.b_number) AND t.number <> m.number
          ORDER BY m.number, t.number",
    )
    .bind(household)
    .fetch_all(pool)
    .await?)
}

/// Removes a link either household holds; the `links_clear_pair` trigger clears grants, speed dials and
/// hotlines across it.
pub async fn remove(pool: &PgPool, household: Uuid, id: i64) -> AppResult<()> {
    let n = sqlx::query(
        "DELETE FROM app.links l WHERE l.id = $1
            AND EXISTS (SELECT 1 FROM app.accounts a WHERE a.number IN (l.a_number, l.b_number) AND a.household_id = $2)",
    )
    .bind(id)
    .bind(household)
    .execute(pool)
    .await?;
    if n.rows_affected() == 0 { Err(AppError::NotFound) } else { Ok(()) }
}
