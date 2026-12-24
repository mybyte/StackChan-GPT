// This is a build step. The packaged simulator never downloads executable code.
const { createHash } = require('node:crypto')
const fs = require('node:fs/promises')
const path = require('node:path')
const tar = require('tar')

const vendor = path.resolve(__dirname, '../emu/vendor')
const archive = 'esp-emu-1.6.0-wasm.tar.gz'
const archiveHash = '781d255ed43d25341c14ee420b4c8ee2d0d80e7c4a7a2287e4abdbd0567e568b'
const sdk = {
  'pkg/esp_emu.js': 'dc5a37b2d5f5027619569488dc2e38ffd68e0f20a80fd2ffce4c3cec1f1f6f2f',
  'pkg/esp_emu_bg.wasm': 'a254c096b60098d23ca346f16eb87f1896b5b33eb557957eb4c6d0187e47d4d5',
  'pkg/LICENSE': '2479c504896f5ab5ec061a0faf44ddb18411694ec69bb6294c01cc0d619db3ed',
  'vendor/esp_cosim_pb.js': '6fab7ee16cb1c3e6d4333fcf127f632a4f3a32f8423e73c3d94a61933e595d24',
  'part-worker.js': '2cdce50bcc624702c3c64223b0de2eabb378e1a9d1f47e061aff220ddfbffa5d',
  'cosim.js': '7bc64b4881738ca763bcb91eafc4acc130fee902fd4a7351f5eadbfefd7c523e',
  'inmp441.wasm': '2bd2793e8d18c75c4aa574830e8430b000a819183414d217772c7ad10b04b3cb',
  'max98357a.wasm': '05da45d537dccf3717e6a57355ee7807032977cc684e5c26c8fa658d86431784',
}
const parts = {
  'cores3.wasm': '9f7f562d328bc0cf367a91bbb48cbc444f7526a9437782f66c86813a49beb9e4',
  'ili9342.wasm': '39f2dd746d380540b317aee4bb5db2d83cd542da846ce1717a6cb2ae75f4bca0',
  'stackchan-body.wasm': '469ba2bcbb14382208b3064418259526f1ac1f3080508fd488e1302a4bb958ec',
  'TinyRobotics-LICENSE': '418cc3de0a33840dd0d4a00c59ebcbf0880f6779e84a7e0884c82e71d6ffef82',
}

const hash = data => createHash('sha256').update(data).digest('hex')

async function matches(file, expected) {
  try {
    return hash(await fs.readFile(path.join(vendor, file))) === expected
  } catch {
    return false
  }
}

async function download(url, file, expected) {
  const res = await fetch(url, { signal: AbortSignal.timeout(90_000) })
  if (!res.ok) throw new Error()
  const data = Buffer.from(await res.arrayBuffer())
  if (hash(data) !== expected) throw new Error()
  await fs.writeFile(path.join(vendor, file), data)
}

async function prepare() {
  await fs.mkdir(vendor, { recursive: true })
  const sdkVerified = async () => (await Promise.all(
    Object.entries(sdk).map(([file, sha]) => matches(file, sha))
  )).every(Boolean)
  if (!await sdkVerified()) {
    const file = path.join(vendor, archive)
    try {
      await download('https://github.com/espressif/esp-emulator/releases/download/v1.6.0/' + archive, archive, archiveHash)
      const selected = Object.keys(sdk).map(name => 'esp-emu-1.6.0-wasm/www/' + name)
      await tar.x({ file, cwd: vendor, strip: 2, strict: true }, selected)
      if (!await sdkVerified()) throw new Error()
    } finally {
      await fs.rm(file, { force: true })
    }
  }
  for (const [file, sha] of Object.entries(parts)) {
    if (await matches(file, sha)) continue
    const url = file === 'TinyRobotics-LICENSE'
      ? 'https://raw.githubusercontent.com/dromerosm/tiny-robotics-bots/v0.9.0/LICENSE'
      : 'https://github.com/dromerosm/tiny-robotics-bots/releases/download/v0.9.0/' + file
    await download(url, file, sha)
  }
  // The simulator ships a merged ESP32-S3 flash image plus a separate SD
  // payload. Keep both in the packaged app, independent of the legacy binary.
  for (const [source, target] of [['stackchan-avatar.bin', 'firmware.bin'], ['bender.sca', 'bender.bin']]) {
    const bytes = await fs.readFile(path.resolve(__dirname, '../defaults', source))
    if (!await matches(target, hash(bytes))) await fs.writeFile(path.join(vendor, target), bytes)
  }
  console.log('ESP-EMU 1.6.0 und Tiny Robotics 0.9.0 sind bereit.')
}

prepare().catch(() => {
  console.error('Simulator-Vorbereitung fehlgeschlagen. Prüfe GitHub-Zugriff, Prüfsummen und die Firmware im Projektordner.')
  process.exitCode = 1
})
