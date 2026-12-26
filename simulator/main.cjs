const { app, BrowserWindow, dialog, ipcMain, Menu, protocol, session } = require('electron');
const { readFile, stat, mkdtemp, realpath, rm } = require('node:fs/promises');
const { join, extname, basename } = require('node:path');
const { tmpdir } = require('node:os');
const { createHash } = require('node:crypto');
const { serveGuest } = require('./host-network.cjs');
const { portalBridge, handlePortal, portalUrl } = require('./portal.cjs');

const origin = 'stackchan://desktop';
const smoke = process.argv.includes('--smoke-test');
const smokeOption = name => {
  const index = process.argv.indexOf(name);
  return index < 0 ? undefined : process.argv[index + 1];
};
const smokeAssets = new Map();
let customSmoke;
let window, closing = false, saved = false, quitting = false;
let disconnect, bridge, portalWindow;
app.setName('StackChan Simulator');
protocol.registerSchemesAsPrivileged([{
  scheme: 'stackchan',
  privileges: { standard: true, secure: true, supportFetchAPI: true, corsEnabled: true, stream: true }
},{
  scheme: 'stackchan-config',
  privileges: { standard: true, secure: true, supportFetchAPI: true }
}]);

const types = {
  '.html':'text/html', '.css':'text/css', '.js':'text/javascript', '.woff2':'font/woff2',
  '.svg':'image/svg+xml', '.glb':'model/gltf-binary', '.wasm':'application/wasm', '.bin':'application/octet-stream'
};

async function selectedFile(file, extension, maxBytes) {
  const source = await realpath(file);
  if ([file, source].some(name => /\.env|[\\/]\.private(?:[\\/]|$)/i.test(name)) ||
      extname(source).toLowerCase() !== extension) throw new Error();
  const {size} = await stat(source);
  if (size <= 0 || size > maxBytes) throw new Error();
  return readFile(source);
}

async function mergedFirmware(file) {
  const data = await selectedFile(file, '.bin', 16 * 1024 * 1024);
  if (data.length < 0x10000 || data[0] !== 0xe9 || data.readUInt16LE(12) !== 9 ||
      data.readUInt16LE(0x8000) !== 0x50aa) throw new Error();
  return data;
}

async function loadSmokeAssets() {
  const firmware = smokeOption('--smoke-firmware');
  const pack = smokeOption('--smoke-sd-pack');
  if (!firmware && !pack) return;
  if (!firmware || !pack) throw new Error();
  const blob = await selectedFile(pack, '.sca', 768 * 1024);
  if (blob.length < 12 || blob.toString('ascii', 0, 4) !== 'SCA1') throw new Error();
  smokeAssets.set('/emu/vendor/firmware.bin', await mergedFirmware(firmware));
  smokeAssets.set('/emu/vendor/bender.bin', blob);
  customSmoke = {animatedNeutral: blob.readUInt16LE(8) > 1};
  const login = smokeOption('--smoke-activation-login');
  if (login) {
    const config = JSON.parse((await selectedFile(login, '.json', 2048)).toString('utf8'));
    if (typeof config.password !== 'string' || !/^[a-zA-Z0-9_-]{32}$/.test(config.password)) throw new Error();
    customSmoke.activationPassword = config.password;
    const tlsFixture = smokeOption('--smoke-activation-tls');
    if (tlsFixture) {
      customSmoke.timers = process.argv.includes('--smoke-timers');
      customSmoke.gateway = process.argv.includes('--smoke-gateway');
      // These two are single --name=value tokens: Electron on Windows will not start with
      // further arguments after a bare URL.
      const joined = name => process.argv.find(a => a.startsWith(name + '='))?.slice(name.length + 1);
      const gatewayUrl = joined('--smoke-gateway-url');
      customSmoke.transcriptionFixture = gatewayUrl
        ? await require('./scripts/gateway-live-fixture.cjs')(tlsFixture, gatewayUrl,
          joined('--smoke-gateway-key-file'))
        : customSmoke.gateway ? await require('./scripts/gateway-fixture.cjs')(tlsFixture)
        : await require('./scripts/transcription-fixture.cjs')(tlsFixture, customSmoke.timers);
      const clip = smokeOption('--smoke-activation-wake-clip');
      if (clip) {
        const wav = await selectedFile(clip, '.wav', 12 * 1024 * 1024);
        if (wav.toString('ascii', 0, 4) !== 'RIFF' || wav.toString('ascii', 8, 12) !== 'WAVE') throw new Error();
        customSmoke.wakeClip = await realpath(clip);
      }
    }
  }
}

