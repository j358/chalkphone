//! Contacts' apps over WireGuard (wireguard.md, DS-SEC-004): each contact's tunnel key and address, the config
//! handed over once, and Linphone's one-time settings link.

use std::net::Ipv4Addr;

use chrono::{DateTime, Utc};
use data_encoding::BASE64;
use serde::Serialize;
use sqlx::PgPool;
use uuid::Uuid;
use zeroize::Zeroizing;

use crate::accounts::{self, Kind};
use crate::config::{SipArgs, Subnet};
use crate::crypto;
use crate::error::{AppError, AppResult};

/// How long a Linphone settings link works (wireguard.md §5).
pub const LINK_MINUTES: i64 = 15;

/// A tunnel just made: the config text holds the private key, so it goes out in this response only.
#[derive(Serialize)]
pub struct Tunnel {
    pub config: String,
    pub address: String,
    /// What the WireGuard app should call it: the file's name, or the name to type after scanning.
    pub name: String,
}

/// `ChalkPhone-5681`: the tunnel's name in the WireGuard app, which allows at most 15 characters.
// Verifies: DS-SEC-004 (wireguard) [FR-MGT-006] (the tunnel file is named for the contact, as WireGuard shows it)
pub fn tunnel_name(number: &str) -> String {
    let long = format!("ChalkPhone-{number}");
    if long.len() <= 15 { long } else { format!("Chalk-{number}") }
}

#[derive(Serialize, sqlx::FromRow)]
pub struct TunnelStatus {
    pub address: Option<String>,
    pub created_at: Option<DateTime<Utc>>,
    pub last_handshake: Option<DateTime<Utc>>,
    /// When Linphone last fetched its settings link.
    pub settings_fetched_at: Option<DateTime<Utc>>,
    /// The contact's app is registered now.
    pub registered: bool,
}

#[derive(Serialize)]
pub struct SettingsLink {
    pub url: String,
    pub expires_at: DateTime<Utc>,
}

/// A WireGuard key pair, base64 as `wg` writes it. The private half is zeroed on drop.
pub struct KeyPair {
    pub private: Zeroizing<String>,
    pub public: String,
}

// Verifies: DS-SEC-004 (wireguard) [FR-SEC-023] (each contact's key pair is made by the server, X25519)
pub fn key_pair() -> KeyPair {
    let raw = Zeroizing::new(crypto::random_bytes::<32>());
    let secret = x25519_dalek::StaticSecret::from(*raw);
    let public = x25519_dalek::PublicKey::from(&secret);
    KeyPair { private: Zeroizing::new(BASE64.encode(secret.as_bytes())), public: BASE64.encode(public.as_bytes()) }
}

/// The mobile's config (wireguard.md §2): only the server's tunnel address goes through it, and no DNS.
pub fn config_text(private_key: &str, address: Ipv4Addr, server_key: &str, endpoint: &str, subnet: &Subnet) -> String {
    format!(
        "[Interface]\nPrivateKey = {private_key}\nAddress = {address}/32\n\n[Peer]\nPublicKey = {server_key}\n\
         Endpoint = {endpoint}\nAllowedIPs = {}/32\nPersistentKeepalive = 25\n",
        subnet.server()
    )
}

fn no_tunnel() -> AppError {
    AppError::conflict("no_tunnel", "this server has no WireGuard tunnel for contacts' apps")
}

async fn owned_contact(pool: &PgPool, household: Uuid, number: &str) -> AppResult<()> {
    match accounts::owned_kind(pool, household, number).await? {
        Kind::Contact => Ok(()),
        Kind::Phone => Err(AppError::NotFound),
    }
}

