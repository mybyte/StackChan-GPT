const storageKey = 'stackchan.media.v1';
const defaults = { input: '', output: '', camera: '', micEnabled: false, cameraEnabled: false };
const release = stream => stream?.getTracks().forEach(track => track.stop());

function settings(value) {
  const result = { ...defaults };
  for (const key of Object.keys(defaults)) {
    if (typeof value?.[key] === typeof defaults[key]) result[key] = value[key];
  }
  return result;
}

// Each block represents 20 ms, so the part's 24 kHz clock needs 480 samples
// even on a 44.1 or 48 kHz host. Average over each destination sample's span.
export function pcm16(samples, rate) {
  const result = new Int16Array(Math.round(rate / 50));
  const step = samples.length / result.length;
  for (let i = 0; i < result.length; i++) {
    const start = i * step;
    const end = Math.min(samples.length, (i + 1) * step);
    let sum = 0;
    for (let k = Math.floor(start); k < end; k++) {
      sum += samples[k] * (Math.min(k + 1, end) - Math.max(start, k));
    }
    result[i] = Math.max(-32768, Math.min(32767, Math.round(32768 * sum / step)));
  }
  return result;
}

// The CoreS3 GC0308 sends limited-range UYVY, two pixels sharing U and V.
export function uyvy(rgba) {
  const packed = new Uint8Array(rgba.length / 2);
  for (let p = 0, q = 0; p < rgba.length; p += 8) {
    const r = rgba[p], g = rgba[p + 1], b = rgba[p + 2];
    const r2 = rgba[p + 4], g2 = rgba[p + 5], b2 = rgba[p + 6];
    packed[q++] = 128 + ((-38 * (r + r2) - 74 * (g + g2) + 112 * (b + b2) + 256) >> 9);
    packed[q++] = 16 + ((66 * r + 129 * g + 25 * b + 128) >> 8);
    packed[q++] = 128 + ((112 * (r + r2) - 94 * (g + g2) - 18 * (b + b2) + 256) >> 9);
    packed[q++] = 16 + ((66 * r2 + 129 * g2 + 25 * b2 + 128) >> 8);
  }
  return packed;
}

export class Media {
  constructor({ emu, video, onDevices, onLevel, onState, onError, rawFixtureMic = false }) {
    Object.assign(this, { emu, video, onDevices, onLevel, onState, onError, rawFixtureMic });
    this.video.muted = this.video.playsInline = true;
    this.emu.onMedia = data => this.receive(data);
    this.changed = () => this.refresh();
    this.generation = 0;
    this.playAt = 0;
    this.micRate = 0;
    try {
      this.saved = settings(JSON.parse(localStorage.getItem(storageKey)));
    } catch {
      this.saved = { ...defaults };
    }
  }

  get settings() { return { ...this.saved }; }

  async init(activate = true) {
    navigator.mediaDevices?.addEventListener('devicechange', this.changed);
    await this.refresh();
    return activate ? this.preview(this.saved) : true;
  }

  async refresh() {
    let list = [];
    try {
      list = await navigator.mediaDevices.enumerateDevices();
    } catch {
      this.onError('Geräteliste nicht verfügbar. Bitte Systemzugriff prüfen.');
    }
    if (this.closed) return;
    const devices = (kind, label) => {
      const options = [{ id: '', label: 'Systemstandard' }];
      for (const item of list) {
        if (item.kind !== kind || !item.deviceId || item.deviceId === 'default') continue;
        options.push({ id: item.deviceId, label: item.label || label + ' ' + options.length });
      }
      return options;
    };
    this.onDevices({
      inputs: devices('audioinput', 'Mikrofon'),
      outputs: devices('audiooutput', 'Lautsprecher'),
      cameras: devices('videoinput', 'Kamera'),
    });
  }

  state() {
    this.onState({ mic: !!this.mic?.active, camera: !!this.camera?.active });
  }

