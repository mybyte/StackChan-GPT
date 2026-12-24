import { test } from 'node:test'
import assert from 'node:assert/strict'
import { Emulator, updateFrame } from '../emu/emulator.js'
import { newCard } from '../emu/storage.js'

test('virtual SD has a consistent FAT32 volume, both FATs and a backup BPB', () => {
  const card = newCard()
  const bpb = new DataView(card.buffer)
  const sector = bpb.getUint16(11, true)
  const total = bpb.getUint32(32, true)
  const fat = bpb.getUint16(14, true)
  const size = bpb.getUint32(36, true)
  const info = bpb.getUint16(48, true) * sector
  const backup = bpb.getUint16(50, true) * sector
  const root = fat + size * card[16]
  const clusters = (total - root) / card[13]
  assert.equal(card.length, 64 * 1024 * 1024)
  assert.equal(total * sector, card.length)
  assert.equal(bpb.getUint16(510, true), 0xaa55)
  assert.equal(bpb.getUint32(44, true), 2)
  assert.equal(bpb.getUint32(info + 488, true), clusters - 1)
  assert.ok(clusters >= 65525 && size * sector / 4 >= clusters + 2)
  assert.deepEqual(card.subarray(0, 2 * sector), card.subarray(backup, backup + 2 * sector))
  assert.equal(card[16], 2)
  assert.deepEqual(card.subarray(fat * sector, (fat + size) * sector),
    card.subarray((fat + size) * sector, root * sector))
  assert.ok(bpb.getUint32(fat * sector + 8, true) >= 0x0ffffff8)
  assert.equal(card[root * sector], 0)
})

// A 36-clip pack with a partial last sector. Its byte offset also exercises
// loading a Uint8Array view rather than assuming it spans the whole buffer.
function samplePack() {
  const tiles = 9000, blocks = 2100, frames = 12
  const table = 8 + 36 * 4 + 512 + tiles * 64
  const maps = table + blocks * 24
  const pack = new Uint8Array(13 + maps + 36 * frames * 200).subarray(13)
  const view = new DataView(pack.buffer, pack.byteOffset, pack.byteLength)
  const write = (offset, value) => view.setUint16(offset, value, true)
  pack.set(new TextEncoder().encode('SCA1'))
  write(4, tiles)
  write(6, blocks)
  for (let i = 0; i < 36; i++) {
    write(8 + i * 4, frames)
    write(10 + i * 4, 125)
  }
  for (let i = 152; i < table; i++) pack[i] = i % 251
  for (let i = table; i < maps; i += 2) write(i, i % tiles)
  for (let i = maps; i < pack.length; i += 2) write(i, i % blocks)
  return pack
}

test('seeded SD resolves the selector and the entire avatar through both FATs', () => {
  const pack = samplePack(), card = newCard(pack)
  const bpb = new DataView(card.buffer)
  const sector = bpb.getUint16(11, true), reserved = bpb.getUint16(14, true)
  const fatSize = bpb.getUint32(36, true), data = reserved + 2 * fatSize
  const offset = n => (data + n - 2) * sector
  const fat = n => bpb.getUint32(reserved * sector + n * 4, true) & 0x0fffffff
  function lookup(dir, name, attr, flags) {
    for (let i = offset(dir); i < offset(dir) + sector && card[i]; i += 32) {
      if (new TextDecoder().decode(card.subarray(i, i + 11)).trimEnd() !== name) continue
      assert.equal(card[i+11], attr)
      assert.equal(card[i+12], flags)
      const first = bpb.getUint16(i+20, true) * 65536 + bpb.getUint16(i+26, true)
      return {first, size:bpb.getUint32(i+28, true)}
    }
    assert.fail('Missing FAT entry ' + name)
  }
  const used = new Set()
  function readFile(dir, name) {
    const {first, size} = lookup(dir, name, 0x20, 0x18)
    const bytes = new Uint8Array(size)
    let n = first
    for (let i = 0; i < size; i += sector) {
      assert.ok(n >= 2 && offset(n) < card.length && !used.has(n))
      used.add(n)
      bytes.set(card.subarray(offset(n), offset(n) + Math.min(size - i, sector)), i)
      n = fat(n)
    }
    assert.ok(n >= 0x0ffffff8)
    return bytes
  }
  const root = bpb.getUint32(44, true)
  const {first:dir, size} = lookup(root, 'AVATARS', 0x10, 0x08)
  assert.equal(size, 0)
  assert.equal(lookup(dir, '.', 0x10, 0).first, dir)
  assert.equal(lookup(dir, '..', 0x10, 0).first, 0)
  assert.ok(fat(root) >= 0x0ffffff8 && fat(dir) >= 0x0ffffff8)
  used.add(root)
  used.add(dir)
  assert.equal(new TextDecoder().decode(readFile(dir, 'ACTIVE  TXT')), 'bender\n')
  assert.ok(Buffer.from(readFile(dir, 'BENDER  SCA')).equals(pack))
  const info = bpb.getUint16(48, true) * sector
  const backup = bpb.getUint16(50, true) * sector
  assert.equal(bpb.getUint32(info + 488, true), card.length / sector - data - used.size)
  assert.equal(fat(bpb.getUint32(info + 492, true)), 0)
  assert.deepEqual(card.subarray(0, 2 * sector), card.subarray(backup, backup + 2 * sector))
  assert.ok(Buffer.from(card.subarray(reserved * sector, (reserved + fatSize) * sector))
    .equals(card.subarray((reserved + fatSize) * sector, data * sector)))
})

test('invalid avatar assets fail before seeding', () => {
  const pack = samplePack()
  for (const bad of [null, pack.buffer, pack.subarray(0,3), pack.subarray(0,-1), new Uint8Array(768*1024+1)]) {
    assert.throws(() => newCard(bad), /SCA1/)
  }
  for (const offset of [0, 4, 6, 8, 10, 152 + 512 + 9000 * 64, pack.length - 2]) {
    const bad = pack.slice()
    bad.fill(255, offset, offset + 2)
    assert.throws(() => newCard(bad), /SCA1/)
  }
})

test('LCD patches decode little-endian RGB565 and leave untouched rows intact', () => {
  const rgba = new Uint8ClampedArray(320 * 240 * 4).fill(13)
  const pixels = Buffer.alloc(640)
  pixels.writeUInt16LE(0xf800, 0)
  pixels.writeUInt16LE(0x07e0, 2)
  pixels.writeUInt16LE(0x001f, 4)
  updateFrame(rgba, '17,17', pixels.toString('base64'))
  const position = 17 * 320 * 4
  assert.deepEqual([...rgba.subarray(position, position + 12)], [
    255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255,
  ])
  assert.equal(rgba[position - 1], 13)
  assert.equal(rgba[position + 1280], 13)
})

test('stopping a pending load cannot start a second board after the digest finishes', async () => {
  const statuses = []
  const emulator = new Emulator({ onStatus: value => statuses.push(value) })
  const startup = emulator.start(new Uint8Array([0xe9]))
  await emulator.stop()
  await startup
  assert.deepEqual(statuses, ['loading', 'stopped'])
  assert.ok(!emulator.worker)
})
