// Runs the web app's WebAssembly engine outside the browser:
// 1) three steady "feedback" tones must be caught as notches
// 2) reported AI Clean delay must match the plugin (Live 128 / Studio 1440 at 48 kHz, 1358 at 44.1)
// 3) speed: how many times faster than real time it runs (Live + AI on, worst case)
import { readFileSync } from 'node:fs';
const bytes = readFileSync(new URL('../site/feedbust.wasm', import.meta.url));
const stub = () => 0;
async function engine(rate) {
  const { instance } = await WebAssembly.instantiate(bytes, {
    env: { emscripten_notify_memory_growth: stub },
    wasi_snapshot_preview1: { fd_write: stub, fd_close: stub, fd_seek: stub },
  });
  const e = instance.exports; e._initialize(); e.fb_init(rate);
  return e;
}
let ok = true;
for (const rate of [48000, 44100]) {
  const e = await engine(rate);
  const io = () => new Float32Array(e.memory.buffer, e.fb_io(), 128);
  const tones = [392, 1187, 2640]; let n = 0;
  for (let b = 0; b < rate * 5 / 128; b++) {
    const v = io();
    for (let i = 0; i < 128; i++, n++) { let x = (Math.random() - 0.5) * 0.02; for (const f of tones) x += 0.2 * Math.sin(2 * Math.PI * f * n / rate); v[i] = x; }
    e.fb_process(128, 1, 0, 1, 0, 0, 0);
  }
  const found = [];
  for (let k = 0; k < e.fb_num_notches(); k++) if (e.fb_notch_gain(k) < -0.5) found.push(Math.round(e.fb_notch_freq(k)));
  found.sort((a, b) => a - b);
  const hit = tones.every(t => found.some(f => Math.abs(f - t) < t * 0.01));
  const live = e.fb_process(128, 1, 1, 1, 0, 0, 0), studio = e.fb_process(128, 1, 1, 1, 1, 0, 0);
  const expectStudio = rate === 48000 ? 1440 : 1358;
  console.log(`${rate / 1000} kHz: notches at [${found}] -> ${hit ? 'OK' : 'MISSING'}; delay Live ${live}, Studio ${studio} (expect 128 / ${expectStudio})`);
  ok &&= hit && live === 128 && studio === expectStudio;
  // speed, Live mode with AI on (4 network copies) + notches
  const t0 = performance.now(); const blocks = rate * 20 / 128;
  for (let b = 0; b < blocks; b++) { const v = io(); for (let i = 0; i < 128; i++) v[i] = (Math.random() - 0.5) * 0.1; e.fb_process(128, 1, 1, 1, 0, 0, 0); }
  const sec = (performance.now() - t0) / 1000;
  console.log(`   speed: ${(20 / sec).toFixed(1)}x real time (${(100 * sec / 20).toFixed(1)}% of one core) with notches + AI Clean Live`);
}
console.log(ok ? 'PASS' : 'FAIL'); process.exit(ok ? 0 : 1);
