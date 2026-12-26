// SPDX-License-Identifier: MIT
// Test only. The firmware runs unmodified with the same loopback trust setup
// as the wake transcription test. No guest logs, request bodies or keys leave it.
const assert = require('node:assert/strict');
const {setTimeout: delay} = require('node:timers/promises');

const tool = 'self__robot__create_reminder';
const plans = [
  [['Test tea', 12], ['Test bread', 14], ['Test oven', 52]],
  [['Test stretch', 6], ['Test water', 9], ['Test break', 18]],
];

exports.fixture = function fixture() {
  const calls = [], events = [], speech = [], identities = [];
  let uploads = 0, error = false;
  const probe = {respond, calls, events, speech, identities, starts:[], get uploads() {return uploads;}, get error() {return error;}};
  probe.now = () => probe.restartTime ?? Date.now();
  async function respond(url, body, res) {
    const json = (data, status = 200) => {
      const buf = Buffer.from(JSON.stringify(data));
      res.writeHead(status, {'Content-Type':'application/json','Content-Length':buf.length}).end(buf);
    };
    const chat = message => json({choices:[{message:{role:'assistant', ...message},
      finish_reason:message.tool_calls ? 'tool_calls' : 'stop'}]});
    try {
      if (url === '/v1/audio/transcriptions') {
        const pos = body.indexOf('RIFF');
        assert.ok(pos > 0 && body.readUInt32LE(pos + 24) === 16000);
        const size = body.readUInt32LE(pos + 40);
        assert.ok(size >= 5760 && size <= 384000);
        uploads++;
        return json({text:'Set the test timers.'});
      }
      const request = JSON.parse(body);
      if (url === '/v1/audio/speech') {
        assert.equal(request.response_format, 'pcm');
        speech.push(request.input);
        // Long, easily counted PCM16 signals distinguish full and cut-off replies.
        const duration = request.input === 'Talking.' ? 12 : /stretch|break/.test(request.input) ? 5 : 1;
        const halfPeriod = 12 + speech.length;
        const pcm = Buffer.alloc(48000 * duration);
        for (let i = 0; i < pcm.length / 2; i++) pcm.writeInt16LE(i % (2 * halfPeriod) < halfPeriod ? 5000 : -5000, 2 * i);
        res.writeHead(200, {'Content-Type':'application/octet-stream','Content-Length':pcm.length});
        return res.end(pcm);
      }
      assert.equal(url, '/v1/chat/completions');
      const {messages, tools} = request;
      const deviceEvents = messages.filter(m => m.role === 'system' && m.content.startsWith('Device event:'));
      assert.ok(deviceEvents.length <= 1);
      const [event] = deviceEvents;
      if (event) {
        assert.ok(!tools && event.content.includes('notify the user'));
        const timers = JSON.parse(event.content.split('\n').at(-1));
        for (const t of timers) {
          const known = calls.flat().find(c => c.id === t.id);
          assert.ok(known && known.message === t.message && t.duration_ms === known.duration * 1000 && !t.repeat);
        }
        const names = timers.map(t => t.message);
        const previous = messages.filter(m => m.role === 'assistant').map(m => m.content);
        events.push({timers, names, previous});
        if (names.includes('Test oven') && events.filter(e => e.names.includes('Test oven')).length === 1)
          return json({error:{message:'Temporary test failure'}}, 503);
        const lead = timers[0].missed_count ? 'You missed ' : 'Finished ';
        return chat({content:lead + names.join(' and ') + '.'});
      }
      const results = messages.filter(m => m.role === 'tool');
      if (results.length) {
        if (!calls.length) {
          const prefix = 'Current local date and time: ';
          const clock = messages.find(m => m.role === 'system' && m.content.startsWith(prefix));
          probe.createdAt = Date.parse(clock.content.slice(prefix.length).trim());
          assert.ok(Number.isFinite(probe.createdAt));
        }
        const plan = plans[calls.length];
        assert.equal(results.length, plan.length);
        const timers = results.map((m, i) => {
          const {result} = JSON.parse(m.content);
          assert.equal(result.isError, false);
          const id = Number(result.content[0].text);
          assert.ok(Number.isInteger(id) && id > 0);
          return {id, message:plan[i][0], duration:plan[i][1]};
        });
        calls.push(timers);
        return chat({content:calls.length === 1 ? 'Timers set.' : 'Talking.'});
      }
      assert.ok(tools.some(t => t.function.name === tool));
      // Bound the timer creation instant between this request and the tool results.
      probe.starts.push(await probe.clock());
      return chat({content:null, tool_calls:plans[calls.length].map(([message,duration_seconds], i) => ({
        id:'call_' + i, type:'function', function:{name:tool, arguments:JSON.stringify({message,duration_seconds,repeat:false})}
      }))});
    } catch {
      error = true;
      if (!res.headersSent) json({error:{message:'Unexpected timer request'}}, 400);
    }
  }
  return probe;
};

