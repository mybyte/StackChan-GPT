import { portalCertificate } from './virtual-wifi.js'

// ESP-EMU 1.6 Browser NAT API. Frames are length-prefixed little-endian
// records. The host sees socket data only, never raw firmware UART output.
export function drainEvents(bytes, send) {
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength)
  let cursor = 0
  while (cursor + 5 <= bytes.length) {
    const length = view.getUint32(cursor, true)
    const type = bytes[cursor+4]
    const p = cursor+5
    cursor = p+length-1
    if (length < 1 || cursor > bytes.length) break
    if (type === 4 && length >= 9) {
      send({type:'udp', guest:view.getUint16(p,true), address:bytes.subarray(p+2,p+6).join('.'),
        number:view.getUint16(p+6,true), bytes:bytes.slice(p+8,cursor)})
    } else if (length >= 5) {
      const id = view.getUint32(p,true)
      if (type === 1 && length === 11) {
        send({type:'open',id,address:bytes.subarray(p+4,p+8).join('.'),number:view.getUint16(p+8,true)})
      } else if (type === 2) {
        send({type:'bytes',id,bytes:bytes.slice(p+4,cursor)})
      } else if (type === 3 && length === 6) {
        send({type:'end',id,abort:!!bytes[p+4]})
      }
    }
  }
}

export function startNetwork(chip, port, notify, bundled = false) {
  let stopped = false, paused = true, timer
  let certificate, identityTimer
  const portalFlows = new Map()
  const state = {ready:false, associated:false, synced:false, tcp:false, error:false}
  function update(patch) {
    if (Object.keys(patch).some(k => state[k] !== patch[k])) {
      Object.assign(state,patch)
      notify({...state})
    }
  }
  chip.net_enable(true)
  // The device creates its own certificate during the first online boot.
  // Read only the public portion, on demand, from this board's local flash.
  function identify(attempt = 0) {
    if (stopped) return
    if (!paused && state.associated && !certificate) {
      try { certificate = portalCertificate(chip.flash_state()) } catch { /* flash may be mid-write */ }
    }
    if (!paused && (!state.associated || (bundled && !certificate)) && attempt < 30) {
      identityTimer = setTimeout(() => identify(attempt+1), 500)
      return
    }
    port.postMessage({type:'portal:identity', certificate, secure:bundled || !!certificate})
  }
  function handlePortal({type,id,bytes}) {
    if (type === 'portal:identify') {
      clearTimeout(identityTimer)
      identify()
      return
    }
    if (type === 'portal:open') {
      if (!paused && state.associated && (certificate || !bundled)) {
        try {
          const flow = chip.net_tcp_connect(certificate ? 443 : 80)
          // The host-side stream is already open. Tell the NAT it can send.
          chip.net_tcp_opened(flow,true)
          portalFlows.set(id,flow)
          return
        } catch {
          // A virtual link that went down can refuse a connection.
        }
      }
      port.postMessage({type:'portal:end',id,abort:true})
      return
    }
    const flow = portalFlows.get(id)
    if (flow === undefined) return
    if (type === 'portal:bytes') chip.net_tcp_send(flow,bytes)
    if (type === 'portal:close') {
      portalFlows.delete(id)
      chip.net_tcp_close(flow,true)
    }
  }
  function deliver({type,id,bytes,guest,address,number,ok,abort,blocked}) {
    switch (type) {
      case 'ready': update({ready:true,error:false}); break
      case 'private': update({blocked:true}); break
      case 'opened':
        chip.net_tcp_opened(id,ok)
        update({tcp:ok,blocked:!!blocked,unreachable:!ok && !blocked})
        break
      case 'bytes':
        chip.net_tcp_send(id,bytes)
        port.postMessage({type:'credit',id,count:bytes.length})
        break
      case 'end': chip.net_tcp_close(id,abort); break
      case 'udp':
        chip.net_udp_send(guest,Uint8Array.from(address.split('.').map(Number)),number,bytes)
        break
    }
  }

  port.onmessage = ({data}) => {
    if (stopped) return
    if (data?.type?.startsWith('portal:')) {
      try { handlePortal(data) } catch {
        portalFlows.delete(data.id)
        port.postMessage({type:'portal:end',id:data.id,abort:true})
      }
      return
    }
    try { deliver(data) } catch { update({error:true}) }
  }
  port.onmessageerror = () => update({error:true})
  const pending = setTimeout(() => {
    if (!stopped && !state.ready) update({error:true})
  }, 10000)
  const drain = () => {
    if (paused || stopped) return
    try {
      drainEvents(chip.net_event_drain(), event => {
        for (const [id,flow] of portalFlows) {
          if (flow !== event.id) continue
          if (event.type === 'bytes') port.postMessage({type:'portal:bytes',id,bytes:event.bytes})
          if (event.type === 'end') {
            port.postMessage({type:'portal:end',id,abort:event.abort})
            if (event.abort) portalFlows.delete(id)
          }
          return
        }
        if (event.type === 'open' || event.type === 'udp') update({associated:true})
        // MessagePortMain needs a structured clone. Transferring the payload
        // ArrayBuffer here drops the message contents on the Electron side.
        port.postMessage(event)
      })
    } catch { update({error:true}) }
  }
  return {
    serial(text) {
      if (text.includes('ESP-ROM:') || text.includes('network disconnected')) {
        update({associated:false,synced:false,tcp:false,blocked:false,unreachable:false})
      }
      if (text.includes('network already connected') ||
          (text.includes('network connected') && !text.includes('wait for network'))) update({associated:true})
      if (text.includes('SNTP time synchronized')) update({associated:true,synced:true})
    },
    resume() {
      if (stopped || !paused) return
      paused = false
      timer = setInterval(drain, 8)
    },
    pause() {
      paused = true
      clearInterval(timer)
    },
    stop() {
      if (stopped) return
      stopped = true
      clearInterval(timer)
      clearTimeout(pending)
      clearTimeout(identityTimer)
      port.postMessage({type:'stop'})
      port.close()
      chip.net_enable(false)
    }
  }
}
