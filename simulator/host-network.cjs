// The ESP-EMU browser NAT terminates guest TCP/IP. Carry its outbound data
// over an Electron message port instead of opening a relay on the host.
const net = require('node:net');
const dgram = require('node:dgram');
const dns = require('node:dns/promises');

const maxFlows = 48;
const localGateway = '192.168.4.1';
const fixtureAddress = '192.0.2.1';
const privateRanges = new net.BlockList();
for (const [ip, bits] of [
  ['10.0.0.0',8], ['100.64.0.0',10], ['127.0.0.0',8], ['172.16.0.0',12], ['192.168.0.0',16]
]) privateRanges.addSubnet(ip, bits);

function allowed(ip, local) {
  if (!net.isIPv4(ip) || ip.startsWith('0.') || ip.startsWith('169.254.') || parseInt(ip, 10) >= 224) return false;
  return local || !privateRanges.check(ip);
}

// lwIP sends one uncompressed IN question. Return A records from the OS
// resolver (including VPN and hosts-file rules), no IPv6 route is advertised.
async function answerDns(data, {local, lookup = dns.lookup, onPrivate}) {
  if (data.length < 17 || data.length > 4096 || (data[2] & 0xf8) || data.readUInt16BE(4) !== 1) return;
  let p = 12;
  const labels = [];
  while (data[p]) {
    const n = data[p++];
    if (n > 63 || p + n >= data.length || p + n > 266) return;
    const label = data.toString('latin1', p, p+n);
    if (!/^[\w-]+$/.test(label)) return;
    labels.push(label);
    p += n;
  }
  if (!labels.length || p + 5 > data.length || data.readUInt16BE(p+3) !== 1) return;
  const name = labels.join('.').toLowerCase();
  const reply = Buffer.from(data.subarray(0,p+5));
  reply.writeUInt16BE(0x8080 | (data.readUInt16BE(2) & 0x0100),2);
  reply.fill(0,6,12);
  if (data.readUInt16BE(p+1) !== 1) return reply;
  try {
    let records;
    if (name === 'host.stackchan.internal') {
      records = [{address:localGateway}];
    } else {
      records = await lookup(name, {family:4, all:true});
    }
    const answers = [];
    for (const {address} of records) {
      if (!allowed(address,local)) continue;
      // Name pointer, A, IN, TTL 30 seconds, IPv4 address.
      answers.push(Buffer.from([0xc0,12,0,1,0,1,0,0,0,30,0,4,...address.split('.').map(Number)]));
      if (answers.length === 4) break;
    }
    if (!local && !answers.length && records.some(({address}) => allowed(address,true))) onPrivate?.();
    reply.writeUInt16BE(answers.length,6);
    return Buffer.concat([reply,...answers]);
  } catch (error) {
    reply[3] |= error.code === 'ENOTFOUND' ? 3 : 2;
    return reply;
  }
}

// SNTP only needs the guest's original timestamp and the host's UTC clock.
// Handling it here also works on networks that filter outbound NTP.
function answerTime(query, now = Date.now()) {
  if (query.length < 48 || (query[0] & 7) !== 3) return;
  const reply = Buffer.alloc(48);
  reply[0] = (query[0] & 0x38) | 4;
  reply[1] = 2;
  reply[2] = query[2];
  reply.writeInt8(-10,3);
  query.copy(reply,24,40,48);
  for (const offset of [16,32,40]) {
    reply.writeUInt32BE((Math.floor(now / 1000) + 2208988800) >>> 0,offset);
    reply.writeUInt32BE(Math.floor((now % 1000) * 4294967296 / 1000),offset + 4);
  }
  return reply;
}

