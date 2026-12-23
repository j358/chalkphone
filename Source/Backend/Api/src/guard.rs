//! Limits on the endpoints anyone can reach, for a web app open to the internet (management-api §5): sign-in
//! and first-login codes. Failures are counted per client address and per account; past a limit the endpoint
//! answers 429 until the window ends. Password checks (argon2, about 19 MB each) run a few at a time, so a burst
//! can't exhaust memory. Failures from every address together have a limit too, against guessing spread over
//! many addresses and accounts (credential stuffing): past it, sign-in and codes pause for everyone until the
//! window ends. Every failure and refusal is logged as one line, `auth failed ip=<addr> what=<what>` or
//! `auth throttled ip=<addr> what=<what>`, and the pause once as `auth paused failures=<n>`, for fail2ban and the
//! host's alerts; never with the email (ADR-012).

use std::collections::HashMap;
use std::net::{IpAddr, Ipv6Addr, SocketAddr};
use std::sync::Mutex;
use std::time::{Duration, Instant};

use axum::extract::{ConnectInfo, FromRequestParts};
use axum::http::request::Parts;
use tokio::sync::{Semaphore, SemaphorePermit};

use crate::error::{AppError, AppResult};

/// How long failures count for.
pub const WINDOW: Duration = Duration::from_secs(15 * 60);
/// Failures from one address (an IPv6 /64) within the window before it is refused.
pub const PER_ADDRESS: u32 = 10;
/// Failed sign-ins for one account within the window before it is refused, from anywhere. A parent locked out
/// this way waits out the window; a correct password resets the count.
pub const PER_ACCOUNT: u32 = 10;
/// Failures from all addresses together within the window before sign-in and codes pause for everyone.
pub const OVERALL: u32 = 100;
/// Password checks running at once; more wait, up to `HASH_WAIT`.
pub const HASHES: usize = 2;
const HASH_WAIT: Duration = Duration::from_secs(10);
/// Entries kept before expired ones are swept.
const SWEEP_AT: usize = 10_000;

struct Window {
    start: Instant,
    fails: u32,
}

pub struct Guard {
    addresses: Mutex<HashMap<IpAddr, Window>>,
    accounts: Mutex<HashMap<[u8; 32], Window>>,
    overall: Mutex<HashMap<(), Window>>,
    hashes: Semaphore,
}

impl Default for Guard {
    fn default() -> Self {
        Self {
            addresses: Mutex::default(),
            accounts: Mutex::default(),
            overall: Mutex::default(),
            hashes: Semaphore::new(HASHES),
        }
    }
}

/// An IPv6 client is counted by its /64, which one home or phone usually holds whole.
fn bucket(ip: IpAddr) -> IpAddr {
    match ip {
        IpAddr::V6(v6) if v6.to_ipv4_mapped().is_none() => {
            let s = v6.segments();
            IpAddr::V6(Ipv6Addr::new(s[0], s[1], s[2], s[3], 0, 0, 0, 0))
        }
        IpAddr::V6(v6) => IpAddr::V4(v6.to_ipv4_mapped().unwrap()),
        v4 => v4,
    }
}

/// Time left before `key` may try again, if it is over `limit`.
fn blocked<K: std::hash::Hash + Eq>(map: &Mutex<HashMap<K, Window>>, key: &K, limit: u32, now: Instant) -> Option<Duration> {
    let map = map.lock().unwrap();
    let w = map.get(key)?;
    let end = w.start + WINDOW;
    (w.fails >= limit && now < end).then(|| end - now)
}

/// Counts a failure; returns the count in the current window.
fn count<K: std::hash::Hash + Eq>(map: &Mutex<HashMap<K, Window>>, key: K, now: Instant) -> u32 {
    let mut map = map.lock().unwrap();
    if map.len() >= SWEEP_AT {
        map.retain(|_, w| now < w.start + WINDOW);
    }
    let w = map.entry(key).or_insert(Window { start: now, fails: 0 });
    if now >= w.start + WINDOW {
        *w = Window { start: now, fails: 0 };
    }
    w.fails += 1;
    w.fails
}

