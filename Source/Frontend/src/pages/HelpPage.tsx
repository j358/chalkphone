import { useEffect, type ReactNode } from 'react'
import { Link, useLocation } from 'react-router'
import phoneDrawing from '@/assets/help/phone.svg'
import portsDrawing from '@/assets/help/ports.svg'
import { Panel, PanelBody } from '@/components/ui/panel'
import { cn } from '@/lib/utils'

const SECTIONS = [
  { id: 'start', label: 'Getting started' },
  { id: 'use', label: 'Using the phone' },
  { id: 'missed', label: 'Missed calls' },
  { id: 'light', label: 'The light' },
  { id: 'update', label: 'Updating the phone' },
  { id: 'families', label: 'Calling another family' },
  { id: 'app', label: 'Grown-up’s app' },
  { id: 'trouble', label: 'If something’s wrong' },
]

/** The status light, as the firmware drives it (call-controls §5). Swatches are the hues at full brightness. */
export const LIGHTS: { colour: string; swatch: string; blink?: 'slow' | 'fast' | 'gap'; means: string }[] = [
  { colour: 'White, blinking slowly', swatch: '#f4f4f5', blink: 'slow', means: 'Not set up yet. It’s waiting for setup over USB.' },
  { colour: 'Dim red', swatch: '#e02424', means: 'No Wi‑Fi. Also shown for a moment while it starts up.' },
  { colour: 'Amber', swatch: '#f97316', means: 'On Wi‑Fi, connecting to ChalkPhone.' },
  { colour: 'Green', swatch: '#16a34a', means: 'Ready for calls.' },
  {
    colour: 'Green, with a short dark blink',
    swatch: '#16a34a',
    blink: 'gap',
    means: 'Ready, with a missed call. Hold the phone button for 1 second to call them back.',
  },
  {
    colour: 'Magenta',
    swatch: '#d946ef',
    means:
      'Its account details were refused. Check the phone is still listed in ChalkPhone, then set it up again. If you’ve just fixed its account, wait a minute: it tries again by itself.',
  },
  { colour: 'Flashing blue', swatch: '#2563eb', blink: 'fast', means: 'Someone is calling.' },
  { colour: 'Flashing cyan', swatch: '#22d3ee', blink: 'fast', means: 'Calling out.' },
  { colour: 'Blue', swatch: '#2563eb', means: 'In a call.' },
]

const Key = ({ children }: { children: ReactNode }) => (
  <kbd className="inline-block min-w-6 rounded bg-zinc-900 px-1.5 text-center font-sans text-[13px] font-bold text-white">{children}</kbd>
)

function Steps({ steps }: { steps: [string, ReactNode][] }) {
  return (
    <ol className="m-0 grid list-none gap-2.5 p-0 sm:grid-cols-2 lg:grid-cols-3">
      {steps.map(([title, body], i) => (
        <li key={title} className="rounded-md border border-border bg-strip p-3.5">
          <div className="mb-1 flex items-center gap-2.5">
            <span className="grid size-7 shrink-0 place-items-center rounded-full bg-primary text-sm font-bold text-primary-foreground">
              {i + 1}
            </span>
            <span className="font-semibold">{title}</span>
          </div>
          <p className="m-0 text-sm text-secondary-foreground">{body}</p>
        </li>
      ))}
    </ol>
  )
}

function Faq({ q, children }: { q: string; children: ReactNode }) {
  return (
    <details className="border-b border-border last:border-b-0">
      <summary className="flex min-h-12 cursor-pointer items-center px-3.5 font-semibold">{q}</summary>
      <div className="flex flex-col gap-2 px-3.5 pb-3.5 text-sm text-secondary-foreground">{children}</div>
    </details>
  )
}

