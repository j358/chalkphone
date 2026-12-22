//! Settings from the environment (`.env` via compose). Addresses never come from tracked files.

use std::net::SocketAddr;

use anyhow::{Context, bail};
use zeroize::Zeroizing;

#[derive(clap::Args, Debug, Clone)]
pub struct DbArgs {
    /// Postgres URL for the `kidphone` database
    #[arg(long, env = "DATABASE_URL", hide_env_values = true)]
    pub database_url: String,
}

#[derive(clap::Args, Debug, Clone)]
pub struct PepperArgs {
    /// 32-byte email pepper as 64 hex characters (or use EMAIL_PEPPER_FILE)
    #[arg(long, env = "EMAIL_PEPPER", hide_env_values = true)]
    email_pepper: Option<String>,
    /// File holding the pepper as 64 hex characters
    #[arg(long, env = "EMAIL_PEPPER_FILE")]
    email_pepper_file: Option<std::path::PathBuf>,
}

impl PepperArgs {
    pub fn load(&self) -> anyhow::Result<Zeroizing<[u8; 32]>> {
        let text = match (&self.email_pepper, &self.email_pepper_file) {
            (Some(v), _) => Zeroizing::new(v.clone()),
            (None, Some(path)) => {
                Zeroizing::new(std::fs::read_to_string(path).with_context(|| format!("reading {}", path.display()))?)
            }
            (None, None) => bail!("set EMAIL_PEPPER or EMAIL_PEPPER_FILE (openssl rand -hex 32)"),
        };
        let bytes = Zeroizing::new(hex::decode(text.trim()).context("email pepper must be hex")?);
        let arr: [u8; 32] = bytes.as_slice().try_into().map_err(|_| anyhow::anyhow!("email pepper must be 32 bytes"))?;
        Ok(Zeroizing::new(arr))
    }
}

#[derive(clap::Args, Debug, Clone)]
pub struct SiteArgs {
    /// Base URL parents use, for first-login and reset links (e.g. http://<host>:8095)
    #[arg(long, env = "PUBLIC_URL")]
    pub public_url: String,
}

/// The server's SIP mode (tls-and-srtp.md §1): one per server, read by Asterisk and this service.
#[derive(clap::ValueEnum, Clone, Copy, Debug, PartialEq, Eq)]
pub enum SipMode {
    /// LAN-only: 5060 open; TLS and SRTP optional
    Lan,
    /// Internet-facing: mutual TLS on 5061 only, SRTP required
    Internet,
}

fn yes_no(v: &str) -> Result<bool, String> {
    match v {
        "yes" => Ok(true),
        "no" | "" => Ok(false),
        _ => Err("must be yes or no".into()),
    }
}

#[derive(clap::Args, Debug, Clone)]
pub struct SipArgs {
    /// Digest realm baked into every md5 credential. Changing it invalidates them all.
    #[arg(long, env = "SIP_REALM", default_value = "asterisk")]
    pub sip_realm: String,
    /// lan or internet; every account's transport and media encryption follow it
    #[arg(long, env = "SIP_MODE", value_enum, default_value = "lan")]
    pub sip_mode: SipMode,
    /// yes: SRTP required on every account on a LAN-only server too (internet mode always requires it)
    #[arg(long, env = "SIP_SRTP", default_value = "no", value_parser = yes_no)]
    pub sip_srtp: bool,
    /// The address phones and apps use to reach Asterisk; the phone setup page writes it to the phone.
    /// Unset: the host of PUBLIC_URL.
    #[arg(long, env = "SIP_HOST")]
    pub sip_host: Option<String>,
    /// Asterisk's SIP port, as phones reach it. Unset: 5061 in internet mode, else 5060
    #[arg(long, env = "SIP_PORT")]
    pub sip_port: Option<u16>,
}

impl SipArgs {
    /// The PJSIP transport written on endpoints. LAN: none, so Asterisk follows each device's registration.
    pub fn endpoint_transport(&self) -> Option<&'static str> {
        match self.sip_mode {
            SipMode::Internet => Some("transport-tls"),
            SipMode::Lan => None,
        }
    }

    /// SRTP (SDES) required on every endpoint.
    pub fn srtp(&self) -> bool {
        self.sip_mode == SipMode::Internet || self.sip_srtp
    }

    /// The endpoints' `media_encryption`, as an SQL literal for Asterisk's enum column.
    pub fn media_encryption(&self) -> &'static str {
        if self.srtp() { "sdes" } else { "no" }
    }

    /// Phones are set up for SIP over TLS.
    pub fn phone_tls(&self) -> bool {
        self.sip_mode == SipMode::Internet
    }

    pub fn phone_port(&self) -> u16 {
        self.sip_port.unwrap_or(if self.phone_tls() { 5061 } else { 5060 })
    }

    #[cfg(test)]
    pub fn test(sip_mode: SipMode, sip_srtp: bool) -> Self {
        SipArgs { sip_realm: "asterisk".into(), sip_mode, sip_srtp, sip_host: None, sip_port: None }
    }
}

