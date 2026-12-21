import type { ReactNode } from 'react'
import { cn } from '@/lib/utils'

/** A full-width, 44px-tall checkbox row: the whole row is the label. */
export function CheckRow({
  checked,
  disabled,
  onChange,
  children,
  hint,
}: {
  checked: boolean
  disabled?: boolean
  onChange: (on: boolean) => void
  children: ReactNode
  hint?: ReactNode
}) {
  return (
    <label className={cn('flex min-h-11 cursor-pointer items-center gap-3', disabled && 'cursor-default opacity-60')}>
      <input
        type="checkbox"
        className="size-5 shrink-0"
        checked={checked}
        disabled={disabled}
        onChange={(e) => onChange(e.target.checked)}
      />
      <span className="flex flex-col">
        <span className="text-[15px]">{children}</span>
        {hint && <span className="text-[13px] text-muted-foreground">{hint}</span>}
      </span>
    </label>
  )
}
