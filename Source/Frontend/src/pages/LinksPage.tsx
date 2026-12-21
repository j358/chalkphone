import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query'
import { useState } from 'react'
import { Link as RouterLink } from 'react-router'
import { PageTitle } from '@/components/AppShell'
import { Button } from '@/components/ui/button'
import { Badge, Notice, Spinner } from '@/components/ui/misc'
import { Panel } from '@/components/ui/panel'
import { api, errorText, type Link } from '@/lib/api'
import { NameEditor } from '@/components/NameEditor'
import { Who } from '@/components/Who'
import { useNames } from '@/lib/names'
import { words } from '@/lib/words'

function calls(l: Link, label: (n: string) => string) {
  const [me, them] = [label(l.mine), label(l.theirs)]
  if (l.i_call && l.they_call) return { tone: 'ok' as const, text: 'Calls both ways' }
  if (l.i_call) return { tone: 'neutral' as const, text: `Only ${me} calls ${them}` }
  if (l.they_call) return { tone: 'neutral' as const, text: `Only ${them} calls ${me}` }
  return { tone: 'warn' as const, text: 'No calls allowed yet' }
}

/** Accounts linked with other families, from this household's side (web-app.md §1: Links). */
// Verifies: DS-MGT-003 (web-app) [FR-MGT-017, FR-MGT-019] (list links by my name or their number; rename; remove)
export function LinksPage() {
  const qc = useQueryClient()
  const { label } = useNames()
  const list = useQuery({ queryKey: ['links'], queryFn: api.links })
  const [confirming, setConfirming] = useState<number | null>(null)
  const remove = useMutation({
    mutationFn: (id: number) => api.removeLink(id),
    onSuccess: () => void qc.invalidateQueries(),
    onSettled: () => setConfirming(null),
  })

  return (
    <>
      <PageTitle title="Links" />
      <Panel
        title="Linked with other families"
        count={list.data?.length}
        footer="Removing a link stops calls both ways and clears any hotline or speed dial to it. Either family can remove it."
      >
        {list.isPending && <Spinner />}
        {list.isError && <Notice className="m-3.5">{errorText(list.error)}</Notice>}
        {remove.isError && <Notice className="m-3.5">{errorText(remove.error)}</Notice>}
        {list.data?.length === 0 && (
          <p className="m-0 px-3.5 py-4 text-secondary-foreground">
            No links yet. To link with another family, open one of your phones or contacts and make a share link.
          </p>
        )}
        {list.data && list.data.length > 0 && (
          <ul className="m-0 list-none p-0">
            {list.data.map((l) => {
              const c = calls(l, label)
              const w = words[l.mine_kind]
              return (
                <li key={l.id} className="flex flex-wrap items-center gap-x-4 gap-y-2 border-b border-hairline px-3.5 py-3 last:border-b-0">
                  <span className="flex flex-1 flex-col gap-1">
                    <span className="flex flex-wrap items-baseline gap-2">
                      <RouterLink to={`${w.path}/${l.mine}`} className="font-medium">
                        <Who number={l.mine} /> <span className="text-[13px] text-muted-foreground">({w.one})</span>
                      </RouterLink>
                      <span aria-hidden="true" className="text-muted-foreground">↔</span>
                      <span className="sr-only">linked with</span>
                      <Who number={l.theirs} full />
                    </span>
                    <NameEditor number={l.theirs} />
                    <span><Badge tone={c.tone}>{c.text}</Badge></span>
                  </span>
                  {confirming === l.id ? (
                    <span className="flex gap-2">
                      <Button variant="destructive" size="sm" disabled={remove.isPending} onClick={() => remove.mutate(l.id)}>
                        Yes, remove
                      </Button>
                      <Button variant="outline" size="sm" onClick={() => setConfirming(null)}>Cancel</Button>
                    </span>
                  ) : (
                    <Button variant="outline" size="sm" onClick={() => setConfirming(l.id)}>Remove</Button>
                  )}
                </li>
              )
            })}
          </ul>
        )}
      </Panel>
    </>
  )
}
