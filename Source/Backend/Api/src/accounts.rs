//! Phones, contacts, allow-lists, hotlines and speed dials, always scoped to the signed-in parent's household
//! (management-api §2). Asterisk's realtime rows are written in the same transaction as the app rows; deleting
//! an account removes them by trigger.

use serde::{Deserialize, Serialize};
use sqlx::{PgPool, Postgres, Transaction};
use uuid::Uuid;

use crate::config::SipArgs;
use crate::crypto;
use crate::error::{AppError, AppResult};
use crate::numbers;

#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum Kind {
    Phone,
    Contact,
}

impl Kind {
    pub fn as_str(self) -> &'static str {
        match self {
            Kind::Phone => "phone",
            Kind::Contact => "contact",
        }
    }
}

#[derive(Serialize, sqlx::FromRow)]
pub struct Account {
    pub number: String,
    pub kind: String,
    pub enabled: bool,
    pub hotline: Option<String>,
    /// When the phone's latest TLS certificate expires; None until the server has signed one.
    pub cert_not_after: Option<chrono::DateTime<chrono::Utc>>,
    /// The device holds a live registration with Asterisk (`ps_contacts`). A device that went quiet stays
    /// registered until its registration runs out: up to 5 minutes for a ChalkPhone.
    pub registered: bool,
    /// The firmware version a ChalkPhone gave in its live registration (`User-Agent: ChalkPhone/<version>`,
    /// sip-user-agent §2). None when it isn't registered, or for anything that isn't a ChalkPhone.
    pub firmware: Option<String>,
}

#[derive(Serialize)]
pub struct Credentials {
    pub username: String,
    pub password: String,
    pub realm: String,
}

#[derive(Serialize, sqlx::FromRow)]
pub struct Grant {
    pub other: String,
    pub other_kind: String,
    pub linked: bool,
    pub can_call: bool,
    pub can_receive: bool,
    /// The other account's side of the pair. Read-only across a link; within the household the web app sets
    /// both sides of a call direction together.
    pub their_can_call: bool,
    pub their_can_receive: bool,
}

#[derive(Serialize, sqlx::FromRow)]
pub struct SpeedDial {
    pub code: String,
    pub target: String,
}

fn check_number(number: &str) -> AppResult<()> {
    if numbers::is_number(number) { Ok(()) } else { Err(AppError::NotFound) }
}

/// The account's kind, if it belongs to this household.
pub(crate) async fn owned_kind(pool: &PgPool, household: Uuid, number: &str) -> AppResult<Kind> {
    check_number(number)?;
    let row: Option<(String,)> =
        sqlx::query_as("SELECT kind FROM app.accounts WHERE number = $1 AND household_id = $2")
            .bind(number)
            .bind(household)
            .fetch_optional(pool)
            .await?;
    match row.as_ref().map(|r| r.0.as_str()) {
        Some("phone") => Ok(Kind::Phone),
        Some("contact") => Ok(Kind::Contact),
        _ => Err(AppError::NotFound),
    }
}

async fn owned_phone(pool: &PgPool, household: Uuid, number: &str) -> AppResult<()> {
    match owned_kind(pool, household, number).await? {
        Kind::Phone => Ok(()),
        Kind::Contact => Err(AppError::NotFound),
    }
}

// Verifies: DS-MGT-001 (management-api) [FR-MGT-003] (each account says whether its device is registered now)
// Verifies: DS-MGT-001 (management-api) [FR-PHN-029] (a registered ChalkPhone's firmware version, from its User-Agent)
pub async fn list(pool: &PgPool, household: Uuid, kind: Kind) -> AppResult<Vec<Account>> {
    Ok(sqlx::query_as(
        "SELECT a.number, a.kind, a.enabled, a.hotline, a.cert_not_after,
                EXISTS (SELECT 1 FROM public.ps_contacts c
                         WHERE c.endpoint = a.number AND c.expiration_time > extract(epoch FROM now())::bigint) AS registered,
                (SELECT substring(c.user_agent FROM '^ChalkPhone/([0-9A-Za-z._-]{1,40})$') FROM public.ps_contacts c
                  WHERE c.endpoint = a.number AND c.expiration_time > extract(epoch FROM now())::bigint
                  ORDER BY c.expiration_time DESC LIMIT 1) AS firmware
           FROM app.accounts a
          WHERE a.household_id = $1 AND a.kind = $2 ORDER BY a.created_at",
    )
    .bind(household)
    .bind(kind.as_str())
    .fetch_all(pool)
    .await?)
}

