import { test } from 'node:test'
import assert from 'node:assert/strict'
import { crc32 } from 'node:zlib'
import { HOST_SSID, mountHostWifi, portalCertificate } from '../emu/virtual-wifi.js'

// Synthetic ESP-IDF images only. Check the browser implementation against
// Node's independent CRC32 and a pre-existing, full station list.
const NVS = 0x9000, PAGE = 4096
const bytes = text => new TextEncoder().encode(text+'\0')
const crc = data => crc32(data,0xffffffff)
const value = data => new DataView(data.buffer,data.byteOffset,data.length)

function blank() {
  const image = new Uint8Array(NVS + PAGE*4).fill(255)
  image.set([0xaa,0x50,1,2],0x8000)
  value(image).setUint32(0x8004,NVS,true)
  value(image).setUint32(0x8008,PAGE*4,true)
  image.set(bytes('nvs'),0x800c)
  image.fill(0,0x801c,0x8020)
  return image
}

function writeItem(page, index, ns, name, prepare) {
  const pos = 64 + index * 32
  const item = page.subarray(pos,pos+32)
  item[0] = ns
  item.fill(0,8,24)
  item.set(bytes(name),8)
  prepare(item,page.subarray(pos+32))
  value(item).setUint32(4,crc(Uint8Array.of(...item.slice(0,4),...item.slice(8))),true)
  for (let i=index; i<index+item[2]; i++) page[32+(i>>2)] &= ~(1 << (2*(i%4)))
  return index+item[2]
}

function write(page, index, ns, name, data) {
  writeItem(page,index,ns,name,(item,payload) => {
    if (typeof data === 'string') {
      const encoded = bytes(data)
      item.set([0x21,2,255],1)
      payload.set(encoded)
      value(item).setUint16(24,encoded.length,true)
      value(item).setUint32(28,crc(encoded),true)
    } else {
      item.set([1,1,255],1)
      item[24] = data
    }
  })
}

function initPage(source, number, sequence, status = 0xfffffffe) {
  const page = source.subarray(NVS+number*PAGE,NVS+(number+1)*PAGE)
  value(page).setUint32(0,status,true)
  value(page).setUint32(4,sequence,true)
  page[8] = 0xfe
  value(page).setUint32(28,crc(page.slice(4,28)),true)
  return page
}

function existing() {
  const source = blank()
  const page = initPage(source,0,7)
  write(page,0,0,'wifi',1)
  for (let i=0; i<10; i++) {
    write(page,1+4*i,1,'ssid'+(i || ''),'Test radio '+i)
    write(page,3+4*i,1,'password'+(i || ''),'')
  }
  write(page,41,0,'app_config',2)
  write(page,42,2,'is_configed',1)
  return source
}

function inspect(image) {
  const names = new Map(), entries = new Map()
  for (let p=NVS; p<image.length; p+=PAGE) {
    const page = image.subarray(p,p+PAGE)
    if (page[0] === 255) continue
    assert.equal(crc(page.slice(4,28)),value(page).getUint32(28,true))
    for (let i=0; i<126;) {
      if (((page[32+(i>>2)] >> (2*(i%4))) & 3) !== 2) { i++; continue }
      const start = 64 + i*32
      const item = page.subarray(start,start+32)
      const fields = Uint8Array.of(...item.slice(0,4),...item.slice(8))
      assert.equal(crc(fields),value(item).getUint32(4,true))
      const key = String.fromCharCode(...item.slice(8,24)).split('\0')[0]
      if (item[0] === 0) names.set(key,item[24])
      else if (item[1] === 0x21) {
        const content = page.slice(start+32,start+32+value(item).getUint16(24,true))
        assert.equal(crc(content),value(item).getUint32(28,true))
        entries.set(item[0] + '/' + key, new TextDecoder().decode(content.slice(0,-1)))
      } else entries.set(item[0] + '/' + key,item[24])
      i += item[2]
    }
  }
  return {names,entries}
}

test('blank image gets an open AP profile, without hard-coding the setup flag', () => {
  const source = blank()
  const {flash} = mountHostWifi(source)
  const {names,entries} = inspect(flash)
  assert.equal(names.get('wifi'),1)
  assert.equal(entries.get('1/ssid'),HOST_SSID)
  assert.equal(entries.get('1/password'),'')
  assert.ok(!names.has('app_config'))
  assert.deepEqual(source,blank())
})

