import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query'
import { useEffect, useState } from 'react'
import { Link, useNavigate, useParams } from 'react-router'
import { PageTitle } from '@/components/AppShell'
import { Who } from '@/components/Who'
import { Button } from '@/components/ui/button'
import { CheckRow } from '@/components/ui/check'
import { Input, Label, Select } from '@/components/ui/input'
import { Notice, NumberTag, Spinner } from '@/components/ui/misc'
import { Panel, PanelBody } from '@/components/ui/panel'
import { api, ApiError, errorText, type ShareLinkView } from '@/lib/api'
import { when } from '@/lib/dates'
import { MAX_NAME, useNames } from '@/lib/names'

/**
 * The suggested name from the link's `#n=` fragment. It's kept in this tab's sessionStorage, so it survives a
 * detour through sign-in, and removed from the address bar; it only ever leaves the browser in the accept
 * request (web-app.md §2, FR-MGT-016).
 */
function useSuggestedName(code: string) {
  const key = `share-name:${code}`
  const [name] = useState(() => {
    const fromHash = new URLSearchParams(location.hash.slice(1)).get('n')?.trim()
    try {
      if (fromHash) sessionStorage.setItem(key, fromHash)
      return fromHash || sessionStorage.getItem(key) || ''
    } catch {
      return fromHash || ''
    }
  })
  useEffect(() => {
    if (location.hash) history.replaceState(history.state, '', location.pathname + location.search)
  }, [])
  const forget = () => {
    try {
      sessionStorage.removeItem(key)
    } catch {
      // Nothing kept, nothing to forget.
    }
  }
  return { suggested: name, forget }
}

/** Opening a share link: see what it offers, pick one of my accounts and my side, accept (web-app.md §1). */
// Verifies: DS-MGT-003 (web-app) [FR-MGT-015, FR-MGT-016, FR-MGT-018] (accept with my account, side and name; reopen to reapply the name)
export function SharePage() {
  const { code = '' } = useParams()
  const { suggested, forget } = useSuggestedName(code)
  const offer = useQuery({ queryKey: ['share-link', code], queryFn: () => api.shareLink(code), retry: false })

  return (
    <>
      <PageTitle eyebrow="Share link" title="Link with another family" />
      {offer.isPending && <Spinner />}
      {offer.isError && <Gone error={offer.error} />}
      {offer.data?.accepted && (
        <Reopened number={offer.data.number} mine={offer.data.accepted.mine} suggested={suggested} forget={forget} />
      )}
      {offer.data && !offer.data.accepted && (
        <AcceptForm code={code} offer={offer.data} suggested={suggested} forget={forget} />
      )}
    </>
  )
}

function Gone({ error }: { error: Error }) {
  const text =
    error instanceof ApiError && error.status === 404
      ? 'This link has expired or has already been used. Ask the other family for a new one.'
      : errorText(error)
  return <Notice>{text}</Notice>
}

/** An accepted link, reopened: it can put back the suggested name (FR-MGT-018). */
function Reopened({ number, mine, suggested, forget }: { number: string; mine: string; suggested: string; forget: () => void }) {
  const qc = useQueryClient()
  const { name, locked } = useNames()
  const apply = useMutation({
    mutationFn: () => api.setName(number, suggested),
    onSuccess: () => {
      forget()
      void qc.invalidateQueries({ queryKey: ['names'] })
    },
  })
  const canApply = suggested !== '' && !locked && name(number) !== suggested
  return (
    <div className="flex flex-col gap-3">
      <Notice tone="ok">
        You linked <Who number={mine} /> with <Who number={number} full /> using this link.{' '}
        <Link to="/links">See your links</Link>.
      </Notice>
      {canApply && (
        <Button variant="outline" className="self-start" disabled={apply.isPending} onClick={() => apply.mutate()}>
          Call <NumberTag number={number} /> “{suggested}” again
        </Button>
      )}
      {apply.isError && <Notice>{errorText(apply.error)}</Notice>}
    </div>
  )
}

