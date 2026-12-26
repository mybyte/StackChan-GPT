// SPDX-License-Identifier: MIT
// Exercise the embedded admin forms without a device or a browser.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const {test} = require('node:test');
const vm = require('node:vm');

const source = fs.readFileSync(path.join(__dirname, '../main/hal/admin_pages.h'), 'utf8');
const portal = source.slice(source.indexOf('kWebPortalHtml'), source.indexOf('kWebSearchHtml'));
const script = text => text.match(/<script>([\s\S]*?)<\/script>/)[1];

function model(name = 'example.bin', header = 'SCWAKE01Hey Bender') {
  const bytes = Buffer.alloc(74000);
  bytes.write(header);
  return Object.assign(new Blob([bytes]), {name});
}

async function openForm(enabled = true, firmwareMaxBytes = 0x4f0000) {
  const elements = {};
  for (const [, id] of portal.matchAll(/id="(\w+)"/g)) {
    elements[id] = {
      addEventListener(event, callback) { this[event] = callback; },
      setAttribute(key, value) { this[key] = value; },
      removeAttribute(key) { delete this[key]; },
      reset() { elements.wakeFile.files = []; },
      replaceChildren(...children) { this.children = children; },
    };
  }
  const uploads = [], prompts = [], settings = [], firmware = [];
  const activation = [];
  const downloads = [];
  const conversation = {turns:4, contextTokens:3210, compactTokens:30000, recaps:3};
  const baseline = {gateDb:0, sensitivity:50, normalize:false, timeoutMs:4500, cooldownMs:3000,
    verifyTranscription:true};
  let wakeRevision = 1;
  async function fetch(url, options) {
    if (url.startsWith('/api/activation')) {
      const payload = options.method === 'POST' ? JSON.parse(options.body) : undefined;
      activation.push({url, payload});
      if (url.endsWith('/status')) return Response.json({
        attempts:[], counts:{speech:0, localPasses:0, quietHits:0, requests:0, accepted:0, listening:0},
        inputDb:-45, backgroundDb:-60, gateDb:-51, ready:true, speech:false, testId:0
      });
      if (payload && Object.hasOwn(payload, 'revision')) {
        assert.equal(payload.revision, wakeRevision);
        wakeRevision++;
      }
      if (url.endsWith('/test')) return Response.json({testId:11});
      if (url.endsWith('/provider')) return Response.json({
        revision:wakeRevision, custom:payload?.custom ?? false, url:'', model:'', keyConfigured:false,
        destination:'https://example.test/v1'
      });
      return Response.json({revision:wakeRevision, tunable:true, phrase:'Hey Bender',
        effective:payload?.action === 'preview' ? payload : baseline, preview:payload?.action === 'preview'});
    }
    if (url === '/api/config') {
      if (options.method === 'POST') settings.push(options);
      return Response.json({localWakeWord: 'Hi StackChan', canUploadWakeWord: enabled,
                            baseUrl: 'https://example.test/v1'});
    }
    if (url === '/api/system-prompt') {
      if (options.method !== 'POST') {
        return new Response('Original prompt', {headers: {'X-Prompt-Source': 'sd'}});
      }
      prompts.push(options);
      if (prompts.length === 1) return Response.json({message: 'Check the card.'}, {status: 503});
      return Response.json({ok: true, message: 'Saved to microSD.'});
    }
    if (url === '/api/nvs') return Response.json({usedEntries: 1, availableEntries: 2});
    if (url === '/api/conversation') return Response.json(conversation);
    if (url === '/api/firmware') {
      if (options.method !== 'POST') return Response.json({version: '1.8.11', maxBytes: firmwareMaxBytes});
      firmware.push(options);
      if (firmware.length === 1) return Response.json({message: 'Firmware validation failed.'}, {status: 400});
      return Response.json({ok: true, message: 'Firmware verified. StackChan is restarting.'});
    }
    assert.equal(url, '/api/wake-word');
    uploads.push(options);
    if (uploads.length === 1) return Response.json({message: 'Check the card.'}, {status: 503});
    return Response.json({ok: true, localWakeWord: 'Hey Bender'});
  }
  vm.runInNewContext(script(source) + '\n' + script(portal), {
    fetch, Blob, TextDecoder, TextEncoder, URL, window: {addEventListener() {}},
    document: {getElementById: id => elements[id], createElement: () => ({})},
    location: {assign: url => downloads.push(url)},
    setTimeout: () => 1, clearTimeout() {},
  });
  await new Promise(resolve => setImmediate(resolve));
  const select = file => {
    elements.wakeFile.files = file ? [file] : [];
    return elements.wakeFile.change();
  };
  const submit = () => elements.wakeForm.submit({preventDefault() {}});
  const save = async form => {
    form.submit({preventDefault() {}});
    await new Promise(resolve => setImmediate(resolve));
  };
  const settle = () => new Promise(resolve => setImmediate(resolve));
  return {elements, uploads, prompts, settings, firmware, activation, downloads, conversation, settle,
    select, submit, save};
}

