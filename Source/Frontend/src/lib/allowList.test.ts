import { describe, expect, it } from 'vitest'
import type { Grant } from './api'
import { checked, reachable, rowOf, writesFor } from './allowList'

const g = (p: Partial<Grant>): Grant => ({
  other: '5307',
  other_kind: 'contact',
  linked: false,
  can_call: false,
  can_receive: false,
  their_can_call: false,
  their_can_receive: false,
  ...p,
})

// Tests: DS-MGT-003 (web-app) [FR-MGT-007] (one checkbox sets both sides in a household, one side across a link)
describe('allow-list', () => {
  it('needs both sides for a direction to count within a household', () => {
    expect(checked(rowOf(g({ can_call: true })), 'out')).toBe(false)
    expect(checked(rowOf(g({ can_call: true, their_can_receive: true })), 'out')).toBe(true)
    expect(checked(rowOf(g({ can_receive: true, their_can_call: true })), 'in')).toBe(true)
  })

  it('writes both grants within a household and keeps the other fields', () => {
    const w = writesFor('4821', g({ can_receive: true, their_can_call: true }), 'out', true)
    expect(w).toEqual([
      { owner: '4821', other: '5307', side: { can_call: true, can_receive: true } },
      { owner: '5307', other: '4821', side: { can_call: true, can_receive: true } },
    ])
    expect(writesFor('4821', g({}), 'in', true)).toEqual([
      { owner: '4821', other: '5307', side: { can_call: false, can_receive: true } },
      { owner: '5307', other: '4821', side: { can_call: true, can_receive: false } },
    ])
  })

  it('writes only our side across a link and says when theirs blocks', () => {
    const linked = g({ linked: true, can_call: true, their_can_receive: false })
    expect(checked(rowOf(linked), 'out')).toBe(true)
    expect(rowOf(linked).theyBlockOut).toBe(true)
    expect(rowOf(linked).out).toBe(false)
    expect(writesFor('4821', linked, 'out', false)).toEqual([
      { owner: '4821', other: '5307', side: { can_call: false, can_receive: false } },
    ])
  })

  // Tests: DS-MGT-003 (web-app) [FR-MGT-009, FR-MGT-010] (pickers offer only parties that would connect)
  it('offers only reachable parties to the pickers', () => {
    expect(
      reachable([
        g({ other: '5307', can_call: true, their_can_receive: true }),
        g({ other: '6142', can_call: true }),
        g({ other: '73015', linked: true, can_call: true, their_can_receive: true }),
      ]),
    ).toEqual(['5307', '73015'])
  })
})
