//! Service tests against a real Postgres. Set TEST_DATABASE_URL to a database where Asterisk's realtime tables
//! exist (run `dbmigrate`, or Asterisk's alembic scripts, first). Without it these tests pass vacuously and say so.
//! Each test makes its own households, so they can share one database and run in parallel.

use sqlx::PgPool;
use uuid::Uuid;

use crate::accounts::{self, Kind};
use crate::config::SipArgs;
use crate::error::AppError;
use crate::session::SessionStore;
use crate::{admin, auth, crypto, links, names};

const PEPPER: [u8; 32] = [42u8; 32];
const PW: &str = "test password one";

async fn db() -> Option<PgPool> {
    let Ok(url) = std::env::var("TEST_DATABASE_URL") else {
        eprintln!("TEST_DATABASE_URL not set; skipping database test");
        return None;
    };
    let pool = PgPool::connect(&url).await.expect("connect to TEST_DATABASE_URL");
    crate::MIGRATOR.run(&pool).await.expect("migrations");
    Some(pool)
}

fn sip() -> SipArgs {
    SipArgs::test(crate::config::SipMode::Lan, false)
}

fn email() -> String {
    format!("{}@example.org", Uuid::new_v4())
}

/// A household whose first parent has signed up; returns (household, email).
async fn household(pool: &PgPool) -> (Uuid, String) {
    let e = email();
    let h = admin::add_household(pool, &PEPPER, &e, None).await.unwrap();
    auth::complete_setup(pool, &SessionStore::default(), &h.code, PW).await.unwrap();
    (h.household_id, e)
}

async fn count(pool: &PgPool, sql: &str, arg: &str) -> i64 {
    sqlx::query_scalar(sql).bind(arg).fetch_one(pool).await.unwrap()
}

// Tests: DS-MGT-001 (management-api) [FR-MGT-022, FR-MGT-001] (first-login link is single use; then sign in)
#[tokio::test]
async fn first_login_then_sign_in() {
    let Some(pool) = db().await else { return };
    let e = email();
    let h = admin::add_household(&pool, &PEPPER, &e, None).await.unwrap();
    assert!(matches!(auth::sign_in(&pool, &PEPPER, &e, PW).await, Err(AppError::BadRequest(..))));
    assert_eq!(auth::setup_kind(&pool, &h.code).await.unwrap(), "first_login");
    auth::complete_setup(&pool, &SessionStore::default(), &h.code, PW).await.unwrap();
    assert!(matches!(auth::complete_setup(&pool, &SessionStore::default(), &h.code, PW).await, Err(AppError::NotFound)));
    let s = auth::sign_in(&pool, &PEPPER, &e.to_uppercase(), PW).await.unwrap();
    assert_eq!(s.household_id, h.household_id);
    assert!(s.hk.is_some());
    assert!(admin::add_household(&pool, &PEPPER, &e, None).await.is_err(), "email reused");
}

// Tests: DS-SEC-003 (account-data-protection) [FR-SEC-015, FR-SEC-016] (no plaintext email or name in the parent row)
#[tokio::test]
async fn parent_row_holds_no_plaintext() {
    let Some(pool) = db().await else { return };
    let (h, e) = household(&pool).await;
    let row: String = sqlx::query_scalar("SELECT p::text FROM app.parents p WHERE household_id = $1")
        .bind(h)
        .fetch_one(&pool)
        .await
        .unwrap();
    assert!(!row.to_lowercase().contains(&e[..8]), "email visible: {row}");
}

// Tests: DS-MGT-001 (management-api) [FR-MGT-003, FR-MGT-004, FR-SEC-001] (account gets md5-only realtime rows)
#[tokio::test]
async fn add_account_writes_md5_realtime_rows() {
    let Some(pool) = db().await else { return };
    let (h, _) = household(&pool).await;
    let a = accounts::add(&pool, h, Kind::Contact, &sip()).await.unwrap();
    assert!(crate::numbers::is_number(&a.number) && a.number.len() == 4);
    let c = accounts::issue_credentials(&pool, h, &a.number, &sip()).await.unwrap();
    let (auth_type, cred, plain): (String, String, Option<String>) =
        sqlx::query_as("SELECT auth_type::text, md5_cred, password FROM public.ps_auths WHERE id = $1")
            .bind(&a.number)
            .fetch_one(&pool)
            .await
            .unwrap();
    assert_eq!(auth_type, "md5");
    assert_eq!(cred, crypto::md5_cred(&a.number, "asterisk", &c.password));
    assert_eq!(plain, None);
    let callerid: String = sqlx::query_scalar("SELECT callerid FROM public.ps_endpoints WHERE id = $1")
        .bind(&a.number)
        .fetch_one(&pool)
        .await
        .unwrap();
    assert_eq!(callerid, format!("<{}>", a.number));
}

// Tests: DS-MGT-001 (management-api) [FR-MGT-007, FR-MGT-009, FR-MGT-010] (grants feed the views; targets must be callable)
#[tokio::test]
async fn grants_hotline_and_speed_dials() {
    let Some(pool) = db().await else { return };
    let (h, _) = household(&pool).await;
    let phone = accounts::add(&pool, h, Kind::Phone, &sip()).await.unwrap().number;
    let mum = accounts::add(&pool, h, Kind::Contact, &sip()).await.unwrap().number;

    assert!(accounts::set_hotline(&pool, h, &phone, Some(&mum)).await.is_err(), "not callable yet");
    accounts::set_grant(&pool, h, &phone, &mum, true, true).await.unwrap();
    accounts::set_hotline(&pool, h, &phone, Some(&mum)).await.unwrap();
    accounts::set_speed_dial(&pool, h, &phone, "1", &mum).await.unwrap();
    assert!(accounts::set_speed_dial(&pool, h, &phone, "112", &mum).await.is_err(), "emergency code");
    assert!(accounts::set_speed_dial(&pool, h, &mum, "1", &phone).await.is_err(), "contacts have no speed dials");

    let q = "SELECT count(*) FROM app.v_can_call WHERE caller = $1";
    assert_eq!(count(&pool, q, &phone).await, 1);
    // The callee's side is separate: mum hasn't allowed receiving from the phone yet.
    assert_eq!(count(&pool, "SELECT count(*) FROM app.v_can_receive WHERE callee = $1", &mum).await, 0);
    accounts::set_grant(&pool, h, &mum, &phone, true, true).await.unwrap();
    assert_eq!(count(&pool, "SELECT count(*) FROM app.v_can_receive WHERE callee = $1", &mum).await, 1);

    // The phone's list carries mum's side too, so the web app can set both sides of a direction.
    let g = accounts::grants(&pool, h, &phone).await.unwrap();
    let m = g.iter().find(|g| g.other == mum).unwrap();
    assert!(!m.linked && m.can_call && m.their_can_receive && m.their_can_call);
}

