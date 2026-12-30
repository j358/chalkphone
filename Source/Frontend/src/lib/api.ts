// The management API (Design/backend/management-api.md §3). Every response is checked against a schema
// here, so a shape mismatch fails loudly at the boundary instead of somewhere in a page (web-app.md §2).
import { z } from 'zod'

export const Account = z.object({
  number: z.string(),
  kind: z.enum(['phone', 'contact']),
  enabled: z.boolean(),
  hotline: z.string().nullable(),
  /** When the phone's latest TLS certificate expires (tls-and-srtp.md §3); null until one is signed. */
  cert_not_after: z.string().nullable(),
  /** The device holds a live registration with the server; a phone that went quiet shows for up to 5 minutes more. */
  registered: z.boolean().default(false),
  /** The firmware version a registered ChalkPhone reported (sip-user-agent.md §2); null otherwise. */
  firmware: z.string().nullable().default(null),
})
export type Account = z.infer<typeof Account>

export const SignedCertificate = z.object({
  certificate: z.string(),
  root_ca: z.string(),
  not_after: z.number(),
})

export const Grant = z.object({
  other: z.string(),
  other_kind: z.enum(['phone', 'contact']),
  linked: z.boolean(),
  can_call: z.boolean(),
  can_receive: z.boolean(),
  their_can_call: z.boolean(),
  their_can_receive: z.boolean(),
})
export type Grant = z.infer<typeof Grant>

export const SpeedDial = z.object({ code: z.string(), target: z.string() })
export type SpeedDial = z.infer<typeof SpeedDial>

export const Credentials = z.object({ username: z.string(), password: z.string(), realm: z.string() })
export type Credentials = z.infer<typeof Credentials>

export const ShareLinkMade = z.object({ code: z.string(), expires_at: z.string() })
export type ShareLinkMade = z.infer<typeof ShareLinkMade>

/** What a share link offers. `can_call` and `can_receive` are the offered account's side of the pair. */
export const ShareLinkView = z.object({
  number: z.string(),
  can_call: z.boolean(),
  can_receive: z.boolean(),
  expires_at: z.string(),
  accepted: z.object({ link_id: z.number(), mine: z.string(), named: z.boolean() }).nullable(),
})
export type ShareLinkView = z.infer<typeof ShareLinkView>

export const Accepted = z.object({ link_id: z.number(), mine: z.string(), named: z.boolean() })

/** This household's names, by number. `locked`: this session has no household key, so none can be read or set. */
export const Names = z.object({ locked: z.boolean(), names: z.record(z.string(), z.string()) })
export type Names = z.infer<typeof Names>

export const Link = z.object({
  id: z.number(),
  mine: z.string(),
  mine_kind: z.enum(['phone', 'contact']),
  theirs: z.string(),
  created_at: z.string(),
  i_call: z.boolean(),
  they_call: z.boolean(),
})
export type Link = z.infer<typeof Link>

/** Where phones reach Asterisk; `host` is null when the server doesn't know (no SIP_HOST or PUBLIC_URL). */
export const SipServer = z.object({
  host: z.string().nullable(),
  port: z.number(),
  tls: z.boolean(),
  /** Contacts' apps reach this server through its WireGuard tunnel (wireguard.md §7). */
  tunnel: z.boolean().default(false),
})
export type SipServer = z.infer<typeof SipServer>

/** A contact's tunnel, just made: the config holds its private key and is shown once (wireguard.md §3). */
export const Tunnel = z.object({ config: z.string(), address: z.string() })
export type Tunnel = z.infer<typeof Tunnel>

/** The setup page's ticks: the tunnel's handshake, Linphone's fetch of its settings, its registration. */
export const TunnelStatus = z.object({
  address: z.string().nullable(),
  created_at: z.string().nullable(),
  last_handshake: z.string().nullable(),
  settings_fetched_at: z.string().nullable(),
  registered: z.boolean(),
})
export type TunnelStatus = z.infer<typeof TunnelStatus>

/** Linphone's one-time settings link (wireguard.md §5). */
export const SettingsLink = z.object({ url: z.string(), expires_at: z.string() })
export type SettingsLink = z.infer<typeof SettingsLink>

const SignedIn = z.object({ names_locked: z.boolean() })
const SetupKind = z.object({ kind: z.enum(['first_login', 'reset']) })
const ErrorBody = z.object({ error: z.string(), message: z.string() })

/** An API error: the status and the API's own error code (`not_callable`, `weak_password`, ...). */
export class ApiError extends Error {
  constructor(
    readonly status: number,
    readonly code: string,
    message: string,
  ) {
    super(message)
  }
}

type Method = 'GET' | 'POST' | 'PUT' | 'PATCH' | 'DELETE'

