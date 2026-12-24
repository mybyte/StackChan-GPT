import assert from 'node:assert/strict';
import test from 'node:test';
import { Media, pcm16, uyvy } from '../ui/media.js';
import { MediaBridge } from '../emu/media-bridge.js';

test('capture blocks use the I²S clock and clamp to signed PCM', () => {
  for (const hz of [44100, 48000]) {
    const pcm = pcm16(new Float32Array(hz / 50).fill(0.5), 24000);
    assert.equal(pcm.length, 480);
    assert.ok(pcm.every(x => x === 16384));
  }
  assert.deepEqual([...pcm16([1.2, 1, 0.6, -0.6, -1, -1.2], 150)], [32767, 0, -32768]);
});

test('camera sends QVGA UYVY, with the two luminance samples in the correct slots', () => {
  assert.deepEqual([...uyvy([0, 0, 0, 255, 255, 255, 255, 255])], [128, 16, 128, 235]);
  assert.deepEqual([...uyvy([255, 0, 0, 255, 255, 0, 0, 255])], [90, 82, 240, 82]);
  assert.equal(uyvy(new Uint8Array(320 * 240 * 4)).length, 320 * 240 * 2);
});

test('ESP-EMU bridge respects the actual I²S rate, pause and DVP queue', () => {
  const outbound = [], writes = [], images = [];
  const mic = new EventTarget(), amp = new EventTarget();
  mic.postMessage = data => writes.push(data);
  amp.postMessage = () => {};
  const chip = {
    camera_attach_host_source(value) { this.attached = value; },
    camera_set_fps(value) { this.fps = value; },
    camera_capturing: () => true,
    camera_host_queue_len: () => images.length,
    camera_push_frame_fmt: (...args) => images.push(args),
  };
  const bridge = new MediaBridge(chip, { mic, amp }, data => outbound.push(data));
  try {
    assert.equal(writes[0].kind, 'feed');
    assert.equal(chip.attached, true);
    assert.equal(chip.fps, 20);
    mic.dispatchEvent(new MessageEvent('message', { data: { type: 'audio_rate', hears: 24000 } }));
    assert.deepEqual(outbound.at(-1), { type: 'micRate', rate: 24000 });
    const block = { type: 'microphone', rate: 24000, pcm: Int16Array.of(42) };
    bridge.handle(block);
    bridge.handle({ ...block, rate: 16000 });
    assert.equal(writes.length, 2);
    assert.equal(writes[1].buf, block.pcm.buffer);
    amp.dispatchEvent(new MessageEvent('message', { data: { type: 'audio_rate', sounds: 24000 } }));
    amp.dispatchEvent(new MessageEvent('message', { data: { type: 'audio', bytes: Uint8Array.of(1, 0) } }));
    assert.equal(outbound.at(-1).type, 'speaker');
    const frame = { type: 'frame', pixels: new Uint8Array(320 * 240 * 2) };
    bridge.handle(frame);
    bridge.handle(frame);
    assert.equal(images.length, 1);
    assert.deepEqual(images.pop(), [frame.pixels, 0x59565955, 320, 240]);
    bridge.pause();
    bridge.handle(block);
    bridge.handle(frame);
    assert.equal(writes.length, 2);
    assert.equal(images.length, 0);
    bridge.resume();
    bridge.handle({ type: 'frame', pixels: null });
    assert.deepEqual([...images[0][0].slice(0, 4)], [128, 16, 128, 16]);
  } finally {
    bridge.stop();
  }
  assert.equal(chip.attached, false);
});

function devices(t, getUserMedia) {
  const host = new EventTarget();
  host.enumerateDevices = async () => [{ kind: 'videoinput', deviceId: 'desk', label: 'Camera' }];
  host.getUserMedia = getUserMedia;
  const storage = {
    getItem() { return this.saved ?? null; },
    setItem(key, value) { this.saved = value; },
  };
  for (const [obj, name, value] of [[navigator, 'mediaDevices', host], [globalThis, 'localStorage', storage]]) {
    const original = Object.getOwnPropertyDescriptor(obj, name);
    Object.defineProperty(obj, name, { value, configurable: true });
    t.after(() => original ? Object.defineProperty(obj, name, original) : delete obj[name]);
  }
  const state = { errors: [] };
  const media = new Media({
    emu: {}, video: { play: async () => {} }, onLevel() {},
    onError: message => state.errors.push(message),
    onDevices: devices => Object.assign(state, devices),
    onState: next => Object.assign(state, next),
  });
  t.after(() => media.stop());
  return { media, state };
}

test('capture is opt-in, previews can be cancelled and disconnected tracks are released', async t => {
  const track = { stops: 0, stop() { this.stops++; } };
  const requests = [];
  const { media, state } = devices(t, async request => {
    requests.push(request);
    return { getTracks: () => [track] };
  });
  await media.init();
  assert.equal(requests.length, 0);
  assert.equal(state.cameras[1].id, 'desk');
  const enabled = { ...media.settings, camera: 'desk', cameraEnabled: true };
  assert.equal(await media.preview(enabled), true);
  assert.equal(requests[0].video.deviceId.exact, 'desk');
  assert.equal(state.camera, true);
  assert.equal(media.settings.cameraEnabled, false);
  await media.cancel();
  assert.equal(track.stops, 1);
  assert.equal(await media.apply(enabled), true);
  assert.equal(media.settings.cameraEnabled, true);
  track.onended();
  assert.equal(state.camera, false);
  assert.equal(track.stops, 2);
  assert.equal(state.errors.length, 1);
});

test('revoking consent while the OS prompt is open releases a late stream', async t => {
  const request = Promise.withResolvers();
  const { media } = devices(t, () => request.promise);
  let stopped = false;
  const pending = media.apply({ cameraEnabled: true });
  await media.cancel();
  request.resolve({ getTracks: () => [{ stop() { stopped = true; } }] });
  assert.equal(await pending, false);
  assert.equal(stopped, true);
  assert.equal(media.settings.cameraEnabled, false);
});