async fn write_realtime(
    tx: &mut Transaction<'_, Postgres>,
    number: &str,
    kind: Kind,
    sip: &SipArgs,
    password: &str,
) -> sqlx::Result<()> {
    // Enum-typed columns take SQL literals, so the Asterisk ENUM type names never appear here.
    sqlx::query(
        "INSERT INTO public.ps_aors (id, max_contacts, remove_existing, qualify_frequency, maximum_expiration)
         VALUES ($1, 1, 'yes', 30, 600)",
    )
    .bind(number)
    .execute(&mut **tx)
    .await?;
    sqlx::query(
        "INSERT INTO public.ps_auths (id, auth_type, username, realm, md5_cred) VALUES ($1, 'md5', $1, $2, $3)",
    )
    .bind(number)
    .bind(&sip.sip_realm)
    .bind(crypto::md5_cred(number, &sip.sip_realm, password))
    .execute(&mut **tx)
    .await?;
    // Caller ID carries the number only, never a name (FR-MGT-019). Transport and media encryption follow the
    // server's mode (tls-and-srtp §1), and in internet mode with a tunnel so do the source lists: contacts only
    // from the tunnel, phones never from it (wireguard.md §4). The encryption literal comes from SipArgs, never
    // from input. A call
    // whose audio stops for 30 s is hung up (asterisk.md §2): a phone that lost power or its connection can't
    // send BYE, and the other party would otherwise be left on an open line.
    // Verifies: DS-CAL-001 (dialplan) [FR-CAL-024] (the server hangs up the other leg too)
    sqlx::query(&format!(
        "INSERT INTO public.ps_endpoints (id, transport, aors, auth, context, disallow, allow, callerid,
                                          direct_media, rtp_symmetric, force_rport, rewrite_contact,
                                          media_encryption, media_encryption_optimistic, rtp_timeout, deny, permit)
         VALUES ($1, $2, $1, $1, 'kidphone', 'all', 'g722,ulaw,alaw', '<' || $1 || '>', 'no', 'yes', 'yes', 'yes',
                 '{}', 'no', 30, $3, $4)",
        sip.media_encryption()
    ))
    .bind(number)
    .bind(sip.endpoint_transport(kind))
    .bind(sip.endpoint_acl(kind).0)
    .bind(sip.endpoint_acl(kind).1)
    .execute(&mut **tx)
    .await?;
    if kind == Kind::Phone {
        sqlx::query(&format!("UPDATE public.ps_endpoints SET {PHONE_NOTIFY_SET} WHERE id = $1"))
            .bind(number)
            .execute(&mut **tx)
            .await?;
    }
    Ok(())
}

/// A phone's endpoint settings for notifications (asterisk.md §4.1): its missed-call mailbox, sent unsolicited
/// one mailbox per NOTIFY with `Message-Account: sip:<number>-missed@…` (from voicemail_extension; Asterisk sends
/// none without it, and the phone ignores such a NOTIFY), and the callee's number in P-Asserted-Identity on its calls (call-controls §2).
// Verifies: DS-CAL-001 (dialplan) [FR-CAL-026, FR-CAL-027] (phones get their missed-call mailbox and the callee's number)
const PHONE_NOTIFY_SET: &str = "mailboxes = id || '-missed@chalkphone', voicemail_extension = id || '-missed',
                                 aggregate_mwi = 'no', send_pai = 'yes', trust_id_outbound = 'yes'";

