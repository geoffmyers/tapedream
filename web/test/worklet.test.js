import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import { PARAM_INDEX } from '../src/generated/params.js';
import { HOST_METHODS } from '../src/host.js';

const src = readFileSync(new URL('../src/worklet.js', import.meta.url), 'utf8');

test('worklet WATCHED indices are age, dream and tracking', () => {
  const m = src.match(/const WATCHED = \[([^\]]*)\]/);
  assert.ok(m);
  assert.deepEqual(m[1].split(',').map((s) => Number(s.trim())), [PARAM_INDEX.age, PARAM_INDEX.dream, PARAM_INDEX.tracking]);
});

test('Host interface includes pressure', () => assert.ok(HOST_METHODS.includes('pressure')));

// Runs worklet.js against a fake engine to see which td_* calls it makes.
async function loadProcessor(calls) {
  const g = globalThis;
  const saved = { P: g.AudioWorkletProcessor, R: g.registerProcessor, S: g.sampleRate, M: g.WebAssembly.Module.imports, I: g.WebAssembly.Instance };
  let Cls;
  g.AudioWorkletProcessor = class { constructor() { this.port = { postMessage() {} }; } };
  g.registerProcessor = (_n, c) => { Cls = c; };
  g.sampleRate = 48000;
  g.WebAssembly.Module.imports = () => [];
  const memory = { buffer: new ArrayBuffer(4096) };
  const exports = new Proxy({ memory, td_num_params: () => 126, td_create: () => 1, td_left: () => 0, td_right: () => 1024, td_meter: () => 0, td_get_param: () => 0 }, {
    get: (t, k) => (k in t ? t[k] : (...a) => { calls.push([k, ...a]); return 0; }),
  });
  g.WebAssembly.Instance = function () { return { exports }; };
  await import(`../src/worklet.js?t=${Math.random()}`);
  const restore = () => {
    g.AudioWorkletProcessor = saved.P; g.registerProcessor = saved.R; g.sampleRate = saved.S;
    g.WebAssembly.Module.imports = saved.M; g.WebAssembly.Instance = saved.I;
  };
  return { Cls, restore };
}

test('worklet: starting a new phrase first queues AllNotesOff at offset 0 (no stuck notes)', async () => {
  const calls = [];
  const { Cls, restore } = await loadProcessor(calls);
  try {
    const p = new Cls({ processorOptions: { module: {}, numParams: 126 } });
    p.onMessage({ t: 'play', events: [{ s: 0, type: 0, ch: 0, d1: 60, d2: 100, value: 0 }, { s: 5000, type: 1, ch: 0, d1: 60, d2: 0, value: 0 }] });
    const out = [[new Float32Array(128), new Float32Array(128)]];
    p.process([], out);
    const q = calls.filter((c) => c[0] === 'td_queue_event');
    assert.deepEqual(q[0].slice(1), [1, 0, 5, 0, 0, 0, 0]);
    assert.equal(q[1][3], 0); // then the phrase's first note-on
    calls.length = 0;
    p.onMessage({ t: 'stop' });
    assert.equal(calls.filter((c) => c[0] === 'td_queue_event' && c[3] === 5).length, 1);
  } finally {
    restore();
  }
});

// Runs `blocks` quanta and returns the absolute sample position of every queued engine event.
function runBlocks(p, calls, blocks) {
  const out = [[new Float32Array(128), new Float32Array(128)]];
  const seen = [];
  for (let b = 0; b < blocks; b++) {
    calls.length = 0;
    p.process([], out);
    for (const c of calls) {
      if (c[0] === 'td_queue_event') seen.push({ at: p.pos - 128 + c[2], type: c[3], ch: c[4], d1: c[5], d2: c[6] });
    }
  }
  return seen;
}
const on = (s, n) => ({ s, type: 0, ch: 0, d1: n, d2: 100, value: 0 });
const off = (s, n) => ({ s, type: 1, ch: 0, d1: n, d2: 0, value: 0 });
const sustain = (s, v) => ({ s, type: 3, ch: 0, d1: 64, d2: v, value: 0 });
const BAR = 96000; // 4/4 at 120 bpm, 48 kHz

