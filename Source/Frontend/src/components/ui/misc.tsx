import type { ComponentProps, ReactNode } from 'react'
import { cn } from '@/lib/utils'

/** An account number: always monospace; `boxed` for the account a page is about (web-app.md §3). */
export function NumberTag({ number, boxed, className }: { number: string; boxed?: boolean; className?: string }) {
  return (
    <span
      className={cn(
        'font-mono font-semibold tabular-nums',
        boxed && 'rounded-md border-[1.5px] border-chrome px-2.5 py-0.5',
        className,
      )}
    >
      {number}
    </span>
  )
}

export function Badge({ tone = 'neutral', children }: { tone?: 'neutral' | 'ok' | 'warn'; children: ReactNode }) {
  const t = { neutral: 'bg-background text-secondary-foreground', ok: 'bg-ok-soft text-ok', warn: 'bg-warn-soft text-warn' }[tone]
  return <span className={cn('inline-flex items-center gap-1.5 rounded px-2 text-xs font-semibold', t)}>{children}</span>
}

/** An inline message. `role="alert"` for errors so a screen reader announces them. */
export function Notice({ tone = 'error', className, ...props }: ComponentProps<'p'> & { tone?: 'error' | 'ok' | 'info' }) {
  const t = {
    error: 'border-destructive bg-destructive-soft text-destructive-strong',
    ok: 'border-green-600 bg-ok-soft text-ok',
    info: 'border-border bg-strip text-secondary-foreground',
  }[tone]
  return (
    <p
      role={tone === 'error' ? 'alert' : 'status'}
      className={cn('m-0 rounded-md border px-3 py-2 text-sm', t, className)}
      {...props}
    />
  )
}

export function Spinner({ label = 'Loading' }: { label?: string }) {
  return (
    <p role="status" className="m-0 p-3.5 text-sm text-muted-foreground">
      {label}…
    </p>
  )
}

/** Whether a phone is connected to the server now, as its live registration says. */
export function PhoneStatus({ registered, enabled = true }: { registered: boolean; enabled?: boolean }) {
  if (!enabled) return <Badge>Turned off</Badge>
  return (
    <Badge tone={registered ? 'ok' : 'warn'}>
      <span aria-hidden="true" className={cn('size-2 rounded-full', registered ? 'bg-ok' : 'bg-warn')} />
      {registered ? 'Connected' : 'Not connected'}
    </Badge>
  )
}
