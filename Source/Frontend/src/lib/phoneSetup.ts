import type { Key, Shown } from './serial'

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
    keypad: shown.keypad ?? '',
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
  if (f.keypad.trim() !== (shown.keypad ?? '')) sets.push(['keypad', f.keypad.trim()])

  if (shown.sip_host !== server.host) sets.push(['sip_host', server.host])
  // sip_tls is sent only when it changes, so firmware without the key still works with a LAN-only server.
  // An unset port means 5061 over TLS, else 5060 (device-setup.md §2).
  const tls = server.tls ? '1' : '0'
  if ((shown.sip_tls || '0') !== tls) sets.push(['sip_tls', tls])
  if ((shown.sip_port || (server.tls ? '5061' : '5060')) !== String(server.port)) sets.push(['sip_port', String(server.port)])

  return { sets, newPassword: f.newLogin || !hasLogin(shown, number) }
}
