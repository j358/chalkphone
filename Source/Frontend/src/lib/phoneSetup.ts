import type { Key, Network, Shown } from './serial'

export interface SetupForm {
  ssid: string
  /** Typed here; empty keeps what the phone has. Goes only to the phone (FR-SEC-018). */
  wifiPass: string
  openNetwork: boolean
  txDbm: string
  keypad: string
  /** Ask for a fresh SIP password even though the phone already has this number's. */
  newLogin: boolean
}

export interface Plan {
  /** Keys to SET, in order, before any new login. */
  sets: [Key, string][]
  /** Issue fresh credentials and SET sip_user and sip_pass. */
  newPassword: boolean
  /** Have the phone make a key and get its certificate signed (mutual TLS, tls-and-srtp.md §3). */
  newCertificate: boolean
}

/** A certificate is renewed from 60 days before it expires (tls-and-srtp.md §3). */
export const RENEW_DAYS = 60

/**
 * The key curve to ask the phone for: P-384 (tls-and-srtp §3) when its firmware reports its key type, so knows
 * curves; firmware that doesn't gets a plain CSR and makes P-256.
 */
export const csrCurve = (shown: Shown): 'p384' | undefined => (shown.key === undefined ? undefined : 'p384')

/** Days until the phone's certificate expires; null when it has none. */
export function certDaysLeft(notAfter: string | null, now = Date.now()): number | null {
  return notAfter === null ? null : Math.floor((Date.parse(notAfter) - now) / 86_400_000)
}

/** The phone already has this number's login (its password is never shown, only whether one is set). */
export const hasLogin = (shown: Shown, number: string) => shown.sip_user === number && shown.sip_pass_set

/** The form's starting values, from what the phone reports. */
export function formFrom(shown: Shown): SetupForm {
  return {
    ssid: shown.wifi_ssid ?? '',
    wifiPass: '',
    openNetwork: !!shown.wifi_ssid && !shown.wifi_pass_set,
    txDbm: shown.wifi_tx_dbm ?? '',
    // The phone stores layout 0 as no setting. A phone never set up gets the current boards' layout, 2.
    keypad: shown.keypad || (shown.wifi_ssid ? '0' : '2'),
    newLogin: false,
  }
}

/**
 * What to send: only what changes, since a session starts from the phone's stored settings
 * (device-setup.md §2). Throws a message for the parent when the form can't work.
 */
// Verifies: DS-PHN-005 (device-setup) [FR-PHN-019, FR-SEC-018] (send only changed keys; the Wi-Fi password only to the phone)
export function planSetup(
  shown: Shown,
  f: SetupForm,
  number: string,
  server: { host: string; port: number; tls: boolean },
  certNotAfter: string | null = null,
): Plan {
  const sets: [Key, string][] = []
  const ssid = f.ssid.trim()
  if (!ssid) throw new Error('Type the name of the Wi‑Fi network the phone should use.')
  if (new TextEncoder().encode(ssid).length > 32) throw new Error('A Wi‑Fi name has at most 32 bytes.')
  const ssidChanged = ssid !== (shown.wifi_ssid ?? '')
  if (ssidChanged) sets.push(['wifi_ssid', ssid])

  if (f.openNetwork) {
    if (shown.wifi_pass_set) sets.push(['wifi_pass', ''])
  } else if (f.wifiPass) {
    if (new TextEncoder().encode(f.wifiPass).length > 64) throw new Error('A Wi‑Fi password has at most 64 bytes.')
    sets.push(['wifi_pass', f.wifiPass])
  } else if (ssidChanged || !shown.wifi_pass_set) {
    throw new Error('Type the Wi‑Fi password, or tick “Open network” if it has none.')
  }

  // The board's own settings: sent only when the parent changed them.
  if (f.txDbm.trim() !== (shown.wifi_tx_dbm ?? '')) sets.push(['wifi_tx_dbm', f.txDbm.trim()])
  const keypad = f.keypad.trim() || '0'
  if (keypad !== (shown.keypad || '0')) sets.push(['keypad', keypad])

  if (shown.sip_host !== server.host) sets.push(['sip_host', server.host])
  // sip_tls is sent only when it changes, so firmware without the key still works with a LAN-only server.
  // An unset port means 5061 over TLS, else 5060 (device-setup.md §2).
  const tls = server.tls ? '1' : '0'
  if ((shown.sip_tls || '0') !== tls) sets.push(['sip_tls', tls])
  if ((shown.sip_port || (server.tls ? '5061' : '5060')) !== String(server.port)) sets.push(['sip_port', String(server.port)])

  const newPassword = f.newLogin || !hasLogin(shown, number)
  // Only an internet-facing server needs one. A new login means another device, so it gets its own key too.
  // Renew when the server's record or the phone itself says the certificate is missing or ending, or the phone
  // lacks the root. Older firmware doesn't report cert or ca in SHOW (undefined): the server's record decides.
  const left = certDaysLeft(certNotAfter)
  const onPhone = shown.cert_not_after === undefined ? left : certDaysLeft(shown.cert_not_after)
  const newCertificate =
    server.tls &&
    (newPassword || left === null || left < RENEW_DAYS || onPhone === null || onPhone < RENEW_DAYS || shown.ca_set === false)
  return { sets, newPassword, newCertificate }
}

/** Signal bars, 1 to 4, from a scanned network's dBm. */
export const bars = (rssi: number) => (rssi >= -55 ? 4 : rssi >= -67 ? 3 : rssi >= -75 ? 2 : 1)

/** The phone can't join WPA‑Enterprise networks (they need a username and certificate), so they can't be picked. */
export const canJoin = (n: Network) => n.security !== 'enterprise'

/**
 * Picking a scanned network: its name, and "Open network" from how it is secured. A password typed for another
 * network is dropped.
 */
export function pick(f: SetupForm, n: Network): SetupForm {
  const open = n.security === 'open'
  return { ...f, ssid: n.ssid, openNetwork: open, wifiPass: open || n.ssid !== f.ssid ? '' : f.wifiPass }
}