// Tests: DS-MGT-001 (management-api) [FR-MGT-007, FR-MGT-019] (no reach into another household)
#[tokio::test]
async fn households_are_isolated() {
    let Some(pool) = db().await else { return };
    let (h1, _) = household(&pool).await;
    let (h2, _) = household(&pool).await;
    let a1 = accounts::add(&pool, h1, Kind::Phone, &sip()).await.unwrap().number;
    let a2 = accounts::add(&pool, h2, Kind::Contact, &sip()).await.unwrap().number;
    assert!(matches!(accounts::set_grant(&pool, h1, &a1, &a2, true, true).await, Err(AppError::NotFound)), "unlinked");
    assert!(matches!(accounts::set_grant(&pool, h2, &a1, &a2, true, true).await, Err(AppError::NotFound)), "not owner");
    assert!(matches!(accounts::issue_credentials(&pool, h2, &a1, &sip()).await, Err(AppError::NotFound)));
    assert!(matches!(accounts::remove(&pool, h2, &a1).await, Err(AppError::NotFound)));
    assert!(accounts::grants(&pool, h1, &a1).await.unwrap().iter().all(|g| g.other != a2));
}

// Tests: DS-MGT-002 (data-model) [FR-MGT-005, FR-MGT-012] (removal drops realtime rows and references; number stays reserved)
#[tokio::test]
async fn removing_an_account() {
    let Some(pool) = db().await else { return };
    let (h, _) = household(&pool).await;
    let phone = accounts::add(&pool, h, Kind::Phone, &sip()).await.unwrap().number;
    let mum = accounts::add(&pool, h, Kind::Contact, &sip()).await.unwrap().number;
    accounts::set_grant(&pool, h, &phone, &mum, true, true).await.unwrap();
    accounts::set_hotline(&pool, h, &phone, Some(&mum)).await.unwrap();
    accounts::set_speed_dial(&pool, h, &phone, "2", &mum).await.unwrap();
    accounts::remove(&pool, h, &mum).await.unwrap();
    for t in ["ps_endpoints", "ps_auths", "ps_aors"] {
        assert_eq!(count(&pool, &format!("SELECT count(*) FROM public.{t} WHERE id = $1"), &mum).await, 0, "{t}");
    }
    assert_eq!(count(&pool, "SELECT count(*) FROM app.speed_dials WHERE phone_number = $1", &phone).await, 0);
    assert_eq!(count(&pool, "SELECT count(*) FROM app.accounts WHERE number = $1 AND hotline IS NULL", &phone).await, 1);
    assert_eq!(count(&pool, "SELECT count(*) FROM app.numbers WHERE number = $1", &mum).await, 1);
}

// Tests: DS-SEC-003 (account-data-protection) [FR-MGT-020, FR-MGT-021] (reset clears names, keeps routing, ends sessions)
#[tokio::test]
async fn reset_clears_names_only() {
    let Some(pool) = db().await else { return };
    let (h, e) = household(&pool).await;
    let phone = accounts::add(&pool, h, Kind::Phone, &sip()).await.unwrap().number;
    let mum = accounts::add(&pool, h, Kind::Contact, &sip()).await.unwrap().number;
    accounts::set_grant(&pool, h, &phone, &mum, true, false).await.unwrap();
    sqlx::query("INSERT INTO app.account_names (household_id, number, name_ct) VALUES ($1, $2, '\\x01')")
        .bind(h)
        .bind(&phone)
        .execute(&pool)
        .await
        .unwrap();
    let sessions = SessionStore::default();
    let cookie = sessions.create(Uuid::nil(), h, None);

    let r = admin::reset_parent(&pool, &PEPPER, &e, None).await.unwrap();
    assert_eq!(auth::setup_kind(&pool, &r.code).await.unwrap(), "reset");
    auth::complete_setup(&pool, &sessions, &r.code, "test password two").await.unwrap();

    assert!(sessions.get(&cookie).is_none());
    assert_eq!(count(&pool, "SELECT count(*) FROM app.account_names WHERE number = $1 AND name_ct IS NULL", &phone).await, 1);
    assert_eq!(count(&pool, "SELECT count(*) FROM app.v_can_call WHERE caller = $1", &phone).await, 1);
    assert!(auth::sign_in(&pool, &PEPPER, &e, PW).await.is_err());
    assert!(auth::sign_in(&pool, &PEPPER, &e, "test password two").await.unwrap().hk.is_some());
}

// Tests: DS-MGT-001 (management-api) [FR-MGT-023, FR-MGT-024] (household removal cascades; last parent stays)
#[tokio::test]
async fn removing_a_household() {
    let Some(pool) = db().await else { return };
    let (h, e) = household(&pool).await;
    let phone = accounts::add(&pool, h, Kind::Phone, &sip()).await.unwrap().number;
    assert!(matches!(admin::remove_parent(&pool, &PEPPER, &e, None).await, Err(AppError::Conflict("last_parent", _))));
    admin::remove_household(&pool, h, None).await.unwrap();
    assert_eq!(count(&pool, "SELECT count(*) FROM public.ps_endpoints WHERE id = $1", &phone).await, 0);
    assert_eq!(count(&pool, "SELECT count(*) FROM app.parents WHERE household_id::text = $1", &h.to_string()).await, 0);
    assert!(auth::sign_in(&pool, &PEPPER, &e, PW).await.is_err());
    assert!(matches!(admin::remove_household(&pool, h, None).await, Err(AppError::NotFound)));
}

