import { Emulator } from '../emu/emulator.js';
import { Media } from './media.js';
import { createRobot } from './robot.js';

const $ = id => document.getElementById(id);
const pads = [...document.querySelectorAll('[data-zone]')];
const icon = name => '<svg class="icon" aria-hidden="true"><use href="../assets/icons.svg#' + name + '"></use></svg>';
for (const el of document.querySelectorAll('i[data-icon]')) el.outerHTML = icon(el.dataset.icon);
function setIcon(button, name) {
  $(button).querySelector('use').setAttribute('href', '../assets/icons.svg#' + name);
}
function tooltip(id, text) {
  $(id).title = text;
  $(id).setAttribute('aria-label', text);
}
let noticeTimer;
function notify(message) {
  clearTimeout(noticeTimer);
  $('message').textContent = message;
  $('message').hidden = false;
  noticeTimer = setTimeout(() => { $('message').hidden = true; }, 5300);
}
function dismissPopovers() {
  for (const p of document.querySelectorAll(':popover-open')) p.hidePopover();
}

const lcd = $('lcd');
const ctx = lcd.getContext('2d', {alpha:false});
let robot, state, pending = false, closing = false, view = 'model', zoom = 1;
let elapsed = 0, ticking, received = false;
let job = Promise.resolve();
const statusLabels = {running:'Läuft', paused:'Pausiert', loading:'Startet', stopped:'Aus', error:'Fehler'};
const savedNetwork = localStorage.getItem('network-mode');
let networkState = {};
const emu = new Emulator({
  network: ['lan','offline'].includes(savedNetwork) ? savedNetwork : 'host',
  onNetwork(value) {
    networkState = value;
    renderNetwork();
  },
  onFrame(image) {
    ctx.putImageData(image, 0, 0);
    robot?.refresh();
    if (!received) { received = true; $('loader').hidden = true; }
  },
  onState(update) {
    state = update;
    document.body.dataset.sdAvatar = String(Boolean(state.sdAvatar));
    if (robot) robot.setPose(state.yaw, state.pitch, state.leds);
    if (state.sdMounted && !$('sd').classList.contains('active')) setCard(true);
  },
  onStatus(status) {
    if (ticking != null) elapsed += performance.now() - ticking;
    ticking = status === 'running' ? performance.now() : null;
    if (status === 'stopped' || status === 'error') {
      if (dialog.open) { dialog.close(); draft = null; }
      media.suspendCapture();
    }
    if (status === 'running' && !closing && document.body.dataset.status === 'loading') {
      media.cancel();
    }
    if (['stopped','loading','error'].includes(status)) {
      window.desktop.closePortal();
      networkState = {};
      renderNetwork();
      setCard(false);
      received = false;
      elapsed = 0;
      state = null;
      delete document.body.dataset.sdAvatar;
      ctx.fillStyle = '#171a1c';
      ctx.fillRect(0,0,320,240);
      robot?.refresh();
      robot?.setPose(0,45,Array(12).fill('#000000'));
      $('loader').hidden = status !== 'loading';
    }
    tick();
    document.body.dataset.status = status;
    $('status').textContent = statusLabels[status];
    updateControls();
  },
  onError: notify
});

