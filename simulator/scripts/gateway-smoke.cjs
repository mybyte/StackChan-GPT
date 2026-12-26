// SPDX-License-Identifier: MIT
// Drive the unmodified firmware through every AI endpoint it can reach, against the fake
// gateway, and check what each request says about its client and conversation.
const assert = require('node:assert/strict');
const {setTimeout: delay} = require('node:timers/promises');

const UUID = /^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/;

// Runs inside the disposable renderer. Watch the guest's state and speaker, and inject
// test PCM at the same boundary as the microphone.
async function attach() {
  const {Emulator} = await import('stackchan://desktop/emu/emulator.js');
  const receive = Emulator.prototype.receive;
  const test = window.gatewayTest = {mic:24000, played:0, transitions:[]};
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
        for (const sample of new Int16Array(bytes.buffer, bytes.byteOffset, bytes.length / 2))
          if (Math.abs(sample) > 1000) test.played++;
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

exports.attach = attach;

exports.test = async function test({fixture, click, wait, status, mark, run, snap, inPortal, portal,
                                    success, finishedAttempt}) {
  const {main, wake, requests, sockets, script, marker} = fixture;
  const activation = '/api/activation';
  const provider = activation + '/provider';
  const testPath = activation + '/test';
  let checking = 'setup';

  const until = async (label, predicate, timeout = 90000) => {
    const end = Date.now() + timeout;
    while (Date.now() < end) {
      if (await predicate()) return;
      await delay(150);
    }
    throw new Error('timed out: ' + label);
  };
  const guest = () => run('gatewayTest.ms');
  const state = () => run('gatewayTest.state');
  const tap = async () => {
    await run("gatewayTest.board.head('middle',true)");
    await delay(400);
    await run("gatewayTest.board.head('middle',false)");
  };
  const touch = async (x, y) => {
    await run(`gatewayTest.board.touch(${x},${y},true)`);
    await delay(350);
    await run(`gatewayTest.board.touch(${x},${y},false)`);
  };
  async function portalDo(fn) {
    await click('open-portal');
    await wait('Portal open', '!!document.querySelector("#activationPanel")', 90000, inPortal);
    try { return await fn(); } finally { portal()?.close(); await delay(500); }
  }
  const configure = changes => portalDo(() => success('/api/config', changes));

  const since = (start, route) => requests.slice(start).filter(r => !route || r.route === route);
  async function request(start, route, timeout) {
    await until(route + ' request', () => since(start, route).length, timeout);
    return since(start, route)[0];
  }

  async function listen() {
    await until('assistant ready', async () => ['idle', 'listening'].includes(await state()), 180000);
    if (await state() === 'idle') await tap();
    await until('listening', async () => await state() === 'listening', 60000);
    const start = await guest();
    await until('microphone settled', async () => await guest() > start + 1100);
  }
  // Say something and wait until the reply has been spoken.
  async function turn({say, tools = [], reply = 'Done.', usage, live = false}) {
    Object.assign(script, {say, tools, reply, usage, turn:script.turn + 1});
    await listen();
    const start = requests.length;
    const played = await run('gatewayTest.played');
    const transitions = await run('gatewayTest.transitions.length');
    await run('gatewayTest.speak()');
    if (!live) await until('reply speech', () => since(start, 'speech').length, 180000);
    await until('speaking', async () => (await run(`gatewayTest.transitions.slice(${transitions})`)).includes('speaking'), 120000);
    await until('reply finished', async () => ['idle', 'listening'].includes(await state()), 180000);
    assert.ok(await run('gatewayTest.played') > played + 2000, 'the reply was not played');
    return start;
  }

  // The conversation IDs, in the order they were first used.
  const conversations = [];
  // Every one of these requests belongs to conversation number n, counted from 1.
  function belongs(records, n, predecessor) {
    assert.ok(records.length, 'no requests to check');
    for (const r of records) {
      if (!conversations.includes(r.conversation)) conversations.push(r.conversation);
      assert.equal(conversations.indexOf(r.conversation) + 1, n, r.route + ' is in the wrong conversation');
      assert.equal(r.predecessor, predecessor && conversations[predecessor - 1], r.route + ' predecessor');
    }
  }
  const phase = name => { checking = name; };
  const passed = () => mark('PASS ' + checking);
  const describe = () => requests.map(r => [r.server, r.route, conversations.indexOf(r.conversation) + 1 || '?',
    conversations.indexOf(r.predecessor) + 1 || '-', r.auth, ...r.problems].join(':')).join(' ');

  try {
    await run('(' + attach.toString() + ')()');
    await wait('Virtual board probe attached', '!!window.gatewayTest?.board', 20000);
    await wait('Network clock synchronized', 'document.querySelector("#network").dataset.synced==="true"', 60000);
    portal()?.close();

    phase('chat with web search (Responses API) and camera');
    let start = await turn({say:'Search robot news and look at the room.', reply:'[happy] I searched and looked.', tools:[
      {name:'self__web__search', args:{query:'latest robot news'}},
      {name:'self__camera__take_photo', args:{question:'What is in front of you?'}},
    ]});
    let seen = since(start);
    assert.deepEqual(seen.map(r => r.route), ['transcription', 'chat', 'responses', 'vision', 'chat', 'speech']);
    belongs(seen, 1);
    let [search, photo] = seen[4].toolResults;
    assert.ok(search.includes(marker.search) && search.includes('https://example.com/robots'), 'search result reached chat');
    assert.ok(photo.includes(marker.vision), 'camera answer reached chat');
    assert.equal(seen[5].input, 'I searched and looked.');
    await portalDo(async () => {
      const last = await success('/api/web-search');
      assert.equal(last.ok, true);
      assert.ok(JSON.stringify(last).includes('https://example.com/robots'));
    });
    passed();

    phase('Responses API failure is reported to the model');
    script.responsesStatus = 500;
    start = await turn({say:'Search again.', reply:'The search failed.',
      tools:[{name:'self__web__search', args:{query:'robot news'}}]});
    seen = since(start);
    assert.deepEqual(seen.map(r => r.route), ['transcription', 'chat', 'responses', 'chat', 'speech']);
    belongs(seen, 1);
    assert.ok(seen[3].toolResults[0].includes('"ok":false'), 'the failure reached chat');
    script.responsesStatus = 200;
    passed();

    phase('timer announcement');
    start = await turn({say:'Set a short timer.', reply:'Timer set.', tools:[
      {name:'self__robot__create_reminder', args:{duration_seconds:12, message:'Gateway timer', repeat:false}},
    ]});
    belongs(since(start), 1);
    await request(start, 'announcement', 180000);
    await until('announcement speech', () => since(start, 'speech').some(r => r.input === 'Your gateway timer finished.'));
    belongs(since(start), 1);
    await until('announcement finished', async () => ['idle', 'listening'].includes(await state()), 90000);
    passed();

    phase('summary starts a linked conversation, twice');
    await configure({compactTokens:'2000'});
    const long = 'Robots are fun to talk about. '.repeat(90);
    for (const [before, after] of [[1, 2], [2, 3]]) {
      start = await turn({say:'Tell me a long story.', reply:long, usage:{total_tokens:3000}});
      await request(start, 'summary', 60000);
      belongs(since(start), before, before === 1 ? undefined : before - 1);
      await delay(3000);  // The summary is applied at the next turn, once it has arrived.
      start = await turn({say:'What did we talk about?', reply:'Robots.'});
      seen = since(start);
      assert.deepEqual(seen.map(r => r.route), ['transcription', 'chat', 'speech']);
      belongs(seen, after, before);
      assert.ok(seen[1].history.includes(marker.summary), 'the summary replaced the history');
      assert.ok(!seen[1].history.includes('Tell me a long story.'));
    }
    await configure({compactTokens:''});
    passed();

    phase('separate speech server');
    await configure({ttsBaseUrl:wake.url});
    start = await turn({say:'Speak elsewhere.', reply:'Speaking elsewhere.'});
    seen = since(start);
    assert.deepEqual(seen.map(r => [r.server, r.route, r.auth]),
      [['main', 'transcription', 'main'], ['main', 'chat', 'main'], ['wake', 'speech', 'none']]);
    belongs(seen, 3, 2);
    await configure({ttsBaseUrl:''});
    passed();

    phase('recap after the quiet time, then an unlinked conversation');
    start = requests.length;
    await configure({idleMinutes:'1'});
    belongs([await request(start, 'recap', 600000)], 3, 2);
    await portalDo(async () => {
      await success('/api/config', {idleMinutes:''});
      // The assistant writes it to the microSD card at its next quiet check.
      await until('saved recap', async () => {
        await delay(3000);
        return (await success('/api/conversation')).recaps >= 1;
      }, 240000);
    });
    start = await turn({say:'Hello again.', reply:'Hello.'});
    seen = since(start);
    belongs(seen, 4);
    assert.ok(seen[1].history.includes(marker.recap), 'the recap came back');
    passed();

    phase('wake phrase checks and connection test');
    await until('standby', async () => await state() === 'idle', 120000);
    await click('mic');
    await wait('Virtual microphone enabled', 'document.querySelector("#mic").ariaPressed === "true"', 20000);
    await portalDo(async () => {
      const check = async (action, destination) => {
        const started = requests.length;
        const {testId} = await success(testPath, {action, destination});
        const attempt = await finishedAttempt(testId);
        return {attempt, seen:since(started)};
      };
      let settings = await success(provider);
      let result = await check('transcription', main.url);
      assert.equal(result.attempt.outcome, 'Phrase accepted');
      assert.deepEqual(result.seen.map(r => [r.server, r.route, r.auth]), [['main', 'wake-transcription', 'main']]);
      belongs(result.seen, 4);
      settings = await success(provider, {revision:settings.revision, custom:true, url:wake.url, model:wake.model, key:wake.key});
      result = await check('transcription', wake.url);
      assert.equal(result.attempt.outcome, 'Phrase accepted');
      assert.deepEqual(result.seen.map(r => [r.server, r.route, r.auth]), [['wake', 'wake-transcription', 'wake']]);
      belongs(result.seen, 4);
      result = await check('connection', wake.url);
      assert.ok(result.attempt.outcome.startsWith('TLS connected.'));
      assert.deepEqual(result.seen.map(r => [r.server, r.route, r.method]), [['wake', 'head', 'HEAD']]);
      belongs(result.seen, 4);
      await success(provider, {revision:(await success(provider)).revision, clear:true});
    });
    await click('mic');
    passed();

    phase('GPT-Live WebSocket with web search');
    await configure({chatModel:'gpt-live-1'});
    start = await turn({say:'Search robot news.', reply:'Robots are waving.', live:true,
      tools:[{name:'self__web__search', args:{query:'robot news'}}]});
    seen = since(start);
    assert.deepEqual(seen.map(r => r.route), ['live', 'responses']);
    belongs(seen, 4);
    assert.ok(sockets.at(-1).outputs[0].includes(marker.search), 'the search result went back over the socket');
    passed();

    phase('GPT-Live summary reconnects under a linked conversation');
    await configure({compactTokens:'2000'});
    const first = sockets.at(-1);
    start = await turn({say:'Long talk. '.repeat(400), reply:'Long answer. '.repeat(370), live:true});
    await request(start, 'summary', 60000);
    belongs(since(start), 4);
    await delay(3000);
    start = await turn({say:'And now?', reply:'Carrying on.', live:true});
    seen = since(start);
    assert.deepEqual(seen.map(r => r.route), ['live']);
    belongs(seen, 5, 4);
    assert.ok(first.closed, 'the old socket was closed');
    assert.ok(sockets.at(-1).instructions.includes(marker.summary), 'the summary went to the new session');
    await configure({compactTokens:''});
    passed();

    phase('Realtime WebSocket with web search');
    await configure({chatModel:'gpt-4o-mini'});
    start = await turn({say:'One ordinary turn.', reply:'Sure.'});
    belongs(since(start), 5, 4);
    await configure({chatModel:'gpt-realtime'});
    start = await turn({say:'Search robot news.', reply:'Robots are waving.', live:true,
      tools:[{name:'self__web__search', args:{query:'robot news'}}]});
    seen = since(start);
    assert.deepEqual(seen.map(r => r.route), ['realtime', 'responses']);
    assert.equal(seen[0].url, '/v1/realtime?model=gpt-realtime');
    belongs(seen, 5, 4);
    assert.ok(sockets.at(-1).outputs[0].includes(marker.search));
    passed();

    phase('GPT-Live falls back to Realtime');
    await configure({chatModel:'gpt-4o-mini'});
    await turn({say:'Another ordinary turn.', reply:'Sure.'});
    await configure({chatModel:'gpt-live-1'});
    script.rejectLive = true;
    start = await turn({say:'Are you there?', reply:'Yes.', live:true});
    seen = since(start);
    assert.deepEqual(seen.map(r => r.url), ['/v1/live/sessions', '/v1/realtime?model=gpt-realtime-2.1']);
    belongs(seen, 5, 4);
    script.rejectLive = false;
    await configure({chatModel:'gpt-4o-mini'});
    passed();

    // Last, because leaving the assistant restarts the device.
    phase('network test on the Setup screen');
    await until('standby', async () => await state() === 'idle', 120000);
    await click('lcd-view');
    const finger = async (x, y, down) => {
      await run(`gatewayTest.board.touch(${x},${y},${down})`);
      await delay(450);
    };
    const press = async (x, y) => { await finger(x, y, true); await finger(x, y, false); };
    start = requests.length;
    // Swipe up from the bottom edge, then tap the home button it reveals.
    for (const y of [236, 190, 130]) await finger(160, y, true);
    await finger(160, 130, false);
    await delay(1500);
    await press(160, 222);  // The device restarts into its launcher.
    // The emulator keeps the Wi-Fi hardware state through a software restart and panics on the
    // next Wi-Fi start; a real chip resets it. Cycle the power during the restart instead.
    await click('power');
    await wait('Powered down while restarting', status('stopped'), 30000);
    await click('power');
    await wait('Powered up into the launcher', status('running'), 40000);
    await delay(18000);
    await press(295, 120);  // Next app: Setup.
    await delay(5000);
    await press(160, 120);
    await delay(6000);
    await snap('gateway-setup');
    await press(160, 160);  // Testing service.
    const probe = await request(start, 'models', 180000);
    assert.deepEqual([probe.server, probe.method, probe.auth], ['main', 'GET', 'main']);
    // A restart begins a new conversation that follows nothing.
    belongs(since(start), 6);
    passed();

    phase('every request names the client and a conversation');
    assert.ok(UUID.test(requests[0].client));
    for (const r of requests) {
      assert.equal(r.client, requests[0].client, r.route + ' client');
      assert.ok(UUID.test(r.conversation), r.route + ' conversation');
      assert.ok(r.predecessor === undefined || UUID.test(r.predecessor), r.route + ' predecessor');
      assert.deepEqual(r.problems, [], r.route);
    }
    passed();
    mark('REQUESTS ' + describe());
  } catch (error) {
    await snap('gateway-failed').catch(() => {});
    mark('FAIL ' + checking + ' · ' + String(error.message).split('\n')[0].slice(0, 300));
    mark('State ' + await state().catch(() => 'unknown'));
    mark('REQUESTS ' + describe());
    throw new Error('Gateway test failed');
  }
};
