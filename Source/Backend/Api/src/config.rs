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

#[derive(clap::Args, Debug, Clone)]
pub struct SipArgs {
    /// Digest realm baked into every md5 credential. Changing it invalidates them all.
    #[arg(long, env = "SIP_REALM", default_value = "asterisk")]
    pub sip_realm: String,
    /// PJSIP transport written on new endpoints
    #[arg(long, env = "SIP_TRANSPORT", default_value = "transport-udp")]
    pub sip_transport: String,
    /// The address phones and apps use to reach Asterisk; the phone setup page writes it to the phone.
    /// Unset: the host of PUBLIC_URL.
    #[arg(long, env = "SIP_HOST")]
    pub sip_host: Option<String>,
    /// Asterisk's SIP port, as phones reach it
    #[arg(long, env = "SIP_PORT", default_value_t = 5060)]
    pub sip_port: u16,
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