function renderNetwork() {
  const {ready, associated, synced, tcp, error, blocked, unreachable, manual} = networkState;
  const offline = emu.network === 'offline';
  const active = ['running','paused','loading'].includes(emu.status);
  const connected = ready && associated && !error;
  setIcon('network', offline || error ? 'wifi-off' : 'wifi');
  $('network').dataset.state = !active || offline ? 'inactive' : error || blocked || unreachable ? 'error' : connected ? 'connected' : 'pending';
  $('network').dataset.synced = String(Boolean(synced));
  $('network-label').textContent = offline ? 'Offline' : emu.network === 'lan' ? 'Host + LAN' : 'Host-Netzwerk';
  const message = offline ? 'Die Firmware ist vom Host-Netzwerk getrennt.'
    : !active ? 'Der Simulator ist ausgeschaltet.'
    : error ? 'Die Netzwerkverbindung wurde unterbrochen.'
    : !ready ? 'Host-Verbindung wird aufgebaut …'
      : !associated && manual ? 'Automatische Einrichtung nicht verfügbar. Wähle StackChan-Sim in der Firmware.'
    : !associated ? 'Host bereit. Die Firmware kann sich automatisch mit StackChan-Sim verbinden.'
      : blocked ? 'Lokales Ziel gesperrt. Wähle „Internet, lokale APIs und LAN“, um es zu erreichen.'
      : unreachable ? 'WLAN verbunden. Die letzte TCP-Verbindung zum Ziel ist fehlgeschlagen.'
    : 'Virtuelles WLAN verbunden.' + (synced ? ' Uhr synchronisiert.' : '') +
        (tcp ? ' Letzte TCP-Verbindung erfolgreich.' : '');
  $('network').title = $('network-state').textContent = message;
}
function networkSelection() {
  const mode = $('network-mode').value;
  $('apply-network').disabled = mode === emu.network || pending;
  $('network-note').textContent = mode === 'offline' ? 'Kein Zugriff auf das Netzwerk des Rechners.'
    : mode === 'lan' ? 'Nur für vertrauenswürdige Firmware. Lokale Dienste sind über host.stackchan.internal erreichbar.'
    : 'Die Firmware nutzt die Internetverbindung des Rechners. Du brauchst keine WLAN-Zugangsdaten.';
}
$('open-portal').onclick = () => {
  dismissPopovers();
  window.desktop.openPortal();
};
$('network-menu').onbeforetoggle = event => {
  if (event.newState === 'open') {
    $('network-mode').value = emu.network;
    networkSelection();
  }
};
$('network-mode').onchange = networkSelection;
$('apply-network').onclick = () => perform(async () => {
  const mode = $('network-mode').value;
  await emu.stop();
  emu.network = mode;
  localStorage.setItem('network-mode',mode);
  await emu.reset();
});

function tick() {
  const ms = elapsed + (ticking == null ? 0 : performance.now() - ticking);
  const seconds = Math.floor(ms / 1000);
  $('time').textContent = [Math.floor(seconds / 3600), Math.floor(seconds/60)%60, seconds%60]
    .map(n => String(n).padStart(2,'0')).join(':');
}
setInterval(tick, 500);
function setCard(ok) {
  $('sd').classList.toggle('active', ok);
  $('sd').title = ok ? 'microSD von der Firmware erkannt' : 'Virtuelle microSD · FAT32';
}
function updateControls() {
  const running = emu.status === 'running';
  const paused = emu.status === 'paused';
  $('open-portal').disabled = pending || !running || emu.network === 'offline';
  $('portal-note').textContent = emu.network === 'offline' ? 'Wähle einen Online-Modus für das Konfigurationsportal.'
    : paused ? 'Setze die Emulation fort, um das Portal zu öffnen.'
    : 'Den Code für die erste Anmeldung findest du auf dem StackChan unter SETUP → Agent.ai.';
  $('pause').disabled = pending || !(running || paused);
  $('pause').querySelector('span').textContent = paused ? 'Fortsetzen' : 'Pause';
  setIcon('pause', paused ? 'play' : 'pause');
  tooltip('power', (running || paused) ? 'Ausschalten und speichern' : 'Einschalten');
  for (const id of ['firmware','reset','power','network']) $(id).disabled = pending;
  for (const id of ['settings','mic','camera']) $(id).disabled = pending || !(running || paused);
  $('erase').disabled = pending || !emu.id;
  for (const pad of pads) {
    pad.disabled = !running || pending;
    if (pad.disabled) pad.classList.remove('is-down');
  }
}
function perform(action) {
  if (pending || closing) return;
  dismissPopovers();
  pending = true;
  updateControls();
  job = Promise.resolve().then(action).catch(() => {
    if (emu.status !== 'error') notify('Aktion fehlgeschlagen. Prüfe den lokalen Speicher.');
  }).finally(() => { pending = false; updateControls(); });
}
$('pause').onclick = () => emu.status === 'paused' ? emu.resume() : emu.pause();
$('reset').onclick = () => perform(() => emu.reset());
$('power').onclick = () => perform(() =>
  emu.status === 'running' || emu.status === 'paused' ? emu.stop() : emu.reset());
