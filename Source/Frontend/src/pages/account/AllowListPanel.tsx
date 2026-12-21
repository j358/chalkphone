import { useMutation, useQueryClient, type UseQueryResult } from '@tanstack/react-query'
import { useState } from 'react'
import { Notice, Spinner } from '@/components/ui/misc'
import { Panel } from '@/components/ui/panel'
import { checked, rowOf, writesFor, type Direction } from '@/lib/allowList'
import { api, errorText, type Grant } from '@/lib/api'
import { cn } from '@/lib/utils'
import { Who } from '@/components/Who'
import { useNames } from '@/lib/names'
import { words, type Kind } from '@/lib/words'

// Verifies: DS-MGT-003 (web-app) [FR-MGT-007] (allow-list grid: both sides in the household, own side across a link)
export function AllowListPanel({ me, kind, grants }: { me: string; kind: Kind; grants: UseQueryResult<Grant[]> }) {
  const qc = useQueryClient()
  const { label } = useNames()
  // A clicked box keeps its new state until the refreshed list arrives; on failure it falls back.
  const [pending, setPending] = useState<Record<string, boolean>>({})
  const set = useMutation({
    mutationFn: async (v: { g: Grant; d: Direction; on: boolean }) => {
      for (const w of writesFor(me, v.g, v.d, v.on)) await api.setGrant(w.owner, w.other, w.side)
    },
    // Both accounts' lists change; so may what the hotline and speed-dial pickers offer.
    onSettled: async (_r, _e, v) => {
      await qc.invalidateQueries({ queryKey: ['grants'] })
      setPending(({ [`${v.g.other}:${v.d}`]: _, ...rest }) => rest)
    },
  })
  function toggle(g: Grant, d: Direction, on: boolean) {
    setPending((p) => ({ ...p, [`${g.other}:${d}`]: on }))
    set.mutate({ g, d, on })
  }
  const meLabel = label(me)
  // Column heads say "this phone", not its name: a 40-character name doesn't fit a checkbox column.
  const thisOne = `this ${words[kind].one}`

  return (
    <Panel title="Allow-list" footer="A call connects only when both sides allow it.">
      {grants.isPending && <Spinner />}
      {grants.isError && <Notice className="m-3.5">{errorText(grants.error)}</Notice>}
      {grants.data?.length === 0 && (
        <p className="m-0 px-3.5 py-4 text-secondary-foreground">Add another phone or contact to choose who can call whom.</p>
      )}
      {grants.data && grants.data.length > 0 && (
        <table className="w-full border-collapse">
          <thead>
            <tr className="border-b border-border text-xs text-muted-foreground">
              <th scope="col" className="px-3.5 py-2 text-left font-semibold">Who</th>
              <th scope="col" className="w-20 border-l border-hairline px-1 py-2 font-semibold">This {words[kind].one} calls</th>
              <th scope="col" className="w-20 border-l border-hairline px-1 py-2 font-semibold">Calls {thisOne}</th>
            </tr>
          </thead>
          <tbody>
            {grants.data.map((g) => {
              const r = rowOf(g)
              const who = label(g.other)
              return (
                <tr key={g.other} className={cn('border-b border-hairline last:border-b-0', r.linked && 'bg-slate-50')}>
                  <th scope="row" className="px-3.5 py-2 text-left font-normal">
                    <span className="flex items-baseline justify-between gap-2">
                      <Who number={g.other} full />
                      <span className="text-xs text-muted-foreground">{g.other_kind === 'phone' ? 'Phone' : 'Contact'}</span>
                    </span>
                    {r.linked && (
                      <span className="block text-xs text-muted-foreground">
                        Linked family
                        {(r.theyBlockOut || r.theyBlockIn) &&
                          ` · their side blocks ${r.theyBlockOut && r.theyBlockIn ? 'both ways' : r.theyBlockOut ? `calls from ${meLabel}` : `calls to ${meLabel}`}`}
                      </span>
                    )}
                  </th>
                  {(['out', 'in'] as const).map((d) => (
                    <td key={d} className="border-l border-hairline p-0 text-center">
                      <label className="flex min-h-13 cursor-pointer items-center justify-center">
                        <input
                          type="checkbox"
                          className="size-5"
                          checked={pending[`${g.other}:${d}`] ?? checked(r, d)}
                          disabled={`${g.other}:${d}` in pending}
                          aria-label={d === 'out' ? `${meLabel} can call ${who}` : `${who} can call ${meLabel}`}
                          onChange={(e) => toggle(g, d, e.target.checked)}
                        />
                      </label>
                    </td>
                  ))}
                </tr>
              )
            })}
          </tbody>
        </table>
      )}
      {set.isError && <Notice className="m-3.5">{errorText(set.error)}</Notice>}
    </Panel>
  )
}
