// The phone's setup protocol v1 over a serial line (Design/phone-client/device-setup.md §2), ported from
// Tools/web_serial_setup.html, the bench page tested against a real phone. `SetupSession` speaks the protocol
// over any byte stream, so it can be tested without a phone; `connectSerial` binds it to Web Serial.

/** Every key the protocol knows. Unknown keys are refused by the phone. */
export const KEYS = ['wifi_ssid', 'wifi_pass', 'sip_host', 'sip_port', 'sip_tls', 'sip_user', 'sip_pass', 'wifi_tx_dbm', 'keypad'] as const
export type Key = (typeof KEYS)[number]
const SECRET = new Set<Key>(['wifi_pass', 'sip_pass'])

/** What SHOW reports. Passwords are only "set" or not; the phone never sends them back. */
export type Shown = Partial<Record<Exclude<Key, 'wifi_pass' | 'sip_pass'>, string>> & {
  wifi_pass_set: boolean
  sip_pass_set: boolean
  /** Mutual TLS: the phone's certificate expiry (YYYY-MM-DD), null when it has none, undefined if SHOW didn't say. */
  cert_not_after?: string | null
  /** Mutual TLS: whether the phone holds the root it checks the server against; undefined if SHOW didn't say. */
  ca_set?: boolean
  /** Mutual TLS: the phone's key curve, 'p256' or 'p384', '' with no key; undefined from firmware that has one curve only. */
  key?: string
}

export class SetupError extends Error {}

/** How a scanned network is secured, as SCAN reports it (device-setup.md §2). OWE counts as open. */
export type Security = 'open' | 'wep' | 'psk' | 'enterprise'
export interface Network {
  ssid: string
  /** Signal strength in dBm, e.g. -48. */
  rssi: number
  security: Security
}
/** What SCAN found: named networks strongest first, one per name, and a count of hidden ones. */
export interface ScanResult {
  networks: Network[]
  hidden: number
}
const SECURITY = new Set<string>(['open', 'wep', 'psk', 'enterprise'])

export class SetupSession {
  private buf = ''
  private lines: string[] = []
  private waiters: ((line: string) => void)[] = []

  constructor(
    private readonly write: (text: string) => Promise<void>,
    /** Every line both ways, passwords masked, for a details log. */
    private readonly trace: (line: string, dir: 'in' | 'out') => void = () => {},
  ) {}

  /** Feed text read from the port. Lines end in CR, LF or CRLF; empty lines are dropped. */
  feed(text: string) {
    this.buf += text
    let i: number
    while ((i = this.buf.search(/[\r\n]/)) >= 0) {
      const line = this.buf.slice(0, i)
      this.buf = this.buf.slice(this.buf[i] === '\r' && this.buf[i + 1] === '\n' ? i + 2 : i + 1)
      if (!line) continue
      this.trace(line, 'in')
      const w = this.waiters.shift() // each line goes to exactly one reader
      if (w) w(line)
      else this.lines.push(line)
    }
  }

  /**
   * The next line, or null after `ms`. A wait that times out takes itself off the list, so it can't swallow
   * a later line: opening the port restarts the board, so the first SETUPs time out during its boot.
   */
  nextLine(ms: number): Promise<string | null> {
    const queued = this.lines.shift()
    if (queued !== undefined) return Promise.resolve(queued)
    return new Promise((resolve) => {
      const w = (line: string) => {
        clearTimeout(t)
        resolve(line)
      }
      const t = setTimeout(() => {
        this.waiters = this.waiters.filter((x) => x !== w)
        resolve(null)
      }, Math.max(ms, 0))
      this.waiters.push(w)
    })
  }

  private async send(cmd: string) {
    this.trace(cmd.replace(/^(SET (wifi_pass|sip_pass)) .+/, '$1 ***'), 'out')
    await this.write(cmd + '\r\n')
  }

  /** Sends a command and collects lines up to its OK or ERR. */
  async ask(cmd: string, ms = 3000): Promise<string[]> {
    this.lines = []
    await this.send(cmd)
    const out: string[] = []
    for (;;) {
      const l = await this.nextLine(ms)
      if (l === null) throw new SetupError(`The phone didn’t answer ${cmd.split(' ')[0]}.`)
      out.push(l)
      if (l === 'OK' || l.startsWith('ERR')) return out
    }
  }

