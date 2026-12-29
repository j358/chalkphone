# Contacts' Apps over WireGuard (DS-SEC-004)

> **Realises:** [FR-SEC-022, FR-SEC-023](../../Requirements/domain/security-and-privacy.md#2-exposure), [FR-MGT-006](../../Requirements/domain/management.md#2-phones-contacts-and-numbers); keeps [FR-SEC-010, FR-SEC-012](../../Requirements/domain/security-and-privacy.md)
>
> **Decision basis:** [ADR-017 Contacts' apps over WireGuard](../../Decisions/ADR-017-contacts-apps-over-wireguard.md)
>
> **Status:** partial. Built (2026‑12‑24): the settings, the `wireguard` service, Asterisk's tunnel transport and the endpoints' source lists, contacts' keys and addresses, Linphone's settings link, and the setup page. Tested with unit and database tests and the page against a simulated API. **Not yet run on a server or a mobile:** §8's checks are to do.

How a contact's softphone (Linphone) reaches an internet‑facing server. ChalkPhone's phones don't use any of this: they keep mutual TLS on 5061 ([tls-and-srtp.md](tls-and-srtp.md)). On a LAN‑only server, contacts' apps register on the LAN as before and only §5 applies.

## 1. Shape

```
mobile                                   server (internet mode)
  WireGuard app ── UDP, one port ──────►  wg interface, tunnel address A
  Linphone ─ SIP/TCP + SRTP, to A ─────►  Asterisk transport-wg (A only)
  browser ── HTTPS 443 (public) ───────►  Caddy → web: setup pages, Linphone settings link
```

| Part | Owner | Role |
|---|---|---|
| `wireguard` service (compose profile `wireguard`, host network, `NET_ADMIN`; `Source/Backend/WireGuard`) | this repo | Owns the interface and the server's key; applies the peer list from the database |
| Web service | this repo | Makes contacts' key pairs, keeps their public keys and addresses, serves the setup and Linphone links |
| Asterisk | this repo | A TCP transport on the tunnel address only; contacts' accounts bound to it |
| UDP port forward, firewall on the interface, tunnel subnet | deployment | As for 5061 ([FR-SEC-007](../../Requirements/domain/security-and-privacy.md#2-exposure)) |

Only `SIP_MODE=internet` with `WG_SUBNET` set uses the tunnel; deployment turns the service on with the `wireguard` profile. Settings (`.env`): `WG_PORT` (UDP), `WG_SUBNET` (a private IPv4 subnet, prefix /16 to /29, used for nothing else; the server takes its first address, A), `WG_ENDPOINT` (the public name or address mobiles dial, with the port), `WG_IFACE` (the interface name, default `wg0`, so deployment's firewall rules can match it), `WG_SIP_PORT` (default 5060) and `WG_DB_PASSWORD` (the service's database login). No defaults for the subnet or endpoint in tracked files. IPv6 tunnel subnets are not supported.

## 2. Tunnel

- **Server side:** one peer per contact account, `AllowedIPs` = that peer's single address. No IP forwarding on the interface. The interface accepts only, and only to A: TCP to Asterisk's tunnel port, and UDP to the RTP range (the same 10000–10099 as the public side). Not 443: the web app is public only (§6). Everything else from a peer is dropped, so peers can't reach each other, the host's other services, or any other network ([FR-SEC-022](../../Requirements/domain/security-and-privacy.md#2-exposure)). The firewall rule set is deployment's, including dropping all forwarded traffic from and to `WG_IFACE`: Docker turns forwarding on for every new interface, and the service can't turn it off (its `/proc/sys` is read‑only), so it only logs a warning when forwarding is on. The host must have the `wireguard` kernel module loaded at boot: the service has `NET_ADMIN` but not `SYS_MODULE`, so it can't load it, and stops with that message if it is missing.
- **Mobile side** (the config the server hands out):

  ```
  [Interface]
  PrivateKey = <made by the server, shown once>
  Address    = <peer address>/32        (or /128)
  [Peer]
  PublicKey  = <server>
  Endpoint   = <WG_ENDPOINT>
  AllowedIPs = <A>/32                   (or /128): the server's tunnel address only
  PersistentKeepalive = 25
  ```

  No `DNS` line: the mobile keeps its own DNS, and nothing but traffic to A enters the tunnel. The config holds no address of the home: `Endpoint` is `WG_ENDPOINT` by name. The WireGuard apps resolve it when the tunnel starts, so after a (rare) change of the home's public address, a running tunnel recovers when the mobile changes network or the tunnel is restarted; no one is set up again.
- **Addresses:** the lowest free one in `WG_SUBNET`, never reused while a peer holds one; setting up again keeps the contact's address; a removed contact's address is freed.

## 3. Keys

- **Server key:** made by the `wireguard` service at its first start, on its own volume (`wireguard-data`), mounted by that service only, at `server.key` in the volume's root (`peers.conf` beside it is rewritten from the database and the key at every sync). Losing it means setting up every contact's tunnel again, so it belongs in the server's backups. It publishes the public key to the database (`app.wg_server`, through `app.wg_set_server_key`), where the web service reads it for configs. The web service never sees the private key. The interface stays up when the service stops, so Asterisk's transport on A keeps its address; Asterisk waits up to 60 s at start for the interface.
- **Contacts' keys:** the web service makes an X25519 key pair when a parent starts "Set up app" for a contact. The response carries the config (as text, a `.conf` download and a QR code), `Cache-Control: no-store`, and the server keeps only the public key and address (`wg_peers`: account, public key, address, created). The private key is in no log, table or later response ([FR-SEC-023](../../Requirements/domain/security-and-privacy.md#2-exposure)).
- **Again:** setting up the same contact's app again replaces its public key; the old tunnel stops at the next sync.
- **Removal:** removing a contact, turning it off ([tls-and-srtp §5](tls-and-srtp.md#5-disabling-an-account)) or removing its household deletes or disables its peer row.
- **Sync:** the `wireguard` service reads the peer list (`app.v_wg_peers`: public key and address of enabled contacts) every 2 s through its own role, `chalkphone_wg`, which may read only that view and call `app.wg_set_server_key` and `app.wg_set_handshake`. It writes `peers.conf` and applies it with `wg syncconf` only when the list has changed (and always on its first pass), so a change reaches the interface within about 2 s and an idle server writes nothing. It writes back each peer's latest handshake when it changes, for the setup page. The web service sets the role's password from `WG_DB_PASSWORD` at start, as for the dialplan's role.

## 4. SIP and media inside the tunnel

- **Transport:** `transport-wg`, TCP, bound to A only, port `WG_SIP_PORT` (default 5060). It has no `external_signaling_address` or `external_media_address`, and its `local_net` includes `WG_SUBNET`, so SDP sent to a tunnel peer carries A and its audio stays in the tunnel rather than going to the public address and through the forward. Nothing listens for SIP on the server's public addresses except mutual TLS on 5061 ([FR-SEC-009](../../Requirements/domain/security-and-privacy.md#2-exposure)).
- **Contacts' endpoints** in internet mode: `transport=transport-wg`, `media_encryption=sdes`, `media_encryption_optimistic=no`, `direct_media=no`, and an `acl` that permits `WG_SUBNET` only. **Phones' endpoints** deny `WG_SUBNET`, so a phone's SIP login can't be used through someone's tunnel. The web service writes both at account creation and brings existing accounts into line at start, as it does for the server mode ([tls-and-srtp §1](tls-and-srtp.md#1-server-modes)).
- **Media:** RTP and SRTP to A from the same range as phones; `strictrtp=yes` ([FR-SEC-011](../../Requirements/domain/security-and-privacy.md#3-privacy-of-calls)). No ICE or STUN: the tunnel has no NAT between Linphone and Asterisk.

## 5. Linphone's settings link

- **Making it:** "Set up app" also makes a Linphone settings token: 128 random bits, valid 15 minutes, one fetch. The server stores its SHA‑256 and the contact's number, never the token ([FR-SEC-012](../../Requirements/domain/security-and-privacy.md#4-provisioning-secrets)).
- **Fetching it:** `GET /p/<token>` on the public web app, no session needed (the token is the secret). On the first valid fetch the server issues a fresh SIP password for the contact, so the previous one stops, marks the token used, and returns Linphone's XML with `Cache-Control: no-store`. Later fetches, and expired tokens, get 410. The password is in that response only.
- **The XML:** identity `sip:<number>@<A>`, proxy and route `<sip:A:WG_SIP_PORT;transport=tcp>`, `media_encryption=srtp` mandatory, ICE off, `transient_provisioning=1` so Linphone doesn't fetch it again at each start. No name: the server has none in plaintext ([FR-MGT-019](../../Requirements/domain/management.md#6-names)). On a LAN‑only server, the proxy is `SIP_HOST` over UDP and SRTP follows `SIP_SRTP`.
- **Delivery:** a QR code holding the URL, for Linphone's "fetch remote configuration" scanner, and a `linphone-config:` link to tap when the page is open on the mobile *(both to check on iOS and Android Linphone)*.

## 6. The web app over the tunnel: not chosen

The web app is on public 443 only ([ADR-016](../../Decisions/ADR-016-public-web-app.md)). If deployment closes 443, it is closed to tunnel peers too. Two ways to reach it through the tunnel were considered and not taken:

- **Routing the home's public address into the tunnel**, with the server answering for it there (a DNAT on `WG_IFACE`). `AllowedIPs` can't hold a name, so the public address would be written into every contact's config, and a change of address would mean setting up every contact's tunnel again. It would also only work on mobiles: desktop `wg-quick` loops when the endpoint address is also in `AllowedIPs`.
- **The app at `https://A/`** with the internal CA's certificate. No address in configs, but each mobile would have to trust the ChalkPhone root.

## 7. Setup page

On the contact's page, "Set up app":

1. **Tunnel** (internet mode only): "Install WireGuard", then either "Show QR code", to scan in the WireGuard app and name `ChalkPhone-<number>`, or "Download on this phone", a plain form post that the server answers with the file `ChalkPhone-<number>.conf` (`Content-Disposition: attachment`), so every mobile browser keeps the name and WireGuard takes it as the tunnel's name. The name is `Chalk-<number>` where that would pass WireGuard's 15 characters. Each makes a new key. Shown once; leaving the page means starting again, which replaces the key (after a confirm, if the contact had one). Ticks when the server sees a handshake since the key was made.
2. **Linphone:** "Install Linphone", then a QR code for Linphone's scanner, or "Open in Linphone" on the mobile. Counts down its 15 minutes. Ticks when Linphone has fetched its settings, and again when the contact registers (`GET /api/contacts/{number}/tunnel` reports all three).

On an internet‑facing server without a tunnel, the panel says contacts' apps can't connect yet. A separate panel still issues a SIP login to type by hand, for another app.

Both steps can be redone separately. A note says calls may only ring while Linphone is open, until push notifications are solved ([ADR-017 Consequences](../../Decisions/ADR-017-contacts-apps-over-wireguard.md#consequences)).

## 8. Verification plan

| Check | How |
|---|---|
| Tunnel scope | From a peer: Asterisk's tunnel port and the RTP range answer; 443, SSH, Postgres, another peer's address, the host's LAN and the internet don't |
| Server key unreadable to web | The web container has no path to the `wireguard` volume |
| Contact key not stored | After setup, no table, log or later response holds the private key |
| Removal | Remove or turn off a contact: its tunnel stops within 5 s, and its registration with it |
| Re‑setup | Set up again: the old config no longer handshakes |
| Accounts per path | A contact's login over 5061 (with a phone certificate) is refused; a phone's login through a tunnel is refused |
| SRTP | A call offer from the tunnel without SDES gets 488 |
| Media in the tunnel | SDP sent to a tunnel peer carries A, and its RTP arrives on `WG_IFACE`, not through the public forward |
| Settings link | Second fetch, and a fetch after 15 minutes, get 410; the previous SIP password stops after the first fetch |
| Real devices | WireGuard and Linphone on an iPhone and an Android phone: set up by QR and by link, call a phone both ways, note whether an incoming call rings with Linphone in the background |
