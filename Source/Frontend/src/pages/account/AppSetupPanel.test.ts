import { describe, expect, it } from 'vitest'
import { fetchedSince, timeLeft, tunnelName, tunnelUp } from './AppSetupPanel'

const status = (s: Partial<Parameters<typeof tunnelUp>[0] & object>) => ({
  address: '10.77.0.2',
  created_at: '2026-12-24T10:00:00Z',
  last_handshake: null,
  settings_fetched_at: null,
  registered: false,
  ...s,
})

describe('app setup ticks', () => {
  it('the tunnel counts as up only after a handshake since it was made', () => {
    expect(tunnelUp(status({}))).toBe(false)
    expect(tunnelUp(status({ last_handshake: '2026-12-24T10:00:05Z' }))).toBe(true)
    expect(tunnelUp(status({ last_handshake: '2026-12-24T09:00:00Z' }))).toBe(false)
    expect(tunnelUp(undefined)).toBe(false)
  })
  it('Linphone has fetched only a link made before the fetch', () => {
    const made = Date.parse('2026-12-24T10:00:00Z')
    expect(fetchedSince(status({ settings_fetched_at: '2026-12-24T10:01:00Z' }), made)).toBe(true)
    expect(fetchedSince(status({ settings_fetched_at: '2026-12-24T09:59:00Z' }), made)).toBe(false)
    expect(fetchedSince(status({}), made)).toBe(false)
  })
  it('counts the link down, then says it ran out', () => {
    const exp = '2026-12-24T10:15:00Z'
    expect(timeLeft(exp, Date.parse('2026-12-24T10:00:00Z'))).toBe('15:00')
    expect(timeLeft(exp, Date.parse('2026-12-24T10:14:51Z'))).toBe('0:09')
    expect(timeLeft(exp, Date.parse('2026-12-24T10:15:00Z'))).toBeNull()
  })
  it('names the tunnel as the server names its file, within WireGuard’s 15 characters', () => {
    expect(tunnelName('5681')).toBe('ChalkPhone-5681')
    expect(tunnelName('12345')).toBe('Chalk-12345')
    expect(tunnelName('1234567')).toBe('Chalk-1234567')
  })
})