  /**
   * Opens (or reopens) a setup session; returns the firmware version. Sends SETUP once a second until the phone
   * answers, for up to `tries` seconds, skipping boot-log lines: opening the port may have restarted it.
   */
  async open(tries = 15): Promise<string> {
    for (let i = 0; i < tries; i++) {
      this.lines = []
      await this.send('SETUP')
      const end = Date.now() + 1000
      while (Date.now() < end) {
        const l = await this.nextLine(end - Date.now())
        const m = l?.match(/^OK chalkphone setup v1(?: (.*))?$/)
        if (m) return m[1] ?? ''
      }
    }
    throw new SetupError('The phone didn’t answer. Check the cable, close anything else using the port, and try again.')
  }

  async show(): Promise<Shown> {
    const out = await this.ask('SHOW')
    const last = out.at(-1)!
    if (last !== 'OK') throw new SetupError(reason(last))
    const shown: Shown = { wifi_pass_set: false, sip_pass_set: false }
    for (const l of out.slice(0, -1)) {
      const sp = l.indexOf(' ')
      const key = (sp < 0 ? l : l.slice(0, sp)) as Key
      const value = decode(sp < 0 ? '' : l.slice(sp + 1))
      // `cert <not-after>` / `ca <not-after>`, or the bare word when unset (device-setup.md §2).
      if ((key as string) === 'cert') shown.cert_not_after = /^\d{4}-\d{2}-\d{2}$/.test(value) ? value : null
      else if ((key as string) === 'ca') shown.ca_set = value !== ''
      else if ((key as string) === 'key') shown.key = value
      if (!KEYS.includes(key)) continue // cert, ca, key, or a stray log line
      if (key === 'wifi_pass') shown.wifi_pass_set = value === '*'
      else if (key === 'sip_pass') shown.sip_pass_set = value === '*'
      else shown[key] = value
    }
    return shown
  }

  /** Stages one setting; an empty value clears an optional key. Throws with the phone's reason on ERR. */
  async set(key: Key, value: string) {
    const last = (await this.ask(value === '' ? `SET ${key}` : `SET ${key} ${encodeURIComponent(value)}`)).at(-1)!
    if (last !== 'OK') throw new SetupError(`${LABEL[key]}: ${reason(last)}`)
  }

  /**
   * Mutual TLS (device-setup.md §2): the phone makes a key pair (P-384 when asked and its firmware can, else P-256),
   * keeps the private key, and answers with a certificate request, base64 DER. Making the key can take a few seconds.
   */
  async csr(curve?: 'p256' | 'p384', ms = 20000): Promise<string> {
    this.lines = []
    await this.send(curve ? `CSR ${curve}` : 'CSR')
    for (;;) {
      const l = await this.nextLine(ms)
      if (l === null) throw new SetupError('The phone didn’t answer CSR.')
      if (l.startsWith('CSR ')) return l.slice(4).trim()
      if (l.startsWith('ERR')) throw new SetupError(`Certificate: ${reason(l)}`)
    }
  }

  /**
   * Mutual TLS (device-setup.md §2): `cert` stores the phone's signed certificate; `ca` the ChalkPhone root it
   * checks the server against. Both single-line base64 DER.
   */
  async setDer(key: 'cert' | 'ca', der: string) {
    const last = (await this.ask(`SET ${key} ${der}`)).at(-1)!
    if (last !== 'OK') throw new SetupError(`${key === 'cert' ? 'Certificate' : 'Server check'}: ${reason(last)}`)
  }

