import assert from 'node:assert/strict';
import { test } from 'node:test';
import { PARAMS, PARAM_INDEX } from '../src/generated/params.js';
import { assertHost } from '../src/host.js';
import { createJuceHost } from '../src/juce-host.js';

// A stand-in for JUCE's frontend SliderState with the same maths as modules/juce_gui_extra/.../webview-interop/src/index.ts
// (setNormalisedValue maps through start/end/skew, then snaps to the interval; getScaledValue is the plain value).
class FakeSlider {
  constructor(name, log) {
    this.name = name;
    this.log = log;
    this.scaledValue = 0;
    this.properties = { start: 0, end: 1, skew: 1, interval: 0 };
    this.valueChangedEvent = fakeEvent();
    this.propertiesChangedEvent = fakeEvent();
  }
  setNormalisedValue(n) {
    let v = Math.pow(n, 1 / this.properties.skew) * (this.properties.end - this.properties.start) + this.properties.start;
    const { interval, start, end } = this.properties;
    if (interval) v = Math.max(start, Math.min(end, start + interval * Math.floor((v - start) / interval + 0.5)));
    this.scaledValue = v;
    this.log.push(['set', this.name, v]);
  }
  sliderDragStarted() { this.log.push(['begin', this.name]); }
  sliderDragEnded() { this.log.push(['end', this.name]); }
  getScaledValue() { return this.scaledValue; }
  // the native side announces the range, then the value
  announce(props, value) {
    this.properties = { skew: 1, interval: 0, ...props };
    this.propertiesChangedEvent.fire();
    if (value !== undefined) this.fromNative(value);
  }
  fromNative(value) {
    this.scaledValue = value;
    this.valueChangedEvent.fire();
  }
}
function fakeEvent() {
  const fns = [];
  return { addListener: (f) => fns.push(f), fire: () => fns.forEach((f) => f()) };
}

function makeHost(overrides = {}) {
  const log = [];
  const sliders = new Map();
  const natives = new Map();
  const events = new Map();
  const juce = {
    getSliderState: (id) => {
      const s = new FakeSlider(id, log);
      sliders.set(id, s);
      return s;
    },
    getNativeFunction: (name) => (...args) => {
      log.push(['native', name, ...args]);
      return Promise.resolve(natives.get(name)?.(...args) ?? null);
    },
    backend: { addEventListener: (id, fn) => events.set(id, fn) },
  };
  const host = createJuceHost(juce, { pollMs: 0, ...overrides });
  return { host, log, sliders, natives, events };
}

// the range the native side announces for each parameter (ParamLayout.cpp): start/end = min/max, interval for discrete ones
function announceAll(sliders) {
  for (const p of PARAMS) {
    const discrete = p.type !== 'float';
    sliders.get(p.id).announce({ start: p.min, end: p.max, interval: discrete ? 1 : 0 }, p.def);
  }
}

test('the plugin host implements the whole Host interface and one relay per parameter', () => {
  const { host, sliders } = makeHost();
  assertHost(host);
  assert.equal(sliders.size, PARAMS.length);
  for (const p of PARAMS) assert.ok(sliders.has(p.id), p.id);
});

test('setParam sends the plain value through the relay (float, exp, enum, int, bool)', () => {
  const { host, sliders, log } = makeHost();
  announceAll(sliders);
  for (const [id, plain] of [['cutoff', 1234], ['age', 0.37], ['poly_mode', 2], ['osc1_octave', -1], ['pulse_pattern', 23205], ['pulse_on', 1]]) {
    log.length = 0;
    host.setParam(PARAM_INDEX[id], plain);
    const sent = log.find((e) => e[0] === 'set');
    assert.ok(sent, id);
    assert.ok(Math.abs(sent[2] - plain) <= 1e-9 * Math.max(1, Math.abs(plain)), `${id}: sent ${sent[2]}, wanted ${plain}`);
    assert.equal(host.getParam(PARAM_INDEX[id]), plain);
  }
});

test('setParam clamps to the parameter range like the other hosts', () => {
  const { host, sliders } = makeHost();
  announceAll(sliders);
  host.setParam(PARAM_INDEX.cutoff, 1e9);
  assert.equal(host.getParam(PARAM_INDEX.cutoff), PARAMS[PARAM_INDEX.cutoff].max);
});