// Tests: DS-MGT-001 (management-api) [FR-MGT-013, FR-MGT-014, FR-MGT-015, FR-MGT-018] (offer, view, accept once; both sides set)
#[tokio::test]
async fn share_link_links_two_households() {
    let Some(pool) = db().await else { return };
    let (h1, _) = household(&pool).await;
    let (h2, _) = household(&pool).await;
    let (h3, _) = household(&pool).await;
    let phone = accounts::add(&pool, h1, Kind::Phone, &sip()).await.unwrap().number;
    let gran = accounts::add(&pool, h2, Kind::Contact, &sip()).await.unwrap().number;

    assert!(matches!(links::make(&pool, h1, &phone, false, false).await, Err(AppError::BadRequest("no_direction", _))));
    assert!(matches!(links::make(&pool, h2, &phone, true, true).await, Err(AppError::NotFound)), "not owner");
    let made = links::make(&pool, h1, &phone, true, true).await.unwrap();

    assert!(matches!(links::view(&pool, h1, &made.code).await, Err(AppError::Conflict("own_household", _))));
    assert!(matches!(links::accept(&pool, h1, None, &made.code, &phone, (true, true), None).await, Err(AppError::Conflict("own_household", _))));
    let v = links::view(&pool, h2, &made.code).await.unwrap();
    assert!(v.number == phone && v.can_call && v.can_receive && v.accepted.is_none());

    // Only the offering household's side and the accepting one's chosen side are set.
    let a = links::accept(&pool, h2, None, &made.code.to_uppercase(), &gran, (true, false), None).await.unwrap();
    assert_eq!(a.mine, gran);
    let q = "SELECT count(*) FROM app.v_can_call WHERE caller = $1";
    assert_eq!(count(&pool, q, &phone).await, 1);
    assert_eq!(count(&pool, q, &gran).await, 1);
    assert_eq!(count(&pool, "SELECT count(*) FROM app.v_can_receive WHERE callee = $1", &gran).await, 0);

    // Used: gone for everyone but the household that accepted it, which can reopen it.
    assert!(matches!(links::accept(&pool, h3, None, &made.code, &gran, (true, true), None).await, Err(AppError::NotFound)));
    assert!(matches!(links::view(&pool, h3, &made.code).await, Err(AppError::NotFound)));
    assert_eq!(links::view(&pool, h2, &made.code).await.unwrap().accepted.unwrap().mine, gran);

    let l1 = links::list(&pool, h1).await.unwrap();
    let l2 = links::list(&pool, h2).await.unwrap();
    assert!(l1.len() == 1 && l1[0].mine == phone && l1[0].theirs == gran && !l1[0].i_call && l1[0].they_call);
    assert!(l2.len() == 1 && l2[0].mine == gran && l2[0].i_call && !l2[0].they_call);
    assert!(links::list(&pool, h3).await.unwrap().is_empty());

    // A second offer of the same pair is refused; an expired one reads as unknown.
    let again = links::make(&pool, h1, &phone, true, false).await.unwrap();
    assert!(matches!(links::accept(&pool, h2, None, &again.code, &gran, (true, true), None).await, Err(AppError::Conflict("already_linked", _))));
    sqlx::query("UPDATE app.share_links SET expires_at = now() - interval '1 second' WHERE token_hash = $1")
        .bind(&crypto::token_hash(&again.code).unwrap()[..])
        .execute(&pool)
        .await
        .unwrap();
    assert!(matches!(links::view(&pool, h2, &again.code).await, Err(AppError::NotFound)));
    assert!(matches!(links::view(&pool, h2, "not-a-code").await, Err(AppError::NotFound)));
}

// Tests: DS-MGT-002 (data-model) [FR-MGT-017] (either side removes a link; grants, speed dials and hotline across it go)
#[tokio::test]
async fn removing_a_link_clears_the_pair() {
    let Some(pool) = db().await else { return };
    let (h1, _) = household(&pool).await;
    let (h2, _) = household(&pool).await;
    let (h3, _) = household(&pool).await;
    let phone = accounts::add(&pool, h1, Kind::Phone, &sip()).await.unwrap().number;
    let gran = accounts::add(&pool, h2, Kind::Contact, &sip()).await.unwrap().number;
    let made = links::make(&pool, h1, &phone, true, true).await.unwrap();
    let a = links::accept(&pool, h2, None, &made.code, &gran, (true, true), None).await.unwrap();
    accounts::set_hotline(&pool, h1, &phone, Some(&gran)).await.unwrap();
    accounts::set_speed_dial(&pool, h1, &phone, "7", &gran).await.unwrap();

    assert!(matches!(links::remove(&pool, h3, a.link_id).await, Err(AppError::NotFound)), "not theirs");
    links::remove(&pool, h2, a.link_id).await.unwrap();
    let pair = "SELECT count(*) FROM app.grants WHERE owner_number = $1 OR other_number = $1";
    assert_eq!(count(&pool, pair, &phone).await, 0);
    assert_eq!(count(&pool, "SELECT count(*) FROM app.speed_dials WHERE phone_number = $1", &phone).await, 0);
    assert_eq!(count(&pool, "SELECT count(*) FROM app.accounts WHERE number = $1 AND hotline IS NULL", &phone).await, 1);
    assert!(links::list(&pool, h1).await.unwrap().is_empty());
    assert!(matches!(links::view(&pool, h2, &made.code).await, Err(AppError::NotFound)), "the used link goes with it");
    assert!(matches!(links::remove(&pool, h1, a.link_id).await, Err(AppError::NotFound)));
}

/// A household whose first parent has signed in: (household, its key).
async fn signed_in(pool: &PgPool) -> (Uuid, crypto::Key) {
    let (h, e) = household(pool).await;
    (h, auth::sign_in(pool, &PEPPER, &e, PW).await.unwrap().hk.unwrap())
}

