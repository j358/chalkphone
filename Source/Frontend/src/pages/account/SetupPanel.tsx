import { Link } from 'react-router'
import { buttonVariants } from '@/components/ui/button'
import { Notice } from '@/components/ui/misc'
import { Panel, PanelBody } from '@/components/ui/panel'
import { certDaysLeft, RENEW_DAYS } from '@/lib/phoneSetup'

const day = new Intl.DateTimeFormat(undefined, { dateStyle: 'long' })

// Verifies: DS-SEC-002 (tls-front-door) [FR-SEC-008] (the web app shows the certificate's expiry and warns 60 days ahead)
export function SetupPanel({ number, certNotAfter }: { number: string; certNotAfter: string | null }) {
  const left = certDaysLeft(certNotAfter)
  return (
    <Panel title="Phone setup" footer="Needs Chrome or Edge on a computer, and the phone’s USB cable.">
      <PanelBody>
        <p className="m-0 text-sm text-secondary-foreground">
          Give the phone its Wi‑Fi and this number’s login. Do this once, and again if your Wi‑Fi changes.
        </p>
        {certNotAfter !== null && left !== null && (
          left < RENEW_DAYS ? (
            <Notice tone={left < 0 ? 'error' : 'info'}>
              {left < 0
                ? 'The phone’s certificate has expired, so it can’t reach the server. Set it up again to renew it.'
                : `The phone’s certificate expires on ${day.format(new Date(certNotAfter))}. Set it up again before then to renew it.`}
            </Notice>
          ) : (
            <p className="m-0 text-sm text-secondary-foreground">
              Its certificate lasts until {day.format(new Date(certNotAfter))}.
            </p>
          )
        )}
        <Link to={`/phones/${number}/setup`} className={buttonVariants({ variant: 'outline', className: 'self-start' })}>
          Set up over USB
        </Link>
      </PanelBody>
    </Panel>
  )
}
