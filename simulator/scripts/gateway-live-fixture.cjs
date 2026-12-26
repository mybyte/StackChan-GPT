// SPDX-License-Identifier: MIT
// Test only. Relay the emulated robot to a real gateway. The guest gets a throwaway key; the
// relay swaps in the real one, which stays in this process, and records each request's outcome.
// A second, plain TCP relay lets the firmware do TLS with the gateway itself.
const https = require('node:https');
const net = require('node:net');
const tls = require('node:tls');
const {randomBytes} = require('node:crypto');
const {readFile} = require('node:fs/promises');
const {join} = require('node:path');

// Which of the firmware's uses of an endpoint a request is.
function classify(method, path, body) {
  if (method === 'HEAD') return 'head';
  if (path.startsWith('/audio/transcriptions'))
    return path.includes('match_speakers=true') ? 'wake-transcription' : 'transcription';
  if (path === '/audio/speech') return 'speech';
  if (path === '/responses') return 'responses';
  if (path === '/models') return 'models';
  if (path !== '/chat/completions') return 'other';
  let messages = [];
  try { messages = JSON.parse(body).messages; } catch { /* The gateway will say what is wrong. */ }
  const last = messages.at(-1)?.content;
  if (typeof last === 'string' && last.startsWith('This is an automatic request from the device'))
    return last.includes('this conversation is over') ? 'recap' : 'summary';
  if (messages.some(m => Array.isArray(m.content))) return 'vision';
  if (messages.some(m => m.role === 'system' && String(m.content).startsWith('Device event:'))) return 'announcement';
  return 'chat';
}

// What the gateway answered, in a few words.
function describe(route, status, body) {
  let data;
  try { data = JSON.parse(body); } catch { return status >= 300 ? body.toString() : body.length + ' bytes'; }
  if (status >= 300) return data.error?.message ?? JSON.stringify(data);
  if (route.endsWith('transcription')) return data.text ?? '';
  if (route === 'responses') return (data.output || []).map(o => o.type).join('+') + ' ' + (data.status || '');
  if (route === 'models') return (data.data || []).map(m => m.id).join(', ');
  const message = data.choices?.[0]?.message;
  const calls = message?.tool_calls?.map(c => c.function?.name).join(', ');
  return (calls ? 'calls ' + calls : message?.content ?? '') +
    (data.usage ? ' [' + data.usage.total_tokens + ' tokens]' : '');
}