/// Brings every account's endpoint into line with the server's mode and tunnel, so a change needs only a
/// restart (tls-and-srtp §1, wireguard.md §4). Returns how many endpoints changed.
// Verifies: DS-SEC-002 (tls-front-door) [FR-SEC-008, FR-SEC-010] (internet mode: every endpoint on TLS, SRTP required, never optimistic)
// Verifies: DS-SEC-004 (wireguard) [FR-SEC-022] (contacts only from the tunnel, phones never from it, set again at each start)
pub async fn sync_endpoints(pool: &PgPool, sip: &SipArgs) -> sqlx::Result<u64> {
    let enc = sip.media_encryption();
    let mut changed = 0;
    for kind in [Kind::Phone, Kind::Contact] {
        let (deny, permit) = sip.endpoint_acl(kind);
        let n = sqlx::query(&format!(
            "UPDATE public.ps_endpoints SET transport = $1, media_encryption = '{enc}', media_encryption_optimistic = 'no',
                    deny = $3, permit = $4
              WHERE id IN (SELECT number FROM app.accounts WHERE kind = $2)
                AND (transport IS DISTINCT FROM $1 OR media_encryption IS DISTINCT FROM '{enc}'
                     OR media_encryption_optimistic IS DISTINCT FROM 'no'
                     OR deny IS DISTINCT FROM $3 OR permit IS DISTINCT FROM $4)"
        ))
        .bind(sip.endpoint_transport(kind))
        .bind(kind.as_str())
        .bind(deny)
        .bind(permit)
        .execute(pool)
        .await?;
        changed += n.rows_affected();
    }
    let n = sqlx::query(&format!(
        "UPDATE public.ps_endpoints SET {PHONE_NOTIFY_SET}
          WHERE id IN (SELECT number FROM app.accounts WHERE kind = 'phone')
            AND (mailboxes IS DISTINCT FROM id || '-missed@chalkphone' OR voicemail_extension IS DISTINCT FROM id || '-missed'
                 OR aggregate_mwi IS DISTINCT FROM 'no'
                 OR send_pai IS DISTINCT FROM 'yes' OR trust_id_outbound IS DISTINCT FROM 'yes')"
    ))
    .execute(pool)
    .await?;
    changed += n.rows_affected();
    Ok(changed)
}

/// Adds a phone or contact with a fresh number. The account has no usable password until credentials are
/// issued for a device.
// Verifies: DS-MGT-001 (management-api) [FR-MGT-003, FR-MGT-004, FR-MGT-012] (number assigned; app and realtime rows together)
pub async fn add(pool: &PgPool, household: Uuid, kind: Kind, sip: &SipArgs) -> AppResult<Account> {
    let mut tx = pool.begin().await?;
    let number = numbers::allocate(&mut tx).await?;
    sqlx::query("INSERT INTO app.accounts (number, household_id, kind) VALUES ($1, $2, $3)")
        .bind(&number)
        .bind(household)
        .bind(kind.as_str())
        .execute(&mut *tx)
        .await?;
    write_realtime(&mut tx, &number, kind, sip, &crypto::sip_password()).await?;
    tx.commit().await?;
    Ok(Account { number, kind: kind.as_str().into(), enabled: true, hotline: None, cert_not_after: None, registered: false, firmware: None })
}

/// Issues a new SIP password, returned once. The previous device's password stops working.
// Verifies: DS-MGT-001 (management-api) [FR-SEC-001] (fresh random password; only its md5 digest is stored)
pub async fn issue_credentials(pool: &PgPool, household: Uuid, number: &str, sip: &SipArgs) -> AppResult<Credentials> {
    owned_kind(pool, household, number).await?;
    let password = set_password(&mut *pool.acquire().await?, number, sip).await?;
    Ok(Credentials { username: number.into(), password: password.to_string(), realm: sip.sip_realm.clone() })
}

/// A fresh SIP password for an account; only its digest is stored. The caller checks who may ask.
pub(crate) async fn set_password(
    conn: &mut sqlx::PgConnection,
    number: &str,
    sip: &SipArgs,
) -> AppResult<zeroize::Zeroizing<String>> {
    let password = crypto::sip_password();
    let n = sqlx::query("UPDATE public.ps_auths SET auth_type = 'md5', realm = $2, md5_cred = $3, password = NULL WHERE id = $1")
        .bind(number)
        .bind(&sip.sip_realm)
        .bind(crypto::md5_cred(number, &sip.sip_realm, &password))
        .execute(conn)
        .await?;
    if n.rows_affected() != 1 {
        return Err(anyhow::anyhow!("account {number} has no ps_auths row").into());
    }
    Ok(password)
}

