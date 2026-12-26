// Run the actual Electron window without showing it, using a fresh browser profile.
// Assertions and images never contain real user devices, storage or credentials.
const { mkdir, writeFile } = require('node:fs/promises');
const { join } = require('node:path');
const { setTimeout: sleep } = require('node:timers/promises');
const assert = require('node:assert/strict');

module.exports = async function smoke(open, current, screenshots, portal, {output, custom} = {}) {
  const out = output ?? join(__dirname, '../test-output');
  if (screenshots || output) await mkdir(out, {recursive:true});
  const run = script => current().webContents.executeJavaScript(script, true);
  const checks = [];
  const mark = note => { checks.push(note); console.log('SIMTEST ' + note); };
  const report = async passed => {
    if (output) await writeFile(join(out, 'result.json'), JSON.stringify({passed, checks}, null, 2) + '\n');
  };
  const snap = async (name, target = current()) => {
    if (!screenshots) return;
    await sleep(350);
    const capture = await target.webContents.capturePage();
    await writeFile(join(out, name + '.png'), capture.toPNG());
  };
  const wait = async (label, condition, timeout = 20000, check = run) => {
    const start = Date.now();
    while (Date.now() - start < timeout) {
      if (await check(condition)) return mark(label);
      await sleep(180);
    }
    mark('Timed out at ' + label);
    throw new Error();
  };
  const click = id => run('document.getElementById("' + id + '").click()');
  const inPortal = script => portal()?.webContents.executeJavaScript(script).catch(() => false);
  const openPortal = async () => {
    await click('open-portal');
    await wait('Portal page ready', '!!document.querySelector("h1")', 65000, inPortal);
    assert.equal(await inPortal('!!document.querySelector("#accessForm #code")?.checkVisibility() && !!document.querySelector("#submit")'), true);
    mark('Firmware HTTPS setup form loaded');
    await snap('portal', portal());
    assert.equal(await inPortal(`fetch('/api/config', {mode:'same-origin'}).then(r => r.status)`), 401);
    mark('Portal requires sign-in');
    // A new board needs setup. The firmware returns 409 on login before
    // checking credentials, but would reject missing CSRF headers with 403.
    assert.equal(await inPortal(`fetch('/api/login', {
      method:'POST', mode:'same-origin', body:'{}',
      headers:{'X-StackChan':'1', 'Content-Type':'application/json'}
    }).then(r => r.status)`), 409);
    mark('Portal POST reached firmware');
  };
  const status = expected => 'document.body.dataset.status === "' + expected + '"';
  const switchNetwork = async mode => {
    await run(`document.getElementById("network-mode").value="${mode}"; document.getElementById("network-mode").dispatchEvent(new Event("change"))`);
    await click('apply-network');
    await wait('Network mode ' + mode, `localStorage.getItem('network-mode') === '${mode}' && ` + status('running'));
  };
  const loaded = 'document.querySelector("#sd.active") && document.querySelector("#loader").hidden';
  // Sample the planet, shell and teeth from the emulated ILI9342, then
  // check for eye movement. Mounting a card alone doesn't prove playback.
  const avatar = `(() => {
    const lcd = document.getElementById('lcd').getContext('2d');
    return [[39,40,255,150,115],[175,75,173,194,214],[163,145,255,247,189]].every(([x,y,...rgb]) => {
      const pixel = lcd.getImageData(x,y,1,1).data;
      return rgb.every((c,i) => Math.abs(c-pixel[i]) <= 3);
    });
  })()`;
  const eye = "document.getElementById('lcd').getContext('2d').getImageData(135,99,50,21).data.join(',')";
  const color = "(document.getElementById('lcd').getContext('2d').getImageData(30,40,1,1).data)";
  const welcome = color+'[2]>240 && '+color+'[0]>210 && '+color+'[0]<250 && '+
    "(document.getElementById('lcd').getContext('2d').getImageData(55,188,1,1).data[0] < 225)";
  try {
    const opened = open();
    current().webContents.on('console-message', (_event, details) => {
      const msg = details?.message || '';
      for (const warning of ['Content Security Policy', 'Failed to load', 'TypeError', 'SyntaxError','ReferenceError','NotSupportedError','SecurityError','SharedArrayBuffer','Failed to fetch','WebGL context']) {
        if (msg.includes(warning)) mark(warning);
      }
    });
    await opened;
    mark('Page loaded');
    await wait('Board running', status('running'), 35000);
    await wait('3D model loaded', '!!document.querySelector("#model canvas")');
    await wait('Live LCD and SD card', '!!(' + loaded + ')', 35000);
    if (custom) {
      await wait('Firmware loaded the supplied microSD avatar', 'document.body.dataset.sdAvatar === "true"', 60000);
      if (custom.animatedNeutral) {
        const frame = "document.getElementById('lcd').toDataURL()";
        const previous = await run(frame);
        await wait('Animated avatar updates the LCD', frame, 30000, async script => (await run(script)) !== previous);
      }
      await snap('avatar');
      if (custom.activationPassword) {
        await require('./activation-smoke.cjs')({
          password:custom.activationPassword, click, wait, status, mark, inPortal, portal, run,
          transcriptionFixture:custom.transcriptionFixture,
          timers:custom.timers, gateway:custom.gateway, snap,
          automatic:Boolean(custom.wakeClip),
        });
      }
      await report(true);
      return;
    }
    await wait('Bender drawn by firmware', avatar, 60000);
    const first = await run(eye);
    await wait('Bender animation advances', eye, 30000, async script => (await run(script)) !== first);
    await wait('Virtual WiFi connected', 'document.querySelector("#network").dataset.state === "connected"', 35000);
    await wait('Guest SNTP synchronized via host', 'document.querySelector("#network").dataset.synced === "true"', 25000);
    await sleep(2200);
    await snap('bender');
    await click('network');
    await snap('network');
    await openPortal();
    portal().close();
    await click('network');
    await switchNetwork('lan');
    await wait('Online profile reconnects', 'document.querySelector("#network").dataset.synced === "true" && document.querySelector("#network-label").textContent === "Host + LAN"', 45000);
    await click('network');
    await wait('Bender survives restart', avatar, 60000);
    await openPortal();
    portal().close();
    await click('network');
    await switchNetwork('offline');
    await wait('Offline profile', 'document.querySelector("#network").dataset.state==="inactive" && ' + status('running'));
    await wait('Welcome panel',welcome);
    await sleep(1100);
    await snap('welcome');
    await click('pause');
    await wait('Paused',status('paused'));
    await click('pause');
    await wait('Resumed',status('running'));
    await click('help');
    await wait('Mouse help opens','document.getElementById("instructions").matches(":popover-open")');
    await click('help');
    await click('firmware');
    await wait('Firmware menu opens','document.getElementById("firmware-menu").matches(":popover-open")');
    await click('firmware');
    const {x,y} = await run(`(() => {
      const r = document.querySelector('#model canvas').getBoundingClientRect();
      return { x:Math.round(r.x+r.width/2-r.height*.04), y:Math.round(r.y+.54*r.height) };
    })()`);
    const pointer = type => current().webContents.sendInputEvent({type, x,y,button:'left',clickCount:1});
    pointer('mouseDown');
    await sleep(140);
    pointer('mouseUp');
    await wait('3D touch opened launcher', color + '[1]>150 && '+color+'[0]<100', 12000);
    await sleep(1300);
    await snap('launcher');
    await click('lcd-view');
    await wait('Display view active','document.body.dataset.view === "lcd"');
    await sleep(150);
    await snap('display');
    await click('model-view');
    await click('settings');
    await wait('Settings visible', 'document.getElementById("devices").open');
    await snap('settings');
    await click('micEnabled');
    await wait('Virtual microphone', 'document.querySelector("#mic").ariaPressed === "true"', 7000);
    await click('cameraEnabled');
    await wait('Virtual webcam', 'document.getElementById("preview").videoWidth > 0 && !document.getElementById("preview").hidden');
    await wait('Device selection', '["input","cam"].every(id => document.getElementById(id).options.length>1)');
    await snap('preview');
    if (await run('document.getElementById("output").options.length>1')) {
      await run('document.getElementById("output").selectedIndex=1; document.getElementById("output").dispatchEvent(new Event("change",{bubbles:true}))');
      mark('Non-default output selected');
    }
    await click('tone');
    await wait('Test tone', 'document.querySelector("#tone").classList.contains("playing")', 4000);
    await click('apply');
    await wait('Devices saved', '!document.getElementById("devices").open');
    await click('settings');
    await click('micEnabled');
    await click('cameraEnabled');
    await click('cancel');
    await wait('Cancel restores devices','document.querySelector("#camera").ariaPressed==="true" && document.querySelector("#mic").ariaPressed==="true"');
    await click('power');
    await wait('Saved on power off',status('stopped'));
    await wait('Capture released','document.getElementById("preview").srcObject === null && document.querySelector("#mic").ariaPressed==="false"');
    await wait('Power ready','!document.querySelector("#power").disabled');
    assert.ok(await run(`new Promise(resolve => {
      const request = indexedDB.open('stackchan-simulator');
      request.onsuccess = () => {
        const db = request.result;
        const cursor = db.transaction('boards').objectStore('boards').openCursor();
        cursor.onsuccess = () => {
          const value = cursor.result?.value;
          db.close();
          resolve(value?.card?.size > 0 && value.flash?.length === 16777216 &&
            new TextDecoder().decode(value.flash.slice(0x9000,0xd000)).includes('is_configed'));
        };
      };
    })`));
    mark('Saved NVS setup flag and SD image');
    await click('power');
    await wait('Saved device choices restored','document.querySelector("#camera").ariaPressed==="true" && document.querySelector("#mic").ariaPressed==="true"');
    await click('camera');
    await wait('Webcam off','!document.querySelector("#camera").disabled && document.getElementById("preview").srcObject === null');
    await click('mic');
    await wait('Microphone off','!document.querySelector("#mic").disabled && document.querySelector("#mic").ariaPressed==="false"');
    await wait('Restarted with storage','!!(' + loaded + ')', 35000);
    await sleep(2500);
    // Saving Skip bypasses the welcome page. Without Wi-Fi credentials the
    // firmware then displays its green Keyboard button on the network page.
    const keyboard = color.replace('30,40','120,222');
    await wait('Network setup after saved reboot', keyboard+'[0]<70 && '+keyboard+'[1]>130', 35000);
    current().setContentSize(860,650);
    await sleep(900);
    await snap('small');
    current().close();
    for (let i=0; current() && i<120; ++i) await sleep(100);
    assert.equal(current(),null);
    mark('Passed');
    await report(true);
  } catch {
    if (current()) {
      await snap('failed').catch(()=>{});
      const code = await run('document.body.dataset.status').catch(()=>null);
      if (['stopped','loading','running','paused','error'].includes(code)) mark('Board state ' + code);
    }
    mark('Failed');
    await report(false);
    throw new Error();
  }
};