impl Guard {
    /// Refuses with 429 while the address, or the account when given, is over its limit.
    pub fn check(&self, ip: IpAddr, account: Option<&[u8; 32]>, what: &str, now: Instant) -> AppResult<()> {
        let wait = blocked(&self.addresses, &bucket(ip), PER_ADDRESS, now)
            .into_iter()
            .chain(account.and_then(|a| blocked(&self.accounts, a, PER_ACCOUNT, now)))
            .chain(blocked(&self.overall, &(), OVERALL, now))
            .max();
        match wait {
            Some(wait) => {
                tracing::warn!(target: "auth", ip = %ip, what = %what, "auth throttled");
                Err(AppError::TooMany(wait))
            }
            None => Ok(()),
        }
    }

    /// Counts a failure against the address and the account, and logs it.
    pub fn failed(&self, ip: IpAddr, account: Option<[u8; 32]>, what: &str, now: Instant) {
        tracing::warn!(target: "auth", ip = %ip, what = %what, "auth failed");
        count(&self.addresses, bucket(ip), now);
        if let Some(a) = account {
            count(&self.accounts, a, now);
        }
        if count(&self.overall, (), now) == OVERALL {
            tracing::warn!(target: "auth", failures = OVERALL, "auth paused");
        }
    }

    /// A correct password clears its account's count (not its address's: a household's NAT is shared).
    pub fn succeeded(&self, account: &[u8; 32]) {
        self.accounts.lock().unwrap().remove(account);
    }

    /// A turn to check or set a password; 503 if none frees up in time.
    pub async fn hashing(&self) -> AppResult<SemaphorePermit<'_>> {
        match tokio::time::timeout(HASH_WAIT, self.hashes.acquire()).await {
            Ok(Ok(p)) => Ok(p),
            _ => Err(AppError::Busy),
        }
    }
}

/// The client's address. Behind Caddy on the same host the peer is loopback, and the client is the last
/// `X-Forwarded-For` entry, the one Caddy added; from any other peer the header is ignored, so a client can't
/// choose its own address, and the logged address is never loopback when Caddy has a real one.
pub struct ClientIp(pub IpAddr);

pub fn client_ip(peer: Option<IpAddr>, forwarded_for: Option<&str>) -> IpAddr {
    let unknown = IpAddr::from([0, 0, 0, 0]);
    match peer {
        Some(p) if p.is_loopback() => forwarded_for
            .and_then(|v| v.rsplit(',').next())
            .and_then(|last| last.trim().parse().ok())
            .unwrap_or(p),
        Some(p) => p,
        None => unknown,
    }
}

impl<S: Send + Sync> FromRequestParts<S> for ClientIp {
    type Rejection = std::convert::Infallible;

