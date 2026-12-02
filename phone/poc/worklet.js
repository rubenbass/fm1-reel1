// REEL-1 phone mode, step 1: the engine (engine.wasm) inside an AudioWorklet. The page sends the module's bytes,
// the reel, values and keys; the worklet renders 128 frames a quantum and reports the genes and the play position.
// A windowed-sinc rate converter (32 taps, Kaiser beta 9, 512 phases with linear steps between them; cut at about
// 20 kHz, below the lower rate's Nyquist): the engine's 44.1 kHz to the device's rate and the mic's back. A 4-point
// Hermite (and the mic's linear steps before it) left mirror tones (rate difference either side) at -20 dB for
// a 12 kHz tone; this leaves them below -80 dB. At a device rate of 44.1 kHz the samples pass as they are.
const HT = 16, TAPS = 2 * HT, PH = 512;
function i0(x) { let s = 1, t = 1; for (let k = 1; k < 30; k++) { t *= (x / (2 * k)) ** 2; s += t; } return s; }
function kernel(c) {                     // c: the cut as a part of the converted rate's Nyquist (<= 1)
  const T = new Float32Array((PH + 1) * TAPS), B = 9, n0 = i0(B);
  for (let p = 0; p <= PH; p++) {
    const f = p / PH;
    let sum = 0;
    for (let k = 0; k < TAPS; k++) {
      const x = k - (HT - 1) - f, u = x / HT;
      const w = Math.abs(u) < 1 ? i0(B * Math.sqrt(1 - u * u)) / n0 : 0;
      const v = (x === 0 ? c : Math.sin(Math.PI * c * x) / (Math.PI * x)) * w;
      T[p * TAPS + k] = v; sum += v;
    }
    for (let k = 0; k < TAPS; k++) T[p * TAPS + k] /= sum;   // (unity at DC, every phase)
  }
  return T;
}
function conv(X, j, f, T) {              // X at j + f (0 <= f < 1): X[j - 15] .. X[j + 16]
  const q = f * PH, p = Math.floor(q), g = q - p, a = p * TAPS, b = a + TAPS;
  let y = 0;
  for (let k = 0; k < TAPS; k++) {
    const h = T[a + k] + (T[b + k] - T[a + k]) * g;
    y += X[j - (HT - 1) + k] * h;
  }
  return y;
}

