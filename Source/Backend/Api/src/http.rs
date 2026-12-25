//! Parents' HTTP API (management-api §3). Routes are thin: resolve the signed-in parent, call a service.

use std::sync::Arc;

use axum::extract::{FromRef, FromRequestParts, Path, State};
use axum::http::header::{CACHE_CONTROL, CONTENT_TYPE, COOKIE, SET_COOKIE};
use axum::http::request::Parts;
use axum::http::{HeaderMap, HeaderValue, StatusCode};
use axum::response::{IntoResponse, Response};
use axum::routing::{any, get, post, put};
use tower::Layer;
use tower_http::services::{ServeDir, ServeFile};
use axum::{Json, Router};
use serde::Deserialize;
use serde_json::json;
use sqlx::PgPool;
use uuid::Uuid;
use zeroize::Zeroizing;

use crate::accounts::{self, Kind};
use crate::guard::{ClientIp, Guard};
use crate::{auth, crypto, links, names, wg};
use crate::config::SipArgs;
use crate::error::{ApiJson, AppError, AppResult};
use crate::session::{self, SessionStore};

#[derive(Clone)]
pub struct AppState {
    pub pool: PgPool,
    pub pepper: Arc<Zeroizing<[u8; 32]>>,
    pub sip: Arc<SipArgs>,
    /// The phone CA, when installed: signs phones' certificates during setup.
    pub ca: Option<Arc<crate::pki::Ca>>,
    pub sessions: Arc<SessionStore>,
    /// Adds `Secure` to the session cookie, and HSTS, when parents reach the app over HTTPS.
    pub secure_cookie: bool,
    /// Limits on sign-in and first-login codes (guard.rs).
    pub guard: Arc<Guard>,
    /// PUBLIC_URL, for links the server hands out (Linphone's settings link).
    pub public_url: Arc<str>,
}

impl FromRef<AppState> for PgPool {
    fn from_ref(s: &AppState) -> Self {
        s.pool.clone()
    }
}

/// The API under `/api`; anything else is the web app, when `static_dir` is set. Unknown files fall back to
/// `index.html`, so the app's own routes (`/phones/4821`, `/welcome/<code>`) load it.
// Verifies: DS-MGT-003 (web-app) [FR-MGT-001] (one service serves the API and the web app)
pub fn router(state: AppState, static_dir: Option<&std::path::Path>) -> Router {
    let api = Router::new()
        .route("/api/health", get(|| async { "ok" }))
        .route("/api/session", post(sign_in).delete(sign_out))
        .route("/api/first-login/{token}", get(setup_kind).post(complete_setup))
        .route("/api/phones", get(list_phones).post(add_phone))
        .route("/api/contacts", get(list_contacts).post(add_contact))
        .route("/api/accounts/{number}", axum::routing::patch(patch_account).delete(remove_account))
        .route("/api/accounts/{number}/credentials", post(issue_credentials))
        .route("/api/accounts/{number}/enabled", put(set_enabled))
        .route("/api/accounts/{number}/grants", get(list_grants))
        .route("/api/accounts/{number}/grants/{other}", put(set_grant))
        .route("/api/phones/{number}/certificate", post(sign_certificate))
        .route("/api/phones/{number}/speed-dials", get(list_speed_dials))
        .route("/api/phones/{number}/speed-dials/{code}", put(set_speed_dial).delete(clear_speed_dial))
        .route("/api/share-links", post(make_share_link))
        .route("/api/share-links/{token}", get(view_share_link))
        .route("/api/share-links/{token}/accept", post(accept_share_link))
        .route("/api/links", get(list_links))
        .route("/api/links/{id}", axum::routing::delete(remove_link))
        .route("/api/sip-server", get(sip_server))
        .route("/api/names", get(list_names))
        .route("/api/names/{number}", put(set_name).delete(clear_name))
        .route("/api/contacts/{number}/tunnel", get(tunnel_status).post(make_tunnel))
        .route("/api/contacts/{number}/tunnel/conf", post(make_tunnel_file))
        .route("/api/contacts/{number}/provisioning", post(make_settings_link))
        .route("/p/{token}", get(fetch_settings))
        .route("/api/{*rest}", any(|| async { AppError::NotFound }));
    let hsts = state.secure_cookie;
    let api = api.with_state(state);
    let app = match static_dir {
        Some(dir) => api.fallback_service(
            axum::middleware::from_fn(cache_headers)
                .layer(ServeDir::new(dir).fallback(ServeFile::new(dir.join("index.html")))),
        ),
        None => api.fallback(|| async { AppError::NotFound }),
    };
    app.layer(axum::middleware::from_fn(move |req, next| security_headers(req, next, hsts)))
}