/// Makes the contact's key pair and keeps only its public key, replacing any earlier one (FR-SEC-023). The
/// contact keeps its address. Returns the config once.
// Verifies: DS-SEC-004 (wireguard) [FR-SEC-023] (only the public key is stored; setting up again replaces it)
pub async fn make_tunnel(pool: &PgPool, household: Uuid, number: &str, sip: &SipArgs) -> AppResult<Tunnel> {
    owned_contact(pool, household, number).await?;
    let (Some(subnet), Some(endpoint)) = (sip.tunnel(), sip.wg_endpoint.as_deref()) else { return Err(no_tunnel()) };
    let server_key: Option<String> = sqlx::query_scalar("SELECT public_key FROM app.wg_server").fetch_optional(pool).await?;
    let Some(server_key) = server_key else {
        return Err(AppError::conflict("tunnel_not_running", "the server's WireGuard service hasn't started yet"));
    };
    let keys = key_pair();
    let mut tx = pool.begin().await?;
    // One allocation at a time, so two set-ups can't pick the same free address.
    sqlx::query("SELECT pg_advisory_xact_lock(hashtext('app.wg_peers'))").execute(&mut *tx).await?;
    let mine: Option<String> = sqlx::query_scalar("SELECT host(address) FROM app.wg_peers WHERE number = $1")
        .bind(number)
        .fetch_optional(&mut *tx)
        .await?;
    let address = match mine.and_then(|a| a.parse::<Ipv4Addr>().ok()).filter(|a| subnet.index(*a).is_some()) {
        Some(a) => a,
        None => {
            let taken: Vec<String> = sqlx::query_scalar("SELECT host(address) FROM app.wg_peers WHERE number <> $1")
                .bind(number)
                .fetch_all(&mut *tx)
                .await?;
            free_address(subnet, taken.iter().filter_map(|a| a.parse().ok()))
                .ok_or_else(|| AppError::conflict("tunnel_full", "the tunnel has no free addresses left"))?
        }
    };
    sqlx::query(
        "INSERT INTO app.wg_peers (number, public_key, address) VALUES ($1, $2, $3::inet)
         ON CONFLICT (number) DO UPDATE SET public_key = $2, address = $3::inet, created_at = now(), last_handshake = NULL",
    )
    .bind(number)
    .bind(&keys.public)
    .bind(format!("{address}/32"))
    .execute(&mut *tx)
    .await?;
    tx.commit().await?;
    tracing::info!(number, %address, "contact tunnel key made");
    Ok(Tunnel {
        config: config_text(&keys.private, address, &server_key, endpoint, subnet),
        address: address.to_string(),
        name: tunnel_name(number),
    })
}

/// The lowest peer address in the subnet that no one holds.
pub fn free_address(subnet: &Subnet, taken: impl Iterator<Item = Ipv4Addr>) -> Option<Ipv4Addr> {
    let mut used: Vec<u32> = taken.filter_map(|a| subnet.index(a)).collect();
    used.sort_unstable();
    let mut next = 0;
    for i in used {
        if i == next {
            next += 1;
        } else if i > next {
            break;
        }
    }
    subnet.peer(next)
}

pub async fn tunnel_status(pool: &PgPool, household: Uuid, number: &str) -> AppResult<TunnelStatus> {
    owned_contact(pool, household, number).await?;
    // The setup page's ticks (wireguard.md §7): the tunnel's handshake, Linphone's fetch, its registration.
    Ok(sqlx::query_as(
        "SELECT host(p.address) AS address, p.created_at, p.last_handshake,
                (SELECT max(used_at) FROM app.provisioning_tokens t WHERE t.number = $1) AS settings_fetched_at,
                EXISTS (SELECT 1 FROM public.ps_contacts c
                         WHERE c.endpoint = $1 AND c.expiration_time > extract(epoch FROM now())::bigint) AS registered
           FROM (SELECT 1) one LEFT JOIN app.wg_peers p ON p.number = $1",
    )
    .bind(number)
    .fetch_one(pool)
    .await?)
}

