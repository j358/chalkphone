import { useQueryClient } from '@tanstack/react-query'
import { Link, NavLink, Outlet, useNavigate } from 'react-router'
import { Button } from '@/components/ui/button'
import { Notice } from '@/components/ui/misc'
import { api } from '@/lib/api'
import { useNames } from '@/lib/names'
import { cn } from '@/lib/utils'

const TABS = [
  { to: '/phones', label: 'Phones' },
  { to: '/contacts', label: 'Contacts' },
  { to: '/links', label: 'Links' },
  // Parents arrives with invites (web-app.md §1).
]

/** Dark top bar; tabs in it on desktop, a bottom tab bar at phone width (web-app.md §3). */
export function AppShell() {
  const navigate = useNavigate()
  const qc = useQueryClient()
  const { locked } = useNames()
  async function signOut() {
    await api.signOut().catch(() => undefined)
    qc.clear()
    void navigate('/sign-in')
  }
  return (
    <div className="flex min-h-dvh flex-col">
      <header className="sticky top-0 z-10 bg-chrome text-chrome-foreground">
        <div className="mx-auto flex min-h-13 max-w-5xl items-center justify-between gap-2 pr-2 pl-4 sm:px-6">
          <span className="text-[15px] font-semibold">ChalkPhone</span>
          <nav aria-label="Sections" className="hidden flex-1 gap-1 pl-6 sm:flex">
            {TABS.map((t) => (
              <NavLink
                key={t.to}
                to={t.to}
                className={({ isActive }) =>
                  cn(
                    'flex min-h-11 items-center px-3.5 text-sm no-underline',
                    isActive
                      ? 'font-semibold text-white shadow-[inset_0_-3px_0_#60a5fa] hover:text-white'
                      : 'font-medium text-zinc-300 hover:text-white',
                  )
                }
              >
                {t.label}
              </NavLink>
            ))}
          </nav>
          <div className="flex items-center gap-1">
            <Link
              to="/help"
              className="flex min-h-11 items-center px-3 text-sm font-medium text-zinc-300 no-underline hover:text-white"
            >
              Help
            </Link>
            <Button variant="chrome" size="touch" onClick={signOut}>
              Sign out
            </Button>
          </div>
        </div>
      </header>

      <main className="mx-auto w-full max-w-5xl flex-1 px-4 pt-5 pb-24 sm:px-6 sm:pb-10">
        {locked && (
          <Notice tone="info" className="mb-4">
            Names are locked for you because another parent reset their password, so the app shows numbers. They come
            back once that parent shares access with you.
          </Notice>
        )}
        <Outlet />
      </main>

      <nav
        aria-label="Sections"
        className="fixed inset-x-0 bottom-0 grid border-t border-border-strong bg-card pb-[env(safe-area-inset-bottom)] sm:hidden"
        style={{ gridTemplateColumns: `repeat(${TABS.length}, minmax(0, 1fr))` }}
      >
        {TABS.map((t) => (
          <NavLink
            key={t.to}
            to={t.to}
            className={({ isActive }) =>
              cn(
                'flex min-h-15 items-center justify-center text-[13px] no-underline',
                isActive
                  ? 'font-bold text-primary shadow-[inset_0_3px_0_var(--primary)]'
                  : 'font-medium text-secondary-foreground hover:text-foreground',
              )
            }
          >
            {t.label}
          </NavLink>
        ))}
      </nav>
    </div>
  )
}

/** A page heading with an optional number box and actions. */
export function PageTitle({ eyebrow, title, aside }: { eyebrow?: string; title: React.ReactNode; aside?: React.ReactNode }) {
  return (
    <div className="mb-4 flex items-center justify-between gap-3">
      <div className="flex flex-col gap-0.5">
        {eyebrow && <span className="text-xs font-bold tracking-[0.08em] text-muted-foreground uppercase">{eyebrow}</span>}
        <h1 className="m-0 text-2xl font-bold tracking-tight">{title}</h1>
      </div>
      {aside}
    </div>
  )
}
