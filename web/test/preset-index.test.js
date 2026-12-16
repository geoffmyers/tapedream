import assert from 'node:assert/strict';
import { test } from 'node:test';
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { buildIndex } from '../tools/preset-index.mjs';

function tree(files) {
  const root = mkdtempSync(join(tmpdir(), 'td-presets-'));
  for (const [rel, name] of Object.entries(files)) {
    const f = join(root, rel);
    mkdirSync(join(f, '..'), { recursive: true });
    writeFileSync(f, JSON.stringify({ format: 'tapedream-preset', version: 1, name, params: {} }));
  }
  return root;
}

test('the index lists Init first, then Polyphonic, then Monophonic, each by category then name', () => {
  const root = tree({
    'factory/monophonic/leads/a.json': 'Zed Lead',
    'factory/monophonic/bass/b.json': 'Warm Sub',
    'factory/polyphonic/pads/c.json': 'Slow Tide',
    'factory/polyphonic/pads/d.json': 'Aaa Pad',
    'factory/polyphonic/ambient/e.json': 'Zeta',
    'factory/polyphonic/keys/f.json': 'Bell',
    'init.json': 'Init',
  });
  try {
    const { presets } = buildIndex(root);
    assert.deepEqual(presets.map((p) => p.name), ['Init', 'Zeta', 'Bell', 'Aaa Pad', 'Slow Tide', 'Warm Sub', 'Zed Lead']);
    assert.deepEqual(presets.map((p) => p.group), ['Init', 'Polyphonic', 'Polyphonic', 'Polyphonic', 'Polyphonic', 'Monophonic', 'Monophonic']);
    assert.deepEqual(presets.map((p) => p.category), ['', 'Ambient', 'Keys', 'Pads', 'Pads', 'Bass', 'Leads']);
    assert.equal(presets[1].file, 'factory/polyphonic/ambient/e.json');
  } finally {
    rmSync(root, { recursive: true, force: true });
  }
});

test('a preset outside factory/<group>/<category>/ is an error, not a silently odd menu entry', () => {
  for (const rel of ['factory/pads/x.json', 'factory/other/pads/x.json', 'factory/polyphonic/x.json', 'stray/x.json']) {
    const root = tree({ [rel]: 'X' });
    try {
      assert.throws(() => buildIndex(root), /factory\/<polyphonic\|monophonic>\/<category>/, rel);
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  }
});

test('the real presets: Init, then Polyphonic, then Monophonic, each sorted, every file present once', () => {
  const { presets } = buildIndex(fileURLToPath(new URL('../../presets', import.meta.url)));
  assert.equal(presets[0].file, 'init.json');
  assert.ok(presets.some((p) => p.group === 'Polyphonic') && presets.some((p) => p.group === 'Monophonic'));
  const firstMono = presets.findIndex((p) => p.group === 'Monophonic');
  assert.ok(presets.slice(1, firstMono).every((p) => p.group === 'Polyphonic'));
  assert.ok(presets.slice(firstMono).every((p) => p.group === 'Monophonic'));
  for (const g of ['Polyphonic', 'Monophonic']) {
    const keys = presets.filter((p) => p.group === g).map((p) => `${p.category}\u0000${p.name}`);
    assert.deepEqual(keys, [...keys].sort(), `${g} is sorted by category then name`);
  }
  assert.equal(new Set(presets.map((p) => p.file)).size, presets.length);
});
