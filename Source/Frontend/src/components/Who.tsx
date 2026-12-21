import { NumberTag } from '@/components/ui/misc'
import { useNames } from '@/lib/names'
import { cn } from '@/lib/utils'

/** An account as the household knows it: its name, with the number after it in `full` mode, or its number. */
export function Who({ number, full, className }: { number: string; full?: boolean; className?: string }) {
  const { name } = useNames()
  const n = name(number)
  if (!n) return <NumberTag number={number} className={className} />
  return (
    <span className={cn('font-medium break-words', className)}>
      {n}
      {full && <NumberTag number={number} className="ml-1.5 text-[0.85em] font-medium text-muted-foreground" />}
    </span>
  )
}
