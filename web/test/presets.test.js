import assert from 'node:assert/strict';
import { test } from 'node:test';
import { PARAMS, PARAM_INDEX } from '../src/generated/params.js';
import { parsePreset, serializePreset, loadFactoryList, createPresetMemory } from '../src/presets.js';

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
