import init, { WasmEmulator } from './vendor/pkg/esp_emu.js'
import { CosimPump } from './vendor/cosim.js'
import { newCard, restore, save } from './storage.js'
import { MediaBridge } from './media-bridge.js'
import { mountHostWifi, HOST_SSID } from './virtual-wifi.js'
import { startNetwork } from './network.js'

// Pin assignments match firmware/main/hal/board/config.h and Tiny Robotics.
const board = {
  cores3: ['cores3', { SDA: 12, SCL: 11, INT: 21 }],
  lcd: ['ili9342', { CS: 3, DC: 35 }],
  body: ['stackchan-body', { TX: 7, RX: 6, SDA: 12, SCL: 11 }],
  mic: ['inmp441', { SD: 14 }],
  amp: ['max98357a', { DIN: 13 }],
}

let chip, pump, media, id, timer
let network, wifi
let failed = false
let sdMounted = false
let dialogue = ''
let sdAvatar = false, startingSdAvatar = false, serialTail = ''
const attached = new Set()
const waiting = new Set()
const presses = new Map()
const workers = {}

function fail(message) {
  if (failed) return
  failed = true
  clearInterval(timer)
  network?.stop()
  pump?.stop()
  postMessage({ type: 'error', message })
}

async function attach(name, [moduleName, pins]) {
  const res = await fetch(new URL('./vendor/' + moduleName + '.wasm', import.meta.url))
  if (!res.ok) throw new Error()
  const module = await res.arrayBuffer()
  const worker = new Worker(new URL('./vendor/part-worker.js', import.meta.url), { type: 'module', name })
  workers[name] = worker
  const { port1, port2 } = new MessageChannel()
  pump.addPart(name, { port: port1, worker })
  const partError = () => fail('Virtuelles Bauteil konnte nicht gestartet werden (' + name + ').')
  worker.onerror = partError
  worker.onmessage = ({ data }) => {
    if (data.type === 'error') partError()
    if (data.type === 'ready') {
      attached.add(name)
      if (name === 'mic') input('mic', 'feed')
    }
    if (data.type !== 'state') return
    waiting.delete(name)
    if (name === 'lcd' && data.values?.pixels) {
      postMessage({ type: 'lcd', rows: data.values.rows, pixels: data.values.pixels })
    }
    if (name === 'body' && data.values) {
      const { yaw, pitch, leds, power } = data.values
      postMessage({ type: 'body', yaw, pitch, leds, power, sdMounted, sdAvatar,
        dialogue, guestMs: Math.floor(Number(chip.emulated_us()) / 1000) })
    }
  }
  worker.postMessage({ type: 'start', module, config: { pins }, port: port2 }, [module, port2])
}

function input(name, kind) {
  workers[name].postMessage({ type: 'input', kind })
}

// Even a quick desktop click must survive at least one emulated LVGL poll.
function press(part, key, down) {
  const now = Number(chip.emulated_us())
  if (down) {
    if (!presses.has(key)) input(part, 'set:' + key + (part === 'body' ? '=3' : '=1'))
    presses.set(key, { part, start: now, released: false })
  } else if (presses.has(key)) {
    presses.get(key).released = true
  }
}

function release(force = false) {
  if (!presses.size) return
  const now = Number(chip.emulated_us())
  for (const [key, { part, start, released }] of presses) {
    if (force || now < start || (released && now - start >= 75_000)) {
      input(part, 'set:' + key + '=0')
      presses.delete(key)
    }
  }
}

function run() {
  if (pump.running || failed) return
  media.resume()
  network?.resume()
  pump.start(
    text => {
      // Expose only the known dialogue states, never the guest's serial output.
      for (const match of text.matchAll(/State: \w+ -> (idle|connecting|listening|speaking|notifying)\b/g)) {
        dialogue = match[1]
      }
      if (!sdMounted && text.includes('SD card mounted')) sdMounted = true
      if (!sdAvatar) {
        const serial = serialTail + text
        const start = serial.lastIndexOf('Creating microSD avatar')
        const ready = serial.lastIndexOf('Avatar created and started')
        if (start >= 0) startingSdAvatar = true
        if (startingSdAvatar && ready > start) sdAvatar = true
        serialTail = serial.slice(-100)
      }
      network?.serial(text)
    },
    () => fail('Der virtuelle ESP32-S3 hat die Ausführung abgebrochen.')
  )
  if (failed) return
  timer = setInterval(() => {
    release()
    for (const name of ['lcd', 'body']) {
      if (waiting.has(name)) continue
      waiting.add(name)
      workers[name].postMessage({ type: 'state' })
    }
  }, 33)
  postMessage({ type: 'running' })
}

function pause() {
  clearInterval(timer)
  release(true)
  media.pause()
  network?.pause()
  pump.stop()
}

async function freshCard(bundled) {
  if (!bundled) return newCard()
  const response = await fetch(new URL('./vendor/bender.bin', import.meta.url))
  if (!response.ok) throw new Error()
  return newCard(new Uint8Array(await response.arrayBuffer()))
}

async function boot(data) {
  id = data.id
  const [stored] = await Promise.all([restore(id), init()])
  const images = stored ?? (data.seed ? await restore(data.seed) : null)
  chip = new WasmEmulator('esp32s3')
  chip.set_psram_size(8 * 1024 * 1024)
  chip.load_default_rom()
  chip.sd_attach(images?.card ?? await freshCard(data.bundled), 'cs=4')
  const firmware = images?.flash ?? data.firmware
  if (data.port) {
    // Custom images may use another partition layout. Keep their flash
    // untouched and let their firmware select the simulated AP manually.
    try { wifi = mountHostWifi(firmware) } catch { wifi = null }
    chip.set_wifi_config(HOST_SSID, '')
  }
  chip.load_firmware(wifi?.flash ?? firmware)
  if (data.port) {
    network = startNetwork(chip, data.port, state => postMessage({type:'network',state:{...state, manual:!wifi}}), data.bundled)
  }
  pump = new CosimPump(chip)
  await Promise.all(Object.entries(board).map(([name, pins]) => attach(name, pins)))
  if (!await pump.pumpUntil(() => failed || attached.size === Object.keys(board).length, 15_000)) {
    throw new Error()
  }
  if (failed) return
  media = new MediaBridge(chip, workers, (data, transfer = []) => {
    postMessage({ type: 'media', data }, transfer)
  })
  run()
}

async function handle(data) {
  if (data.type === 'boot') return boot(data)
  if (!media || failed) return
  switch (data.type) {
    case 'stop':
      pause()
      media.stop()
      network?.stop()
      const flash = chip.flash_state()
      await save(id, wifi ? wifi.unmount(flash) : flash, chip.sd_image())
      postMessage({ type: 'stopped' })
      break
    case 'pause': pause(); break
    case 'resume': run(); break
    case 'media': media.handle(data.data); break
    case 'head':
      press('body', 'head-' + data.zone, data.down)
      break
    case 'touch':
      if (data.down) {
        input('cores3', 'set:touch-x=' + data.x)
        input('cores3', 'set:touch-y=' + data.y)
      }
      press('cores3', 'touch', data.down)
      break
  }
}

self.onmessage = ({ data }) => {
  handle(data).catch(() => fail(data.type === 'stop'
    ? 'Flash und SD-Karte konnten nicht gespeichert werden.'
    : 'Der ESP32-S3 konnte die Firmware oder das virtuelle Board nicht laden.'))
}