test('saves and clears a separate HTTPS speech service without changing chat', async () => {
  const {elements, settings, save} = await openForm();
  elements.apiKey.value = '';
  elements.ttsBaseUrl.value = 'http://example.test/v1';
  await save(elements.cfgForm);
  assert.equal(settings.length, 0);
  elements.ttsBaseUrl.value = 'https://speech.example.test:9443/v1';
  await save(elements.cfgForm);
  const config = JSON.parse(settings[0].body);
  assert.equal(config.baseUrl, 'https://example.test/v1');
  assert.equal(config.ttsBaseUrl, 'https://speech.example.test:9443/v1');
  elements.ttsBaseUrl.value = '';
  await save(elements.cfgForm);
  assert.equal(JSON.parse(settings[1].body).ttsBaseUrl, '');
});

test('shows the conversation status and downloads saved recaps', async () => {
  const {elements, downloads, conversation, settle} = await openForm();
  assert.equal(elements.recapCount.textContent, 'Recaps saved: 3');
  assert.equal(elements.turnCount.textContent, 'Turns in this conversation: 4');
  assert.equal(elements.contextSize.textContent, 'Context at the last reply: 3,210 of 30,000 tokens');
  assert.equal(elements.downloadRecaps.disabled, false);
  elements.downloadRecaps.click();
  assert.deepEqual(downloads, ['/api/conversation/recaps']);

  conversation.recaps = null;
  elements.refreshConversation.click();
  await settle();
  assert.match(elements.recapCount.textContent, /Insert a microSD card/);
  assert.equal(elements.downloadRecaps.disabled, true);

  conversation.recapsEnabled = false;
  elements.refreshConversation.click();
  await settle();
  assert.match(elements.recapCount.textContent, /Recaps are off/);
  assert.equal(elements.downloadRecaps.disabled, true);
});

test('saves and clears the conversation limits', async () => {
  const {elements, settings, save} = await openForm();
  elements.apiKey.value = '';
  elements.compactTokens.value = '4000';
  elements.idleMinutes.value = '12';
  await save(elements.cfgForm);
  const config = JSON.parse(settings[0].body);
  assert.equal(config.compactTokens, '4000');
  assert.equal(config.idleMinutes, '12');
  elements.compactTokens.value = '';
  elements.idleMinutes.value = '';
  await save(elements.cfgForm);
  assert.equal(JSON.parse(settings[1].body).compactTokens, '');
  assert.equal(JSON.parse(settings[1].body).idleMinutes, '');
});

test('previews tuning and keeps the separate provider and manual test on their own routes', async () => {
  const {elements, activation, save} = await openForm();
  elements.activationPanel.open = true;
  await elements.activationPanel.toggle();
  elements.sensitivity.value = '77';
  await elements.sensitivity.change();
  assert.equal(activation.find(x => x.payload?.action === 'preview').payload.sensitivity, 77);
  await elements.activationRevert.click();
  assert.equal(elements.sensitivity.value, 50);
  assert.equal(elements.wakeVerification.value, 'transcription');
  elements.wakeVerification.value = 'local';
  await elements.wakeVerification.change();
  await elements.activationSave.click();
  assert.equal(activation.find(x => x.payload?.action === 'save').payload.verifyTranscription, false);
  elements.wakeServiceMode.value = 'custom';
  elements.wakeServiceUrl.value = 'https://speech.example.test/v1';
  elements.wakeServiceModel.value = 'test-model';
  elements.wakeServiceKey.value = 'test-only-credential';
  await save(elements.wakeProviderForm);
  const provider = activation.find(x => x.url.endsWith('/provider') && x.payload);
  assert.equal(provider.payload.key, 'test-only-credential');
  assert.equal(elements.wakeServiceKey.value, '');
  elements.wakeServiceKey.value = 'unsaved-fixture-credential';
  elements.wakeServiceNoKey.checked = true;
  elements.wakeServiceNoKey.change();
  await save(elements.wakeProviderForm);
  const noKey = activation.filter(x => x.url.endsWith('/provider') && x.payload).at(-1);
  assert.equal(noKey.payload.noKey, true);
  assert.equal(noKey.payload.key, '');
  await elements.activationRecord.click();
  const test = activation.find(x => x.url.endsWith('/test'));
  assert.equal(test.payload.action, 'transcription');
  assert.equal('key' in test.payload, false);
});

test('uploads an app binary once, allows retry on failure, and stays disabled for reboot', async () => {
  const {elements, firmware, save} = await openForm(true, 4096);
  assert.equal(elements.firmwareVersion.textContent, 'Installed version 1.8.11');
  assert.equal(elements.firmwareControls.disabled, false);
  elements.firmwareFile.files = [Object.assign(new Blob([Buffer.alloc(4097)]), {name: 'merged.bin'})];
  await save(elements.firmwareForm);
  assert.equal(firmware.length, 0);

  const file = Object.assign(new Blob([Buffer.alloc(1024)]), {name: 'stack-chan.bin'});
  elements.firmwareFile.files = [file];
  await Promise.all([save(elements.firmwareForm), save(elements.firmwareForm)]);
  assert.equal(firmware.length, 1);
  assert.equal(firmware[0].headers['X-StackChan'], '1');
  assert.equal(firmware[0].headers['Content-Type'], 'application/octet-stream');
  assert.equal(firmware[0].body, file);
  assert.equal(elements.firmwareStatus.textContent, 'Firmware validation failed.');
  assert.equal(elements.firmwareControls.disabled, false);
  await save(elements.firmwareForm);
  assert.equal(firmware.length, 2);
  assert.match(elements.firmwareStatus.textContent, /StackChan is restarting/);
  assert.equal(elements.firmwareControls.disabled, true);
});

