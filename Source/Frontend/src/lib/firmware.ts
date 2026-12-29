// Installing and updating the phone's firmware from the browser (ADR-018, device-setup.md §5). The files come
// from this server only: the web image carries `firmware/manifest.json` and `firmware/<version>/`, built by CI.
// Writing uses Espressif's esptool-js, bundled and loaded only when needed.

/** One region to write: a file from `firmware/<version>/`, its flash offset, size and SHA-256 (hex). */
export interface FirmwareFile {
  name: string
  offset: number
  size: number
  sha256: string
}

export interface Manifest {
  /** The firmware version: the last commit that touched Source/PhoneClient, as the phone's SETUP reply gives it. */
  version: string
  chip: string
  flash_size: string
  files: FirmwareFile[]
}

/** The only regions ever written (device-setup.md §5). `nvs` (0x9000), with the settings and key, is never among them. */
export const OFFSETS: Record<number, string> = {
  0x0: 'bootloader',
  0x8000: 'partition table',
  0xf000: 'otadata',
  0x20000: 'app',
}

/** Parses and checks a manifest; null when it isn't one (no firmware on this server). Throws on a bad one. */
export function parseManifest(json: unknown): Manifest | null {
  if (!json || typeof json !== 'object') return null
  const m = json as Partial<Manifest>
  if (typeof m.version !== 'string' || !Array.isArray(m.files)) return null
  if (!/^[0-9A-Za-z._-]{1,40}$/.test(m.version)) throw new Error('The server’s firmware list is damaged (version).')
  if (m.chip !== 'ESP32-S3' || m.flash_size !== '16MB') throw new Error('The server’s firmware is for a different board.')
  const seen = new Set<number>()
  for (const f of m.files) {
    const ok =
      f &&
      typeof f.name === 'string' &&
      /^[0-9A-Za-z._-]{1,64}$/.test(f.name) &&
      Number.isInteger(f.offset) &&
      f.offset in OFFSETS &&
      !seen.has(f.offset) &&
      Number.isInteger(f.size) &&
      f.size > 0 &&
      typeof f.sha256 === 'string' &&
      /^[0-9a-f]{64}$/.test(f.sha256)
    if (!ok) throw new Error('The server’s firmware list is damaged.')
    seen.add(f.offset)
  }
  if (seen.size !== Object.keys(OFFSETS).length) throw new Error('The server’s firmware list is incomplete.')
  return m as Manifest
}

/**
 * The firmware this server offers, or null if it has none. A missing file comes back as the web app's
 * index.html, so anything that isn't JSON counts as none.
 */
export async function fetchManifest(): Promise<Manifest | null> {
  const r = await fetch('/firmware/manifest.json', { cache: 'no-cache' })
  if (!r.ok || !(r.headers.get('content-type') ?? '').includes('json')) return null
  return parseManifest(await r.json())
}

/** Whether to offer an update: the phone reports a version, and it isn't the server's. */
export function updateOffered(phone: string, manifest: Manifest | null): boolean {
  return !!manifest && phone !== manifest.version
}

async function sha256Hex(data: Uint8Array): Promise<string> {
  const d = await crypto.subtle.digest('SHA-256', data as BufferSource)
  return [...new Uint8Array(d)].map((b) => b.toString(16).padStart(2, '0')).join('')
}

/** Downloads every file and checks its size and SHA-256 before anything is written. */
export async function loadImages(m: Manifest): Promise<{ data: Uint8Array; address: number }[]> {
  const out = []
  for (const f of [...m.files].sort((a, b) => a.offset - b.offset)) {
    const r = await fetch(`/firmware/${m.version}/${f.name}`)
    if (!r.ok) throw new Error(`Couldn’t download the firmware (${f.name}).`)
    const data = new Uint8Array(await r.arrayBuffer())
    if (data.length !== f.size || (await sha256Hex(data)) !== f.sha256)
      throw new Error(`The downloaded firmware doesn’t match the server’s list (${f.name}). Try again.`)
    out.push({ data, address: f.offset })
  }
  return out
}

