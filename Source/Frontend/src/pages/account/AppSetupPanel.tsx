import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query'
import QRCode from 'qrcode'
import { useEffect, useState, type ReactNode } from 'react'
import { Button } from '@/components/ui/button'
import { Notice } from '@/components/ui/misc'
import { Panel, PanelBody } from '@/components/ui/panel'
import { api, errorText, type SettingsLink, type Tunnel, type TunnelStatus } from '@/lib/api'
import { cn } from '@/lib/utils'

/** After this, a handshake counts as the new tunnel's: the server clears it when a tunnel is made again. */
export const tunnelUp = (s: TunnelStatus | undefined) =>
  !!s?.last_handshake && !!s.created_at && Date.parse(s.last_handshake) >= Date.parse(s.created_at) - 1000

/** Linphone has fetched the link made at `since`. */
export const fetchedSince = (s: TunnelStatus | undefined, since: number) =>
  !!s?.settings_fetched_at && Date.parse(s.settings_fetched_at) >= since - 1000

/** The tunnel's name in WireGuard (at most 15 characters), as the server names the file: `ChalkPhone-5681`. */
export const tunnelName = (number: string) => (`ChalkPhone-${number}`.length <= 15 ? `ChalkPhone-${number}` : `Chalk-${number}`)

/** "12:04" left of a link, or null once it has run out. */
export function timeLeft(expiresAt: string, now: number): string | null {
  const s = Math.floor((Date.parse(expiresAt) - now) / 1000)
  return s <= 0 ? null : `${Math.floor(s / 60)}:${String(s % 60).padStart(2, '0')}`
}

function useNow(on: boolean) {
  const [now, setNow] = useState(Date.now())
  useEffect(() => {
    if (!on) return
    const t = setInterval(() => setNow(Date.now()), 1000)
    return () => clearInterval(t)
  }, [on])
  return now
}

function Qr({ text, label }: { text: string; label: string }) {
  const [src, setSrc] = useState<string | null>(null)
  useEffect(() => {
    let live = true
    void QRCode.toDataURL(text, { errorCorrectionLevel: 'M', margin: 2, width: 240 }).then((u) => live && setSrc(u))
    return () => {
      live = false
    }
  }, [text])
  return src ? (
    <img src={src} alt={label} width={240} height={240} className="self-center rounded-md border border-border bg-white" />
  ) : (
    <div className="size-60 self-center rounded-md border border-border" aria-hidden="true" />
  )
}

function Tick({ on, children }: { on: boolean; children: ReactNode }) {
  return (
    <p className={cn('m-0 flex items-center gap-2 text-sm', on ? 'font-semibold text-ok' : 'text-muted-foreground')}>
      <span aria-hidden="true">{on ? '✓' : '…'}</span>
      {children}
    </p>
  )
}

function Step({ n, title, children }: { n: number | null; title: string; children: ReactNode }) {
  return (
    <section className="flex flex-col gap-3 border-t border-border pt-3 first:border-t-0 first:pt-0">
      <h3 className="m-0 text-[15px] font-semibold">{n === null ? title : `${n} · ${title}`}</h3>
      {children}
    </section>
  )
}

/**
 * "Set up app" for a contact (wireguard.md §7): on an internet-facing server the WireGuard tunnel first, then
 * Linphone's settings; each a QR code, or a link to tap when this page is open on the mobile itself.
 */