class ReelEngine extends AudioWorkletProcessor {
  constructor() {
    super();
    this.e = null;
    this.k = 0;
    this.worst = 0;
    this.linked = false;
    this.setSeq = 0;
    this.micOn = false;
    this.IL = new Float32Array(8192); this.IR = new Float32Array(8192);
    this.in_n = HT; this.in_pos = HT; this.inWorst = 0;
    this.lq = 0;
    this.lk = 0;
    this.loopSig = '';
    this.port.onmessage = (m) => this.msg(m.data);
  }
  msg(d) {
    if (d.t === 'wasm') {
      try {
        this.e = new WebAssembly.Instance(new WebAssembly.Module(d.bytes), {}).exports;
        this.e.init();
        this.port.postMessage({ t: 'ready', cap: this.e.reel_cap(), gsize: this.e.g_size() });
      } catch (err) {
        this.port.postMessage({ t: 'error', msg: String(err) });
      }
      return;
    }
    const e = this.e;
    if (!e) return;
    if (d.t === 'reel') {
      const cap = e.reel_cap(), r = new Int16Array(e.memory.buffer, e.reel_ptr(), cap);
      const n = Math.min(d.data.length, cap);
      r.fill(0);
      r.set(d.data.subarray(0, n));
      e.set_reel(n, d.splices);
    } else if (d.t === 'save') {         // a preset: the settings, the splices, the loop, as they are now (keep: the
      const m = e.memory.buffer, ln = e.loop_out();   // FM-1's SAVE, the samples too)
      this.port.postMessage({
        t: 'saved', g: new Uint8Array(m, e.g_ptr(), e.g_size()).slice(), sp: new Uint8Array(m, e.sp_ptr(), e.sp_size()).slice(),
        loop: new Uint8Array(e.memory.buffer, e.loop_ptr(), ln).slice(), nsplice: e.n_splice(), cur: e.cur_splice(), len: e.reel_n(),
        keep: d.keep, data: new Int16Array(m, e.reel_ptr(), e.reel_n()).slice(),   // (the engine's samples: what was
                                                                                       // recorded or cut here too)
      });
    } else if (d.t === 'load') {         // a preset in: everything, then the values the page shows
      const m = e.memory.buffer, cap = e.reel_cap(), r = new Int16Array(m, e.reel_ptr(), cap), n = Math.min(d.data.length, cap);
      r.fill(0); r.set(d.data.subarray(0, n));
      const g = new Uint8Array(m, e.g_ptr(), e.g_size());
      g.fill(0); g.set(d.g.subarray(0, Math.min(d.g.length, g.length)));
      new Uint8Array(m, e.sp_ptr(), e.sp_size()).set(d.sp.subarray(0, e.sp_size()));
      const lp = new Uint8Array(m, e.loop_ptr(), e.loop_cap()), ln = Math.min(d.loop.length, lp.length);
      lp.set(d.loop.subarray(0, ln));
      e.load_done(n, d.nsplice, d.cur, ln);
      const v = {};
      for (let w = 0; w <= 14; w++) v[w] = e.get(w);
      this.port.postMessage({ t: 'loaded', v, keep: d.keep });
    } else if (d.t === 'set') {
      e.set(d.w, d.v);
    } else if (d.t === 'key') {
      e.key(d.k, d.on ? 1 : 0);
    } else if (d.t === 'mic') {          // the mic into the engine's input (or not)
      this.micOn = d.on;
      this.IL.fill(0); this.IR.fill(0);
      this.in_n = HT; this.in_pos = HT;  // (16 frames of silence before the first)
      this.inPrimed = false;
      e.set_in(d.on ? 1 : 0);
    } else if (d.t === 'link') {         // linked to an FM-1 (or not): the reports below
      this.linked = d.on;
      this.loopSig = '';
    } else if (d.t === 'spval') {        // a splice's own value (the one the FM-1 shows), byte 8 + what of its 16
      const sp = new Uint8Array(e.memory.buffer, e.sp_ptr(), e.sp_size());
      if (d.sp >= 0 && d.sp < 32) sp[16 * d.sp + d.off] = d.v & 255;
    } else if (d.t === 'one') {          // linked: SPEED .. MORPH the current splice's only
      e.set_one(d.on ? 1 : 0);
    } else if (d.t === 'setblk') {       // the FM-1's SET: G; the splice table (before LAYOUT TAKEN only each splice's own
      const m = e.memory.buffer;        // values, bytes 8..15); cur and nsplice
      this.setSeq = d.seq;
      if (d.region === 0) {
        const g = new Uint8Array(m, e.g_ptr(), e.g_size());
        for (let i = 0; i < d.data.length && d.off + i < g.length; i++) g[d.off + i] = d.data[i];
      } else if (d.region === 1) {
        const sp = new Uint8Array(m, e.sp_ptr(), e.sp_size());
        for (let i = 0; i < d.data.length && d.off + i < sp.length; i++)
          if (d.taken || (d.off + i) % 16 >= 8) sp[d.off + i] = d.data[i];
      } else if (d.region === 2 && d.data.length >= 8) {
        const v = new DataView(d.data.buffer, d.data.byteOffset, 8);
        e.set_cur(d.keepCur ? e.cur_splice() : v.getUint32(0, true), d.taken ? v.getUint32(4, true) : 0);
      }
    } else if (d.t === 'ev') {           // the FM-1's EVENT
      const m = e.memory.buffer;
      if (d.type === 1) {
        new Uint8Array(m, e.ev_ptr(), 64).set(d.order.subarray(0, 32));
        e.ev_keys(d.held, d.note, d.seq, d.order.length);
      } else if (d.type === 2) {
        new Uint32Array(m, e.ev_ptr(), 16).set(d.v.slice(0, 10));
        e.ev_transport();
      } else e.ev_one(d.type, d.a);
    } else if (d.t === 'peaks') {        // VIEW's columns
      const p = e.peaks(d.first, d.n, d.cols);
      this.port.postMessage({ t: 'peaks', id: d.id, first: d.first, n: d.n, cols: d.cols, pk: new Uint8Array(e.memory.buffer, p, d.cols).slice() });
    } else if (d.t === 'cut' || d.t === 'clear') {   // an ASK's edit of the samples
      const rc = d.t === 'cut' ? e.reel_cut(d.d, d.s0, d.s1) : (e.reel_clear(), 0);
      this.port.postMessage({ t: 'edited', ask: d.ask, rc, len: e.reel_n() });
    } else if (d.t === 'wave') {         // the page's waveform: the engine's reel as it is (cols columns over its length,
      const len = e.reel_n(), r = new Int16Array(e.memory.buffer, e.reel_ptr(), len), pk = new Uint8Array(d.cols);
      for (let c = 0; c < d.cols && len; c++) {   // each its loudest of ~64 samples looked at), its splices, cur
        const a = Math.floor(len * c / d.cols), b = Math.max(a + 1, Math.floor(len * (c + 1) / d.cols)), st = Math.floor((b - a) / 64) + 1;
        let m = 0;
        for (let i = a; i < b; i += st) { const v = r[i] < 0 ? -r[i] : r[i]; if (v > m) m = v; }
        pk[c] = Math.round(m * 255 / 32768);
      }
      const ns = e.n_splice(), starts = [];
      for (let i = 0; i < ns; i++) starts.push(e.sp_start(i));
      this.port.postMessage({ t: 'wave', pk, len, starts, cur: e.cur_splice(), rec: e.rec_now() });
    } else if (d.t === 'layout') {       // the table, for a LAYOUT with it
      const ns = e.n_splice(), starts = [], rates = [];
      for (let i = 0; i < ns; i++) { starts.push(e.sp_start(i)); rates.push(e.sp_rate(i)); }
      this.port.postMessage({ t: 'layout', ns, len: e.reel_n(), starts, rates, then: d.then });
    }
  }
  report() {                             // linked: the state and the modulation ~30 a second, the loop when it changed
    const e = this.e, m = e.memory.buffer;
    const st = new Uint8Array(m, e.state(0), e.state_size()).slice();
    const mod = new Uint8Array(m, e.mod_ptr(), e.mod_frame()).slice();
    const rep = { t: 'report', st, mod, len: e.reel_n(), rec: e.rec_now(), seq: this.setSeq,
      g: new Uint8Array(m, e.g_ptr(), e.g_size()).slice(), sp: new Uint8Array(m, e.sp_ptr(), e.sp_size()).slice(), cur: e.cur_splice() };
    if (this.lk % 6 === 0) { rep.v = {}; for (let w = 0; w <= 14; w++) rep.v[w] = e.get(w); }   // (the page's controls, 5 a second)
    this.port.postMessage(rep);
    if (++this.lk % 8 === 0) {           // (the loop: 4 a second at most)
      const n = e.loop_out(), b = new Uint8Array(e.memory.buffer, e.loop_ptr(), n);
      let h = n;
      for (let i = 0; i < n; i++) h = (h * 31 + b[i]) >>> 0;
      const sig = n + ':' + h;
      if (sig !== this.loopSig) { this.loopSig = sig; this.port.postMessage({ t: 'loop', bytes: b.slice() }); }
    }
  }
  // one engine block (44.1 kHz) onto the end of the FIFO
  pull() {
    const e = this.e;
    if (this.micOn) this.feedIn();
    e.render();
    const b = new Float32Array(e.memory.buffer, e.out_ptr(), 2 * e.blk()), n = e.blk();
    if (this.n + n > this.L.length) {    // (never: the FIFO is trimmed each quantum)
      this.n = 0;
      this.pos = 1;
    }
    for (let i = 0; i < n; i++) {
      this.L[this.n + i] = b[2 * i];
      this.R[this.n + i] = b[2 * i + 1];
      const v = Math.abs(b[2 * i]);
      if (v > this.worst) this.worst = v;
    }
    this.n += n;
  }
  // the mic: kept at the device's rate as it comes; each engine block takes 128 frames of it at 44.1 kHz (linear),
  // as the FM-1's USB input would bring them (16 bits << 8)
  takeIn(inp) {
    const a = inp && inp[0];
    if (!a || !a.length) return;
    const b = inp[1] || a, I = this.IL, n = a.length;
    if (this.in_n + n > I.length) {      // (the mic's clock ahead of the output's: the oldest go)
      const drop = this.in_n + n - I.length;
      I.copyWithin(0, drop, this.in_n); this.IR.copyWithin(0, drop, this.in_n);
      this.in_n -= drop; this.in_pos = Math.max(HT, this.in_pos - drop);
    }
    I.set(a, this.in_n); this.IR.set(b, this.in_n);
    this.in_n += n;
    let pk = 0;
    for (let i = 0; i < n; i++) pk = Math.max(pk, Math.abs(a[i]), Math.abs(b[i]));
    if (pk > this.inWorst) this.inWorst = pk;
  }
  feedIn() {
    const e = this.e, n = e.blk(), d = new Int32Array(e.memory.buffer, e.in_ptr(), 2 * n), st = sampleRate / 44100;
    const I = this.IL, R = this.IR, same = sampleRate === 44100;
    if (!this.KI && !same) this.KI = kernel(0.9 * Math.min(1, 44100 / sampleRate));
    const clip = (v) => Math.max(-8388608, Math.min(8388607, Math.round(v * 8388608)));
    if (!this.inPrimed) {                // (a lead of 256 frames first: the engine's blocks never get ahead of the mic)
      if (this.in_n < HT + 256 + HT) { d.fill(0); return; }
      this.inPrimed = true;
    }
    for (let i = 0; i < n; i++) {
      const j = Math.floor(this.in_pos), f = this.in_pos - j;
      if (j + HT < this.in_n) {
        d[2 * i] = clip(same ? I[j] : conv(I, j, f, this.KI));
        d[2 * i + 1] = clip(same ? R[j] : conv(R, j, f, this.KI));
        this.in_pos += st;
      } else d[2 * i] = d[2 * i + 1] = 0;   // (not come yet: silence)
    }
    const used = Math.floor(this.in_pos) - HT;   // (16 kept before the place)
    if (used > 0) {
      I.copyWithin(0, used, this.in_n); R.copyWithin(0, used, this.in_n);
      this.in_n -= used; this.in_pos -= used;
    }
  }
  process(ins, outs) {
    const e = this.e, o = outs[0];
    if (!e) return true;
    if (this.micOn) this.takeIn(ins[0]);
    const m = o[0].length;
    if (!this.L) {                       // the device's rate: the engine's 44.1 kHz converted here (the kernel above),
      this.L = new Float32Array(4096);   // not by the browser (which crackled on Bluetooth)
      this.R = new Float32Array(4096);
      this.n = HT;                       // (16 frames of history before the first)
      this.pos = HT;
      this.step = 44100 / sampleRate;
      this.same = sampleRate === 44100;
      if (!this.same) this.KO = kernel(0.9 * Math.min(1, sampleRate / 44100));
    }
    const L = this.L, R = this.R, st = this.step, KO = this.KO, same = this.same;
    for (let i = 0; i < m; i++) {
      let j = Math.floor(this.pos);
      while (j + HT >= this.n) this.pull();
      const f = this.pos - j;
      o[0][i] = same ? L[j] : conv(L, j, f, KO);
      if (o[1]) o[1][i] = same ? R[j] : conv(R, j, f, KO);
      this.pos += st;
    }
    const drop = Math.floor(this.pos) - HT;   // keep 16 frames before the place
    if (drop > 0) {
      L.copyWithin(0, drop, this.n); R.copyWithin(0, drop, this.n);
      this.n -= drop; this.pos -= drop;
    }
    if (this.linked && ++this.lq >= Math.round(sampleRate / 128 / 30)) { this.lq = 0; this.report(); }
    if (++this.k % 30 === 0) { this.port.postMessage({ t: 'st', genes: e.genes(), pos: e.playpos(), peak: this.worst, inPeak: this.inWorst, rate: sampleRate }); this.worst = 0; this.inWorst = 0; }
    return true;
  }
}
registerProcessor('reel-engine', ReelEngine);
