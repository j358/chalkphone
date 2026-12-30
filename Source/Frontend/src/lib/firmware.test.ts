import { describe, expect, it } from 'vitest'
import { parseManifest, updateOffered, type Manifest } from './firmware'

const sha = 'a'.repeat(64)
const good: Manifest = {
  version: '817eb79',
  chip: 'ESP32-S3',
  flash_size: '16MB',
  files: [
    { name: 'bootloader.bin', offset: 0x0, size: 21000, sha256: sha },
    { name: 'partition-table.bin', offset: 0x8000, size: 3072, sha256: sha },
    { name: 'ota_data_initial.bin', offset: 0xf000, size: 8192, sha256: sha },
    { name: 'chalkphone.bin', offset: 0x20000, size: 1200000, sha256: sha },
  ],
}

// Tests: DS-PHN-005 (device-setup) [FR-PHN-025] (only the four firmware regions are ever written; never nvs)
describe('parseManifest', () => {
  it('accepts the four firmware regions', () => {
    expect(parseManifest(good)).toEqual(good)
  })

  it('says "no firmware" for anything that isn’t a manifest (the web app’s index.html fallback)', () => {
    expect(parseManifest(null)).toBeNull()
    expect(parseManifest('<!doctype html>')).toBeNull()
    expect(parseManifest({})).toBeNull()
  })

  it('refuses a region outside the firmware: nvs, with the settings and key, is never written', () => {
    const nvs = { ...good, files: [...good.files.slice(0, 3), { ...good.files[3]!, offset: 0x9000 }] }
    expect(() => parseManifest(nvs)).toThrow()
  })

  it('refuses a missing or repeated region', () => {
    expect(() => parseManifest({ ...good, files: good.files.slice(1) })).toThrow(/incomplete/)
    expect(() => parseManifest({ ...good, files: [...good.files, good.files[0]] })).toThrow()
  })

  it('refuses another board, a bad hash, or a path in a name', () => {
    expect(() => parseManifest({ ...good, chip: 'ESP32' })).toThrow(/different board/)
    expect(() => parseManifest({ ...good, flash_size: '4MB' })).toThrow(/different board/)
    expect(() => parseManifest({ ...good, files: [{ ...good.files[0]!, sha256: 'xyz' }, ...good.files.slice(1)] })).toThrow()
    expect(() => parseManifest({ ...good, files: [{ ...good.files[0]!, name: '../x.bin' }, ...good.files.slice(1)] })).toThrow()
    expect(() => parseManifest({ ...good, version: '../../etc' })).toThrow()
  })
})

// Tests: DS-PHN-005 (device-setup) [FR-PHN-026] (an update is offered only when the phone's firmware isn't the server's)
describe('updateOffered', () => {
  it('offers an update only when the versions differ', () => {
    expect(updateOffered('817eb79', good)).toBe(false)
    expect(updateOffered('79b3018', good)).toBe(true)
    expect(updateOffered('817eb79-dirty', good)).toBe(true)
    expect(updateOffered('', good)).toBe(true)
  })

  it('offers nothing when the server has no firmware', () => {
    expect(updateOffered('79b3018', null)).toBe(false)
  })
})
