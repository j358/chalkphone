import { Link } from 'react-router'
import { buttonVariants } from '@/components/ui/button'
import { Panel, PanelBody } from '@/components/ui/panel'

export function SetupPanel({ number }: { number: string }) {
  return (
    <Panel title="Phone setup" footer="Needs Chrome or Edge on a computer, and the phone’s USB cable.">
      <PanelBody>
        <p className="m-0 text-sm text-secondary-foreground">
          Give the phone its Wi‑Fi and this number’s login. Do this once, and again if your Wi‑Fi changes.
        </p>
        <Link to={`/phones/${number}/setup`} className={buttonVariants({ variant: 'outline', className: 'self-start' })}>
          Set up over USB
        </Link>
      </PanelBody>
    </Panel>
  )
}
