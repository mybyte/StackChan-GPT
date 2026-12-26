// SPDX-License-Identifier: MIT
// Talk to a real gateway through the unmodified firmware: real transcription, chat, search,
// vision, speech and tools. Each step reports its own outcome, so one failure hides nothing.
const {setTimeout: delay} = require('node:timers/promises');
const {attach} = require('./gateway-smoke.cjs');

// Runs inside the disposable renderer: play recorded speech into the virtual microphone at the
// guest's own pace, which is slower than the host's.
function addSpeech() {
  window.gatewayTest.say = async base64 => {
    const test = window.gatewayTest;
    const source = new Int16Array(Uint8Array.from(atob(base64), c => c.charCodeAt(0)).buffer);
    let peak = 1;
    for (const sample of source) peak = Math.max(peak, Math.abs(sample));
    const rate = test.mic, ratio = 24000 / rate, size = rate / 50, gain = 14000 / peak;
    const start = test.ms;
    for (let chunk = 0; chunk * size * ratio < source.length; chunk++) {
      while (chunk * 20 > test.ms - start + 200) await new Promise(resolve => setTimeout(resolve, 10));
      const pcm = new Int16Array(size);
      for (let i = 0; i < size; i++) {
        const at = (chunk * size + i) * ratio, low = Math.floor(at);
        const a = source[low] || 0, b = source[low + 1] || 0;
        pcm[i] = (a + (b - a) * (at - low)) * gain;
      }
      test.board.sendMedia({type:'microphone', rate, pcm}, [pcm.buffer]);
    }
  };
}