// Verifies: DS-SEC-004 (wireguard) [FR-MGT-006, FR-SEC-023] (tunnel config shown once; Linphone's one-time link)
export function AppSetupPanel({ number }: { number: string }) {
  const qc = useQueryClient()
  const server = useQuery({ queryKey: ['sip-server'], queryFn: api.sipServer })
  const [tunnel, setTunnel] = useState<Tunnel | null>(null)
  const [link, setLink] = useState<(SettingsLink & { made: number }) | null>(null)
  // A tunnel file downloaded on this visit: its key went straight to the download, so the page only watches.
  const [downloaded, setDownloaded] = useState(false)
  const [confirming, setConfirming] = useState<'qr' | 'file' | null>(null)
  const now = useNow(link !== null)
  const watching = tunnel !== null || downloaded || (link !== null && timeLeft(link.expires_at, now) !== null)
  const status = useQuery({
    queryKey: ['tunnel', number],
    queryFn: () => api.tunnelStatus(number),
    enabled: server.data?.tunnel === true || link !== null,
    refetchInterval: watching ? 3000 : false,
  })
  const makeTunnel = useMutation({
    mutationFn: () => api.makeTunnel(number),
    onSuccess: (t) => {
      setTunnel(t)
      setDownloaded(false)
      setConfirming(null)
      void qc.invalidateQueries({ queryKey: ['tunnel', number] })
    },
  })
  const makeLink = useMutation({
    mutationFn: () => api.makeSettingsLink(number),
    onSuccess: (l) => setLink({ ...l, made: Date.now() }),
  })

  const viaTunnel = server.data?.tunnel === true
  const hadTunnel = !!status.data?.address
  const left = link ? timeLeft(link.expires_at, now) : null
  const fetched = link ? fetchedSince(status.data, link.made) : false
  const name = tunnelName(number)
  // A plain form post: the server answers with the file under its name, which every mobile browser keeps.
  const fileForm = (label: string, primary = false) => (
    <form
      method="post"
      action={`/api/contacts/${encodeURIComponent(number)}/tunnel/conf`}
      onSubmit={() => {
        // After the browser has sent the form: a form taken off the page while it is submitted isn't sent at all.
        setTimeout(() => {
          setTunnel(null)
          setDownloaded(true)
          setConfirming(null)
        }, 0)
        setTimeout(() => void qc.invalidateQueries({ queryKey: ['tunnel', number] }), 1500)
      }}
    >
      <Button type="submit" variant={primary ? 'primary' : 'outline'}>{label}</Button>
    </form>
  )

  if (server.isPending) return null
  if (server.data?.tls && !viaTunnel) {
    return (
      <Panel title="Set up app">
        <PanelBody>
          <Notice tone="info">This server can’t take calls from phone apps yet: its admin hasn’t turned on the tunnel for them.</Notice>
        </PanelBody>
      </Panel>
    )
  }

  return (
    <Panel
      title="Set up app"
      footer="On iPhones, calls may only ring while Linphone is open: it can’t be woken for a call yet."
    >
      <PanelBody>
        <p className="m-0 text-sm text-secondary-foreground">
          {viaTunnel
            ? 'Two apps on the grown-up’s phone: WireGuard connects it to this server, Linphone makes the calls. Open this page on a computer to scan the codes, or on that phone to tap the buttons.'
            : 'Linphone on the grown-up’s phone makes the calls. Open this page on a computer to scan the code, or on that phone to tap the button.'}
        </p>

        {viaTunnel && (
          <Step n={1} title="Tunnel">
            {tunnel ? (
              <>
                <Qr text={tunnel.config} label="WireGuard tunnel code" />
                <p className="m-0 text-sm">
                  In WireGuard, tap <b>+</b>, then <b>Create from QR code</b>, scan this and name it <b>{name}</b>. Turn the tunnel on.
                </p>
                <Notice tone="info">Shown once: this code holds the tunnel’s key, and isn’t kept here. Leaving the page means making a new one.</Notice>
                <Tick on={tunnelUp(status.data)}>{tunnelUp(status.data) ? 'Connected' : 'Waiting for the tunnel to connect'}</Tick>
              </>
            ) : downloaded ? (
              <>
                <p className="m-0 text-sm">
                  Open <b>{name}.conf</b> from the phone’s downloads with WireGuard, then turn the tunnel on. The file holds the
                  tunnel’s key: delete it from the downloads afterwards.
                </p>
                <Tick on={tunnelUp(status.data)}>{tunnelUp(status.data) ? 'Connected' : 'Waiting for the tunnel to connect'}</Tick>
              </>
            ) : confirming ? (
              <>
                <p className="m-0 text-sm">Make a new tunnel? The old one stops working on that phone until this one is added.</p>
                <div className="flex flex-wrap gap-2.5">
                  {confirming === 'qr' ? (
                    <Button onClick={() => makeTunnel.mutate()} disabled={makeTunnel.isPending}>Make new tunnel</Button>
                  ) : (
                    fileForm('Make new tunnel', true)
                  )}
                  <Button variant="outline" onClick={() => setConfirming(null)}>Cancel</Button>
                </div>
              </>
            ) : (
              <>
                <p className="m-0 text-sm text-secondary-foreground">
                  Install <b>WireGuard</b> from the App Store or Google Play.
                  {hadTunnel && (tunnelUp(status.data) || status.data?.last_handshake ? ' This contact has a tunnel already.' : ' A tunnel was made but hasn’t connected yet.')}
                </p>
                <div className="flex flex-wrap gap-2.5">
                  <Button
                    variant="outline"
                    disabled={makeTunnel.isPending}
                    onClick={() => (hadTunnel ? setConfirming('qr') : makeTunnel.mutate())}
                  >
                    Show QR code
                  </Button>
                  {hadTunnel ? (
                    <Button variant="outline" onClick={() => setConfirming('file')}>Download on this phone</Button>
                  ) : (
                    fileForm('Download on this phone')
                  )}
                </div>
                <p className="m-0 text-[13px] text-muted-foreground">
                  On a computer, show the code and scan it with the phone. On the phone itself, download {name}.conf.
                </p>
              </>
            )}
            {makeTunnel.isError && <Notice>{errorText(makeTunnel.error)}</Notice>}
          </Step>
        )}

        <Step n={viaTunnel ? 2 : null} title="Linphone">
          {link && left ? (
            <>
              <Qr text={link.url} label="Linphone settings code" />
              <p className="m-0 text-sm">
                In Linphone, choose <b>Fetch remote configuration</b> (or <b>QR code</b>) and scan this. On the phone itself,
                tap the button.
              </p>
              <a href={`linphone-config:${link.url}`} className="self-start text-sm font-medium">
                Open in Linphone
              </a>
              <p className="m-0 text-[13px] text-muted-foreground">Works once, for {left} more.</p>
              <Tick on={fetched}>{fetched ? 'Linphone has its settings' : 'Waiting for Linphone'}</Tick>
              {fetched && <Tick on={!!status.data?.registered}>{status.data?.registered ? 'Ready for calls' : 'Waiting for Linphone to sign in'}</Tick>}
            </>
          ) : (
            <>
              {link && !left && !fetched && <Notice tone="info">That link ran out. Make a new one.</Notice>}
              {link && fetched && <Tick on={!!status.data?.registered}>{status.data?.registered ? 'Ready for calls' : 'Linphone has its settings'}</Tick>}
              <p className="m-0 text-sm text-secondary-foreground">
                Install <b>Linphone</b> from the App Store or Google Play. The link gives it a new login: if Linphone is set up
                already, its old one stops working.
              </p>
              <Button variant="outline" className="self-start" disabled={makeLink.isPending} onClick={() => makeLink.mutate()}>
                {link ? 'Make a new Linphone link' : 'Make Linphone link'}
              </Button>
            </>
          )}
          {makeLink.isError && <Notice>{errorText(makeLink.error)}</Notice>}
        </Step>
      </PanelBody>
    </Panel>
  )
}
