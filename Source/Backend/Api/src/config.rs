//! Settings from the environment (`.env` via compose). Addresses never come from tracked files.

use std::net::{Ipv4Addr, SocketAddr};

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
    /// Internet mode: the WireGuard tunnel's private IPv4 subnet (wireguard.md §1); the server is its first address.
    /// Unset or empty: no tunnel, and contacts' apps can't reach the server.
    #[arg(long = "wg-subnet", env = "WG_SUBNET")]
    pub(crate) wg_subnet_text: Option<String>,
    /// WG_SUBNET, parsed by `resolve`.
    #[arg(skip)]
    pub wg_subnet: Option<Subnet>,
    /// The name or address and port mobiles dial for the tunnel, written into their configs
    #[arg(long, env = "WG_ENDPOINT")]
    pub wg_endpoint: Option<String>,
    /// Asterisk's SIP over TCP port on the tunnel address
    #[arg(long, env = "WG_SIP_PORT", default_value_t = 5060)]
    pub wg_sip_port: u16,
}

/// A private IPv4 subnet for the tunnel: the server is its first address, peers follow in order.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Subnet {
    net: u32,
    prefix: u8,
}

impl Subnet {
    pub fn prefix(&self) -> u8 {
        self.prefix
    }
    /// The server's tunnel address, A.
    pub fn server(&self) -> Ipv4Addr {
        Ipv4Addr::from(self.net + 1)
    }
    /// How many peers fit: every address but the network, A and broadcast.
    pub fn capacity(&self) -> u32 {
        (1u32 << (32 - self.prefix)) - 3
    }
    /// The i-th peer address (0-based), after A.
    pub fn peer(&self, i: u32) -> Option<Ipv4Addr> {
        (i < self.capacity()).then(|| Ipv4Addr::from(self.net + 2 + i))
    }
    /// Index of a peer address, if it is one.
    pub fn index(&self, a: Ipv4Addr) -> Option<u32> {
        let v = u32::from(a);
        (v >= self.net + 2 && v - self.net - 2 < self.capacity()).then(|| v - self.net - 2)
    }
}

impl std::fmt::Display for Subnet {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(f, "{}/{}", Ipv4Addr::from(self.net), self.prefix)
    }
}

/// `10.77.0.0/24`: a private IPv4 network address, prefix 16 to 29.
pub fn parse_subnet(v: &str) -> Result<Subnet, String> {
    let (a, p) = v.trim().split_once('/').ok_or("WG_SUBNET is an IPv4 subnet like 10.77.0.0/24")?;
    let a: Ipv4Addr = a.parse().map_err(|_| "WG_SUBNET: not an IPv4 address")?;
    let prefix: u8 = p.parse().map_err(|_| "WG_SUBNET: bad prefix")?;
    if !(16..=29).contains(&prefix) {
        return Err("WG_SUBNET: the prefix is 16 to 29".into());
    }
    if !a.is_private() {
        return Err("WG_SUBNET must be a private range (10/8, 172.16/12 or 192.168/16)".into());
    }
    let net = u32::from(a);
    if net & ((1u32 << (32 - prefix)) - 1) != 0 {
        return Err("WG_SUBNET: give the network address (host bits zero)".into());
    }
    Ok(Subnet { net, prefix })
}

impl SipArgs {
    /// The PJSIP transport written on endpoints. LAN: none, so Asterisk follows each device's registration.
    /// Internet: phones on mutual TLS; contacts on the tunnel when there is one (wireguard.md §4).
    pub fn endpoint_transport(&self, kind: crate::accounts::Kind) -> Option<&'static str> {
        match (self.sip_mode, kind, self.tunnel()) {
            (SipMode::Lan, ..) => None,
            (SipMode::Internet, crate::accounts::Kind::Contact, Some(_)) => Some("transport-wg"),
            (SipMode::Internet, ..) => Some("transport-tls"),
        }
    }

    /// The endpoint's (deny, permit) source lists (wireguard.md §4): a contact only from the tunnel, a phone never
    /// from it. None without a tunnel.
    pub fn endpoint_acl(&self, kind: crate::accounts::Kind) -> (Option<String>, Option<String>) {
        match (self.tunnel(), kind) {
            (None, _) => (None, None),
            (Some(t), crate::accounts::Kind::Contact) => (Some("0.0.0.0/0.0.0.0,::/0".into()), Some(t.to_string())),
            (Some(t), crate::accounts::Kind::Phone) => (Some(t.to_string()), None),
        }
    }

    /// Parses WG_SUBNET (empty means unset) and checks the tunnel settings go together.
    pub fn resolve(&mut self) -> anyhow::Result<()> {
        let text = self.wg_subnet_text.as_deref().map(str::trim).filter(|t| !t.is_empty());
        self.wg_subnet = text.map(parse_subnet).transpose().map_err(|e| anyhow::anyhow!(e))?;
        if self.wg_endpoint.as_deref().is_some_and(|e| e.trim().is_empty()) {
            self.wg_endpoint = None;
        }
        if self.tunnel().is_some() && self.wg_endpoint.is_none() {
            bail!("WG_SUBNET is set but WG_ENDPOINT is not: contacts' tunnel configs need the address mobiles dial");
        }
        Ok(())
    }

    /// The tunnel's subnet, in internet mode only.
    pub fn tunnel(&self) -> Option<&Subnet> {
        if self.sip_mode == SipMode::Internet { self.wg_subnet.as_ref() } else { None }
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
        SipArgs {
            sip_realm: "asterisk".into(),
            sip_mode,
            sip_srtp,
            sip_host: None,
            sip_port: None,
            wg_subnet_text: None,
            wg_subnet: None,
            wg_endpoint: None,
            wg_sip_port: 5060,
        }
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
    /// Directory holding the phone CA as `scripts/pki.sh phone-ca` writes it: phone-ca.crt, phone-ca.key
    /// (readable by this service only) and root.crt. Without phone-ca.crt there, phone certificates aren't signed.
    #[arg(long, env = "PHONE_CA_DIR")]
    pub phone_ca_dir: Option<std::path::PathBuf>,
}

