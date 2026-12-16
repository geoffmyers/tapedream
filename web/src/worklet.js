// AudioWorkletProcessor "tapedream": runs the WASM engine. Self-contained (an AudioWorklet module
// cannot import the app's modules in every browser). The compiled WebAssembly.Module arrives in
// processorOptions and is instantiated synchronously.
//
// Port messages in:  {t:'param',i,v} {t:'params',values:[...]} (loads all, then td_reset)
//                    {t:'note',n,v} {t:'off',n} {t:'cc',c,v} {t:'bend',v}
//                    {t:'transport',bpm} {t:'play',events:[{s,type,ch,d1,d2,value}],loop?:bool} {t:'stop'}
//   With loop, each pass lasts a whole number of 4/4 bars at the tempo current when the pass starts (the fewest
//   bars that hold the last event; one ending exactly on a bar line takes that bar). Pass starts are kept as exact (fractional) positions, so the grid does not
//   drift when a bar is not a whole number of samples; the next pass starts at the rounded exact position, after note-offs for any note still held and a sustain release.
// Port messages out: {t:'meters', peakL, peakR, voices, tapeSpeed, wowNow, dropoutNow, trackingErrorNow, cpu, loops}
//                    {t:'param', i, v}  (parameters the engine moved itself, i.e. CC82/83/84)
//
// CPU meter method: AudioWorkletGlobalScope has no reliable `performance`, so the clock is
// performance.now() when it exists and Date.now() (1 ms ticks) otherwise. A 128-frame block takes far
// less than 1 ms, so a single reading is 0 or 1; but the tick falls at a random phase against the
// block, so the busy fraction of one block is exactly the chance of seeing a tick across it, and the
// average over a window of ~40 blocks is an unbiased estimate of busy-time / quantum-time. cpu = 1.0
// means the engine used the whole quantum (an underrun).

const QUANTUM = 128;
const METER_EVERY_BLOCKS = 40; // 128 * 40 / 48000 = 107 ms, about 10 Hz
const WATCHED = [0, 1, 112]; // age, dream, tracking: set by CC83, CC84, CC82 inside the engine

const WASI_STUBS = ['fd_close', 'fd_write', 'fd_seek', 'fd_read', 'fd_fdstat_get'];
const EBADF = 8;

const clock = typeof performance !== 'undefined' && performance && typeof performance.now === 'function'
  ? () => performance.now()
  : () => Date.now();

class TapedreamProcessor extends AudioWorkletProcessor {
  constructor(options) {
    super();
    const { module, numParams } = options.processorOptions;
    const wasi = {};
    for (const imp of WebAssembly.Module.imports(module)) {
      if (imp.module !== 'wasi_snapshot_preview1' || !WASI_STUBS.includes(imp.name)) {
        throw new Error(`unexpected WASM import ${imp.module}.${imp.name}`);
      }
      wasi[imp.name] = () => EBADF;
    }
    const instance = new WebAssembly.Instance(module, { wasi_snapshot_preview1: wasi });
    this.w = instance.exports;
    if (typeof this.w._initialize === 'function') this.w._initialize();
    if (numParams && this.w.td_num_params() !== numParams) {
      throw new Error(`WASM has ${this.w.td_num_params()} parameters, the app expects ${numParams}`);
    }
    this.eng = this.w.td_create(sampleRate, QUANTUM);
    this.pos = 0; // samples rendered since start = transport position
    this.bpm = 120;
    this.queue = []; // phrase events, absolute sample positions, ascending
    this.qi = 0;
    this.phraseStart = 0;
    this.loop = false;
    this.anchor = 0; // exact (fractional) start of the current pass, samples
    this.loops = 0; // pass wraps since the last 'play' (reported in the meters, for tests)
    this.loopLen = 0; // exact length of the current pass, samples (whole bars)
    this.held = new Set(); // channel*128+note of phrase notes still sounding
    this.sustain = new Set(); // channels with CC64 down
    this.blocks = 0;
    this.busy = 0;
    this.peakL = 0;
    this.peakR = 0;
    this.watched = WATCHED.map(() => NaN);
    this.view = null;
    this.port.onmessage = (e) => this.onMessage(e.data);
  }

  onMessage(m) {
    const w = this.w;
    const e = this.eng;
    switch (m.t) {
      case 'param': w.td_set_param(e, m.i, m.v); this.mark(m.i, m.v); break;
      case 'params':
        for (let i = 0; i < m.values.length; i++) { w.td_set_param(e, i, m.values[i]); this.mark(i, m.values[i]); }
        w.td_reset(e); // keep the loaded values, snap the smoothers
        break;
      case 'note': w.td_note_on(e, m.n, m.v); break;
      case 'off': w.td_note_off(e, m.n); break;
      case 'cc': w.td_cc(e, m.c, m.v); break;
      case 'bend': w.td_pitch_bend(e, m.v); break;
      case 'pressure': w.td_pressure(e, m.v); break;
      case 'transport': this.bpm = m.bpm; break;
      case 'play':
        w.td_queue_event(e, 0, 5, 0, 0, 0, 0); // release whatever an earlier phrase left sounding
        this.queue = m.events;
        this.qi = 0;
        this.phraseStart = this.pos;
        this.anchor = this.pos;
        this.loops = 0;
        this.loop = !!m.loop && m.events.length > 0;
        this.held.clear();
        this.sustain.clear();
        this.startPass();
        break;
      case 'stop':
        this.queue = [];
        this.loop = false;
        this.held.clear();
        this.sustain.clear();
        w.td_queue_event(e, 0, 5, 0, 0, 0, 0); // AllNotesOff
        break;
      default: break;
    }
  }