test('disables firmware upload if there is no inactive OTA slot', async () => {
  const {elements, firmware, save} = await openForm(true, 0);
  elements.firmwareFile.files = [Object.assign(new Blob(['image']), {name: 'stack-chan.bin'})];
  await save(elements.firmwareForm);
  assert.equal(elements.firmwareControls.disabled, true);
  assert.match(elements.firmwareStatus.textContent, /No inactive OTA application slot/);
  assert.equal(firmware.length, 0);
});

test('rejects a wrong file before sending a request', async () => {
  const {elements, uploads, select, submit} = await openForm();
  for (const file of [null, model('test.wav'), model('test.bin', 'bad format'),
                      Object.assign(new Blob(['short']), {name: 'test.bin'})]) {
    await select(file);
    assert.equal(elements.wakeUpload.disabled, true);
    await submit();
  }
  assert.equal(uploads.length, 0);
});

test('uploads once, keeps unsaved settings on error and activates on retry', async () => {
  const {elements, uploads, select, submit} = await openForm();
  elements.wakeWord.value = 'Unsaved name';
  const file = model('example.bin', 'SCWAKE02Hey Bender');
  await select(file);
  assert.match(elements.wakeStatus.textContent, /Hey Bender/);
  await Promise.all([submit(), submit()]);
  assert.equal(uploads.length, 1);
  assert.equal(uploads[0].method, 'POST');
  assert.equal(uploads[0].headers['X-StackChan'], '1');
  assert.equal(uploads[0].headers['Content-Type'], 'application/octet-stream');
  assert.equal(uploads[0].body, file);
  assert.equal(elements.wakeStatus.textContent, 'Check the card.');
  assert.equal(elements.localWakeWord.textContent, 'Hi StackChan');
  assert.equal(elements.wakeUpload.disabled, false);
  await submit();
  assert.equal(uploads.length, 2);
  assert.equal(elements.localWakeWord.textContent, 'Hey Bender');
  assert.equal(elements.wakeFile.files.length, 0);
  assert.equal(elements.wakeWord.value, 'Unsaved name');
});

test('disables uploads when the firmware lacks local wake support', async () => {
  const {elements, uploads, select, submit} = await openForm(false);
  assert.equal(elements.wakeControls.disabled, true);
  await select(model());
  await submit();
  assert.equal(uploads.length, 0);
});

test('saves long UTF-8 prompts separately from binary wake models and JSON settings', async () => {
  const {elements, uploads, prompts, settings, select, submit, save} = await openForm();
  assert.equal(elements.systemPrompt.value, 'Original prompt');
  assert.equal(elements.savePrompt.disabled, false);
  const text = '  Grüße, „Bender“! 🤖\n'.repeat(5000);
  elements.systemPrompt.value = text;
  elements.systemPrompt.input();
  assert.equal(elements.promptBytes.textContent, Buffer.byteLength(text).toLocaleString() + ' UTF-8 bytes');
  const file = model();
  await select(file);
  await save(elements.promptForm);
  assert.equal(elements.promptStatus.textContent, 'Check the card.');
  assert.equal(elements.savePrompt.disabled, false);
  assert.equal(elements.systemPrompt.value, text);
  await save(elements.promptForm);
  assert.equal(prompts.length, 2);
  assert.equal(prompts[1].headers['X-StackChan'], '1');
  assert.equal(prompts[1].headers['Content-Type'], 'text/plain; charset=utf-8');
  assert.equal(prompts[1].body, text);
  assert.equal(elements.promptStatus.textContent, 'Saved to microSD.');
  assert.equal(elements.wakeFile.files[0], file);
  assert.equal(uploads.length, 0);
  assert.equal(settings.length, 0);

  elements.systemPrompt.value = 'Unsaved edits';
  elements.apiKey.value = '';
  await save(elements.cfgForm);
  assert.equal(settings.length, 1);
  assert.equal(settings[0].headers['Content-Type'], 'application/json');
  assert.equal(settings[0].headers['X-StackChan'], '1');
  assert.ok(!('systemPrompt' in JSON.parse(settings[0].body)));
  assert.equal(elements.systemPrompt.value, 'Unsaved edits');
  await submit();
  await submit();
  assert.equal(elements.localWakeWord.textContent, 'Hey Bender');
  assert.equal(elements.systemPrompt.value, 'Unsaved edits');
  assert.equal(prompts.length, 2);
});
