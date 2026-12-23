// SPDX-License-Identifier: MIT
// Exercise the embedded wake model, prompt and settings forms without a device or a browser.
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

async function openForm(enabled = true) {
  const elements = {};
  for (const [, id] of portal.matchAll(/id="(\w+)"/g)) {
    elements[id] = {
      addEventListener(event, callback) { this[event] = callback; },
      setAttribute(key, value) { this[key] = value; },
      removeAttribute(key) { delete this[key]; },
      reset() { elements.wakeFile.files = []; },
    };
  }
  const uploads = [], prompts = [], settings = [];
  async function fetch(url, options) {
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
    assert.equal(url, '/api/wake-word');
    uploads.push(options);
    if (uploads.length === 1) return Response.json({message: 'Check the card.'}, {status: 503});
    return Response.json({ok: true, localWakeWord: 'Hey Bender'});
  }
  vm.runInNewContext(script(source) + '\n' + script(portal), {
    fetch, Blob, TextDecoder, TextEncoder, URL, window: {addEventListener() {}},
    document: {getElementById: id => elements[id]},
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
  return {elements, uploads, prompts, settings, select, submit, save};
}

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