  // Camera and microphone are independent. If the user changes a selection
  // or closes the dialog while a permission prompt is open, discard late streams.
  async capture(kind, enabled, id) {
    const existing = this[kind];
    if (enabled && existing?.id === id) return existing.ready;
    this.closeCapture(kind);
    if (!enabled) return true;
    const capture = { id, active: false };
    this[kind] = capture;
    capture.ready = this.openCapture(kind, capture);
    return capture.ready;
  }

  async openCapture(kind, capture) {
    const camera = kind === 'camera';
    const label = camera ? 'Kamera' : 'Mikrofon';
    try {
      const device = capture.id ? { deviceId: { exact: capture.id } } : {};
      // Preserve the supplied waveform during emulator replay. The guest still
      // runs its normal microphone frontend and wake detector.
      const processing = this.rawFixtureMic
        ? {echoCancellation:false, noiseSuppression:false, autoGainControl:false}
        : {echoCancellation:true, noiseSuppression:true};
      const constraints = camera
        ? { video: { ...device, width: { ideal: 640 }, height: { ideal: 480 }, frameRate: { ideal: 20 } } }
        : { audio: { ...device, channelCount: 1, ...processing } };
      const stream = await navigator.mediaDevices.getUserMedia(constraints);
      if (this[kind] !== capture) { release(stream); return false; }
      capture.stream = stream;
      stream.getTracks()[0].onended = () => {
        if (this[kind] !== capture) return;
        this.closeCapture(kind);
        this.onError(label + ' wurde getrennt.');
        this.refresh();
      };
      if (camera) {
        this.video.srcObject = stream;
        await this.video.play();
      } else {
        const ctx = this.context();
        await ctx.resume();
        this.worklet ??= ctx.audioWorklet.addModule(new URL('../emu/media-worklet.js', import.meta.url));
        await this.worklet;
        if (this.mic !== capture) return false;
        capture.source = ctx.createMediaStreamSource(stream);
        capture.tap = new AudioWorkletNode(ctx, 'stackchan-input', {
          channelCount: 1, channelCountMode: 'explicit',
        });
        capture.tap.port.onmessage = ({ data }) => {
          if (this.mic !== capture) return;
          this.onLevel(Math.min(1, data.rms * 5));
          if (!this.micRate) return;
          const pcm = pcm16(data.samples, this.micRate);
          this.emu.sendMedia({ type: 'microphone', rate: this.micRate, pcm }, [pcm.buffer]);
        };
        capture.source.connect(capture.tap).connect(ctx.destination);
      }
      if (this[kind] !== capture) return false;
      capture.active = true;
      this.state();
      await this.refresh();
      return this[kind] === capture;
    } catch (error) {
      if (this[kind] !== capture) return false;
      this.closeCapture(kind);
      this.onError(error.name === 'NotAllowedError'
        ? 'Zugriff auf ' + label + ' verweigert. Bitte Systemberechtigungen prüfen.'
        : label + ' nicht verfügbar. Bitte ein anderes Gerät wählen.');
      return false;
    }
  }

  closeCapture(kind) {
    const capture = this[kind];
    if (!capture) return;
    this[kind] = null;
    release(capture.stream);
    if (kind === 'camera') {
      this.video.srcObject = null;
      this.canvas = null;
    } else {
      capture.source?.disconnect();
      capture.tap?.disconnect();
      capture.tap?.port.close();
      this.onLevel(0);
    }
    this.state();
  }

  context() {
    return this.ctx ??= new AudioContext({ latencyHint: 'interactive' });
  }

  setMuted(muted) {
    this.muted = !!muted;
    if (this.speaker) this.speaker.gain.value = this.muted ? 0 : 1;
  }

  async selectOutput(id) {
    if (this.closed) return false;
    if (!id && !this.ctx) return true;
    try {
      const ctx = this.context();
      // Serialize async sink changes so a late preview cannot override Cancel.
      this.routing = (this.routing ?? Promise.resolve()).catch(() => {}).then(async () => {
        if ((ctx.sinkId ?? '') !== id) await ctx.setSinkId(id);
      });
      await this.routing;
      return true;
    } catch {
      this.onError('Ausgabe nicht verfügbar. Bitte ein anderes Gerät wählen.');
      return false;
    }
  }

