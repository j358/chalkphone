// How the allow-list checkboxes map onto grants (web-app.md §2). A call from A to B needs A's can_call and
// B's can_receive. Within a household the parent owns both sides, so one checkbox sets both; across a link
// it sets only this household's side and the other side is shown read-only.
import type { Grant } from './api'

export type Direction = 'out' | 'in'

export interface Row {
  other: string
  linked: boolean
  /** Whether a call in this direction would connect today. */
  out: boolean
  in: boolean
  /** Our side of each direction: what the checkbox shows across a link. */
  ourOut: boolean
  ourIn: boolean
  /** Across a link: the other household's side blocks this direction. */
  theyBlockOut: boolean
  theyBlockIn: boolean
}

// Verifies: DS-MGT-003 (web-app) [FR-MGT-007] (both sides needed; own side only across a link)
export function rowOf(g: Grant): Row {
  return {
    other: g.other,
    linked: g.linked,
    out: g.can_call && g.their_can_receive,
    in: g.their_can_call && g.can_receive,
    ourOut: g.can_call,
    ourIn: g.can_receive,
    theyBlockOut: g.linked && !g.their_can_receive,
    theyBlockIn: g.linked && !g.their_can_call,
  }
}

/** What the checkbox for this direction shows. */
export function checked(r: Row, d: Direction): boolean {
  if (r.linked) return d === 'out' ? r.ourOut : r.ourIn
  return d === 'out' ? r.out : r.in
}

export interface GrantWrite {
  owner: string
  other: string
  side: { can_call: boolean; can_receive: boolean }
}

/** The grant writes that turn one direction on or off for the account `me`. */
export function writesFor(me: string, g: Grant, d: Direction, on: boolean): GrantWrite[] {
  const mine = {
    owner: me,
    other: g.other,
    side: d === 'out' ? { can_call: on, can_receive: g.can_receive } : { can_call: g.can_call, can_receive: on },
  }
  if (g.linked) return [mine]
  const theirs = {
    owner: g.other,
    other: me,
    side:
      d === 'out'
        ? { can_call: g.their_can_call, can_receive: on }
        : { can_call: on, can_receive: g.their_can_receive },
  }
  return [mine, theirs]
}

/** Parties this phone can actually reach: what the hotline and speed-dial pickers offer (web-app.md §2). */
// Verifies: DS-MGT-003 (web-app) [FR-MGT-009, FR-MGT-010] (pickers offer only parties that would connect)
export function reachable(grants: Grant[]): string[] {
  return grants.filter((g) => g.can_call && g.their_can_receive).map((g) => g.other)
}

