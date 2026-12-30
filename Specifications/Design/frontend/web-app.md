# Parent Web App (DS-MGT-003)

> **Realises:** [FR-MGT-001 to FR-MGT-004, FR-MGT-006, FR-MGT-007, FR-MGT-009 to FR-MGT-019, FR-MGT-021 to FR-MGT-028](../../Requirements/domain/management.md), [FR-PHN-019](../../Requirements/domain/phone-device.md#7-setup), [FR-SEC-014, FR-SEC-018](../../Requirements/domain/security-and-privacy.md)
>
> **Decision basis:** [ADR-005 Management app stack](../../Decisions/ADR-005-management-app-stack.md)
>
> **Status:** partial. Built in [`Source/Frontend`](../../../Source/Frontend). Built so far: sign in, help, welcome, phones, the phone page and contacts; names for own and linked accounts; phone setup over USB serial; a SIP login panel on the phone page for handsets built with their login compiled in; share links (make on a phone or contact page, open and accept at `/share/<code>`) and Links. Still to come: parents (with their names and key sharing), the phone certificate in phone setup, call now and the admin pages. Phones' connection status is built (from registrations; see management-api §3).

Vite + React + TypeScript + shadcn/ui, built to static files that the Rust service serves. All data goes through the [management API](../backend/management-api.md); the SPA holds no secrets.

## 1. Pages

| Page | Content | FRs |
|---|---|---|
| Sign in | Email, password; "Forgot your password? Ask your server's admin for a reset link"; "I have a setup code" | FR-MGT-001, FR-MGT-021 |
| Welcome (first login or reset) | Opened from `/welcome/<token>` or a typed code; shows the email to sign in with is the one the admin entered; set password. A reset warns that names will be cleared | FR-MGT-021, FR-MGT-022 |
| Phones | List of phones (name or number) with their status ("Connected", "Not connected" or "Turned off"), refreshed every 5 s while the page is open; add phone. The phone's page shows the same status under its name | FR-MGT-003, FR-MGT-012 |
| Phone detail | Name; hotline picker; speed dials (1–3 digit codes); allow‑list grid (party × can call / can receive; own side editable, a linked household's side shown read‑only); "Call now" per contact; "Share"; remove. "Set up over USB" opens Phone setup; above it, the firmware the phone reported when it registered, or a note that an update is available when the server offers a different one. "SIP login (compiled‑in phones)" issues a fresh login and shows it once, for a phone built with its login in `secrets.h` | FR-MGT-007, FR-MGT-009 to FR-MGT-011, FR-MGT-013, FR-PHN-029 |
| Phone setup | `/phones/<number>/setup`. Connect over Web Serial (warns that it restarts the phone); the phone's Wi‑Fi scan to pick the network from, or the name typed; the password is typed here and goes only to the phone; server address and login come from the API; send only what changed ([device-setup §4](../phone-client/device-setup.md#4-browser-side)); erase. **Install** and **Update** firmware, showing the phone's version against the server's ([device-setup §5](../phone-client/device-setup.md#5-installing-firmware)). To come: the certificate round trip for mutual TLS | FR-PHN-019, FR-PHN-024 to FR-PHN-027, FR-SEC-018 |
| Contacts | List; add; name; remove; "Set up app": on an internet‑facing server the WireGuard tunnel first, then Linphone, each a QR code or a link to tap on the mobile, with a tick when the server sees it ([wireguard.md §7](../backend/wireguard.md#7-setup-page)); "Share" | FR-MGT-004, FR-MGT-006, FR-MGT-013 |
| Share link | Make: pick directions, optional suggested name (put in the `#fragment`). Open: shows the offered number, directions and name; pick my account and my side; accept | FR-MGT-013 to FR-MGT-016, FR-MGT-018 |
| Links | Linked accounts by my name or their number; rename; remove | FR-MGT-017, FR-MGT-019 |
| Help (`/help`) | Open without signing in, so a printed card can link to it; "Help" in the top bar beside "Sign out". Which USB‑C port is which (a line drawing of the case's long edge, from its 3D model, with the sockets drawn in), setting up a phone, using it, missed calls and calling back, what the status light means (as the firmware drives it, [call-controls §5](../phone-client/call-controls.md#5-status-light)), updating the firmware over USB, calling another family with a share link, the grown‑up's app, and common problems. Sections have anchors (`#start`, `#use`, `#missed`, `#light`, `#update`, `#families`, `#app`, `#trouble`) for links from other pages | FR-PHN-019 |
| Parents | List; invite a parent or guardian (invite secret in the `#fragment`) | FR-MGT-002 |
| Your account | `/account`, linked from the top bar beside "Sign out". **Password:** current, new, new again (at least 10 characters; the two must match before it is sent); "Your names are kept. You stay signed in here; other sign‑ins end." **Sign‑in email:** "ChalkPhone doesn't keep your email address in a readable form, so it can't show it"; new address twice, then your password; no email is sent. On a wrong password, a taken address or 429, says which. Both forms clear their fields after saving | FR-MGT-027, FR-MGT-028 |

### 1.1 Admin pages

Built from the same SPA bundle but served only on the admin listener ([management-api §4](../backend/management-api.md#4-administration)), with their own sign‑in.

| Page | Content | FRs |
|---|---|---|
| Admin sign in | Username, password | FR-MGT-025 |
| Households | List: id, created, parents, numbers, registration; find by number or typed email | FR-MGT-026 |
| Add household | Type the parent's email; shows the first‑login link and code once, with a copy button | FR-MGT-022 |
| Household detail | Numbers and registration; "Reset a parent's password" (typed email); remove a parent; remove the household (type its id to confirm) | FR-MGT-021, FR-MGT-023, FR-MGT-024 |

## 2. Conventions

- API types generated or hand‑written once in `src/api/` and validated at the boundary (e.g. `zod`), so a shape mismatch fails loudly.
- Hotline and speed‑dial pickers offer only parties the phone can call (its own `can_call`) and that accept calls from it (the other side's `can_receive`), so a parent can't pick a target that is always refused. If the other side later withdraws `can_receive`, the phone page flags that hotline or speed dial.
- Mobile‑first layout. Parents will mostly use a phone browser. Phone setup is the exception: it needs a desktop browser with Web Serial.
- **Served over HTTPS** by Caddy in front of the Rust service ([ADR-015](../../Decisions/ADR-015-lan-https-front-door.md)). Web Serial works only in a secure context, so phone setup fails over plain HTTP from a LAN address.
- **Fragments stay in the browser.** The app reads the suggested name and invite secrets from the URL fragment, sends them only in the request that needs them, then clears the fragment from the address bar.
- **Unnamed accounts show their number**, formatted the same everywhere ([FR-MGT-012](../../Requirements/domain/management.md#2-phones-contacts-and-numbers)). A named account shows its name, with the number beside it where a parent picks or compares accounts (allow‑list, speed dials, links). An account page's title is its name, or its kind when unnamed.
- **Names locked:** when the session has no household key, a notice says why, the app shows numbers, and naming is hidden.
- **One checkbox per call direction within a household.** On a phone or contact page, each row has two checkboxes, under "This phone calls" and "Calls this phone" (or contact); the column heads use the kind, since a name can be too long for them, and each checkbox's accessible label uses the names. A call needs the caller's `can_call` and the callee's `can_receive` ([FR-CAL-002](../../Requirements/domain/calling.md#11-closed-network)). For a party in the same household, the parent owns both sides, so one checkbox sets both grants. Across a link, it sets only this household's side; the other household's side is shown read‑only, and the row says when their side blocks the call.
- **Session:** there is no "who am I" call. A `401` from any API call sends the browser to the sign‑in page, which returns to the page asked for.

## 3. Look

Chosen 2026‑11‑14 from four directions and three variants, drawn on a design canvas: **"Plain, more structure"** (B+). It is close to shadcn/ui's defaults, with more structure and contrast.

| Element | Treatment |
|---|---|
| Type | Inter for text; JetBrains Mono for every number (accounts, codes, ids, dates) |
| Colour | Zinc greys, near‑black text; one blue for actions and links; green for connected; red only for removal. Admin pages add an amber line under the header and a "Server admin" badge |
| Panels | Each section is a bordered white panel with a shaded title strip (small uppercase), and an optional shaded footer strip for help text |
| Numbers | Monospace; an account's own number sits in an outlined box |
| Tables | Allow‑lists, speed dials and admin lists are tables with column headings and row lines |
| Navigation | Dark top bar. On phone width, a bottom tab bar (Phones, Contacts, Links, Parents) marks the current tab with a blue bar; on desktop the tabs sit in the top bar |
| Removal | In a red‑outlined "Danger zone" panel at the end of the page, always confirmed |

Contrast meets WCAG AA for text, and touch targets are at least 44 px.
