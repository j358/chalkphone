import { useMutation, useQueryClient } from '@tanstack/react-query'
import { Button } from '@/components/ui/button'
import { Notice } from '@/components/ui/misc'
import { Panel, PanelBody } from '@/components/ui/panel'
import { api, errorText } from '@/lib/api'
import { words, type Kind } from '@/lib/words'

/** Turn an account off and on again, for a lost or stolen device (tls-and-srtp.md §5). */
// Verifies: DS-SEC-002 (tls-front-door) [FR-SEC-004] (a parent turns a device off; on again needs no new setup)
export function TurnOffPanel({ kind, number, enabled }: { kind: Kind; number: string; enabled: boolean }) {
  const w = words[kind]
  const qc = useQueryClient()
  const set = useMutation({
    mutationFn: (on: boolean) => api.setEnabled(number, on),
    onSuccess: () => void qc.invalidateQueries({ queryKey: ['accounts'] }),
  })

  return (
    <Panel title={enabled ? 'Lost or stolen?' : 'Turned off'}>
      <PanelBody>
        <p className="m-0 text-sm text-secondary-foreground">
          {enabled
            ? `Turning this ${w.one} off stops it calling and being called at once, and the server stops accepting it. Its settings stay, so turning it back on needs no setup.`
            : `This ${w.one} can’t call or be called, and the server doesn’t accept it. Turn it back on when you have it again.`}
        </p>
        <Button
          variant={enabled ? 'outline' : 'primary'}
          className="self-start"
          onClick={() => set.mutate(!enabled)}
          disabled={set.isPending}
        >
          {enabled ? `Turn ${w.one} off` : `Turn ${w.one} on`}
        </Button>
        {set.isError && <Notice>{errorText(set.error)}</Notice>}
      </PanelBody>
    </Panel>
  )
}