/// Turns one of the household's accounts off or on (tls-and-srtp §5). Off: the dialplan views refuse its calls
/// both ways, and the `accounts_enabled_aor` trigger makes Asterisk refuse its REGISTER. On again needs no new
/// credentials.
// Verifies: DS-SEC-002 (tls-front-door) [FR-SEC-004] (a parent turns off only their own household's accounts)
pub async fn set_enabled(pool: &PgPool, household: Uuid, number: &str, enabled: bool) -> AppResult<()> {
    check_number(number)?;
    let n = sqlx::query("UPDATE app.accounts SET enabled = $3 WHERE number = $1 AND household_id = $2")
        .bind(number)
        .bind(household)
        .bind(enabled)
        .execute(pool)
        .await?;
    if n.rows_affected() == 0 { Err(AppError::NotFound) } else { Ok(()) }
}

/// Signs a certificate request from one of the household's phones and records its expiry (tls-and-srtp §3).
pub async fn sign_phone_certificate(
    pool: &PgPool,
    household: Uuid,
    number: &str,
    ca: &crate::pki::Ca,
    csr_der: &[u8],
) -> AppResult<crate::pki::Signed> {
    owned_phone(pool, household, number).await?;
    let signed = ca.sign_phone(number, csr_der, time::OffsetDateTime::now_utc())?;
    let not_after = chrono::DateTime::from_timestamp(signed.not_after.unix_timestamp(), 0)
        .ok_or_else(|| anyhow::anyhow!("certificate expiry out of range"))?;
    sqlx::query("UPDATE app.accounts SET cert_not_after = $2 WHERE number = $1")
        .bind(number)
        .bind(not_after)
        .execute(pool)
        .await?;
    tracing::info!(number, %not_after, "phone certificate signed");
    Ok(signed)
}

// Verifies: DS-MGT-001 (management-api) [FR-MGT-005] (removal cascades; realtime rows go by trigger)
pub async fn remove(pool: &PgPool, household: Uuid, number: &str) -> AppResult<()> {
    check_number(number)?;
    let n = sqlx::query("DELETE FROM app.accounts WHERE number = $1 AND household_id = $2")
        .bind(number)
        .bind(household)
        .execute(pool)
        .await?;
    if n.rows_affected() == 0 { Err(AppError::NotFound) } else { Ok(()) }
}

async fn can_call(pool: &PgPool, caller: &str, callee: &str) -> AppResult<bool> {
    let (ok,): (bool,) =
        sqlx::query_as("SELECT EXISTS (SELECT 1 FROM app.v_can_call WHERE caller = $1 AND callee = $2)")
            .bind(caller)
            .bind(callee)
            .fetch_one(pool)
            .await?;
    Ok(ok)
}

// Verifies: DS-MGT-001 (management-api) [FR-MGT-009] (hotline must be a party the phone may call)
pub async fn set_hotline(pool: &PgPool, household: Uuid, phone: &str, target: Option<&str>) -> AppResult<()> {
    owned_phone(pool, household, phone).await?;
    if let Some(t) = target
        && (!numbers::is_number(t) || !can_call(pool, phone, t).await?)
    {
        return Err(AppError::conflict("not_callable", "the phone isn't allowed to call that number"));
    }
    sqlx::query("UPDATE app.accounts SET hotline = $2 WHERE number = $1")
        .bind(phone)
        .bind(target)
        .execute(pool)
        .await?;
    Ok(())
}

/// Every party this account can see, with both sides of each pair.
pub async fn grants(pool: &PgPool, household: Uuid, number: &str) -> AppResult<Vec<Grant>> {
    owned_kind(pool, household, number).await?;
    Ok(sqlx::query_as(
        "SELECT p.y AS other, o.kind AS other_kind, o.household_id <> $2 AS linked,
                coalesce(mine.can_call, false) AS can_call, coalesce(mine.can_receive, false) AS can_receive,
                coalesce(theirs.can_call, false) AS their_can_call,
                coalesce(theirs.can_receive, false) AS their_can_receive
           FROM app.v_pair_visible p
           JOIN app.accounts o ON o.number = p.y
           LEFT JOIN app.grants mine   ON mine.owner_number = p.x AND mine.other_number = p.y
           LEFT JOIN app.grants theirs ON theirs.owner_number = p.y AND theirs.other_number = p.x
          WHERE p.x = $1
          ORDER BY linked, o.kind DESC, p.y",
    )
    .bind(number)
    .bind(household)
    .fetch_all(pool)
    .await?)
}