  /**
   * Nearby 2.4 GHz Wi‑Fi (device-setup.md §2): `AP <rssi> <security> <ssid>` lines, then `OK <listed> <hidden>`.
   * About 3 s, 4 s on a phone's first scan after boot. Null from firmware without SCAN, so the page falls back to
   * a typed name.
   */
  async scan(ms = 8000): Promise<ScanResult | null> {
    this.lines = []
    await this.send('SCAN')
    const networks: Network[] = []
    const end = Date.now() + ms
    for (;;) {
      const l = await this.nextLine(end - Date.now())
      if (l === null) throw new SetupError('The phone didn’t answer SCAN.')
      const ap = l.match(/^AP (-?\d+) (\S+) (\S+)$/)
      if (ap && SECURITY.has(ap[2]!)) {
        networks.push({ rssi: Number(ap[1]), security: ap[2] as Security, ssid: decode(ap[3]!) })
        continue
      }
      const ok = l.match(/^OK (\d+) (\d+)$/)
      if (ok) return { networks, hidden: Number(ok[2]) }
      if (/^ERR unknown command/i.test(l)) return null
      if (l.startsWith('ERR')) throw new SetupError(`Wi‑Fi scan: ${reason(l)}`)
      // anything else: a stray log line
    }
  }

  async commit() {
    const last = (await this.ask('COMMIT')).at(-1)!
    if (last !== 'OK') throw new SetupError(reason(last))
  }

  async abort() {
    await this.ask('ABORT')
  }

  async clear() {
    const last = (await this.ask('CLEAR')).at(-1)!
    if (last !== 'OK') throw new SetupError(reason(last))
  }
}

export const LABEL: Record<Key, string> = {
  wifi_ssid: 'Wi‑Fi name',
  wifi_pass: 'Wi‑Fi password',
  sip_host: 'Server address',
  sip_port: 'Server port',
  sip_tls: 'Secure connection (TLS)',
  sip_user: 'Phone number',
  sip_pass: 'SIP password',
  wifi_tx_dbm: 'Wi‑Fi power',
  keypad: 'Keypad layout',
}

function decode(v: string) {
  try {
    return decodeURIComponent(v)
  } catch {
    return v
  }
}

const KEY_WORD = new RegExp(`\\b(${KEYS.join('|')})\\b`, 'g')

/** "ERR missing wifi_ssid" → "the phone says: missing Wi‑Fi name". */
function reason(line: string) {
  const r = line.replace(/^ERR ?/, '') || 'error'
  return `the phone says: ${r.replace(KEY_WORD, (k) => LABEL[k as Key])}`
}

/** True for a password key; its value is never logged. */
export const isSecret = (k: Key) => SECRET.has(k)

export const serialSupported = () => typeof navigator !== 'undefined' && 'serial' in navigator && window.isSecureContext

export interface SerialLink {
  session: SetupSession
  /** The port, so firmware can be written through it once this link is closed. */
  port: SerialPort
  close: () => Promise<void>
}

/** Asks the browser for a port: the phone's USB-serial bridge. */
export const choosePort = () => navigator.serial.requestPort()

/**
 * Opens a port (asking the browser for one unless given) at 115200 8N1 and starts reading. Chrome raises DTR and
 * RTS on open, which the board wires to reset, so they're dropped straight away; the phone may restart anyway.
 */
export async function connectSerial(trace?: (line: string, dir: 'in' | 'out') => void, chosen?: SerialPort): Promise<SerialLink> {
  const port = chosen ?? (await choosePort())
  await port.open({ baudRate: 115200 })
  try {
    await port.setSignals({ dataTerminalReady: false, requestToSend: false })
  } catch {
    // Some bridges have no control lines; nothing to drop.
  }
  const reader = port.readable!.getReader()
  const writer = port.writable!.getWriter()
  const enc = new TextEncoder()
  const session = new SetupSession((t) => writer.write(enc.encode(t)), trace)
  let closed = false
  void (async () => {
    const dec = new TextDecoder()
    try {
      for (;;) {
        const { value, done } = await reader.read()
        if (done) break
        session.feed(dec.decode(value, { stream: true }))
      }
    } catch {
      // The port went away (unplugged or closed); the next command times out and says so.
    }
  })()
  return {
    session,
    port,
    close: async () => {
      if (closed) return
      closed = true
      await reader.cancel().catch(() => {})
      reader.releaseLock()
      writer.releaseLock()
      await port.close().catch(() => {})
    },
  }
}
