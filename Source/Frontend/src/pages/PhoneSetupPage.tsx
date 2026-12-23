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
import { csrCurve, formFrom, hasLogin, planSetup, type SetupForm } from '@/lib/phoneSetup'
import { connectSerial, serialSupported, SetupError, type SerialLink, type Shown } from '@/lib/serial'
import { NotFound } from './NotFound'

type Stage =
  | { k: 'idle' }
  | { k: 'connecting' }
  | { k: 'ready'; version: string; shown: Shown }
  | { k: 'saving'; version: string; shown: Shown }
  | { k: 'saved' }
  | { k: 'erased' }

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
  const link = useRef<SerialLink | null>(null)
  const [stage, setStage] = useState<Stage>({ k: 'idle' })
  const [form, setForm] = useState<SetupForm | null>(null)
  const [error, setError] = useState<string | null>(null)
  const [log, setLog] = useState<string[]>([])
  // Credentials issued on this visit but not yet committed: the phone must get new ones on the next try.
  const [mustRenew, setMustRenew] = useState(false)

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

  async function connect() {
    setError(null)
    setStage({ k: 'connecting' })
    try {
      link.current = await connectSerial(trace)
      const version = await link.current.session.open()
      const shown = await link.current.session.show()
      setForm(formFrom(shown))
      setStage({ k: 'ready', version, shown })
    } catch (e) {
      setError(message(e))
      await disconnect(false)
      setStage({ k: 'idle' })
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
                  <Button className="self-start" disabled={stage.k === 'connecting'} onClick={connect}>
                    {stage.k === 'connecting' ? 'Waiting for the phone…' : 'Connect'}
                  </Button>
                </PanelBody>
              </Panel>
            )}

            {(stage.k === 'ready' || stage.k === 'saving') && form && (
              <SettingsPanel
                number={number}
                stage={stage}
                form={form}
                setForm={setForm}
                mustRenew={mustRenew}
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
              <Panel title="Erase this phone" tone="danger">
                <PanelBody>
                  <p className="m-0 text-sm text-secondary-foreground">
                    Removes its Wi‑Fi, server and login. It restarts and waits to be set up again, by any family.
                  </p>
                  <EraseButton onErase={erase} disabled={stage.k === 'saving'} />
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

function SettingsPanel({
  number,
  stage,
  form,
  setForm,
  mustRenew,
  onSave,
  onCancel,
}: {
  number: string
  stage: { k: 'ready' | 'saving'; version: string; shown: Shown }
  form: SetupForm
  setForm: (f: SetupForm) => void
  mustRenew: boolean
  onSave: () => void
  onCancel: () => void
}) {
  const { label } = useNames()
  const { shown } = stage
  const set = (patch: Partial<SetupForm>) => setForm({ ...form, ...patch })
  const busy = stage.k === 'saving'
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
        <div className="flex flex-col gap-1.5">
          <Label htmlFor="ssid">Wi‑Fi name</Label>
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
          <Button type="submit" disabled={busy}>{busy ? 'Saving…' : 'Save to phone'}</Button>
          <Button variant="outline" disabled={busy} onClick={onCancel}>Disconnect</Button>
        </div>
      </form>
    </Panel>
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
