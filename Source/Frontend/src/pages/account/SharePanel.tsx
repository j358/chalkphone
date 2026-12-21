import { useMutation } from '@tanstack/react-query'
import { useState } from 'react'
import { Button } from '@/components/ui/button'
import { CheckRow } from '@/components/ui/check'
import { Notice } from '@/components/ui/misc'
import { Panel, PanelBody } from '@/components/ui/panel'
import { api, errorText } from '@/lib/api'
import { when } from '@/lib/dates'
import { Input, Label } from '@/components/ui/input'
import { MAX_NAME, useNames } from '@/lib/names'
import { words, type Kind } from '@/lib/words'

/** The link a parent sends. The suggested name rides in its `#fragment`, which never reaches the server (FR-MGT-016). */
export function shareUrl(code: string, name: string) {
  const n = name.trim()
  return `${location.origin}/share/${code}${n ? `#n=${encodeURIComponent(n)}` : ''}`
}

// Verifies: DS-MGT-003 (web-app) [FR-MGT-013] (offer this account and its directions; link shown once)
export function SharePanel({ kind, number }: { kind: Kind; number: string }) {
  const { label } = useNames()
  const me = label(number)
  // Starts empty, not as this family's own name: that stays private unless the parent types it here.
  const [suggested, setSuggested] = useState('')
  const [side, setSide] = useState({ can_call: true, can_receive: true })
  const [copied, setCopied] = useState(false)
  const make = useMutation({ mutationFn: () => api.makeShareLink(number, side), onMutate: () => setCopied(false) })
  const made = make.data
  const url = made ? shareUrl(made.code, suggested) : ''

  async function copy(url: string) {
    try {
      await navigator.clipboard.writeText(url)
      setCopied(true)
    } catch {
      // No clipboard (not HTTPS, or refused): the link is selectable, so the parent can copy it by hand.
    }
  }

  return (
    <Panel
      title="Share with another family"
      footer="The link shows only this number and what you allow here. Either family can remove the link later, under Links."
    >
      <PanelBody>
        {made ? (
          <>
            <Notice tone="info">
              Send this to the other family’s parent yourself, for example by message. It works once, until{' '}
              <b className="text-foreground">{when(made.expires_at)}</b>.
            </Notice>
            <div className="flex overflow-hidden rounded-md border-[1.5px] border-input">
              <code className="min-w-0 flex-1 bg-strip px-3 py-2.5 font-mono text-sm break-all select-all">
                {url}
              </code>
              <button
                type="button"
                className="min-w-21 border-l-[1.5px] border-input bg-card text-sm font-semibold"
                onClick={() => copy(url)}
              >
                {copied ? 'Copied' : 'Copy'}
              </button>
            </div>
            <Button variant="outline" onClick={() => make.reset()}>Done</Button>
          </>
        ) : (
          <>
            <p className="m-0 text-sm text-secondary-foreground">
              Make a link another family can open to link one of their phones or contacts with this {words[kind].one}.
            </p>
            <div className="flex flex-col">
              <CheckRow checked={side.can_receive} onChange={(on) => setSide((s) => ({ ...s, can_receive: on }))}>
                They can call {me}
              </CheckRow>
              <CheckRow checked={side.can_call} onChange={(on) => setSide((s) => ({ ...s, can_call: on }))}>
                {me} can call them
              </CheckRow>
            </div>
            <div className="flex flex-col gap-1.5">
              <Label htmlFor={`suggest-${number}`}>Suggested name (optional)</Label>
              <Input
                id={`suggest-${number}`}
                value={suggested}
                maxLength={MAX_NAME}
                autoComplete="off"
                onChange={(e) => setSuggested(e.target.value)}
                aria-describedby={`suggest-${number}-hint`}
              />
              <span id={`suggest-${number}-hint`} className="text-[13px] text-muted-foreground">
                What they’ll see this number as, if they keep it. It goes only in the link, not to the server.
              </span>
            </div>
            <Button
              variant="outline"
              className="self-start"
              disabled={make.isPending || (!side.can_call && !side.can_receive)}
              onClick={() => make.mutate()}
            >
              Make share link
            </Button>
          </>
        )}
        {make.isError && <Notice>{errorText(make.error)}</Notice>}
      </PanelBody>
    </Panel>
  )
}
