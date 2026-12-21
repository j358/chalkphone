// The B+ panel (web-app.md §3): a bordered card with a shaded title strip and an optional footer strip.
import type { ComponentProps, ReactNode } from 'react'
import { cn } from '@/lib/utils'

export function Panel({
  title,
  count,
  action,
  footer,
  tone = 'default',
  className,
  children,
}: {
  title: ReactNode
  count?: ReactNode
  action?: ReactNode
  footer?: ReactNode
  tone?: 'default' | 'danger' | 'notice'
  className?: string
  children?: ReactNode
}) {
  const t = {
    default: { box: 'border border-border-strong', strip: 'bg-strip border-border', title: '' },
    danger: { box: 'border-[1.5px] border-destructive', strip: 'bg-destructive-soft border-red-200', title: 'text-destructive-strong' },
    notice: { box: 'border-[1.5px] border-admin', strip: 'bg-warn-soft border-amber-300', title: 'text-warn' },
  }[tone]
  return (
    <section className={cn('overflow-hidden rounded-lg bg-card', t.box, className)}>
      <div className={cn('flex min-h-11 items-center justify-between gap-3 border-b py-1 pr-1.5 pl-3.5', t.strip)}>
        <h2 className={cn('m-0 text-xs font-bold tracking-[0.08em] uppercase', t.title)}>
          {title}
          {count !== undefined && <span className="font-medium tracking-normal text-muted-foreground"> · {count}</span>}
        </h2>
        {action}
      </div>
      {children}
      {footer && (
        <p className="m-0 border-t border-border bg-strip px-3.5 py-2.5 text-[13px] text-secondary-foreground">{footer}</p>
      )}
    </section>
  )
}

export function PanelBody({ className, ...props }: ComponentProps<'div'>) {
  return <div className={cn('flex flex-col gap-3 p-3.5', className)} {...props} />
}
