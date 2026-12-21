import { useMutation, useQueryClient } from '@tanstack/react-query'
import { useState } from 'react'
import { useNavigate } from 'react-router'
import { Button } from '@/components/ui/button'
import { Notice } from '@/components/ui/misc'
import { Panel, PanelBody } from '@/components/ui/panel'
import { api, errorText } from '@/lib/api'
import { useNames } from '@/lib/names'
import { words, type Kind } from '@/lib/words'

export function RemovePanel({ kind, number }: { kind: Kind; number: string }) {
  const w = words[kind]
  const { label } = useNames()
  const qc = useQueryClient()
  const navigate = useNavigate()
  const [confirming, setConfirming] = useState(false)
  const remove = useMutation({
    mutationFn: () => api.removeAccount(number),
    onSuccess: () => {
      qc.removeQueries({ queryKey: ['grants', number] })
      void qc.invalidateQueries()
      void navigate(w.path, { replace: true })
    },
  })

  return (
    <Panel title="Danger zone" tone="danger">
      <PanelBody>
        <p className="m-0 text-sm text-secondary-foreground">
          Removing this {w.one} stops it working at once. Its number is never given to anyone else.
        </p>
        {confirming ? (
          <div className="flex flex-wrap gap-2.5">
            <Button variant="destructive" onClick={() => remove.mutate()} disabled={remove.isPending}>
              Yes, remove {label(number)}
            </Button>
            <Button variant="outline" onClick={() => setConfirming(false)}>Cancel</Button>
          </div>
        ) : (
          <Button variant="destructive" className="self-start" onClick={() => setConfirming(true)}>
            Remove {w.one}
          </Button>
        )}
        {remove.isError && <Notice>{errorText(remove.error)}</Notice>}
      </PanelBody>
    </Panel>
  )
}
