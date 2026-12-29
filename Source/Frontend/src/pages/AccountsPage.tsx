import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query'
import { Link, useNavigate } from 'react-router'
import { PageTitle } from '@/components/AppShell'
import { Button } from '@/components/ui/button'
import { Notice, NumberTag, PhoneStatus, Spinner } from '@/components/ui/misc'
import { Panel } from '@/components/ui/panel'
import { api, errorText } from '@/lib/api'
import { useNames } from '@/lib/names'
import { words, type Kind } from '@/lib/words'

const FOOTER: Record<Kind, string> = {
  phone: 'A new phone gets its own number. Set it up from a computer with Chrome or Edge and a USB cable.',
  contact: 'A contact is a grown-up’s phone app. Each gets its own number.',
}

// Verifies: DS-MGT-003 (web-app) [FR-MGT-003, FR-MGT-004, FR-MGT-012] (list and add phones and contacts, by number; phones' connection status)
export function AccountsPage({ kind }: { kind: Kind }) {
  const w = words[kind]
  const { name } = useNames()
  const qc = useQueryClient()
  const navigate = useNavigate()
  // Phones' connection status updates while the page is open.
  const list = useQuery({
    queryKey: ['accounts', kind],
    queryFn: () => api.accounts(kind),
    refetchInterval: kind === 'phone' ? 5000 : false,
  })
  const add = useMutation({
    mutationFn: () => api.addAccount(kind),
    onSuccess: (a) => {
      void qc.invalidateQueries({ queryKey: ['accounts', kind] })
      void navigate(`${w.path}/${a.number}`)
    },
  })

  return (
    <>
      <PageTitle title={w.many} />
      <Panel
        title={w.your}
        count={list.data?.length}
        footer={FOOTER[kind]}
        action={
          <Button size="sm" onClick={() => add.mutate()} disabled={add.isPending}>
            {add.isPending ? 'Adding…' : `Add ${w.one}`}
          </Button>
        }
      >
        {add.isError && <Notice className="m-3.5">{errorText(add.error)}</Notice>}
        {list.isPending && <Spinner />}
        {list.isError && <Notice className="m-3.5">{errorText(list.error)}</Notice>}
        {list.data?.length === 0 && (
          <p className="m-0 px-3.5 py-4 text-secondary-foreground">No {w.many.toLowerCase()} yet.</p>
        )}
        {list.data && list.data.length > 0 && (
          <ul className="m-0 list-none p-0">
            {list.data.map((a) => (
              <li key={a.number} className="border-b border-hairline last:border-b-0">
                <Link
                  to={`${w.path}/${a.number}`}
                  className="flex min-h-16 items-center gap-3 px-3.5 text-foreground no-underline hover:bg-strip hover:text-foreground"
                >
                  <span className="flex flex-1 flex-col">
                    <span className="font-semibold break-words">{name(a.number) ?? w.One}</span>
                    {kind === 'phone' ? (
                      <span className="mt-1">
                        <PhoneStatus registered={a.registered} enabled={a.enabled} />
                      </span>
                    ) : (
                      !a.enabled && <span className="text-[13px] text-muted-foreground">Turned off</span>
                    )}
                  </span>
                  <NumberTag number={a.number} boxed className="text-[17px]" />
                  <svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="#52525b" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round" aria-hidden="true">
                    <path d="M9 6l6 6-6 6" />
                  </svg>
                </Link>
              </li>
            ))}
          </ul>
        )}
      </Panel>
    </>
  )
}