$('erase').onclick = () => {
  dismissPopovers();
  $('confirm').returnValue = '';
  $('confirm').showModal();
};
$('confirm').onclose = () => {
  if ($('confirm').returnValue !== 'erase') return;
  perform(async () => {
    await emu.clearStorage();
    await emu.reset();
    notify('Virtueller Speicher zurückgesetzt.');
  });
};
function loadFirmware(data, label) {
  return perform(async () => {
    await emu.stop();
    $('default-check').hidden = !!data;
    $('firmware-name').textContent = label;
    await emu.start(data);
  });
}
$('custom').onclick = async () => {
  dismissPopovers();
  const file = await window.desktop.selectFirmware();
  if (!file) return;
  if (file.error) return notify('Ein vollständiges ESP32-S3-Flash-Abbild mit Partitionstabelle wählen (.bin, bis 16 MB).');
  loadFirmware(file.data, file.name);
};
$('builtin').onclick = () => loadFirmware(undefined, 'Bender · SD');

function head(zone, down) {
  if (emu.status !== 'running') return;
  document.querySelector('[data-zone="' + zone + '"]').classList.toggle('is-down',down);
  emu.head(zone, down);
}
for (const [index,pad] of pads.entries()) {
  const bars = [7.5,12,16.5].map((y,i) => '<path class="' + (i===2-index?'zone':'') + '" d="M8 '+y+'h8"/>');
  pad.insertAdjacentHTML('afterbegin','<svg class="sensor" viewBox="0 0 24 24" aria-hidden="true"><rect x="3" y="2" width="18" height="20" rx="5"/>'+bars.join('')+'</svg>');
  const push = value => head(pad.dataset.zone, value);
  pad.onpointerdown = e => {
    if (e.button !== 0) return;
    pad.setPointerCapture(e.pointerId);
    push(true);
  };
  pad.onlostpointercapture = () => push(false);
  pad.onkeydown = e => { if (!e.repeat && [' ','Enter'].includes(e.key)) push(true); };
  pad.onkeyup = e => { if ([' ','Enter'].includes(e.key)) push(false); };
  pad.onblur = () => { if (pad.classList.contains('is-down')) push(false); };
}

function showView(name) {
  document.body.dataset.view = view = name;
  $('model-view').setAttribute('aria-pressed', view === 'model');
  $('lcd-view').setAttribute('aria-pressed', view === 'lcd');
  if (view === 'model') robot?.refresh();
}
$('model-view').onclick = () => showView('model');
$('lcd-view').onclick = () => showView('lcd');
let drag;
function directTouch(e, down) {
  const rect = lcd.getBoundingClientRect();
  emu.touch((e.clientX-rect.left)*320/rect.width,(e.clientY-rect.top)*240/rect.height,down);
}
lcd.onpointerdown = e => {
  if (drag || e.button !== 0) return;
  lcd.setPointerCapture(e.pointerId);
  directTouch(drag = e, true);
};
lcd.onpointermove = e => { if (drag?.pointerId === e.pointerId) directTouch(drag = e, true); };
function endDrag() {
  if (drag) directTouch(drag,false);
  drag = null;
}
lcd.onlostpointercapture = endDrag;
window.addEventListener('blur', endDrag);
function zoomView(factor) {
  if (view === 'model') return factor ? robot?.zoomBy(factor) : robot?.resetView();
  zoom = factor ? Math.min(1.09, Math.max(.45, zoom * factor)) : 1;
  lcd.style.scale = zoom;
}
$('in').onclick = () => zoomView(1.15);
$('out').onclick = () => zoomView(1/1.15);
$('fit').onclick = () => zoomView(0);
$('screen').onwheel = event => zoomView(event.deltaY > 0 ? 1/1.1 : 1.1);
$('expand').onclick = () => document.fullscreenElement ? document.exitFullscreen() : document.documentElement.requestFullscreen();
document.onfullscreenchange = () => {
  setIcon('expand', document.fullscreenElement ? 'shrink':'maximize');
  tooltip('expand', document.fullscreenElement ? 'Vollbild verlassen (F11)' : 'Vollbild (F11)');
};

