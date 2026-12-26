// SPDX-License-Identifier: MIT
// A pair of local OpenAI-compatible test services for an isolated emulator.
const {createServer} = require('node:https');
const {randomBytes} = require('node:crypto');
const {readFile} = require('node:fs/promises');
const {join} = require('node:path');

const uuid = /^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/;

async function endpoint(options, hostname, timers = false) {
  const key = randomBytes(24).toString('hex');
  const model = hostname.split('.')[0];
  const basePath = model === 'wake-fixture' ? '/talktome/v1' : '/v1';
  const stats = {
    uploads:0, verified:0, connections:0, validChecks:0,
    status:200, transcript:'Hey Bender', requireKey:true, invalid:[]
  };
  const timer = timers && require('./timer-smoke.cjs').fixture();
  const server = createServer(options, (req, res) => {
    if (req.method === 'HEAD') {
      stats.connections++;
      const expected = model === 'wake-fixture' ? basePath + '?match_speakers=true' : basePath;
      if (req.url === expected && req.headers.authorization === undefined) stats.validChecks++;
      res.end();
      return;
    }
    stats.uploads++;
    const chunks = [];
    let size = 0;
    req.on('data', chunk => {
      size += chunk.length;
      if (size > (timer ? 512 : 128) * 1024) return req.destroy();
      chunks.push(chunk);
    });
    req.on('end', () => {
      const body = Buffer.concat(chunks, size);
      const identity = {client:req.headers['x-client-id'], conversation:req.headers['x-conversation-id'],
        predecessor:req.headers['x-predecessor-conversation-id']};
      if (timer) {
        if (req.method !== 'POST' || req.headers.authorization !== 'Bearer ' + key) {
          res.writeHead(400).end();
          return;
        }
        timer.identities.push(identity);
        return timer.respond(req.url, body, res);
      }
      const offset = body.indexOf('RIFF');
      const checks = {
        route:req.method === 'POST' && req.url === basePath + '/audio/transcriptions?match_speakers=true',
        credential:stats.requireKey ? req.headers.authorization === 'Bearer ' + key
                                    : req.headers.authorization === undefined,
        multipart:/^multipart\/form-data; boundary=/.test(req.headers['content-type'] || ''),
        identity:uuid.test(identity.client) && uuid.test(identity.conversation),
        model:body.includes('name="model"\r\n\r\n' + model + '\r\n'),
        wav:offset >= 0 && size >= offset + 44 && body.toString('ascii', offset + 8, offset + 12) === 'WAVE' &&
          body.readUInt16LE(offset + 22) === 1 && body.readUInt32LE(offset + 24) === 16000 &&
          body.readUInt16LE(offset + 34) === 16 && body.readUInt32LE(offset + 40) <= 89600 &&
          body.readUInt32LE(offset + 40) >= 32000
      };
      stats.invalid = Object.keys(checks).filter(name => !checks[name]);
      const valid = !stats.invalid.length;
      if (valid) stats.verified++;
      const response = JSON.stringify({text:stats.transcript});
      const framing = model === 'main-fixture' ? {'Content-Length':Buffer.byteLength(response)}
                                               : {'Transfer-Encoding':'chunked'};
      res.writeHead(valid ? stats.status : 400, {'Content-Type':'application/json', ...framing});
      res.end(response);
    });
  });
  await new Promise((resolve, reject) => {
    server.once('error', reject);
    server.listen(0, '127.0.0.1', resolve);
  });
  const port = server.address().port;
  return {port, url:`https://${hostname}:${port}${basePath}`, model, key, stats, timer, close:() => server.close()};
}

module.exports = async function transcriptionFixture(directory, timers = false) {
  const [cert, key] = await Promise.all(['server.crt','server.key'].map(file => readFile(join(directory, file))));
  const main = await endpoint({cert,key}, 'main-fixture.invalid', timers);
  let wake;
  try {
    wake = await endpoint({cert,key}, 'wake-fixture.invalid');
  } catch (error) {
    main.close();
    throw error;
  }
  return {main, wake, ports:[main.port,wake.port], close:() => {main.close(); wake.close();}};
};