async function registerAssets() {
  const html = await readFile(join(__dirname, 'ui/index.html'), 'utf8');
  const imports = html.match(/<script type="importmap">([^<]+)<\/script>/)[1].replace(/\r\n/g, '\n');
  const hash = createHash('sha256').update(imports).digest('base64');
  protocol.handle('stackchan', async request => {
    const url = new URL(request.url);
    const path = url.pathname;
    const mime = types[extname(path)];
    if (url.host !== 'desktop' || !mime || request.method !== 'GET' ||
        !/^\/(ui|assets|emu)\/[a-zA-Z0-9_./-]+$/.test(path) || path.includes('..') || path.includes('/.')) {
      return new Response(null, {status: 404});
    }
    try {
      return new Response(smokeAssets.get(path) ?? await readFile(join(__dirname, path)), {headers: {
        'Content-Type': mime,
        'Content-Security-Policy': "default-src 'none'; script-src 'self' 'wasm-unsafe-eval' 'sha256-" + hash +
          "'; style-src 'self'; worker-src 'self'; connect-src 'self' blob:; img-src 'self' blob: data:; font-src 'self'; media-src 'self' blob:; base-uri 'none'; form-action 'none'",
        'Cross-Origin-Opener-Policy': 'same-origin',
        'Cross-Origin-Embedder-Policy': 'require-corp',
        'Cross-Origin-Resource-Policy': 'same-origin'
      }});
    } catch { return new Response(null, {status: 404}); }
  });
}

function trusted(contents, url) {
  return contents === window?.webContents && typeof url === 'string' &&
    (url === origin || url.startsWith(origin + '/'));
}

function configurePortal() {
  const portalSession = session.fromPartition('stackchan-config');
  const isPortalUrl = url => url.startsWith(portalUrl);
  portalSession.setPermissionRequestHandler((_contents, _permission, respond) => respond(false));
  portalSession.setPermissionCheckHandler(() => false);
  portalSession.on('will-download', event => event.preventDefault());
  portalSession.webRequest.onBeforeRequest(({url}, respond) => respond({cancel:!isPortalUrl(url)}));
  portalSession.protocol.handle('stackchan-config', request => handlePortal(request, closing ? null : bridge));
  ipcMain.on('portal:open', event => {
    if (!trusted(event.sender,event.senderFrame?.url) || closing) return;
    if (portalWindow) {
      if (portalWindow.isMinimized()) portalWindow.restore();
      if (!smoke) portalWindow.focus();
      return;
    }
    portalWindow = new BrowserWindow({
      parent:window, title:'StackChan-Konfiguration', show:false,
      width:880, height:800, minWidth:460, minHeight:480,
      autoHideMenuBar:true, backgroundColor:'#f6f7f8',
      webPreferences:{
        session:portalSession, sandbox:true, contextIsolation:true,
        nodeIntegration:false, spellcheck:false, offscreen:smoke
      }
    });
    portalWindow.webContents.setWindowOpenHandler(() => ({action:'deny'}));
    portalWindow.webContents.on('will-frame-navigate', event => {
      if (!event.isMainFrame || !isPortalUrl(event.url)) event.preventDefault();
    });
    portalWindow.on('page-title-updated', event => event.preventDefault());
    portalWindow.on('closed', () => { portalWindow = null; });
    if (!smoke) portalWindow.once('ready-to-show', () => portalWindow?.show());
    portalWindow.loadURL(portalUrl + '_connecting').catch(() => {});
  });
  ipcMain.on('portal:close', event => {
    if (trusted(event.sender,event.senderFrame?.url)) portalWindow?.destroy();
  });
}

function configurePermissions() {
  configurePortal();
  ipcMain.on('board:network', (event, local) => {
    const [port] = event.ports;
    if (!port || !trusted(event.sender, event.senderFrame?.url) ||
        event.senderFrame !== window.webContents.mainFrame || closing) return port?.close();
    disconnect?.();
    const connection = bridge = portalBridge(port);
    const closeNetwork = serveGuest(port, {
      local:local === true, isolated:Boolean(customSmoke), testPorts:customSmoke?.transcriptionFixture?.ports,
      now:customSmoke?.timers ? customSmoke.transcriptionFixture.main.timer.now : undefined,
    });
    disconnect = () => {
      connection.close();
      closeNetwork();
      bridge = null;
    };
  });
  const allowed = new Set(['media', 'speaker-selection', 'audioCapture', 'videoCapture']);
  session.defaultSession.setPermissionCheckHandler((contents, permission, url) =>
    trusted(contents, url) && allowed.has(permission));
  session.defaultSession.setPermissionRequestHandler((contents, permission, respond, details) => {
    respond(trusted(contents, details.requestingUrl ?? contents?.getURL()) && allowed.has(permission));
  });
  ipcMain.handle('firmware:select', async event => {
    if (!trusted(event.sender, event.senderFrame?.url)) return;
    const { canceled, filePaths } = await dialog.showOpenDialog(window, {
      title: 'Zusammengeführtes Flash-Abbild öffnen',
      filters: [{name: 'ESP32-S3 Firmware', extensions: ['bin']}], properties: ['openFile']
    });
    if (canceled) return;
    const file = filePaths[0];
    try {
      const data = await mergedFirmware(file);
      return {data, name: basename(file)};
    } catch { return {error:true}; }
  });
  ipcMain.on('board:saved', event => {
    if (!closing || !trusted(event.sender, event.senderFrame?.url)) return;
    saved = true;
    window.close();
  });
}