/// The host part of a URL (`https://phones.example:8443/x` → `phones.example`), for the SIP_HOST default.
pub fn url_host(url: &str) -> Option<String> {
    let rest = url.split_once("://").map_or(url, |(_, r)| r);
    let authority = rest.split(['/', '?', '#']).next()?.rsplit('@').next()?;
    let host = match authority.strip_prefix('[') {
        Some(v6) => v6.split(']').next()?,
        None => authority.split(':').next()?,
    };
    (!host.is_empty()).then(|| host.to_string())
}

#[derive(clap::Args, Debug, Clone)]
pub struct CaArgs {
    /// Directory holding the issuing CA as `scripts/pki.sh issuing` writes it: issuing.crt, issuing.key (readable
    /// by this service only) and root.crt. Without issuing.crt there, phone certificates aren't signed.
    #[arg(long, env = "ISSUING_CA_DIR")]
    pub issuing_ca_dir: Option<std::path::PathBuf>,
}

impl CaArgs {
    /// The issuing CA, or None when none is installed. A half-installed one is an error.
    pub fn load(&self) -> anyhow::Result<Option<crate::pki::Ca>> {
        let Some(dir) = &self.issuing_ca_dir else { return Ok(None) };
        let (cert, key, root) = (dir.join("issuing.crt"), dir.join("issuing.key"), dir.join("root.crt"));
        if !cert.exists() {
            return Ok(None);
        }
        crate::pki::Ca::load(&cert, &key, &root).map(Some).with_context(|| format!("issuing CA in {}", dir.display()))
    }
}

#[derive(clap::Args, Debug, Clone)]
pub struct DialplanArgs {
    /// Password for chalkphone_dialplan, the read-only role the dialplan's lookups use (hex, 32-128 characters)
    #[arg(long, env = "DIALPLAN_DB_PASSWORD", hide_env_values = true)]
    pub dialplan_db_password: Option<String>,
}

/// Hex only, so it can sit in `ALTER ROLE ... PASSWORD '...'`, which takes no bind parameters.
pub fn dialplan_password_ok(pw: &str) -> bool {
    (32..=128).contains(&pw.len()) && pw.bytes().all(|b| b.is_ascii_hexdigit())
}

#[derive(clap::Args, Debug, Clone)]
pub struct ServeArgs {
    /// Parents' web listener
    #[arg(long, env = "LISTEN", default_value = "0.0.0.0:8095")]
    pub listen: SocketAddr,
    /// The built web app (`Source/Frontend/dist`). Unset: the listener serves the API only.
    #[arg(long, env = "STATIC_DIR")]
    pub static_dir: Option<std::path::PathBuf>,
}

#[cfg(test)]
mod tests {
    use super::*;

    // Tests: DS-SEC-002 (tls-front-door) [FR-SEC-009, FR-SEC-010] (internet mode: TLS endpoints, SRTP, port 5061)
    #[test]
    fn accounts_follow_the_mode() {
        let lan = SipArgs::test(SipMode::Lan, false);
        assert_eq!((lan.endpoint_transport(), lan.srtp(), lan.phone_tls(), lan.phone_port()), (None, false, false, 5060));
        assert!(SipArgs::test(SipMode::Lan, true).srtp());
        let net = SipArgs::test(SipMode::Internet, false);
        assert_eq!((net.endpoint_transport(), net.srtp(), net.phone_tls(), net.phone_port()), (Some("transport-tls"), true, true, 5061));
        assert_eq!(SipArgs { sip_port: Some(5070), ..net }.phone_port(), 5070);
        assert!(yes_no("maybe").is_err());
    }

    #[test]
    fn url_host_takes_the_host_only() {
        assert_eq!(url_host("https://phones.example:8443/welcome").as_deref(), Some("phones.example"));
        assert_eq!(url_host("http://192.0.2.7:8095").as_deref(), Some("192.0.2.7"));
        assert_eq!(url_host("https://[2001:db8::1]/").as_deref(), Some("2001:db8::1"));
        assert_eq!(url_host(""), None);
    }

    // Tests: DS-MGT-002 (data-model) [FR-CAL-002] (only hex passwords reach ALTER ROLE)
    #[test]
    fn dialplan_password_is_hex_only() {
        assert!(dialplan_password_ok(&"ab12".repeat(12)));
        assert!(!dialplan_password_ok("short"));
        assert!(!dialplan_password_ok(&format!("{}'; DROP ROLE x; --", "a".repeat(40))));
        assert!(!dialplan_password_ok(&"g".repeat(48)));
    }
}