export class FlashError extends Error {
  constructor(
    message: string,
    /** The board never reached its bootloader: holding BOOT while plugging in may help. */
    readonly noBootloader = false,
  ) {
    super(message)
  }
}

export interface Progress {
  /** 0 to 1 over all regions. */
  done: number
  what: string
}

/**
 * Writes the images through the board's ROM bootloader, then restarts it. The port must be closed: esptool-js
 * opens it, resets the board into the bootloader over DTR/RTS, and closes it again afterwards. Each region is
 * checked by MD5 after it's written. Nothing is written unless the board is an ESP32-S3 with 16 MB of flash.
 */
// Verifies: DS-PHN-005 (device-setup) [FR-PHN-024, FR-PHN-025, FR-PHN-027] (install over USB from the browser; never nvs; checked before and after writing)
export async function flash(
  port: SerialPort,
  images: { data: Uint8Array; address: number }[],
  onProgress: (p: Progress) => void,
  log: (line: string) => void,
): Promise<void> {
  for (const i of images) if (!(i.address in OFFSETS)) throw new FlashError('Refusing to write outside the firmware regions.')
  // A long or cheap cable may not carry 921600 baud: a failed write is tried once more at 460800.
  try {
    await flashAt(921600, port, images, onProgress, log)
  } catch (e) {
    if (e instanceof FlashError) throw e
    log(`Write failed at 921600 baud (${e instanceof Error ? e.message : e}); trying again at 460800.`)
    try {
      await flashAt(460800, port, images, onProgress, log)
    } catch (e2) {
      if (e2 instanceof FlashError) throw e2
      throw new FlashError(`Writing the firmware failed (${e2 instanceof Error ? e2.message : e2}). Try a shorter USB cable.`)
    }
  }
}

async function flashAt(
  baudrate: number,
  port: SerialPort,
  images: { data: Uint8Array; address: number }[],
  onProgress: (p: Progress) => void,
  log: (line: string) => void,
): Promise<void> {
  const { ESPLoader, Transport } = await import('esptool-js')
  const transport = new Transport(port, false)
  let partial = ''
  const terminal = {
    clean: () => {},
    write: (d: string) => {
      partial += d
    },
    writeLine: (d: string) => {
      log(partial + d)
      partial = ''
    },
  }
  const loader = new ESPLoader({ transport, baudrate, romBaudrate: 115200, terminal })
  try {
    onProgress({ done: 0, what: 'Restarting the phone into its bootloader…' })
    try {
      await loader.main('default_reset')
    } catch (e) {
      throw new FlashError(`The phone didn’t enter its bootloader (${e instanceof Error ? e.message : e}).`, true)
    }
    if (loader.chip.CHIP_NAME !== 'ESP32-S3')
      throw new FlashError(`This board is an ${loader.chip.CHIP_NAME}, not a ChalkPhone’s ESP32-S3. Nothing was written.`)
    const size = await loader.detectFlashSize()
    if (size !== '16MB')
      throw new FlashError(`This board has ${size ?? 'an unknown amount of'} flash, not 16 MB. Nothing was written.`)
    const total = images.reduce((n, i) => n + i.data.length, 0)
    const before = images.map((_, k) => images.slice(0, k).reduce((n, i) => n + i.data.length, 0))
    await loader.writeFlash({
      fileArray: images,
      flashMode: 'keep',
      flashFreq: 'keep',
      flashSize: 'keep',
      eraseAll: false,
      compress: true,
      reportProgress: (k, written, of) =>
        onProgress({
          done: (before[k]! + (written / of) * images[k]!.data.length) / total,
          what: `Writing the ${OFFSETS[images[k]!.address]}…`,
        }),
    })
    onProgress({ done: 1, what: 'Restarting the phone…' })
    await loader.after('hard_reset')
  } finally {
    await transport.disconnect().catch(() => {})
  }
}