/// Makes Linphone's one-time settings link for a contact; any earlier unused link stops working.
// Verifies: DS-SEC-004 (wireguard) [FR-SEC-012] (128-bit token, stored hashed, 15 minutes)
pub async fn make_settings_link(
    pool: &PgPool,
    household: Uuid,
    number: &str,
    sip: &SipArgs,
    public_url: &str,
) -> AppResult<SettingsLink> {
    owned_contact(pool, household, number).await?;
    if sip.phone_tls() && sip.tunnel().is_none() {
        return Err(no_tunnel());
    }
    let token = crypto::new_token();
    let mut tx = pool.begin().await?;
    sqlx::query("DELETE FROM app.provisioning_tokens WHERE number = $1 AND used_at IS NULL").bind(number).execute(&mut *tx).await?;
    let expires_at: DateTime<Utc> = sqlx::query_scalar(
        "INSERT INTO app.provisioning_tokens (token_hash, number, expires_at)
         VALUES ($1, $2, now() + make_interval(mins => $3)) RETURNING expires_at",
    )
    .bind(&token.hash[..])
    .bind(number)
    .bind(LINK_MINUTES as i32)
    .fetch_one(&mut *tx)
    .await?;
    tx.commit().await?;
    Ok(SettingsLink { url: format!("{}/p/{}", public_url.trim_end_matches('/'), token.code), expires_at })
}

/// Linphone fetches its settings (no session; the token is the secret). The first fetch marks the token used and
/// issues a fresh SIP password, so the password exists only in this response. Used, expired or unknown: None.
// Verifies: DS-SEC-004 (wireguard) [FR-SEC-012, FR-MGT-006] (one fetch; the password is made at the fetch)
pub async fn fetch_settings(pool: &PgPool, token: &str, sip: &SipArgs) -> AppResult<Option<Zeroizing<String>>> {
    let Some(hash) = crypto::token_hash(token) else { return Ok(None) };
    let mut tx = pool.begin().await?;
    let number: Option<String> = sqlx::query_scalar(
        "UPDATE app.provisioning_tokens t SET used_at = now()
           FROM app.accounts a
          WHERE t.token_hash = $1 AND t.used_at IS NULL AND t.expires_at > now()
            AND a.number = t.number AND a.kind = 'contact' AND a.enabled
         RETURNING t.number",
    )
    .bind(&hash[..])
    .fetch_optional(&mut *tx)
    .await?;
    let Some(number) = number else { return Ok(None) };
    let password = accounts::set_password(&mut tx, &number, sip).await?;
    tx.commit().await?;
    tracing::info!(number, "Linphone settings fetched");
    Ok(Some(linphone_xml(&number, &password, sip)))
}

fn xml_escape(s: &str) -> String {
    s.replace('&', "&amp;").replace('<', "&lt;").replace('>', "&gt;").replace('"', "&quot;")
}