    async fn from_request_parts(parts: &mut Parts, _: &S) -> Result<Self, Self::Rejection> {
        let peer = parts.extensions.get::<ConnectInfo<SocketAddr>>().map(|c| c.0.ip());
        let xff = parts.headers.get("x-forwarded-for").and_then(|v| v.to_str().ok());
        Ok(ClientIp(client_ip(peer, xff)))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const A: IpAddr = IpAddr::V4(std::net::Ipv4Addr::new(203, 0, 113, 5));
    const B: IpAddr = IpAddr::V4(std::net::Ipv4Addr::new(198, 51, 100, 9));

    // Tests: DS-MGT-001 (management-api) [FR-SEC-021] (an address is refused after 10 failures, until the window ends)
    #[test]
    fn an_address_is_refused_after_its_limit_until_the_window_ends() {
        let g = Guard::default();
        let t0 = Instant::now();
        for _ in 0..PER_ADDRESS {
            assert!(g.check(A, None, "sign_in", t0).is_ok());
            g.failed(A, None, "sign_in", t0);
        }
        assert!(matches!(g.check(A, None, "sign_in", t0), Err(AppError::TooMany(w)) if w == WINDOW));
        assert!(g.check(B, None, "sign_in", t0).is_ok(), "another address is unaffected");
        assert!(g.check(A, None, "sign_in", t0 + WINDOW).is_ok(), "the window ends");
    }

    // Tests: DS-MGT-001 (management-api) [FR-SEC-021] (an account is refused after 10 failures from anywhere; its password clears it)
    #[test]
    fn an_account_is_refused_from_every_address_and_cleared_by_its_password() {
        let g = Guard::default();
        let t0 = Instant::now();
        let acct = [7u8; 32];
        for i in 0..PER_ACCOUNT {
            g.failed(IpAddr::from([10, 0, 0, i as u8]), Some(acct), "sign_in", t0);
        }
        assert!(g.check(B, Some(&acct), "sign_in", t0).is_err());
        assert!(g.check(B, Some(&[8u8; 32]), "sign_in", t0).is_ok(), "other accounts are unaffected");
        g.succeeded(&acct);
        assert!(g.check(B, Some(&acct), "sign_in", t0).is_ok());
    }

    // Tests: DS-MGT-001 (management-api) [FR-SEC-021] (failures spread over many addresses and accounts pause sign-in for everyone)
    #[test]
    fn failures_from_everywhere_together_pause_sign_in() {
        let g = Guard::default();
        let t0 = Instant::now();
        for i in 0..OVERALL {
            let ip = IpAddr::from([10, (i / 250) as u8, 0, (i % 250) as u8]);
            assert!(g.check(ip, None, "sign_in", t0).is_ok());
            g.failed(ip, Some([i as u8; 32]), "sign_in", t0);
        }
        assert!(g.check(B, Some(&[255u8; 32]), "sign_in", t0).is_err(), "a fresh address and account wait too");
        assert!(g.check(B, None, "sign_in", t0 + WINDOW).is_ok());
    }

    #[test]
    fn ipv6_counts_per_64() {
        let g = Guard::default();
        let t0 = Instant::now();
        for i in 0..PER_ADDRESS {
            g.failed(format!("2001:db8:1:2::{i:x}").parse().unwrap(), None, "sign_in", t0);
        }
        assert!(g.check("2001:db8:1:2:ffff::1".parse().unwrap(), None, "sign_in", t0).is_err());
        assert!(g.check("2001:db8:1:3::1".parse().unwrap(), None, "sign_in", t0).is_ok());
    }

    // Tests: DS-MGT-001 (management-api) [FR-SEC-021] (the client address comes from X-Forwarded-For only behind a loopback proxy)
    #[test]
    fn forwarded_for_is_believed_only_from_loopback() {
        let loopback = IpAddr::from([127, 0, 0, 1]);
        let lo = Some(loopback);
        assert_eq!(client_ip(lo, Some("198.51.100.9")), B);
        assert_eq!(client_ip(lo, Some("1.2.3.4, 203.0.113.5")), A, "the entry Caddy added, not the client's own");
        assert_eq!(client_ip(lo, None), loopback);
        assert_eq!(client_ip(Some(A), Some("198.51.100.9")), A, "a direct client can't pick its address");
    }

    #[tokio::test]
    async fn password_checks_run_a_few_at_a_time() {
        let g = Guard::default();
        let held = take_turns(&g, HASHES).await;
        assert_eq!(g.hashes.available_permits(), 0);
        drop(held);
        assert_eq!(g.hashes.available_permits(), HASHES);
    }

    async fn take_turns(g: &Guard, n: usize) -> Vec<SemaphorePermit<'_>> {
        let mut v = Vec::new();
        for _ in 0..n {
            v.push(g.hashing().await.unwrap());
        }
        v
    }
}
