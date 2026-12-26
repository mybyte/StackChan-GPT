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
  #activationPanel input[type=checkbox] { width:auto; }
  #activationPanel input[type=range] { padding:0; }
  #activationMeter { width:100%; }
  #activationHistory li { margin-bottom:.65em; overflow-wrap:anywhere; }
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
  #refreshConversation { float:right; margin:0; width:auto; background:none; padding:4px; color:#6ee7b7; }
  #conversationStatus { clear:both; text-align:left; font-variant-numeric:tabular-nums; }
  #conversationStatus p { margin:6px 0; }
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
    <section class="card" aria-labelledby="activationTitle">
      <h2 id="activationTitle">Activation</h2>
      <details id="activationPanel">
        <summary>Tuning, wake service and diagnostics</summary>
        <p id="activationPhrase" class="sub"></p>
        <fieldset id="activationTuning" disabled>
          <div class="row">
            <div>
              <label for="gateDb">Noise gate <output id="gateValue"></output></label>
              <input id="gateDb" type="range" min="-6" max="24" value="0">
              <p class="sub">Lower for quieter speech. Raise if background noise triggers yellow.</p>
            </div>
            <div>
              <label for="sensitivity">Wake word sensitivity <output id="sensitivityValue"></output></label>
              <input id="sensitivity" type="range" min="0" max="100" value="50">
              <p class="sub">Higher makes it easier to reach purple and can send more clips.</p>
            </div>
          </div>
          <div class="row">
            <div>
              <label for="highPassHz">High-pass <output id="highPassValue"></output></label>
              <input id="highPassHz" type="range" min="0" max="1500" step="25" value="0">
              <p class="sub">Attenuates frequencies below the cutoff.</p>
            </div>
            <div>
              <label for="lowPassHz">Low-pass <output id="lowPassValue"></output></label>
              <input id="lowPassHz" type="range" min="0" max="7800" step="100" value="0">
              <p class="sub">Attenuates frequencies above the cutoff.</p>
            </div>
          </div>
          <label for="wakeVerification">Wake verification</label>
          <select id="wakeVerification">
            <option value="transcription">Local model + transcription</option>
            <option value="local">Local model only</option>
          </select>
          <p class="sub">Local-only mode skips the wake audio upload and may wake on similar sounds.</p>
          <label><input id="normalize" type="checkbox"> Normalize wake audio before sending</label>
          <div class="row">
            <div>
              <label for="wakeTimeout">Confirmation timeout in seconds</label>
              <input id="wakeTimeout" type="number" min="2" max="12" step=".1" value="4.5">
            </div>
            <div>
              <label for="wakeCooldown">Cooldown in seconds</label>
              <input id="wakeCooldown" type="number" min="1" max="15" step=".1" value="3">
            </div>
          </div>
          <button type="button" id="activationPreset">Preview sensitivity 75, normalization on, 8 s timeout</button>
          <div class="row">
            <button type="button" id="activationSave" class="btn-primary">Save tuning</button>
            <button type="button" id="activationRevert">Revert</button>
            <button type="button" id="activationDefaults">Preview defaults</button>
          </div>
          <p class="sub">Previews apply for two minutes. Saving keeps the settings after restart.</p>
        </fieldset>
        <div id="activationMessage" role="status"></div>

        <h3>Wake transcription service</h3>
        <form id="wakeProviderForm" method="post">
          <fieldset id="wakeProviderFields" disabled>
            <label for="wakeServiceMode">Service used to check the wake phrase</label>
            <select id="wakeServiceMode">
              <option value="main">Use main transcription settings</option>
              <option value="custom">Use separate wake service</option>
            </select>
            <div id="wakeCustomFields" hidden>
              <label for="wakeServiceUrl">HTTPS base URL</label>
              <input id="wakeServiceUrl" type="url" maxlength="512">
              <label for="wakeServiceModel">Transcription model</label>
              <input id="wakeServiceModel" maxlength="128">
              <label for="wakeServiceKey">Wake service API key</label>
              <input id="wakeServiceKey" type="password" maxlength="1024" autocomplete="new-password">
              <label><input id="wakeServiceNoKey" type="checkbox"> Use without an API key</label>
              <p id="wakeKeyHint" class="sub"></p>
            </div>
            <div class="row">
              <button type="submit" class="btn-primary">Save service</button>
              <button id="wakeProviderClear" type="button">Clear separate service</button>
            </div>
          </fieldset>
        </form>
        <div id="wakeProviderMessage" role="status"></div>
        <button id="activationReload" type="button">Reload tuning and service settings</button>

        <h3>Test and diagnose</h3>
        <p id="activationDestination" class="sub"></p>
        <p class="sub">Connection test checks TLS. The transcription test records one short clip on the robot after a countdown and sends it to the saved service. The provider may retain the clip.</p>
        <label><input id="activationTranscript" type="checkbox"> Show the test transcript for one minute</label>
        <div class="row">
          <button type="button" id="activationConnect" disabled>Test connection</button>
          <button type="button" id="activationRecord" disabled>Test wake transcription</button>
          <button type="button" id="activationCancel" disabled>Cancel test</button>
        </div>
        <div id="activationTestMessage" role="status"></div>
        <p><label for="activationMeter">Microphone level</label>
          <meter id="activationMeter" min="-90" max="0" value="-90"></meter>
          <span id="activationLevels" class="sub"></span></p>
        <p id="activationCounts" class="sub"></p>
        <ol id="activationHistory"></ol>
      </details>
    </section>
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
      <label for="ttsBaseUrl">Speech base URL (optional)</label>
      <input type="url" id="ttsBaseUrl" placeholder="https://speech.example.com/v1" pattern="https://.+">
      <p class="sub">Leave blank to use the OpenAI base URL. A separate service receives reply text without the OpenAI API key.</p>
      <div class="row">
        <div>
          <label for="compactTokens">Summarize chat at (tokens)</label>
          <input type="number" id="compactTokens" min="2000" max="100000" step="1" placeholder="30000">
        </div>
        <div>
          <label for="idleMinutes">New chat after (quiet minutes)</label>
          <input type="number" id="idleMinutes" min="1" max="1440" step="1" placeholder="5">
        </div>
      </div>
      <p class="sub">Tokens count the whole request, including the system prompt and tools. Leave a field blank for its default. Changes apply from your next message.</p>
      <button id="save" type="submit" class="btn-primary">Save OpenAI Configuration</button>
    </fieldset>
    </form>
    <button type="button" id="testBtn" class="btn-secondary">Test Servos &amp; RGB LEDs</button>
    <div id="status" role="status"></div>
    <p><a href="/web-search">Latest web search and source links</a></p>
  </div>
  <section class="card" aria-labelledby="conversationTitle">
    <button id="refreshConversation" type="button" aria-label="Refresh conversation status">Refresh</button>
    <h2 id="conversationTitle">Conversation memory</h2>
    <p class="sub">When a conversation ends after the quiet time, StackChan saves a short recap to the microSD card.
      New conversations start with the latest recaps, up to about 2,000 tokens. Recaps are encrypted on the card.</p>
    <div id="conversationStatus" role="status">
      <p id="recapCount">Loading...</p>
      <p id="turnCount"></p>
      <p id="contextSize"></p>
    </div>
    <button id="downloadRecaps" type="button" class="btn-secondary" disabled>Download recaps</button>
  </section>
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
  <section class="card" aria-labelledby="firmwareTitle">
    <h2 id="firmwareTitle">Firmware update</h2>
    <p id="firmwareVersion" class="sub"></p>
    <form id="firmwareForm" method="post">
      <fieldset id="firmwareControls" disabled>
        <label for="firmwareFile">Application binary (.bin)</label>
        <input id="firmwareFile" type="file" accept=".bin" required aria-describedby="firmwareHint">
        <p id="firmwareHint" class="sub">Use the stack-chan.bin from your firmware build. Keep StackChan powered during the update.</p>
        <button id="firmwareUpload" type="submit" class="btn-primary">Upload and restart</button>
      </fieldset>
    </form>
    <div id="firmwareStatus" role="status">Checking firmware update support...</div>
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
const fields = ['wakeWord', 'baseUrl', 'chatModel', 'ttsVoice', 'sttModel', 'ttsModel', 'ttsBaseUrl',
                'compactTokens', 'idleMinutes'];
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
async function refreshConversation() {
  byId('refreshConversation').disabled = true;
  byId('downloadRecaps').disabled = true;
  byId('recapCount').textContent = 'Loading...';
  try {
    const {turns, contextTokens, compactTokens, recaps, recapsEnabled} = await request('/api/conversation');
    byId('recapCount').textContent =
      recapsEnabled === false ? 'Recaps are off. This robot has no key to encrypt them.' :
      recaps === null ? 'Recaps saved: unavailable. Insert a microSD card.' : `Recaps saved: ${recaps}`;
    byId('turnCount').textContent = `Turns in this conversation: ${turns}`;
    byId('contextSize').textContent = `Context at the last reply: ${contextTokens.toLocaleString('en-US')} of ` +
      `${compactTokens.toLocaleString('en-US')} tokens`;
    byId('downloadRecaps').disabled = !recaps;
  } catch (error) {
    byId('recapCount').textContent = 'Could not load the conversation status. ' + error.message;
    byId('turnCount').textContent = byId('contextSize').textContent = '';
  } finally {
    byId('refreshConversation').disabled = false;
  }
}
byId('refreshConversation').addEventListener('click', refreshConversation);
byId('downloadRecaps').addEventListener('click', () => location.assign('/api/conversation/recaps'));
const firmwareControls = byId('firmwareControls');
const firmwareStatus = byId('firmwareStatus');
let firmwareMaxBytes = 0;
async function loadFirmwareInfo() {
  try {
    const {version, maxBytes} = await request('/api/firmware');
    byId('firmwareVersion').textContent = 'Installed version ' + version;
    firmwareMaxBytes = maxBytes;
    firmwareControls.disabled = !maxBytes;
    firmwareStatus.textContent = maxBytes ? '' : 'No inactive OTA application slot is available.';
  } catch (error) {
    firmwareStatus.textContent = 'Could not check firmware update support. ' + error.message;
  }
}
byId('firmwareForm').addEventListener('submit', async event => {
  event.preventDefault();
  const file = byId('firmwareFile').files[0];
  if (firmwareControls.disabled || !file) return;
  if (!/\.bin$/i.test(file.name) || !file.size || file.size > firmwareMaxBytes) {
    firmwareStatus.textContent = 'Choose a stack-chan.bin up to ' + firmwareMaxBytes.toLocaleString() + ' bytes.';
    return;
  }
  firmwareControls.disabled = true;
  firmwareStatus.textContent = 'Uploading and verifying firmware...';
  try {
    const result = await request('/api/firmware', file);
    firmwareStatus.textContent = result.message + ' Reload this page and sign in once it is back online.';
  } catch (error) {
    firmwareStatus.textContent = error.message;
    firmwareControls.disabled = false;
  }
});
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
    for (const base of [payload.baseUrl, payload.ttsBaseUrl].filter(Boolean)) {
      const url = new URL(base);
      if (url.protocol !== 'https:' || url.username || url.password || url.search || url.hash) {
        throw Error('Enter an HTTPS base URL without credentials, a query or a fragment.');
      }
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
const activationPanel = byId('activationPanel');
let activationRevision;
let activationTestId = 0;
let activationTimer;
let activationLoaded = false;
let activationOperations = Promise.resolve();
let activationPollGeneration = 0;
let activationSavedDestination = '';
const activationFields = ['gateDb', 'sensitivity', 'highPassHz', 'lowPassHz',
                          'wakeVerification', 'normalize', 'wakeTimeout', 'wakeCooldown'];
function tuningLabels() {
  byId('gateValue').textContent = byId('gateDb').value + ' dB';
  byId('sensitivityValue').textContent = byId('sensitivity').value;
  for (const name of ['highPass', 'lowPass']) {
    const hz = Number(byId(name + 'Hz').value);
    byId(name + 'Value').textContent = hz ? hz + ' Hz' : 'Off';
  }
}
function drawTuning(data) {
  activationRevision = data.revision;
  const t = data.effective;
  byId('gateDb').value = t.gateDb;
  byId('sensitivity').value = t.sensitivity;
  byId('highPassHz').value = t.highPassHz ?? 0;
  byId('lowPassHz').value = t.lowPassHz ?? 0;
  byId('wakeVerification').value = t.verifyTranscription === false ? 'local' : 'transcription';
  byId('normalize').checked = t.normalize;
  byId('wakeTimeout').value = t.timeoutMs / 1000;
  byId('wakeCooldown').value = t.cooldownMs / 1000;
  for (const id of ['gateDb', 'sensitivity', 'highPassHz', 'lowPassHz', 'activationPreset']) {
    byId(id).disabled = !data.tunable;
  }
  byId('activationPhrase').textContent = data.phrase + (data.tunable ? '' : ' · Local tuning unavailable');
  byId('activationTuning').disabled = false;
  tuningLabels();
}
function drawWakeService(data) {
  activationRevision = data.revision;
  byId('wakeServiceMode').value = data.custom ? 'custom' : 'main';
  byId('wakeServiceUrl').value = data.url;
  byId('wakeServiceModel').value = data.model;
  byId('wakeServiceKey').value = '';
  byId('wakeServiceNoKey').checked = Boolean(data.url && !data.keyConfigured);
  byId('wakeServiceKey').disabled = byId('wakeServiceNoKey').checked;
  byId('wakeKeyHint').textContent = data.keyConfigured
    ? 'A key is saved. Enter a new key when changing the address.'
    : 'Enter a service key or select the option for a service that accepts unauthenticated HTTPS.';
  byId('wakeCustomFields').hidden = !data.custom;
  activationSavedDestination = data.destination;
  byId('activationDestination').textContent = 'Saved destination · ' + (data.destination || 'Unavailable');
  byId('wakeProviderFields').disabled = false;
}
function activationAction(status, action) {
  activationOperations = activationOperations.then(async () => {
    try { byId(status).textContent = await action(); }
    catch (error) { byId(status).textContent = error.message; }
  });
  return activationOperations;
}
async function changeTuning(action, preset) {
  return activationAction('activationMessage', async () => {
    const payload = {
      action, revision:activationRevision, gateDb:Number(byId('gateDb').value),
      sensitivity:Number(byId('sensitivity').value), normalize:byId('normalize').checked,
      highPassHz:Number(byId('highPassHz').value), lowPassHz:Number(byId('lowPassHz').value),
      verifyTranscription:byId('wakeVerification').value !== 'local',
      timeoutMs:Math.round(Number(byId('wakeTimeout').value) * 1000),
      cooldownMs:Math.round(Number(byId('wakeCooldown').value) * 1000)
    };
    if ((action === 'save' || action === 'preview') && payload.lowPassHz && payload.highPassHz >= payload.lowPassHz) {
      throw Error('High-pass frequency must be below the low-pass frequency.');
    }
    if (preset) Object.assign(payload, {sensitivity:75, normalize:true, timeoutMs:8000});
    const result = await request('/api/activation', payload);
    // Keep an edit made while the previous preview was sending.
    const snapshot = activationFields.map(id => id === 'normalize' ? byId(id).checked : byId(id).value);
    drawTuning(result);
    if (action === 'preview' && !preset) {
      activationFields.forEach((id, i) => {
        if (id === 'normalize') byId(id).checked = snapshot[i];
        else byId(id).value = snapshot[i];
      });
      tuningLabels();
    }
    return result.preview ? 'Preview active for two minutes.' : 'Saved tuning active.';
  });
}
async function changeWakeService(clear) {
  return activationAction('wakeProviderMessage', async () => {
    const result = await request('/api/activation/provider', {
      clear, revision:activationRevision, custom:byId('wakeServiceMode').value === 'custom',
      url:byId('wakeServiceUrl').value, model:byId('wakeServiceModel').value, key:byId('wakeServiceKey').value,
      noKey:byId('wakeServiceNoKey').checked
    });
    drawWakeService(result);
    return clear ? 'Separate service cleared.' : 'Wake service saved.';
  });
}
const displayDb = value => Number(value).toFixed(0) + ' dBFS';
function drawActivationStatus(data) {
  const {counts} = data;
  byId('activationMeter').value = data.inputDb;
  byId('activationLevels').textContent = data.ready
    ? (data.speech ? 'Speech · ' : '') + displayDb(data.inputDb) +
      ' · background ' + displayDb(data.backgroundDb) + ' · gate ' + displayDb(data.gateDb)
    : 'Waiting for wake audio';
  byId('activationCounts').textContent =
    counts.speech + ' speech events · ' + counts.localPasses + ' local passes (' + counts.quietHits +
    ' without yellow) · ' + counts.requests + ' remote requests · ' + counts.accepted +
    ' confirmed · ' + counts.listening + ' listening';
  byId('activationCancel').disabled = !data.testId;
  byId('activationConnect').disabled = byId('activationRecord').disabled = !!data.testId || !activationSavedDestination;
  const rows = data.attempts.map(a => {
    const row = document.createElement('li');
    const parts = ['#' + a.id + (a.manual ? ' · Test' : '') + ' · ' + a.outcome, a.elapsedMs + ' ms'];
    if (a.httpStatus) parts.push('HTTP ' + a.httpStatus);
    if (a.pair) {
      const p = a.pair;
      const n = value => Number(value).toFixed(2);
      parts.push(n(p.first) + ' / ' + n(p.firstCutoff) + ', ' + n(p.second) + ' / ' + n(p.secondCutoff) +
        ' (score / cutoff, margin ' + n(p.margin) + (p.filtered ? ', treble filter active)' : ')'));
    }
    if (a.clip) parts.push(a.clip.durationMs + ' ms audio · ' + displayDb(a.clip.inputDb) + ' → ' +
      displayDb(a.clip.outputDb) + ' · peak ' + displayDb(a.clip.peakDb) +
      ' · ' + a.clip.clipped + ' clipped samples' + (a.clip.trailingSpeech ? ' · speech at clip end' : ''));
    if (a.ledOverride) parts.push('LED override active');
    if (a.transcript && byId('activationTranscript').checked) parts.push('“' + a.transcript + '”');
    if (a.stages.length > 1) parts.push(a.stages.join(' → '));
    row.textContent = parts.join(' · ');
    return row;
  });
  byId('activationHistory').replaceChildren(...rows);
  const test = data.attempts.find(a => a.id === (activationTestId || data.testId));
  if (test) byId('activationTestMessage').textContent = test.outcome;
}
async function pollActivation(generation) {
  if (!activationPanel.open || generation !== activationPollGeneration) return;
  try {
    if (!document.hidden) {
      const status = await request('/api/activation/status');
      if (generation === activationPollGeneration) drawActivationStatus(status);
    }
  } catch (error) {
    if (generation === activationPollGeneration) byId('activationTestMessage').textContent = error.message;
  } finally {
    if (generation === activationPollGeneration) {
      activationTimer = setTimeout(() => pollActivation(generation), 500);
    }
  }
}
async function activationTest(action) {
  await activationAction('activationTestMessage', async () => {
    const result = await request('/api/activation/test', {
      action, showTranscript:byId('activationTranscript').checked, destination:activationSavedDestination
    });
    if (result.testId) activationTestId = result.testId;
    return result.testId ? 'Test queued.' : 'Test stopped.';
  });
}
function clearTestTranscript() {
  byId('activationTranscript').checked = false;
  byId('activationHistory').replaceChildren();
  fetch('/api/activation/test', {
    method:'POST', headers:{'Content-Type':'application/json', 'X-StackChan':'1'},
    body:JSON.stringify({action:'hideTranscript'}), keepalive:true
  }).catch(() => {});
}
activationPanel.addEventListener('toggle', async () => {
  const generation = ++activationPollGeneration;
  clearTimeout(activationTimer);
  if (!activationPanel.open) {
    if (byId('activationTranscript').checked) clearTestTranscript();
    return;
  }
  try {
    if (!activationLoaded) {
      drawTuning(await request('/api/activation'));
      drawWakeService(await request('/api/activation/provider'));
      activationLoaded = true;
    }
    pollActivation(generation);
  } catch (error) { byId('activationMessage').textContent = error.message; }
});
activationFields.forEach(id => {
  byId(id).addEventListener('input', tuningLabels);
  byId(id).addEventListener('change', () => changeTuning('preview'));
});
byId('activationPreset').addEventListener('click', () => changeTuning('preview', true));
byId('activationSave').addEventListener('click', () => changeTuning('save'));
byId('activationRevert').addEventListener('click', () => changeTuning('revert'));
byId('activationDefaults').addEventListener('click', () => changeTuning('defaults'));
byId('activationReload').addEventListener('click', () => activationAction('activationMessage', async () => {
  drawTuning(await request('/api/activation'));
  drawWakeService(await request('/api/activation/provider'));
  return 'Settings reloaded.';
}));
byId('wakeServiceMode').addEventListener('change', () => {
  byId('wakeCustomFields').hidden = byId('wakeServiceMode').value !== 'custom';
});
byId('wakeServiceNoKey').addEventListener('change', () => {
  const key = byId('wakeServiceKey');
  key.disabled = byId('wakeServiceNoKey').checked;
  if (key.disabled) key.value = '';
});
byId('wakeProviderForm').addEventListener('submit', event => { event.preventDefault(); changeWakeService(false); });
byId('wakeProviderClear').addEventListener('click', () => changeWakeService(true));
byId('activationConnect').addEventListener('click', () => activationTest('connection'));
byId('activationRecord').addEventListener('click', () => activationTest('transcription'));
byId('activationCancel').addEventListener('click', () => activationTest('cancel'));
byId('activationTranscript').addEventListener('change', () => {
  if (!byId('activationTranscript').checked) clearTestTranscript();
});
window.addEventListener('pagehide', () => {
  if (byId('activationTranscript').checked) clearTestTranscript();
});
loadCfg().catch(error => { byId('keyBadge').textContent = error.message; }).finally(refreshNvs);
loadPrompt();
loadFirmwareInfo();
refreshConversation();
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
