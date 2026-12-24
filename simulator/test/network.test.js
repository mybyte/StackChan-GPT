import assert from 'node:assert/strict';
import { createSocket } from 'node:dgram';
import { EventEmitter, on, once } from 'node:events';
import { createServer } from 'node:http';
import test from 'node:test';
import { allowed, answerDns, answerTime, serveGuest } from '../host-network.cjs';
import { drainEvents, startNetwork } from '../emu/network.js';

const gateway = '192.168.4.1';

// Model MessagePortMain without Electron. Keep replies queued even when the
// service answers synchronously, and put a bound on failed socket tests.
function guest(t, options) {
  const port = new EventEmitter();
  const replies = on(port, 'reply', {signal: AbortSignal.timeout(5000)});
  port.start = () => {};
  port.close = () => port.emit('close');
  port.postMessage = data => port.emit('reply', data);
  const close = serveGuest(port, options);
  t.after(() => {
    close();
    return replies.return();
  });
  return {
    send: data => port.emit('message', {data}),
    receive: async () => (await replies.next()).value[0]
  };
}

test('browser NAT records decode little-endian ports, IDs and data at nonzero offsets', () => {
  const frame = Uint8Array.from([
    99, 99,
    11,0,0,0, 1, 120,86,52,18, 192,168,4,1, 187,1,
    8,0,0,0, 2, 120,86,52,18, 1,2,3,
    6,0,0,0, 3, 120,86,52,18, 1,
    11,0,0,0, 4, 0,192, 192,168,4,1, 53,0, 4,5,
    3,0,0,0, 99, 6,7, // Unknown record.
    6,0,0,0, 3, 1,0,0,0, 0,
    50,0,0,0, 2, 1,2,3 // Truncated tail.
  ]).subarray(2);
  const events = [];
  drainEvents(frame, event => events.push(event));
  frame.fill(0); // Transfers must own just the payload, independent of the WASM view.
  const id = 0x12345678;
  assert.deepEqual(events, [
    {type:'open', id, address:gateway, number:443},
    {type:'bytes', id, bytes:Uint8Array.of(1,2,3)},
    {type:'end', id, abort:true},
    {type:'udp', guest:49152, address:gateway, number:53, bytes:Uint8Array.of(4,5)},
    {type:'end', id:1, abort:false}
  ]);
});

test('private routes are opt-in and link-local, multicast and invalid addresses stay blocked', () => {
  for (const address of [gateway, '127.0.0.1', '10.5.0.1', '172.31.0.1', '100.64.0.1']) {
    assert.equal(allowed(address, false), false);
    assert.equal(allowed(address, true), true);
  }
  for (const address of ['0.0.0.0','169.254.0.1','224.0.0.1','255.255.255.255','::1','bad']) {
    assert.equal(allowed(address, true), false);
  }
  assert.equal(allowed('172.32.0.1', false), true);
});

function question(name, type = 1) {
  const labels = name.split('.').flatMap(label => [label.length, ...Buffer.from(label)]);
  return Buffer.from([0x42,0x17, 1,0, 0,1, 0,0, 0,0, 0,0, ...labels,0, 0,type, 0,1]);
}

test('DNS A replies preserve the question and filter private results and the host alias', async () => {
  const calls = [];
  const lookup = async (name, options) => {
    calls.push({name,options});
    return [{address:'127.0.0.1'}, {address:'203.0.113.12'}];
  };
  const query = question('API.test');
  const result = await answerDns(query, {local:false, lookup});
  assert.equal(result.readUInt16BE(0), 0x4217);
  assert.equal(result.readUInt16BE(2), 0x8180);
  assert.equal(result.readUInt16BE(6), 1);
  assert.deepEqual(result.subarray(12, query.length), query.subarray(12));
  assert.deepEqual(result.subarray(query.length), Buffer.from([192,12, 0,1, 0,1, 0,0,0,30, 0,4, 203,0,113,12]));
  const alias = question('host.stackchan.internal');
  let blocked = false;
  assert.equal((await answerDns(alias, {local:false,lookup,onPrivate:()=>{blocked=true;}})).readUInt16BE(6), 0);
  assert.equal(blocked, true);
  assert.deepEqual((await answerDns(alias, {local:true,lookup})).subarray(-4), Buffer.from([192,168,4,1]));
  assert.equal((await answerDns(question('api.test',28), {lookup})).readUInt16BE(6), 0);
  assert.equal(await answerDns(query.subarray(0,-1), {lookup}), undefined);
  assert.deepEqual(calls, [{name:'api.test', options:{family:4,all:true}}]);
});

