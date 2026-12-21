import { useMutation, useQueryClient } from '@tanstack/react-query'
import { useId, useState } from 'react'
import { Button } from '@/components/ui/button'
import { Input, Label } from '@/components/ui/input'
import { Notice } from '@/components/ui/misc'
import { api, errorText } from '@/lib/api'
import { MAX_NAME, useNames } from '@/lib/names'
import { cn } from '@/lib/utils'

/**
 * Name or rename an account this household can see: one of its own, or one linked to it. The name is seen
 * only by this household's parents (FR-MGT-019). Hidden while names are locked.
 */
// Verifies: DS-MGT-003 (web-app) [FR-MGT-003, FR-MGT-004, FR-MGT-019] (name own and linked accounts)
export function NameEditor({ number, className }: { number: string; className?: string }) {
  const qc = useQueryClient()
  const id = useId()
  const { locked, name } = useNames()
  const current = name(number)
  const [draft, setDraft] = useState<string | null>(null)
  const save = useMutation({
    mutationFn: (n: string | null) => (n ? api.setName(number, n) : api.clearName(number)),
    onSuccess: async () => {
      await qc.invalidateQueries({ queryKey: ['names'] })
      setDraft(null)
    },
  })
  if (locked) return null

  if (draft === null) {
    // -ml-3 pulls the ghost button's padding out, so its text lines up with the text above; the open form
    // has no padding and needs no pull.
    return (
      <Button variant="ghost" size="sm" className={cn('-ml-3 self-start text-primary', className)} onClick={() => setDraft(current ?? '')}>
        {current ? 'Rename' : 'Give it a name'}
      </Button>
    )
  }
  return (
    <form
      className={cn('flex max-w-md flex-col gap-2', className)}
      onSubmit={(e) => {
        e.preventDefault()
        save.mutate(draft.trim() || null)
      }}
    >
      <Label htmlFor={id}>Name</Label>
      <Input id={id} value={draft} maxLength={MAX_NAME} autoFocus autoComplete="off" onChange={(e) => setDraft(e.target.value)} aria-describedby={`${id}-hint`} />
      <span id={`${id}-hint`} className="text-[13px] text-muted-foreground">
        Only your family’s parents see it. Phones and other families never do.
      </span>
      <div className="flex flex-wrap gap-2">
        <Button type="submit" size="sm" disabled={save.isPending}>Save</Button>
        <Button variant="outline" size="sm" onClick={() => setDraft(null)}>Cancel</Button>
        {current && (
          <Button variant="ghost" size="sm" disabled={save.isPending} onClick={() => save.mutate(null)}>
            Clear name
          </Button>
        )}
      </div>
      {save.isError && <Notice>{errorText(save.error)}</Notice>}
    </form>
  )
}
