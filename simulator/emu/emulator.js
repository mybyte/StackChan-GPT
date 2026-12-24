import { erase } from './storage.js'

// The part sends only the changed rows of its RGB565 framebuffer.
export function updateFrame(rgba, rows, pixels) {
  const [first, last] = rows.split(',').map(Number)
  const raw = atob(pixels)
  if (!Number.isInteger(first) || first < 0 || last > 239 || raw.length !== (last - first + 1) * 640) return
  for (let src = 0, dest = first * 320 * 4; src < raw.length; src += 2) {
    const color = raw.charCodeAt(src) | (raw.charCodeAt(src + 1) << 8)
    rgba[dest++] = (color >> 11) * 255 / 31
    rgba[dest++] = ((color >> 5) & 63) * 255 / 63
    rgba[dest++] = (color & 31) * 255 / 31
    rgba[dest++] = 255
  }
}

async function bundledFirmware() {
  const response = await fetch(new URL('./vendor/firmware.bin', import.meta.url))
  if (!response.ok) throw new Error()
  return new Uint8Array(await response.arrayBuffer())
}

export class Emulator {
  constructor({ onFrame, onState, onStatus, onError, onMedia, onNetwork, network = 'host' } = {}) {
    Object.assign(this, { onFrame, onState, onStatus, onError, onMedia, onNetwork, network })
    this.status = 'stopped'
  }

  setStatus(status) {
    this.status = status
    this.onStatus?.(status)
  }

  async start(firmware) {
    if (this.worker || this.stopping || this.status === 'loading') await this.stop()
    const request = this.loading = Symbol()
    this.setStatus('loading')
    try {
      const bytes = firmware ? new Uint8Array(firmware) : await bundledFirmware()
      const id = await crypto.subtle.digest('SHA-256', bytes)
      // The window can close or a second image may be selected before the
      // firmware download and digest finish. Never spawn a superseded board.
      if (request !== this.loading) return
      // Preserve the offline simulation. Its storage is used as a seed on
      // the first network boot only. Both variants keep their own SD card.
      const online = this.network !== 'offline'
      this.id = online ? ['host',id] : id
      // Reboot with the original selection, including the built-in SD seed.
      this.customFirmware = firmware ? bytes : undefined
      this.image = new ImageData(320, 240)
      const worker = new Worker(new URL('./chip.js', import.meta.url), { type: 'module', name: 'esp32s3' })
      this.worker = worker
      worker.onerror = () => {
        if (worker === this.worker) this.fail('Der Emulator konnte nicht gestartet werden.')
      }
      worker.onmessage = ({ data }) => {
        if (worker === this.worker) this.receive(data)
      }
      const boot = {type:'boot', id:this.id, firmware:bytes, bundled:!firmware}
      if (online) {
        const {port1,port2} = new MessageChannel()
        window.postMessage({type:'board:network',local:this.network === 'lan'}, 'stackchan://desktop', [port1])
        worker.postMessage({...boot, seed:id, port:port2},[port2])
      } else {
        worker.postMessage(boot)
      }
      return new Promise((resolve, reject) => {
        this.pending = { resolve, reject }
        this.timeout = setTimeout(() => this.fail('Die Startzeit des Emulators wurde überschritten.'), 40_000)
      })
    } catch {
      if (request !== this.loading) return
      const message = 'Firmware oder Simulator-Dateien konnten nicht geladen werden.'
      this.fail(message)
      throw new Error(message)
    }
  }

  receive(data) {
    switch (data.type) {
      case 'error': this.fail(data.message); break
      case 'running':
        if (this.status === 'loading') {
          this.complete()
          this.setStatus('running')
        }
        break
      case 'stopped':
        this.worker.terminate()
        this.worker = null
        this.setStatus('stopped')
        this.complete()
        break
      case 'lcd':
        updateFrame(this.image.data, data.rows, data.pixels)
        this.onFrame?.(this.image)
        break
      case 'body':
        this.onState?.({
          yaw: Number(data.yaw), pitch: Number(data.pitch),
          leds: (data.leds || '').split(',').map(color => '#' + color),
          power: data.power === '1', sdMounted: data.sdMounted, sdAvatar: data.sdAvatar,
        })
        break
      case 'media': this.onMedia?.(data.data); break
      case 'network': this.onNetwork?.(data.state); break
    }
  }

  complete(error) {
    clearTimeout(this.timeout)
    if (error) this.pending?.reject(error)
    else this.pending?.resolve()
    this.pending = null
  }

  fail(message) {
    this.worker?.terminate()
    this.worker = null
    this.complete(new Error(message))
    this.setStatus('error')
    this.onError?.(message)
  }

  async stop() {
    if (this.stopping) return this.stopping
    this.loading = null
    if (this.status === 'loading') {
      this.worker?.terminate()
      this.worker = null
      this.complete()
      this.setStatus('stopped')
      return
    }
    if (!this.worker) return
    this.stopping = new Promise((resolve, reject) => {
      this.pending = { resolve, reject }
      this.timeout = setTimeout(() => this.fail('Speichern des Gerätezustands dauerte zu lange.'), 15_000)
      this.worker.postMessage({ type: 'stop' })
    })
    try {
      await this.stopping
    } finally {
      this.stopping = null
    }
  }

  async clearStorage() {
    await this.stop()
    if (this.id) await erase(this.id)
  }

  async reset() {
    return this.start(this.customFirmware)
  }

  pause() {
    if (this.status !== 'running' || this.stopping) return
    this.worker.postMessage({ type: 'pause' })
    this.setStatus('paused')
  }

  resume() {
    if (this.status !== 'paused' || this.stopping) return
    this.worker.postMessage({ type: 'resume' })
    this.setStatus('running')
  }

  head(zone, down) {
    if (this.status !== 'running' || !['front', 'middle', 'back'].includes(zone)) return
    this.worker.postMessage({ type: 'head', zone, down })
  }

  touch(x, y, down) {
    if (this.status !== 'running') return
    x = Math.max(0, Math.min(319, Math.floor(x)))
    y = Math.max(0, Math.min(239, Math.floor(y)))
    this.worker.postMessage({ type: 'touch', x, y, down })
  }

  sendMedia(data, transfer = []) {
    this.worker?.postMessage({ type: 'media', data }, transfer)
  }
}
