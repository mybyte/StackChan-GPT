import test, { mock } from 'node:test';
import assert from 'node:assert/strict';
import { EventEmitter, once } from 'node:events';
import { createRequire } from 'node:module';
import crypto from 'node:crypto';
import net from 'node:net';
import tls from 'node:tls';

// Keep Node's HTTP parser and the bridge's real Duplex, but use no keys or
// network sockets. portal.cjs captures the certificate constructor on import.
const require = createRequire(import.meta.url);
mock.method(crypto, 'X509Certificate', function (bytes) {
  return {raw:Buffer.from(bytes), checkHost:name => name === 'stackchan.local'};
});
const { portalBridge, handlePortal, portalUrl } = require('../portal.cjs');
test.after(() => mock.restoreAll());
test.beforeEach(t => {
  t.mock.method(net.Socket.prototype, 'connect', () => { throw new Error('Unexpected network connection'); });
  t.mock.method(tls, 'connect', ({socket}) => {
    socket.setTimeout = socket.ref = socket.unref = () => socket;
    return socket;
  });
});

function board(t, identity = {secure:true, certificate:Uint8Array.of(1)}) {
  const port = new EventEmitter(), requests = [], replies = [], opens = [];
  const send = data => port.emit('message', {data});
  let input = '';
  port.postMessage = ({type, id, bytes}) => {
    if (type === 'portal:identify') {
      if (identity) queueMicrotask(() => send({type:'portal:identity', ...identity}));
      port.emit('identify');
    }
    if (type === 'portal:open') opens.push(id);
    if (type !== 'portal:bytes') return;
    input += Buffer.from(bytes).toString('ascii');
    if (!input.endsWith('\r\n\r\n')) return;
    requests.push(input);
    input = '';
    port.emit('request');
    const headers = replies.shift();
    if (headers === null) return; // Hold a request open until reset.
    const response = ['HTTP/1.1 200 OK', ...headers, 'Content-Length: 2', '', 'ok'].join('\r\n');
    queueMicrotask(() => send({type:'portal:bytes', id, bytes:Buffer.from(response)}));
  };
  const bridge = portalBridge(port);
  t.after(() => bridge.close());
  return {
    requests, opens, port, stop:() => send({type:'stop'}),
    get(replyHeaders = [], headers = {}) {
      replies.push(replyHeaders);
      return handlePortal(new Request(portalUrl+'prompt?lang=en', {headers}), bridge);
    }
  };
}

const session = 'Set-Cookie: __Host-stackchan=example; Secure; HttpOnly; Path=/; SameSite=Strict; Max-Age=60';

test('portal forwards the UI marker and prompt source, keeping session headers private', async t => {
  const a = board(t), b = board(t);
  const first = a.get([session, 'X-Prompt-Source: builtin'], {'X-StackChan':'1', Cookie:'ignored=1'});
  const second = a.get([], {'X-StackChan':'0'});
  const response = await first;
  const options = tls.connect.mock.calls[0].arguments[0];
  assert.equal(options.rejectUnauthorized, true);
  assert.ok(options.checkServerIdentity(options.servername, {raw:Buffer.of(2)}) instanceof Error);
  assert.equal(response.headers.get('X-Prompt-Source'), 'builtin');
  assert.equal(response.headers.has('Set-Cookie'), false);
  assert.equal(await response.text(), 'ok');
  assert.equal((await second).status, 200);
  assert.match(a.requests[0], /^GET \/prompt\?lang=en HTTP\/1\.1\r\n/);
  assert.match(a.requests[0], /^X-StackChan: 1\r$/mi);
  assert.doesNotMatch(a.requests[0], /^Cookie:/mi);
  assert.doesNotMatch(a.requests[1], /^X-StackChan:/mi);
  assert.match(a.requests[1], /^Cookie: __Host-stackchan=example\r$/mi);
  await b.get();
  assert.doesNotMatch(b.requests[0], /^Cookie:/mi);
  await a.get([session.replace('example','').replace('Age=60','Age=0')]);
  await a.get();
  assert.doesNotMatch(a.requests.at(-1), /^Cookie:/mi);
});

test('only secure host-only HttpOnly sessions are relayed', async t => {
  const a = board(t);
  for (const attr of ['Secure', 'HttpOnly', 'Path=/', 'SameSite=Strict']) {
    await a.get([session.replace(attr+'; ', '')]);
  }
  await a.get([session+'; Domain=stackchan.local']);
  await a.get();
  assert.equal(a.requests.length, 6);
  assert.ok(a.requests.every(request => !/^Cookie:/mi.test(request)));
});

test('reset settles pending and queued requests during identification or HTTP', async t => {
  for (const phase of ['identify','request']) {
    const a = board(t, phase === 'identify' ? null : undefined);
    const ready = once(a.port, phase, {signal:AbortSignal.timeout(2000)});
    const requests = [a.get(null), a.get()];
    await ready;
    a.stop();
    for (const response of await Promise.all(requests)) assert.equal(response.status, 503);
    assert.equal((await a.get()).status, 503);
    assert.equal(a.requests.length, phase === 'identify' ? 0 : 1);
  }
});

test('missing board certificate fails closed, while explicit legacy HTTP stays usable', async t => {
  const missing = board(t, {secure:true, certificate:null});
  assert.equal((await missing.get()).status, 503);
  assert.equal(missing.opens.length, 0);
  const legacy = board(t, {secure:false});
  assert.equal((await legacy.get([session])).status, 200);
  assert.equal((await legacy.get()).status, 200);
  assert.doesNotMatch(legacy.requests[1], /^Cookie:/mi);
  assert.equal(tls.connect.mock.callCount(), 0);
});