test('a full station list is shadowed on boot, restored on save, and other writes persist', () => {
  const source = existing()
  const {flash,unmount} = mountHostWifi(source)
  const {names,entries} = inspect(flash)
  assert.equal(names.get('wifi'),3)
  assert.equal(entries.get('3/ssid'),HOST_SSID)
  assert.equal(entries.get('2/is_configed'),1)
  const after = flash.slice()
  write(after.subarray(NVS,NVS+PAGE),48,2,'test_setting',17)
  const saved = inspect(unmount(after))
  const old = inspect(source)
  old.entries.set('2/test_setting',17)
  assert.deepEqual(saved,old)
  assert.deepEqual(source,existing())
})

test('an almost full NVS page rolls over and repeated reboots do not fill the partition', () => {
  let source = existing()
  for (let i=43; i<125; i++) write(source.subarray(NVS,NVS+PAGE),i,2,'test'+i,0)
  const old = inspect(source)
  for (let i=0; i<80; i++) {
    const {flash,unmount} = mountHostWifi(source)
    assert.equal(value(flash).getUint32(NVS+PAGE+4,true),8)
    source = unmount(flash)
  }
  assert.deepEqual(inspect(source),old)
  assert.ok(source.subarray(NVS+2*PAGE).every(b => b===255))
})

test('malformed, encrypted or missing NVS partitions fail closed', () => {
  for (const pos of [0x8000,0x800c,0x801c,NVS+28,NVS+68]) {
    const image = existing()
    image[pos] ^= 1
    const original = image.slice()
    assert.throws(() => mountHostWifi(image), /NVS/)
    assert.deepEqual(image,original)
  }
})

// Only the DER envelope is relevant to the flash reader. These are dummy
// fields, not a real certificate, key or board image.
const envelope = Uint8Array.of(0x30,0x82,1,44,
  0x30,0x82,1,4,...new Uint8Array(260).fill(0xa5), 0x30,3,6,1,42,
  3,29,0,...new Uint8Array(28).fill(0x55))

function identityImage({split, first=0, edit=()=>{}, count, size=804} = {}) {
  const image = blank()
  const page = initPage(image,0,8)
  const previous = initPage(image,1,7,0xfffffffc)
  write(previous,0,0,'web_admin',7)
  const body = new Uint8Array(804)
  value(body).setUint16(0,envelope.length,true)
  value(body).setUint16(2,120,true)
  body.set(envelope,644-envelope.length)
  body.fill(0xee,644)
  edit(body)
  function chunk(target,index,id,data) {
    return writeItem(target,index,7,'identity_v1',(item,payload) => {
      item.set([0x42,1+Math.ceil(data.length/32),id],1)
      value(item).setUint16(24,data.length,true)
      value(item).setUint32(28,crc(data),true)
      payload.set(data)
    })
  }
  // The retired generation has not yet been erased. In the split case
  // the newest page is first in physical flash, opposite to the chunk order.
  chunk(previous,1,first^128,new Uint8Array(804))
  if (split) chunk(previous,40,first,body.subarray(0,split))
  const next = chunk(page,0,first+Number(!!split),body.subarray(split || 0))
  writeItem(page,next,7,'identity_v1',item => {
    item.set([0x48,1,255],1)
    value(item).setUint32(24,size,true)
    item[28] = count ?? (split ? 2 : 1)
    item[29] = first
  })
  return image
}

test('only the active public DER is copied, with no view into flash', () => {
  for (const first of [0,128]) for (const split of [0,1,384,640,768]) {
    const image = identityImage({first,split})
    const original = image.slice()
    const cert = portalCertificate(image)
    assert.deepEqual(cert,envelope)
    assert.equal(cert.buffer.byteLength,envelope.length)
    assert.notEqual(cert.buffer,image.buffer)
    cert.fill(0)
    assert.deepEqual(image,original)
  }
})

test('unavailable, incomplete or damaged portal identities yield no certificate', () => {
  assert.equal(portalCertificate(blank()),null)
  assert.equal(portalCertificate(existing()),null)
  for (const opts of [{size:803},{first:4},{count:0},{count:2},
    {edit:b => value(b).setUint16(0,641,true)}, {edit:b => value(b).setUint16(2,0,true)},
    {edit:b => value(b).setUint16(2,161,true)}, {edit:b => b[644-envelope.length] = 0},
    {edit:b => b[644-envelope.length+3]--}]) {
    assert.equal(portalCertificate(identityImage(opts)),null)
  }
  for (const pos of [0x8000,NVS+28,NVS+64+4,NVS+96+419,NVS+PAGE+64+41*32]) {
    const image = identityImage({split:384})
    image[pos] ^= 1
    assert.equal(portalCertificate(image),null)
  }
  const erased = identityImage()
  erased[NVS+32] &= ~(2<<2) // First payload slot, header still written.
  assert.equal(portalCertificate(erased),null)
})
