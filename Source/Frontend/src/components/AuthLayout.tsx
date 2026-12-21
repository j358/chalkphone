import type { ReactNode } from 'react'

/** Signed-out pages: a dark band with the title, then the form (the sign-in and welcome designs). */
export function AuthLayout({ eyebrow, title, intro, children }: { eyebrow: string; title: string; intro: ReactNode; children: ReactNode }) {
  return (
    <div className="min-h-dvh">
      <div className="bg-chrome text-chrome-foreground">
        <div className="mx-auto flex max-w-md flex-col gap-2 px-4 pt-12 pb-7">
          <span className="text-sm font-semibold text-zinc-300">{eyebrow}</span>
          <h1 className="m-0 text-[28px] font-bold tracking-tight">{title}</h1>
          <p className="m-0 text-sm text-zinc-300">{intro}</p>
        </div>
      </div>
      <div className="mx-auto flex max-w-md flex-col gap-4 px-4 py-6">{children}</div>
    </div>
  )
}
