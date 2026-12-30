import { useQuery } from '@tanstack/react-query'
import { Link, useParams } from 'react-router'
import { PageTitle } from '@/components/AppShell'
import { Notice, NumberTag, PhoneStatus, Spinner } from '@/components/ui/misc'
import { api, errorText } from '@/lib/api'
import { NameEditor } from '@/components/NameEditor'
import { useNames } from '@/lib/names'
import { words, type Kind } from '@/lib/words'
import { NotFound } from './NotFound'
import { AllowListPanel } from './account/AllowListPanel'
import { HotlinePanel } from './account/HotlinePanel'
import { AppSetupPanel } from './account/AppSetupPanel'
import { LoginPanel } from './account/LoginPanel'
import { SetupPanel } from './account/SetupPanel'
import { SharePanel } from './account/SharePanel'
import { RemovePanel } from './account/RemovePanel'
import { TurnOffPanel } from './account/TurnOffPanel'
import { SpeedDialsPanel } from './account/SpeedDialsPanel'

/** A phone's or contact's page (web-app.md §1: Phone detail, Contacts). */
export function AccountPage({ kind }: { kind: Kind }) {
  const { number = '' } = useParams()
  const w = words[kind]
  const { name } = useNames()
  // There is no single-account call; the list is small and usually cached already.
  const list = useQuery({
    queryKey: ['accounts', kind],
    queryFn: () => api.accounts(kind),
    refetchInterval: kind === 'phone' ? 5000 : false,
  })
  const grants = useQuery({ queryKey: ['grants', number], queryFn: () => api.grants(number) })

  if (list.isPending) return <Spinner />
  if (list.isError) return <Notice>{errorText(list.error)}</Notice>
  const account = list.data.find((a) => a.number === number)
  if (!account) return <NotFound />

  return (
    <>
      <Link to={w.path} className="mb-2 inline-flex min-h-11 items-center gap-1 font-medium no-underline">
        <svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round" aria-hidden="true">
          <path d="M15 18l-6-6 6-6" />
        </svg>
        {w.many}
      </Link>
      {/* Named: the name is the title. Unnamed: the kind is. The number sits in its box either way. */}
      <PageTitle
        eyebrow={name(number) ? w.One : undefined}
        title={<span className="break-words">{name(number) ?? w.One}</span>}
        aside={<NumberTag number={number} boxed className="text-2xl" />}
      />
      {kind === 'phone' && (
        <div className="-mt-3 mb-2">
          <PhoneStatus registered={account.registered} enabled={account.enabled} />
        </div>
      )}
      <NameEditor number={number} className="-mt-3 mb-4" />
      <div className="grid gap-5 md:grid-cols-2 md:items-start">
        <div className="flex flex-col gap-5">
          {kind === 'phone' && <SetupPanel number={number} certNotAfter={account.cert_not_after} firmware={account.firmware} />}
          {kind === 'phone' && <HotlinePanel account={account} grants={grants} />}
          {kind === 'phone' && <SpeedDialsPanel phone={number} grants={grants} />}
          {kind === 'contact' && <AppSetupPanel number={number} />}
        </div>
        <div className="flex flex-col gap-5">
          <AllowListPanel me={number} kind={kind} grants={grants} />
          <SharePanel kind={kind} number={number} />
          {/* Interim: until phone setup over USB serial (DS-PHN-005) sends the login to the phone. */}
          {kind === 'phone' && <LoginPanel kind="phone" number={number} />}
          {kind === 'contact' && <LoginPanel kind="contact" number={number} />}
          <TurnOffPanel kind={kind} number={number} enabled={account.enabled} />
          <RemovePanel kind={kind} number={number} />
        </div>
      </div>
    </>
  )
}
