import { useMutation } from '@tanstack/react-query'
import { useState } from 'react'
import { Button } from '@/components/ui/button'
import { Notice } from '@/components/ui/misc'
import { Panel, PanelBody } from '@/components/ui/panel'
import { api, errorText } from '@/lib/api'
import type { Kind } from '@/lib/words'

const WORDS = {
  contact: {
    title: 'Login for another app',
    intro: 'For a SIP app other than Linphone: a username and password to type in by hand.',
    open: 'Show app login',
    confirm: 'Make a new login? If the app is already set up, it will stop working until you enter the new one.',
    shown: 'Shown once. Type these into the SIP app now; they aren’t kept here.',
    footer: 'Each new login replaces the last one: the app’s old password stops working.',
  },
  phone: {
    title: 'SIP login (compiled-in phones)',
    intro:
      'Only for a phone built with its login compiled in. To set up a phone, use “Set up over USB” instead.',
    open: 'Show SIP login',
    confirm:
      'Make a new login? The phone stops connecting until it has the new password, which for now means rebuilding its firmware.',
    shown: 'Shown once. Put these in the phone’s secrets.h now; they aren’t kept here.',
    footer: 'Each new login replaces the last one: the phone’s old password stops working.',
  },
} satisfies Record<Kind, Record<string, string>>

/**
 * An account's SIP login, issued fresh and shown once. Contacts type it into a phone app until provisioning
 * links and QR codes arrive (management-api §3). Phones use it only until device setup over USB serial
 * (device-setup.md) sends it to the phone instead; then the phone page drops this panel.
 */
// Verifies: DS-MGT-003 (web-app) [FR-MGT-004] (a SIP login, issued fresh and shown once)
export function LoginPanel({ kind, number }: { kind: Kind; number: string }) {
  const w = WORDS[kind]
  const [confirming, setConfirming] = useState(false)
  const issue = useMutation({ mutationFn: () => api.issueCredentials(number), onSettled: () => setConfirming(false) })
  const c = issue.data

  return (
    <Panel title={w.title} footer={w.footer}>
      <PanelBody>
        {c ? (
          <>
            <Notice tone="info">{w.shown}</Notice>
            <dl className="m-0 grid grid-cols-[auto_1fr] gap-x-4 gap-y-2 text-sm">
              <dt className="font-semibold text-secondary-foreground">Username</dt>
              <dd className="m-0 font-mono">{c.username}</dd>
              <dt className="font-semibold text-secondary-foreground">Password</dt>
              <dd className="m-0 font-mono break-all select-all">{c.password}</dd>
              <dt className="font-semibold text-secondary-foreground">Realm</dt>
              <dd className="m-0 font-mono">{c.realm}</dd>
            </dl>
            <Button variant="outline" onClick={() => issue.reset()}>Done</Button>
          </>
        ) : confirming ? (
          <>
            <p className="m-0 text-sm">{w.confirm}</p>
            <div className="flex flex-wrap gap-2.5">
              <Button onClick={() => issue.mutate()} disabled={issue.isPending}>Make new login</Button>
              <Button variant="outline" onClick={() => setConfirming(false)}>Cancel</Button>
            </div>
          </>
        ) : (
          <>
            <p className="m-0 text-sm text-secondary-foreground">{w.intro}</p>
            <Button variant="outline" onClick={() => setConfirming(true)}>{w.open}</Button>
          </>
        )}
        {issue.isError && <Notice>{errorText(issue.error)}</Notice>}
      </PanelBody>
    </Panel>
  )
}