/// What the browser may do with our pages (management-api §5). Scripts, styles and requests come only from this
/// origin (the build has no inline script or style; fonts are inlined as `data:`); nothing may frame the app;
/// Web Serial stays allowed for phone setup and every other device permission is off. Caddy sets the same with
/// `?`, so these win. HSTS only when the app is served over HTTPS.
const CSP: &str = "default-src 'self'; script-src 'self'; style-src 'self'; img-src 'self' data:; font-src 'self' data:; \
                   connect-src 'self'; object-src 'none'; base-uri 'none'; form-action 'self'; frame-ancestors 'none'";
const PERMISSIONS: &str = "serial=(self), camera=(), microphone=(), geolocation=(), usb=(), hid=(), bluetooth=(), \
                           payment=(), display-capture=()";

// Verifies: DS-MGT-001 (management-api) [FR-SEC-021] (security headers on every response)
async fn security_headers(req: axum::extract::Request, next: axum::middleware::Next, hsts: bool) -> Response {
    let mut res = next.run(req).await;
    let h = res.headers_mut();
    let set = |h: &mut HeaderMap, k: &'static str, v: &'static str| {
        h.insert(axum::http::HeaderName::from_static(k), HeaderValue::from_static(v));
    };
    set(h, "content-security-policy", CSP);
    set(h, "permissions-policy", PERMISSIONS);
    set(h, "x-content-type-options", "nosniff");
    set(h, "referrer-policy", "no-referrer");
    set(h, "x-frame-options", "DENY");
    set(h, "cross-origin-opener-policy", "same-origin");
    if hsts {
        set(h, "strict-transport-security", "max-age=31536000");
    }
    res
}

/// Vite names the files under `/assets/` by content hash, so they never change and can be cached for a year.
/// Everything else, `index.html` above all however it was reached (`/`, `/index.html`, a deep link), is
/// revalidated on every load: a stale `index.html` would point at hashed files a redeploy has removed.
// Verifies: DS-MGT-003 (web-app) [FR-MGT-001] (a redeploy never leaves a stale page)
async fn cache_headers(req: axum::extract::Request, next: axum::middleware::Next) -> Response {
    let asset = req.uri().path().starts_with("/assets/");
    let mut res = next.run(req).await;
    let html = res.headers().get(CONTENT_TYPE).and_then(|v| v.to_str().ok()).is_some_and(|v| v.starts_with("text/html"));
    let value = if asset && res.status().is_success() && !html { "public, max-age=31536000, immutable" } else { "no-cache" };
    res.headers_mut().insert(CACHE_CONTROL, HeaderValue::from_static(value));
    res
}

fn cookie_value(headers: &HeaderMap) -> Option<String> {
    headers.get_all(COOKIE).iter().filter_map(|v| v.to_str().ok()).flat_map(|v| v.split(';')).find_map(|kv| {
        let (k, v) = kv.trim().split_once('=')?;
        (k == session::COOKIE).then(|| v.to_string())
    })
}

/// The signed-in parent. Checks the database on every request, so a parent or household removed from the
/// command line loses access at once even though sessions live in this process.
// Verifies: DS-MGT-001 (management-api) [FR-MGT-001] (every API call but sign-in, setup and share links needs a parent)
#[allow(dead_code)] // parent_id is used by names and invites (S4c)
pub struct Parent {
    pub parent_id: Uuid,
    pub household_id: Uuid,
    /// The household key, when this session holds it; names need it.
    pub hk: Option<crate::crypto::Key>,
}