function createWindow() {
  closing = saved = false;
  window = new BrowserWindow({
    title: 'StackChan Simulator', width: 1160, height: 812,
    minWidth: 850, minHeight: 640, useContentSize: true,
    backgroundColor: '#f6f7f8', show: false, icon: join(__dirname, 'assets/icon.png'),
    webPreferences: {
      preload: join(__dirname, 'preload.cjs'), sandbox: true, nodeIntegration: false,
      contextIsolation: true, webSecurity: true, spellcheck: false, backgroundThrottling: false,
      additionalArguments:customSmoke?.wakeClip ? ['--stackchan-raw-fixture-mic'] : [],
      offscreen: smoke
    }
  });
  window.webContents.setWindowOpenHandler(() => ({action:'deny'}));
  window.webContents.on('will-navigate', event => event.preventDefault());
  window.on('close', event => {
    if (saved || window.webContents.isCrashed()) return;
    event.preventDefault();
    if (closing) return;
    closing = true;
    portalWindow?.destroy();
    window.webContents.send('board:save');
    const pending = window;
    setTimeout(() => { if (!pending.isDestroyed()) pending.destroy(); }, 22000).unref();
  });
  window.on('closed', () => {
    portalWindow?.destroy();
    disconnect?.();
    disconnect = null;
    window = null;
    if (quitting && process.platform === 'darwin') app.quit();
  });
  if (!smoke) window.once('ready-to-show', () => window.show());
  return window.loadURL(origin + '/ui/index.html');
}

async function start() {
  let scratch;
  if (smoke) {
    await loadSmokeAssets();
    // An isolated browser profile and Chromium's virtual camera/mic only.
    scratch = await mkdtemp(join(tmpdir(), 'stackchan-smoke-'));
    app.setPath('userData', scratch);
    app.commandLine.appendSwitch('use-fake-device-for-media-stream');
    app.commandLine.appendSwitch('use-fake-ui-for-media-stream');
    if (customSmoke?.wakeClip) app.commandLine.appendSwitch('use-file-for-fake-audio-capture', customSmoke.wakeClip);
    app.commandLine.appendSwitch('mute-audio');
  } else if (!app.requestSingleInstanceLock()) {
    app.quit();
    return;
  }
  app.on('second-instance', () => {
    if (window?.isMinimized()) window.restore();
    window?.show();
  });
  await app.whenReady();
  await registerAssets();
  configurePermissions();
  Menu.setApplicationMenu(process.platform === 'darwin' ? Menu.buildFromTemplate([
    {role:'appMenu'}, {role:'editMenu'}, {role:'windowMenu'}
  ]) : null);
  if (smoke) {
    const options = {output:smokeOption('--smoke-output'), custom:customSmoke};
    const code = await require('./scripts/smoke.cjs')(createWindow, () => window, !app.isPackaged, () => portalWindow, options).then(() => 0, () => 1);
    customSmoke?.transcriptionFixture?.close();
    window?.destroy();
    await session.defaultSession.clearStorageData().catch(() => {});
    // Electron keeps browser-profile locks until exit, especially on Windows.
    await rm(scratch, {recursive:true, force:true}).catch(() => {});
    app.exit(code);
    return;
  }
  await createWindow();
  app.on('activate', () => { if (!window) createWindow(); });
}
app.on('before-quit', () => { quitting = true; });
app.on('window-all-closed', () => {
  if (process.platform !== 'darwin' && !smoke) app.quit();
});
start().catch(() => {
  if (!smoke) dialog.showErrorBox('StackChan Simulator', 'Die Anwendung konnte nicht gestartet werden.');
  app.exit(1);
});
