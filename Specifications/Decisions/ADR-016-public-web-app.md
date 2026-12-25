# ADR-016: The Parents' Web App on the Internet, on 443

## Status
Accepted (2026-12-23). Applies to an internet‑facing server; a LAN‑only server keeps [ADR-015](ADR-015-lan-https-front-door.md). Adds [FR-SEC-021](../Requirements/domain/security-and-privacy.md#2-exposure).

## Context
An internet‑facing server ([ADR-007](ADR-007-internet-facing-mutual-tls.md)) needs parents to manage their household from anywhere, phones included. ADR-015 kept the web app on the home LAN, and left its internet protection for later ([management.md §7](../Requirements/domain/management.md#7-deferred)). Sign‑in already resisted a stolen database (argon2id, hashed emails, encrypted names) but had no limit on guessing, and each password check costs about 19 MB, so a burst of sign‑ins could exhaust a small server.

Putting the app behind WireGuard was the alternative: nothing reachable without a key. It needs WireGuard on every parent device, including the computer that sets up phones over USB, a first configuration delivered outside the app, and on iPhones it competes with any other VPN the parent uses (one at a time).

## Decision
1. **The app is served on 443 to everyone**, through Caddy on the same host. The service listens on loopback only.
2. **The service limits guessing itself** ([management-api §5](../Design/backend/management-api.md#5-internet-exposure)): per client address and per account on sign‑in, per address on first‑login codes, and failures from all addresses together, 429 past a limit; password checks a few at a time. Each failure is logged, with the address and never the email, for fail2ban.
3. **Security headers are set by the service** and repeated by Caddy only where missing: a strict content security policy, no framing, Web Serial allowed and other device permissions off, HSTS over HTTPS.
4. **The host adds its own layers** (deployment's to own): Let's Encrypt over TLS‑ALPN‑01 on 443, so port 80 stays closed and no DNS credential sits on the server; request size and timeout limits in Caddy; no access log, since setup codes travel in URL paths; fail2ban on the service's `auth failed` line with an alert on each ban, banning on 443 only (a household's phones share its address, so a parent's typos must not cut their 5061; likewise the SIP jail bans on 5061 only, so a phone with a stale password doesn't lock its parents out of the app that fixes it); per‑source connection limits in the firewall; an outside uptime check and a certificate expiry alert; and a switch that closes 443 to all but the home network, by hand or automatically on a burst of bans or the service's `auth paused` line, reopening after a set time, with an alert. Calls are unaffected: phones use their own port.
5. **Not now:** a rate‑limiting Caddy build (a custom build to maintain, covered by 2–4), geo‑blocking (breaks parents abroad), and a second factor (still deferred, decided before other families join).

## Alternatives

| Option | Why not |
|---|---|
| WireGuard for parents' devices | Strongest, but every parent device needs it, including the setup computer, and iPhones allow one VPN at a time |
| Limits in Caddy only (`caddy-ratelimit`) | A custom Caddy build to keep patched, and Caddy can't count per account |
| Limits in a database table | Survives restarts, but adds writes on every failed attempt; an in‑process count is enough for one server |
| Let's Encrypt over DNS‑01 | No open port, but puts a DNS API credential on the server that can change the domain's records |

## Consequences
- [FR-SEC-021](../Requirements/domain/security-and-privacy.md#2-exposure) is new and holds for any internet‑facing web app.
- A parent can be locked out for 15 minutes by someone failing sign‑ins to their email on purpose; the right password still works once the window ends. Accepted for a small service; a second factor would let the per‑account limit be looser.
- Counts reset when the service restarts.
- Closing 443, or the overall limit, locks every parent out of the app for a while; that is what a flood would do anyway, and the operator is alerted. Neither helps against a flood that fills the home's connection; only an upstream service could, and that would see parents' traffic.
- The `auth failed` line format is an interface with deployment's fail2ban filter; change both together.
- ADR-015's note that an internet‑facing server would use DNS‑01 is replaced by TLS‑ALPN‑01 here.
- The second factor stays deferred ([management.md §7](../Requirements/domain/management.md#7-deferred)).