function AcceptForm({
  code,
  offer,
  suggested,
  forget,
}: {
  code: string
  offer: ShareLinkView
  suggested: string
  forget: () => void
}) {
  const qc = useQueryClient()
  const navigate = useNavigate()
  const { label, locked } = useNames()
  const phones = useQuery({ queryKey: ['accounts', 'phone'], queryFn: () => api.accounts('phone') })
  const contacts = useQuery({ queryKey: ['accounts', 'contact'], queryFn: () => api.accounts('contact') })
  const mine = [...(phones.data ?? []), ...(contacts.data ?? [])]
  const [picked, setPicked] = useState('')
  const [theirName, setTheirName] = useState(suggested)
  // My side starts as the mirror of theirs; a direction their side doesn't allow can't connect, so it stays off.
  const [side, setSide] = useState({ can_call: offer.can_receive, can_receive: offer.can_call })
  const account = picked || mine[0]?.number || ''
  const accept = useMutation({
    mutationFn: () => api.acceptShareLink(code, account, side, locked ? null : theirName.trim() || null),
    onSuccess: () => {
      forget()
      void qc.invalidateQueries()
      void navigate('/links')
    },
  })
  const them = theirName.trim() || offer.number
  const me = account ? label(account) : 'yours'

  if (phones.isPending || contacts.isPending) return <Spinner />
  if (phones.isError || contacts.isError) return <Notice>{errorText(phones.error ?? contacts.error)}</Notice>

  return (
    <div className="grid gap-5 md:grid-cols-2 md:items-start">
      <Panel title="Offered" footer={`This link works once, until ${when(offer.expires_at)}.`}>
        <PanelBody>
          <div className="flex items-center justify-between gap-3">
            <span className="text-secondary-foreground">Another family’s number</span>
            <NumberTag number={offer.number} boxed className="text-2xl" />
          </div>
          <ul className="m-0 flex list-none flex-col gap-1 p-0 text-sm">
            <li>{offer.can_call ? '✓' : '✗'} Their side lets {them} call you</li>
            <li>{offer.can_receive ? '✓' : '✗'} Their side takes calls to {them} from you</li>
          </ul>
          {!locked && (
            <div className="flex flex-col gap-1.5">
              <Label htmlFor="their-name">Your name for {offer.number}</Label>
              <Input
                id="their-name"
                value={theirName}
                maxLength={MAX_NAME}
                autoComplete="off"
                placeholder="Optional"
                onChange={(e) => setTheirName(e.target.value)}
                aria-describedby="their-name-hint"
              />
              <span id="their-name-hint" className="text-[13px] text-muted-foreground">
                {suggested ? 'Suggested by the other family. Keep it or change it. ' : ''}Only your family’s parents see it.
              </span>
            </div>
          )}
        </PanelBody>
      </Panel>

      <Panel title="Your side" footer="You can change your side later on the allow-list. Either family can remove the link.">
        <PanelBody>
          {mine.length === 0 ? (
            <Notice tone="info">
              Add a <Link to="/phones">phone</Link> or <Link to="/contacts">contact</Link> first, then open this link again.
            </Notice>
          ) : (
            <>
              <div className="flex flex-col gap-1.5">
                <Label htmlFor="mine">Link it with</Label>
                <Select id="mine" value={account} onChange={(e) => setPicked(e.target.value)}>
                  {mine.map((a) => (
                    <option key={a.number} value={a.number}>
                      {label(a.number) === a.number
                        ? `${a.kind === 'phone' ? 'Phone' : 'Contact'} ${a.number}`
                        : `${label(a.number)} (${a.number})`}
                    </option>
                  ))}
                </Select>
              </div>
              <div className="flex flex-col">
                <CheckRow
                  checked={side.can_receive}
                  disabled={!offer.can_call}
                  hint={offer.can_call ? undefined : 'Their side doesn’t allow this'}
                  onChange={(on) => setSide((s) => ({ ...s, can_receive: on }))}
                >
                  {them} can call {me}
                </CheckRow>
                <CheckRow
                  checked={side.can_call}
                  disabled={!offer.can_receive}
                  hint={offer.can_receive ? undefined : 'Their side doesn’t allow this'}
                  onChange={(on) => setSide((s) => ({ ...s, can_call: on }))}
                >
                  {me} can call {them}
                </CheckRow>
              </div>
              <Button className="self-start" disabled={accept.isPending || !account} onClick={() => accept.mutate()}>
                Link {me} with {them}
              </Button>
            </>
          )}
          {accept.isError && <Notice>{errorText(accept.error)}</Notice>}
        </PanelBody>
      </Panel>
    </div>
  )
}
