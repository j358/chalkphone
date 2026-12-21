import { cva, type VariantProps } from 'class-variance-authority'
import type { ComponentProps } from 'react'
import { cn } from '@/lib/utils'

export const buttonVariants = cva(
  'inline-flex items-center justify-center gap-2 rounded-md font-semibold whitespace-nowrap no-underline transition-colors disabled:pointer-events-none disabled:opacity-55',
  {
    variants: {
      variant: {
        primary: 'bg-primary text-primary-foreground hover:bg-primary-hover hover:text-primary-foreground',
        outline: 'border-[1.5px] border-chrome bg-card text-foreground hover:bg-strip hover:text-foreground',
        destructive: 'bg-destructive text-white hover:bg-destructive-strong hover:text-white',
        ghost: 'bg-transparent text-foreground hover:bg-strip',
        chrome: 'bg-transparent text-chrome-foreground hover:bg-white/10 hover:text-chrome-foreground font-medium',
      },
      size: {
        md: 'min-h-12 px-5 text-[15px]',
        sm: 'min-h-9 px-3 text-[13px]',
        touch: 'min-h-11 px-4 text-sm',
      },
    },
    defaultVariants: { variant: 'primary', size: 'md' },
  },
)

export function Button({
  className,
  variant,
  size,
  type = 'button',
  ...props
}: ComponentProps<'button'> & VariantProps<typeof buttonVariants>) {
  return <button type={type} className={cn(buttonVariants({ variant, size }), className)} {...props} />
}
