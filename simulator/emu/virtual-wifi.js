// ESP-IDF NVS v2, for the StackChan "nvs" partition only. Keep the existing
// station namespace opaque. Expose a temporary namespace to esp-wifi-connect
// instead of reading any profile, including when all ten slots are in use.
export const HOST_SSID = 'StackChan-Sim'

const PAGE = 4096, HEADER = 64, ENTRY = 32, COUNT = 126
const ACTIVE = 0xfffffffe, FULL = 0xfffffffc, EMPTY = 0xffffffff
const WRITTEN = 2, ERASED = 0, FREE = 3
const encoder = new TextEncoder()
const view = data => new DataView(data.buffer, data.byteOffset, data.byteLength)
const invalid = () => { throw new Error('Das Flash-Abbild enthält keine unterstützte StackChan-NVS-Partition.') }

// esp_rom_crc32_le(0xffffffff, ...). A record's checksum skips bytes 4–7.
function crc(bytes, skip = -4) {
  let value = 0
  for (let i = 0; i < bytes.length; i++) {
    if (i >= skip && i < skip + 4) continue
    value ^= bytes[i]
    for (let j = 0; j < 8; j++) value = (value >>> 1) ^ ((value & 1) ? 0xedb88320 : 0)
  }
  return ~value >>> 0
}

function partition(flash) {
  if (flash.length < 0x9000) invalid()
  const table = view(flash)
  for (let pos = 0x8000; pos < 0x9000 && table.getUint16(pos, true) === 0x50aa; pos += ENTRY) {
    if (flash[pos+2] !== 1 || flash[pos+3] !== 2 || table.getUint32(pos+12, true) !== 0x0073766e) continue
    const offset = table.getUint32(pos+4, true), size = table.getUint32(pos+8, true)
    if (offset < 0x9000 || offset % PAGE || size < 3*PAGE || size % PAGE ||
        offset+size > flash.length || table.getUint32(pos+28, true) !== 0) invalid()
    return flash.subarray(offset, offset+size)
  }
  invalid()
}

const state = (page, i) => (page[32+(i>>2)] >>> (2*(i%4))) & 3
function setState(page, i, value) {
  const pos = 32+(i>>2), shift = 2*(i%4)
  page[pos] = page[pos] & ~(3 << shift) | (value << shift)
}

function scan(nvs) {
  const records = [], names = new Map(), ids = new Set(), unused = [], pages = []
  for (let p = 0; p < nvs.length; p += PAGE) {
    const page = nvs.subarray(p,p+PAGE)
    const header = view(page), status = header.getUint32(0,true)
    if (status === EMPTY && page.every(b => b === 0xff)) { unused.push(page); continue }
    if ((status !== ACTIVE && status !== FULL) || page[8] < 0xfe ||
        header.getUint32(28,true) !== crc(page.subarray(4,28))) invalid()
    pages.push(page)
    for (let i = 0; i < COUNT;) {
      if (state(page,i) !== WRITTEN) { i++; continue }
      const start = HEADER + i*ENTRY, entry = page.subarray(start,start+ENTRY)
      const span = entry[2]
      if (!span || i + span > COUNT || view(entry).getUint32(4,true) !== crc(entry,4)) invalid()
      const item = {page, i, span, entry}
      records.push(item)
      if (entry[0] === 0 && entry[1] === 1) {
        const key = entry.subarray(8,24)
        const name = String.fromCharCode(...key).split('\0')[0]
        ids.add(entry[24])
        names.set(name,item)
      }
      i += span
    }
  }
  return {pages, unused, records, names, ids}
}

// ESP-IDF publishes a blob by writing its index after all the data chunks.
// The previous generation may still be present, with the opposite start bit.
function identityParts({records, names}) {
  const ns = names.get('web_admin')?.entry[24]
  if (!ns || ns === 255) invalid()
  const key = encoder.encode('identity_v1\0')
  const items = records.filter(({entry}) => entry[0] === ns && key.every((b,i) => entry[8+i] === b))
  const indices = items.filter(({entry}) => entry[1] === 0x48)
  if (indices.length !== 1) invalid()
  const {entry,span} = indices[0]
  const count = entry[28], first = entry[29]
  if (span !== 1 || view(entry).getUint32(24,true) !== 804 ||
      !count || count > 127 || (first !== 0 && first !== 128)) invalid()
  const parts = []
  for (let n = first; n < first+count; n++) {
    const matches = items.filter(({entry}) => entry[1] === 0x42 && entry[3] === n)
    if (matches.length !== 1) invalid()
    const {entry,page,i,span} = matches[0]
    const size = view(entry).getUint16(24,true)
    if (!size || span !== 1+Math.ceil(size/ENTRY)) invalid()
    for (let j = i+1; j < i+span; j++) if (state(page,j) !== WRITTEN) invalid()
    const start = HEADER + (i+1)*ENTRY
    const data = page.subarray(start,start+size)
    if (crc(data) !== view(entry).getUint32(28,true)) invalid()
    parts.push(data)
  }
  return parts
}