test('DNS lookup failures return NXDOMAIN or SERVFAIL to the originating UDP port', async t => {
  const lookup = async name => {
    throw Object.assign(new Error(), {code:name === 'absent.test' ? 'ENOTFOUND' : 'EAI_AGAIN'});
  };
  const port = guest(t, {lookup});
  assert.equal((await port.receive()).type, 'ready');
  const target = {type:'udp', guest:52137, address:gateway, number:53};
  for (const [name, code] of [['absent.test',3], ['retry.test',2]]) {
    port.send({...target, bytes:question(name)});
    const {bytes, ...route} = await port.receive();
    assert.deepEqual(route, target);
    assert.equal(bytes[3] & 15, code);
  }
});

test('SNTP copies the client timestamp and returns the host clock in NTP units', () => {
  const query = Buffer.alloc(48);
  query[0] = 0x23;
  query[2] = 6;
  query.writeBigUInt64BE(0x0123456789abcdefn,40);
  const response = answerTime(query, 1500);
  assert.equal(response[0], 0x24);
  assert.equal(response[2], query[2]);
  assert.equal(response.readBigUInt64BE(24), query.readBigUInt64BE(40));
  for (const p of [16,32,40]) {
    assert.equal(response.readUInt32BE(p), 2208988801);
    assert.equal(response.readUInt32BE(p+4), 0x80000000);
  }
  assert.equal(answerTime(query.subarray(0,47)), undefined);
  assert.equal(answerTime(response), undefined);
});

test('guest TCP through the virtual gateway reaches an HTTP server only with local routing', async t => {
  const requests = [];
  const server = createServer((request, response) => {
    requests.push(request.method + ' ' + request.url);
    response.writeHead(200, {'Content-Length': 4, Connection:'close'});
    response.end('pong');
  });
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  t.after(() => {
    server.closeAllConnections();
    server.close();
  });
  const number = server.address().port;
  const open = Uint8Array.of(11,0,0,0, 1, 17,0,0,0, 192,168,4,1, number & 255,number >> 8);
  for (const local of [false,true]) {
    const port = guest(t, {local});
    assert.equal((await port.receive()).type, 'ready');
    drainEvents(open, port.send);
    const opened = await port.receive();
    assert.equal(opened.id, 17);
    assert.equal(opened.type, 'opened');
    assert.equal(opened.ok, local);
    assert.equal(!!opened.blocked, !local);
    if (!local) continue;
    port.send({type:'bytes', id:17, bytes:Buffer.from('GET /ping HTTP/1.1\r\nHost: host.stackchan.internal\r\nConnection: close\r\n\r\n')});
    const chunks = [];
    for (;;) {
      const event = await port.receive();
      if (event.type === 'end') {
        assert.deepEqual(event, {type:'end', id:17, abort:false});
        break;
      }
      assert.equal(event.type, 'bytes');
      assert.equal(event.id, 17);
      assert.equal(event.bytes.byteLength, event.bytes.buffer.byteLength);
      chunks.push(event.bytes);
      port.send({type:'credit', id:17, count:event.bytes.length});
    }
    port.send({type:'end', id:17, abort:false});
    const response = Buffer.concat(chunks).toString('ascii');
    assert.match(response, /^HTTP\/1\.1 200 /);
    assert.ok(response.endsWith('\r\n\r\npong'));
  }
  assert.deepEqual(requests,['GET /ping']);
});

