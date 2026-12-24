const http = require('node:http');
const tls = require('node:tls');
const { X509Certificate } = require('node:crypto');
const { Duplex } = require('node:stream');

const portalUrl = 'stackchan-config://portal/';
const maxBody = 1024 * 1024;
const maxReply = 4 * maxBody;

const hostname = 'stackchan.local';

// Each bridge belongs to exactly one boot. Neither traffic nor the board's
// trust anchor is shared with the host's network or other simulator profiles.
function portalBridge(port) {
  let nextId = 0, closed = false;
  let identity, certificate, session;
  let tail = Promise.resolve();
  const sockets = new Map();
  const agent = new http.Agent({keepAlive:true, maxSockets:1});
  agent.createConnection = connect;
  // The virtual transport has no OS TCP keepalive to configure.
  agent.keepSocketAlive = socket => !!certificate && !socket.destroyed;
  function identify() {
    if (!identity) {
      identity = Promise.withResolvers();
      port.postMessage({type:'portal:identify'});
      const current = identity;
      const timer = setTimeout(() => {
        if (identity === current) identity = undefined;
        current.reject(new Error('identity'));
      }, 20000);
      current.promise.then(() => clearTimeout(timer), () => clearTimeout(timer));
    }
    return identity.promise;
  }
  function connect() {
    if (closed || sockets.size >= 8) throw new Error();
    const id = ++nextId;
    const socket = new Duplex({
      read() {},
      write(bytes, _encoding, done) {
        port.postMessage({type:'portal:bytes', id, bytes:Uint8Array.from(bytes)});
        done();
      },
      destroy(error, done) {
        sockets.delete(id);
        if (!closed) port.postMessage({type:'portal:close', id});
        done(error);
      }
    });
    sockets.set(id,socket);
    port.postMessage({type:'portal:open', id});
    if (!certificate) return socket; // Older, HTTP-only custom firmware
    try {
      // The board issues a single end-entity certificate, not a CA chain.
      // Accept that leaf as the trust anchor and require an exact match.
      const secure = tls.connect({
        socket, ca:certificate.toString(), servername:hostname,
        rejectUnauthorized:true, allowPartialTrustChain:true,
        checkServerIdentity(name, peer) {
          if (!certificate.raw.equals(peer.raw)) return new Error('identity');
          return tls.checkServerIdentity(name, peer);
        }
      });
      secure.once('close', () => socket.destroy());
      return secure;
    } catch (error) {
      socket.destroy();
      throw error;
    }
  }
  function close() {
    closed = true;
    session = undefined;
    identity?.reject(new Error());
    agent.destroy();
    for (const socket of sockets.values()) socket.destroy();
  }
  port.on('message', ({data}) => {
    if (data?.type === 'stop') return close();
    if (data?.type === 'portal:identity' && identity && !closed) {
      try {
        if (data.secure) {
          const cert = new X509Certificate(data.certificate);
          if (!cert.checkHost(hostname)) throw new Error();
          certificate = cert;
        }
        identity.resolve();
      } catch {
        identity.reject(new Error('identity'));
        identity = undefined;
      }
      return;
    }
    const socket = sockets.get(data?.id);
    if (!socket) return;
    if (data.type === 'portal:bytes' && data.bytes instanceof Uint8Array) socket.push(data.bytes);
    if (data.type === 'portal:end') {
      if (data.abort) socket.destroy();
      else socket.push(null);
    }
  });
  port.once('close', close);
  async function send(options) {
    if (closed) throw new Error();
    options.signal.throwIfAborted();
    await identify();
    options.signal.throwIfAborted();
    const cookie = certificate && session?.expires > Date.now() ? session.cookie : undefined;
    const response = await requestFirmware(agent, {...options, cookie, host:certificate ? hostname : '192.168.4.2'});
    // The isolated custom scheme has no HTTPS cookie store. Keep only the
    // firmware's host-only HttpOnly session here, never in the renderer.
    if (certificate && !closed) {
      for (const line of response.cookies ?? []) {
        const [pair, ...attributes] = line.split(/;\s*/);
        const attrs = new Set(attributes.map(a => a.toLowerCase()));
        if (!/^__Host-stackchan=[a-zA-Z0-9]*$/.test(pair) ||
            !['secure','httponly','samesite=strict','path=/'].every(a => attrs.has(a)) ||
            attributes.some(a => /^domain=/i.test(a))) continue;
        const age = Number(attributes.find(a => /^max-age=/i.test(a))?.slice(8));
        session = age > 0 && !pair.endsWith('=') ?
          {cookie:pair, expires:Date.now()+1000*Math.min(1800,age)} : undefined;
      }
    }
    return response;
  }
  // The ESP-IDF HTTPS server handles requests on a single task. In particular
  // the config, NVS and prompt requests can arrive at the same time.
  function request(options) {
    const next = tail.then(() => send(options));
    tail = next.catch(() => {});
    return next;
  }
  return {request, close};
}