/// Sets this household's side of the pair `owner` → `other`.
// Verifies: DS-MGT-001 (management-api) [FR-MGT-007] (own side only; read at the next call)
pub async fn set_grant(
    pool: &PgPool,
    household: Uuid,
    owner: &str,
    other: &str,
    can_call: bool,
    can_receive: bool,
) -> AppResult<()> {
    owned_kind(pool, household, owner).await?;
    check_number(other)?;
    let (visible,): (bool,) = sqlx::query_as("SELECT EXISTS (SELECT 1 FROM app.v_pair_visible WHERE x = $1 AND y = $2)")
        .bind(owner)
        .bind(other)
        .fetch_one(pool)
        .await?;
    if !visible {
        return Err(AppError::NotFound);
    }
    sqlx::query(
        "INSERT INTO app.grants (owner_number, other_number, can_call, can_receive) VALUES ($1, $2, $3, $4)
         ON CONFLICT (owner_number, other_number) DO UPDATE SET can_call = $3, can_receive = $4",
    )
    .bind(owner)
    .bind(other)
    .bind(can_call)
    .bind(can_receive)
    .execute(pool)
    .await?;
    Ok(())
}

pub async fn speed_dials(pool: &PgPool, household: Uuid, phone: &str) -> AppResult<Vec<SpeedDial>> {
    owned_phone(pool, household, phone).await?;
    Ok(sqlx::query_as(
        "SELECT code, target_number AS target FROM app.speed_dials WHERE phone_number = $1 ORDER BY length(code), code",
    )
    .bind(phone)
    .fetch_all(pool)
    .await?)
}

pub const MAX_SPEED_DIALS: i64 = 20;

// Verifies: DS-MGT-001 (management-api) [FR-MGT-010] (1–3 digits, callable target, never an emergency code)
pub async fn set_speed_dial(pool: &PgPool, household: Uuid, phone: &str, code: &str, target: &str) -> AppResult<()> {
    owned_phone(pool, household, phone).await?;
    if !numbers::is_speed_dial_code(code) {
        return Err(AppError::bad("invalid_code", "speed dials have 1 to 3 digits"));
    }
    let (emergency, count, exists): (bool, i64, bool) = sqlx::query_as(
        "SELECT EXISTS (SELECT 1 FROM app.emergency_numbers WHERE code = $2),
                (SELECT count(*) FROM app.speed_dials WHERE phone_number = $1),
                EXISTS (SELECT 1 FROM app.speed_dials WHERE phone_number = $1 AND code = $2)",
    )
    .bind(phone)
    .bind(code)
    .fetch_one(pool)
    .await?;
    if emergency {
        return Err(AppError::conflict("emergency_code", "emergency numbers can't be speed dials"));
    }
    if !exists && count >= MAX_SPEED_DIALS {
        return Err(AppError::conflict("too_many", format!("a phone has at most {MAX_SPEED_DIALS} speed dials")));
    }
    if !numbers::is_number(target) || !can_call(pool, phone, target).await? {
        return Err(AppError::conflict("not_callable", "the phone isn't allowed to call that number"));
    }
    sqlx::query(
        "INSERT INTO app.speed_dials (phone_number, code, target_number) VALUES ($1, $2, $3)
         ON CONFLICT (phone_number, code) DO UPDATE SET target_number = $3",
    )
    .bind(phone)
    .bind(code)
    .bind(target)
    .execute(pool)
    .await?;
    Ok(())
}

pub async fn clear_speed_dial(pool: &PgPool, household: Uuid, phone: &str, code: &str) -> AppResult<()> {
    owned_phone(pool, household, phone).await?;
    let n = sqlx::query("DELETE FROM app.speed_dials WHERE phone_number = $1 AND code = $2")
        .bind(phone)
        .bind(code)
        .execute(pool)
        .await?;
    if n.rows_affected() == 0 { Err(AppError::NotFound) } else { Ok(()) }
}