async function withProcessor(fn) {
  const calls = [];
  const { Cls, restore } = await loadProcessor(calls);
  try {
    await fn(new Cls({ processorOptions: { module: {}, numParams: 126 } }), calls);
  } finally {
    restore();
  }
}

test('worklet loop: passes are whole bars, so the next pass starts exactly one bar later', () => withProcessor((p, calls) => {
  p.onMessage({ t: 'play', loop: true, events: [on(0, 60), off(5000, 60)] });
  const seen = runBlocks(p, calls, 1600).filter((e) => e.type !== 5);
  assert.deepEqual(seen.filter((e) => e.type === 0).map((e) => e.at).slice(0, 3), [0, BAR, 2 * BAR]);
  assert.deepEqual(seen.filter((e) => e.type === 1).map((e) => e.at).slice(0, 3), [5000, 5000 + BAR, 5000 + 2 * BAR]);
}));

test('worklet loop: a last event exactly on a bar line fills that bar and no more', () => withProcessor((p, calls) => {
  p.onMessage({ t: 'play', loop: true, events: [on(0, 60), off(BAR, 60)] });
  const seen = runBlocks(p, calls, BAR / 128 + 4).filter((e) => e.type < 5);
  assert.deepEqual(seen.map((e) => [e.at, e.type]), [[0, 0], [BAR, 1], [BAR, 0]]); // the off, then the next pass's on
}));

test('worklet loop: notes still held at the wrap get a note-off before the next pass starts', () => withProcessor((p, calls) => {
  p.onMessage({ t: 'play', loop: true, events: [on(0, 60), on(100, 64)] }); // no note-offs in the file
  const seen = runBlocks(p, calls, BAR / 128 + 4).filter((e) => e.at >= BAR);
  assert.deepEqual(seen.map((e) => [e.at, e.type, e.d1]), [[BAR, 1, 60], [BAR, 1, 64], [BAR, 0, 60], [BAR + 100, 0, 64]]);
}));

test('worklet loop: sustain still down at the wrap is released at the wrap sample', () => withProcessor((p, calls) => {
  p.onMessage({ t: 'play', loop: true, events: [sustain(0, 127), on(10, 60), off(500, 60)] });
  const seen = runBlocks(p, calls, BAR / 128 + 4).filter((e) => e.at >= BAR);
  const cc = seen.filter((e) => e.type === 3).map((e) => [e.at, e.d1, e.d2]);
  assert.deepEqual(cc, [[BAR, 64, 0], [BAR, 64, 127]]); // release first, then the new pass puts it down again
}));

test('worklet loop: a tempo change applies from the next pass (whole bars at the new tempo)', () => withProcessor((p, calls) => {
  p.onMessage({ t: 'play', loop: true, events: [on(0, 60), off(1000, 60)] });
  p.onMessage({ t: 'transport', bpm: 60 }); // bar = 192000, but this pass already started at 120 bpm
  const ons = runBlocks(p, calls, 4000).filter((e) => e.type === 0).map((e) => e.at);
  assert.deepEqual(ons.slice(0, 3), [0, BAR, BAR + 2 * BAR]);
}));

test('worklet loop: a bar that is not a whole number of samples does not drift the pass starts', () => withProcessor((p, calls) => {
  p.onMessage({ t: 'transport', bpm: 130 }); // bar = 88615.38... samples
  p.onMessage({ t: 'play', loop: true, events: [on(0, 60), off(100, 60)] });
  const ons = runBlocks(p, calls, 2500).filter((e) => e.type === 0).map((e) => e.at);
  const bar = (4 * 60 / 130) * 48000;
  assert.deepEqual(ons.slice(0, 4), [0, 1, 2, 3].map((k) => Math.round(k * bar)));
}));

