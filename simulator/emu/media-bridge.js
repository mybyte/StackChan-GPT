// Runs in the ESP-EMU worker. CoreS3 emulates the I²C control registers.
// The separate I²S parts and the S3's DVP host input carry the actual samples.
const width = 320, height = 240, fps = 20;
const uyvy = 0x59565955; // V4L2 fourcc for the GC0308 mode in firmware/sdkconfig.defaults

export class MediaBridge {
  constructor(emu, { mic, amp }, send) {
    this.emu = emu;
    this.mic = mic;
    this.amp = amp;
    this.send = send;
    this.micRate = this.ampRate = 0;
    this.onMic = ({ data }) => {
      if (data.type !== 'audio_rate') return;
      this.micRate = data.hears;
      if (this.timer) this.send({ type: 'micRate', rate: this.micRate });
    };
    this.onAmp = ({ data }) => {
      if (data.type === 'audio_rate') this.ampRate = data.sounds;
      if (data.type !== 'audio') return;
      this.pulling = false;
      if (this.timer && this.ampRate && data.bytes.length) {
        this.send({ type: 'speaker', rate: this.ampRate, bytes: data.bytes }, [data.bytes.buffer]);
      }
    };
    mic.addEventListener('message', this.onMic);
    amp.addEventListener('message', this.onAmp);
    // INMP441 defaults to a test tone. Emptying its feed produces silence.
    mic.postMessage({ type: 'input', kind: 'feed' });
    this.black = new Uint8Array(width * height * 2);
    for (let i = 0; i < this.black.length; i += 2) {
      this.black[i] = 128;
      this.black[i + 1] = 16;
    }
    try {
      emu.camera_attach_host_source(true);
      emu.camera_set_fps(fps);
      this.camera = true;
    } catch {
      this.disableCamera();
    }
    this.resume();
  }

  disableCamera() {
    this.camera = false;
    this.send({ type: 'cameraError' });
  }

  handle(data) {
    if (!this.timer) return;
    if (data.type === 'microphone' && this.micRate && data.rate === this.micRate) {
      this.mic.postMessage({ type: 'audio_in', buf: data.pcm.buffer }, [data.pcm.buffer]);
    }
    if (data.type === 'frame' && this.camera) {
      this.requesting = false;
      try {
        // Keep the receiver responsive even when the real webcam is off.
        if (this.emu.camera_capturing() && !this.emu.camera_host_queue_len()) {
          this.emu.camera_push_frame_fmt(data.pixels ?? this.black, uyvy, width, height);
        }
      } catch {
        this.disableCamera();
      }
    }
  }

  resume() {
    if (this.timer) return;
    this.send({ type: 'micRate', rate: this.micRate });
    this.timer = setInterval(() => {
      if (this.ampRate && !this.pulling) {
        this.pulling = true;
        this.amp.postMessage({ type: 'audio_out' });
      }
      if (this.camera && !this.requesting && this.emu.camera_capturing() && !this.emu.camera_host_queue_len()) {
        // Only one frame in transit, and only when firmware requests pixels.
        this.requesting = true;
        this.send({ type: 'frameRequest' });
      }
    }, 20);
  }

  pause() {
    clearInterval(this.timer);
    this.timer = null;
    this.requesting = false;
    this.send({ type: 'micRate', rate: 0 });
  }

  stop() {
    this.pause();
    this.mic.removeEventListener('message', this.onMic);
    this.amp.removeEventListener('message', this.onAmp);
    if (this.camera) this.emu.camera_attach_host_source(false);
  }
}
