import type { ComponentProps } from 'react'
import { cn } from '@/lib/utils'

export const controlClass =
  'min-h-11 w-full rounded-md border-[1.5px] border-input bg-card px-2.5 text-[15px] text-foreground aria-invalid:border-destructive'

export function Input({ className, ...props }: ComponentProps<'input'>) {
  return <input className={cn(controlClass, className)} {...props} />
}

export function Select({ className, ...props }: ComponentProps<'select'>) {
  return <select className={cn(controlClass, 'font-medium', className)} {...props} />
}

export function Label({ className, ...props }: ComponentProps<'label'>) {
  return <label className={cn('text-sm font-semibold', className)} {...props} />
}