test('worklet loop: a last event within a sample of the bar line never lands after the next pass starts', () => withProcessor((p, calls) => {
  p.onMessage({ t: 'transport', bpm: 130 }); // bar = 88615.38... samples: pass 2 starts at sample 88615
  // 88616 is within 1 sample of the bar line, so it belongs to the first bar; counted from the rounded pass start it would
  // fall on sample 88616, a sample after the next pass has started.
  p.onMessage({ t: 'play', loop: true, events: [on(0, 60), off(88616, 60)] });
  const seen = runBlocks(p, calls, 3000).filter((e) => e.type < 5);
  const bar = (4 * 60 / 130) * 48000;
  const ons = seen.filter((e) => e.type === 0).map((e) => e.at);
  const offs = seen.filter((e) => e.type === 1).map((e) => e.at);
  assert.deepEqual(ons.slice(0, 3), [0, 1, 2].map((k) => Math.round(k * bar)));
  for (let k = 0; k < 3; k++) {
    assert.ok(offs[k] <= ons[k + 1], `the off of pass ${k + 1} at ${offs[k]} must not follow the next pass's on at ${ons[k + 1]}`);
    assert.equal(offs[k], Math.min(Math.round(k * bar + 88616), ons[k + 1])); // exact time, rounded, and no later than the wrap
  }
  // The order of the engine's queue is the order of time: off, then the next on.
  const order = seen.slice(0, 5).map((e) => e.at);
  assert.deepEqual(order, [...order].sort((a, b) => a - b));
}));

test('worklet loop: two wraps inside one block are both scheduled, in order', async () => {
  const calls = [];
  const { Cls, restore } = await loadProcessor(calls);
  try {
    globalThis.sampleRate = 100; // a 4/4 bar at 300 bpm is 0.8 s = 80 samples: shorter than a block
    const p = new Cls({ processorOptions: { module: {}, numParams: 126 } });
    p.onMessage({ t: 'transport', bpm: 300 });
    p.onMessage({ t: 'play', loop: true, events: [on(0, 60), off(10, 60)] });
    const ons = runBlocks(p, calls, 2).filter((e) => e.type === 0).map((e) => e.at);
    assert.deepEqual(ons.slice(0, 4), [0, 80, 160, 240]);
  } finally {
    restore();
  }
});

test('worklet loop: playing another phrase while looping restarts at once with AllNotesOff first', () => withProcessor((p, calls) => {
  p.onMessage({ t: 'play', loop: true, events: [on(0, 60), off(5000, 60)] });
  runBlocks(p, calls, 100);
  calls.length = 0;
  p.onMessage({ t: 'play', loop: true, events: [on(0, 72), off(300, 72)] });
  const start = p.pos;
  assert.deepEqual(calls.filter((c) => c[0] === 'td_queue_event').map((c) => [c[2], c[3]]), [[0, 5]]);
  const ons = runBlocks(p, calls, 1600).filter((e) => e.type === 0);
  assert.deepEqual(ons.map((e) => [e.at - start, e.d1]).slice(0, 2), [[0, 72], [BAR, 72]]);
}));

test('worklet: without loop the phrase plays once; stop ends a loop with AllNotesOff', () => withProcessor((p, calls) => {
  p.onMessage({ t: 'play', events: [on(0, 60), off(1000, 60)] });
  assert.equal(runBlocks(p, calls, 1600).filter((e) => e.type === 0).length, 1);
  p.onMessage({ t: 'play', loop: true, events: [on(0, 60), off(1000, 60)] });
  runBlocks(p, calls, 50);
  calls.length = 0;
  p.onMessage({ t: 'stop' });
  assert.deepEqual(calls.filter((c) => c[0] === 'td_queue_event').map((c) => [c[2], c[3]]), [[0, 5]]);
  assert.equal(runBlocks(p, calls, 1600).length, 0);
}));
