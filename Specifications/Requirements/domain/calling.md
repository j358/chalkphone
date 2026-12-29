# Calling

> **Related:** [Phone Device](phone-device.md), [Management](management.md), [Security and Privacy](security-and-privacy.md)
>
> **Decision basis:** [ADR-001 SIP and RTP](../../Decisions/ADR-001-sip-and-rtp.md), [ADR-003 G.722 wideband](../../Decisions/ADR-003-g722-wideband-codec.md), [ADR-008 Keypad numbers are mapped by the server](../../Decisions/ADR-008-server-maps-dialled-digits.md), [ADR-011 One network per server](../../Decisions/ADR-011-one-network-per-server.md)

This specification defines who can call whom on ChalkPhone, and what a caller hears when a call is placed, refused or ends. It is the authoritative reference for the dialplan (Backend), the phone firmware's call handling (PhoneClient) and the management app's call-related features. Button and keypad behaviour on the phone itself is in [Phone Device](phone-device.md).

---

## 1. Concepts

| Term | Meaning |
|---|---|
| **Household** | The parents, phones and contacts that belong together. One server holds many households. |
| **Phone** | A kid's ChalkPhone device. One SIP account with a server‑wide number. |
| **Contact** | A SIP app in the household, usually a parent's or grandparent's mobile. One SIP account with a server‑wide number. |
| **Party** | Any account a phone may be allowed to talk to: a contact or phone in its own household, or an account linked from another household. |
| **Link** | A consented connection between an account in one household and an account in another. |
| **Allow‑list** | Per pair of accounts: whether each may call the other (`can_call`) and receive calls from it (`can_receive`). Each household sets its own account's side. |
| **Hotline** | One party per phone, called with a single press and nothing typed. |
| **Number** | An account's server‑wide number: 4 to 7 digits, never starting with `0`. |
| **Speed dial** | A shortcut of 1 to 3 digits, mapped per phone to a party. |

### 1.1 Closed network

**[FR-CAL-001]** The service connects calls only between accounts registered on it. It has no route to or from the public phone network or any other SIP service.

> **ChalkPhone can't call emergency services.** Because of FR‑CAL‑001 there is no route to 111, 112, 911 or any other emergency number. [§3.2](#32-emergency-numbers) defines what happens when a kid dials one.

**[FR-CAL-002]** At no point does a phone place or receive a call with a party that is not on its allow‑list for that direction. This holds for keypad dialling, speed dial, the hotline, redial and "call now".

**[FR-CAL-021]** A call from account A to account B connects only when A's side allows calling B **and** B's side allows receiving from A. Between households, each side is set only by its own household; a household's choice can't be overridden by the other.

---

## 2. Incoming calls

**[FR-CAL-003]** When a party that the phone may receive from dials that phone's number, the phone rings.

**[FR-CAL-004]** When a caller the phone may not receive from dials that phone's number, the phone does not ring. The caller hears a rejection tone for 3 s and the call ends.

**[FR-CAL-005]** The caller can cancel before the phone is answered. The phone stops ringing within 1 s of the cancel reaching it.

---

## 3. Outgoing calls

### 3.1 Dialled numbers

The phone sends the digits exactly as typed. The service decides what they mean by their length ([ADR-008](../../Decisions/ADR-008-server-maps-dialled-digits.md)): 1 to 3 digits is a speed dial, 4 to 7 digits is a number.

**[FR-CAL-006]** A dialled 1‑ to 3‑digit sequence is a speed dial. The service connects it to the party assigned to that speed dial for the calling phone.