function serveGuest(port, {local = false, lookup, isolated = false, testPorts = [], now = Date.now} = {}) {
  const streams = new Map(), datagrams = new Map();
  let active = true, resolving = 0;
  const send = msg => { if (active) port.postMessage(msg); };
  function close() {
    if (!active) return;
    active = false;
    for (const stream of streams.values()) stream.destroy();
    for (const entry of datagrams.values()) entry.close();
    datagrams.clear();
    streams.clear();
    port.close();
  }
  function connect(id, address, number) {
    if (streams.has(id)) return;
    const fixture = isolated && address === fixtureAddress && testPorts.includes(number);
    if ((!fixture && (isolated || !allowed(address,local))) || streams.size >= maxFlows) {
      send({type:'opened', id, ok:false, ...(!local && privateRanges.check(address) ? {blocked:true} : {})});
      return;
    }
    const host = fixture || address === localGateway ? '127.0.0.1' : address;
    const stream = net.createConnection({host, port:number, family:4, allowHalfOpen:true});
    streams.set(id,stream);
    let opened = false, incoming = 0;
    stream.setTimeout(15000, () => stream.destroy(new Error('timeout')));
    stream.once('connect', () => {
      opened = true;
      stream.setTimeout(150000);
      stream.setNoDelay(true);
      send({type:'opened', id, ok:true});
    });
    stream.on('data', bytes => {
      // Only send bytes belonging to this flow, never a pooled backing buffer.
      incoming += bytes.length;
      send({type:'bytes', id, bytes:Uint8Array.from(bytes)});
      if (incoming >= 256 * 1024) stream.pause();
    });
    stream.credit = count => {
      incoming = Math.max(0,incoming - count);
      if (incoming < 128 * 1024) stream.resume();
    };
    stream.once('end', () => send({type:'end',id,abort:false}));
    stream.on('error', () => {}); // Close reports the failure without logging endpoints or data.
    stream.once('close', hadError => {
      streams.delete(id);
      if (!opened) send({type:'opened', id, ok:false});
      else if (hadError) send({type:'end',id,abort:true});
    });
  }

  async function datagram(guest, address, number, bytes) {
    const reply = data => {
      if (data) send({type:'udp',guest,address,number,bytes:Uint8Array.from(data)});
    };
    if (number === 53) {
      if (resolving >= maxFlows) return;
      resolving++;
      const resolver = isolated ? async () => [{address:fixtureAddress}] : lookup;
      try { reply(await answerDns(bytes, {local,lookup:resolver,onPrivate:() => send({type:'private'})})); }
      finally { resolving--; }
      return;
    }
    if (number === 123) return reply(answerTime(bytes, now()));
    if (isolated || !allowed(address,local)) return;
    const key = guest + '/' + address + '/' + number;
    let entry = datagrams.get(key);
    if (!entry) {
      if (datagrams.size >= maxFlows) return;
      const socket = dgram.createSocket('udp4');
      const queue = [];
      let timer, connected = false;
      entry = {
        send(data) {
          clearTimeout(timer);
          timer = setTimeout(entry.close,30000);
          if (connected) socket.send(data);
          else if (queue.length < 8) queue.push(data);
        },
        close() {
          if (datagrams.get(key) !== entry) return;
          datagrams.delete(key);
          clearTimeout(timer);
          socket.close();
        }
      };
      datagrams.set(key,entry);
      socket.on('error', entry.close);
      socket.on('message', reply);
      socket.connect(number,address === localGateway ? '127.0.0.1' : address, () => {
        if (datagrams.get(key) !== entry) return;
        connected = true;
        for (const chunk of queue.splice(0)) socket.send(chunk);
      });
    }
    entry.send(bytes);
  }

  const validPort = value => Number.isInteger(value) && value > 0 && value <= 65535;
  port.on('message', ({data}) => {
    if (!active || !data || typeof data !== 'object') return;
    const {type,id,address,number,bytes,guest,count} = data;
    if (type === 'stop') return close();
    if (type === 'udp') {
      if (validPort(guest) && validPort(number) && net.isIPv4(address) &&
          bytes instanceof Uint8Array && bytes.length <= 65507) {
        datagram(guest,address,number,Buffer.from(bytes)).catch(() => {});
      }
      return;
    }
    if (!Number.isInteger(id) || id < 0 || id > 0xffffffff) return;
    if (type === 'open' && validPort(number) && net.isIPv4(address)) return connect(id,address,number);
    const stream = streams.get(id);
    if (!stream) return;
    if (type === 'credit' && Number.isSafeInteger(count) && count > 0) stream.credit(count);
    if (type === 'end') data.abort ? stream.destroy() : stream.end();
    if (type === 'bytes' && stream.writable && bytes instanceof Uint8Array) {
      if (bytes.length + stream.writableLength > 2 * 1024 * 1024) {
        stream.destroy(new Error('full'));
      } else stream.write(bytes);
    }
  });
  port.once('close',close);
  port.start();
  send({type:'ready'});
  return close;
}

module.exports = { serveGuest, answerDns, answerTime, allowed };
