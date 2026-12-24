// Deliver one mono audio block every 20 ms. Outputs stay silent to avoid feedback.
registerProcessor('stackchan-input', class extends AudioWorkletProcessor {
  constructor() {
    super();
    this.samples = new Float32Array(Math.round(sampleRate / 50));
    this.offset = 0;
    this.energy = 0;
  }

  process(inputs) {
    const channel = inputs[0][0];
    if (!channel) return true;
    for (let i = 0; i < channel.length; i++) {
      this.samples[this.offset++] = channel[i];
      this.energy += channel[i] ** 2;
      if (this.offset === this.samples.length) {
        this.port.postMessage({ samples: this.samples, rms: Math.sqrt(this.energy / this.offset) });
        this.offset = 0;
        this.energy = 0;
      }
    }
    return true;
  }
});