/// Linphone's remote provisioning XML (wireguard.md §5). Through the tunnel: TCP to A, SRTP mandatory. On a
/// LAN-only server: the LAN address over UDP, SRTP as the server requires.
pub fn linphone_xml(number: &str, password: &str, sip: &SipArgs) -> Zeroizing<String> {
    let (host, proxy, srtp) = match sip.tunnel() {
        Some(t) => {
            let a = t.server().to_string();
            let proxy = format!("<sip:{a}:{};transport=tcp>", sip.wg_sip_port);
            (a, proxy, true)
        }
        None => {
            let h = sip.sip_host.clone().unwrap_or_default();
            let proxy = format!("<sip:{h}:{};transport=udp>", sip.phone_port());
            (h, proxy, sip.srtp())
        }
    };
    let (host, proxy, realm) = (xml_escape(&host), xml_escape(&proxy), xml_escape(&sip.sip_realm));
    let enc = if srtp { "srtp" } else { "none" };
    let mandatory = u8::from(srtp);
    Zeroizing::new(format!(
        r#"<?xml version="1.0" encoding="UTF-8"?>
<config xmlns="http://www.linphone.org/xsds/lpconfig.xsd">
  <section name="sip">
    <entry name="default_proxy" overwrite="true">0</entry>
    <entry name="media_encryption" overwrite="true">{enc}</entry>
    <entry name="media_encryption_mandatory" overwrite="true">{mandatory}</entry>
  </section>
  <section name="net">
    <entry name="firewall_policy" overwrite="true">0</entry>
    <entry name="stun_server" overwrite="true"></entry>
  </section>
  <section name="proxy_0">
    <entry name="reg_identity" overwrite="true">&lt;sip:{number}@{host}&gt;</entry>
    <entry name="reg_proxy" overwrite="true">{proxy}</entry>
    <entry name="reg_route" overwrite="true">{proxy}</entry>
    <entry name="reg_expires" overwrite="true">600</entry>
    <entry name="reg_sendregister" overwrite="true">1</entry>
    <entry name="publish" overwrite="true">0</entry>
  </section>
  <section name="auth_info_0">
    <entry name="username" overwrite="true">{number}</entry>
    <entry name="userid" overwrite="true">{number}</entry>
    <entry name="passwd" overwrite="true">{password}</entry>
    <entry name="domain" overwrite="true">{host}</entry>
    <entry name="realm" overwrite="true">{realm}</entry>
  </section>
  <section name="misc">
    <entry name="transient_provisioning" overwrite="true">1</entry>
  </section>
</config>
"#
    ))
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::config::{SipMode, parse_subnet};

    #[test]
    fn key_pairs_are_wireguard_keys() {
        let k = key_pair();
        assert_eq!((k.private.len(), k.public.len()), (44, 44));
        let raw: [u8; 32] = BASE64.decode(k.private.as_bytes()).unwrap().try_into().unwrap();
        let public = x25519_dalek::PublicKey::from(&x25519_dalek::StaticSecret::from(raw));
        assert_eq!(BASE64.encode(public.as_bytes()), k.public);
        assert_ne!(key_pair().public, k.public);
    }

    // Tests: DS-SEC-004 (wireguard) [FR-SEC-022] (the config routes only the server's tunnel address, no DNS)
    #[test]
    fn config_routes_only_the_server() {
        let t = parse_subnet("10.77.0.0/24").unwrap();
        let c = config_text("PRIV", Ipv4Addr::new(10, 77, 0, 2), "SERVER", "vpn.example:51820", &t);
        assert!(c.contains("Address = 10.77.0.2/32\n"));
        assert!(c.contains("AllowedIPs = 10.77.0.1/32\n"));
        assert!(c.contains("Endpoint = vpn.example:51820\n"));
        assert!(!c.contains("DNS"));
    }

    #[test]
    fn tunnel_names_fit_wireguard() {
        assert_eq!(tunnel_name("5681"), "ChalkPhone-5681");
        assert_eq!(tunnel_name("12345"), "Chalk-12345");
        assert_eq!(tunnel_name("1234567"), "Chalk-1234567");
        assert!(["5681", "123456", "1234567"].iter().all(|n| tunnel_name(n).len() <= 15));
    }

    #[test]
    fn free_addresses_fill_gaps_first() {
        let t = parse_subnet("10.77.0.0/29").unwrap(); // peers .2 to .6
        let a = |n| Ipv4Addr::new(10, 77, 0, n);
        assert_eq!(free_address(&t, [].into_iter()), Some(a(2)));
        assert_eq!(free_address(&t, [a(2), a(4)].into_iter()), Some(a(3)));
        assert_eq!(free_address(&t, [a(3), a(2), a(9)].into_iter()), Some(a(4)));
        assert_eq!(free_address(&t, (2..=6).map(a)), None);
    }

    // Tests: DS-SEC-004 (wireguard) [FR-SEC-010] (through the tunnel: TCP to the tunnel address, SRTP mandatory)
    #[test]
    fn linphone_settings_through_the_tunnel() {
        let sip = SipArgs { wg_subnet: Some(parse_subnet("10.77.0.0/24").unwrap()), ..SipArgs::test(SipMode::Internet, false) };
        let x = linphone_xml("2749", "pw", &sip);
        assert!(x.contains("&lt;sip:10.77.0.1:5060;transport=tcp&gt;"));
        assert!(x.contains("&lt;sip:2749@10.77.0.1&gt;"));
        assert!(x.contains(r#"name="media_encryption" overwrite="true">srtp<"#));
        assert!(x.contains(r#"name="media_encryption_mandatory" overwrite="true">1<"#));
        assert!(x.contains(r#"name="transient_provisioning" overwrite="true">1<"#));
        let lan = SipArgs { sip_host: Some("192.0.2.7".into()), ..SipArgs::test(SipMode::Lan, false) };
        let x = linphone_xml("2749", "pw", &lan);
        assert!(x.contains("&lt;sip:192.0.2.7:5060;transport=udp&gt;"));
        assert!(x.contains(r#"name="media_encryption" overwrite="true">none<"#));
    }
}
