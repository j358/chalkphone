# Security and Privacy

> **Related:** [Calling](calling.md), [Management](management.md), [Operations](operations.md)
>
> **Decision basis:** [ADR-006 A LAN‑only server first](../../Decisions/ADR-006-lan-only-server.md), [ADR-007 Internet‑facing servers behind mutual TLS](../../Decisions/ADR-007-internet-facing-mutual-tls.md), [ADR-012 Minimal account data](../../Decisions/ADR-012-minimal-account-data.md), [ADR-013 Phone setup from the browser](../../Decisions/ADR-013-phone-setup-from-browser.md), [ADR-015 LAN HTTPS front door](../../Decisions/ADR-015-lan-https-front-door.md), [ADR-017 Contacts' apps over WireGuard](../../Decisions/ADR-017-contacts-apps-over-wireguard.md)

This specification defines how ChalkPhone keeps strangers off the service, kids' calls private, and families' data to a minimum. It covers LAN‑only servers and internet‑facing ones (reachable from anywhere, possibly hosting many households). It is the authoritative reference for the Asterisk configuration, the device certificates and the management app's handling of credentials and personal data.

**The phone is a DIY device.** It gets good credential hygiene (its own credentials, a key made on the phone, nothing secret in the firmware image) but no protection against someone holding it: no flash encryption, secure boot or tamper resistance. A lost or stolen phone is dealt with by disabling its account ([FR-SEC-004](#1-accounts)).

---

## 1. Accounts

**[FR-SEC-001]** Every SIP account has its own randomly generated password with at least 128 bits of entropy.

**[FR-SEC-002]** The service rejects every SIP request that does not authenticate as a known account. There is no anonymous or guest access.

**[FR-SEC-003]** Parent web login passwords are stored only as salted, slow hashes (argon2id).

**[FR-SEC-004]** Disabling a device's account stops it registering and calling within 5 s, even if the device still holds a valid certificate.

---


## 2. Exposure

**[FR-SEC-005]** The database and the Asterisk control interface (ARI) accept connections only from the server itself.

**[FR-SEC-006]** On a LAN‑only server, no ChalkPhone service answers requests from outside the home LAN. The only exceptions are those in [ADR-015](../../Decisions/ADR-015-lan-https-front-door.md): the certificate challenge on port 80 while a certificate is issued, and an HTTPS port that refuses every source but the home's own public address.

**[FR-SEC-007]** An internet‑facing server gives no path into any other network it shares. On a home network it runs in its own isolated segment, enforced by the network and not only by the server itself:

- from the internet, only the server's own service ports are forwarded to it;
- from the segment, the server reaches the internet and its gateway for DNS; the gateway's admin interface, if reachable, requires credentials and has remote management turned off;
- the server can't open connections to any other device on that network, and no other device on it can reach the server, except through an authenticated remote‑administration channel (a VPN); no administration port is forwarded from the internet;
- the server's own firewall also blocks other private addresses, as a second layer.

A cloud host shares no home network, so only the first point applies. Verified by a reachability test before any port is forwarded, and again after network changes: from the server, connections to other private addresses fail except DNS to the gateway; from another device on the network, connections to the server fail; from outside, only the forwarded ports answer.

**[FR-SEC-008]** An internet‑facing server accepts SIP from the internet only over TLS 1.2 or newer, and only from devices presenting a certificate from its phone CA. A connection without one fails in the TLS handshake, before any SIP is read. Contacts' apps, which can't present one, reach SIP only through the server's WireGuard tunnel ([FR-SEC-022](#2-exposure)).

**[FR-SEC-009]** An internet‑facing server does not listen for SIP on UDP or TCP port 5060 on any address reachable from the internet. Inside its WireGuard tunnel it listens on TCP only.

**[FR-SEC-021]** When the parents' web app is reachable from the internet, guessing is limited: after 10 failed sign‑ins or first‑login codes from one address within 15 minutes, that address is refused until the 15 minutes are up, and likewise after 10 failed sign‑ins to one account from anywhere. After 100 failures from all addresses together within 15 minutes, sign‑in and codes pause for everyone until the 15 minutes are up. Each failure and refusal is logged with the client's address and never the email, so the host can ban repeat offenders. Password checks are limited to a few at once, so a burst of sign‑ins can't exhaust the server's memory.

**[FR-SEC-022]** An internet‑facing server's WireGuard tunnel reaches the ChalkPhone services on that server and nothing else. A device's tunnel carries only traffic to the server (its tunnel address and, where the web app is offered over the tunnel, its public address); through it, a device can't reach another device, any other service or network, or the internet. Only contacts' accounts are accepted through the tunnel, and contacts' accounts only through it.

**[FR-SEC-023]** Each contact's app has its own tunnel key. The server makes the key pair when a parent sets the app up, hands the private key over once, and never stores it. Setting the app up again replaces the key. Removing or turning off the contact closes its tunnel within 5 s.

**[FR-SEC-020]** The admin web pages are served only on their own listener, never on the parents' web address. By default that listener accepts connections only from the server itself.

---

## 3. Privacy of calls

**[FR-SEC-010]** On an internet‑facing server, call audio is encrypted (SRTP) on every leg between a device and the server.

**[FR-SEC-011]** The server accepts call audio for a call only from that call's negotiated endpoints.

---


## 4. Provisioning secrets

**[FR-SEC-012]** A provisioning file that contains a SIP password is served only from an unguessable URL (at least 128 random bits), only for a time window the operator sets, and from a directory that cannot be listed.

**[FR-SEC-013]** The root CA private key is kept on the server only encrypted, under a passphrase that is never stored on the server, and never where the ChalkPhone services can read it: no container, volume or image holds it. Keeping it off the server entirely remains the aim once there is a second safe place for it.

**[FR-SEC-018]** A phone's Wi‑Fi password never reaches the server. The parent enters it in the browser during setup, and only the browser and the phone see it.

**[FR-SEC-019]** A phone's TLS private key is generated on the phone and never leaves it.

---

## 5. Personal data

**[FR-SEC-014]** The only personal data a parent must give is a sign‑in email address and a password. Every name in the app is optional. ChalkPhone never sends email.

**[FR-SEC-015]** The service never stores a parent's email address in readable form. It keeps only a keyed hash, and the hash key is not stored in the database.

**[FR-SEC-016]** A copy of the database, without the running server's memory, reveals no name a household has given to its phones, contacts, linked accounts or parents.

**[FR-SEC-017]** The service can read a household's names only while one of that household's parents is signed in, and only for that session.

---

## 6. Deferred

- Certificate revocation beyond disabling the account ([FR-SEC-004](#1-accounts)) *(TBD: whether anything better is practical)*.
- Obligations under the NZ Privacy Act 2020 (and COPPA if the hosted service is offered in the US), including deleting a household and its backups. *(Needed before other families join.)*
- Encrypting names in the browser, so a compromised server never sees them ([ADR-012](../../Decisions/ADR-012-minimal-account-data.md)).
- Keeping names through a password reset when the household has another parent.

## 7. Cross-References

| Topic | Specification |
|---|---|
| SIP access configuration | [Design/backend/asterisk.md](../../Design/backend/asterisk.md#3-access-control) |
| TLS, certificates and SRTP | [Design/backend/tls-and-srtp.md](../../Design/backend/tls-and-srtp.md) |
| Contacts' apps over WireGuard | [Design/backend/wireguard.md](../../Design/backend/wireguard.md) |
| Deployment shapes | [Architecture/deployment.md](../../Architecture/deployment.md) |
| Email hash and name encryption | [Design/backend/account-data-protection.md](../../Design/backend/account-data-protection.md) |
| Phone setup over USB | [Design/phone-client/device-setup.md](../../Design/phone-client/device-setup.md) |
