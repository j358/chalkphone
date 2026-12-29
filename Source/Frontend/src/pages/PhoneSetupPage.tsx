import { useQuery, useQueryClient } from '@tanstack/react-query'
import { useEffect, useRef, useState } from 'react'
import { Link, useParams } from 'react-router'
import { PageTitle } from '@/components/AppShell'
import { Button } from '@/components/ui/button'
import { CheckRow } from '@/components/ui/check'
import { Input, Label } from '@/components/ui/input'
import { Notice, NumberTag, Spinner } from '@/components/ui/misc'
import { Panel, PanelBody } from '@/components/ui/panel'
import { api, ApiError, errorText } from '@/lib/api'
import { useNames } from '@/lib/names'
import { bars, canJoin, csrCurve, formFrom, hasLogin, pick, planSetup, type SetupForm } from '@/lib/phoneSetup'
import { fetchManifest, flash, FlashError, loadImages, updateOffered, type Manifest, type Progress } from '@/lib/firmware'
import { choosePort, connectSerial, serialSupported, SetupError, type Network, type ScanResult, type SerialLink, type Shown } from '@/lib/serial'
import { cn } from '@/lib/utils'
import { NotFound } from './NotFound'

type Stage =
  | { k: 'idle' }
  | { k: 'connecting' }
  | { k: 'ready'; version: string; shown: Shown }
  | { k: 'saving'; version: string; shown: Shown }
  | { k: 'saved' }
  | { k: 'erased' }
  | { k: 'flashing'; p: Progress }

/** The phone's Wi‑Fi scan: none from firmware without SCAN ('unsupported'). */
type Scan =
  | { k: 'scanning' }
  | { k: 'done'; result: ScanResult }
  | { k: 'failed'; message: string }
  | { k: 'unsupported' }

function message(e: unknown) {
  if (e instanceof SetupError) return e.message.charAt(0).toUpperCase() + e.message.slice(1)
  if (e instanceof DOMException && e.name === 'NotFoundError') return 'No port was chosen.'
  if (e instanceof DOMException && e.name === 'NetworkError')
    return 'The port is in use. Close anything else talking to the phone (a serial monitor, another tab) and try again.'
  if (e instanceof ApiError) return errorText(e)
  return e instanceof Error ? e.message : 'Something went wrong. Try again.'
}