impl CaArgs {
    /// The phone CA, or None when none is installed. A half-installed one is an error.
    pub fn load(&self) -> anyhow::Result<Option<crate::pki::Ca>> {
        let Some(dir) = &self.phone_ca_dir else { return Ok(None) };
        let (cert, key, root) = (dir.join("phone-ca.crt"), dir.join("phone-ca.key"), dir.join("root.crt"));
        if !cert.exists() {
            return Ok(None);
        }
        crate::pki::Ca::load(&cert, &key, &root).map(Some).with_context(|| format!("phone CA in {}", dir.display()))
    }
}

#[derive(clap::Args, Debug, Clone)]
pub struct DialplanArgs {
    /// Password for chalkphone_dialplan, the read-only role the dialplan's lookups use (hex, 32-128 characters)
    #[arg(long, env = "DIALPLAN_DB_PASSWORD", hide_env_values = true)]
    pub dialplan_db_password: Option<String>,
    /// Password for chalkphone_wg, the wireguard service's role (wireguard.md §3; hex, 32-128 characters)
    #[arg(long, env = "WG_DB_PASSWORD", hide_env_values = true)]
    pub wg_db_password: Option<String>,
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
        let phone = crate::accounts::Kind::Phone;
        assert_eq!((lan.endpoint_transport(phone), lan.srtp(), lan.phone_tls(), lan.phone_port()), (None, false, false, 5060));
        assert!(SipArgs::test(SipMode::Lan, true).srtp());
        let net = SipArgs::test(SipMode::Internet, false);
        assert_eq!((net.endpoint_transport(phone), net.srtp(), net.phone_tls(), net.phone_port()), (Some("transport-tls"), true, true, 5061));
        assert_eq!(SipArgs { sip_port: Some(5070), ..net }.phone_port(), 5070);
        assert!(yes_no("maybe").is_err());
    }

    // Tests: DS-SEC-004 (wireguard) [FR-SEC-022] (contacts on the tunnel only, phones never through it)
    #[test]
    fn contacts_use_the_tunnel_and_phones_never_do() {
        use crate::accounts::Kind::{Contact, Phone};
        let t = parse_subnet("10.77.0.0/24").unwrap();
        let net = SipArgs { wg_subnet: Some(t), ..SipArgs::test(SipMode::Internet, false) };
        assert_eq!(net.endpoint_transport(Contact), Some("transport-wg"));
        assert_eq!(net.endpoint_transport(Phone), Some("transport-tls"));
        assert_eq!(net.endpoint_acl(Contact), (Some("0.0.0.0/0.0.0.0,::/0".into()), Some("10.77.0.0/24".into())));
        assert_eq!(net.endpoint_acl(Phone), (Some("10.77.0.0/24".into()), None));
        // A LAN server ignores WG_SUBNET; internet mode without it keeps contacts on TLS, with no lists.
        let lan = SipArgs { wg_subnet: Some(t), ..SipArgs::test(SipMode::Lan, false) };
        assert_eq!((lan.endpoint_transport(Contact), lan.endpoint_acl(Contact)), (None, (None, None)));
        let bare = SipArgs::test(SipMode::Internet, false);
        assert_eq!((bare.endpoint_transport(Contact), bare.endpoint_acl(Phone)), (Some("transport-tls"), (None, None)));
    }

    #[test]
    fn tunnel_subnets() {
        let t = parse_subnet("10.77.0.0/24").unwrap();
        assert_eq!(t.server(), Ipv4Addr::new(10, 77, 0, 1));
        assert_eq!(t.peer(0), Some(Ipv4Addr::new(10, 77, 0, 2)));
        assert_eq!(t.capacity(), 253);
        assert_eq!(t.peer(252), Some(Ipv4Addr::new(10, 77, 0, 254)));
        assert_eq!(t.peer(253), None);
        assert_eq!(t.index(Ipv4Addr::new(10, 77, 0, 9)), Some(7));
        assert_eq!(t.index(Ipv4Addr::new(10, 77, 0, 1)), None);
        for bad in ["10.77.0.1/24", "8.8.8.0/24", "10.77.0.0/8", "10.77.0.0/30", "10.77.0.0", "fd00::/64"] {
            assert!(parse_subnet(bad).is_err(), "{bad}");
        }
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
