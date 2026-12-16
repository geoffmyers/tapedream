import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import { fileURLToPath } from 'node:url';
import { PARAMS, clampPlain, fromNormalised, toNormalised } from '../src/generated/params.js';

// Produced by `tapedream-dump-param-curves` (native/tools/dump_param_curves.cpp): the C++ values.
const rows = JSON.parse(readFileSync(fileURLToPath(new URL('./fixtures/param-curves.json', import.meta.url)), 'utf8'));

// C++ uses a deterministic log2/exp2 polynomial and float rounding; JS uses Math.log/exp in double.
const near = (a, b, tol) => Math.abs(a - b) <= tol * Math.max(1, Math.abs(a), Math.abs(b));

test('fixture covers every parameter with at least 50 sampled points', () => {
  assert.ok(rows.length >= 50);
  assert.equal(new Set(rows.map((r) => r.index)).size, PARAMS.length);
});

test('JS toNormalised/fromNormalised/clampPlain equal the C++ values', () => {
  for (const r of rows) {
    const p = PARAMS[r.index];
    assert.equal(p.id, r.id);
    assert.ok(near(toNormalised(r.index, r.plain), r.toNormalised, 1e-5), `${r.id} toNormalised(${r.plain})`);
    assert.ok(near(fromNormalised(r.index, r.norm), r.fromNormalised, 1e-4), `${r.id} fromNormalised(${r.norm})`);
    assert.equal(Math.fround(clampPlain(r.index, r.plain)), Math.fround(r.clampPlain), `${r.id} clampPlain(${r.plain})`);
  }
});
