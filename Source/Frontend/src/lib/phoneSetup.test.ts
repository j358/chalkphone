import { describe, expect, it } from 'vitest'
import { bars, canJoin, csrCurve, formFrom, pick, planSetup } from './phoneSetup'
import type { Shown } from './serial'

const server = { host: '192.0.2.7', port: 5060, tls: false }
const blank: Shown = { wifi_pass_set: false, sip_pass_set: false }
const done: Shown = {
  wifi_ssid: 'Home',
  wifi_pass_set: true,
  sip_host: '192.0.2.7',
  sip_port: '',
  sip_user: '2749',
  sip_pass_set: true,
  wifi_tx_dbm: '8',
  keypad: '1',
}

describe('planSetup', () => {
  it('a blank phone gets everything, and a new login', () => {
    const p = planSetup(blank, { ...formFrom(blank), ssid: 'Home', wifiPass: 'pw' }, '2749', server)
    expect(p.sets).toEqual([
      ['wifi_ssid', 'Home'],
      ['wifi_pass', 'pw'],
      ['keypad', '2'],
      ['sip_host', '192.0.2.7'],
    ])
    expect(p.newPassword).toBe(true)
  })

  it('a phone already set up as this number sends nothing and keeps its password', () => {
    expect(planSetup(done, formFrom(done), '2749', server)).toEqual({ sets: [], newPassword: false, newCertificate: false })
  })

  it('keeps the board’s settings unless changed', () => {
    const p = planSetup(done, { ...formFrom(done), txDbm: '12' }, '2749', server)
    expect(p.sets).toEqual([['wifi_tx_dbm', '12']])
  })

  it('a phone set up as another number gets this one’s login', () => {
    expect(planSetup({ ...done, sip_user: '5600' }, formFrom(done), '2749', server).newPassword).toBe(true)
  })

  it('a moved server updates the address without a new password', () => {
    const p = planSetup(done, formFrom(done), '2749', { host: 'phones.example', port: 5070, tls: false })
    expect(p).toEqual({ sets: [['sip_host', 'phones.example'], ['sip_port', '5070']], newPassword: false, newCertificate: false })
  })

  it('a new network needs its password, or open network, which clears the old one', () => {
    expect(() => planSetup(done, { ...formFrom(done), ssid: 'Cafe' }, '2749', server)).toThrow(/Wi‑Fi password/)
    const p = planSetup(done, { ...formFrom(done), ssid: 'Cafe', openNetwork: true }, '2749', server)
    expect(p.sets).toEqual([['wifi_ssid', 'Cafe'], ['wifi_pass', '']])
  })

  // Tests: DS-PHN-005 (device-setup) [FR-PHN-018] (an internet-facing server moves the phone to TLS on 5061)
  it('an internet-facing server switches the phone to TLS, whose default port is 5061', () => {
    const p = planSetup(done, formFrom(done), '2749', { host: '192.0.2.7', port: 5061, tls: true })
    expect(p).toEqual({ sets: [['sip_tls', '1']], newPassword: false, newCertificate: true })
    const back = planSetup({ ...done, sip_tls: '1' }, formFrom(done), '2749', server)
    expect(back.sets).toEqual([['sip_tls', '0']])
  })

  it('a LAN-only server never sends sip_tls to a phone that lacks it', () => {
    expect(planSetup(done, formFrom(done), '2749', server).sets).toEqual([])
  })

  // Tests: DS-SEC-002 (tls-front-door) [FR-SEC-008] (a certificate only for an internet-facing server; renewed from 60 days)
  it('gets a certificate when the server needs one and the phone has none, a new login, or under 60 days left', () => {
    const net = { host: '192.0.2.7', port: 5061, tls: true }
    const tls = { ...done, sip_tls: '1' }
    const inDays = (d: number) => new Date(Date.now() + d * 86_400_000).toISOString()
    expect(planSetup(tls, formFrom(tls), '2749', net, null).newCertificate).toBe(true)
    expect(planSetup(tls, formFrom(tls), '2749', net, inDays(400)).newCertificate).toBe(false)
    expect(planSetup(tls, formFrom(tls), '2749', net, inDays(30)).newCertificate).toBe(true)
    expect(planSetup({ ...tls, sip_user: '5600' }, formFrom(tls), '2749', net, inDays(400)).newCertificate).toBe(true)
    expect(planSetup(done, formFrom(done), '2749', server, null).newCertificate).toBe(false)
  })

  // Tests: DS-SEC-002 (tls-front-door) [FR-SEC-008] (the phone's own SHOW also decides: no certificate, no root, or under 60 days)
  it('gets a certificate when the phone itself lacks one or the root, even if the server recorded one', () => {
    const net = { host: '192.0.2.7', port: 5061, tls: true }
    const tls = { ...done, sip_tls: '1' }
    const inDays = (d: number) => new Date(Date.now() + d * 86_400_000).toISOString()
    const day = (d: number) => inDays(d).slice(0, 10)
    const plan = (s: typeof tls & { cert_not_after?: string | null; ca_set?: boolean }) => planSetup(s, formFrom(s), '2749', net, inDays(400)).newCertificate
    expect(plan({ ...tls, cert_not_after: day(400), ca_set: true })).toBe(false)
    expect(plan({ ...tls, cert_not_after: null, ca_set: true })).toBe(true)
    expect(plan({ ...tls, cert_not_after: day(30), ca_set: true })).toBe(true)
    expect(plan({ ...tls, cert_not_after: day(400), ca_set: false })).toBe(true)
  })

  // Tests: DS-SEC-002 (tls-front-door) [FR-SEC-008] (P-384 by default when the phone's firmware knows curves)
  it('asks for a P-384 key when the firmware reports its key type, and plain CSR otherwise', () => {
    expect(csrCurve({ ...done, key: '' })).toBe('p384')
    expect(csrCurve({ ...done, key: 'p256' })).toBe('p384')
    expect(csrCurve(done)).toBeUndefined()
  })

  it('needs a Wi-Fi name', () => {
    expect(() => planSetup(blank, formFrom(blank), '2749', server)).toThrow(/name of the Wi‑Fi/)
  })
})

