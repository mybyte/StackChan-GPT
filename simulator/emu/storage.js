// Reject an incomplete bundled asset before persisting a bad first-boot card.
// The SCA1 header describes 36 clips, 256 RGB565 colors and two tile tables.
function validatePack(pack) {
  const invalid = () => { throw new Error('Ungültiges SCA1-Avatarpaket.') }
  const header = 8 + 36 * 4
  if (!(pack instanceof Uint8Array) || pack.length < header + 512 || pack.length > 768 * 1024) invalid()
  const view = new DataView(pack.buffer, pack.byteOffset, pack.byteLength)
  const read = offset => view.getUint16(offset, true)
  const tiles = read(4), blocks = read(6)
  if (view.getUint32(0) !== 0x53434131 || !tiles || !blocks) invalid()
  const table = header + 512 + 64 * tiles
  const maps = table + 24 * blocks
  let end = maps
  for (let i = 8; i < header; i += 4) {
    const count = read(i), ms = read(i + 2)
    if (!count || count > 64 || ms < 50 || ms > 3000) invalid()
    end += 200 * count
  }
  if (end !== pack.length) invalid()
  for (let i = table; i < maps; i += 2) if (read(i) >= tiles) invalid()
  for (let i = maps; i < end; i += 2) if (read(i) >= blocks) invalid()
}

// A 64 MiB unpartitioned FAT32 medium. One sector per cluster, 32 reserved
// sectors and two 1009-sector FATs give 129022 data clusters. The root
// directory occupies cluster 2. Only a newly formatted card is seeded.
export function newCard(pack) {
  if (pack !== undefined) validatePack(pack)
  const image = new Uint8Array(64 * 1024 * 1024)
  const view = new DataView(image.buffer)
  const text = (offset, value) => image.set(new TextEncoder().encode(value), offset)
  const u16 = (offset, value) => view.setUint16(offset, value, true)
  const u32 = (offset, value) => view.setUint32(offset, value, true)
  const fatSectors = 1009
  const sectors = image.length / 512
  const dataStart = 32 + fatSectors * 2
  const cluster = n => (dataStart + n - 2) * 512
  const fat = (n, next = 0x0fffffff) => u32(32 * 512 + n * 4, next)
  image.set([0xeb, 0x58, 0x90])
  text(3, 'MSDOS5.0')
  u16(11, 512)
  image[13] = 1
  u16(14, 32)
  image[16] = 2
  image[21] = 0xf8
  u16(24, 32)
  u16(26, 64)
  u32(32, sectors)
  u32(36, fatSectors)
  u32(44, 2)
  u16(48, 1)
  u16(50, 6)
  image[64] = 0x80
  image[66] = 0x29
  u32(67, 0x53444331)
  text(71, 'NO NAME    FAT32   ')
  u16(510, 0xaa55)
  u32(512, 0x41615252)
  u32(512 + 484, 0x61417272)
  fat(0, 0x0ffffff8)
  fat(1, 0xffffffff)
  fat(2)
  let nextFree = 3
  if (pack) {
    const entry = (dir, slot, name, first, size = 0) => {
      const offset = cluster(dir) + slot * 32
      text(offset, name.padEnd(11, ' '))
      image[offset + 11] = size ? 0x20 : 0x10 // Archive or directory
      if (!name.startsWith('.')) image[offset + 12] = size ? 0x18 : 0x08 // Lowercase 8.3
      for (const date of [16, 18, 24]) u16(offset + date, 0x21) // 1980-01-01
      u16(offset + 20, first >>> 16)
      u16(offset + 26, first)
      u32(offset + 28, size)
    }
    const selector = 'bender\n'
    entry(2, 0, 'AVATARS', 3)
    entry(3, 0, '.', 3)
    entry(3, 1, '..', 0) // The root parent is encoded as zero, even on FAT32.
    entry(3, 2, 'ACTIVE  TXT', 4, selector.length)
    entry(3, 3, 'BENDER  SCA', 5, pack.length)
    fat(3)
    fat(4)
    text(cluster(4), selector)
    image.set(pack, cluster(5))
    nextFree = 5 + Math.ceil(pack.length / 512)
    for (let i = 5; i < nextFree - 1; i++) fat(i, i + 1)
    fat(nextFree - 1)
  }
  u32(512 + 488, sectors - dataStart - (nextFree - 2))
  u32(512 + 492, nextFree)
  u32(512 + 508, 0xaa550000)
  // Mirror the BPB, FSInfo and FAT after allocating all clusters.
  image.copyWithin(6 * 512, 0, 1024)
  image.copyWithin((32 + fatSectors) * 512, 32 * 512, (32 + fatSectors) * 512)
  return image
}

// Each firmware has its own persistent, atomic pair of flash and SD images.
// The original binary is only read. No credentials or raw UART data go to logs.
async function transaction(mode, run) {
  const db = await new Promise((resolve, reject) => {
    const request = indexedDB.open('stackchan-simulator', 1)
    request.onupgradeneeded = () => request.result.createObjectStore('boards')
    request.onerror = () => reject(request.error)
    request.onsuccess = () => resolve(request.result)
  })
  try {
    return await new Promise((resolve, reject) => {
      const tx = db.transaction('boards', mode)
      const request = run(tx.objectStore('boards'))
      tx.oncomplete = () => resolve(request.result)
      tx.onabort = () => reject(tx.error)
    })
  } finally {
    db.close()
  }
}

export async function restore(id) {
  const saved = await transaction('readonly', store => store.get(id))
  if (!saved) return null
  if (saved.fresh) return {fresh:true}
  const stream = saved.card.stream().pipeThrough(new DecompressionStream('gzip'))
  const card = new Uint8Array(await new Response(stream).arrayBuffer())
  if (card.length !== 64 * 1024 * 1024 || !saved.flash?.length) throw new Error()
  return { card, flash: saved.flash }
}

export async function save(id, flash, card) {
  // Blank sectors make up most of a virtual card. Avoid writing 64 MiB of
  // zeroes to disk, and keep both media on the same side of each reboot.
  const stream = new Blob([card]).stream().pipeThrough(new CompressionStream('gzip'))
  const blob = await new Response(stream).blob()
  await transaction('readwrite', store => store.put({ flash, card: blob }, id))
}

// Keep an explicit empty record so a reset does not re-import older data.
export const erase = id => transaction('readwrite', store => store.put({fresh:true},id))