**[FR-CAL-007]** A dialled 4‑ to 7‑digit number connects to the account with that number, subject to [FR-CAL-002](#11-closed-network).

**[FR-CAL-008]** A dialled sequence that matches no speed dial and no permitted party, or is longer than 7 digits, gets a busy (congestion) tone for 3 s, then the call ends.

### 3.2 Emergency numbers

**[FR-CAL-022]** A dialled emergency number never connects to a speed dial or an account. The list is set per server, with defaults `000`, `111`, `112`, `911` and `999`. The phone hears a distinctive emergency tone (the special information tone) for 5 s, unlike the busy and rejection tones, and the call ends. It never rings anyone instead: a kid playing with 111 shouldn't call a parent, and a real emergency needs a real phone.

### 3.3 Hotline

**[FR-CAL-009]** A short press of the phone button while the phone is idle and no digits are typed calls the phone's hotline party. A phone with no hotline set plays the busy tone for 3 s *(TBD: whether to fall back to redial instead)*.

### 3.4 Redial

**[FR-CAL-010]** Holding the phone button, or the keypad's `*`, for 1 s while the phone is idle calls back the last party the phone talked to or tried to call, whether that call was incoming or outgoing.

**[FR-CAL-011]** The redial target survives a power cycle.

**[FR-CAL-012]** Redial with no previous party plays the busy tone for 3 s.

### 3.5 Call progress

**[FR-CAL-013]** While an outgoing call is ringing at the far end, the phone plays NZ ringback (400+450 Hz, 0.4 s on, 0.2 s off, 0.4 s on, 2 s off) in the earpiece.

**[FR-CAL-014]** When the service refuses an outgoing call (for example, the callee is unregistered or unknown), the caller hears a refusal tone for 3 s and the phone returns to idle. When the service plays its own tone (as early media), the phone doesn't add its busy tone after it.

**[FR-CAL-015]** The phone can abandon an outgoing call before it is answered. The far end stops ringing.

### 3.6 Missed calls

**[FR-CAL-025]** A call to a phone from a party it may receive from is a **missed call** when the phone doesn't answer it: the caller gives up while it rings, it rings out, or the phone is offline or already in a call. A call refused by the allow‑list is never a missed call.

**[FR-CAL-026]** A phone shows a missed call on its light until it's cleared. That includes calls missed while it was offline, once it reconnects ([ADR-019](../../Decisions/ADR-019-server-notifies-phones-over-sip.md)).

**[FR-CAL-027]** While a missed call shows, holding the phone button calls back the most recent missed caller, in place of redial ([FR-CAL-010](#34-redial)). That caller then becomes the redial target, so later redials reach them too.

**[FR-CAL-028]** A missed call clears as soon as the phone calls back, whether or not the call is answered. It also clears on an answered call with that caller in either direction, or after 7 days. Only one missed call is kept: a newer one replaces it. The service keeps only the most recent missed caller per phone, with its time, and deletes it when cleared.

---

## 4. "Call now"

**[FR-CAL-016]** A parent can start a call from the management app between a phone and one of its contacts. The phone rings first. When the kid answers, the service rings the contact and connects the two.

**[FR-CAL-017]** "Call now" connects only when the phone could dial the contact itself: the phone's side allows calling the contact (`can_call`) and the contact's side allows receiving from the phone (`can_receive`). Otherwise it is refused.

---

## 5. Established calls

**[FR-CAL-018]** Either party can end an established call. The other side returns to idle within 2 s.

**[FR-CAL-019]** Calls between ChalkPhone phones and contacts use G.722 (16 kHz wideband) end to end, with no transcoding on the server.

**[FR-CAL-020]** Each side also offers G.711 µ‑law and A‑law, so a SIP device without G.722 can still connect.

**[FR-CAL-023]** When an established call ends and the kid didn't hang up, the phone plays a short "call ended" tone, distinct from the busy tone, then returns to idle. The phone has no hook switch, so this is how the kid knows the other side has gone.

**[FR-CAL-024]** A phone that hears no audio from the other side of an established call for 30 s ends the call and plays the "call ended" tone. A party that lost power or its network never hangs up, and the call would otherwise stay open in silence.

---

## 6. Deferred

- Quiet hours (no ringing at set times). Their light signal is allocated in [ADR-019](../../Decisions/ADR-019-server-notifies-phones-over-sip.md).
- Call history for parents.
- Sending DTMF during a call: digits are ignored in a call for now ([Phone Device §3](phone-device.md#3-keypad)).
- Calls to or from the public phone network, including emergency services: out of scope ([FR-CAL-001](#11-closed-network)). Emergency numbers get the response in [§3.2](#32-emergency-numbers).

## 7. Cross-References

| Topic | Specification |
|---|---|
| Dialplan design | [Design/backend/asterisk.md](../../Design/backend/asterisk.md) |
| Phone call handling | [Design/phone-client/sip-user-agent.md](../../Design/phone-client/sip-user-agent.md), [call-controls.md](../../Design/phone-client/call-controls.md) |
| Allow‑list editing | [Management](management.md) |
| Links between households | [Management §5](management.md#5-links-between-households) |
| Authentication of every call | [Security and Privacy](security-and-privacy.md) |
