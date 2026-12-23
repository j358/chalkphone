# Contacts' Apps over WireGuard (DS-SEC-004)

> **Realises:** [FR-SEC-022, FR-SEC-023](../../Requirements/domain/security-and-privacy.md#2-exposure), [FR-MGT-006](../../Requirements/domain/management.md#2-phones-contacts-and-numbers); keeps [FR-SEC-010, FR-SEC-012](../../Requirements/domain/security-and-privacy.md)
>
> **Decision basis:** [ADR-017 Contacts' apps over WireGuard](../../Decisions/ADR-017-contacts-apps-over-wireguard.md)
>
> **Status:** specified. Nothing built.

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
| `wireguard` service (compose, host network, `NET_ADMIN`) | this repo | Owns the interface and the server's key; applies the peer list from the database |
| Web service | this repo | Makes contacts' key pairs, keeps their public keys and addresses, serves the setup and Linphone links |
| Asterisk | this repo | A TCP transport on the tunnel address only; contacts' accounts bound to it |
| UDP port forward, firewall on the interface, tunnel subnet | deployment | As for 5061 ([FR-SEC-007](../../Requirements/domain/security-and-privacy.md#2-exposure)) |

Only `SIP_MODE=internet` starts the tunnel. Settings (`.env`): `WG_PORT` (UDP), `WG_SUBNET` (a private IPv4 /24 or IPv6 /64; the server takes its first address, A), `WG_ENDPOINT` (the public name or address mobiles dial, with the port), `WG_IFACE` (the interface name, default `wg0`, so deployment's firewall and gate rules can match it). No defaults for the subnet or endpoint in tracked files.

## 2. Tunnel

- **Server side:** one peer per contact account, `AllowedIPs` = that peer's single address. No IP forwarding on the interface. The interface accepts only, and only to A: TCP to Asterisk's tunnel port, UDP to the RTP range (the same 10000–10099 as the public side), and, if §6 is on, TCP 443. Everything else from a peer is dropped, so peers can't reach each other, the host's other services, or any other network ([FR-SEC-022](../../Requirements/domain/security-and-privacy.md#2-exposure)). The firewall rule set is deployment's, and so is letting `WG_IFACE` through the 443 gate when it is closed (§6); the `wireguard` service refuses to start if forwarding is on for the interface.
- **Mobile side** (the config the server hands out):

  ```
  [Interface]
  PrivateKey = <made by the server, shown once>
  Address    = <peer address>/32        (or /128)
  [Peer]
  PublicKey  = <server>
  Endpoint   = <WG_ENDPOINT>
  AllowedIPs = <A>/32                   (or /128): the server's tunnel address only;
                                        with §6 on, also <public address>/32
  PersistentKeepalive = 25
  ```

  No `DNS` line: the mobile keeps its own DNS. Only traffic to A (and, with §6, to the public address) enters the tunnel.
- **Addresses:** taken from `WG_SUBNET` in order, never reused while a peer holds one; a removed contact's address is freed.

## 3. Keys

- **Server key:** made by the `wireguard` service at its first start, on its own volume, readable by that service only. It publishes the public key to the database (`wg_server`), where the web service reads it for configs. The web service never sees the private key.
- **Contacts' keys:** the web service makes an X25519 key pair when a parent starts "Set up app" for a contact. The response carries the config (as text, a `.conf` download and a QR code), `Cache-Control: no-store`, and the server keeps only the public key and address (`wg_peers`: account, public key, address, created). The private key is in no log, table or later response ([FR-SEC-023](../../Requirements/domain/security-and-privacy.md#2-exposure)).
- **Again:** setting up the same contact's app again replaces its public key; the old tunnel stops at the next sync.
- **Removal:** removing a contact, turning it off ([tls-and-srtp §5](tls-and-srtp.md#5-disabling-an-account)) or removing its household deletes or disables its peer row.
- **Sync:** the `wireguard` service reads the peer list (public key, address, enabled) through a read‑only role that sees only that view, and applies it with `wg syncconf` on a database notification and every 5 s otherwise. A change reaches the interface within 5 s. It writes back each peer's latest handshake time, for the setup page.

## 4. SIP and media inside the tunnel

- **Transport:** `transport-wg`, TCP, bound to A only, port `WG_SIP_PORT` (default 5060). It has no `external_signaling_address` or `external_media_address`, and its `local_net` includes `WG_SUBNET`, so SDP sent to a tunnel peer carries A and its audio stays in the tunnel rather than going to the public address and through the forward. Nothing listens for SIP on the server's public addresses except mutual TLS on 5061 ([FR-SEC-009](../../Requirements/domain/security-and-privacy.md#2-exposure)).
- **Contacts' endpoints** in internet mode: `transport=transport-wg`, `media_encryption=sdes`, `media_encryption_optimistic=no`, `direct_media=no`, and an `acl` that permits `WG_SUBNET` only. **Phones' endpoints** deny `WG_SUBNET`, so a phone's SIP login can't be used through someone's tunnel. The web service writes both at account creation and brings existing accounts into line at start, as it does for the server mode ([tls-and-srtp §1](tls-and-srtp.md#1-server-modes)).
- **Media:** RTP and SRTP to A from the same range as phones; `strictrtp=yes` ([FR-SEC-011](../../Requirements/domain/security-and-privacy.md#3-privacy-of-calls)). No ICE or STUN: the tunnel has no NAT between Linphone and Asterisk.

## 5. Linphone's settings link

- **Making it:** "Set up app" also makes a Linphone settings token: 128 random bits, valid 15 minutes, one fetch. The server stores its SHA‑256 and the contact's number, never the token ([FR-SEC-012](../../Requirements/domain/security-and-privacy.md#4-provisioning-secrets)).
- **Fetching it:** `GET /p/<token>` on the public web app, no session needed (the token is the secret). On the first valid fetch the server issues a fresh SIP password for the contact, so the previous one stops, marks the token used, and returns Linphone's XML with `Cache-Control: no-store`. Later fetches, and expired tokens, get 410. The password is in that response only.
- **The XML:** identity `sip:<number>@<A>`, proxy and route `<sip:A:WG_SIP_PORT;transport=tcp>`, `media_encryption=srtp` mandatory, ICE off, `transient_provisioning=1` so Linphone doesn't fetch it again at each start. No name: the server has none in plaintext ([FR-MGT-019](../../Requirements/domain/management.md#6-names)). On a LAN‑only server, the proxy is `SIP_HOST` over UDP and SRTP follows `SIP_SRTP`.
- **Delivery:** a QR code holding the URL, for Linphone's "fetch remote configuration" scanner, and a `linphone-config:` link to tap when the page is open on the mobile *(both to check on iOS and Android Linphone)*.

## 6. The web app over the tunnel (optional)

When deployment closes public 443 ([ADR-016](../../Decisions/ADR-016-public-web-app.md) decision 4), mobiles with a tunnel can still reach the app over it, at its usual public name and certificate. Off until deployment has tested it.

- **Routing:** the mobile's DNS still answers the public address. With §6 on, the config's `AllowedIPs` also holds that address (/32), so connections to it enter the tunnel.
- **Answering:** the server doesn't own the public address (the router does), so on `WG_IFACE` only, deployment redirects TCP 443 for it to A (a DNAT; replies follow by connection tracking). Caddy listens on all addresses, so it answers there with the public certificate. The public address is not added to the server as a local address. Deployment keeps the rule's address current.
- **Mobiles only:** the endpoint resolves to the same address now in `AllowedIPs`. The iOS and Android WireGuard apps keep their own UDP outside the tunnel *(reasoned, to confirm on devices)*; desktop `wg-quick` would loop. Only mobiles are in scope.
- **More enters the tunnel:** every connection from that mobile to the home public address goes in, 5061 and any other forward included. The firewall drops all but 443 to A, so this costs nothing but is wider than §2's default.
- **Address in the config:** the public address is written into configs handed out once. If it changes, each contact's tunnel must be set up again; the app marks every contact "set up app again" when it sees the address change.
- **Not chosen:** the app at `https://A/` with the internal CA's certificate. No address in configs, but each mobile would have to trust the ChalkPhone root.

## 7. Setup page

On the contact's page, "Set up app":

1. **Tunnel** (internet mode only): "Install WireGuard", then a QR code to scan in the WireGuard app, or "Add to WireGuard" (the `.conf` file) on the mobile. Shown once; leaving the page means starting again, which replaces the key. Ticks when the server sees the tunnel's first handshake.
2. **Linphone:** "Install Linphone", then a QR code for Linphone's scanner, or "Open in Linphone" on the mobile. Counts down its 15 minutes. Ticks when the contact registers.

Both steps can be redone separately. A note says calls may only ring while Linphone is open, until push notifications are solved ([ADR-017 Consequences](../../Decisions/ADR-017-contacts-apps-over-wireguard.md#consequences)).

## 8. Verification plan

| Check | How |
|---|---|
| Tunnel scope | From a peer: Asterisk's tunnel port and the RTP range answer; SSH, Postgres, another peer's address, the host's LAN and the internet don't |
| Server key unreadable to web | The web container has no path to the `wireguard` volume |
| Contact key not stored | After setup, no table, log or later response holds the private key |
| Removal | Remove or turn off a contact: its tunnel stops within 5 s, and its registration with it |
| Re‑setup | Set up again: the old config no longer handshakes |
| Accounts per path | A contact's login over 5061 (with a phone certificate) is refused; a phone's login through a tunnel is refused |
| SRTP | A call offer from the tunnel without SDES gets 488 |
| Media in the tunnel | SDP sent to a tunnel peer carries A, and its RTP arrives on `WG_IFACE`, not through the public forward |
| Web over tunnel (§6) | With public 443 closed by the gate: the app loads through a mobile's tunnel with its public certificate; 5061 sent into the tunnel is dropped |
| Settings link | Second fetch, and a fetch after 15 minutes, get 410; the previous SIP password stops after the first fetch |
| Real devices | WireGuard and Linphone on an iPhone and an Android phone: set up by QR and by link, call a phone both ways, note whether an incoming call rings with Linphone in the background |
