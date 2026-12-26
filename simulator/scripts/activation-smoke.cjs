// SPDX-License-Identifier: MIT
// Exercise the real guest HTTPS handlers through the emulator's portal bridge.
const assert = require('node:assert/strict');
const {randomBytes} = require('node:crypto');
const {setTimeout: delay} = require('node:timers/promises');

module.exports = async function activationSmoke({
  password, click, wait, status, mark, inPortal, portal, run, transcriptionFixture, automatic, timers, gateway, snap
}) {
  const activation = '/api/activation';
  const provider = activation + '/provider';
  const test = activation + '/test';
  const diagnostics = activation + '/status';
  const {main, wake} = transcriptionFixture || {};
  const key = wake?.key || randomBytes(24).toString('hex');
  const url = wake?.url || 'https://wake-fixture.invalid/v1';
  const model = wake?.model || 'wake-test';
  async function send(path, payload) {
    const options = payload === undefined ? {} : {
      method:'POST',
      headers:{'X-StackChan':'1', 'Content-Type':'application/json'},
      body:JSON.stringify(payload)
    };
    const result = await inPortal(`(async () => {
      const response = await fetch(${JSON.stringify(path)}, ${JSON.stringify(options)});
      const raw = await response.text();
      const exposed = ${JSON.stringify([key, password, main?.key].filter(Boolean))}
        .some(value => raw.includes(value));
      let data;
      try { data = JSON.parse(raw); } catch { data = {}; }
      return {code:response.status, data:exposed ? {} : data, exposed};
    })()`);
    assert.ok(result && !result.exposed);
    return result;
  }
  async function success(path, payload) {
    const result = await send(path, payload);
    assert.equal(result.code, 200);
    return result.data;
  }
  async function finishedAttempt(id) {
    const until = Date.now() + 30000;
    while (Date.now() < until) {
      const current = await success(diagnostics);
      const attempt = current.attempts.find(a => a.id === id);
      if (attempt && !current.testId) return attempt;
      await delay(350);
    }
    throw new Error('Wake test did not finish.');
  }
  async function signIn() {
    await wait('Virtual Wi-Fi connected', 'document.querySelector("#network").dataset.state === "connected"', 45000);
    await click('open-portal');
    await wait('Guest login form loaded', '!!document.querySelector("#accessForm #submit")', 65000, inPortal);
    assert.equal((await send(activation)).code, 401);
    assert.equal((await send(provider)).code, 401);
    assert.equal((await send(diagnostics)).code, 401);
    await success('/api/login', {password});
    await inPortal('location.reload()');
    await wait('Authenticated activation section loaded', '!!document.querySelector("#activationPanel")', 35000, inPortal);
  }
  async function powerCycle() {
    portal()?.close();
    await click('power');
    await wait('Emulator saved state', status('stopped'), 30000);
    await wait('Emulator power controls ready', '!document.querySelector("#power").disabled');
    await click('power');
    await wait('Emulator restarted with NVS', status('running'), 35000);
    await signIn();
  }

  await signIn();
  if (main) await success('/api/config', {baseUrl:main.url, apiKey:main.key, sttModel:main.model, chatModel:'gpt-4o-mini'});
  if (timers) {
    portal()?.close();
    return require('./timer-smoke.cjs').test({ main, click, wait, status, mark, run, snap });
  }
  if (gateway) {
    return require(transcriptionFixture.driver || './gateway-smoke.cjs').test({
      fixture:transcriptionFixture, click, wait, status, mark, run, snap, inPortal, portal,
      success, finishedAttempt, powerCycle
    });
  }
  if (automatic) {
    assert.ok(wake && main);
    const tuning = await success(activation);
    assert.equal(tuning.tunable, true);
    await success(activation, {
      ...tuning.saved, action:'save', revision:tuning.revision, sensitivity:75, normalize:true, timeoutMs:12000
    });
    const profile = await success(provider);
    wake.stats.requireKey = false;
    await success(provider, {revision:profile.revision, custom:true, url, model, noKey:true});
    await powerCycle();
    const restored = await success(provider);
    assert.equal(restored.destination, url);
    assert.equal(restored.custom, true);
    assert.equal(restored.keyConfigured, false);
    mark('Keyless dedicated wake service survived an emulator restart');
    await click('mic');
    await wait('Wake recording connected to the virtual microphone',
               'document.querySelector("#mic").ariaPressed === "true"', 10000);
    const control = await success(test, {action:'transcription', destination:url});
    const checked = await finishedAttempt(control.testId);
    assert.equal(checked.outcome, 'Phrase accepted');
    assert.equal(wake.stats.verified, 1);
    mark('Keyless dedicated service accepted a transcription upload without an Authorization header');
    await click('mic');
    await wait('Virtual microphone disabled', 'document.querySelector("#mic").ariaPressed === "false"', 10000);
    await click('mic');
    await wait('Wake recording restarted at its lead-in',
               'document.querySelector("#mic").ariaPressed === "true"', 10000);
    let active;
    let last;
    let micLevel = 0;
    let inputDb = -Infinity;
    let bestMargin = -Infinity;
    const until = Date.now() + 45000;
    while (Date.now() < until) {
      last = await success(diagnostics);
      micLevel = Math.max(micLevel, Number(await run('document.querySelector("#level").value')) || 0);
      inputDb = Math.max(inputDb, last.inputDb ?? -Infinity);
      for (const row of last.attempts) {
        bestMargin = Math.max(bestMargin, row.pair?.margin ?? -Infinity);
      }
      active = last.attempts.find(a => !a.manual && a.stages.includes('Listening'));
      if (active) break;
      await delay(350);
    }
    await click('mic');
    if (!active) {
      mark('Automatic candidates ' + last?.counts?.localPasses + ' · uploads ' + wake.stats.uploads +
           ' · valid uploads ' + wake.stats.verified);
      mark('Virtual mic level ' + micLevel.toFixed(3) + ' · input ' + inputDb.toFixed(1) +
           ' dBFS · speech events ' + last?.counts?.speech + ' · best cutoff margin ' + bestMargin.toFixed(2));
    }
    assert.ok(active);
    assert.ok(active.stages.includes('Local model passed') && active.stages.includes('Phrase accepted'));
    assert.ok(active.clip?.durationMs > 2000 && active.clip.durationMs <= 2800);
    assert.ok(wake.stats.verified > 1 && main.stats.uploads === 0);
    mark('Spoken phrase passed the guest model, used wake HTTPS without a credential and entered listening');
    return;
  }
  await inPortal('document.querySelector("#activationPanel").open = true');
  await wait('Activation settings loaded in the portal',
             '!document.querySelector("#activationTuning").disabled', 15000, inPortal);
  assert.ok(await inPortal(`(async () => {
    const field = document.getElementById('gateDb');
    field.value = '-1';
    await new Promise(resolve => setTimeout(resolve, 1200));
    return field.value === '-1';
  })()`));
  // Avoid overlapping polling requests while using the API to test revisions.
  await inPortal('document.querySelector("#activationPanel").open = false');
  mark('Live diagnostics preserved a slider edit');
  const baseline = await success(activation);
  assert.equal(baseline.tunable, true);
  assert.match(baseline.phrase, /hey bender/i);
  assert.equal(baseline.saved.sensitivity, 50);
  assert.equal(baseline.saved.gateDb, 0);
  assert.equal(baseline.saved.highPassHz, 0);
  assert.equal(baseline.saved.lowPassHz, 0);
  assert.equal(baseline.saved.verifyTranscription, true);
  const trial = {...baseline.saved, sensitivity:75, gateDb:-2, normalize:true, timeoutMs:8000,
    verifyTranscription:false, highPassHz:200, lowPassHz:3200};
  const preview = await success(activation, {...trial, action:'preview', revision:baseline.revision});
  assert.equal(preview.preview, true);
  assert.equal(preview.effective.sensitivity, 75);
  assert.equal(preview.saved.sensitivity, 50);
  assert.equal(preview.effective.verifyTranscription, false);
  assert.equal(preview.saved.verifyTranscription, true);
  assert.equal((await send(activation, {...trial, action:'save', revision:baseline.revision})).code, 400);
  const reverted = await success(activation, {action:'revert', revision:preview.revision});
  assert.equal(reverted.effective.sensitivity, 50);
  assert.equal(reverted.effective.verifyTranscription, true);
  assert.equal(reverted.preview, false);
  assert.equal((await send(activation, {...trial, gateDb:-7, action:'save', revision:reverted.revision})).code, 400);
  assert.equal((await send(activation, {...trial, gateDb:25, action:'save', revision:reverted.revision})).code, 400);
  assert.equal((await send(activation, {...trial, highPassHz:1500, lowPassHz:1000, action:'save',
    revision:reverted.revision})).code, 400);
  assert.equal((await send(activation, {...trial, verifyTranscription:'false', action:'save',
    revision:reverted.revision})).code, 400);
  const committed = await success(activation, {...trial, action:'save', revision:reverted.revision});
  const legacySettings = {...committed.saved};
  delete legacySettings.verifyTranscription;
  delete legacySettings.highPassHz;
  delete legacySettings.lowPassHz;
  const legacySave = await success(activation, {...legacySettings, action:'save', revision:committed.revision});
  assert.equal(legacySave.saved.verifyTranscription, false);
  assert.equal(legacySave.saved.highPassHz, 200);
  assert.equal(legacySave.saved.lowPassHz, 3200);
  mark('Tuning preview, revision conflict, revert and save verified on the guest');

  let settings = await success(provider);
  assert.equal(settings.custom, false);
  settings = await success(provider, {revision:settings.revision, custom:true, url, model, key});
  assert.equal(settings.keyConfigured, true);
  assert.equal(settings.destination, url);
  assert.equal((await send(provider, {
    revision:settings.revision, custom:true, url:'https://replacement.invalid/v1', model, key:''
  })).code, 400);
  settings = await success(provider, {revision:settings.revision, custom:false});
  assert.equal(settings.custom, false);
  assert.notEqual(settings.destination, url);
  settings = await success(provider, {revision:settings.revision, custom:true, url, model, key:''});
  assert.equal(settings.destination, url);
  mark('Wake provider switching, write-only key and destination isolation verified');

  const config = await success('/api/config');
  const ttsBaseUrl = 'https://speech-fixture.invalid:9443/v1';
  assert.equal(config.ttsBaseUrl, '');
  assert.equal((await send('/api/config', {ttsBaseUrl:'http://speech-fixture.invalid/v1'})).code, 400);
  await success('/api/config', {ttsBaseUrl:ttsBaseUrl + '/'});
  await success('/api/config', {ttsVoice:'nova'}); // Older clients omit the optional speech URL.
  await powerCycle();
  const restored = await success('/api/config');
  assert.equal(restored.ttsBaseUrl, ttsBaseUrl);
  assert.equal(restored.baseUrl, config.baseUrl);
  assert.equal(restored.sttModel, config.sttModel);
  await success('/api/config', {ttsBaseUrl:''});
  assert.equal((await success('/api/config')).ttsBaseUrl, '');
  mark('Separate HTTPS speech service survived restart and cleared without changing chat or transcription');

  assert.equal(config.compactTokens, '30000');
  assert.equal(config.idleMinutes, '5');
  assert.equal((await send('/api/config', {compactTokens:'1999'})).code, 400);
  assert.equal((await send('/api/config', {idleMinutes:'0'})).code, 400);
  assert.equal((await send('/api/config', {idleMinutes:12})).code, 400);
  await success('/api/config', {compactTokens:'4000', idleMinutes:'12'});
  await success('/api/config', {ttsVoice:'nova'}); // Older clients omit the conversation limits.
  await powerCycle();
  const limited = await success('/api/config');
  assert.equal(limited.compactTokens, '4000');
  assert.equal(limited.idleMinutes, '12');
  await success('/api/config', {compactTokens:'', idleMinutes:''});
  const unset = await success('/api/config');
  assert.equal(unset.compactTokens, '30000');
  assert.equal(unset.idleMinutes, '5');
  mark('Conversation limits were validated, survived restart and returned to their defaults');

  const memory = await success('/api/conversation');
  assert.deepEqual([memory.turns, memory.contextTokens, memory.compactTokens, memory.recaps], [0, 0, 30000, 0]);
  assert.equal((await send('/api/conversation/recaps')).code, 200);
  mark('Conversation status and recap download answered on the guest');

  const saved = await success(activation);
  assert.equal(saved.saved.sensitivity, 75);
  assert.equal(saved.saved.gateDb, -2);
  assert.equal(saved.saved.highPassHz, 200);
  assert.equal(saved.saved.lowPassHz, 3200);
  assert.equal(saved.saved.verifyTranscription, false);
  settings = await success(provider);
  assert.equal(settings.url, url);
  assert.equal(settings.model, model);
  assert.equal(settings.keyConfigured, true);
  mark('Wake tuning and provider survived an emulator restart');

  await inPortal('document.querySelector("#activationPanel").open = true');
  await wait('Activation sliders available after restart',
             '!document.querySelector("#activationTuning").disabled', 15000, inPortal);
  assert.equal(await inPortal('document.querySelector("#wakeVerification").value'), 'local');
  assert.equal(await inPortal('document.querySelector("#highPassHz").value'), '200');
  assert.equal(await inPortal('document.querySelector("#lowPassHz").value'), '3200');
  mark('Local-only wake mode survived restart and remained selected in the portal');
  await inPortal(`(() => {
    const gate = document.querySelector('#gateDb');
    gate.value = '24';
    gate.dispatchEvent(new Event('change'));
    document.querySelector('#activationSave').click();
  })()`);
  await wait('Portal confirmed saving the +24 dB noise gate',
             'document.querySelector("#activationMessage").textContent === "Saved tuning active."', 15000, inPortal);
  await inPortal('document.querySelector("#activationPanel").open = false');
  const portalTuning = (await success(activation)).saved;
  assert.equal(portalTuning.gateDb, 24);
  assert.equal(portalTuning.verifyTranscription, false);
  await wait('Detector applied the saved +24 dB gate', `(async () => {
    const response = await fetch('/api/activation/status', {cache:'no-store'});
    if (!response.ok) return false;
    const {ready, gateDb, backgroundDb} = await response.json();
    const baseline = Math.max(20 * Math.log10(60 / 32768), backgroundDb + 10 * Math.log10(9));
    // The reported background is updated one frame later than the gate.
    return ready && Math.abs(gateDb - baseline - 24) < 0.6;
  })()`, 20000, inPortal);

  const check = await success(test, {action:'connection', destination:url});
  const attempt = await finishedAttempt(check.testId);
  assert.ok(attempt?.manual && attempt.custom);
  if (wake) {
    assert.match(attempt.outcome, /^TLS connected\./);
    assert.equal(wake.stats.uploads, 0);
    mark('Connection test completed a TLS handshake without uploading a clip');
  } else {
    assert.match(attempt.outcome, /^(HTTPS connection failed|Timed out)$/);
    mark('Connection test completed with an explicit failure on the isolated network');
  }
  assert.ok(!attempt.stages.includes('Audio uploaded') && !attempt.stages.includes('Listening'));

  // Cancel the test while the guest is in its countdown.
  const clip = await success(test, {action:'transcription', destination:url});
  await success(test, {action:'cancel'});
  const cancelled = await success(diagnostics);
  const row = cancelled.attempts.find(a => a.id === clip.testId);
  assert.equal(row?.outcome, 'Cancelled');
  assert.equal(cancelled.testId, 0);
  assert.ok(!row.stages.includes('Listening'));
  mark('Manual transcription test returned an ID and cancelled in standby');

  await click('mic');
  await wait('Virtual microphone enabled', 'document.querySelector("#mic").ariaPressed === "true"', 10000);
  const recorded = await success(test, {action:'transcription', destination:url, showTranscript:!!wake});
  const capture = await finishedAttempt(recorded.testId);
  assert.ok(capture.clip?.durationMs >= 1000 && capture.clip.durationMs <= 2000);
  const stages = ['Queued', 'Get ready to speak', 'Recording now', 'Opening HTTPS connection'];
  assert.deepEqual(capture.stages.filter(stage => stages.includes(stage)), stages);
  assert.ok(!capture.stages.includes('Listening'));
  if (!wake) {
    assert.match(capture.outcome, /^(HTTPS connection failed|Timed out)$/);
    assert.ok(!capture.stages.includes('Audio uploaded'));
  }
  mark('Manual transcription captured virtual microphone audio while automatic waking used local-only mode');

  if (wake) {
    if (capture.outcome !== 'Phrase accepted' || capture.transcript !== 'Hey Bender' ||
        wake.stats.uploads !== 1 || wake.stats.verified !== 1) {
      const outcome = /^[a-zA-Z ]{1,40}$/.test(capture.outcome) ? capture.outcome : 'Unexpected outcome';
      mark('Loopback capture failed · ' + outcome + ' · HTTP ' + (capture.httpStatus || 0) +
           ' · uploads ' + wake.stats.uploads + ' · valid ' + wake.stats.verified +
           ' · invalid checks ' + wake.stats.invalid.join(',') +
           ' · transcript present ' + Boolean(capture.transcript));
    }
    assert.equal(capture.outcome, 'Phrase accepted');
    assert.equal(wake.stats.validChecks, 1);
    assert.equal(capture.transcript, 'Hey Bender');
    await success(test, {action:'hideTranscript'});
    assert.ok(!(await success(diagnostics)).attempts.find(a => a.id === recorded.testId)?.transcript);
    assert.equal(wake.stats.uploads, 1);
    assert.equal(wake.stats.verified, 1);
    assert.equal(main.stats.uploads, 0);
    wake.stats.status = 503;
    const failing = await success(test, {action:'transcription', destination:url});
    const failure = await finishedAttempt(failing.testId);
    assert.equal(failure.outcome, 'HTTP error');
    assert.equal(failure.httpStatus, 503);
    assert.equal(wake.stats.uploads, 2);
    assert.equal(wake.stats.verified, 2);
    assert.equal(main.stats.uploads, 0);
    mark('Custom connection check and uploads carried the speaker query, with zero fallback after HTTP 503');

    settings = await success(provider);
    await success(provider, {revision:settings.revision, custom:false});
    const usingMain = await success(test, {action:'transcription', destination:main.url});
    const accepted = await finishedAttempt(usingMain.testId);
    assert.equal(accepted.outcome, 'Phrase accepted');
    assert.equal(main.stats.uploads, 1);
    assert.equal(main.stats.verified, 1);
    assert.equal(wake.stats.uploads, 2);
    mark('Main-provider mode sent its WAV and independent credentials to the main HTTPS service');

    main.stats.transcript = 'Hey Blender';
    const wrongPhrase = await success(test, {action:'transcription', destination:main.url});
    const rejected = await finishedAttempt(wrongPhrase.testId);
    assert.equal(rejected.outcome, 'Phrase did not match');
    assert.ok(!rejected.transcript && !rejected.stages.includes('Listening'));
    mark('Manual test rejected a similar phrase and kept its transcript private by default');
  }
  await click('mic');

  settings = await success(provider);
  settings = await success(provider, {revision:settings.revision, clear:true});
  assert.equal(settings.keyConfigured, false);
  const defaults = await success(activation, {action:'defaults', revision:settings.revision});
  assert.equal(defaults.effective.sensitivity, 50);
  assert.equal(defaults.effective.gateDb, 0);
  assert.equal(defaults.effective.verifyTranscription, true);
  await success(activation, {...defaults.effective, action:'save', revision:defaults.revision});
  await powerCycle();
  settings = await success(provider);
  assert.equal(settings.keyConfigured, false);
  assert.equal(settings.custom, false);
  const restoredDefaults = (await success(activation)).saved;
  assert.equal(restoredDefaults.sensitivity, 50);
  assert.equal(restoredDefaults.verifyTranscription, true);
  assert.equal(restoredDefaults.highPassHz, 0);
  assert.equal(restoredDefaults.lowPassHz, 0);
  mark('Cleared provider and restored defaults survived an emulator restart');

  await success('/api/logout', {});
  assert.equal((await send(activation)).code, 401);
  mark('Wake API access ended on sign-out');
};