  /** Length of the pass that starts now: whole 4/4 bars at the current tempo, ending after the last event.
   *  The engine's transport position is the sample counter, so its beat grid is anchored at sample 0;
   *  passes of whole bars keep every tempo-synced thing (Pulse, echo, LFO sync) at the same phase on each pass. */
  startPass() {
    const q = this.queue;
    const last = q.length ? q[q.length - 1].s : 0;
    const bar = Math.max(1, (4 * 60 / this.bpm) * sampleRate);
    this.loopLen = Math.max(1, Math.ceil((last - 1) / bar)) * bar; // a last event within 1 sample of a bar line ends that bar
  }

  /** Sends one phrase event to the engine at `offset` and tracks held notes and sustain. */
  sendPhraseEvent(ev, offset) {
    this.w.td_queue_event(this.eng, offset, ev.type, ev.ch, ev.d1, ev.d2, ev.value);
    const k = ev.ch * 128 + ev.d1;
    if (ev.type === 0 && ev.d2 > 0) this.held.add(k);
    else if (ev.type === 0 || ev.type === 1) this.held.delete(k);
    else if (ev.type === 3 && ev.d1 === 64) {
      if (ev.d2 >= 64) this.sustain.add(ev.ch);
      else this.sustain.delete(ev.ch);
    }
  }

  mark(i, v) {
    const k = WATCHED.indexOf(i);
    if (k >= 0) this.watched[k] = Math.fround(v);
  }

  process(_inputs, outputs) {
    const out = outputs[0];
    // The engine renders 128-frame quanta. A browser that offers another render quantum size (Web Audio's
    // renderSizeHint) would get a short or overlong copy: stay silent instead of playing corrupt audio.
    if (out && out[0] && out[0].length !== QUANTUM) return true;
    const w = this.w;
    const e = this.eng;
    const t0 = clock();

    // Phrase events that fall in this block, at their exact offsets.
    const q = this.queue;
    for (;;) {
      // An event's sample is the exact (fractional) pass start plus its time, rounded once; for a looping phrase never
      // after the next pass's start (a last event within 1 sample of the bar line ends that bar).
      const passEnd = this.loop ? Math.round(this.anchor + this.loopLen) : Infinity;
      while (this.qi < q.length) {
        const at = Math.min(Math.round(this.anchor + q[this.qi].s), passEnd);
        if (at >= this.pos + QUANTUM) break;
        const ev = q[this.qi++];
        this.sendPhraseEvent(ev, Math.max(at - this.pos, 0));
      }
      if (!this.loop || this.qi < q.length) break;
      const next = Math.round(this.anchor + this.loopLen);
      if (next >= this.pos + QUANTUM) break;
      // Wrap: release what the pass left held, then start the next pass at exactly `next`.
      const at = Math.max(next - this.pos, 0);
      for (const k of this.held) w.td_queue_event(e, at, 1, k >> 7, k & 127, 0, 0);
      for (const ch of this.sustain) w.td_queue_event(e, at, 3, ch, 64, 0, 0);
      this.held.clear();
      this.sustain.clear();
      this.anchor += this.loopLen;
      this.loops++;
      this.phraseStart = next;
      this.qi = 0;
      this.startPass();
    }
    w.td_set_transport(e, 1, this.pos, this.bpm);
    w.td_process(e, QUANTUM);

    // The wasm memory is fixed-size (no growth), but re-take the views if the buffer ever changes.
    const buf = w.memory.buffer;
    if (!this.view || this.view.buffer !== buf) {
      this.view = {
        buffer: buf,
        l: new Float32Array(buf, w.td_left(e), QUANTUM),
        r: new Float32Array(buf, w.td_right(e), QUANTUM),
      };
    }
    if (out && out.length > 0) {
      out[0].set(this.view.l);
      if (out.length > 1) out[1].set(this.view.r);
    }
    this.pos += QUANTUM;

    const pl = w.td_meter(e, 0);
    const pr = w.td_meter(e, 1);
    if (pl > this.peakL) this.peakL = pl;
    if (pr > this.peakR) this.peakR = pr;
    this.busy += clock() - t0;

    if (++this.blocks >= METER_EVERY_BLOCKS) {
      const quantumMs = (QUANTUM / sampleRate) * 1000;
      this.port.postMessage({
        t: 'meters',
        peakL: this.peakL,
        peakR: this.peakR,
        voices: w.td_meter(e, 2),
        tapeSpeed: w.td_meter(e, 3),
        wowNow: w.td_meter(e, 4),
        dropoutNow: w.td_meter(e, 5),
        trackingErrorNow: w.td_meter(e, 6),
        loops: this.loops,
        cpu: this.busy / (this.blocks * quantumMs),
      });
      WATCHED.forEach((idx, k) => {
        const v = w.td_get_param(e, idx);
        if (v !== this.watched[k]) {
          this.watched[k] = v;
          this.port.postMessage({ t: 'param', i: idx, v });
        }
      });
      this.blocks = 0;
      this.busy = 0;
      this.peakL = 0;
      this.peakR = 0;
    }
    return true;
  }
}

registerProcessor('tapedream', TapedreamProcessor);