/** Phone setup over USB serial: Wi-Fi from the parent, server and login from the API (web-app.md §1, device-setup.md §4). */
// Verifies: DS-PHN-005 (device-setup) [FR-PHN-019, FR-SEC-018] (set up a phone from the browser; Wi-Fi password only to the phone)
// Verifies: DS-MGT-003 (web-app) [FR-MGT-003] (phone setup page)
export function PhoneSetupPage() {
  const { number = '' } = useParams()
  const qc = useQueryClient()
  const { label } = useNames()
  const phones = useQuery({ queryKey: ['accounts', 'phone'], queryFn: () => api.accounts('phone') })
  const server = useQuery({ queryKey: ['sip-server'], queryFn: api.sipServer })
  // The firmware this server offers (ADR-018); none on a server built without it.
  const firmware = useQuery({ queryKey: ['firmware'], queryFn: fetchManifest, staleTime: Infinity })
  const link = useRef<SerialLink | null>(null)
  // The port last chosen, so Install doesn't ask again after a phone that didn't answer.
  const port = useRef<SerialPort | null>(null)
  const [stage, setStage] = useState<Stage>({ k: 'idle' })
  const [form, setForm] = useState<SetupForm | null>(null)
  const [error, setError] = useState<string | null>(null)
  const [log, setLog] = useState<string[]>([])
  // Credentials issued on this visit but not yet committed: the phone must get new ones on the next try.
  const [mustRenew, setMustRenew] = useState(false)
  const [scan, setScan] = useState<Scan | null>(null)

  const trace = (line: string, dir: 'in' | 'out') => setLog((l) => [...l.slice(-199), `${dir === 'out' ? '>' : ' '} ${line}`])

  async function disconnect(abort: boolean) {
    const l = link.current
    link.current = null
    if (!l) return
    if (abort) await l.session.abort().catch(() => {})
    await l.close()
  }
  // Leaving the page ends the session, so the phone's log resumes at once rather than after 2 minutes.
  useEffect(() => () => void disconnect(true), [])

  async function connect(chosen?: SerialPort, tries?: number) {
    setError(null)
    setStage({ k: 'connecting' })
    try {
      port.current = chosen ?? (await choosePort())
      link.current = await connectSerial(trace, port.current)
      const version = await link.current.session.open(tries)
      const shown = await link.current.session.show()
      setForm(formFrom(shown))
      setStage({ k: 'ready', version, shown })
      void runScan(false)
    } catch (e) {
      const silent = e instanceof SetupError && /didn’t answer/.test(e.message)
      setError(
        message(e) +
          (silent && firmware.data
            ? ' A new board, or a phone that isn’t starting, needs its firmware installed: use Install firmware.'
            : ''),
      )
      await disconnect(false)
      setStage({ k: 'idle' })
    }
  }

  /**
   * Installs or updates the firmware, then reconnects to set the phone up. Both write the same regions and
   * never the settings (device-setup.md §5); only the label differs.
   */
  async function install() {
    const m = firmware.data
    if (!m) return
    setError(null)
    let p = link.current?.port ?? port.current
    await disconnect(true)
    try {
      p ??= await choosePort()
    } catch (e) {
      setError(message(e))
      return
    }
    port.current = p
    setStage({ k: 'flashing', p: { done: 0, what: 'Downloading the firmware…' } })
    try {
      const images = await loadImages(m)
      await flash(p, images, (progress) => setStage({ k: 'flashing', p: progress }), (l) => trace(l, 'in'))
    } catch (e) {
      setError(
        e instanceof FlashError && e.noBootloader
          ? `${e.message} Unplug the phone, hold its BOOT button while plugging it back in, then press Install firmware again.`
          : `${message(e)} Nothing is lost: press Install firmware to try again.`,
      )
      setStage({ k: 'idle' })
      return
    }
    // The new firmware boots; give it longer to answer than a restart.
    await connect(p, 30)
  }

  /** Asks the phone what Wi‑Fi it sees. Again means reopening the session first, as it may have timed out. */
  async function runScan(again: boolean) {
    const s = link.current?.session
    if (!s) return
    setScan({ k: 'scanning' })
    try {
      if (again) await s.open(3)
      const result = await s.scan()
      setScan(result ? { k: 'done', result } : { k: 'unsupported' })
    } catch (e) {
      setScan({ k: 'failed', message: message(e) })
    }
  }

  async function save(version: string, shown: Shown) {
    if (!form || !link.current || !server.data?.host) return
    setError(null)
    let plan
    try {
      const account = phones.data?.find((a) => a.number === number)
      plan = planSetup(
        shown,
        { ...form, newLogin: form.newLogin || mustRenew },
        number,
        { host: server.data.host, port: server.data.port, tls: server.data.tls },
        account?.cert_not_after ?? null,
      )
    } catch (e) {
      setError(message(e))
      return
    }
    setStage({ k: 'saving', version, shown })
    const s = link.current.session
    try {
      // The session may have ended by itself while the parent typed (2 minutes idle); reopen it.
      await s.open(3)
      for (const [key, value] of plan.sets) await s.set(key, value)
      if (plan.newPassword) {
        setMustRenew(true)
        const c = await api.issueCredentials(number)
        await s.set('sip_user', c.username)
        await s.set('sip_pass', c.password)
      }
      if (plan.newCertificate) {
        // The key stays on the phone; only its request and the signed certificate cross (FR-SEC-019).
        const signed = await api.signCertificate(number, await s.csr(csrCurve(shown)))
        await s.setDer('cert', signed.certificate)
        await s.setDer('ca', signed.root_ca)
      }
      await s.commit()
      setMustRenew(false)
      await disconnect(false)
      void qc.invalidateQueries({ queryKey: ['accounts', 'phone'] })
      setStage({ k: 'saved' })
    } catch (e) {
      await s.abort().catch(() => {})
      setError(message(e))
      setStage({ k: 'ready', version, shown })
    }
  }

  async function erase() {
    if (!link.current) return
    setError(null)
    try {
      await link.current.session.open(3)
      await link.current.session.clear()
      await disconnect(false)
      setStage({ k: 'erased' })
    } catch (e) {
      setError(message(e))
    }
  }

  if (phones.isPending || server.isPending) return <Spinner />
  if (phones.isError) return <Notice>{errorText(phones.error)}</Notice>
  if (!phones.data.some((p) => p.number === number)) return <NotFound />
  const me = label(number)

  return (
    <>
      <Link to={`/phones/${number}`} className="mb-2 inline-flex min-h-11 items-center gap-1 font-medium no-underline">
        <svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round" aria-hidden="true">
          <path d="M15 18l-6-6 6-6" />
        </svg>
        {me === number ? 'Phone' : me}
      </Link>
      <PageTitle eyebrow="Phone setup" title="Set up over USB" aside={<NumberTag number={number} boxed className="text-2xl" />} />

      {!serialSupported() ? (
        <Unsupported />
      ) : server.isError || !server.data?.host ? (
        <Notice>
          {server.isError
            ? errorText(server.error)
            : 'This server doesn’t know the address phones should use. Ask its admin to set SIP_HOST.'}
        </Notice>
      ) : (
        <div className="grid gap-5 md:grid-cols-2 md:items-start">
          <div className="flex flex-col gap-5">
            {(stage.k === 'idle' || stage.k === 'connecting') && (
              <Panel title="1 · Connect" footer="Works in Chrome or Edge on a computer.">
                <PanelBody>
                  <ol className="m-0 flex flex-col gap-1.5 pl-5 text-[15px]">
                    <li>Plug the phone into this computer with a USB cable.</li>
                    <li>Press Connect and pick the phone’s port (often “USB Serial” or “CH343”).</li>
                  </ol>
                  <Notice tone="info">Connecting restarts the phone. If it’s on a call, the call ends.</Notice>
                  <Button className="self-start" disabled={stage.k === 'connecting'} onClick={() => connect()}>
                    {stage.k === 'connecting' ? 'Waiting for the phone…' : 'Connect'}
                  </Button>
                  {firmware.data && (
                    <div className="flex flex-col gap-1.5 border-t border-border pt-3">
                      <p className="m-0 text-sm text-secondary-foreground">
                        A new board, or a phone that won’t start? Install the ChalkPhone firmware first. A phone keeps its
                        settings.
                      </p>
                      <Button variant="outline" className="self-start" disabled={stage.k === 'connecting'} onClick={install}>
                        Install firmware
                      </Button>
                    </div>
                  )}
                </PanelBody>
              </Panel>
            )}

            {stage.k === 'flashing' && <FlashingPanel p={stage.p} />}

            {(stage.k === 'ready' || stage.k === 'saving') && form && (
              <SettingsPanel
                number={number}
                stage={stage}
                form={form}
                setForm={setForm}
                mustRenew={mustRenew}
                scan={scan}
                onRescan={() => runScan(true)}
                onSave={() => save(stage.version, stage.shown)}
                onCancel={async () => {
                  await disconnect(true)
                  setStage({ k: 'idle' })
                }}
              />
            )}

            {stage.k === 'saved' && (
              <Panel title="Done">
                <PanelBody>
                  <Notice tone="ok">
                    Saved. The phone is restarting; it should connect within a minute. You can unplug it.
                  </Notice>
                  <Button variant="outline" className="self-start" onClick={() => setStage({ k: 'idle' })}>
                    Set up again
                  </Button>
                </PanelBody>
              </Panel>
            )}
            {stage.k === 'erased' && (
              <Notice tone="ok">The phone’s settings are erased. It’s restarting and will wait to be set up.</Notice>
            )}
            {error && <Notice>{error}</Notice>}
          </div>

          <div className="flex flex-col gap-5">
            {(stage.k === 'ready' || stage.k === 'saving') && (
              <FirmwarePanel phone={stage.version} manifest={firmware.data ?? null} busy={stage.k === 'saving' || scan?.k === 'scanning'} onUpdate={install} />
            )}
            {(stage.k === 'ready' || stage.k === 'saving') && (
              <Panel title="Erase this phone" tone="danger">
                <PanelBody>
                  <p className="m-0 text-sm text-secondary-foreground">
                    Removes its Wi‑Fi, server and login. It restarts and waits to be set up again, by any family.
                  </p>
                  <EraseButton onErase={erase} disabled={stage.k === 'saving' || scan?.k === 'scanning'} />
                </PanelBody>
              </Panel>
            )}
            <details className="rounded-lg border border-border-strong bg-card">
              <summary className="min-h-11 cursor-pointer px-3.5 py-2.5 text-sm font-semibold">What the phone said</summary>
              <pre className="m-0 max-h-80 overflow-auto border-t border-border bg-strip px-3.5 py-2.5 font-mono text-xs whitespace-pre-wrap">
                {log.length ? log.join('\n') : 'Nothing yet.'}
              </pre>
            </details>
          </div>
        </div>
      )}
    </>
  )
}