// Run inside the disposable renderer. Observe real virtual amplifier samples
// before host muting. Inject test PCM at the same boundary as the microphone.
async function attach() {
  const {Emulator} = await import('stackchan://desktop/emu/emulator.js');
  const receive = Emulator.prototype.receive;
  const test = window.timerTest = {audio:[], mic:24000, transitions:[]};
  let sign = 0, width = 0, previous = 0, streak = 0;
  Emulator.prototype.receive = function(data) {
    test.board = this;
    if (data.type === 'body') {
      test.ms = data.guestMs;
      if (test.state !== data.dialogue) {
        test.state = data.dialogue;
        test.transitions.push(test.state);
      }
    }
    if (data.type === 'media') {
      const {type, bytes, rate} = data.data;
      if (type === 'micRate') test.mic = rate;
      if (type === 'speaker' && bytes?.length && rate) {
        const pcm = new Int16Array(bytes.buffer, bytes.byteOffset, bytes.length / 2);
        // Each response has a distinct square-wave period. Require consecutive
        // equal runs to exclude the boot chime, UI sounds and silence.
        for (const sample of pcm) {
          const polarity = Math.abs(sample) < 100 ? 0 : Math.sign(sample);
          if (sign === polarity) { width++; continue; }
          streak = sign && width === previous ? streak + 1 : 0;
          if (streak >= 6 && width >= 13 && width < 24) {
            const reply = test.audio[width - 13] ??= {samples:0, start:test.ms};
            reply.samples += width;
            reply.end = test.ms;
          }
          previous = width;
          width = 1;
          sign = polarity;
        }
      }
    }
    return receive.call(this, data);
  };
  test.speak = async () => {
    const rate = test.mic;
    for (let i = 0; i < 50; i++) {
      const pcm = new Int16Array(rate / 50);
      for (let j = 0; j < pcm.length; j++) {
        const t = i / 50 + j / rate;
        pcm[j] = 14000 * Math.sin(2 * Math.PI * (210 + 170 * t) * t);
      }
      test.board.sendMedia({type:'microphone', rate, pcm}, [pcm.buffer]);
      await new Promise(resolve => setTimeout(resolve, 20));
    }
  };
}

// Read the short FAT32 name, envelope and size. Never return any file contents.
async function savedCard() {
  const {restore} = await import('stackchan://desktop/emu/storage.js');
  const {card} = await restore(window.timerTest.board.id);
  const view = new DataView(card.buffer);
  const u16 = at => view.getUint16(at, true);
  const u32 = at => view.getUint32(at, true);
  const start = u16(14) + card[16] * u32(36);
  const cluster = n => (start + (n - 2) * card[13]) * u16(11);
  const text = (offset, n) => new TextDecoder().decode(card.subarray(offset, offset+n));
  const root = cluster(u32(44));
  for (let off = root; off < root + card[13] * u16(11); off += 32) {
    if (text(off, 11) !== 'TIMERS  ENC') continue;
    const pos = cluster(u16(off + 20) * 65536 + u16(off + 26));
    const size = u32(off + 28);
    // This small three-timer fixture fits in one cluster. Check the entire
    // envelope so a plaintext label appended after the header would fail.
    return size > 80 && size <= card[13] * u16(11) && /^enc:v1:(?:[a-f0-9]{2})+$/.test(text(pos, size));
  }
  return false;
}


