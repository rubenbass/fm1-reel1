// REEL-1 phone mode, step 1: the engine's speed outside a browser (node phone/poc/bench.mjs)
// A 3-minute reel of tones and noise, 8 splices, PLAY; light and heavy settings; the time per second of sound.
import { readFileSync } from 'node:fs';
const { instance } = await WebAssembly.instantiate(readFileSync(new URL('engine.wasm', import.meta.url)));
const e = instance.exports, mem = () => e.memory.buffer;
e.init();
const cap = e.reel_cap(), reel = new Int16Array(mem(), e.reel_ptr(), cap);
let s = 1;
for (let i = 0; i < cap; i++) {
  s = (s * 1103515245 + 12345) >>> 0;
  reel[i] = Math.round(12000 * Math.sin(i * 2 * Math.PI * (110 + 55 * ((i / 44100) | 0) % 8) / 44100) + ((s >> 16) & 2047) - 1024);
}
e.set_reel(cap, 8);
const out = () => new Float32Array(mem(), e.out_ptr(), 2 * e.blk());
function run(name, setup, secs = 10) {
  e.init(); e.set_reel(cap, 8); setup();
  e.set(5, 1);
  const blocks = Math.round(secs * 44100 / e.blk());
  let peak = 0, bad = 0;
  const t0 = performance.now();
  for (let b = 0; b < blocks; b++) {
    e.render();
    const o = out();
    for (let i = 0; i < o.length; i++) { const v = Math.abs(o[i]); if (!(v < 10)) bad++; else if (v > peak) peak = v; }
  }
  const ms = performance.now() - t0;
  console.log(`${name.padEnd(34)} ${(ms / secs).toFixed(1).padStart(6)} ms per s of sound (${(100 * ms / secs / 1000).toFixed(1)} % of one core), peak ${peak.toFixed(2)}, genes ${e.genes()}${bad ? ', BAD ' + bad : ''}`);
}
run('one track, defaults', () => {});
run('one track, SIZE 100 (short genes)', () => { e.set(1, 100); e.set(2, 60); });
run('4 tracks SEQ, drift', () => { e.set(10, 1); e.set(11, 15); e.set(12, 50); e.set(1, 80); });
run('4 tracks GRAIN, reverb, delay', () => { e.set(10, 1); e.set(11, 15); e.set(12, 50); e.set(1, 80); e.set(13, 1); e.set(7, 60); e.set(8, 50); });