/** The phone's firmware against the server's, with Update when they differ (FR-PHN-026). */
function FirmwarePanel({
  phone,
  manifest,
  busy,
  onUpdate,
}: {
  phone: string
  manifest: Manifest | null
  busy: boolean
  onUpdate: () => void
}) {
  const offered = updateOffered(phone, manifest)
  return (
    <Panel title="Firmware">
      <PanelBody>
        <dl className="m-0 grid grid-cols-[auto_1fr] gap-x-4 gap-y-1 text-sm">
          <dt className="text-secondary-foreground">This phone</dt>
          <dd className="m-0 font-mono">{phone || '(unknown)'}</dd>
          <dt className="text-secondary-foreground">This server</dt>
          <dd className="m-0 font-mono">{manifest?.version ?? '(none)'}</dd>
        </dl>
        {!manifest ? (
          <p className="m-0 text-sm text-secondary-foreground">This server has no firmware to offer.</p>
        ) : offered ? (
          <>
            <p className="m-0 text-sm text-secondary-foreground">
              Updating takes about a minute. The phone keeps its Wi‑Fi, login and settings.
            </p>
            <Button variant="outline" className="self-start" disabled={busy} onClick={onUpdate}>
              Update firmware
            </Button>
          </>
        ) : (
          <p className="m-0 text-sm text-secondary-foreground">Up to date.</p>
        )}
      </PanelBody>
    </Panel>
  )
}