describe('scanned networks', () => {
  const f = { ...formFrom(blank), ssid: 'Home', wifiPass: 'typed' }
  it('picking sets the name and whether it is open; a password typed for another network is dropped', () => {
    expect(pick(f, { ssid: 'Cafe', rssi: -60, security: 'open' })).toMatchObject({ ssid: 'Cafe', openNetwork: true, wifiPass: '' })
    expect(pick(f, { ssid: 'Other', rssi: -60, security: 'psk' })).toMatchObject({ ssid: 'Other', openNetwork: false, wifiPass: '' })
    expect(pick(f, { ssid: 'Home', rssi: -60, security: 'psk' })).toMatchObject({ ssid: 'Home', openNetwork: false, wifiPass: 'typed' })
  })
  it('a picked network still needs its password before saving', () => {
    expect(() => planSetup(blank, pick(f, { ssid: 'Other', rssi: -60, security: 'psk' }), '2749', server)).toThrow(/Wi‑Fi password/)
  })
  it('enterprise networks cannot be picked; bars follow signal strength', () => {
    expect(canJoin({ ssid: 'W', rssi: -40, security: 'enterprise' })).toBe(false)
    expect(canJoin({ ssid: 'W', rssi: -40, security: 'wep' })).toBe(true)
    expect([-40, -55, -60, -67, -70, -75, -90].map(bars)).toEqual([4, 4, 3, 3, 2, 2, 1])
  })
})

describe('keypad layout', () => {
  const fresh: Shown = { wifi_pass_set: false, sip_pass_set: false, keypad: '' }
  it('starts a phone that was never set up on layout 2, and sends it', () => {
    expect(formFrom(fresh).keypad).toBe('2')
    expect(planSetup(fresh, { ...formFrom(fresh), ssid: 'Home', wifiPass: 'pw' }, '2749', server).sets).toContainEqual(['keypad', '2'])
  })
  it('shows a set-up phone with no keypad setting as layout 0, and leaves it alone', () => {
    const setUp = { ...fresh, wifi_ssid: 'Home', wifi_pass_set: true }
    expect(formFrom(setUp).keypad).toBe('0')
    expect(planSetup(setUp, formFrom(setUp), '2749', server).sets.map(([k]) => k)).not.toContain('keypad')
    expect(planSetup(setUp, { ...formFrom(setUp), keypad: '' }, '2749', server).sets.map(([k]) => k)).not.toContain('keypad')
  })
})