// Capture is opt-in. The dialog owns a draft, so Cancel also rolls back live previews.
const dialog = $('devices');
let draft, devices, muted = localStorage.getItem('muted') === 'true';
function setToggle(id, on, enabledIcon, disabledIcon, title) {
  $(id).setAttribute('aria-pressed', on);
  $(id).title = title + (on ? ' ausschalten' : ' einschalten');
  setIcon(id,on ? enabledIcon : disabledIcon);
}
function listDevices() {
  if (!draft || !devices) return;
  for (const [id, key, list] of [['input','input',devices.inputs],['output','output',devices.outputs],['cam','camera',devices.cameras]]) {
    const select = $(id);
    select.replaceChildren(...list.map(({id,label}) => new Option(label, id)));
    if (!list.some(item => item.id === draft[key])) {
      select.add(new Option('Gerät nicht verfügbar',draft[key]));
    }
    select.value = draft[key];
  }
}
const media = new Media({
  emu, video: $('preview'), rawFixtureMic:window.desktop.rawFixtureMic,
  onDevices(value) { devices = value; listDevices(); },
  onLevel(value) { $('level').value = value; },
  onState({mic,camera}) {
    setToggle('mic',mic,'mic','mic-off','Mikrofon');
    setToggle('camera',camera,'video','video-off','Kamera');
    $('preview').hidden = !camera;
    $('mic-text').textContent = mic ? 'Eingangspegel' : 'Mikrofon aus';
  },
  onError(message) {
    if (!dialog.open) return notify(message);
    $('device-error').textContent = message;
    $('device-error').hidden = false;
  }
});
for (const [id, field] of [['mic','micEnabled'],['camera','cameraEnabled']]) {
  $(id).onclick = async () => {
    const enabled = $(id).getAttribute('aria-pressed') === 'true';
    $(id).disabled = true;
    if (!await media.apply({...media.settings, [field]:!enabled}) &&
        ['running','paused'].includes(emu.status)) await media.cancel();
    updateControls();
  };
}
function setMuted(value) {
  media.setMuted(muted = value);
  setToggle('audio', !muted, 'volume-2','volume-x','Ton');
  localStorage.setItem('muted', String(muted));
}
$('audio').onclick = () => setMuted(!muted);
setMuted(muted);
$('settings').onclick = () => {
  dismissPopovers();
  draft = media.settings;
  $('device-error').hidden = true;
  $('micEnabled').checked = draft.micEnabled;
  $('cameraEnabled').checked = draft.cameraEnabled;
  listDevices();
  dialog.showModal();
  media.refresh();
};
if (navigator.platform.startsWith('Mac')) document.querySelector('#instructions dd:last-child kbd').textContent = '⌘';
dialog.onchange = async () => {
  draft = {
    input:$('input').value, output:$('output').value, camera:$('cam').value,
    cameraEnabled:$('cameraEnabled').checked, micEnabled:$('micEnabled').checked
  };
  $('device-error').hidden = true;
  await media.preview(draft);
};
$('tone').onclick = async () => {
  $('device-error').hidden = true;
  if (await media.testTone($('output').value)) {
    $('tone').classList.add('playing');
    setTimeout(() => $('tone').classList.remove('playing'),550);
  }
};
$('apply').onclick = async () => {
  $('apply').disabled = true;
  if (await media.apply(draft)) {
    dialog.close();
    draft = null;
  }
  $('apply').disabled = false;
};
function cancel() {
  dialog.close();
  draft = null;
  media.cancel();
}
$('cancel').onclick = $('close').onclick = cancel;
dialog.oncancel = event => { event.preventDefault(); cancel(); };
document.onkeydown = event => {
  if (document.querySelector('dialog[open], :popover-open') || event.repeat) return;
  if (event.key === ',' && (event.ctrlKey || event.metaKey)) $('settings').click();
  else if (event.key === '0') $('fit').click();
  else if (event.key === 'F11') $('expand').click();
  else if (event.code === 'Space' && !event.target.matches('button:focus-visible')) $('pause').click();
  else return;
  event.preventDefault();
};
window.desktop.onClose(async () => {
  closing = true;
  document.body.inert = true;
  media.stop();
  if (emu.status === 'loading') await emu.stop();
  await job;
  await emu.stop();
  robot?.dispose();
});
createRobot($('model'), lcd, (x,y,down) => emu.touch(x,y,down), head).then(result => {
  robot = result;
  if (state) robot.setPose(state.yaw,state.pitch,state.leds);
  robot.refresh();
}).catch(() => {
  $('model-view').disabled = true;
  showView('lcd');
  notify('WebGL nicht verfügbar. Die Displayansicht bleibt bedienbar.');
});
media.init(false);
perform(() => emu.start());