impl FromRequestParts<AppState> for Parent {
    type Rejection = AppError;

    async fn from_request_parts(parts: &mut Parts, state: &AppState) -> Result<Self, Self::Rejection> {
        let cookie = cookie_value(&parts.headers).ok_or(AppError::Unauthorized)?;
        let s = state.sessions.get(&cookie).ok_or(AppError::Unauthorized)?;
        let (exists,): (bool,) = sqlx::query_as(
            "SELECT EXISTS (SELECT 1 FROM app.parents WHERE id = $1 AND household_id = $2 AND password_hash IS NOT NULL)",
        )
        .bind(s.parent_id)
        .bind(s.household_id)
        .fetch_one(&state.pool)
        .await?;
        if !exists {
            state.sessions.remove(&cookie);
            return Err(AppError::Unauthorized);
        }
        Ok(Parent { parent_id: s.parent_id, household_id: s.household_id, hk: s.hk })
    }
}

fn set_cookie(value: &str, max_age: Option<u32>, secure: bool) -> HeaderValue {
    let age = max_age.map(|a| format!("; Max-Age={a}")).unwrap_or_default();
    let secure = if secure { "; Secure" } else { "" };
    HeaderValue::from_str(&format!("{}={value}; Path=/; HttpOnly; SameSite=Strict{age}{secure}", session::COOKIE))
        .expect("cookie is ASCII")
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct SignIn {
    email: String,
    password: String,
}

// Verifies: DS-MGT-001 (management-api) [FR-SEC-021] (sign-in limited per address and per account; password checks a few at a time)
async fn sign_in(
    State(st): State<AppState>,
    ClientIp(ip): ClientIp,
    ApiJson(body): ApiJson<SignIn>,
) -> AppResult<Response> {
    let account = crypto::email_lookup(&st.pepper, &body.email);
    let now = std::time::Instant::now();
    st.guard.check(ip, Some(&account), "sign_in", now)?;
    let _turn = st.guard.hashing().await?;
    let s = match auth::sign_in(&st.pool, &st.pepper, &body.email, &body.password).await {
        Ok(s) => s,
        Err(e @ AppError::BadRequest("invalid_credentials", _)) => {
            st.guard.failed(ip, Some(account), "sign_in", now);
            return Err(e);
        }
        Err(e) => return Err(e),
    };
    st.guard.succeeded(&account);
    let names_locked = s.hk.is_none();
    let cookie = st.sessions.create(s.parent_id, s.household_id, s.hk);
    let mut res = Json(json!({ "names_locked": names_locked })).into_response();
    res.headers_mut().insert(SET_COOKIE, set_cookie(&cookie, None, st.secure_cookie));
    Ok(res)
}

async fn sign_out(State(st): State<AppState>, headers: HeaderMap) -> Response {
    if let Some(c) = cookie_value(&headers) {
        st.sessions.remove(&c);
    }
    let mut res = StatusCode::NO_CONTENT.into_response();
    res.headers_mut().insert(SET_COOKIE, set_cookie("", Some(0), st.secure_cookie));
    res
}

/// A wrong or expired first-login code counts as a failure from its address.
fn code_failed<T>(st: &AppState, ip: std::net::IpAddr, r: AppResult<T>) -> AppResult<T> {
    if let Err(AppError::NotFound) = &r {
        st.guard.failed(ip, None, "setup_code", std::time::Instant::now());
    }
    r
}

// Verifies: DS-MGT-001 (management-api) [FR-SEC-021] (first-login codes limited per address)
async fn setup_kind(
    State(st): State<AppState>,
    ClientIp(ip): ClientIp,
    Path(token): Path<String>,
) -> AppResult<Json<serde_json::Value>> {
    st.guard.check(ip, None, "setup_code", std::time::Instant::now())?;
    let kind = code_failed(&st, ip, auth::setup_kind(&st.pool, &token).await)?;
    Ok(Json(json!({ "kind": kind })))
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct SetPassword {
    password: String,
}

async fn complete_setup(
    State(st): State<AppState>,
    ClientIp(ip): ClientIp,
    Path(token): Path<String>,
    ApiJson(body): ApiJson<SetPassword>,
) -> AppResult<StatusCode> {
    st.guard.check(ip, None, "setup_code", std::time::Instant::now())?;
    let _turn = st.guard.hashing().await?;
    code_failed(&st, ip, auth::complete_setup(&st.pool, &st.sessions, &token, &body.password).await)?;
    Ok(StatusCode::NO_CONTENT)
}

async fn list_phones(State(st): State<AppState>, p: Parent) -> AppResult<Json<Vec<accounts::Account>>> {
    Ok(Json(accounts::list(&st.pool, p.household_id, Kind::Phone).await?))
}

async fn list_contacts(State(st): State<AppState>, p: Parent) -> AppResult<Json<Vec<accounts::Account>>> {
    Ok(Json(accounts::list(&st.pool, p.household_id, Kind::Contact).await?))
}

async fn add_phone(State(st): State<AppState>, p: Parent) -> AppResult<(StatusCode, Json<accounts::Account>)> {
    Ok((StatusCode::CREATED, Json(accounts::add(&st.pool, p.household_id, Kind::Phone, &st.sip).await?)))
}

async fn add_contact(State(st): State<AppState>, p: Parent) -> AppResult<(StatusCode, Json<accounts::Account>)> {
    Ok((StatusCode::CREATED, Json(accounts::add(&st.pool, p.household_id, Kind::Contact, &st.sip).await?)))
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct PatchAccount {
    /// `null` clears the hotline.
    hotline: Option<String>,
}

async fn patch_account(
    State(st): State<AppState>,
    p: Parent,
    Path(number): Path<String>,
    ApiJson(body): ApiJson<PatchAccount>,
) -> AppResult<StatusCode> {
    accounts::set_hotline(&st.pool, p.household_id, &number, body.hotline.as_deref()).await?;
    Ok(StatusCode::NO_CONTENT)
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct SetEnabled {
    enabled: bool,
}

async fn set_enabled(
    State(st): State<AppState>,
    p: Parent,
    Path(number): Path<String>,
    ApiJson(body): ApiJson<SetEnabled>,
) -> AppResult<StatusCode> {
    accounts::set_enabled(&st.pool, p.household_id, &number, body.enabled).await?;
    Ok(StatusCode::NO_CONTENT)
}

async fn remove_account(State(st): State<AppState>, p: Parent, Path(number): Path<String>) -> AppResult<StatusCode> {
    accounts::remove(&st.pool, p.household_id, &number).await?;
    Ok(StatusCode::NO_CONTENT)
}

async fn issue_credentials(
    State(st): State<AppState>,
    p: Parent,
    Path(number): Path<String>,
) -> AppResult<Response> {
    let creds = accounts::issue_credentials(&st.pool, p.household_id, &number, &st.sip).await?;
    let mut res = Json(creds).into_response();
    res.headers_mut().insert("cache-control", HeaderValue::from_static("no-store"));
    Ok(res)
}

async fn list_grants(
    State(st): State<AppState>,
    p: Parent,
    Path(number): Path<String>,
) -> AppResult<Json<Vec<accounts::Grant>>> {
    Ok(Json(accounts::grants(&st.pool, p.household_id, &number).await?))
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct SetGrant {
    can_call: bool,
    can_receive: bool,
}

async fn set_grant(
    State(st): State<AppState>,
    p: Parent,
    Path((number, other)): Path<(String, String)>,
    ApiJson(body): ApiJson<SetGrant>,
) -> AppResult<StatusCode> {
    accounts::set_grant(&st.pool, p.household_id, &number, &other, body.can_call, body.can_receive).await?;
    Ok(StatusCode::NO_CONTENT)
}

async fn list_speed_dials(
    State(st): State<AppState>,
    p: Parent,
    Path(number): Path<String>,
) -> AppResult<Json<Vec<accounts::SpeedDial>>> {
    Ok(Json(accounts::speed_dials(&st.pool, p.household_id, &number).await?))
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct SetSpeedDial {
    target: String,
}

async fn set_speed_dial(
    State(st): State<AppState>,
    p: Parent,
    Path((number, code)): Path<(String, String)>,
    ApiJson(body): ApiJson<SetSpeedDial>,
) -> AppResult<StatusCode> {
    accounts::set_speed_dial(&st.pool, p.household_id, &number, &code, &body.target).await?;
    Ok(StatusCode::NO_CONTENT)
}

async fn clear_speed_dial(
    State(st): State<AppState>,
    p: Parent,
    Path((number, code)): Path<(String, String)>,
) -> AppResult<StatusCode> {
    accounts::clear_speed_dial(&st.pool, p.household_id, &number, &code).await?;
    Ok(StatusCode::NO_CONTENT)
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct MakeShareLink {
    number: String,
    can_call: bool,
    can_receive: bool,
}

async fn make_share_link(
    State(st): State<AppState>,
    p: Parent,
    ApiJson(body): ApiJson<MakeShareLink>,
) -> AppResult<Response> {
    let made = links::make(&st.pool, p.household_id, &body.number, body.can_call, body.can_receive).await?;
    let mut res = (StatusCode::CREATED, Json(made)).into_response();
    res.headers_mut().insert("cache-control", HeaderValue::from_static("no-store"));
    Ok(res)
}

async fn view_share_link(
    State(st): State<AppState>,
    p: Parent,
    Path(token): Path<String>,
) -> AppResult<Json<links::ShareLinkView>> {
    Ok(Json(links::view(&st.pool, p.household_id, &token).await?))
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct AcceptShareLink {
    account: String,
    can_call: bool,
    can_receive: bool,
    /// The suggested or edited name for the offered account, from the link's fragment (FR-MGT-016).
    #[serde(default)]
    name: Option<String>,
}

async fn accept_share_link(
    State(st): State<AppState>,
    p: Parent,
    Path(token): Path<String>,
    ApiJson(body): ApiJson<AcceptShareLink>,
) -> AppResult<Json<links::Accepted>> {
    let side = (body.can_call, body.can_receive);
    let name = body.name.as_deref().filter(|n| !n.trim().is_empty());
    Ok(Json(links::accept(&st.pool, p.household_id, p.hk.as_ref(), &token, &body.account, side, name).await?))
}

async fn list_links(State(st): State<AppState>, p: Parent) -> AppResult<Json<Vec<links::Link>>> {
    Ok(Json(links::list(&st.pool, p.household_id).await?))
}

async fn remove_link(State(st): State<AppState>, p: Parent, Path(id): Path<String>) -> AppResult<StatusCode> {
    links::remove(&st.pool, p.household_id, id.parse().map_err(|_| AppError::NotFound)?).await?;
    Ok(StatusCode::NO_CONTENT)
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct CertRequest {
    /// The phone's certificate request, base64 DER, as its `CSR` command returns it (device-setup.md §2)
    csr: String,
}

/// Signs a phone's certificate request during setup (tls-and-srtp §3). Returns the certificate for `SET cert`,
/// with the root the phone verifies the server against. The phone CA itself stays on the server: phones never need it.
async fn sign_certificate(
    State(st): State<AppState>,
    p: Parent,
    Path(number): Path<String>,
    ApiJson(body): ApiJson<CertRequest>,
) -> AppResult<Json<serde_json::Value>> {
    let Some(ca) = &st.ca else {
        return Err(AppError::conflict(
            "no_ca",
            "This server can't make certificates for phones yet. Ask its admin to install its certificate authority.",
        ));
    };
    let csr = data_encoding::BASE64
        .decode(body.csr.trim().as_bytes())
        .map_err(|_| AppError::bad("bad_request", "the certificate request isn't base64"))?;
    let signed = accounts::sign_phone_certificate(&st.pool, p.household_id, &number, ca, &csr).await?;
    let b64 = |d: &[u8]| data_encoding::BASE64.encode(d);
    Ok(Json(json!({
        "certificate": b64(&signed.der),
        "root_ca": b64(&ca.root_der),
        "not_after": signed.not_after.unix_timestamp(),
    })))
}

fn no_store(mut res: Response) -> Response {
    res.headers_mut().insert(CACHE_CONTROL, HeaderValue::from_static("no-store"));
    res
}

/// Makes a contact's WireGuard key pair and returns its config once (wireguard.md §3).
async fn make_tunnel(State(st): State<AppState>, p: Parent, Path(number): Path<String>) -> AppResult<Response> {
    Ok(no_store(Json(wg::make_tunnel(&st.pool, p.household_id, &number, &st.sip).await?).into_response()))
}

/// The same, as a file to open in WireGuard on the mobile itself (wireguard.md §7): a plain form post, so every
/// browser saves it under its name, `ChalkPhone-5681.conf`, which WireGuard takes as the tunnel's name.
async fn make_tunnel_file(State(st): State<AppState>, p: Parent, Path(number): Path<String>) -> AppResult<Response> {
    let t = wg::make_tunnel(&st.pool, p.household_id, &number, &st.sip).await?;
    let mut res = no_store(t.config.into_response());
    let h = res.headers_mut();
    h.insert(CONTENT_TYPE, HeaderValue::from_static("application/octet-stream"));
    // The name is letters, digits and a dash (tunnel_name), so it needs no quoting beyond the quotes.
    let disposition = format!("attachment; filename=\"{}.conf\"", t.name);
    h.insert(axum::http::header::CONTENT_DISPOSITION, HeaderValue::from_str(&disposition).map_err(anyhow::Error::from)?);
    Ok(res)
}

async fn tunnel_status(State(st): State<AppState>, p: Parent, Path(number): Path<String>) -> AppResult<Json<wg::TunnelStatus>> {
    Ok(Json(wg::tunnel_status(&st.pool, p.household_id, &number).await?))
}

async fn make_settings_link(State(st): State<AppState>, p: Parent, Path(number): Path<String>) -> AppResult<Response> {
    let link = wg::make_settings_link(&st.pool, p.household_id, &number, &st.sip, &st.public_url).await?;
    Ok(no_store((StatusCode::CREATED, Json(link)).into_response()))
}

/// Linphone fetches its settings with the one-time link (wireguard.md §5). No session: the token is the secret,
/// so a wrong one counts like a wrong setup code. Used or expired: 410.
// Verifies: DS-SEC-004 (wireguard) [FR-SEC-012] (settings link: one fetch, no-store, wrong tokens limited per address)
async fn fetch_settings(State(st): State<AppState>, ClientIp(ip): ClientIp, Path(token): Path<String>) -> AppResult<Response> {
    st.guard.check(ip, None, "settings_link", std::time::Instant::now())?;
    match wg::fetch_settings(&st.pool, &token, &st.sip).await? {
        Some(xml) => {
            let mut res = no_store(xml.to_string().into_response());
            res.headers_mut().insert(CONTENT_TYPE, HeaderValue::from_static("application/xml; charset=utf-8"));
            Ok(res)
        }
        None => {
            st.guard.failed(ip, None, "settings_link", std::time::Instant::now());
            Ok((StatusCode::GONE, "This settings link has been used or has expired. Make a new one on the contact's page.\n")
                .into_response())
        }
    }
}

/// Where and how phones reach Asterisk, for the phone setup page (device-setup.md §1, tls-and-srtp §1).
async fn sip_server(State(st): State<AppState>, _p: Parent) -> Json<serde_json::Value> {
    // `tunnel`: contacts' apps reach this server through WireGuard (wireguard.md §7).
    Json(json!({
        "host": st.sip.sip_host,
        "port": st.sip.phone_port(),
        "tls": st.sip.phone_tls(),
        "tunnel": st.sip.tunnel().is_some(),
    }))
}

async fn list_names(State(st): State<AppState>, p: Parent) -> AppResult<Response> {
    let names = names::list(&st.pool, p.household_id, p.hk.as_ref()).await?;
    let mut res = Json(names).into_response();
    res.headers_mut().insert("cache-control", HeaderValue::from_static("no-store"));
    Ok(res)
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct SetName {
    name: String,
}

async fn set_name(
    State(st): State<AppState>,
    p: Parent,
    Path(number): Path<String>,
    ApiJson(body): ApiJson<SetName>,
) -> AppResult<StatusCode> {
    names::set(&mut *st.pool.acquire().await?, p.household_id, p.hk.as_ref(), &number, Some(&body.name)).await?;
    Ok(StatusCode::NO_CONTENT)
}

async fn clear_name(State(st): State<AppState>, p: Parent, Path(number): Path<String>) -> AppResult<StatusCode> {
    names::set(&mut *st.pool.acquire().await?, p.household_id, p.hk.as_ref(), &number, None).await?;
    Ok(StatusCode::NO_CONTENT)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn finds_session_cookie_among_others() {
        let mut h = HeaderMap::new();
        h.insert(COOKIE, HeaderValue::from_static("a=1; chalkphone_session=abc; b=2"));
        assert_eq!(cookie_value(&h).as_deref(), Some("abc"));
        h.insert(COOKIE, HeaderValue::from_static("chalkphone_sessionx=abc"));
        assert_eq!(cookie_value(&h), None);
    }

    fn test_state(secure: bool) -> AppState {
        AppState {
            pool: PgPool::connect_lazy("postgres://localhost/none").unwrap(),
            pepper: Arc::new(Zeroizing::new([0u8; 32])),
            sip: Arc::new(SipArgs::test(crate::config::SipMode::Lan, false)),
            ca: None,
            sessions: Arc::new(SessionStore::default()),
            secure_cookie: secure,
            guard: Arc::new(Guard::default()),
            public_url: "https://phones.example".into(),
        }
    }

    // Tests: DS-MGT-001 (management-api) [FR-SEC-021] (every response, API or page, carries the security headers; HSTS only over HTTPS)
    #[tokio::test]
    async fn security_headers_on_every_response() {
        use tower::ServiceExt;
        for secure in [false, true] {
            for path in ["/api/health", "/api/nope"] {
                let req = axum::http::Request::get(path).body(axum::body::Body::empty()).unwrap();
                let res = router(test_state(secure), None).oneshot(req).await.unwrap();
                let h = res.headers();
                assert!(h["content-security-policy"].to_str().unwrap().contains("frame-ancestors 'none'"));
                assert!(h["permissions-policy"].to_str().unwrap().starts_with("serial=(self)"), "Web Serial stays");
                assert_eq!(h["x-content-type-options"], "nosniff");
                assert_eq!(h["referrer-policy"], "no-referrer");
                assert_eq!(h.contains_key("strict-transport-security"), secure, "{path}");
            }
        }
    }

    // Tests: DS-MGT-003 (web-app) [FR-MGT-001] (index.html is never cached stale; hashed assets are)
    #[tokio::test]
    async fn web_app_cache_headers() {
        use tower::ServiceExt;
        let dir = std::env::temp_dir().join(format!("chalkphone-static-{}", Uuid::new_v4()));
        std::fs::create_dir_all(dir.join("assets")).unwrap();
        std::fs::write(dir.join("index.html"), "<!doctype html>").unwrap();
        std::fs::write(dir.join("assets/index-abc123.js"), "1").unwrap();
        let state = test_state(false);
        let app = router(state, Some(&dir));
        let get = |path: &'static str| {
            let app = app.clone();
            async move {
                let req = axum::http::Request::get(path).body(axum::body::Body::empty()).unwrap();
                let res = app.oneshot(req).await.unwrap();
                let cc = res.headers().get(CACHE_CONTROL).map(|v| v.to_str().unwrap().to_string());
                (res.status(), cc)
            }
        };
        let no_cache = Some("no-cache".to_string());
        for path in ["/", "/index.html", "/phones/4821", "/assets/gone-old.js"] {
            assert_eq!(get(path).await, (StatusCode::OK, no_cache.clone()), "{path}");
        }
        let (status, cc) = get("/assets/index-abc123.js").await;
        assert_eq!((status, cc.as_deref()), (StatusCode::OK, Some("public, max-age=31536000, immutable")));
        let (status, cc) = get("/api/nope").await;
        assert_eq!((status, cc), (StatusCode::NOT_FOUND, None), "the API is untouched");
        std::fs::remove_dir_all(&dir).unwrap();
    }
}