test('a value set before the relay announced its range is sent when it does', () => {
  const { host, sliders, log } = makeHost();
  host.setParam(PARAM_INDEX.cutoff, 1000);
  assert.deepEqual(log.filter((e) => e[0] === 'set'), []);
  announceAll(sliders);
  const sent = log.filter((e) => e[0] === 'set' && e[1] === 'cutoff');
  assert.equal(sent.length, 1);
  assert.ok(Math.abs(sent[0][2] - 1000) < 1e-6);
});

test('values from the host (automation, program change) update getParam and notify', () => {
  const { host, sliders } = makeHost();
  announceAll(sliders);
  const seen = [];
  const off = host.onParamChange((i, v) => seen.push([i, v]));
  sliders.get('cutoff').fromNative(800);
  assert.deepEqual(seen, [[PARAM_INDEX.cutoff, 800]]);
  assert.equal(host.getParam(PARAM_INDEX.cutoff), 800);
  off();
  sliders.get('cutoff').fromNative(900);
  assert.equal(seen.length, 1);
});

test('gestures reach the relay and a drag ignores an echo of an older value', () => {
  const { host, sliders, log } = makeHost();
  announceAll(sliders);
  const i = PARAM_INDEX.cutoff;
  host.beginGesture(i);
  host.setParam(i, 2000);
  sliders.get('cutoff').fromNative(1500); // a late echo while the hand is on the knob
  assert.equal(host.getParam(i), 2000);
  host.endGesture(i);
  assert.deepEqual(log.filter((e) => e[0] === 'begin' || e[0] === 'end').map((e) => e[0]), ['begin', 'end']);
  sliders.get('cutoff').fromNative(3000);
  assert.equal(host.getParam(i), 3000);
});

test('notes go through noteFromUi, velocity 0 for note off', async () => {
  const { host, log } = makeHost();
  host.noteOn(60, 100);
  host.noteOff(60);
  assert.deepEqual(log.filter((e) => e[0] === 'native'), [['native', 'noteFromUi', 60, 100], ['native', 'noteFromUi', 60, 0]]);
});

test('loadPreset updates every value, notifies and sends the preset text (momentary buttons absent)', async () => {
  const { host, log } = makeHost();
  const seen = new Set();
  host.onParamChange((i) => seen.add(i));
  const values = PARAMS.map((p) => p.def);
  values[PARAM_INDEX.cutoff] = 4321;
  values[PARAM_INDEX.tape_stop] = 1; // would be a held button: never travels
  await host.loadPreset({ values, name: 'Test' });
  assert.equal(seen.size, PARAMS.length);
  assert.equal(host.getParam(PARAM_INDEX.cutoff), 4321);
  const call = log.find((e) => e[0] === 'native' && e[1] === 'loadPresetJson');
  const j = JSON.parse(call[2]);
  assert.equal(j.format, 'tapedream-preset');
  assert.equal(j.name, 'Test');
  assert.equal(j.params.cutoff, 4321);
  assert.ok(!('tape_stop' in j.params) && !('reverb_freeze' in j.params));
});

test('loadPreset surfaces the plug-in\'s {ok:false, error} (and a failed call) through onError, and stays quiet on success', async () => {
  const { host, natives } = makeHost();
  const errors = [];
  host.onError((m) => errors.push(m));
  const values = PARAMS.map((p) => p.def);
  natives.set('loadPresetJson', () => ({ ok: true, error: '', name: 'Test', ignored: [], warnings: [] }));
  await host.loadPreset({ values, name: 'Test' });
  assert.deepEqual(errors, []);
  natives.set('loadPresetJson', () => ({ ok: false, error: 'preset: top level is not an object', name: '', ignored: [], warnings: [] }));
  await host.loadPreset({ values, name: 'Bad' });
  assert.equal(errors.length, 1);
  assert.match(errors[0], /Bad/);
  assert.match(errors[0], /top level is not an object/);
  natives.set('loadPresetJson', () => { throw new Error('bridge closed'); });
  await host.loadPreset({ values, name: 'Gone' });
  assert.equal(errors.length, 2);
  assert.match(errors[1], /bridge closed/);
});

