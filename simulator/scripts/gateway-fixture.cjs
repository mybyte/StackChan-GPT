// SPDX-License-Identifier: MIT
// Test only. A fake AI gateway, and a separate speech/wake server, for every endpoint the
// firmware can call. It records what each request says about itself. Keys and request bodies
// stay in this process.
const {createServer} = require('node:https');
const {createHash, randomBytes} = require('node:crypto');
const {readFile} = require('node:fs/promises');
const {join} = require('node:path');

// Markers the driver looks for, to show that an answer reached the next request.
const marker = {search:'ZQX-SEARCH', vision:'ZQX-VISION', summary:'ZQX-SUMMARY', recap:'ZQX-RECAP'};

// A square wave, so that virtual speaker output is easy to tell from silence.
function tone(samples) {
  const pcm = Buffer.alloc(samples * 2);
  for (let i = 0; i < samples; i++) pcm.writeInt16LE(i % 32 < 16 ? 5000 : -5000, i * 2);
  return pcm;
}

function webSocket(req, socket, head, onEvent) {
  const accept = createHash('sha1')
    .update(req.headers['sec-websocket-key'] + '258EAFA5-E914-47DA-95CA-C5AB0DC85B11').digest('base64');
  socket.write('HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n' +
    'Sec-WebSocket-Accept: ' + accept + '\r\n\r\n');
  let pending = Buffer.from(head), parts = [];
  const frame = (opcode, data) => {
    if (socket.destroyed || !socket.writable) return;
    const size = data.length;
    const header = size < 126 ? Buffer.from([0x80 | opcode, size]) : Buffer.from([0x80 | opcode, 126, size >> 8, size & 255]);
    socket.write(Buffer.concat([header, data]));
  };
  const send = event => frame(1, Buffer.from(JSON.stringify(event)));
  const read = chunk => {
    pending = Buffer.concat([pending, chunk]);
    while (pending.length >= 2) {
      const fin = pending[0] & 0x80, opcode = pending[0] & 15, masked = pending[1] & 0x80;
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
      const mask = masked ? pending.subarray(at, at + 4) : null;
      if (masked) at += 4;
      if (pending.length < at + size) return;
      const data = Buffer.from(pending.subarray(at, at + size));
      if (mask) for (let i = 0; i < data.length; i++) data[i] ^= mask[i & 3];
      pending = pending.subarray(at + size);
      if (opcode === 8) {
        frame(8, data.subarray(0, 2));
        socket.end();
        return;
      }
      if (opcode === 9) frame(10, data);
      if (opcode > 7) continue;
      parts.push(data);
      if (!fin) continue;
      const text = Buffer.concat(parts).toString();
      parts = [];
      try { onEvent(JSON.parse(text), send); } catch { /* The driver reports what never arrived. */ }
    }
  };
  socket.on('data', read);
  socket.on('error', () => {});
  if (pending.length) read(Buffer.alloc(0));
  return send;
}

