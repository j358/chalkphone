# Frontend

Parent web app: Vite + React + TypeScript, styled with Tailwind using shadcn/ui's token names and component pattern, built to static files that [Backend/Api](../Backend/Api) serves (`STATIC_DIR`).

Design: [web-app.md](../../Specifications/Design/frontend/web-app.md) (DS-MGT-003), including the look (§3). Decision: [ADR-005](../../Specifications/Decisions/ADR-005-management-app-stack.md).

## Built so far

Sign in, welcome (first-login and reset links, or a typed code), phones, contacts, and the phone and contact pages: hotline, speed dials, allow-list, a contact's app login, removal. Accounts show their number until names arrive.

## Develop

```sh
npm ci
npm run dev        # http://localhost:5173, proxying /api to API_URL (default http://127.0.0.1:8095)
npm test           # unit tests (vitest)
npm run build      # typecheck, then dist/
```

Run the management service alongside (see its README), and make a household with `chalkphone household add` to get a first-login link. Open the link on the Vite port instead of the one it prints.

## Layout

| Path | What |
|---|---|
| `src/lib/api.ts` | Every API call, with `zod` schemas checking each response |
| `src/lib/allowList.ts` | How the allow-list checkboxes map onto grants (tested) |
| `src/components/ui/` | Button, inputs, panel, badges: shadcn-style components with the ChalkPhone tokens |
| `src/index.css` | The colour and type tokens |
| `src/pages/` | One file per page; `account/` holds the phone and contact page's panels |

Fonts are bundled (`@fontsource`), so the app makes no requests to other sites.
