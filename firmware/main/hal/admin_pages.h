/*
 * SPDX-FileCopyrightText: 2026 StackChan-GPT Contributors
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once
#include <array>
#include <cstddef>

namespace hal_openai {

// Assemble complete, NUL-terminated pages in flash. No copying at request time.
template <size_t... N>
constexpr auto admin_page(const char (&...parts)[N])
{
    std::array<char, ((N - 1) + ...) + 1> result{};
    size_t index = 0;
    auto append = [&](const auto& text) {
        for (size_t i = 0; i + 1 < sizeof(text); ++i) result[index++] = text[i];
    };
    (append(parts), ...);
    return result;
}

inline constexpr char kAdminHead[] = R"html(
<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>StackChan-GPT | Agent.ai</title>
<style>
  :root { --bg:#0f172a; --card:#1e293b; --accent:#10b981; --text:#f8fafc; --muted:#94a3b8; --border:#334155; }
  * { box-sizing:border-box; font-family:-apple-system,BlinkMacSystemFont,"Segoe UI",Roboto,sans-serif; }
  body { margin:0; padding:20px; background:var(--bg); color:var(--text); }
  .wrap { max-width:540px; margin:0 auto; }
  .card { background:var(--card); border:1px solid var(--border); border-radius:16px; padding:22px; margin-bottom:16px; box-shadow:0 10px 25px rgba(0,0,0,0.3); }
  h1,h2 { margin:0 0 6px; font-size:22px; color:#34d399; }
  h2 { font-size:18px; }
  a { color:#6ee7b7; }
  fieldset { border:0; margin:0; padding:0; min-width:0; }
  p.sub { margin:0 0 18px; color:var(--muted); font-size:14px; }
  label { display:block; font-size:13px; font-weight:600; margin:12px 0 6px; color:#cbd5e1; }
  input, select, textarea { width:100%; padding:10px 12px; border-radius:10px; border:1px solid var(--border); background:#0f172a; color:var(--text); font-size:14px; }
  textarea { min-height:200px; resize:vertical; line-height:1.5; }
  #promptBytes { display:block; font-size:12px; color:var(--muted); text-align:right; }
  .row { display:grid; grid-template-columns:repeat(2,minmax(0,1fr)); gap:12px; }
  button { width:100%; padding:12px; border:none; border-radius:10px; font-size:15px; font-weight:600; cursor:pointer; margin-top:14px; }
  .btn-primary { background:var(--accent); color:#052e16; }
  .btn-secondary { background:#2563eb; color:#fff; }
  button:disabled { opacity:.6; cursor:wait; }
  #logout, #refreshNvs { float:right; margin:0; width:auto; background:none; padding:4px; color:#6ee7b7; }
  #nvsStatus { clear:both; text-align:left; }
  #nvsMeter { width:100%; height:20px; margin:4px 0; }
  #nvsGroups { width:100%; border-collapse:collapse; font-size:14px; font-variant-numeric:tabular-nums; }
  #nvsGroups th, #nvsGroups td { padding:7px 0; border-bottom:1px solid var(--border); text-align:right; }
  #nvsGroups th { font-weight:500; color:#cbd5e1; }
  #nvsGroups th:first-child { text-align:left; }
  #nvsNote { margin:12px 0 0; }
  .badge { display:inline-block; padding:4px 10px; border-radius:999px; font-size:12px; font-weight:600; background:#064e3b; color:#6ee7b7; margin-bottom:10px; }
  #wakeForm { margin:8px 0 18px; padding:16px; background:#0f172a; border:1px solid var(--border); border-radius:12px; }
  #wakeForm h2 { font-size:16px; color:var(--text); }
  #wakeForm .sub { margin:6px 0 10px; line-height:1.45; }
  #localWakeWord { color:#6ee7b7; overflow-wrap:anywhere; }
  #wakeFile { border-style:dashed; cursor:pointer; padding:8px; }
  #wakeFile::file-selector-button { padding:7px 10px; border-radius:6px; border:0; margin-right:10px; background:#334155; color:#f8fafc; cursor:pointer; }
  #wakeStatus { text-align:left; line-height:1.4; }
  #wakeStatus:empty { margin:0; }
  #wakeStatus[data-error] { color:#fca5a5; }
  #wakeUpload:disabled { cursor:default; }
  [role=status] { margin-top:12px; font-size:14px; text-align:center; overflow-wrap:anywhere; }
  @media(max-width:420px) { .row { grid-template-columns:1fr; gap:0; } }
</style>
<script>
const byId = id => document.getElementById(id);
function validatedPassword() {
  const password = byId('newPassword').value;
  const bytes = new TextEncoder().encode(password).length;
  if (bytes < 12 || bytes > 128) throw Error('Use 12 to 128 UTF-8 bytes for the password.');
  if (password !== byId('confirmPassword').value) throw Error('The passwords do not match.');
  return password;
}
async function request(path, data) {
  const options = {cache:'no-store', mode:'same-origin', redirect:'error'};
  if (data !== undefined) {
    const text = typeof data === 'string';
    const binary = data instanceof Blob;
    const type = binary ? 'application/octet-stream' : text ? 'text/plain; charset=utf-8' : 'application/json';
    options.method = 'POST';
    options.headers = {'Content-Type':type, 'X-StackChan':'1'};
    options.body = text || binary ? data : JSON.stringify(data);
  }
  const response = await fetch(path, options);
  if (response.status === 401 && !byId('accessForm')) {
    location.replace('/');
    throw Error('Session expired. Please sign in again.');
  }
  if (response.ok && response.headers.has('X-Prompt-Source')) {
    return {text:await response.text(), source:response.headers.get('X-Prompt-Source')};
  }
  const result = await response.json().catch(() => null);
  if (!response.ok || !result || result.ok === false) {
    throw Error(result?.message || 'Request failed. Please try again.');
  }
  return result;
}
window.addEventListener('pageshow', event => { if (event.persisted) location.reload(); });
</script>
</head>
<body>
<div class="wrap">
  <div class="card">
    <noscript>Enable JavaScript to manage StackChan.</noscript>
)html";

inline constexpr char kNewPassword[] = R"html(
      <label for="newPassword">New password</label>
      <input id="newPassword" type="password" autocomplete="new-password" maxlength="128" required aria-describedby="hint">
      <p class="sub" id="hint">Use 12 to 128 UTF-8 bytes. Some characters count as several bytes.</p>
      <label for="confirmPassword">Confirm new password</label>
      <input id="confirmPassword" type="password" autocomplete="new-password" maxlength="128" required>
)html";

inline constexpr char kAccessEnd[] = R"html(
    </form>
    <div id="status" role="status"></div>
  </div>
</div>
<script>
byId('accessForm').addEventListener('submit', async event => {
  event.preventDefault();
  const button = byId('submit');
  const status = byId('status');
  button.disabled = true;
  status.textContent = 'Signing in...';
  try {
    if (byId('code')) {
      await request('/api/setup', {code:byId('code').value, password:validatedPassword()});
    } else {
      await request('/api/login', {password:byId('password').value});
    }
    byId('accessForm').reset();
    location.reload();
  } catch (error) {
    status.textContent = error.message;
    button.disabled = false;
  }
});
</script>
</body>
</html>
)html";

inline constexpr auto kSetupHtml = admin_page(kAdminHead, R"html(
    <div class="badge">StackChan-GPT</div>
    <h1>Set an admin password</h1>
    <p class="sub">On your StackChan, open SETUP &gt; Agent.ai to find the setup code.</p>
    <form id="accessForm" method="post">
      <label for="code">8-digit setup code</label>
      <input id="code" inputmode="numeric" pattern="[0-9]{8}" maxlength="8" autocomplete="one-time-code" required>
)html", kNewPassword, R"html(
      <button id="submit" class="btn-primary">Set password and sign in</button>
)html", kAccessEnd);

inline constexpr auto kLoginHtml = admin_page(kAdminHead, R"html(
    <div class="badge">StackChan-GPT</div>
    <h1>Admin sign-in</h1>
    <form id="accessForm" method="post">
      <label for="password">Admin password</label>
      <input id="password" type="password" autocomplete="current-password" maxlength="128" required>
      <button id="submit" class="btn-primary">Sign in</button>
)html", kAccessEnd);

inline constexpr auto kWebPortalHtml = admin_page(kAdminHead, R"html(
    <button id="logout" type="button">Sign out</button>
    <h1>StackChan-GPT (Agent.ai)</h1>
    <div id="logoutStatus" role="status"></div>
    <div class="badge" id="keyBadge">Loading...</div>
    <form id="wakeForm" method="post" aria-labelledby="wakeTitle">
      <h2 id="wakeTitle">Local wake word</h2>
      <p class="sub">Active phrase &middot; <strong id="localWakeWord">Loading...</strong></p>
      <fieldset id="wakeControls" disabled>
        <label for="wakeFile">Choose a trained model (.bin)</label>
        <input id="wakeFile" type="file" accept=".bin" required aria-describedby="wakeHint">
        <p id="wakeHint" class="sub">Replaces wake.bin on the microSD card and activates the new phrase immediately.</p>
        <button id="wakeUpload" type="submit" class="btn-primary" disabled>Upload and activate</button>
      </fieldset>
      <div id="wakeStatus" role="status"></div>
    </form>
    <form id="cfgForm" method="post">
    <fieldset id="settings" disabled>
      <label for="wakeWord">Device name</label>
      <input type="text" id="wakeWord" placeholder="StackChan">
      <label for="apiKey">OpenAI API Key</label>
      <input type="password" id="apiKey" placeholder="sk-proj-..." autocomplete="off">
      <label for="baseUrl">OpenAI Base URL (HTTPS only)</label>
      <input type="url" id="baseUrl" placeholder="https://api.openai.com/v1" required pattern="https://.+" title="Enter an HTTPS URL">
      <div class="row">
        <div>
          <label for="chatModel">Chat Model</label>
          <select id="chatModel">
            <option value="gpt-live">gpt-live (Realtime Live WS)</option>
            <option value="gpt-5.4-nano">gpt-5.4-nano</option>
            <option value="gpt-5.5">gpt-5.5</option>
            <option value="gpt-5.6-terra">gpt-5.6-terra</option>
            <option value="gpt-4o-mini">gpt-4o-mini (Fast)</option>
            <option value="gpt-4o">gpt-4o</option>
            <option value="gpt-4.1-mini">gpt-4.1-mini</option>
            <option value="gpt-4.1">gpt-4.1</option>
          </select>
        </div>
        <div>
          <label for="ttsVoice">TTS Voice</label>
          <select id="ttsVoice">
            <option value="marin">marin (GPT-Live)</option>
            <option value="cedar">cedar (GPT-Live)</option>
            <option value="nova">nova</option>
            <option value="alloy">alloy</option>
            <option value="shimmer">shimmer</option>
            <option value="echo">echo</option>
            <option value="fable">fable</option>
            <option value="onyx">onyx</option>
            <option value="coral">coral</option>
            <option value="ash">ash</option>
            <option value="sage">sage</option>
          </select>
        </div>
      </div>
      <div class="row">
        <div>
          <label for="sttModel">STT Model</label>
          <input type="text" id="sttModel" placeholder="whisper-1">
        </div>
        <div>
          <label for="ttsModel">TTS Model</label>
          <input type="text" id="ttsModel" placeholder="tts-1">
        </div>
      </div>
      <button id="save" type="submit" class="btn-primary">Save OpenAI Configuration</button>
    </fieldset>
    </form>
    <button type="button" id="testBtn" class="btn-secondary">Test Servos &amp; RGB LEDs</button>
    <div id="status" role="status"></div>
    <p><a href="/web-search">Latest web search and source links</a></p>
  </div>
  <section class="card" aria-labelledby="promptTitle">
    <h2 id="promptTitle">Robot persona</h2>
    <p class="sub">StackChan reads system_prompt.txt from the microSD card for each turn.
      The file is plain text. Keep secrets out of it.</p>
    <form id="promptForm">
      <label for="systemPrompt">System prompt</label>
      <textarea id="systemPrompt" rows="12" required disabled aria-describedby="promptBytes promptStatus"></textarea>
      <output id="promptBytes" for="systemPrompt"></output>
      <button id="savePrompt" type="submit" class="btn-primary" disabled>Save prompt to microSD</button>
    </form>
    <div id="promptStatus" role="status">Reading microSD...</div>
  </section>
  <section class="card" aria-labelledby="nvsTitle">
    <button id="refreshNvs" type="button" aria-label="Refresh storage usage">Refresh</button>
    <h2 id="nvsTitle">Settings storage (NVS)</h2>
    <div id="nvsStatus" role="status">Loading storage usage...</div>
    <div id="nvsDetails" hidden>
      <meter id="nvsMeter" aria-label="Usable NVS capacity in use" min="0" max="100" low="80" high="95" optimum="0"></meter>
      <table id="nvsGroups" aria-label="NVS usage by category">
        <thead><tr><th scope="col">Category</th><th scope="col">Entries</th><th scope="col">Bytes</th></tr></thead>
        <tbody>
          <tr><th scope="row">Admin &amp; TLS</th><td id="adminEntries"></td><td id="adminBytes"></td></tr>
          <tr><th scope="row">OpenAI</th><td id="openaiEntries"></td><td id="openaiBytes"></td></tr>
          <tr><th scope="row">Saved Wi-Fi</th><td id="wifiEntries"></td><td id="wifiBytes"></td></tr>
          <tr><th scope="row">System &amp; other</th><td id="otherEntries"></td><td id="otherBytes"></td></tr>
        </tbody>
      </table>
      <p class="sub" id="nvsNote"></p>
    </div>
  </section>
  <div class="card">
    <h2>Change admin password</h2>
    <form id="passwordForm" method="post">
      <label for="currentPassword">Current password</label>
      <input id="currentPassword" type="password" autocomplete="current-password" maxlength="128" required>
)html", kNewPassword, R"html(
      <button id="changePassword" class="btn-primary">Change password</button>
    </form>
    <div id="passwordStatus" role="status"></div>
  </div>
</div>
<script>
const fields = ['wakeWord', 'baseUrl', 'chatModel', 'ttsVoice', 'sttModel', 'ttsModel'];
let nvsRequest = 0;
async function refreshNvs() {
  const current = ++nvsRequest;
  const button = byId('refreshNvs');
  const status = byId('nvsStatus');
  button.disabled = true;
  status.textContent = 'Loading storage usage...';
  try {
    const {sizeBytes, usedEntries, availableEntries, groups} = await request('/api/nvs');
    if (current !== nvsRequest) return;
    const capacity = usedEntries + availableEntries;
    if (!capacity) throw Error('Storage usage is unavailable.');
    const percent = 100 * usedEntries / capacity;
    byId('nvsMeter').value = percent;
    status.textContent = `${usedEntries} of ${capacity} entries used (${+percent.toFixed(1)}%) · ${availableEntries} available`;
    byId('nvsGroups').hidden = !groups;
    if (groups) {
      for (const id of ['admin', 'openai', 'wifi', 'other']) {
        byId(id + 'Entries').textContent = groups[id];
        byId(id + 'Bytes').textContent = groups[id] * 32;
      }
    }
    byId('nvsNote').textContent = `${sizeBytes / 1024} KiB partition. Usable capacity excludes the system reserve. ` +
      'Each entry occupies 32 bytes including metadata. Larger settings use multiple entries.' +
      (groups ? '' : ' Category breakdown unavailable.');
    byId('nvsDetails').hidden = false;
  } catch (error) {
    if (current !== nvsRequest) return;
    byId('nvsDetails').hidden = true;
    status.textContent = error.message;
  } finally {
    if (current === nvsRequest) button.disabled = false;
  }
}
byId('refreshNvs').addEventListener('click', refreshNvs);
const wakeFile = byId('wakeFile');
const wakeUpload = byId('wakeUpload');
const wakeStatus = byId('wakeStatus');
let uploading = false;
wakeFile.addEventListener('change', async () => {
  const file = wakeFile.files[0];
  wakeUpload.disabled = true;
  wakeStatus.removeAttribute('data-error');
  wakeStatus.textContent = '';
  if (!file) return;
  try {
    if (!/\.bin$/i.test(file.name) || file.size !== 74000) {
      throw Error('Choose a 74,000-byte model exported by train.py.');
    }
    const header = new Uint8Array(await file.slice(0, 72).arrayBuffer());
    if (wakeFile.files[0] !== file) return;
    const end = header.indexOf(0, 8);
    const decoder = new TextDecoder('utf-8', {fatal:true});
    if (!['SCWAKE01', 'SCWAKE02'].includes(decoder.decode(header.slice(0, 8))) || end <= 8) {
      throw Error('Unsupported model format. Export it again with train.py.');
    }
    wakeStatus.textContent = 'Selected phrase · ' + decoder.decode(header.slice(8, end));
    wakeUpload.disabled = false;
  } catch (error) {
    if (wakeFile.files[0] !== file) return;
    wakeStatus.setAttribute('data-error', '');
    wakeStatus.textContent = error.message;
  }
});
byId('wakeForm').addEventListener('submit', async event => {
  event.preventDefault();
  const file = wakeFile.files[0];
  if (uploading || !file || wakeUpload.disabled || byId('wakeControls').disabled) return;
  uploading = true;
  wakeFile.disabled = wakeUpload.disabled = true;
  wakeStatus.removeAttribute('data-error');
  wakeStatus.textContent = 'Uploading and verifying on microSD...';
  try {
    const result = await request('/api/wake-word', file);
    byId('localWakeWord').textContent = result.localWakeWord || 'Updated';
    byId('wakeForm').reset();
    wakeStatus.textContent = 'Saved and active. Say the new phrase in standby.';
  } catch (error) {
    wakeStatus.setAttribute('data-error', '');
    wakeStatus.textContent = error.message;
    wakeUpload.disabled = false;
  } finally {
    uploading = false;
    wakeFile.disabled = false;
  }
});
async function loadCfg() {
  const config = await request('/api/config');
  byId('localWakeWord').textContent = config.localWakeWord;
  byId('wakeControls').disabled = !config.canUploadWakeWord;
  if (!config.canUploadWakeWord) wakeStatus.textContent = 'This firmware configuration does not support personal wake words.';
  byId('keyBadge').textContent = config.hasKey ? 'API key configured' : 'No API key configured';
  for (const id of fields) {
    const field = byId(id);
    const value = config[id] || '';
    if (value && field.options && !Array.from(field.options).some(option => option.value === value)) {
      field.add(new Option(value, value));
    }
    field.value = value;
  }
  byId('settings').disabled = false;
}
async function run(button, status, action) {
  byId(button).disabled = true;
  byId(status).textContent = 'Please wait...';
  try {
    byId(status).textContent = await action();
  } catch (error) {
    byId(status).textContent = error.message;
  } finally {
    byId(button).disabled = false;
  }
}
const promptField = byId('systemPrompt');
function countPrompt() {
  const bytes = new TextEncoder().encode(promptField.value).length;
  byId('promptBytes').textContent = bytes.toLocaleString() + ' UTF-8 bytes';
}
promptField.addEventListener('input', countPrompt);
async function loadPrompt() {
  try {
    const {text, source} = await request('/api/system-prompt');
    promptField.value = text;
    countPrompt();
    byId('promptStatus').textContent = source === 'sd' ? 'Loaded from microSD.' :
      source === 'default' ? 'No file yet. Showing the built-in prompt.' :
      'No microSD mounted. Showing the built-in prompt. Insert a card before saving.';
  } catch (error) {
    byId('promptStatus').textContent = 'Could not load the prompt. ' + error.message;
  } finally {
    promptField.disabled = false;
    byId('savePrompt').disabled = false;
  }
}
byId('promptForm').addEventListener('submit', event => {
  event.preventDefault();
  run('savePrompt', 'promptStatus', async () => {
    const text = promptField.value;
    if (!text.trim()) throw Error('Enter a system prompt.');
    const result = await request('/api/system-prompt', text);
    refreshNvs();
    return text === promptField.value ? result.message : 'Saved. You have newer unsaved edits.';
  });
});
byId('cfgForm').addEventListener('submit', event => {
  event.preventDefault();
  run('save', 'status', async () => {
    const payload = {apiKey:byId('apiKey').value.trim()};
    for (const id of fields) payload[id] = byId(id).value.trim();
    const url = new URL(payload.baseUrl);
    if (url.protocol !== 'https:' || url.username || url.password || url.search || url.hash) {
      throw Error('Enter an HTTPS base URL without credentials, a query or a fragment.');
    }
    const result = await request('/api/config', payload);
    byId('apiKey').value = '';
    refreshNvs();
    await loadCfg();
    return result.message || 'Configuration saved.';
  });
});
byId('testBtn').addEventListener('click', () => run('testBtn', 'status', async () => {
  await request('/api/test_hardware', {});
  return 'Servo and RGB LED test finished.';
}));
byId('passwordForm').addEventListener('submit', event => {
  event.preventDefault();
  run('changePassword', 'passwordStatus', async () => {
    await request('/api/password', {currentPassword:byId('currentPassword').value, password:validatedPassword()});
    byId('passwordForm').reset();
    refreshNvs();
    return 'Admin password changed.';
  });
});
byId('logout').addEventListener('click', () => run('logout', 'logoutStatus', async () => {
  await request('/api/logout', {});
  location.replace('/');
  return 'Signed out.';
}));
loadCfg().catch(error => { byId('keyBadge').textContent = error.message; }).finally(refreshNvs);
loadPrompt();
</script>
</body>
</html>
)html");

inline constexpr char kWebSearchHtml[] = R"html(<!doctype html><html lang="en"><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>StackChan web search</title>
<style>body{font:18px system-ui;max-width:700px;margin:24px auto;padding:16px;line-height:1.5}
#answer{white-space:pre-wrap}a{overflow-wrap:anywhere}</style>
<h1>Latest web search</h1><p>Most recent result since startup. Refresh after another search.</p>
<div id="answer">Loading...</div><p id="sources"></p><p><a href="/">OpenAI settings</a></p>
<script>
window.addEventListener('pageshow', event => { if (event.persisted) location.reload(); });
fetch('/api/web-search',{cache:'no-store', mode:'same-origin', redirect:'error'}).then(r=>{
  if (r.status === 401) location.replace('/');
  if (!r.ok) throw Error();
  return r.json();
}).then(d=>{
  const answer=document.getElementById('answer');answer.textContent=d.ok?'':d.error;
  if(d.ok){
    const chars=Array.from(d.answer||'');let offset=0;
    for(const c of (d.citations||[]).sort((a,b)=>a.start-b.start)){
      if(!/^https?:\/\//.test(c.url)||c.start<offset||c.end>chars.length||c.end<=c.start)continue;
      answer.append(document.createTextNode(chars.slice(offset,c.start).join('')));
      const a=document.createElement('a');a.href=c.url;a.target='_blank';a.rel='noopener noreferrer';
      a.textContent='['+(c.title||'Source')+']';answer.append(a);offset=c.end;
    }
    answer.append(document.createTextNode(chars.slice(offset).join('')));
  }
  if(d.ok) for(const [i,s] of (d.sources||[]).entries()) {
    if(!/^https?:\/\//.test(s.url))continue;
    const a=document.createElement('a');a.href=s.url;a.target='_blank';a.rel='noopener noreferrer';
    a.textContent='['+(i+1)+'] '+(s.title||s.url);
    document.getElementById('sources').append(a,document.createElement('br'));
  }
}).catch(()=>{document.getElementById('answer').textContent='Unable to load search result.'});
</script></html>)html";

}  // namespace hal_openai