module.exports = async function gatewayFixture(directory) {
  const [cert, key] = await Promise.all(['server.crt', 'server.key'].map(file => readFile(join(directory, file))));
  const keys = {main:randomBytes(24).toString('hex'), wake:randomBytes(24).toString('hex')};
  const requests = [], sockets = [];
  // What the driver wants answered next.
  const script = {turn:0, say:'', tools:[], reply:'Done.', usage:undefined, responsesStatus:200, rejectLive:false};

  function record(server, req, route) {
    const header = name => req.headers[name];
    const authorization = header('authorization');
    const entry = {
      server, route, method:req.method, url:req.url,
      client:header('x-client-id'), conversation:header('x-conversation-id'),
      predecessor:header('x-predecessor-conversation-id'),
      auth:authorization === undefined ? 'none' : authorization === 'Bearer ' + keys.main ? 'main'
        : authorization === 'Bearer ' + keys.wake ? 'wake' : 'other',
      affinity:header('x-session-affinity'), problems:[]
    };
    requests.push(entry);
    return entry;
  }
  const expect = (entry, name, ok) => { if (!ok) entry.problems.push(name); };

  function chat(entry, request) {
    const {messages} = request;
    const last = messages.at(-1);
    const text = typeof last.content === 'string' ? last.content : '';
    expect(entry, 'model', typeof request.model === 'string' && request.model.length > 0);
    expect(entry, 'system prompt first', messages[0]?.role === 'system');
    const message = content => ({choices:[{message:{role:'assistant', content}, finish_reason:'stop'}]});
    if (text.startsWith('This is an automatic request from the device')) {
      entry.route = text.includes('this conversation is over') ? 'recap' : 'summary';
      return message(entry.route === 'recap' ? marker.recap + ' We talked about robots.'
        : marker.summary + ' We talked about robots.');
    }
    if (messages.some(m => Array.isArray(m.content))) {
      entry.route = 'vision';
      const image = messages.flatMap(m => Array.isArray(m.content) ? m.content : [])
        .find(part => part.type === 'image_url')?.image_url.url ?? '';
      expect(entry, 'JPEG photo', image.startsWith('data:image/jpeg;base64,/9j/'));
      return message(marker.vision + ' A dark room.');
    }
    // These two belong only to chat requests.
    expect(entry, 'prompt_cache_key is the client', request.prompt_cache_key === entry.client);
    expect(entry, 'x-session-affinity is the client', entry.affinity === entry.client);
    if (messages.some(m => m.role === 'system' && String(m.content).startsWith('Device event:'))) {
      entry.route = 'announcement';
      return message('Your gateway timer finished.');
    }
    const asked = messages.map(m => m.role).lastIndexOf('user');
    entry.toolResults = messages.slice(asked + 1).filter(m => m.role === 'tool').map(m => m.content);
    entry.history = JSON.stringify(messages.slice(1, asked));
    if (!entry.toolResults.length && script.tools.length) {
      expect(entry, 'tools offered', script.tools.every(t => request.tools?.some(o => o.function.name === t.name)));
      return {choices:[{finish_reason:'tool_calls', message:{role:'assistant', content:null,
        tool_calls:script.tools.map((t, i) => ({id:'call_' + script.turn + '_' + i, type:'function',
          function:{name:t.name, arguments:JSON.stringify(t.args)}}))}}]};
    }
    return {...message(script.reply), usage:script.usage};
  }

  function searched(entry, request) {
    expect(entry, 'model', typeof request.model === 'string' && request.model.length > 0);
    expect(entry, 'not stored', request.store === false);
    expect(entry, 'hosted web_search tool', request.tools?.length === 1 && request.tools[0].type === 'web_search');
    expect(entry, 'search required', request.tool_choice === 'required');
    expect(entry, 'query', typeof request.input === 'string' && request.input.length > 0);
    expect(entry, 'instructions', typeof request.instructions === 'string');
    const answer = marker.search + ' Robots learned to wave. Example News, today.';
    return {status:'completed', output:[
      {type:'web_search_call', status:'completed', action:{type:'search', query:request.input}},
      {type:'message', role:'assistant', status:'completed', content:[{type:'output_text', text:answer,
        annotations:[{type:'url_citation', url:'https://example.com/robots', title:'Robots', start_index:0,
          end_index:marker.search.length}]}]}
    ]};
  }

  function answer(server, req, body, res) {
    const send = (data, status = 200) => {
      const buffer = Buffer.from(JSON.stringify(data));
      res.writeHead(status, {'Content-Type':'application/json', 'Content-Length':buffer.length}).end(buffer);
    };
    const path = req.url.split('?')[0].replace(/^\/(talktome\/)?v1/, '');
    if (req.method === 'HEAD') {
      record(server, req, 'head');
      return res.end();
    }
    if (path === '/models') {
      record(server, req, 'models');
      return send({object:'list', data:[{id:'gpt-4o-mini', object:'model'}]});
    }
    if (path === '/audio/transcriptions') {
      const wake = req.url.endsWith('?match_speakers=true');
      const entry = record(server, req, wake ? 'wake-transcription' : 'transcription');
      const riff = body.indexOf('RIFF');
      expect(entry, 'multipart', /^multipart\/form-data; boundary=/.test(req.headers['content-type'] || ''));
      expect(entry, 'model', body.includes('name="model"'));
      expect(entry, '16 kHz mono WAV', riff > 0 && body.readUInt16LE(riff + 22) === 1 &&
        body.readUInt32LE(riff + 24) === 16000);
      return send({text:wake ? 'Hey Bender' : script.say});
    }
    let request;
    try { request = JSON.parse(body); } catch { request = {}; }
    if (path === '/audio/speech') {
      const entry = record(server, req, 'speech');
      entry.input = request.input;
      expect(entry, 'PCM stream', request.response_format === 'pcm' && request.stream_format === 'audio');
      expect(entry, 'model and voice', Boolean(request.model && request.voice));
      const pcm = tone(14400);
      res.writeHead(200, {'Content-Type':'application/octet-stream', 'Content-Length':pcm.length});
      return res.end(pcm);
    }
    if (path === '/responses') {
      const entry = record(server, req, 'responses');
      entry.status = script.responsesStatus;
      const data = searched(entry, request);
      if (script.responsesStatus !== 200) return send({error:{message:'Temporary search failure'}}, script.responsesStatus);
      return send(data);
    }
    if (path === '/chat/completions' && Array.isArray(request.messages)) {
      return send(chat(record(server, req, 'chat'), request));
    }
    record(server, req, 'unknown').problems.push('unexpected endpoint');
    send({error:{message:'Unexpected request'}}, 404);
  }

  // GPT-Live (/live/sessions) and Realtime (/realtime) share one conversation script.
  function upgrade(server, req, socket, head) {
    const realtime = req.url.includes('/realtime?');
    const entry = record(server, req, realtime ? 'realtime' : /\/live\/sessions$/.test(req.url) ? 'live' : 'unknown');
    if (!realtime && script.rejectLive) {
      entry.rejected = true;
      socket.end('HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\nConnection: close\r\n\r\n');
      return;
    }
    const live = {entry, turn:0, outputs:[], closed:false, turns:0};
    sockets.push(live);
    socket.on('close', () => { live.closed = true; });
    const audio = tone(4800).toString('base64');
    const reply = send => {
      for (let i = 0; i < 3; i++) send({type:realtime ? 'response.output_audio.delta' : 'session.output_audio.delta', delta:audio});
      send({type:realtime ? 'response.output_audio_transcript.delta' : 'session.output_transcript.delta',
        delta:script.reply});
      if (realtime) send({type:'response.done', response:{status:'completed'}});
    };
    // One model turn: hear the user, then either call the scripted tool or answer.
    const hear = send => {
      live.turn = script.turn;
      live.turns++;
      send(realtime ? {type:'conversation.item.input_audio_transcription.completed', transcript:script.say}
        : {type:'session.input_transcript.delta', delta:script.say});
      const [tool] = script.tools;
      if (!tool) return reply(send);
      const call = {type:'function_call', call_id:'live_' + script.turn, name:tool.name,
        arguments:JSON.stringify(tool.args)};
      if (realtime) {
        send({...call, type:'response.function_call_arguments.done'});
        send({type:'response.done', response:{status:'completed'}});
      } else {
        send({type:'session.delegation.created'});
        send({type:'response.event', event:{type:'response.output_item.done', item:call}});
        send({type:'response.event', event:{type:'response.completed'}});
      }
    };
    const send = webSocket(req, socket, head, (event, send) => {
      if (event.type === 'session.start') {
        const hosted = event.session.delegation?.responses?.tools?.some(t => t.type === 'web_search');
        expect(entry, 'delegates to Responses with hosted web search', hosted);
        live.instructions = event.session.instructions;
        send({type:'session.started'});
      } else if (event.type === 'session.update' && event.session.type === 'realtime') {
        expect(entry, 'tools offered', event.session.tools?.some(t => t.name === 'self__web__search'));
        live.instructions = event.session.instructions;
        send({type:'session.updated'});
      } else if (event.type === 'session.input_audio.append') {
        const heard = Buffer.from(event.audio, 'base64').some(byte => byte);
        if (heard && live.turn !== script.turn) hear(send);
      } else if (event.type === 'response.create') {
        if (realtime && live.turn !== script.turn) hear(send);
        else if (live.outputs.length) reply(send);
      } else if (event.type === 'response.item.create' || event.type === 'conversation.item.create') {
        live.outputs.push(event.item.output);
      }
    });
    if (realtime) send({type:'session.created'});
  }

  async function endpoint(name, hostname, basePath) {
    const server = createServer({cert, key}, (req, res) => {
      const chunks = [];
      let size = 0;
      req.on('data', chunk => {
        size += chunk.length;
        if (size > 1024 * 1024) return req.destroy();
        chunks.push(chunk);
      });
      req.on('end', () => {
        try { answer(name, req, Buffer.concat(chunks, size), res); }
        catch { record(name, req, 'unknown').problems.push('fixture error'); res.writeHead(500).end(); }
      });
    });
    const open = new Set();
    server.on('connection', socket => {
      open.add(socket);
      socket.on('close', () => open.delete(socket));
    });
    server.on('upgrade', (req, socket, head) => upgrade(name, req, socket, head));
    await new Promise((resolve, reject) => {
      server.once('error', reject);
      server.listen(0, '127.0.0.1', resolve);
    });
    const port = server.address().port;
    return {port, url:`https://${hostname}:${port}${basePath}`, model:hostname.split('.')[0], key:keys[name],
      close:() => { server.close(); for (const socket of open) socket.destroy(); }};
  }

  const main = await endpoint('main', 'main-fixture.invalid', '/v1');
  let wake;
  try {
    wake = await endpoint('wake', 'wake-fixture.invalid', '/talktome/v1');
  } catch (error) {
    main.close();
    throw error;
  }
  return {main, wake, ports:[main.port, wake.port], requests, sockets, script, marker,
    close:() => { main.close(); wake.close(); }};
};