exports.test = async function test({fixture, click, wait, status, mark, run, snap, portal, inPortal,
                                    success, finishedAttempt}) {
  const {main, requests} = fixture;
  const provider = '/api/activation/provider';
  const testPath = '/api/activation/test';

  const until = async (label, predicate, timeout = 90000) => {
    const end = Date.now() + timeout;
    while (Date.now() < end) {
      if (await predicate()) return;
      await delay(200);
    }
    throw new Error('timed out: ' + label);
  };
  const guest = () => run('gatewayTest.ms');
  const state = () => run('gatewayTest.state');
  const quiet = async () => ['idle', 'listening'].includes(await state());
  const tap = async () => {
    await run("gatewayTest.board.head('middle',true)");
    await delay(400);
    await run("gatewayTest.board.head('middle',false)");
  };
  async function portalDo(fn) {
    await click('open-portal');
    await wait('Portal open', '!!document.querySelector("#activationPanel")', 90000, inPortal);
    try { return await fn(); } finally { portal()?.close(); await delay(500); }
  }
  const configure = changes => portalDo(() => success('/api/config', changes));

  const recordings = new Map();
  async function recording(text) {
    if (!recordings.has(text)) recordings.set(text, (await fixture.synthesize(text)).toString('base64'));
    return recordings.get(text);
  }
  const play = async text => run(`gatewayTest.say(${JSON.stringify(await recording(text))})`);
  // Say something and wait until the reply has been spoken. Returns the requests this caused.
  async function turn(text) {
    await recording(text);
    await until('assistant ready', quiet, 600000);
    if (await state() === 'idle') await tap();
    await until('listening', async () => await state() === 'listening', 60000);
    const settled = await guest();
    await until('microphone settled', async () => await guest() > settled + 1100);
    const start = requests.length;
    const played = await run('gatewayTest.played');
    const transitions = await run('gatewayTest.transitions.length');
    await play(text);
    await until('a spoken reply', async () =>
      (await run(`gatewayTest.transitions.slice(${transitions})`)).includes('speaking'), 240000);
    await until('reply finished', quiet, 900000);
    if (!(await run('gatewayTest.played') > played + 2000)) throw new Error('the reply was not played');
    return requests.slice(start);
  }

  const calls = (records, route) => records.filter(r => r.route === route);
  const good = r => r.status >= 200 && r.status < 300;
  // These requests happened and the gateway accepted every one.
  function answered(records, ...routes) {
    return routes.map(route => {
      const found = calls(records, route);
      if (!found.length) throw new Error('the robot sent no ' + route + ' request');
      const bad = found.find(r => !good(r));
      if (bad) throw new Error(route + ' was answered ' + bad.status + ' ' + bad.note);
      return found.at(-1);
    });
  }

  let failures = 0, count = 0;
  async function phase(name, fn) {
    count++;
    try {
      const note = await fn();
      mark('PASS ' + name + (note ? ' · ' + note : ''));
    } catch (error) {
      failures++;
      await snap('live-failed-' + count).catch(() => {});
      mark('FAIL ' + name + ' · ' + String(error.message).split('\n')[0].slice(0, 300) +
        ' · state ' + await state().catch(() => 'unknown'));
    }
  }

  await run('(' + attach.toString() + ')()');
  await wait('Virtual board probe attached', '!!window.gatewayTest?.board', 20000);
  await run('(' + addSpeech.toString() + ')()');
  await wait('Network clock synchronized', 'document.querySelector("#network").dataset.synced==="true"', 60000);
  portal()?.close();

  await phase('conversation', async () => {
    const seen = await turn('Hello there. What is two plus two?');
    const [heard, said] = answered(seen, 'transcription', 'chat', 'speech');
    return `heard "${heard.note}", answered "${said.note}"`;
  });

  await phase('web search', async () => {
    const seen = await turn('Please search the web for the latest news about robots.');
    answered(seen, 'transcription', 'chat');
    if (!calls(seen, 'responses').length) throw new Error('the model did not call the search tool');
    const [search] = answered(seen, 'responses');
    const last = await portalDo(() => success('/api/web-search'));
    if (!last.ok) throw new Error('the robot could not use the search answer: ' + search.note);
    return search.note;
  });

  await phase('camera', async () => {
    const seen = await turn('Look through your camera and tell me what you see.');
    if (!calls(seen, 'vision').length) throw new Error('the model did not call the camera tool');
    const [vision] = answered(seen, 'vision', 'speech');
    return calls(seen, 'vision')[0].note || vision.note;
  });

  await phase('timer announcement', async () => {
    const start = requests.length;
    await turn('Set a timer for fifteen seconds called tea.');
    await until('timer announcement', () => calls(requests.slice(start), 'announcement').length, 240000);
    await until('announcement spoken', async () => calls(requests.slice(start), 'speech').length > 1 && await quiet(),
      240000);
    const [said] = answered(requests.slice(start), 'announcement', 'speech');
    return `announced "${calls(requests.slice(start), 'announcement')[0].note || said.note}"`;
  });

  await phase('summary and linked conversation', async () => {
    await configure({compactTokens:'2000'});
    try {
      const start = requests.length;
      for (let i = 0; i < 4 && !calls(requests.slice(start), 'summary').length; i++) {
        await turn('Tell me a story about a little robot, in about one hundred and fifty words.');
        await delay(5000);
      }
      const [summary] = answered(requests.slice(start), 'summary');
      await until('summary reply', () => summary.note, 120000);
      await delay(3000);  // It is applied at the next turn.
      const next = await turn('What did we just talk about?');
      answered(next, 'transcription', 'chat', 'speech');
      if (next[0].predecessor !== summary.conversation || next[0].conversation === summary.conversation)
        throw new Error('the next turn did not start a linked conversation');
      return 'the next turn named its predecessor';
    } finally {
      await configure({compactTokens:''});
    }
  });

  await phase('recap after the quiet time', async () => {
    const start = requests.length;
    await configure({idleMinutes:'1'});
    try {
      await until('recap request', () => calls(requests.slice(start), 'recap').length, 900000);
      await until('recap reply', () => calls(requests.slice(start), 'recap')[0].status, 120000);
    } finally {
      await configure({idleMinutes:''});
    }
    const [recap] = answered(requests.slice(start), 'recap');
    return recap.note;
  });

  await phase('the firmware trusts the gateway certificate', async () => {
    await until('standby', async () => await state() === 'idle', 120000);
    return portalDo(async () => {
      const connect = async url => {
        const settings = await success(provider);
        await success(provider, {revision:settings.revision, custom:true, url, model:'whisper-1', key:main.key});
        const {testId} = await success(testPath, {action:'connection', destination:url});
        return (await finishedAttempt(testId)).outcome;
      };
      try {
        const real = await connect(fixture.direct());
        const wrong = await connect(fixture.direct('not-the-gateway.invalid'));
        if (!real.startsWith('TLS connected.')) throw new Error('its own TLS connection failed: ' + real);
        if (wrong.startsWith('TLS connected.')) throw new Error('it also accepted a wrong host name');
        return 'accepted for the real name, refused for a wrong one';
      } finally {
        await success(provider, {revision:(await success(provider)).revision, clear:true});
      }
    });
  });

  await phase('wake phrase check', async () => {
    await until('standby', async () => await state() === 'idle', 120000);
    await recording('Hey Bender!');
    const start = requests.length;
    const outcome = await portalDo(async () => {
      const {testId} = await success(testPath, {action:'transcription', destination:main.url});
      await delay(2500);
      await play('Hey Bender!');
      return (await finishedAttempt(testId)).outcome;
    });
    const [heard] = answered(requests.slice(start), 'wake-transcription');
    return `${outcome}, heard "${heard.note}"`;
  });

  for (const model of ['gpt-live-1', 'gpt-realtime']) {
    await phase('voice model ' + model, async () => {
      await configure({chatModel:model});
      try {
        const seen = await turn('Are you still there?');
        const sockets = seen.filter(r => r.route === 'live' || r.route === 'realtime');
        const outcome = sockets.map(r => `${r.route} socket ${r.status} ${r.note}`.trim()).join(', ');
        if (sockets.some(r => r.status === 101) && !calls(seen, 'chat').length) return outcome;
        answered(seen, 'transcription', 'chat', 'speech');
        return outcome + '; the robot fell back to chat completions';
      } finally {
        await configure({chatModel:'gpt-4o-mini'});
      }
    });
  }

  // Last, because leaving the assistant restarts the device.
  await phase('network test on the Setup screen', async () => {
    await until('standby', async () => await state() === 'idle', 120000);
    await click('lcd-view');
    const finger = async (x, y, down) => {
      await run(`gatewayTest.board.touch(${x},${y},${down})`);
      await delay(450);
    };
    const press = async (x, y) => { await finger(x, y, true); await finger(x, y, false); };
    const start = requests.length;
    for (const y of [236, 190, 130]) await finger(160, y, true);
    await finger(160, 130, false);
    await delay(1500);
    await press(160, 222);  // Home. The device restarts into its launcher.
    // Cycle the power: the emulator, unlike a real chip, keeps Wi-Fi state through a restart.
    await click('power');
    await wait('Powered down while restarting', status('stopped'), 30000);
    await click('power');
    await wait('Powered up into the launcher', status('running'), 40000);
    await delay(18000);
    await press(295, 120);  // Next app: Setup.
    await delay(5000);
    await press(160, 120);
    await delay(6000);
    await press(160, 160);  // Testing service.
    await until('models request', () => calls(requests.slice(start), 'models')[0]?.note, 180000);
    const [models] = answered(requests.slice(start), 'models');
    await delay(8000);
    await snap('live-setup-result');
    return 'models: ' + models.note;
  });

  // What to look for in the gateway's own log.
  const ids = [];
  const number = id => {
    if (!id) return '-';
    if (!ids.includes(id)) ids.push(id);
    return ids.indexOf(id) + 1;
  };
  requests.forEach((r, i) => mark(['CALL', i + 1, 'conv ' + number(r.conversation), 'after ' + number(r.predecessor),
    r.method, r.path, r.route, r.status, r.note, r.events.join(',')].join(' | ')));
  ids.forEach((id, i) => mark(`CONVERSATION ${i + 1} ${id}`));
  const clients = [...new Set(requests.map(r => r.client))];
  mark('CLIENT ' + clients.join(' '));
  await phase('every request names the client and a conversation', async () => {
    if (clients.length !== 1 || !clients[0] || requests.some(r => !r.conversation))
      throw new Error('a request is missing its identity');
    return requests.length + ' requests';
  });
  if (failures) throw new Error(failures + ' of ' + count + ' live checks failed');
};
