import { useState, type FormEvent } from 'react'
import { Link, useNavigate, useSearchParams } from 'react-router'
import { AuthLayout } from '@/components/AuthLayout'
import { Button, buttonVariants } from '@/components/ui/button'
import { Input, Label } from '@/components/ui/input'
import { Notice } from '@/components/ui/misc'
import { api, errorText } from '@/lib/api'

/** Only paths inside this app, so `?next=` can't send anyone to another site. */
function safeNext(next: string | null) {
  return next && next.startsWith('/') && !next.startsWith('//') ? next : '/phones'
}

// Verifies: DS-MGT-003 (web-app) [FR-MGT-001, FR-MGT-021] (sign in; a forgotten password goes to the admin)
export function SignIn() {
  const navigate = useNavigate()
  const [params] = useSearchParams()
  const [error, setError] = useState<string | null>(null)
  const [busy, setBusy] = useState(false)

  async function submit(e: FormEvent<HTMLFormElement>) {
    e.preventDefault()
    const f = new FormData(e.currentTarget)
    setBusy(true)
    setError(null)
    try {
      await api.signIn(String(f.get('email')), String(f.get('password')))
      void navigate(safeNext(params.get('next')), { replace: true })
    } catch (err) {
      setError(errorText(err))
      setBusy(false)
    }
  }

  return (
    <AuthLayout eyebrow="ChalkPhone" title="Sign in" intro="Manage your family's phones and who they can call.">
      {params.get('done') === 'password' && <Notice tone="ok">Password set. Sign in with it now.</Notice>}
      <form onSubmit={submit} className="flex flex-col gap-3.5 rounded-lg border border-border-strong bg-card p-4">
        <div className="flex flex-col gap-1.5">
          <Label htmlFor="email">Email</Label>
          <Input id="email" name="email" type="email" autoComplete="username" required />
        </div>
        <div className="flex flex-col gap-1.5">
          <Label htmlFor="password">Password</Label>
          <Input id="password" name="password" type="password" autoComplete="current-password" required />
        </div>
        {error && <Notice>{error}</Notice>}
        <Button type="submit" disabled={busy}>
          {busy ? 'Signing in…' : 'Sign in'}
        </Button>
      </form>
      <p className="m-0 text-sm text-secondary-foreground">Forgot your password? Ask your server's admin for a reset link.</p>
      <Link to="/welcome" className={buttonVariants({ variant: 'outline' })}>
        I have a setup code
      </Link>
    </AuthLayout>
  )
}
