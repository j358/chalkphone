import { useQuery } from '@tanstack/react-query'
import { useState, type FormEvent } from 'react'
import { Link, useNavigate, useParams } from 'react-router'
import { AuthLayout } from '@/components/AuthLayout'
import { Button } from '@/components/ui/button'
import { Input, Label } from '@/components/ui/input'
import { Notice, Spinner } from '@/components/ui/misc'
import { Panel } from '@/components/ui/panel'
import { api, ApiError, errorText } from '@/lib/api'

const MIN_PASSWORD = 10 // FR-MGT-001; the server checks it too

/** Typing a code from the admin instead of opening the link. */
export function WelcomeCode() {
  const navigate = useNavigate()
  function submit(e: FormEvent<HTMLFormElement>) {
    e.preventDefault()
    const code = String(new FormData(e.currentTarget).get('code')).replace(/[\s-]/g, '').toLowerCase()
    if (code) void navigate(`/welcome/${code}`)
  }
  return (
    <AuthLayout eyebrow="ChalkPhone · Setup" title="Enter your code" intro="Type the setup code your server's admin gave you.">
      <form onSubmit={submit} className="flex flex-col gap-3.5 rounded-lg border border-border-strong bg-card p-4">
        <div className="flex flex-col gap-1.5">
          <Label htmlFor="code">Setup code</Label>
          <Input id="code" name="code" autoComplete="one-time-code" autoCapitalize="none" spellCheck={false} className="font-mono" required />
        </div>
        <Button type="submit">Continue</Button>
      </form>
      <Link to="/sign-in">Back to sign in</Link>
    </AuthLayout>
  )
}

// Verifies: DS-MGT-003 (web-app) [FR-MGT-022, FR-MGT-021] (first-login and reset links set a password; a reset warns names go)
export function Welcome() {
  const { code = '' } = useParams()
  const navigate = useNavigate()
  const kind = useQuery({ queryKey: ['setup', code], queryFn: () => api.setupKind(code), retry: false })
  const [error, setError] = useState<string | null>(null)
  const [busy, setBusy] = useState(false)

  async function submit(e: FormEvent<HTMLFormElement>) {
    e.preventDefault()
    const f = new FormData(e.currentTarget)
    const pw = String(f.get('password'))
    if (pw !== String(f.get('again'))) return setError("The two passwords don't match.")
    if ([...pw].length < MIN_PASSWORD) return setError(`Use at least ${MIN_PASSWORD} characters.`)
    setBusy(true)
    setError(null)
    try {
      await api.completeSetup(code, pw)
      void navigate('/sign-in?done=password', { replace: true })
    } catch (err) {
      setError(errorText(err))
      setBusy(false)
    }
  }

  const reset = kind.data?.kind === 'reset'
  return (
    <AuthLayout
      eyebrow="ChalkPhone · Setup"
      title={reset ? 'Reset your password' : 'Welcome'}
      intro={
        reset
          ? 'Your server’s admin has issued a reset. Choose a new password.'
          : 'Your server’s admin has made an account for your family. Choose a password to finish.'
      }
    >
      {kind.isPending && <Spinner label="Checking your link" />}
      {kind.isError && (
        <Notice>
          {kind.error instanceof ApiError && kind.error.status === 404
            ? 'This link or code has expired or has already been used. Ask your server’s admin for a new one.'
            : errorText(kind.error)}
        </Notice>
      )}
      {kind.isSuccess && (
        <>
          {reset ? (
            <Panel title="Names will be cleared" tone="danger">
              <p className="m-0 px-3.5 py-3 text-sm text-secondary-foreground">
                Resetting clears every name your family gave its phones and contacts, for all its parents. Numbers,
                allow-lists and speed dials stay as they are.
              </p>
            </Panel>
          ) : (
            <Panel title="Signing in from now on">
              <p className="m-0 px-3.5 py-3 text-sm text-secondary-foreground">
                Use the email address you gave your admin. ChalkPhone never sends email, so it won’t write to you.
              </p>
            </Panel>
          )}
          <form onSubmit={submit} className="flex flex-col gap-3.5 rounded-lg border border-border-strong bg-card p-4">
            <div className="flex flex-col gap-1.5">
              <Label htmlFor="password">New password</Label>
              <Input id="password" name="password" type="password" autoComplete="new-password" aria-describedby="pw-hint" required />
              <span id="pw-hint" className="text-[13px] text-muted-foreground">
                At least {MIN_PASSWORD} characters. A few unrelated words works well.
              </span>
            </div>
            <div className="flex flex-col gap-1.5">
              <Label htmlFor="again">Type it again</Label>
              <Input id="again" name="again" type="password" autoComplete="new-password" required />
            </div>
            {error && <Notice>{error}</Notice>}
            <Button type="submit" disabled={busy}>
              {busy ? 'Saving…' : 'Set password'}
            </Button>
          </form>
        </>
      )}
      <Link to="/sign-in">Back to sign in</Link>
    </AuthLayout>
  )
}
