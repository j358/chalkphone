# ADR-017: Contacts' Apps Reach an Internet‑Facing Server over WireGuard

## Status
Accepted (2026-12-24). Applies to an internet‑facing server ([ADR-007](ADR-007-internet-facing-mutual-tls.md)); a LAN‑only server keeps contacts' apps on the LAN. Adds [FR-SEC-022, FR-SEC-023](../Requirements/domain/security-and-privacy.md#2-exposure); amends FR-SEC-008, FR-SEC-009 and [FR-MGT-006](../Requirements/domain/management.md#2-phones-contacts-and-numbers).

## Context
On an internet‑facing server, SIP is mutual TLS only: a device without a phone CA certificate fails the handshake. ChalkPhone's phones make a key and get a certificate during setup. Contacts' apps can't: Linphone, the app contacts use, can't load a client certificate on iOS (ADR-007's 2026‑12‑22 amendment), so parents' and grandparents' mobiles have had no route to an internet‑facing server.

ADR-007 named WireGuard as the fallback. ADR-016 rejected WireGuard for the web app, because every parent device would need it, including the computer that sets up phones. The SIP case is narrower: only the softphone needs the tunnel, and only on the mobile it runs on.

## Decision
1. **Contacts' apps reach SIP only through the server's WireGuard tunnel.** ChalkPhone's own phones keep mutual TLS on 5061 and never use the tunnel. The web app stays on public 443 ([ADR-016](ADR-016-public-web-app.md)).
2. **The tunnel reaches the ChalkPhone services and nothing else.** The mobile routes only the server's tunnel address into it, not its other traffic and not its DNS. The server accepts only SIP and the call audio ports from tunnel peers. It forwards nothing: peers can't reach each other, the server's networks, or the internet through it ([FR-SEC-022](../Requirements/domain/security-and-privacy.md#2-exposure)).
3. **One tunnel per contact account, and its key is made by the server and shown once.** When a parent sets up a contact's app, the server makes the key pair. The private key goes out once, inside the tunnel's QR code or file, and is never stored; the server keeps only the public key. Setting the app up again replaces the key; removing or turning off the contact closes its tunnel. The SIP login is a second, separate credential: a leaked tunnel file alone makes no calls, and a leaked SIP password is useless outside the tunnel ([FR-SEC-023](../Requirements/domain/security-and-privacy.md#2-exposure)).
4. **Inside the tunnel, SIP over TCP with SRTP required.** WireGuard already encrypts and authenticates every packet, so TLS on top would add nothing but the need for Linphone to trust the ChalkPhone root, which iOS makes hard. Audio stays SRTP, so [FR-SEC-010](../Requirements/domain/security-and-privacy.md#3-privacy-of-calls) holds without exception. Asterisk accepts contacts' accounts only from the tunnel and phones' accounts never from it.
5. **Linphone is set up from a one‑time link.** The parent's "Set up app" page shows two QR codes in turn, each also a link to tap when the page is open on the mobile itself: the WireGuard tunnel, then Linphone's settings. Linphone's settings come from an unguessable URL that works once, within 15 minutes ([FR-SEC-012](../Requirements/domain/security-and-privacy.md#4-provisioning-secrets)). The SIP password is made when the URL is fetched, so it exists only in that one response.
6. **The web app is not offered over the tunnel.** It stays on public 443 only; if the operator closes 443 (ADR-016 decision 4), tunnel peers lose it too. Tunnel configs name the server's endpoint by name and hold no home address, so a change of the home's public address needs no new configs ([wireguard.md §6](../Design/backend/wireguard.md#6-the-web-app-over-the-tunnel-not-chosen)).

## Alternatives

| Option | Why not |
|---|---|
| Server‑certificate TLS on 5061 for contacts, no client certificate | Puts Asterisk's SIP parser in front of anyone on the internet again, and Linphone on iOS would still need to trust the ChalkPhone root |
| A softphone that loads client certificates | None found that is free, maintained and provisionable by QR on both iOS and Android; parents would install an unfamiliar app anyway |
| The whole mobile's traffic through the tunnel | Routes a family's browsing through the server and its home connection; nothing ChalkPhone needs |
| Key pair made on the mobile | More private, but the parent must copy the public key back into the web app by hand; the SIP login already makes the tunnel key one factor of two |
| The web app through the tunnel when 443 is closed | Routing the home's public address into the tunnel writes that address into every config (`AllowedIPs` takes no names), so a change of address means setting every contact up again; serving it at the tunnel address needs each mobile to trust the ChalkPhone root |
| WireGuard for every parent device (web app too) | Rejected in ADR-016: the setup computer would need it too |

## Consequences
- The server runs WireGuard on one UDP port, forwarded from the internet like 5061. Its key and the tunnel's subnet belong to deployment.
- iPhones run one VPN at a time. A parent who also uses a work VPN switches between them, and doesn't get calls while the other VPN is on. Android allows one always‑on VPN.
- A keepalive every 25 s keeps the tunnel's NAT mapping open. Whether calls reach a sleeping mobile is a separate question, and true of the LAN too: on iOS, Linphone rings in the background through push notifications sent by its maker's own SIP proxy, which Asterisk is not. Without them, an incoming call may only ring while Linphone is open *(to measure on a real iPhone and Android phone before contacts rely on it)*.
- Contacts' apps have two things to set up instead of one. The setup page guides both, and shows when the tunnel and the SIP login are each seen.
- `scripts/provision.sh` (LAN, plain HTTP, the stored password) is replaced on internet‑facing servers. On a LAN server the same page shows only Linphone's QR code.
- [tls-and-srtp §3](../Design/backend/tls-and-srtp.md#3-pki)'s paused "Parents' mobiles" row is resolved by [wireguard.md](../Design/backend/wireguard.md).