function FlashingPanel({ p }: { p: Progress }) {
  const pct = Math.round(p.done * 100)
  return (
    <Panel title="Installing firmware">
      <PanelBody>
        <p className="m-0 text-[15px]">{p.what}</p>
        <div
          className="h-2.5 overflow-hidden rounded-full bg-strip"
          role="progressbar"
          aria-valuemin={0}
          aria-valuemax={100}
          aria-valuenow={pct}
          aria-label="Firmware written"
        >
          <div className="h-full bg-primary transition-[width]" style={{ width: `${pct}%` }} />
        </div>
        <Notice tone="info">Don’t unplug the phone or close this page until it’s done.</Notice>
      </PanelBody>
    </Panel>
  )
}

function SettingsPanel({
  number,
  stage,
  form,
  setForm,
  mustRenew,
  scan,
  onRescan,
  onSave,
  onCancel,
}: {
  number: string
  stage: { k: 'ready' | 'saving'; version: string; shown: Shown }
  form: SetupForm
  setForm: (f: SetupForm) => void
  mustRenew: boolean
  scan: Scan | null
  onRescan: () => void
  onSave: () => void
  onCancel: () => void
}) {
  const { label } = useNames()
  const { shown } = stage
  const set = (patch: Partial<SetupForm>) => setForm({ ...form, ...patch })
  const busy = stage.k === 'saving'
  const scanning = scan?.k === 'scanning'
  const picked = scan?.k === 'done' ? scan.result.networks.find((n) => n.ssid === form.ssid) : undefined
  const other = shown.sip_user && shown.sip_user !== number ? shown.sip_user : null
  const keepsLogin = hasLogin(shown, number) && !mustRenew

  return (
    <Panel title="2 · Settings" footer={`Phone firmware ${stage.version || '(unknown)'}`}>
      <form
        className="flex flex-col gap-4 p-3.5"
        onSubmit={(e) => {
          e.preventDefault()
          onSave()
        }}
      >
        {other && (
          <Notice tone="info">
            This phone is set up as <NumberTag number={label(other)} />. Saving makes it <NumberTag number={label(number)} />.
          </Notice>
        )}
        {scan && scan.k !== 'unsupported' && (
          <Networks scan={scan} selected={form.ssid} disabled={busy} onPick={(n) => setForm(pick(form, n))} onRescan={onRescan} />
        )}
        <div className="flex flex-col gap-1.5">
          <Label htmlFor="ssid">{scan?.k === 'done' ? 'Wi‑Fi name (or type one)' : 'Wi‑Fi name'}</Label>
          <Input id="ssid" value={form.ssid} autoComplete="off" spellCheck={false} onChange={(e) => set({ ssid: e.target.value })} />
        </div>
        <div className="flex flex-col gap-1.5">
          <Label htmlFor="wifi-pass">Wi‑Fi password</Label>
          <Input
            id="wifi-pass"
            type="password"
            value={form.wifiPass}
            autoComplete="off"
            disabled={form.openNetwork}
            placeholder={shown.wifi_pass_set ? 'Saved on the phone: leave empty to keep' : ''}
            onChange={(e) => set({ wifiPass: e.target.value })}
            aria-describedby="wifi-pass-hint"
          />
          <span id="wifi-pass-hint" className="text-[13px] text-muted-foreground">
            Goes straight to the phone. ChalkPhone’s server never sees it.
          </span>
          <CheckRow checked={form.openNetwork} onChange={(on) => set({ openNetwork: on, wifiPass: '' })}>
            Open network (no password)
          </CheckRow>
          {picked?.security === 'wep' && (
            <Notice tone="info">This network uses WEP, an old kind of Wi‑Fi security that is easy to break. The phone can join it, but WPA2 or WPA3 on the router is safer.</Notice>
          )}
        </div>

        <p className="m-0 text-sm text-secondary-foreground">
          {keepsLogin
            ? `The phone already has ${label(number)}’s login; it keeps it.`
            : `The phone gets a new login for ${label(number)}. Anything else using that login stops working.`}
        </p>

        <details className="rounded-md border border-border">
          <summary className="min-h-11 cursor-pointer px-3 py-2.5 text-sm font-semibold">More settings</summary>
          <div className="flex flex-col gap-3 border-t border-border p-3">
            <div className="grid grid-cols-2 gap-3">
              <div className="flex flex-col gap-1.5">
                <Label htmlFor="tx">Wi‑Fi power</Label>
                <Input id="tx" inputMode="numeric" value={form.txDbm} placeholder="Default" onChange={(e) => set({ txDbm: e.target.value })} />
              </div>
              <div className="flex flex-col gap-1.5">
                <Label htmlFor="keypad">Keypad layout</Label>
                <Input id="keypad" inputMode="numeric" value={form.keypad} placeholder="0" onChange={(e) => set({ keypad: e.target.value })} />
              </div>
            </div>
            <span className="text-[13px] text-muted-foreground">
              These belong to the phone’s board and are kept unless you change them. Wi‑Fi power is 2–20 (lower can
              quiet a hum in the earpiece); the keypad layout is 0–2 and depends on how the board is wired.
            </span>
            {keepsLogin && (
              <CheckRow checked={form.newLogin} onChange={(on) => set({ newLogin: on })}>
                Give the phone a new SIP password
              </CheckRow>
            )}
          </div>
        </details>

        <div className="flex flex-wrap gap-2.5">
          <Button type="submit" disabled={busy || scanning}>{busy ? 'Saving…' : 'Save to phone'}</Button>
          <Button variant="outline" disabled={busy} onClick={onCancel}>Disconnect</Button>
        </div>
      </form>
    </Panel>
  )
}

