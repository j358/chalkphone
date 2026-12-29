# ADR-019: The Server Notifies Phones with SIP NOTIFY on Their Existing Connection

## Status
Accepted (2026-12-29; revised after firmware review)

## Context
Apart from its clock, a phone talks only to Asterisk, over the SIP connection it registers on ([sip-user-agent](../Design/phone-client/sip-user-agent.md)). It never contacts the web service. So far nothing has needed to tell a phone anything outside a call. Several planned features do:

- **Missed calls.** A call to a phone that's offline fails at Asterisk, so only the server knows about it. The phone must learn of it when it reconnects.
- **Voicemail** (deferred): a message‑waiting light.
- **Quiet hours** (deferred): the server enforces them, but the phone may show them on its light.
- **Settings changed on the server**, without a USB setup.
- **Firmware available**, once updates over Wi‑Fi exist ([ADR-018](ADR-018-firmware-from-the-browser.md) defers them).

These need one channel, decided once, so each feature doesn't invent its own.

## Decision
- **The server talks to a phone only with SIP NOTIFY, on the connection the phone registered on.** The phone opens no other connection to the service, and never polls.
- **Two kinds of notification:**
  - **Counts, as message‑waiting (MWI).** Standard `Event: message-summary` (RFC 3842), sent by Asterisk itself from **mailboxes** on the phone's endpoint. Asterisk sends the current state again whenever the phone registers, so a phone that was offline catches up. Each use has its own mailbox, `<number>-<use>@chalkphone`, and they aren't aggregated (`aggregate_mwi=no`), so each NOTIFY names its mailbox in `Message-Account`.
  - **State, as a ChalkPhone event.** `Event: x-chalkphone`, with a `text/plain` body of `key: value` lines, led by `v: 1`. Each NOTIFY is a full snapshot of the keys in use. The phone ignores keys it doesn't know, so new keys don't break old firmware. The web service sends it whenever the state changes and after each new registration of the phone (it already watches `ps_contacts`), so this kind catches up after an outage too.
- **The web service owns the state behind both.** It sets mailbox counts through ARI's mailbox interface (`res_mwi_external`), the same ARI link "call now" needs. It sends `x-chalkphone` through Asterisk's `PJSIPNotify`, the AMI action, unless ARI offers an equivalent. The dialplan only records events in the database.
- **The phone accepts NOTIFY only from its own server, on its registered connection, addressed to its own number.**
  - Known event packages get `200 OK`.
  - Unknown ones get `489 Bad Event`.
  - Anything else gets `403`.
  - A notification never carries a secret: no passwords, keys or Wi‑Fi details, ever.

### Uses

| Use | Kind | Name | Carries | Status |
|---|---|---|---|---|
| Missed call | MWI | mailbox `<number>-missed@chalkphone` | `Messages-Waiting: yes` or `no`: one missed call at most, cleared by one callback | **Specified** ([Calling §3.6](../Requirements/domain/calling.md#36-missed-calls)) |
| Voicemail waiting | MWI | mailbox `<number>-voicemail@chalkphone` | new and old message counts | Allocated; voicemail is deferred |
| Quiet hours | `x-chalkphone` | key `quiet` | `on` or `off`, for the light. The server enforces quiet hours whatever the phone shows | Allocated; quiet hours are deferred |
| Settings | `x-chalkphone` | keys `set.<setting>` | Non‑secret settings from an allow‑list, defined with the first setting that needs it. **Never** `wifi_*`, `sip_pass`, a certificate or a key | Allocated |
| Firmware available | `x-chalkphone` | key `firmware` | The firmware version the server offers | Allocated; updates over Wi‑Fi are deferred, and downloading needs its own ADR |

A new use adds a row here: a new mailbox suffix, or a new `x-chalkphone` key.

## Alternatives

| Option | Why not |
|---|---|
| The phone polls the web API over HTTPS | A second connection, a new way to identify the phone, an HTTP client in the firmware, and the delay of polling |
| SIP MESSAGE to the phone | Fire‑and‑forget: Asterisk keeps no state, so a phone that's offline misses it |
| Only `x-chalkphone`, no MWI | MWI is standard. Asterisk delivers it on registration by itself, and Linphone shows it too, which voicemail for contacts will want |
| Only MWI, no custom event | MWI carries counts only; quiet hours, settings and versions aren't counts |
| Asterisk's own voicemail mailboxes for missed calls | Ties missed calls to the voicemail app and its storage, which is deferred and privacy‑heavy |

## Consequences
- **Firmware:** the phone handles NOTIFY. It adds `NOTIFY` to its `Allow` header, parses `message-summary` and `x-chalkphone`, and checks where each came from ([sip-user-agent §5](../Design/phone-client/sip-user-agent.md#5-notifications-from-the-server)).
- **Asterisk:**
  - **Modules:** `res_pjsip_mwi`, `res_mwi_external` and `res_ari_mailboxes` must load.
  - **Endpoints:** phones' endpoints get `mailboxes=` for the uses in force, and `voicemail_extension` so the NOTIFY carries `Message-Account` ([asterisk §4.1](../Design/backend/asterisk.md#41-notifications-to-phones)).
  - **Before building, verify on Asterisk 22:**
    - unsolicited NOTIFY is sent when a phone registers;
    - `aggregate_mwi=no` sends one NOTIFY per mailbox;
    - external mailbox state survives a restart.
- **Web service:** it gains ARI (and AMI for `PJSIPNotify`), a listener for missed‑call changes, and a sync of all mailboxes at start.
- **Privacy:** a missed‑call record holds routing data only: two numbers and a time ([ADR-012](ADR-012-minimal-account-data.md)). Only the latest is kept per phone, and it's deleted when cleared or after 7 days.
- **Contacts' apps** are unaffected: Linphone keeps its own missed‑call list.