// Tests: DS-SEC-003 (account-data-protection) [FR-MGT-019, FR-SEC-016] (names stored encrypted, bound to their row, own household only)
#[tokio::test]
async fn names_are_encrypted_and_scoped() {
    let Some(pool) = db().await else { return };
    let (h1, k1) = signed_in(&pool).await;
    let (h2, _) = signed_in(&pool).await;
    let phone = accounts::add(&pool, h1, Kind::Phone, &sip()).await.unwrap().number;
    let mum = accounts::add(&pool, h1, Kind::Contact, &sip()).await.unwrap().number;
    let other = accounts::add(&pool, h2, Kind::Contact, &sip()).await.unwrap().number;
    let c = &mut *pool.acquire().await.unwrap();

    names::set(c, h1, Some(&k1), &phone, Some("  Zebedee’s phone ")).await.unwrap();
    let n = names::list(&pool, h1, Some(&k1)).await.unwrap();
    assert!(!n.locked && n.names.get(&phone).map(String::as_str) == Some("Zebedee’s phone"));
    let raw: String = sqlx::query_scalar("SELECT encode(name_ct, 'escape') FROM app.account_names WHERE number = $1")
        .bind(&phone)
        .fetch_one(&pool)
        .await
        .unwrap();
    assert!(!raw.contains("Zebedee"), "name stored in plaintext");

    // A ciphertext moved to another row doesn't decrypt there.
    sqlx::query("INSERT INTO app.account_names (household_id, number, name_ct)
                 SELECT household_id, $2, name_ct FROM app.account_names WHERE number = $1")
        .bind(&phone)
        .bind(&mum)
        .execute(&pool)
        .await
        .unwrap();
    assert!(!names::list(&pool, h1, Some(&k1)).await.unwrap().names.contains_key(&mum));

    assert!(matches!(names::set(c, h1, Some(&k1), &other, Some("Nope")).await, Err(AppError::NotFound)), "not visible");
    assert!(matches!(names::set(c, h1, None, &phone, Some("Locked")).await, Err(AppError::Conflict("names_locked", _))));
    assert!(names::list(&pool, h1, None).await.unwrap().locked);
    for bad in ["   ", "a\nb", &"x".repeat(41)] {
        assert!(matches!(names::set(c, h1, Some(&k1), &phone, Some(bad)).await, Err(AppError::BadRequest("invalid_name", _))), "{bad:?}");
    }
    names::set(c, h1, Some(&k1), &phone, None).await.unwrap();
    assert!(!names::list(&pool, h1, Some(&k1)).await.unwrap().names.contains_key(&phone), "cleared");
    assert!(names::list(&pool, h2, None).await.unwrap().names.is_empty());
}

// Tests: DS-SEC-003 (account-data-protection) [FR-MGT-016] (accepting names the offered account; unlinking drops that name)
#[tokio::test]
async fn share_link_name_follows_the_link() {
    let Some(pool) = db().await else { return };
    let (h1, k1) = signed_in(&pool).await;
    let (h2, k2) = signed_in(&pool).await;
    let phone = accounts::add(&pool, h1, Kind::Phone, &sip()).await.unwrap().number;
    let gran = accounts::add(&pool, h2, Kind::Contact, &sip()).await.unwrap().number;
    let c = &mut *pool.acquire().await.unwrap();
    names::set(c, h1, Some(&k1), &phone, Some("Mia")).await.unwrap();
    names::set(c, h2, Some(&k2), &gran, Some("Gran")).await.unwrap();

    let made = links::make(&pool, h1, &phone, true, true).await.unwrap();
    assert!(matches!(
        links::accept(&pool, h2, Some(&k2), &made.code, &gran, (true, true), Some("\u{7}")).await,
        Err(AppError::BadRequest("invalid_name", _))
    ));
    assert!(links::list(&pool, h2).await.unwrap().is_empty(), "a bad name links nothing");
    let a = links::accept(&pool, h2, Some(&k2), &made.code, &gran, (true, true), Some("Mia (Sam’s)")).await.unwrap();
    assert!(a.named);
    assert_eq!(names::list(&pool, h2, Some(&k2)).await.unwrap().names.get(&phone).unwrap(), "Mia (Sam’s)");
    // h1's own name for its phone is its own business.
    assert_eq!(names::list(&pool, h1, Some(&k1)).await.unwrap().names.get(&phone).unwrap(), "Mia");
    names::set(c, h1, Some(&k1), &gran, Some("Sam’s gran")).await.unwrap();

    links::remove(&pool, h1, a.link_id).await.unwrap();
    let n1 = names::list(&pool, h1, Some(&k1)).await.unwrap().names;
    let n2 = names::list(&pool, h2, Some(&k2)).await.unwrap().names;
    assert!(!n1.contains_key(&gran) && n1.contains_key(&phone));
    assert!(!n2.contains_key(&phone) && n2.contains_key(&gran));
}

// Tests: DS-SEC-002 (tls-front-door) [FR-SEC-004] (turned off: no registration, no calls; on again restores both)
#[tokio::test]
async fn turning_an_account_off_refuses_registration_and_calls() {
    let Some(pool) = db().await else { return };
    let (h, _) = household(&pool).await;
    let (other, _) = household(&pool).await;
    let phone = accounts::add(&pool, h, accounts::Kind::Phone, &sip()).await.unwrap();
    let max = |n: String| {
        let pool = pool.clone();
        async move {
            sqlx::query_scalar::<_, i32>("SELECT max_contacts FROM public.ps_aors WHERE id = $1")
                .bind(n)
                .fetch_one(&pool)
                .await
                .unwrap()
        }
    };
    let visible = |n: String| {
        let pool = pool.clone();
        async move {
            sqlx::query_scalar::<_, i64>("SELECT count(*) FROM app.v_kind WHERE number = $1")
                .bind(n)
                .fetch_one(&pool)
                .await
                .unwrap()
        }
    };
    assert_eq!((max(phone.number.clone()).await, visible(phone.number.clone()).await), (1, 1));

    // Another household can't, whatever the number.
    assert!(matches!(
        accounts::set_enabled(&pool, other, &phone.number, false).await,
        Err(crate::error::AppError::NotFound)
    ));
    assert_eq!(max(phone.number.clone()).await, 1);

    accounts::set_enabled(&pool, h, &phone.number, false).await.unwrap();
    assert_eq!((max(phone.number.clone()).await, visible(phone.number.clone()).await), (0, 0));

    admin::set_account_enabled(&pool, &phone.number, true, None).await.unwrap();
    assert_eq!((max(phone.number.clone()).await, visible(phone.number.clone()).await), (1, 1));
}

// Tests: DS-SEC-002 (tls-front-door) [FR-SEC-008, FR-SEC-010] (internet mode: new and existing endpoints on TLS with SRTP)
#[tokio::test]
async fn endpoints_follow_the_sip_mode() {
    use crate::config::SipMode;
    let Some(pool) = db().await else { return };
    let (h, _) = household(&pool).await;
    let phone = accounts::add(&pool, h, accounts::Kind::Phone, &sip()).await.unwrap();
    let row = |n: String| {
        let pool = pool.clone();
        async move {
            sqlx::query_as::<_, (Option<String>, String, String)>(
                "SELECT transport, media_encryption::text, media_encryption_optimistic::text
                   FROM public.ps_endpoints WHERE id = $1",
            )
            .bind(n)
            .fetch_one(&pool)
            .await
            .unwrap()
        }
    };
    assert_eq!(row(phone.number.clone()).await, (None, "no".into(), "no".into()));

    let net = SipArgs::test(SipMode::Internet, false);
    assert!(accounts::sync_endpoints(&pool, &net).await.unwrap() >= 1);
    assert_eq!(row(phone.number.clone()).await, (Some("transport-tls".into()), "sdes".into(), "no".into()));
    let fresh = accounts::add(&pool, h, accounts::Kind::Contact, &net).await.unwrap();
    assert_eq!(row(fresh.number.clone()).await, (Some("transport-tls".into()), "sdes".into(), "no".into()));

    // Back to lan for the other tests sharing this database.
    accounts::sync_endpoints(&pool, &sip()).await.unwrap();
    assert_eq!(row(fresh.number).await, (None, "no".into(), "no".into()));
}

// Tests: DS-MGT-002 (data-model) [FR-CAL-002, FR-CAL-025] (a database restored without its roles gets the dialplan role and grants back, the missed-call functions included)
#[tokio::test]
async fn dialplan_role_is_remade_after_a_restore_without_roles() {
    let Some(pool) = db().await else { return };
    let args = crate::config::DialplanArgs { dialplan_db_password: Some("ab".repeat(24)), wg_db_password: None };
    let exists = || async {
        sqlx::query_as::<_, (bool, bool, bool, bool, bool)>(
            "SELECT r.rolcanlogin,
                    has_table_privilege('chalkphone_dialplan', 'app.v_can_call', 'SELECT'),
                    has_table_privilege('chalkphone_dialplan', 'app.accounts', 'SELECT'),
                    has_function_privilege('chalkphone_dialplan', 'app.note_missed(text, text)', 'EXECUTE')
                      AND has_function_privilege('chalkphone_dialplan', 'app.clear_missed(text, text)', 'EXECUTE')
                      AND has_function_privilege('chalkphone_dialplan', 'app.take_missed(text)', 'EXECUTE'),
                    has_table_privilege('chalkphone_dialplan', 'app.missed_calls', 'SELECT')
               FROM pg_roles r WHERE r.rolname = 'chalkphone_dialplan'",
        )
        .fetch_optional(&pool)
        .await
        .unwrap()
    };
    // What a plain pg_dump restore into a fresh server leaves: the migration marked as run, no role.
    sqlx::query("DROP OWNED BY chalkphone_dialplan").execute(&pool).await.unwrap();
    sqlx::query("DROP ROLE chalkphone_dialplan").execute(&pool).await.unwrap();
    assert_eq!(exists().await, None);
    crate::enable_dialplan_login(&pool, &args).await.unwrap();
    let want = Some((true, true, false, true, false));
    assert_eq!(exists().await, want, "logs in, reads the views, runs the missed-call functions, not the tables");
    crate::enable_dialplan_login(&pool, &args).await.unwrap(); // and again at the next start
    assert_eq!(exists().await, want);
}

// Tests: DS-CAL-001 (dialplan) [FR-CAL-024] (the server side: a call whose audio stops is hung up, every endpoint has rtp_timeout 30)
#[tokio::test]
async fn every_endpoint_hangs_up_on_silent_media() {
    let Some(pool) = db().await else { return };
    let (h, _) = household(&pool).await;
    let phone = accounts::add(&pool, h, Kind::Phone, &sip()).await.unwrap();
    let t: Option<i32> = sqlx::query_scalar("SELECT rtp_timeout FROM public.ps_endpoints WHERE id = $1")
        .bind(&phone.number)
        .fetch_one(&pool)
        .await
        .unwrap();
    assert_eq!(t, Some(30));
    let unset: i64 = sqlx::query_scalar(
        "SELECT count(*) FROM public.ps_endpoints WHERE id IN (SELECT number FROM app.accounts) AND rtp_timeout IS NULL",
    )
    .fetch_one(&pool)
    .await
    .unwrap();
    assert_eq!(unset, 0, "the migration set it on existing endpoints");
}

// Tests: DS-MGT-001 (management-api) [FR-SEC-021] (the 11th failed sign-in from an address gets 429 with Retry-After, before any password check)
#[tokio::test]
async fn sign_in_is_throttled_per_address_behind_the_proxy() {
    use axum::extract::ConnectInfo;
    use tower::ServiceExt;
    let Some(pool) = db().await else { return };
    let state = crate::http::AppState {
        pool,
        pepper: std::sync::Arc::new(zeroize::Zeroizing::new(PEPPER)),
        sip: std::sync::Arc::new(sip()),
        ca: None,
        sessions: Default::default(),
        secure_cookie: false,
        guard: Default::default(),
        public_url: "https://phones.example".into(),
    };
    let app = crate::http::router(state, None);
    let try_sign_in = |client: &'static str| {
        let app = app.clone();
        async move {
            let mut req = axum::http::Request::post("/api/session")
                .header("content-type", "application/json")
                .header("x-forwarded-for", client)
                .body(axum::body::Body::from(format!(r#"{{"email":"{}","password":"wrong password"}}"#, email())))
                .unwrap();
            req.extensions_mut().insert(ConnectInfo(std::net::SocketAddr::from(([127, 0, 0, 1], 40000))));
            app.oneshot(req).await.unwrap()
        }
    };
    for _ in 0..crate::guard::PER_ADDRESS {
        assert_eq!(try_sign_in("203.0.113.77").await.status(), axum::http::StatusCode::BAD_REQUEST);
    }
    let res = try_sign_in("203.0.113.77").await;
    assert_eq!(res.status(), axum::http::StatusCode::TOO_MANY_REQUESTS);
    assert!(res.headers()["retry-after"].to_str().unwrap().parse::<u64>().unwrap() > 0);
    assert_eq!(try_sign_in("203.0.113.78").await.status(), axum::http::StatusCode::BAD_REQUEST, "another client is unaffected");
}

fn tunnel_sip() -> SipArgs {
    SipArgs {
        wg_subnet: Some(crate::config::parse_subnet("10.99.0.0/16").unwrap()),
        wg_endpoint: Some("vpn.example:51820".into()),
        ..SipArgs::test(crate::config::SipMode::Internet, false)
    }
}

async fn publish_server_key(pool: &PgPool) {
    let k = crate::wg::key_pair();
    sqlx::query("SELECT app.wg_set_server_key($1)").bind(&k.public).execute(pool).await.unwrap();
}

// Tests: DS-SEC-004 (wireguard) [FR-SEC-022] (contacts' endpoints only from the tunnel, phones' never from it)
#[tokio::test]
async fn endpoints_take_the_tunnel_lists() {
    let Some(pool) = db().await else { return };
    let (h, _) = household(&pool).await;
    let net = tunnel_sip();
    let lists = |n: String| {
        let pool = pool.clone();
        async move {
            sqlx::query_as::<_, (Option<String>, Option<String>, Option<String>)>(
                "SELECT transport, deny, permit FROM public.ps_endpoints WHERE id = $1",
            )
            .bind(n)
            .fetch_one(&pool)
            .await
            .unwrap()
        }
    };
    let c = accounts::add(&pool, h, Kind::Contact, &net).await.unwrap();
    let p = accounts::add(&pool, h, Kind::Phone, &net).await.unwrap();
    assert_eq!(
        lists(c.number).await,
        (Some("transport-wg".into()), Some("0.0.0.0/0.0.0.0,::/0".into()), Some("10.99.0.0/16".into()))
    );
    assert_eq!(lists(p.number).await, (Some("transport-tls".into()), Some("10.99.0.0/16".into()), None));
}

// Tests: DS-SEC-004 (wireguard) [FR-SEC-023] (only the public key is kept; again replaces it; off or removed closes it)
#[tokio::test]
async fn contact_tunnels() {
    let Some(pool) = db().await else { return };
    publish_server_key(&pool).await;
    let (h, _) = household(&pool).await;
    let (other, _) = household(&pool).await;
    let net = tunnel_sip();
    let c = accounts::add(&pool, h, Kind::Contact, &net).await.unwrap();
    let phone = accounts::add(&pool, h, Kind::Phone, &net).await.unwrap();

    let t = crate::wg::make_tunnel(&pool, h, &c.number, &net).await.unwrap();
    let private = t.config.lines().find_map(|l| l.strip_prefix("PrivateKey = ")).unwrap().to_string();
    let stored: (String, String) =
        sqlx::query_as("SELECT public_key, host(address) FROM app.wg_peers WHERE number = $1").bind(&c.number).fetch_one(&pool).await.unwrap();
    assert_eq!(stored.1, t.address);
    assert_ne!(stored.0, private);
    let anywhere: i64 = sqlx::query_scalar("SELECT count(*) FROM app.wg_peers WHERE public_key = $1 OR host(address) = $1")
        .bind(&private)
        .fetch_one(&pool)
        .await
        .unwrap();
    assert_eq!(anywhere, 0);
    let in_view = |key: String| {
        let pool = pool.clone();
        async move {
            sqlx::query_scalar::<_, i64>("SELECT count(*) FROM app.v_wg_peers WHERE public_key = $1")
                .bind(key)
                .fetch_one(&pool)
                .await
                .unwrap()
        }
    };
    assert_eq!(in_view(stored.0.clone()).await, 1);

    // Again: same address, new key; the old key leaves the interface.
    let again = crate::wg::make_tunnel(&pool, h, &c.number, &net).await.unwrap();
    assert_eq!(again.address, t.address);
    assert_eq!(in_view(stored.0.clone()).await, 0);
    let key2: String = sqlx::query_scalar("SELECT public_key FROM app.wg_peers WHERE number = $1").bind(&c.number).fetch_one(&pool).await.unwrap();

    // Only the household's own contacts, and never a phone.
    assert!(matches!(crate::wg::make_tunnel(&pool, other, &c.number, &net).await, Err(AppError::NotFound)));
    assert!(matches!(crate::wg::make_tunnel(&pool, h, &phone.number, &net).await, Err(AppError::NotFound)));
    assert!(matches!(crate::wg::make_tunnel(&pool, h, &c.number, &sip()).await, Err(AppError::Conflict("no_tunnel", _))));

    // Turned off: out of the view; on again: back. Removed: gone.
    accounts::set_enabled(&pool, h, &c.number, false).await.unwrap();
    assert_eq!(in_view(key2.clone()).await, 0);
    accounts::set_enabled(&pool, h, &c.number, true).await.unwrap();
    assert_eq!(in_view(key2.clone()).await, 1);
    accounts::remove(&pool, h, &c.number).await.unwrap();
    assert_eq!(in_view(key2).await, 0);
}

// Tests: DS-SEC-004 (wireguard) [FR-SEC-012] (Linphone's link works once; the SIP password is made at the fetch)
#[tokio::test]
async fn linphone_settings_link_works_once() {
    let Some(pool) = db().await else { return };
    let (h, _) = household(&pool).await;
    let net = tunnel_sip();
    let c = accounts::add(&pool, h, Kind::Contact, &net).await.unwrap();
    let cred = || async {
        sqlx::query_scalar::<_, String>("SELECT md5_cred FROM public.ps_auths WHERE id = $1").bind(&c.number).fetch_one(&pool).await.unwrap()
    };
    let before = cred().await;
    let link = crate::wg::make_settings_link(&pool, h, &c.number, &net, "https://phones.example").await.unwrap();
    let token = link.url.rsplit('/').next().unwrap().to_string();
    assert!(link.url.starts_with("https://phones.example/p/"));
    assert_eq!(cred().await, before, "making the link issues nothing yet");

    let xml = crate::wg::fetch_settings(&pool, &token, &net).await.unwrap().expect("first fetch");
    let pw = xml.split(r#"name="passwd" overwrite="true">"#).nth(1).unwrap().split('<').next().unwrap();
    assert_eq!(cred().await, crypto::md5_cred(&c.number, "asterisk", pw));
    assert!(crate::wg::fetch_settings(&pool, &token, &net).await.unwrap().is_none(), "second fetch");
    assert!(crate::wg::fetch_settings(&pool, "nonsense", &net).await.unwrap().is_none());

    // A newer link replaces an unused one; an expired one doesn't work; nor does a turned-off contact's.
    let a = crate::wg::make_settings_link(&pool, h, &c.number, &net, "https://x").await.unwrap();
    let b = crate::wg::make_settings_link(&pool, h, &c.number, &net, "https://x").await.unwrap();
    let tok = |u: &str| u.rsplit('/').next().unwrap().to_string();
    assert!(crate::wg::fetch_settings(&pool, &tok(&a.url), &net).await.unwrap().is_none());
    sqlx::query("UPDATE app.provisioning_tokens SET expires_at = now() - interval '1 second' WHERE number = $1")
        .bind(&c.number)
        .execute(&pool)
        .await
        .unwrap();
    assert!(crate::wg::fetch_settings(&pool, &tok(&b.url), &net).await.unwrap().is_none());
    let d = crate::wg::make_settings_link(&pool, h, &c.number, &net, "https://x").await.unwrap();
    accounts::set_enabled(&pool, h, &c.number, false).await.unwrap();
    assert!(crate::wg::fetch_settings(&pool, &tok(&d.url), &net).await.unwrap().is_none());

    let st = crate::wg::tunnel_status(&pool, h, &c.number).await.unwrap();
    assert!(st.settings_fetched_at.is_some() && st.address.is_none() && !st.registered);

    // Internet mode without a tunnel: no link to make.
    let bare = SipArgs::test(crate::config::SipMode::Internet, false);
    assert!(matches!(
        crate::wg::make_settings_link(&pool, h, &c.number, &bare, "https://x").await,
        Err(AppError::Conflict("no_tunnel", _))
    ));
}

// Tests: DS-SEC-004 (wireguard) [FR-SEC-022] (the wireguard service's role reads the peer view only)
#[tokio::test]
async fn wireguard_role_reads_the_view_only() {
    let Some(pool) = db().await else { return };
    let args = crate::config::DialplanArgs { dialplan_db_password: Some("ab".repeat(24)), wg_db_password: Some("cd".repeat(24)) };
    crate::enable_dialplan_login(&pool, &args).await.unwrap();
    let (login, view, peers, accts, f1, f2): (bool, bool, bool, bool, bool, bool) = sqlx::query_as(
        "SELECT r.rolcanlogin,
                has_table_privilege('chalkphone_wg', 'app.v_wg_peers', 'SELECT'),
                has_table_privilege('chalkphone_wg', 'app.wg_peers', 'SELECT'),
                has_table_privilege('chalkphone_wg', 'app.accounts', 'SELECT'),
                has_function_privilege('chalkphone_wg', 'app.wg_set_server_key(text)', 'EXECUTE'),
                has_function_privilege('chalkphone_dialplan', 'app.wg_set_handshake(text, timestamptz)', 'EXECUTE')
           FROM pg_roles r WHERE r.rolname = 'chalkphone_wg'",
    )
    .fetch_one(&pool)
    .await
    .unwrap();
    assert_eq!((login, view, peers, accts, f1, f2), (true, true, false, false, true, false));
}

// Tests: DS-SEC-004 (wireguard) [FR-MGT-006] (the tunnel file downloads as ChalkPhone-<number>.conf, never cached)
#[tokio::test]
async fn tunnel_file_downloads_under_its_name() {
    use axum::extract::ConnectInfo;
    use tower::ServiceExt;
    let Some(pool) = db().await else { return };
    publish_server_key(&pool).await;
    let (h, e) = household(&pool).await;
    let c = accounts::add(&pool, h, Kind::Contact, &tunnel_sip()).await.unwrap();
    let state = crate::http::AppState {
        pool,
        pepper: std::sync::Arc::new(zeroize::Zeroizing::new(PEPPER)),
        sip: std::sync::Arc::new(tunnel_sip()),
        ca: None,
        sessions: Default::default(),
        secure_cookie: false,
        guard: Default::default(),
        public_url: "https://phones.example".into(),
    };
    let app = crate::http::router(state, None);
    let send = |req: axum::http::Request<axum::body::Body>| {
        let app = app.clone();
        let mut req = req;
        req.extensions_mut().insert(ConnectInfo(std::net::SocketAddr::from(([127, 0, 0, 1], 40000))));
        async move { app.oneshot(req).await.unwrap() }
    };
    let signed_in = send(
        axum::http::Request::post("/api/session")
            .header("content-type", "application/json")
            .body(axum::body::Body::from(format!(r#"{{"email":"{e}","password":"{PW}"}}"#)))
            .unwrap(),
    )
    .await;
    assert!(signed_in.status().is_success());
    let cookie = signed_in.headers()["set-cookie"].to_str().unwrap().split(';').next().unwrap().to_string();
    // A browser form post: no JSON, the session cookie only.
    let res = send(
        axum::http::Request::post(format!("/api/contacts/{}/tunnel/conf", c.number))
            .header("cookie", &cookie)
            .header("content-type", "application/x-www-form-urlencoded")
            .body(axum::body::Body::empty())
            .unwrap(),
    )
    .await;
    assert_eq!(res.status(), axum::http::StatusCode::OK);
    let hd = res.headers();
    assert_eq!(hd["content-disposition"], format!("attachment; filename=\"ChalkPhone-{}.conf\"", c.number).as_str());
    assert_eq!(hd["cache-control"], "no-store");
    assert_eq!(hd["content-type"], "application/octet-stream");
    let body = axum::body::to_bytes(res.into_body(), 4096).await.unwrap();
    assert!(String::from_utf8(body.to_vec()).unwrap().starts_with("[Interface]\nPrivateKey = "));
    // Without the session: refused.
    let anon = send(
        axum::http::Request::post(format!("/api/contacts/{}/tunnel/conf", c.number)).body(axum::body::Body::empty()).unwrap(),
    )
    .await;
    assert_eq!(anon.status(), axum::http::StatusCode::UNAUTHORIZED);
}

// Tests: DS-MGT-001 (management-api) [FR-MGT-003] (registered while Asterisk holds an unexpired registration)
// Tests: DS-MGT-001 (management-api) [FR-PHN-029] (the firmware version from a live ChalkPhone User-Agent, else none)
#[tokio::test]
async fn phones_show_whether_they_are_registered() {
    let Some(pool) = db().await else { return };
    let (h, _) = household(&pool).await;
    let p = accounts::add(&pool, h, Kind::Phone, &sip()).await.unwrap();
    let get = || async { accounts::list(&pool, h, Kind::Phone).await.unwrap().into_iter().find(|a| a.number == p.number).unwrap() };
    let registered = || async { get().await.registered };
    assert!(!registered().await);
    assert_eq!(get().await.firmware, None);
    let id = format!("{};@test", p.number);
    sqlx::query(
        "INSERT INTO public.ps_contacts (id, uri, expiration_time, endpoint, user_agent)
         VALUES ($1, 'sip:x@192.0.2.9', extract(epoch FROM now())::bigint + 300, $2, 'ChalkPhone/5506b1a')",
    )
    .bind(&id)
    .bind(&p.number)
    .execute(&pool)
    .await
    .unwrap();
    assert!(registered().await);
    assert_eq!(get().await.firmware.as_deref(), Some("5506b1a"));
    for other in ["ChalkPhone/0.2 extra", "Linphone/5.2", "ChalkPhone/", "chalkphone/5506b1a"] {
        sqlx::query("UPDATE public.ps_contacts SET user_agent = $2 WHERE id = $1")
            .bind(&id)
            .bind(other)
            .execute(&pool)
            .await
            .unwrap();
        assert_eq!(get().await.firmware, None, "{other}");
    }
    sqlx::query("UPDATE public.ps_contacts SET expiration_time = extract(epoch FROM now())::bigint - 1 WHERE id = $1")
        .bind(&id)
        .execute(&pool)
        .await
        .unwrap();
    assert!(!registered().await, "an expired registration doesn't count");
    assert_eq!(get().await.firmware, None);
    sqlx::query("DELETE FROM public.ps_contacts WHERE id = $1").bind(&id).execute(&pool).await.unwrap();
}

// Tests: DS-MGT-002 (data-model) [FR-CAL-025, FR-CAL-028] (one missed caller per phone: newest wins, a callback takes it, an answered call clears it, 7 days at most)
#[tokio::test]
async fn missed_calls_keep_one_and_clear() {
    let Some(pool) = db().await else { return };
    let (h, _) = household(&pool).await;
    let phone = accounts::add(&pool, h, Kind::Phone, &sip()).await.unwrap().number;
    let a = accounts::add(&pool, h, Kind::Contact, &sip()).await.unwrap().number;
    let b = accounts::add(&pool, h, Kind::Phone, &sip()).await.unwrap().number;
    let one = |sql: &'static str, x: String, y: String| {
        let pool = pool.clone();
        async move { sqlx::query_scalar::<_, Option<String>>(sql).bind(x).bind(y).fetch_one(&pool).await.unwrap() }
    };
    let note = |p: &str, c: &str| one("SELECT app.note_missed($1, $2)", p.into(), c.into());
    let clear = |p: &str, c: &str| one("SELECT app.clear_missed($1, $2)", p.into(), c.into());
    let take = |p: &str| {
        let pool = pool.clone();
        let p = p.to_owned();
        async move {
            sqlx::query_scalar::<_, Option<String>>("SELECT app.take_missed($1)").bind(p).fetch_optional(&pool).await.unwrap().flatten()
        }
    };
    let caller = |p: &str| {
        let pool = pool.clone();
        let p = p.to_owned();
        async move {
            sqlx::query_scalar::<_, String>("SELECT caller_number FROM app.missed_calls WHERE phone_number = $1")
                .bind(p).fetch_optional(&pool).await.unwrap()
        }
    };

    assert_eq!(take(&phone).await, None, "nothing missed yet");
    note(&phone, &a).await;
    note(&phone, &b).await;
    assert_eq!(caller(&phone).await.as_deref(), Some(b.as_str()), "the newest replaces the older");
    clear(&phone, &a).await;
    assert!(caller(&phone).await.is_some(), "an answered call with someone else clears nothing");
    clear(&phone, &b).await;
    assert!(caller(&phone).await.is_none(), "an answered call with that caller clears it");

    note(&phone, &a).await;
    assert_eq!(take(&phone).await.as_deref(), Some(a.as_str()), "a callback reaches the caller");
    assert!(caller(&phone).await.is_none(), "and clears it, answered or not");

    note(&a, &phone).await;
    assert!(caller(&a).await.is_none(), "only a phone has missed calls");
    note(&phone, &phone).await;
    assert!(caller(&phone).await.is_none(), "not from itself");

    note(&phone, &a).await;
    sqlx::query("UPDATE app.missed_calls SET at = now() - interval '8 days' WHERE phone_number = $1")
        .bind(&phone).execute(&pool).await.unwrap();
    assert!(crate::missed::purge(&pool).await.unwrap() >= 1);
    assert!(caller(&phone).await.is_none(), "older than 7 days is deleted");
    note(&phone, &a).await;
    sqlx::query("UPDATE app.missed_calls SET at = now() - interval '8 days' WHERE phone_number = $1")
        .bind(&phone).execute(&pool).await.unwrap();
    assert_eq!(take(&phone).await, None, "a callback never reaches a caller older than 7 days");

    note(&phone, &a).await;
    accounts::remove(&pool, h, &a).await.unwrap();
    assert!(caller(&phone).await.is_none(), "deleting the caller deletes the record");
}

// Tests: DS-CAL-001 (dialplan) [FR-CAL-026, FR-CAL-027] (phones get their missed-call mailbox and PAI; contacts don't)
#[tokio::test]
async fn phones_get_a_missed_call_mailbox() {
    let Some(pool) = db().await else { return };
    let (h, _) = household(&pool).await;
    let phone = accounts::add(&pool, h, Kind::Phone, &sip()).await.unwrap().number;
    let contact = accounts::add(&pool, h, Kind::Contact, &sip()).await.unwrap().number;
    let row = |n: String| {
        let pool = pool.clone();
        async move {
            sqlx::query_as::<_, (Option<String>, Option<String>, Option<String>, Option<String>, Option<String>)>(
                "SELECT mailboxes, voicemail_extension, aggregate_mwi::text, send_pai::text, trust_id_outbound::text
                   FROM public.ps_endpoints WHERE id = $1",
            )
            .bind(n).fetch_one(&pool).await.unwrap()
        }
    };
    let want = (Some(format!("{phone}-missed@chalkphone")), Some(format!("{phone}-missed")), Some("no".into()), Some("yes".into()), Some("yes".into()));
    assert_eq!(row(phone.clone()).await, want);
    assert_eq!(row(contact.clone()).await.0, None);
    sqlx::query("UPDATE public.ps_endpoints SET mailboxes = NULL, voicemail_extension = NULL, send_pai = NULL WHERE id = $1")
        .bind(&phone).execute(&pool).await.unwrap();
    assert!(accounts::sync_endpoints(&pool, &sip()).await.unwrap() >= 1);
    assert_eq!(row(phone).await, want, "set again at each start");
}
