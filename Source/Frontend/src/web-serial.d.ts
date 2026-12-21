// The part of Web Serial (https://wicg.github.io/serial/) the phone setup page uses. TypeScript's DOM library
// doesn't include it yet; declared here rather than adding a types package for four calls.
interface SerialPort {
  open(options: { baudRate: number }): Promise<void>
  close(): Promise<void>
  setSignals(signals: { dataTerminalReady?: boolean; requestToSend?: boolean }): Promise<void>
  readonly readable: ReadableStream<Uint8Array> | null
  readonly writable: WritableStream<Uint8Array> | null
}

interface Serial {
  requestPort(options?: { filters?: { usbVendorId?: number; usbProductId?: number }[] }): Promise<SerialPort>
}

interface Navigator {
  readonly serial: Serial
}