module.exports = async function gatewayLiveFixture(directory, gatewayUrl, keyFile) {
  const [cert, serverKey] = await Promise.all(['server.crt', 'server.key'].map(f => readFile(join(directory, f))));
  const upstream = new URL(gatewayUrl);
  if (upstream.protocol !== 'https:') throw new Error('The gateway URL must use HTTPS');
  const base = upstream.pathname.replace(/\/+$/, '');
  const host = upstream.hostname, port = Number(upstream.port || 443);
  const key = (await readFile(keyFile, 'utf8')).trim();
  const guestKey = randomBytes(24).toString('hex');
  const requests = [];
  const scrub = text => String(text).split(key).join('<key>').replace(/\s+/g, ' ').trim().slice(0, 140);
  const outgoing = (name, value) => name.toLowerCase() === 'host' ? upstream.host
    : name.toLowerCase() === 'authorization' && value === 'Bearer ' + guestKey ? 'Bearer ' + key : value;

  function record(req, route) {
    const header = name => req.headers[name];
    const entry = {
      route, method:req.method, path:req.url, status:0, note:'', events:[],
      client:header('x-client-id'), conversation:header('x-conversation-id'),
      predecessor:header('x-predecessor-conversation-id')
    };
    requests.push(entry);
    return entry;
  }

  function relay(req, res) {
    const chunks = [];
    req.on('data', chunk => chunks.push(chunk));
    req.on('end', () => {
      const body = Buffer.concat(chunks);
      const path = req.url.replace(/^\/v1/, '');
      const entry = record(req, classify(req.method, path, body));
      const headers = Object.fromEntries(Object.entries(req.headers).map(([n, v]) => [n, outgoing(n, v)]));
      if (body.length) {
        delete headers['transfer-encoding'];
        headers['content-length'] = body.length;
      }
      const out = https.request({host, port, method:req.method, path:base + path, headers}, reply => {
        entry.status = reply.statusCode;
        res.writeHead(reply.statusCode, reply.headers);
        const kept = [];
        let size = 0;
        reply.on('data', chunk => {
          size += chunk.length;
          if (size <= 256 * 1024) kept.push(chunk);
        });
        reply.on('end', () => {
          entry.note = entry.route === 'speech' && reply.statusCode < 300
            ? size + ' bytes of ' + (reply.headers['content-type'] || 'audio')
            : scrub(describe(entry.route, reply.statusCode, Buffer.concat(kept)));
        });
        reply.pipe(res);
      });
      out.on('error', error => {
        entry.status = 'unreachable';
        entry.note = error.code || 'error';
        if (!res.headersSent) res.writeHead(502);
        res.end();
      });
      out.end(body);
    });
  }

  function upgrade(req, socket, head) {
    const path = req.url.replace(/^\/v1/, '');
    const entry = record(req, path.startsWith('/realtime') ? 'realtime' : path.startsWith('/live') ? 'live' : 'other');
    const up = tls.connect({host, port, servername:host}, () => {
      let request = 'GET ' + base + path + ' HTTP/1.1\r\n';
      for (let i = 0; i < req.rawHeaders.length; i += 2)
        request += req.rawHeaders[i] + ': ' + outgoing(req.rawHeaders[i], req.rawHeaders[i + 1]) + '\r\n';
      up.write(request + '\r\n');
      up.write(head);
      socket.pipe(up);
    });
    // Watch the gateway's side for the handshake status and the kinds of events it sends.
    let pending = Buffer.alloc(0), switched = false;
    up.on('data', chunk => {
      socket.write(chunk);
      pending = Buffer.concat([pending, chunk]);
      if (!switched) {
        const end = pending.indexOf('\r\n\r\n');
        if (end < 0) return;
        entry.status = Number(pending.toString('latin1', 9, 12));
        if (entry.status !== 101) entry.note ||= scrub(pending.toString('utf8', end + 4));
        switched = true;
        pending = pending.subarray(end + 4);
      }
      if (entry.status !== 101) return;
      while (pending.length >= 2) {
        let size = pending[1] & 127, at = 2;
        if (size === 126) {
          if (pending.length < 4) return;
          size = pending.readUInt16BE(2);
          at = 4;
        } else if (size === 127) {
          if (pending.length < 10) return;
          size = Number(pending.readBigUInt64BE(2));
          at = 10;
        }
        if (pending.length < at + size) return;
        const opcode = pending[0] & 15;
        const data = pending.subarray(at, at + size);
        pending = pending.subarray(at + size);
        if (opcode !== 1) continue;
        try {
          const event = JSON.parse(data);
          if (!entry.events.includes(event.type)) entry.events.push(event.type);
          if (event.error) entry.note = scrub(event.error.message || JSON.stringify(event.error));
        } catch { /* A fragmented event. */ }
      }
    });
    up.on('end', () => socket.end());
    up.on('error', error => {
      entry.status ||= 'unreachable';
      entry.note ||= error.code || 'error';
      socket.destroy();
    });
    socket.on('error', () => up.destroy());
    socket.on('close', () => up.destroy());
  }

  // A spoken test phrase from the gateway's own speech endpoint: 24 kHz mono PCM16.
  function synthesize(text) {
    const body = Buffer.from(JSON.stringify({model:'tts-1', voice:'alloy', input:text, response_format:'pcm'}));
    return new Promise((resolve, reject) => {
      const headers = {authorization:'Bearer ' + key, 'content-type':'application/json', 'content-length':body.length};
      const out = https.request({host, port, method:'POST', path:base + '/audio/speech', headers}, reply => {
        const chunks = [];
        reply.on('data', chunk => chunks.push(chunk));
        reply.on('end', () => reply.statusCode === 200 ? resolve(Buffer.concat(chunks))
          : reject(new Error('test speech: HTTP ' + reply.statusCode)));
      });
      out.on('error', reject);
      out.end(body);
    });
  }

  const open = new Set();
  const track = server => server.on('connection', socket => {
    open.add(socket);
    socket.on('close', () => open.delete(socket));
  });
  const listen = server => new Promise((resolve, reject) => {
    server.once('error', reject);
    server.listen(0, '127.0.0.1', () => resolve(server.address().port));
  });
  const server = https.createServer({cert, key:serverKey}, relay);
  server.on('upgrade', upgrade);
  const passThrough = net.createServer(client => {
    const up = net.connect(port, host);
    client.on('error', () => up.destroy());
    up.on('error', () => client.destroy());
    client.pipe(up);
    up.pipe(client);
  });
  track(server);
  track(passThrough);
  const relayPort = await listen(server);
  const passPort = await listen(passThrough);

  return {
    driver:'./gateway-live-smoke.cjs',
    main:{url:`https://main-fixture.invalid:${relayPort}/v1`, key:guestKey, model:'whisper-1'},
    // The emulator's DNS answers every name with this relay, so the name only matters to TLS.
    direct:name => `https://${name || host}:${passPort}${base}`,
    ports:[relayPort, passPort], requests, synthesize,
    close:() => {
      server.close();
      passThrough.close();
      for (const socket of open) socket.destroy();
    }
  };
};
