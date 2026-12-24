// SPDX-License-Identifier: MIT
// Use the audio clock so a busy browser won't truncate or extend a take.
class TakeCapture extends AudioWorkletProcessor {
  constructor() {
    super();
    this.port.onmessage = () => {
      this.samples = new Float32Array(Math.round(sampleRate * 2.4));
      this.position = 0;
      this.peak = 0;
      this.chunk = 0;
    };
  }

  process(inputs) {
    // The unmodified output buffer stays silent. Never monitor the mic on speakers.
    const channel = inputs[0][0];
    if (!channel || !this.samples) return true;
    const remaining = this.samples.length - this.position;
    const part = channel.subarray(0, remaining);
    this.samples.set(part, this.position);
    this.position += part.length;
    for (const sample of part) this.peak = Math.max(this.peak, Math.abs(sample));
    if (this.position >= (this.chunk + 1) * sampleRate / 50) {
      this.port.postMessage({peak: this.peak});
      this.chunk++;
      this.peak = 0;
    }
    if (this.position === this.samples.length) {
      this.port.postMessage({samples: this.samples}, [this.samples.buffer]);
      this.samples = null;
    }
    return true;
  }
}

registerProcessor("take-capture", TakeCapture);