async function call<T>(method: Method, path: string, schema: z.ZodType<T> | null, body?: unknown): Promise<T> {
  let res: Response
  try {
    res = await fetch(path, {
      method,
      credentials: 'same-origin',
      headers: body === undefined ? undefined : { 'content-type': 'application/json' },
      body: body === undefined ? undefined : JSON.stringify(body),
    })
  } catch {
    throw new ApiError(0, 'network', "Can't reach the server. Check your connection and try again.")
  }
  if (!res.ok) {
    const parsed = ErrorBody.safeParse(await res.json().catch(() => null))
    throw parsed.success
      ? new ApiError(res.status, parsed.data.error, parsed.data.message)
      : new ApiError(res.status, 'unexpected', `The server answered ${res.status}.`)
  }
  if (schema === null) return undefined as T
  return schema.parse(await res.json())
}

const enc = encodeURIComponent

export const api = {
  signIn: (email: string, password: string) => call('POST', '/api/session', SignedIn, { email, password }),
  signOut: () => call('DELETE', '/api/session', null),
  setupKind: (code: string) => call('GET', `/api/first-login/${enc(code)}`, SetupKind),
  completeSetup: (code: string, password: string) =>
    call('POST', `/api/first-login/${enc(code)}`, null, { password }),

  accounts: (kind: 'phone' | 'contact') =>
    call('GET', kind === 'phone' ? '/api/phones' : '/api/contacts', z.array(Account)),
  addAccount: (kind: 'phone' | 'contact') =>
    call('POST', kind === 'phone' ? '/api/phones' : '/api/contacts', Account),
  setHotline: (number: string, hotline: string | null) =>
    call('PATCH', `/api/accounts/${enc(number)}`, null, { hotline }),
  removeAccount: (number: string) => call('DELETE', `/api/accounts/${enc(number)}`, null),
  setEnabled: (number: string, enabled: boolean) =>
    call('PUT', `/api/accounts/${enc(number)}/enabled`, null, { enabled }),
  signCertificate: (number: string, csr: string) =>
    call('POST', `/api/phones/${enc(number)}/certificate`, SignedCertificate, { csr }),
  issueCredentials: (number: string) => call('POST', `/api/accounts/${enc(number)}/credentials`, Credentials),

  grants: (number: string) => call('GET', `/api/accounts/${enc(number)}/grants`, z.array(Grant)),
  setGrant: (owner: string, other: string, side: { can_call: boolean; can_receive: boolean }) =>
    call('PUT', `/api/accounts/${enc(owner)}/grants/${enc(other)}`, null, side),

  speedDials: (phone: string) => call('GET', `/api/phones/${enc(phone)}/speed-dials`, z.array(SpeedDial)),
  setSpeedDial: (phone: string, code: string, target: string) =>
    call('PUT', `/api/phones/${enc(phone)}/speed-dials/${enc(code)}`, null, { target }),
  clearSpeedDial: (phone: string, code: string) =>
    call('DELETE', `/api/phones/${enc(phone)}/speed-dials/${enc(code)}`, null),

  makeShareLink: (number: string, side: { can_call: boolean; can_receive: boolean }) =>
    call('POST', '/api/share-links', ShareLinkMade, { number, ...side }),
  shareLink: (code: string) => call('GET', `/api/share-links/${enc(code)}`, ShareLinkView),
  acceptShareLink: (
    code: string,
    account: string,
    side: { can_call: boolean; can_receive: boolean },
    name: string | null,
  ) => call('POST', `/api/share-links/${enc(code)}/accept`, Accepted, { account, ...side, name }),
  links: () => call('GET', '/api/links', z.array(Link)),
  removeLink: (id: number) => call('DELETE', `/api/links/${id}`, null),

  sipServer: () => call('GET', '/api/sip-server', SipServer),
  makeTunnel: (number: string) => call('POST', `/api/contacts/${enc(number)}/tunnel`, Tunnel),
  tunnelStatus: (number: string) => call('GET', `/api/contacts/${enc(number)}/tunnel`, TunnelStatus),
  makeSettingsLink: (number: string) => call('POST', `/api/contacts/${enc(number)}/provisioning`, SettingsLink),

  names: () => call('GET', '/api/names', Names),
  setName: (number: string, name: string) => call('PUT', `/api/names/${enc(number)}`, null, { name }),
  clearName: (number: string) => call('DELETE', `/api/names/${enc(number)}`, null),
}

/** Words for a failed request, for an inline error. */
export function errorText(e: unknown): string {
  if (!(e instanceof ApiError)) return 'Something went wrong. Try again.'
  const m = e.message.charAt(0).toUpperCase() + e.message.slice(1)
  return /[.!?]$/.test(m) ? m : `${m}.`
}