test('savePreset returns the preset object', () => {
  const { host } = makeHost();
  const j = host.savePreset('Mine');
  assert.equal(j.format, 'tapedream-preset');
  assert.equal(j.name, 'Mine');
  assert.equal(j.params.cutoff, PARAMS[PARAM_INDEX.cutoff].def);
});

test('meters come from getMeters, and an engine-side change of Age/Dream/Tracking (MIDI CC) reaches the control', async () => {
  const { host, natives } = makeHost();
  let reply = { peakL: 0.5, peakR: 0.25, voices: 3, tapeSpeed: 1, wowNow: 0, dropoutNow: 0, trackingErrorNow: 0, cpu: 0.1, age: 0.2, dream: 0.5, tracking: 0 };
  natives.set('getMeters', () => reply);
  const seen = [];
  host.onParamChange((i, v) => seen.push([i, v]));
  await host.pollMeters();
  assert.equal(host.meters().peakL, 0.5);
  assert.equal(host.meters().voices, 3);
  assert.deepEqual(seen, []); // the first report is the baseline
  reply = { ...reply, age: 0.9 };
  await host.pollMeters();
  assert.deepEqual(seen, [[PARAM_INDEX.age, 0.9]]);
  assert.equal(host.getParam(PARAM_INDEX.age), 0.9);
});

test('presetChanged events from the DAW reach onPresetChange', () => {
  const { host, events } = makeHost();
  const got = [];
  host.onPresetChange((e) => got.push(e));
  events.get('presetChanged')({ name: 'Warm Sub', file: 'bass/warm-sub.json' });
  assert.deepEqual(got, [{ name: 'Warm Sub', file: 'bass/warm-sub.json' }]);
});

test('the engine-side polling timer runs at 15 Hz and stops on dispose', () => {
  const calls = [];
  const timers = { setInterval: (f, ms) => { calls.push(['set', ms]); return 7; }, clearInterval: (id) => calls.push(['clear', id]) };
  const { host } = makeHost({ pollMs: 1000 / 15, timers });
  host.dispose();
  assert.deepEqual(calls.map((c) => c[0]), ['set', 'clear']);
  assert.ok(Math.abs(calls[0][1] - 66.67) < 0.1);
});

test('factoryPresets returns the native list and the current preset, tolerating an empty reply', async () => {
  const { host, natives } = makeHost();
  natives.set('listFactoryPresets', () => ({ presets: [{ file: 'a.json', name: 'A', group: 'G' }], current: { name: 'A', file: 'a.json' } }));
  const r = await host.factoryPresets();
  assert.equal(r.presets.length, 1);
  assert.equal(r.current.file, 'a.json');
  natives.set('listFactoryPresets', () => null);
  assert.deepEqual(await host.factoryPresets(), { presets: [], current: {} });
});

test('a gesture that never ends is released by pointerup, by blur and by the watchdog', () => {
  const listeners = new Map();
  const eventTarget = { addEventListener: (t, f) => listeners.set(t, f), removeEventListener() {} };
  const pending = [];
  const timers = { setInterval: () => 1, clearInterval() {}, setTimeout: (f, ms) => { pending.push({ f, ms }); return pending.length; }, clearTimeout() {} };
  const { host, log } = makeHost({ pollMs: 0, timers, eventTarget });
  const i = PARAM_INDEX.cutoff;
  const ends = () => log.filter((e) => e[0] === 'end').length;
  host.beginGesture(i);
  assert.equal(ends(), 0);
  listeners.get('pointerup')(); // released outside the page: no endGesture arrived
  assert.equal(ends(), 1);
  host.endGesture(i); // a late endGesture does not end it twice
  assert.equal(ends(), 1);
  host.beginGesture(i);
  listeners.get('blur')();
  assert.equal(ends(), 2);
  host.beginGesture(i);
  assert.ok(pending.length >= 1 && pending.at(-1).ms >= 10000);
  pending.at(-1).f(); // the watchdog fires
  assert.equal(ends(), 3);
});
