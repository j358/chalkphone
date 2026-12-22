import { describe, expect, it } from 'vitest'
import { formFrom, planSetup } from './phoneSetup'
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
      ['sip_host', '192.0.2.7'],
    ])
    expect(p.newPassword).toBe(true)
  })

  it('a phone already set up as this number sends nothing and keeps its password', () => {
    expect(planSetup(done, formFrom(done), '2749', server)).toEqual({ sets: [], newPassword: false })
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
    expect(p).toEqual({ sets: [['sip_host', 'phones.example'], ['sip_port', '5070']], newPassword: false })
  })

  it('a new network needs its password, or open network, which clears the old one', () => {
    expect(() => planSetup(done, { ...formFrom(done), ssid: 'Cafe' }, '2749', server)).toThrow(/Wi‑Fi password/)
    const p = planSetup(done, { ...formFrom(done), ssid: 'Cafe', openNetwork: true }, '2749', server)
    expect(p.sets).toEqual([['wifi_ssid', 'Cafe'], ['wifi_pass', '']])
  })

  // Tests: DS-PHN-005 (device-setup) [FR-PHN-018] (an internet-facing server moves the phone to TLS on 5061)
  it('an internet-facing server switches the phone to TLS, whose default port is 5061', () => {
    const p = planSetup(done, formFrom(done), '2749', { host: '192.0.2.7', port: 5061, tls: true })
    expect(p).toEqual({ sets: [['sip_tls', '1']], newPassword: false })
    const back = planSetup({ ...done, sip_tls: '1' }, formFrom(done), '2749', server)
    expect(back.sets).toEqual([['sip_tls', '0']])
  })

  it('a LAN-only server never sends sip_tls to a phone that lacks it', () => {
    expect(planSetup(done, formFrom(done), '2749', server).sets).toEqual([])
  })

  it('needs a Wi-Fi name', () => {
    expect(() => planSetup(blank, formFrom(blank), '2749', server)).toThrow(/name of the Wi‑Fi/)
  })
})
