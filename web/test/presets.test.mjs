import assert from 'node:assert/strict';
import { test } from 'node:test';
import { PARAMS, PARAM_INDEX } from '../src/generated/params.js';
import { parseMidi } from '../src/midi-file.js';
import { parsePreset, parseSetArg } from '../src/presets.js';

test('parsePreset: defaults, clamping, unknown ids, enum labels, booleans', () => {
  const r = parsePreset(JSON.stringify({
    format: 'tapedream-preset', version: 1, name: 'T',
    params: { age: 5, dream: -2, osc2_wave: 'triangle', osc2_sync: true, nope: 1, osc1_saw: 'x' },
  }));
  assert.equal(r.error, '');
  assert.equal(r.name, 'T');
  assert.equal(r.values[PARAM_INDEX.age], 1);
  assert.equal(r.values[PARAM_INDEX.dream], 0);
  assert.equal(r.values[PARAM_INDEX.osc2_wave], 2);
  assert.equal(r.values[PARAM_INDEX.osc2_sync], 1);
  assert.deepEqual(r.ignored.sort(), ['nope', 'osc1_saw']);
  assert.equal(r.values[PARAM_INDEX.osc1_octave], PARAMS[PARAM_INDEX.osc1_octave].def); // missing -> default
  assert.equal(r.values.length, PARAMS.length);
});

test('parsePreset: bad input gives an error and defaults, warnings for odd metadata', () => {
  assert.notEqual(parsePreset('{not json').error, '');
  assert.notEqual(parsePreset('[1]').error, '');
  const r = parsePreset('{"params":{}}');
  assert.equal(r.error, '');
  assert.equal(r.warnings.length, 2);
});

test('parseSetArg: number, enum label, errors', () => {
  assert.deepEqual(parseSetArg('age=0.5'), { index: PARAM_INDEX.age, value: 0.5 });
  assert.deepEqual(parseSetArg('osc2_wave=sine'), { index: PARAM_INDEX.osc2_wave, value: 3 });
  assert.throws(() => parseSetArg('nope=1'));
  assert.throws(() => parseSetArg('age=abc'));
  assert.throws(() => parseSetArg('age'));
});

test('parseMidi: tempo map, running status, pitch bend, pressure', () => {
  // format 0, 96 ticks/beat; tempo 500000 us/beat; note on C4 at 0, bend centre, pressure 127, note off at 96 ticks (0.5 s)
  const bytes = Uint8Array.from([
    0x4d, 0x54, 0x68, 0x64, 0, 0, 0, 6, 0, 0, 0, 1, 0, 96,
    0x4d, 0x54, 0x72, 0x6b, 0, 0, 0, 26,
    0x00, 0xff, 0x51, 3, 0x07, 0xa1, 0x20,
    0x00, 0x90, 60, 100,
    0x00, 0xe0, 0x00, 0x40,
    0x00, 0xd0, 127,
    0x60, 0x80, 60, 0,
    0x00, 0xff, 0x2f, 0,
  ]);
  const ev = parseMidi(bytes);
  assert.equal(ev.length, 4);
  assert.equal(ev[0].type, 0);
  assert.equal(ev[1].value, 0);
  assert.equal(ev[2].value, 1);
  assert.equal(ev[3].seconds, 0.5);
  assert.equal(ev[3].type, 1);
  assert.throws(() => parseMidi(Uint8Array.from([1, 2, 3])));
});
