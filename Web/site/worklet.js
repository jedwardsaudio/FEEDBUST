// FeedBust audio engine: runs on the audio thread. Loads feedbust.wasm (the plugin's
// C++ DSP compiled to WebAssembly) and processes the mic 128 samples at a time.
class FeedBustProcessor extends AudioWorkletProcessor {
  constructor(options) {
    super();
    this.p = { strength: 1, ai: 1, clean: 1, studio: 0, outDb: 0, bypass: 0, mute: 0 };
    this.e = null; this.io = null; this.latency = 0; this.tick = 0;
    this.peakIn = 0; this.peakOut = 0;
    this.meas = null; // latency test state
    this.port.onmessage = ({ data }) => {
      if (data.type === 'params') Object.assign(this.p, data.p);
      else if (data.type === 'clear') this.e && this.e.fb_clear();
      else if (data.type === 'measure') this.meas = { t: 0, phase: 0, hits: [], start: 0, floor: 0 };
    };
    const stub = () => 0;
    WebAssembly.instantiate(options.processorOptions.wasm, {
      env: { emscripten_notify_memory_growth: () => { this.io = null; } },
      wasi_snapshot_preview1: { fd_write: stub, fd_close: stub, fd_seek: stub },
    }).then(({ instance }) => {
      const e = instance.exports;
      e._initialize();
      const ai = e.fb_init(sampleRate);
      this.e = e;
      this.port.postMessage({ type: 'ready', ai: !!ai, sampleRate });
    }).catch(err => this.port.postMessage({ type: 'error', message: String(err) }));
  }

  measure(inp, out) {
    // Plays 5 clicks out of the speakers / interface and times how long until each comes back in.
    const m = this.meas, n = inp.length;
    for (let i = 0; i < n; i++, m.t++) {
      const x = Math.abs(inp[i]);
      out[i] = 0;
      if (m.t < sampleRate * 0.5) { m.floor = Math.max(m.floor * 0.9999, x); continue; } // listen to the room first
      if (m.phase === 0) { out[i] = 0.9; m.start = m.t; m.phase = 1; }
      else if (m.phase === 1) {
        if (m.t - m.start > 3 && x > Math.max(0.02, m.floor * 4)) { m.hits.push(m.t - m.start); m.phase = 2; m.wait = m.t; }
        else if (m.t - m.start > sampleRate * 0.5) { m.phase = 2; m.wait = m.t; }
      } else if (m.t - m.wait > sampleRate * 0.25) {
        if (m.hits.length >= 5 || m.t > sampleRate * 6) {
          const h = m.hits.slice().sort((a, b) => a - b);
          this.port.postMessage({ type: 'measured', samples: h.length ? h[h.length >> 1] : -1, count: h.length });
          this.meas = null; return;
        }
        m.phase = 0;
      }
    }
  }

  process(inputs, outputs) {
    const inp = inputs[0] && inputs[0][0], outs = outputs[0];
    const out = outs[0];
    if (!out) return true;
    if (!inp) { out.fill(0); }
    else if (this.meas) this.measure(inp, out);
    else if (!this.e) out.fill(0);
    else {
      const e = this.e, n = inp.length, p = this.p;
      if (!this.io || this.io.buffer !== e.memory.buffer) this.io = new Float32Array(e.memory.buffer, e.fb_io(), 1024);
      const io = this.io;
      let pi = 0;
      for (let i = 0; i < n; i++) { io[i] = inp[i]; pi = Math.max(pi, Math.abs(inp[i])); }
      this.latency = e.fb_process(n, p.strength, p.ai, p.clean, p.studio, p.outDb, p.bypass);
      let po = 0;
      for (let i = 0; i < n; i++) { const y = p.mute ? 0 : io[i]; out[i] = y; po = Math.max(po, Math.abs(y)); }
      this.peakIn = Math.max(pi, this.peakIn * 0.9); this.peakOut = Math.max(po, this.peakOut * 0.9);
      if (++this.tick % 24 === 0) { // ~16 times a second
        const notches = [];
        for (let k = 0; k < e.fb_num_notches(); k++) {
          const g = e.fb_notch_gain(k);
          if (g < -0.5) notches.push([e.fb_notch_freq(k), g]);
        }
        this.port.postMessage({ type: 'status', notches, caught: e.fb_caught(), ringing: !!e.fb_ringing(),
          latency: this.latency, vad: e.fb_vad(), peakIn: this.peakIn, peakOut: this.peakOut });
      }
    }
    for (let c = 1; c < outs.length; c++) outs[c].set(out);
    return true;
  }
}
registerProcessor('feedbust', FeedBustProcessor);