test('guest UDP echoes through the virtual gateway with its source port intact', async t => {
  const socket = createSocket('udp4');
  socket.on('message', (data, origin) => socket.send(data, origin.port, origin.address));
  socket.bind(0, '127.0.0.1');
  await once(socket, 'listening');
  t.after(() => socket.close());
  const port = guest(t, {local:true});
  assert.equal((await port.receive()).type, 'ready');
  const message = {type:'udp', guest:44123, address:gateway, number:socket.address().port, bytes:Uint8Array.of(3,2,1)};
  port.send(message);
  assert.deepEqual(await port.receive(), message);
  port.send({type:'stop'});
});

test('isolated guest can reach only the designated loopback fixture port', async t => {
  const server = createServer();
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  t.after(() => server.close());
  const number = server.address().port;
  const port = guest(t, {local:true, isolated:true, testPorts:[number]});
  assert.equal((await port.receive()).type, 'ready');
  port.send({type:'open', id:1, address:gateway, number});
  assert.equal((await port.receive()).ok, false);
  port.send({type:'open', id:2, address:'192.0.2.1', number:number === 65535 ? number - 1 : number + 1});
  assert.equal((await port.receive()).ok, false);
  port.send({type:'open', id:3, address:'192.0.2.1', number});
  assert.deepEqual(await port.receive(), {type:'opened', id:3, ok:true});
  port.send({type:'end', id:3, abort:true});
});

test('worker relays TCP in both directions, pauses polling, and releases the host on stop', t => {
  t.mock.timers.enable({apis:['setInterval','setTimeout']});
  const outbound = [], inbound = [], states = [];
  const events = [
    [11,0,0,0, 1, 23,0,0,0, 192,168,4,1, 80,0],
    [8,0,0,0, 2, 23,0,0,0, 71,69,84]
  ];
  const chip = {
    net_enable: enabled => inbound.push(['enabled',enabled]),
    net_event_drain: () => Uint8Array.from(events.shift() || []),
    net_tcp_opened: (id,ok) => inbound.push(['connected',id,ok]),
    net_tcp_send: (id,bytes) => inbound.push(['data',id,...bytes]),
    net_tcp_close: (id,abort) => inbound.push(['ended',id,abort])
  };
  const port = {
    postMessage: (...args) => outbound.push(args),
    close: () => outbound.push(['closed'])
  };
  const network = startNetwork(chip, port, value => states.push(value));
  const receive = data => port.onmessage({data});
  receive({type:'ready'});
  network.resume();
  t.mock.timers.tick(8);
  assert.equal(states.at(-1).associated, true);
  assert.deepEqual(outbound.shift(), [{type:'open',id:23,address:gateway,number:80}]);
  receive({type:'opened',id:23,ok:true});
  network.pause();
  t.mock.timers.tick(500);
  assert.equal(outbound.length, 0);
  network.resume();
  t.mock.timers.tick(8);
  // Electron's MessagePortMain needs a structured clone, with no transfer list.
  assert.deepEqual(outbound.shift(), [{type:'bytes',id:23,bytes:Uint8Array.of(71,69,84)}]);
  receive({type:'bytes',id:23,bytes:Uint8Array.of(79,75)});
  receive({type:'end',id:23,abort:false});
  network.stop();
  network.stop();
  receive({type:'bytes',id:23,bytes:Uint8Array.of(1)});
  assert.deepEqual(outbound, [[{type:'credit',id:23,count:2}],[{type:'stop'}],['closed']]);
  assert.deepEqual(inbound, [
    ['enabled',true],['connected',23,true],['data',23,79,75],['ended',23,false],['enabled',false]
  ]);
});