// Only check the outer X.509 structure here. The TLS client parses the actual
// certificate and verifies the peer before sending any HTTP request.
function framedCertificate(der) {
  let pos = 0
  function end(tag) {
    if (der[pos++] !== tag) invalid()
    let size = der[pos++]
    if (size === 0x82) {
      size = der[pos++] * 256 + der[pos++]
      if (size < 256) invalid()
    } else if (size === 0x81) {
      size = der[pos++]
      if (size < 128) invalid()
    } else if (size >= 128) invalid()
    if (!size || pos+size > der.length) invalid()
    return pos+size
  }
  if (end(0x30) !== der.length) invalid()
  pos = end(0x30) // tbsCertificate
  pos = end(0x30) // signatureAlgorithm
  if (end(0x03) !== der.length || der[pos] !== 0) invalid()
}

export function portalCertificate(flash) {
  try {
    // admin::Identity stores two uint16 lengths, then right-aligned DER in
    // 640- and 160-byte fields. Leave the key in flash, even for split blobs.
    const prefix = new Uint8Array(4+640)
    let offset = 0
    for (const part of identityParts(scan(partition(flash)))) {
      if (offset < prefix.length) prefix.set(part.subarray(0,prefix.length-offset),offset)
      offset += part.length
    }
    if (offset !== prefix.length+160) return null
    const certSize = view(prefix).getUint16(0,true), keySize = view(prefix).getUint16(2,true)
    if (!certSize || certSize > 640 || !keySize || keySize > 160) return null
    // Never transfer a subarray backed by the flash image or the identity.
    const cert = prefix.slice(prefix.length-certSize)
    framedCertificate(cert)
    return cert
  } catch {
    return null
  }
}

function allocate({pages,unused}, size) {
  // Reuse the erased simulation slots on every reboot. This only changes a
  // RAM image, not physical flash. Leave one spare page for NVS compaction.
  for (const page of pages) {
    let run = 0
    for (let i = 0; i < COUNT; i++) {
      const slot = state(page,i)
      run = slot === ERASED || slot === FREE ? run+1 : 0
      if (run === size) return {page, start:i-size+1}
    }
  }
  if (unused.length < 2) throw new Error('Kein Platz für das virtuelle WLAN in der NVS-Partition.')
  const page = unused[0], header = view(page)
  const seq = pages.reduce((n, other) => Math.max(n,view(other).getUint32(4,true)+1),0)
  for (const other of pages) view(other).setUint32(0,FULL,true)
  header.setUint32(0,ACTIVE,true)
  header.setUint32(4,seq,true)
  page[8] = 0xfe
  header.setUint32(28,crc(page.subarray(4,28)),true)
  return {page,start:0}
}

function rename(entry, name) {
  entry.fill(0,8,24)
  entry.set(encoder.encode(name),8)
  view(entry).setUint32(4,crc(entry,4),true)
}

function install(info, namespace) {
  // One U8 namespace descriptor + two strings, each with a header and data.
  const {page,start} = allocate(info,5)
  const slot = i => page.subarray(HEADER+i*ENTRY,HEADER+(i+1)*ENTRY)
  for (let i = start; i < start+5; i++) {
    slot(i).fill(0xff)
    setState(page,i,WRITTEN)
  }
  const descriptor = slot(start)
  descriptor.set([0,1,1])
  descriptor[24] = namespace
  rename(descriptor,'wifi')
  function writeText(i, key, text) {
    const entry = slot(i), bytes = encoder.encode(text+'\0')
    entry.set([namespace,0x21,2])
    view(entry).setUint16(24,bytes.length,true)
    view(entry).setUint32(28,crc(bytes),true)
    rename(entry,key)
    slot(i+1).set(bytes)
  }
  writeText(start+1,'ssid',HOST_SSID)
  // SsidManager expects both keys even for an open AP.
  writeText(start+3,'password','')
}

export function mountHostWifi(source) {
  const flash = new Uint8Array(source)
  const nvs = partition(flash)
  const info = scan(nvs)
  let namespace = 1
  while (info.ids.has(namespace)) namespace++
  if (namespace >= 255) invalid()
  const original = info.names.get('wifi')
  let suffix = 0
  while (info.names.has('~sc-wifi'+suffix)) suffix++
  const alias = '~sc-wifi'+suffix
  if (original) rename(original.entry, alias)
  install(info,namespace)
  return {
    flash,
    unmount(saved) {
      // Re-scan because ESP-IDF may move records between pages during GC.
      const current = scan(partition(saved))
      const guest = current.names.get('wifi')
      if (guest?.entry[24] === namespace) {
        for (const item of current.records) {
          if (item !== guest && item.entry[0] !== namespace) continue
          for (let j = item.i; j < item.i+item.span; j++) setState(item.page,j,ERASED)
        }
      }
      const shadow = current.names.get(alias)
      if (original && shadow) rename(shadow.entry,'wifi')
      return saved
    }
  }
}