/** The networks the phone sees, to pick from instead of typing (device-setup.md §4). */
function Networks({
  scan,
  selected,
  disabled,
  onPick,
  onRescan,
}: {
  scan: Exclude<Scan, { k: 'unsupported' }>
  selected: string
  disabled: boolean
  onPick: (n: Network) => void
  onRescan: () => void
}) {
  const scanning = scan.k === 'scanning'
  return (
    <div role="group" aria-labelledby="networks-title" className="flex flex-col gap-1.5">
      <div className="flex items-center justify-between gap-2">
        <span id="networks-title" className="text-sm font-semibold">Networks the phone can see</span>
        <Button type="button" variant="outline" size="sm" disabled={disabled || scanning} onClick={onRescan}>
          {scanning ? 'Looking…' : 'Look again'}
        </Button>
      </div>
      {scan.k === 'scanning' && <p className="m-0 text-sm text-secondary-foreground">The phone is looking for Wi‑Fi. This takes a few seconds.</p>}
      {scan.k === 'failed' && <Notice tone="info">{scan.message} Type the network’s name below instead.</Notice>}
      {scan.k === 'done' && (
        <>
          {scan.result.networks.length === 0 ? (
            <p className="m-0 text-sm text-secondary-foreground">The phone sees no named networks. Type the name below.</p>
          ) : (
            <ul className="m-0 flex max-h-72 list-none flex-col overflow-auto rounded-md border border-border p-0">
              {scan.result.networks.map((n) => {
                const ok = canJoin(n)
                const on = n.ssid === selected
                return (
                  <li key={n.ssid} className="border-b border-border last:border-b-0">
                    <button
                      type="button"
                      disabled={disabled || !ok}
                      aria-pressed={on}
                      onClick={() => onPick(n)}
                      className={cn(
                        'flex min-h-11 w-full items-center gap-3 px-3 py-2 text-left text-[15px]',
                        on && 'bg-strip font-semibold',
                        !ok && 'cursor-default opacity-60',
                      )}
                    >
                      <SignalBars rssi={n.rssi} />
                      <span className="min-w-0 flex-1 truncate">{n.ssid}</span>
                      <span className="shrink-0 text-[13px] text-muted-foreground">{SECURITY_TEXT[n.security]}</span>
                    </button>
                  </li>
                )
              })}
            </ul>
          )}
          <span className="text-[13px] text-muted-foreground">
            The phone uses 2.4 GHz Wi‑Fi only, so 5 GHz‑only networks aren’t listed.
            {scan.result.hidden > 0 &&
              ` Plus ${scan.result.hidden} hidden network${scan.result.hidden === 1 ? '' : 's'}: to use one, type its name.`}
          </span>
        </>
      )}
    </div>
  )
}

