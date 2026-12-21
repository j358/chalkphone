import { useMutation, useQueryClient, type UseQueryResult } from '@tanstack/react-query'
import { Label, Select } from '@/components/ui/input'
import { Notice, Spinner } from '@/components/ui/misc'
import { Panel, PanelBody } from '@/components/ui/panel'
import { reachable } from '@/lib/allowList'
import { api, errorText, type Account, type Grant } from '@/lib/api'
import { useNames } from '@/lib/names'

// Verifies: DS-MGT-003 (web-app) [FR-MGT-009] (hotline picker; flags a hotline that can no longer connect)
export function HotlinePanel({ account, grants }: { account: Account; grants: UseQueryResult<Grant[]> }) {
  const qc = useQueryClient()
  const { label } = useNames()
  const set = useMutation({
    mutationFn: (hotline: string | null) => api.setHotline(account.number, hotline),
    onSettled: () => qc.invalidateQueries({ queryKey: ['accounts', 'phone'] }),
  })
  const options = grants.data ? reachable(grants.data) : []
  const stale = account.hotline !== null && grants.isSuccess && !options.includes(account.hotline)

  return (
    <Panel title="Hotline">
      <PanelBody>
        {grants.isPending ? (
          <Spinner />
        ) : (
          <>
            <Label htmlFor="hotline" className="font-normal text-secondary-foreground">
              One press with nothing typed calls
            </Label>
            <Select
              id="hotline"
              value={account.hotline ?? ''}
              disabled={set.isPending}
              onChange={(e) => set.mutate(e.target.value || null)}
            >
              <option value="">Nobody (busy tone)</option>
              {stale && <option value={account.hotline!}>{label(account.hotline!)} (can’t connect now)</option>}
              {options.map((n) => (
                <option key={n} value={n}>
                  {label(n)}
                </option>
              ))}
            </Select>
            {stale && (
              <Notice tone="info">
                The hotline can’t connect: the allow-list no longer lets this phone call {label(account.hotline!)}.
              </Notice>
            )}
            {options.length === 0 && !stale && (
              <p className="m-0 text-[13px] text-muted-foreground">Allow this phone to call someone first.</p>
            )}
            {set.isError && <Notice>{errorText(set.error)}</Notice>}
          </>
        )}
      </PanelBody>
    </Panel>
  )
}
