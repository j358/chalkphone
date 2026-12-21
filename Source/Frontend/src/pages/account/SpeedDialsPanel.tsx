import { useMutation, useQuery, useQueryClient, type UseQueryResult } from '@tanstack/react-query'
import { useState, type FormEvent } from 'react'
import { Button } from '@/components/ui/button'
import { Input, Label, Select } from '@/components/ui/input'
import { Notice, NumberTag, Spinner } from '@/components/ui/misc'
import { Panel } from '@/components/ui/panel'
import { reachable } from '@/lib/allowList'
import { api, errorText, type Grant } from '@/lib/api'
import { Who } from '@/components/Who'
import { useNames } from '@/lib/names'

const MAX_SPEED_DIALS = 20 // FR-MGT-010; the server enforces it

// Verifies: DS-MGT-003 (web-app) [FR-MGT-010] (1-3 digit speed dials to reachable parties)
export function SpeedDialsPanel({ phone, grants }: { phone: string; grants: UseQueryResult<Grant[]> }) {
  const { label } = useNames()
  const qc = useQueryClient()
  const list = useQuery({ queryKey: ['speed-dials', phone], queryFn: () => api.speedDials(phone) })
  const invalidate = () => qc.invalidateQueries({ queryKey: ['speed-dials', phone] })
  const add = useMutation({
    mutationFn: (v: { code: string; target: string }) => api.setSpeedDial(phone, v.code, v.target),
    onSuccess: invalidate,
  })
  const clear = useMutation({ mutationFn: (code: string) => api.clearSpeedDial(phone, code), onSettled: invalidate })
  const [formError, setFormError] = useState<string | null>(null)
  const options = grants.data ? reachable(grants.data) : []
  const reach = new Set(options)

  function submit(e: FormEvent<HTMLFormElement>) {
    e.preventDefault()
    const form = e.currentTarget
    const f = new FormData(form)
    const code = String(f.get('code')).trim()
    const target = String(f.get('target'))
    if (!/^[0-9]{1,3}$/.test(code)) return setFormError('A speed dial is 1 to 3 digits.')
    if (list.data?.some((d) => d.code === code)) return setFormError(`${code} is already used. Remove it first.`)
    setFormError(null)
    add.mutate({ code, target }, { onSuccess: () => form.reset() })
  }

  const n = list.data?.length ?? 0
  return (
    <Panel title="Speed dials" count={list.data ? `${n} of ${MAX_SPEED_DIALS}` : undefined}>
      {list.isPending && <Spinner />}
      {list.isError && <Notice className="m-3.5">{errorText(list.error)}</Notice>}
      {list.data && n > 0 && (
        <table className="w-full border-collapse">
          <thead>
            <tr className="border-b border-border text-left text-xs font-semibold text-muted-foreground">
              <th scope="col" className="w-16 px-3.5 py-2 font-semibold">Code</th>
              <th scope="col" className="px-3.5 py-2 font-semibold">Calls</th>
              <th scope="col" className="px-1.5 py-2"><span className="sr-only">Actions</span></th>
            </tr>
          </thead>
          <tbody>
            {list.data.map((d) => (
              <tr key={d.code} className="border-b border-hairline last:border-b-0">
                <td className="px-3.5 py-1.5"><NumberTag number={d.code} className="text-primary" /></td>
                <td className="px-3.5 py-1.5">
                  <Who number={d.target} full />
                  {grants.isSuccess && !reach.has(d.target) && (
                    <span className="ml-2 text-[13px] text-warn">can’t connect now</span>
                  )}
                </td>
                <td className="px-1.5 py-1 text-right">
                  <Button
                    variant="ghost"
                    size="sm"
                    aria-label={`Remove speed dial ${d.code}`}
                    disabled={clear.isPending}
                    onClick={() => clear.mutate(d.code)}
                  >
                    Remove
                  </Button>
                </td>
              </tr>
            ))}
          </tbody>
        </table>
      )}
      {list.data && n < MAX_SPEED_DIALS && (
        <form onSubmit={submit} className="flex flex-wrap items-end gap-2.5 border-t border-border bg-strip p-3.5">
          <div className="flex w-24 flex-col gap-1.5">
            <Label htmlFor="sd-code">Code</Label>
            <Input id="sd-code" name="code" inputMode="numeric" maxLength={3} className="font-mono" required />
          </div>
          <div className="flex min-w-36 flex-1 flex-col gap-1.5">
            <Label htmlFor="sd-target">Calls</Label>
            <Select id="sd-target" name="target" required disabled={options.length === 0}>
              {options.map((o) => (
                <option key={o} value={o}>{label(o)}</option>
              ))}
            </Select>
          </div>
          <Button type="submit" size="touch" disabled={add.isPending || options.length === 0}>
            Add
          </Button>
          {(formError || add.isError) && (
            <Notice className="basis-full">{formError ?? errorText(add.error)}</Notice>
          )}
          {clear.isError && <Notice className="basis-full">{errorText(clear.error)}</Notice>}
          {options.length === 0 && grants.isSuccess && (
            <p className="m-0 basis-full text-[13px] text-muted-foreground">Allow this phone to call someone first.</p>
          )}
        </form>
      )}
    </Panel>
  )
}