const SECURITY_TEXT: Record<Network['security'], string> = {
  open: 'Open',
  wep: 'WEP (old)',
  psk: 'Password',
  enterprise: 'Work login: not supported',
}

function SignalBars({ rssi }: { rssi: number }) {
  const n = bars(rssi)
  return (
    <svg width="18" height="14" viewBox="0 0 18 14" role="img" aria-label={`Signal ${n} of 4`} className="shrink-0">
      {[0, 1, 2, 3].map((i) => (
        <rect key={i} x={i * 4.5} y={10 - i * 3.3} width="3" height={4 + i * 3.3} rx="0.5" fill="currentColor" opacity={i < n ? 1 : 0.25} />
      ))}
    </svg>
  )
}

function EraseButton({ onErase, disabled }: { onErase: () => void; disabled: boolean }) {
  const [confirming, setConfirming] = useState(false)
  return confirming ? (
    <div className="flex flex-wrap gap-2.5">
      <Button variant="destructive" disabled={disabled} onClick={onErase}>Yes, erase it</Button>
      <Button variant="outline" onClick={() => setConfirming(false)}>Cancel</Button>
    </div>
  ) : (
    <Button variant="destructive" className="self-start" disabled={disabled} onClick={() => setConfirming(true)}>
      Erase settings
    </Button>
  )
}

/** No Web Serial: say what works, and the terminal route (device-setup.md §4). */
function Unsupported() {
  const insecure = typeof window !== 'undefined' && !window.isSecureContext
  return (
    <Panel title="This browser can’t talk to the phone">
      <PanelBody>
        <p className="m-0">
          {insecure
            ? 'Phone setup needs a secure connection. Open this app over https:// and try again.'
            : 'Phone setup needs Chrome or Edge on a computer (Windows, Mac, Linux or a Chromebook). Phones and tablets can’t do it.'}
        </p>
        <p className="m-0 text-sm text-secondary-foreground">
          Without one, a serial terminal works too: 115200 baud, local echo on. Type <code>SETUP</code>, then{' '}
          <code>SET wifi_ssid …</code>, <code>SET wifi_pass …</code> and the rest, then <code>COMMIT</code>. Get the
          phone’s login from the phone’s page.
        </p>
      </PanelBody>
    </Panel>
  )
}
