import assert from 'node:assert/strict';
import { test } from 'node:test';
import { createMidiInput, parseMidiMessage } from '../src/midi.js';

test('parseMidiMessage: note on, note off, velocity-0 note on', () => {
  assert.deepEqual(parseMidiMessage([0x93, 60, 100]), { type: 'noteOn', channel: 3, note: 60, velocity: 100 });
  assert.deepEqual(parseMidiMessage([0x80, 60, 40]), { type: 'noteOff', channel: 0, note: 60, velocity: 40 });
  assert.deepEqual(parseMidiMessage([0x90, 61, 0]), { type: 'noteOff', channel: 0, note: 61, velocity: 0 });
});

test('parseMidiMessage: pitch bend is 14-bit, centre = 0, extremes = -1 and +1', () => {
  assert.equal(parseMidiMessage([0xe0, 0x00, 0x40]).value, 0);
  assert.equal(parseMidiMessage([0xe0, 0x00, 0x00]).value, -1);
  assert.equal(parseMidiMessage([0xe0, 0x7f, 0x7f]).value, 8191 / 8192); // the same scale as the native renderer, the MIDI file reader and the plug-in (8192, clamped to 1)
  const up = parseMidiMessage([0xe2, 0x00, 0x60]);
  assert.equal(up.type, 'pitchBend');
  assert.equal(up.channel, 2);
  assert.ok(Math.abs(up.value - 0.5) < 1e-3);
});

test('parseMidiMessage: control change, channel pressure, others are null', () => {
  assert.deepEqual(parseMidiMessage([0xb1, 1, 99]), { type: 'cc', channel: 1, cc: 1, value: 99 });
  const p = parseMidiMessage([0xd5, 127]);
  assert.equal(p.type, 'pressure');
  assert.equal(p.channel, 5);
  assert.equal(p.value, 1);
  assert.equal(parseMidiMessage([0xf8]), null); // clock
  assert.equal(parseMidiMessage([0xc0, 5]), null); // program change is not mapped
  assert.equal(parseMidiMessage([]), null);
  assert.equal(parseMidiMessage([0x40, 1]), null); // data byte first: not a whole message
});

function fakeAccess(names) {
  const listeners = {};
  const inputs = new Map();
  const make = (id, name) => ({ id, name, manufacturer: 'm', type: 'input', state: 'connected', onmidimessage: null });
  names.forEach((n, i) => inputs.set(`in${i}`, make(`in${i}`, n)));
  return {
    inputs,
    addEventListener: (t, f) => (listeners[t] = f),
    removeEventListener: () => {},
    emit: () => listeners.statechange && listeners.statechange({}),
    inputsMap: inputs,
    make,
  };
}

test('hot-plug: statechange updates the device list and routes messages from every input by default', async () => {
  const access = fakeAccess(['Keys A']);
  const seen = [];
  const lists = [];
  const midi = createMidiInput({
    onMessage: (m) => seen.push(m),
    onDevices: (d) => lists.push(d.map((x) => x.name)),
    requestAccess: async () => access,
  });
  await midi.start();
  assert.deepEqual(lists.at(-1), ['Keys A']);
  access.inputs.get('in0').onmidimessage({ data: [0x90, 64, 90] });
  assert.equal(seen.length, 1);
  assert.equal(seen[0].note, 64);

  access.inputs.set('in1', access.make('in1', 'Pad B')); // plug in
  access.emit();
  assert.deepEqual(lists.at(-1), ['Keys A', 'Pad B']);
  access.inputs.get('in1').onmidimessage({ data: [0x90, 65, 90] });
  assert.equal(seen.length, 2);

  access.inputs.delete('in0'); // unplug
  access.emit();
  assert.deepEqual(lists.at(-1), ['Pad B']);
});

test('device picker and channel filter', async () => {
  const access = fakeAccess(['A', 'B']);
  const seen = [];
  const midi = createMidiInput({ onMessage: (m) => seen.push(m), onDevices: () => {}, requestAccess: async () => access });
  await midi.start();
  midi.selectDevice('in1');
  access.inputs.get('in0').onmidimessage({ data: [0x90, 60, 90] });
  assert.equal(seen.length, 0);
  access.inputs.get('in1').onmidimessage({ data: [0x90, 60, 90] });
  assert.equal(seen.length, 1);
  midi.setChannel(3); // 1-based channel 3 = status channel 2
  access.inputs.get('in1').onmidimessage({ data: [0x90, 61, 90] });
  assert.equal(seen.length, 1);
  access.inputs.get('in1').onmidimessage({ data: [0x92, 62, 90] });
  assert.equal(seen.length, 2);
  midi.setChannel(0); // omni
  access.inputs.get('in1').onmidimessage({ data: [0x95, 63, 90] });
  assert.equal(seen.length, 3);
  midi.selectDevice('all');
  access.inputs.get('in0').onmidimessage({ data: [0x90, 64, 90] });
  assert.equal(seen.length, 4);
});

test('no Web MIDI: start reports it without throwing', async () => {
  const midi = createMidiInput({ onMessage() {}, onDevices() {}, requestAccess: async () => { throw new Error('denied'); } });
  const r = await midi.start();
  assert.equal(r.ok, false);
  assert.match(r.error, /denied/);
});
