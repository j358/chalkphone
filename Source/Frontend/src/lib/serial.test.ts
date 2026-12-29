import { describe, expect, it, vi } from 'vitest'
import { SetupError, SetupSession } from './serial'

/** A fake phone: answers each command line through `reply`, after the given delay. */
function phone(reply: (cmd: string) => string[] | null, delay = 0) {
  const sent: string[] = []
  const s: SetupSession = new SetupSession(async (text) => {
    const cmd = text.replace(/\r\n$/, '')
    sent.push(cmd)
    const out = reply(cmd)
    if (out) setTimeout(() => s.feed(out.map((l) => l + '\r\n').join('')), delay)
  })
  return { s, sent }
}

describe('SetupSession', () => {
  it('rides out a restart: skips boot lines and resends SETUP until it answers', async () => {
    vi.useFakeTimers()
    let n = 0
    const { s, sent } = phone((cmd) => (cmd === 'SETUP' ? (++n < 3 ? ['I (312) boot: chip revision v0.2'] : ['OK chalkphone setup v1 1.4.0']) : null))
    const v = s.open()
    await vi.advanceTimersByTimeAsync(3100)
    await expect(v).resolves.toBe('1.4.0')
    expect(sent.filter((c) => c === 'SETUP')).toHaveLength(3)
    vi.useRealTimers()
  })

  it('a timed-out wait leaves no stale waiter to swallow the next reply', async () => {
    const { s } = phone(() => null)
    expect(await s.nextLine(5)).toBeNull()
    s.feed('OK\r\n')
    expect(await s.nextLine(5)).toBe('OK')
  })

  it('reads SHOW: decodes values, reports passwords only as set, ignores stray lines', async () => {
    const { s } = phone((cmd) =>
      cmd === 'SHOW'
        ? ['wifi_ssid Home%20Net', 'wifi_pass *', 'sip_host 192.0.2.7', 'sip_port ', 'sip_user 2749', 'sip_pass', 'keypad 1', 'I (9) log', 'OK']
        : null,
    )
    expect(await s.show()).toEqual({
      wifi_ssid: 'Home Net',
      wifi_pass_set: true,
      sip_host: '192.0.2.7',
      sip_port: '',
      sip_user: '2749',
      sip_pass_set: false,
      keypad: '1',
    })
  })

  it('reads the certificate and root lines of SHOW: a date when set, the bare word when not', async () => {
    const set = phone((cmd) => (cmd === 'SHOW' ? ['sip_user 2749', 'cert 2029-12-20', 'ca 2046-12-15', 'OK'] : null)).s
    expect(await set.show()).toMatchObject({ sip_user: '2749', cert_not_after: '2029-12-20', ca_set: true })
    const unset = phone((cmd) => (cmd === 'SHOW' ? ['sip_user 2749', 'cert', 'ca', 'OK'] : null)).s
    expect(await unset.show()).toMatchObject({ cert_not_after: null, ca_set: false })
  })

  it('percent-encodes SET values, clears with no value, and turns ERR into a readable reason', async () => {
    const { s, sent } = phone((cmd) => (cmd.startsWith('SET keypad') ? ['ERR out of range'] : cmd === 'COMMIT' ? ['ERR missing wifi_ssid'] : ['OK']))
    await s.set('wifi_ssid', 'Café & Co 5G')
    await s.set('wifi_pass', '')
    expect(sent).toEqual(['SET wifi_ssid Caf%C3%A9%20%26%20Co%205G', 'SET wifi_pass'])
    await expect(s.set('keypad', '7')).rejects.toThrow('Keypad layout: the phone says: out of range')
    await expect(s.commit()).rejects.toThrow('missing Wi‑Fi name')
  })

  it('masks passwords in the trace', async () => {
    const trace: string[] = []
    const s: SetupSession = new SetupSession(async () => s.feed('OK\r\n'), (l, d) => trace.push(`${d} ${l}`))
    await s.set('sip_pass', 'hunter2hunter2')
    expect(trace.join('\n')).not.toContain('hunter2')
    expect(trace).toContain('out SET sip_pass ***')
  })

  it('says so when the phone stops answering', async () => {
    const { s } = phone(() => null)
    await expect(s.ask('SHOW', 10)).rejects.toBeInstanceOf(SetupError)
  })

  it('CSR: waits out log lines for the request; SET cert and SET ca store the certificate and root', async () => {
    const { s, sent } = phone((cmd) =>
      cmd === 'CSR' ? ['I (5) keygen', 'CSR MIIBcsr=='] : cmd.startsWith('SET ') ? ['OK'] : null,
    )
    await expect(s.csr()).resolves.toBe('MIIBcsr==')
    await s.setDer('cert', 'MIIBcert+/=')
    await s.setDer('ca', 'MIIBroot')
    expect(sent).toEqual(['CSR', 'SET cert MIIBcert+/=', 'SET ca MIIBroot'])
  })

  it('CSR p384 asks for the curve; SHOW reports the key type', async () => {
    const { s, sent } = phone((cmd) =>
      cmd === 'CSR p384' ? ['CSR MIIBp384=='] : cmd === 'SHOW' ? ['key p384', 'OK'] : null,
    )
    await expect(s.csr('p384')).resolves.toBe('MIIBp384==')
    expect(sent).toEqual(['CSR p384'])
    expect(await s.show()).toMatchObject({ key: 'p384' })
  })

  it('CSR: an old phone without it says so', async () => {
    const { s } = phone(() => ['ERR unknown command'])
    await expect(s.csr()).rejects.toThrow(/Certificate: the phone says: unknown command/)
  })

  it('SCAN: networks strongest first with names decoded, the hidden count, stray lines skipped', async () => {
    const { s, sent } = phone((cmd) =>
      cmd === 'SCAN'
        ? ['AP -48 psk Home%20Net', 'I (9) wifi: scan done', 'AP -70 open Caf%C3%A9', 'AP -81 enterprise Work', 'AP -60 wep Old', 'OK 4 2']
        : null,
    )
    await expect(s.scan()).resolves.toEqual({
      networks: [
        { ssid: 'Home Net', rssi: -48, security: 'psk' },
        { ssid: 'Café', rssi: -70, security: 'open' },
        { ssid: 'Work', rssi: -81, security: 'enterprise' },
        { ssid: 'Old', rssi: -60, security: 'wep' },
      ],
      hidden: 2,
    })
    expect(sent).toEqual(['SCAN'])
  })

  it('SCAN: firmware without it gives null, so the page falls back to typing', async () => {
    const { s } = phone(() => ['ERR unknown command SCAN'])
    await expect(s.scan()).resolves.toBeNull()
  })

  it('SCAN: a refusal carries the phone’s reason', async () => {
    const { s } = phone(() => ['ERR scan: in a call'])
    await expect(s.scan()).rejects.toThrow(/Wi‑Fi scan: the phone says: scan: in a call/)
  })

  it('SCAN: no answer within the time allowed', async () => {
    const { s } = phone(() => ['AP -50 psk Home'])
    await expect(s.scan(20)).rejects.toThrow(/didn’t answer SCAN/)
  })
})
