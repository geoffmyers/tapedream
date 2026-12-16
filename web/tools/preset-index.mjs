#!/usr/bin/env node
// Copies ../presets/**/*.json and ../test-midi/*.mid into web/public/ and writes presets/index.json:
//   { "presets": [ { "file": "pads/warm-pad.json", "name": "Warm Pad", "group": "Pads" }, ... ] }
// `file` is relative to presets/. The group is the sub-folder name (the root folder is "Factory").
// Run by npm before dev, build and preview.
import { copyFileSync, mkdirSync, readdirSync, readFileSync, rmSync, writeFileSync, statSync } from 'node:fs';
import { dirname, join, relative } from 'node:path';
import { fileURLToPath } from 'node:url';

const here = dirname(fileURLToPath(import.meta.url));
const project = join(here, '..', '..');
const pub = join(here, '..', 'public');

function* walk(dir) {
  for (const name of readdirSync(dir).sort()) {
    const p = join(dir, name);
    if (statSync(p).isDirectory()) yield* walk(p);
    else yield p;
  }
}

export function buildIndex(srcDir) {
  const presets = [];
  for (const f of walk(srcDir)) {
    if (!f.endsWith('.json') || f.endsWith('index.json')) continue;
    const rel = relative(srcDir, f).split('\\').join('/');
    let name = rel.replace(/\.json$/, '');
    try {
      const j = JSON.parse(readFileSync(f, 'utf8'));
      if (typeof j.name === 'string' && j.name) name = j.name;
    } catch (e) {
      throw new Error(`${rel}: not valid JSON (${e.message})`);
    }
    const dir = dirname(rel);
    const group = dir === '.' ? 'Factory' : dir.split('/')[0].replace(/^./, (c) => c.toUpperCase());
    presets.push({ file: rel, name, group });
  }
  return { presets };
}

function copyTree(src, dst, keep) {
  rmSync(dst, { recursive: true, force: true });
  for (const f of walk(src)) {
    if (!keep(f)) continue;
    const to = join(dst, relative(src, f));
    mkdirSync(dirname(to), { recursive: true });
    copyFileSync(f, to);
  }
}

if (process.argv[1] && fileURLToPath(import.meta.url) === process.argv[1]) {
  const presetsSrc = join(project, 'presets');
  copyTree(presetsSrc, join(pub, 'presets'), (f) => f.endsWith('.json'));
  const index = buildIndex(presetsSrc);
  writeFileSync(join(pub, 'presets', 'index.json'), `${JSON.stringify(index, null, 2)}\n`);
  copyTree(join(project, 'test-midi'), join(pub, 'test-midi'), (f) => f.endsWith('.mid'));
  process.stdout.write(`preset-index: ${index.presets.length} preset(s) -> public/presets/index.json\n`);
}