exports.test = async function test({main, click, wait, status, mark, run, snap}) {
  const t = main.timer;
  const until = async (label, predicate, timeout = 45000) => {
    const end = Date.now() + timeout;
    while (Date.now() < end && !t.error) {
      if (await predicate()) return mark(label);
      await delay(150);
    }
    mark('Failed at ' + label);
    throw new Error();
  };
  const guest = () => run('timerTest.ms');
  t.clock = guest;
  const tap = async () => {
    await run("timerTest.board.head('middle',true)");
    await delay(400);
    await run("timerTest.board.head('middle',false)");
  };
  const expectState = (label, state) => wait(label, 'timerTest.state === ' + JSON.stringify(state), 45000);
  const audio = async text => {
    const index = t.speech.indexOf(text);
    return index < 0 ? undefined : run('timerTest.audio[' + index + ']');
  };
  const heard = (label, text, count = 20000) =>
    until(label, async () => (await audio(text))?.samples >= count);
  const speak = async () => {
    await expectState('Listening for voice input', 'listening');
    const start = await guest();
    await until('Microphone settled', async () => await guest() > start + 1100);
    await run("timerTest.speak()");
  };
  try {
    await run('(' + attach.toString() + ')()');
    await wait('Virtual board probe attached', '!!window.timerTest?.board', 6000);
    await wait('Network clock synchronized', 'document.querySelector("#network").dataset.synced==="true"', 25000);
    await expectState('Idle before head tap', 'idle');
    await tap();
    await speak();
    await until('Voice request reached transcription', () => t.uploads === 1);
    await until('Three timer tools returned IDs', () => t.calls.length === 1);
    await heard('Timer confirmation played', 'Timers set.');
    await expectState('Listening after confirmation', 'listening');
    await click('power');
    await wait('Powered down with active timers', status('stopped'), 30000);
    assert.ok(await run('(' + savedCard.toString() + ')()'));
    mark('Encrypted timers file on virtual SD');
    // Let two deadlines pass while powered off, independent of host speed.
    // The guest advances its own clock after receiving the SNTP response.
    t.restartTime = t.createdAt + 25000;
    await click('power');
    await wait('Restarted from saved card', status('running'), 35000);
    await until('Missed timer request received', () => t.events.length >= 1, 60000);
    assert.deepEqual(t.events[0].names, ['Test tea', 'Test bread']);
    assert.ok(t.events[0].timers.every(t => t.missed_count === 1));
    const catchUp = 'You missed Test tea and Test bread.';
    await heard('Two missed timers announced together', catchUp);
    await snap('catch-up');
    await expectState('Follow-up window closed and board returned to idle', 'idle');
    assert.equal(t.events.length, 1);
    await until('Upcoming timer started a dialogue from idle', () => t.events.length >= 2, 150000);
    assert.deepEqual(await run('timerTest.transitions.slice(-2)'), ['idle', 'speaking']);
    await until('Timer retried after HTTP 503', () => t.events.length >= 3);
    assert.deepEqual(await run('timerTest.transitions.slice(-4)'), ['idle', 'speaking', 'idle', 'speaking']);
    mark('Failed standby announcement kept the microphone closed');
    for (const event of t.events.slice(1,3)) {
      assert.deepEqual(event.names, ['Test oven']);
      assert.ok(!event.timers[0].missed_count);
      assert.ok(event.previous.includes(catchUp));
    }
    await heard('Recovered timer announcement played', 'Finished Test oven.');
    await snap('retry');
    await speak();
    await until('Voice follow-up set three close timers', () => t.calls.length === 2);
    const set = await guest();
    await heard('Ordinary speech started', 'Talking.', 5000);
    await until('Expiry arrived during ordinary speech', () => t.events.length >= 4);
    assert.deepEqual(t.events[3].names, ['Test stretch']);
    assert.ok(!t.events[3].previous.includes('Talking.'));
    assert.ok((await audio('Talking.')).samples < 10 * 24000);
    mark('Ordinary reply interrupted and excluded from history');
    await until('Next timer event arrived', () => t.events.length >= 5);
    assert.deepEqual(t.events[4].names, ['Test water']);
    const first = await audio('Finished Test stretch.');
    assert.ok(first.samples > 110000 && first.start < t.starts[1] + 9000 && first.end > set + 9000);
    assert.ok(t.events[4].previous.includes('Finished Test stretch.'));
    mark('Second expiry waited for first announcement to finish');
    await heard('Second timer announcement played', 'Finished Test water.');
    await snap('timers');
    await expectState('Follow-up window opened', 'listening');
    await until('Next timer arrived while listening', () => t.events.length >= 6);
    assert.deepEqual(t.events[5].names, ['Test break']);
    assert.deepEqual(await run('timerTest.transitions.slice(-2)'), ['listening', 'speaking']);
    await heard('Final timer started playing', 'Finished Test break.', 6000);
    await tap();
    await expectState('Head tap interrupted the timer and reopened listening', 'listening');
    await expectState('Dismissed timer returned to standby without retry', 'idle');
    assert.ok((await audio('Finished Test break.')).samples < 3 * 24000);
    assert.equal(t.events.length, 6);
    assert.equal(t.uploads, 2);
    assert.equal(t.speech.length, 7);
    mark('No extra timer events or transcription requests');
    // Every request names this robot and a conversation: one on each side of the restart,
    // plus any that a summary started.
    const uuid = /^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/;
    const [{client}] = t.identities;
    assert.ok(t.identities.every(i => i.client === client && uuid.test(client) && uuid.test(i.conversation)));
    assert.equal(new Set(t.identities.filter(i => !i.predecessor).map(i => i.conversation)).size, 2);
    mark('Client and conversation IDs on every request');
  } catch {
    const counts = await run('window.timerTest?.audio.map(a => a?.samples)').catch(() => []);
    mark('Timer probe uploads ' + t.uploads + ', plans ' + t.calls.length + ', events ' + t.events.length +
         ', speech ' + t.speech.length + ', samples ' + counts + ', invalid request ' + t.error);
    throw new Error('Timer smoke failed');
  }
};