function requestFirmware(agent, {method, path, body, contentType, marker, cookie, host, signal}) {
  return new Promise((resolve, reject) => {
    const request = http.request({
      host, method, path, signal, agent,
      headers:{
        ...(marker === '1' ? {'X-StackChan':'1'} : {}),
        ...(cookie ? {Cookie:cookie} : {}),
        ...(body ? {'Content-Length':body.length,'Content-Type':contentType} : {})
      }
    }, response => {
      const chunks = [];
      let length = 0;
      response.on('data', chunk => {
        length += chunk.length;
        if (length > maxReply) {
          reject(new Error());
          response.destroy();
          request.destroy();
        } else chunks.push(chunk);
      });
      response.on('error', reject);
      response.on('end', () => resolve({
        status:response.statusCode,
        contentType:response.headers['content-type'],
        cookies:response.headers['set-cookie'],
        source:response.headers['x-prompt-source'],
        body:Buffer.concat(chunks,length)
      }));
    });
    request.on('error', reject);
    request.on('close', () => {
      // An interrupted stream can close without a complete HTTP response.
      reject(new Error());
    });
    request.end(body);
  });
}

const headers = {
  'Cache-Control':'no-store',
  'X-Content-Type-Options':'nosniff',
  'Content-Security-Policy':"default-src 'none'; script-src 'self' 'unsafe-inline'; style-src 'self' 'unsafe-inline'; connect-src 'self'; img-src 'self' data:; font-src 'self'; form-action 'self'; frame-ancestors 'none'; base-uri 'none'"
};

async function handlePortal(request, bridge) {
  if (!request.url.startsWith(portalUrl)) return new Response(null,{status:404});
  if (!['GET','HEAD','POST'].includes(request.method)) return new Response(null,{status:405});
  const url = new URL(request.url);
  if (request.method === 'GET' && url.pathname === '/_connecting') {
    return new Response(`<!doctype html><meta charset="utf-8"><title>StackChan-Konfiguration</title>
      <style>body{display:grid;place-content:center;height:90vh;font:16px system-ui;color:#26206a}
      progress{width:100%;accent-color:#534ea1}</style>
      <p role="status">Verbindung mit dem virtuellen StackChan wird aufgebaut …</p><progress></progress>
      <script>window.onload = () => location.replace('/')</script>`, {
      headers:{...headers,'Content-Type':'text/html; charset=utf-8'}
    });
  }
  try {
    let body;
    if (request.body) {
      const chunks = [];
      let size = 0;
      const reader = request.body.getReader();
      for (;;) {
        const {done,value} = await reader.read();
        if (done) break;
        size += value.byteLength;
        if (size > maxBody) {
          await reader.cancel();
          return new Response(null,{status:413});
        }
        chunks.push(value);
      }
      body = Buffer.concat(chunks,size);
    }
    const reply = await bridge.request({
      method:request.method, path:url.pathname + url.search, body,
      marker:request.headers.get('X-StackChan'),
      contentType:request.headers.get('Content-Type') || 'application/octet-stream',
      signal:AbortSignal.any([request.signal, AbortSignal.timeout(60000)])
    });
    if (reply.status >= 300 && reply.status < 400 && reply.status !== 304) throw new Error();
    const noBody = request.method === 'HEAD' || [204,205,304].includes(reply.status);
    return new Response(noBody ? null : reply.body,{
      status:reply.status, headers:{...headers,'Content-Type':reply.contentType || 'application/octet-stream',
        ...(reply.source ? {'X-Prompt-Source':reply.source} : {})}
    });
  } catch {
    return new Response(`<!doctype html><meta charset="utf-8"><title>StackChan-Konfiguration</title>
      <style>body{font:16px system-ui;margin:3rem auto;max-width:38rem;padding:0 1rem}a{color:#204aaa}</style>
      <h1>Konfigurationsportal nicht erreichbar</h1>
      <p>Lass die Emulation laufen und warte auf die WLAN-Verbindung. Über Settings → Agent.ai auf dem StackChan-Display kannst du den Webserver der Firmware starten.</p>
      <p><a href="/_connecting">Erneut versuchen</a></p>`,{
      status:503,headers:{...headers,'Content-Type':'text/html; charset=utf-8'}
    });
  }
}

module.exports = {portalBridge, handlePortal, portalUrl};
