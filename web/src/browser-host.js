// Host over an AudioWorklet running the WASM engine (the browser instrument).
import { PARAMS, clampPlain } from './generated/params.js';
import { EMPTY_METERS } from './host.js';
import { serializePreset } from './presets.js';

/**
 * @param {{wasmUrl:string, workletUrl:string}} urls
 */
export function createBrowserHost({ wasmUrl, workletUrl }) {
  const values = PARAMS.map((p) => p.def);
  const listeners = new Set();
  let meters = { ...EMPTY_METERS };
  let ctx = null;
  let node = null;
  let bpm = 120;
  let starting = null;
  let errorCb = null;

  const post = (msg) => {
    if (node) node.port.postMessage(msg);
  };
  const notify = (i) => listeners.forEach((cb) => cb(i, values[i]));

  function onWorkletMessage(e) {
    const m = e.data;
    if (m.t === 'meters') {
      meters = {
        peakL: m.peakL, peakR: m.peakR, voices: m.voices, tapeSpeed: m.tapeSpeed, wowNow: m.wowNow,
        dropoutNow: m.dropoutNow, trackingErrorNow: m.trackingErrorNow, cpu: m.cpu, loops: m.loops,
      };
    } else if (m.t === 'param') {
      values[m.i] = m.v; // the engine moved it (MIDI CC82/83/84)
      notify(m.i);
    }
  }

  const host = {
    // ----- Host interface -----
    setParam(index, plain) {
      values[index] = clampPlain(index, plain);
      post({ t: 'param', i: index, v: values[index] });
      notify(index);
    },
    getParam: (index) => values[index],
    onParamChange(cb) {
      listeners.add(cb);
      return () => listeners.delete(cb);
    },
    beginGesture() {},
    endGesture() {},
    noteOn: (note, vel) => post({ t: 'note', n: note, v: vel }),
    noteOff: (note) => post({ t: 'off', n: note }),
    cc: (cc, value) => post({ t: 'cc', c: cc, v: value }),
    bend: (v) => post({ t: 'bend', v }),
    pressure: (v) => post({ t: 'pressure', v }),
    meters: () => meters,
    loadPreset(obj) {
      for (let i = 0; i < PARAMS.length; i++) values[i] = clampPlain(i, obj.values[i] ?? PARAMS[i].def);
      post({ t: 'params', values: values.slice() });
      for (let i = 0; i < PARAMS.length; i++) notify(i);
    },
    savePreset: (name) => JSON.parse(serializePreset(name, values)),

    // ----- browser extras -----
    get running() {
      return !!ctx && ctx.state === 'running';
    },
    get sampleRate() {
      return ctx ? ctx.sampleRate : 0;
    },
    get bpm() {
      return bpm;
    },
    setBpm(v) {
      bpm = v;
      post({ t: 'transport', bpm });
    },
    /** Sends a parsed MIDI file (parseMidi's result) to the worklet to play from "now", sample-exact.
     *  With `loop` it repeats seamlessly (sample-accurate wrap in the worklet) until stopPhrase(). */
    playPhrase(events, { loop = false } = {}) {
      if (!ctx) return;
      post({
        t: 'play',
        loop,
        events: events.map((m) => ({ s: Math.round(m.seconds * ctx.sampleRate), type: m.type, ch: m.channel, d1: m.data1, d2: m.data2, value: m.value })),
      });
    },
    /** cb(message) when the audio engine fails after start. */
    onError(cb) {
      errorCb = cb;
    },
    stopPhrase: () => post({ t: 'stop' }),
    allNotesOff: () => post({ t: 'cc', c: 123, v: 0 }),

    /** Must be called from a user gesture. Resolves when the AudioContext is running. */
    start() {
      if (starting) return starting;
      starting = (async () => {
        const AC = globalThis.AudioContext || globalThis.webkitAudioContext;
        if (!AC) throw new Error('This browser has no Web Audio.');
        ctx = new AC({ latencyHint: 'interactive' });
        const resumed = ctx.resume(); // in the gesture's task, before any await
        const [module] = await Promise.all([
          fetch(wasmUrl).then((r) => {
            if (!r.ok) throw new Error(`could not load the engine (${wasmUrl}: ${r.status})`);
            return r.arrayBuffer();
          }).then((b) => WebAssembly.compile(b)),
          ctx.audioWorklet.addModule(workletUrl),
        ]);
        node = new AudioWorkletNode(ctx, 'tapedream', {
          numberOfInputs: 0,
          numberOfOutputs: 1,
          outputChannelCount: [2],
          processorOptions: { module, numParams: PARAMS.length },
        });
        node.port.onmessage = onWorkletMessage;
        node.onprocessorerror = () => errorCb?.('The audio engine stopped. Reload the page to restart it.');
        node.connect(ctx.destination);
        post({ t: 'params', values: values.slice() });
        post({ t: 'transport', bpm });
        await resumed;
        if (ctx.state !== 'running') await ctx.resume();
        if (ctx.state !== 'running') throw new Error('the browser did not start audio');
        return host;
      })().catch((e) => {
        starting = null;
        throw e;
      });
      return starting;
    },
  };
  return host;
}