  async preview(value) {
    if (this.closed) return false;
    const ticket = ++this.generation;
    const next = settings(value);
    const ready = await Promise.all([
      this.capture('mic', next.micEnabled, next.input),
      this.capture('camera', next.cameraEnabled, next.camera),
    ]);
    if (ticket !== this.generation) return false;
    const output = await this.selectOutput(next.output);
    return ticket === this.generation && output && ready.every(Boolean);
  }

  async apply(value) {
    const next = settings(value);
    if (!await this.preview(next)) return false;
    try {
      localStorage.setItem(storageKey, JSON.stringify(next));
      this.saved = next;
      return true;
    } catch {
      this.onError('Geräteauswahl konnte nicht gespeichert werden.');
      return false;
    }
  }

  cancel() { return this.preview(this.saved); }

  async testTone(output = '') {
    if (!await this.selectOutput(output)) return false;
    try {
      const ctx = this.context();
      await ctx.resume();
      const sine = ctx.createOscillator(), gain = ctx.createGain();
      const start = ctx.currentTime;
      sine.frequency.setValueAtTime(660, start);
      sine.frequency.setValueAtTime(880, start + 0.18);
      gain.gain.setValueAtTime(0, start);
      gain.gain.linearRampToValueAtTime(0.08, start + 0.025);
      gain.gain.exponentialRampToValueAtTime(0.001, start + 0.5);
      sine.connect(gain).connect(ctx.destination);
      sine.start(start);
      sine.stop(start + 0.51);
      return true;
    } catch {
      this.onError('Testton konnte nicht abgespielt werden.');
      return false;
    }
  }

  frame() {
    const video = this.video;
    if (!this.camera?.active || video.readyState < 2) return null;
    if (!this.canvas) {
      const surface = document.createElement('canvas');
      surface.width = 320;
      surface.height = 240;
      this.canvas = surface.getContext('2d', { willReadFrequently: true });
    }
    const w = video.videoWidth, h = video.videoHeight;
    const scale = Math.max(320 / w, 240 / h);
    this.canvas.drawImage(video, (320 - w * scale) / 2, (240 - h * scale) / 2, w * scale, h * scale);
    return uyvy(this.canvas.getImageData(0, 0, 320, 240).data);
  }

  receive(data) {
    if (this.closed) return;
    switch (data.type) {
      case 'micRate':
        this.micRate = data.rate;
        break;
      case 'speaker':
        this.play(data.bytes, data.rate);
        break;
      case 'frameRequest': {
        const pixels = this.frame();
        this.emu.sendMedia({ type: 'frame', pixels }, pixels ? [pixels.buffer] : []);
        break;
      }
      case 'cameraError':
        this.onError('Virtuelle Kamera konnte kein Bild empfangen.');
        break;
    }
  }

  play(bytes, rate) {
    if (this.muted || !bytes.length || !rate) return;
    const ctx = this.context();
    if (ctx.state !== 'running') { ctx.resume().catch(() => {}); return; }
    if (!this.speaker) {
      this.speaker = ctx.createGain();
      this.speaker.connect(ctx.destination);
    }
    // Drop old audio when the emulated chip gets ahead of wall time.
    if (this.playAt > ctx.currentTime + 0.25) return;
    if (this.playAt < ctx.currentTime + 0.015) this.playAt = ctx.currentTime + 0.06;
    const samples = new Int16Array(bytes.buffer, bytes.byteOffset, bytes.length / 2);
    const buffer = ctx.createBuffer(1, samples.length, rate);
    const out = buffer.getChannelData(0);
    for (let i = 0; i < samples.length; i++) out[i] = samples[i] / 32768;
    const source = ctx.createBufferSource();
    source.buffer = buffer;
    source.connect(this.speaker);
    source.start(this.playAt);
    this.playAt += buffer.duration;
  }

  suspendCapture() {
    this.generation++;
    this.micRate = 0;
    this.closeCapture('camera');
    this.closeCapture('mic');
  }

  stop() {
    this.closed = true;
    navigator.mediaDevices?.removeEventListener('devicechange', this.changed);
    this.suspendCapture();
    this.ctx?.close().catch(() => {});
  }
}
