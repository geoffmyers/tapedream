import assert from 'node:assert/strict';
import { test } from 'node:test';
import { readFileSync } from 'node:fs';
import { PARAMS, PARAM_INDEX } from '../src/generated/params.js';

const layout = JSON.parse(readFileSync(new URL('../src/layout.json', import.meta.url), 'utf8'));

test('layout.json places every parameter exactly once and names no unknown id', () => {
  const ids = [...layout.hero.macros, layout.hero.variation, ...layout.performance.items.map((i) => i.id)];
  for (const p of layout.panels) for (const i of p.items) ids.push(typeof i === 'string' ? i : i.id);
  for (const id of ids) assert.ok(id in PARAM_INDEX, `unknown id ${id}`);
  assert.equal(new Set(ids).size, ids.length, 'a parameter appears twice');
  assert.deepEqual(PARAMS.map((p) => p.id).filter((id) => !ids.includes(id)), []);
});

test('every section is live: none is flagged pending', () => {
  const pending = layout.panels.filter((p) => p.pending).map((p) => p.id).sort();
  assert.deepEqual(pending, []);
  assert.ok(!layout.performance.pending);
});