// Verifies: DS-MGT-003 (web-app) [FR-PHN-019] (help: which port is which, setup, use, the light, missed calls, updating, other families, problems; open without signing in)
export function HelpPage() {
  const { hash } = useLocation()
  // Content renders after the app loads, so jump to a linked section ourselves.
  useEffect(() => {
    if (hash) document.getElementById(hash.slice(1))?.scrollIntoView()
  }, [hash])

  return (
    <div className="flex min-h-dvh flex-col">
      <header className="sticky top-0 z-10 bg-chrome text-chrome-foreground">
        <div className="mx-auto flex min-h-13 max-w-5xl items-center justify-between gap-2 px-4 sm:px-6">
          <span className="text-[15px] font-semibold">ChalkPhone help</span>
          <Link to="/" className="flex min-h-11 items-center px-2 text-sm font-medium text-zinc-300 no-underline hover:text-white">
            Back to ChalkPhone
          </Link>
        </div>
      </header>

      <main className="mx-auto flex w-full max-w-5xl flex-1 flex-col gap-5 px-4 pt-5 pb-10 sm:px-6">
        <div className="grid items-center gap-5 md:grid-cols-[minmax(0,1fr)_minmax(0,1.1fr)]">
          <div>
            <h1 className="m-0 mb-2 text-2xl font-bold tracking-tight">Getting started with ChalkPhone</h1>
            <p className="m-0 text-secondary-foreground">
              A home phone for kids that only calls the people you choose. Plug it in, set it up from a computer once, and it’s
              ready when the light turns green.
            </p>
          </div>
          <img
            src={phoneDrawing}
            alt="Line drawing of the phone: a long base with a cradle at each end, a 3 by 4 keypad in the middle and a round status light below it."
            className="max-h-80 w-full rounded-lg border border-border bg-white object-contain p-2"
          />
        </div>

        <nav aria-label="Help sections" className="flex gap-1.5 overflow-x-auto">
          {SECTIONS.map((s) => (
            <a key={s.id} href={`#${s.id}`} className="flex min-h-11 shrink-0 items-center rounded-full bg-strip px-3.5 text-sm font-medium text-foreground no-underline">
              {s.label}
            </a>
          ))}
        </nav>

        <section id="start" className="flex scroll-mt-16 flex-col gap-5">
          <Panel title="Which port is which">
            <PanelBody>
              <p className="m-0">The phone has two USB‑C ports side by side on its long edge. They look the same, so check before plugging in.</p>
              <img
                src={portsDrawing}
                alt="Side view of the phone’s long edge: the left USB-C port is labelled Handset, the right one Power and setup."
                className="w-full rounded-md border border-border bg-white"
              />
              <p className="m-0">
                <b>Left: the handset.</b> It usually stays plugged in. <b>Right: power and setup.</b> A USB charger normally, or a
                computer while you set the phone up.
              </p>
            </PanelBody>
          </Panel>
          <Panel title="Set up a new phone" footer="You need a computer with Chrome or Edge, and a USB‑C cable that carries data, not just power.">
            <PanelBody>
              <Steps
                steps={[
                  ['Add the phone', <>In ChalkPhone, open <b>Phones</b> and choose <b>Add phone</b>. It gets its own number.</>],
                  ['Plug it into the computer', <>Use the <b>right‑hand port</b>. Keep the handset in the left one.</>],
                  ['Set up over USB', <>On the phone’s page choose <b>Set up over USB</b>, then pick the phone in the browser’s list.</>],
                  ['Choose your Wi‑Fi', <>Pick your network from the list the phone sees and type its password. The phone uses 2.4 GHz Wi‑Fi.</>],
                  ['Finish and move it', <>Plug the phone into a USB charger wherever it will live. The light turns <b>green</b> when it’s ready.</>],
                  ['Choose who it can call', <>On the phone’s page, tick who it may call and who may call it. Nobody else can.</>],
                ]}
              />
            </PanelBody>
          </Panel>
        </section>

        <section id="use" className="grid scroll-mt-16 items-start gap-5 md:grid-cols-2">
          <Panel title="Using the phone">
            <dl className="m-0">
              {(
                [
                  ['Call someone', <>Type their number or speed dial, then press the handset’s phone button, <Key>✱</Key> or <Key>#</Key>.</>],
                  ['Answer', <>When it rings in the earpiece, press the phone button, <Key>✱</Key> or <Key>#</Key>.</>],
                  ['Hang up', <>Press the same again. A short tone means the other person hung up.</>],
                  ['Hotline', <>Press the phone button with nothing typed to call the phone’s hotline. Choose who that is under <b>Hotline</b> on the phone’s page, from the people it may call.</>],
                  ['Call back', <>Hold the phone button, or <Key>✱</Key>, for 1 second to call the last person again. If the light shows a missed call, this calls them back instead.</>],
                  ['Louder or quieter', <>Press <b>+</b> or <b>−</b> on the handset.</>],
                  ['Start again', <>Typed digits clear by themselves after 30 seconds.</>],
                ] as [string, ReactNode][]
              ).map(([what, how]) => (
                <div key={what} className="grid gap-1 border-b border-border px-3.5 py-2.5 text-sm last:border-b-0 sm:grid-cols-[9rem_minmax(0,1fr)]">
                  <dt className="font-semibold">{what}</dt>
                  <dd className="m-0 text-secondary-foreground">{how}</dd>
                </div>
              ))}
            </dl>
          </Panel>
          <Panel title="Numbers to dial">
            <PanelBody>
              <p className="m-0 text-sm">
                <b>Speed dials</b> are 1 to 3 digits that you set on the phone’s page, such as <Key>1</Key> for Mum.
              </p>
              <p className="m-0 text-sm">
                <b>Full numbers</b> are the 4 to 7 digits shown beside each phone and contact.
              </p>
              <p className="m-0 rounded-md border-l-4 border-destructive bg-destructive-soft px-3 py-2 text-sm text-destructive-strong">
                <b>ChalkPhone can’t call emergency services.</b> It only connects to phones and apps on your ChalkPhone. Dialling
                111, 000, 112, 911 or 999 plays a warning tone instead.
              </p>
            </PanelBody>
          </Panel>
        </section>

        <section id="missed" className="scroll-mt-16">
          <Panel title="Missed calls" footer="Calls the phone isn’t allowed to take never count, so a stranger can’t set the light.">
            <PanelBody>
              <p className="m-0">
                When someone who may call the phone rings and nobody answers, the light shows a missed call: <b>green with a short
                dark blink</b> about every 2 seconds. A call missed while the phone was off or out of Wi‑Fi shows once it reconnects.
              </p>
              <p className="m-0">
                <b>To call them back,</b> hold the phone button, or <Key>✱</Key>, for 1 second. While a missed call shows, this calls
                the person who rang instead of the last number dialled. A short press still calls the hotline.
              </p>
              <p className="m-0">
                The missed call clears when the phone calls them back, answered or not, when the phone and that person next talk, or
                after 7 days. Only the latest missed call is kept.
              </p>
            </PanelBody>
          </Panel>
        </section>

        <section id="light" className="scroll-mt-16">
          <Panel title="What the light means" footer="Calls take over the light: it flashes twice a second while ringing or calling out, then stays blue during the call.">
            <ul className="m-0 list-none p-0">
              {LIGHTS.map((l) => (
                <li key={l.colour} className="grid gap-1 border-b border-border px-3.5 py-2.5 text-sm last:border-b-0 sm:grid-cols-[13rem_minmax(0,1fr)]">
                  <span className="flex items-center gap-2.5 font-semibold">
                    <span
                      aria-hidden="true"
                      className={cn(
                        'size-3.5 shrink-0 rounded-full border border-black/15',
                        l.blink === 'fast' && 'motion-safe:animate-[blink_0.5s_steps(1)_infinite]',
                        l.blink === 'slow' && 'motion-safe:animate-[blink_2s_steps(1)_infinite]',
                        l.blink === 'gap' && 'motion-safe:animate-[gap_2s_steps(1)_infinite]',
                      )}
                      style={{ background: l.swatch }}
                    />
                    {l.colour}
                  </span>
                  <span className="text-secondary-foreground">{l.means}</span>
                </li>
              ))}
            </ul>
          </Panel>
        </section>

        <section id="update" className="scroll-mt-16">
          <Panel title="Updating the phone" footer="You need Chrome or Edge on a computer, and a USB‑C cable that carries data.">
            <PanelBody>
              <p className="m-0">
                The phone’s page in ChalkPhone shows its firmware, and says when an update is available. Update it from the same
                page you set it up on.
              </p>
              <Steps
                steps={[
                  ['Plug it into the computer', <>Use the <b>right‑hand port</b>.</>],
                  ['Set up over USB', <>On the phone’s page choose <b>Set up over USB</b>, then <b>Connect</b> and pick the phone.</>],
                  ['Update', <>The page shows the phone’s firmware next to the server’s. If they differ, choose <b>Update firmware</b>. The phone keeps its number, Wi‑Fi and settings.</>],
                  ['Wait', <>Keep the phone plugged in and the page open until it’s done, about a minute. The phone restarts and the light turns green.</>],
                ]}
              />
              <p className="m-0 text-sm text-secondary-foreground">
                A new board, or a phone that won’t start, needs <b>Install firmware</b> instead, on the same page before you
                connect. It keeps any settings the phone had.
              </p>
            </PanelBody>
          </Panel>
        </section>

        <section id="families" className="scroll-mt-16">
          <Panel title="Calling another family" footer="Each family can change its own side later, on the phone’s allow‑list.">
            <PanelBody>
              <p className="m-0">Your child’s phone can call a friend’s ChalkPhone in another family, once both families agree.</p>
              <Steps
                steps={[
                  ['Make a link', <>On your phone’s page, open <b>Share with another family</b>. Choose whether they can call it, it can call them, or both. You can suggest a name for it.</>],
                  ['Send it', <>Send the link to the other family’s parent yourself, for example by message. It works once, for 7 days.</>],
                  ['They accept', <>They open it, sign in to their ChalkPhone and choose which of their phones or contacts to link it with.</>],
                ]}
              />
              <p className="m-0 text-sm text-secondary-foreground">
                They see only that one number and what you allowed. A grown‑up’s mobile can be shared the same way, from its contact
                page. To stop it, open <b>Links</b>: removing a link stops calls both ways and clears any hotline or speed dial to
                it. Either family can remove it.
              </p>
            </PanelBody>
          </Panel>
        </section>

        <section id="app" className="scroll-mt-16">
          <Panel title="The grown-up’s app" footer="On iPhones, calls may only ring while Linphone is open.">
            <PanelBody>
              <p className="m-0">
                A grown‑up’s mobile becomes a contact the phone can call. It uses two free apps: <b>WireGuard</b> connects it safely
                to your ChalkPhone, and <b>Linphone</b> makes the calls.
              </p>
              <Steps
                steps={[
                  ['Add a contact', <>In ChalkPhone, open <b>Contacts</b> and add one for that person.</>],
                  ['Tunnel', <>Install WireGuard. On the mobile, tap <b>Download on this phone</b> and open the file with WireGuard, or scan the code from a computer. Turn the tunnel on.</>],
                  ['Linphone', <>Install Linphone, then tap its setup link or scan its code. The link works once, for 15 minutes.</>],
                ]}
              />
            </PanelBody>
          </Panel>
        </section>

        <section id="trouble" className="scroll-mt-16">
          <Panel title="If something’s wrong">
            <Faq q="The setup page can’t find the phone">
              <p className="m-0">
                Check the cable is in the <b>right‑hand</b> port, not the handset’s. Try another cable: some only charge. Use Chrome
                or Edge on a computer; phones and tablets can’t do USB setup.
              </p>
            </Faq>
            <Faq q="My Wi‑Fi network isn’t in the list">
              <p className="m-0">
                Choose <b>Look again</b>. The phone only sees 2.4 GHz networks, so a 5 GHz‑only network won’t show. You can also type
                the network’s name.
              </p>
            </Faq>
            <Faq q="The light stays red or amber">
              <p className="m-0">
                <b>Red that stays:</b> the phone can’t join your Wi‑Fi. Check the network name and password, that the phone is in
                range, and that the network isn’t 5 GHz only.
              </p>
              <p className="m-0">
                <b>Amber that doesn’t turn green within a minute or two:</b> the phone is on Wi‑Fi but can’t reach ChalkPhone,
                usually because the internet or the ChalkPhone server is down. It keeps trying, and connects within about 2 minutes
                once things are back.
              </p>
            </Faq>
            <Faq q="The app says “Connected” but the phone is unplugged">
              <p className="m-0">The status updates every few seconds, but a phone that has just lost power can still show “Connected” for up to 5 minutes.</p>
            </Faq>
            <Faq q="Nobody hears it ring">
              <p className="m-0">The phone rings in the handset’s earpiece, so it can’t be heard across a room. A louder ringer is planned.</p>
            </Faq>
            <Faq q="A call didn’t go through">
              <p className="m-0">
                A busy or refusal tone means the number isn’t one this phone may call, or the other phone or app isn’t connected.
                Check who it may call on the phone’s page.
              </p>
            </Faq>
            <Faq q="An update stopped part way">
              <p className="m-0">
                Nothing is lost. Choose <b>Install firmware</b> on the setup page and let it finish. If the page can’t reach the
                phone, unplug it, hold the small <b>BOOT</b> button on its board while plugging it back in, then try again. A shorter
                cable can help too.
              </p>
            </Faq>
            <Faq q="A share link says it expired or was already used">
              <p className="m-0">Each link works once, for 7 days. Ask the other family to make a new one.</p>
            </Faq>
            <Faq q="The phone is lost or stolen">
              <p className="m-0">
                On its page, under <b>Lost or stolen?</b>, choose <b>Turn phone off</b>. It stops calling and being called at once.
                Its settings stay, so turning it back on needs no setup.
              </p>
            </Faq>
            <Faq q="Nothing happens when the handset is lifted">
              <p className="m-0">ChalkPhone has no hook switch. Type a number and press the phone button, or press it to answer.</p>
            </Faq>
          </Panel>
        </section>
      </main>
    </div>
  )
}
