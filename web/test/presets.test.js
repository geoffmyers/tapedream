import assert from 'node:assert/strict';
import { test } from 'node:test';
import { PARAMS, PARAM_INDEX } from '../src/generated/params.js';
import { parseMidi } from '../src/midi-file.js';
import { parsePreset, parseSetArg, serializePreset, loadFactoryList, createPresetMemory } from '../src/presets.js';

test('parsePreset tolerant rules: clamp, round ints, enum labels, ignore junk, NaN-ish', () => {
  const r = parsePreset(JSON.stringify({
    format: 'tapedream-preset', version: 1, name: 'X',
    params: { cutoff: 1e9, osc2_coarse: 3.6, poly_mode: 'mono', osc2_sync: false, hiss: null, extra: 4 },
  }));
  assert.equal(r.values[PARAM_INDEX.cutoff], 20000);
  assert.equal(r.values[PARAM_INDEX.osc2_coarse], 4);
  assert.equal(r.values[PARAM_INDEX.poly_mode], 2);
  assert.equal(r.values[PARAM_INDEX.osc2_sync], 0);
  assert.deepEqual(r.ignored.sort(), ['extra', 'hiss']);
  assert.equal(r.values[PARAM_INDEX.hiss], PARAMS[PARAM_INDEX.hiss].def);
});

test('serializePreset round-trips through parsePreset, enum values as numbers, stable id order', () => {
  const values = PARAMS.map((p) => p.def);
  values[PARAM_INDEX.cutoff] = 1234.5;
  values[PARAM_INDEX.poly_mode] = 1;
  const text = serializePreset('My Pad', values, { author: 'me', tags: ['pad'] });
  const j = JSON.parse(text);
  assert.equal(j.format, 'tapedream-preset');
  assert.equal(j.version, 1);
  assert.equal(j.name, 'My Pad');
  assert.equal(j.author, 'me');
  assert.deepEqual(j.tags, ['pad']);
  assert.deepEqual(Object.keys(j.params), PARAMS.filter((p) => !p.momentary).map((p) => p.id));
  assert.equal(j.params.poly_mode, 1);
  const back = parsePreset(text);
  assert.equal(back.error, '');
  assert.equal(back.name, 'My Pad');
  assert.deepEqual(back.ignored, []);
  assert.deepEqual(back.warnings, []);
  assert.equal(back.values[PARAM_INDEX.cutoff], Math.fround(1234.5));
  assert.equal(back.values[PARAM_INDEX.poly_mode], 1);
});

test('loadFactoryList fetches presets/index.json and tolerates failure', async () => {
  const ok = await loadFactoryList(async (u) => ({ ok: true, json: async () => ({ presets: [{ file: 'init.json', name: 'Init', group: 'Init' }], url: u }) }));
  assert.equal(ok.length, 1);
  assert.equal(ok[0].name, 'Init');
  const bad = await loadFactoryList(async () => { throw new Error('offline'); });
  assert.deepEqual(bad, []);
  const notOk = await loadFactoryList(async () => ({ ok: false, status: 404 }));
  assert.deepEqual(notOk, []);
});

test('preset memory survives a throwing localStorage', () => {
  const broken = { getItem() { throw new Error('blocked'); }, setItem() { throw new Error('blocked'); } };
  const m = createPresetMemory(broken);
  assert.equal(m.get('lastPreset'), null);
  m.set('lastPreset', 'init.json'); // must not throw
  const store = new Map();
  const good = createPresetMemory({ getItem: (k) => store.get(k) ?? null, setItem: (k, v) => store.set(k, v) });
  good.set('lastPreset', 'init.json');
  assert.equal(good.get('lastPreset'), 'init.json');
});

test('momentary parameters are never loaded held and never saved', () => {
  const momentary = PARAMS.filter((p) => p.momentary);
  assert.ok(momentary.length >= 2);
  const held = JSON.stringify({ format: 'tapedream-preset', version: 1, name: 'x', params: Object.fromEntries(momentary.map((p) => [p.id, 1])) });
  const r = parsePreset(held);
  for (const p of momentary) assert.equal(r.values[p.index], p.def, `${p.id} loads at its default`);
  const values = PARAMS.map((p) => (p.momentary ? 1 : p.def));
  const saved = JSON.parse(serializePreset('x', values));
  for (const p of momentary) assert.ok(!(p.id in saved.params), `${p.id} is not saved`);
  assert.equal(Object.keys(saved.params).length, PARAMS.length - momentary.length);
});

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

test('parsePreset and parseSetArg: ids that exist on Object.prototype are unknown parameters, not crashes', () => {
  for (const key of ['constructor', 'toString', 'hasOwnProperty', 'valueOf', '__proto__']) {
    const text = `{"format":"tapedream-preset","version":1,"params":{"${key}": 1, "age": 0.5}}`;
    const r = parsePreset(text);
    assert.equal(r.error, '', key);
    assert.deepEqual(r.ignored, [key], key);
    assert.equal(r.values[PARAM_INDEX.age], 0.5, key);
    assert.equal(r.values.length, PARAMS.length, key);
    assert.throws(() => parseSetArg(`${key}=1`), /unknown parameter/, key);
  }
});

test('parseMidiFile: a jazz phrase reports its own tempo (84 BPM), a file without one 120', async () => {
  const { readFileSync } = await import('node:fs');
  const { parseMidiFile } = await import('../src/midi-file.js');
  const jazz = readFileSync(new URL('../../test-midi/jazz/ii-v-i-major.mid', import.meta.url));
  const r = parseMidiFile(new Uint8Array(jazz));
  assert.ok(Math.abs(r.bpm - 84) < 0.01, `bpm ${r.bpm}`);
  assert.ok(r.events.length > 10);
  const bare = Uint8Array.from([0x4d, 0x54, 0x68, 0x64, 0, 0, 0, 6, 0, 0, 0, 1, 0, 96, 0x4d, 0x54, 0x72, 0x6b, 0, 0, 0, 8, 0x00, 0x90, 60, 100, 0x00, 0xff, 0x2f, 0]);
  assert.equal(parseMidiFile(bare).bpm, 120);
});

test('parseMidi skips chunks that are not MTrk', () => {
  const trk = [0x4d, 0x54, 0x72, 0x6b, 0, 0, 0, 8, 0x00, 0x90, 60, 100, 0x00, 0xff, 0x2f, 0];
  const odd = [0x58, 0x46, 0x49, 0x48, 0, 0, 0, 3, 1, 2, 3];
  const bytes = Uint8Array.from([0x4d, 0x54, 0x68, 0x64, 0, 0, 0, 6, 0, 0, 0, 1, 0, 96, ...odd, ...trk]);
  const ev = parseMidi(bytes);
  assert.equal(ev.length, 1);
  assert.equal(ev[0].data1, 60);
  const tooFew = Uint8Array.from([0x4d, 0x54, 0x68, 0x64, 0, 0, 0, 6, 0, 1, 0, 2, 0, 96, ...trk]);
  assert.throws(() => parseMidi(tooFew), /missing track chunk/);
});
