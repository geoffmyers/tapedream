#!/usr/bin/env node
// Copies ../presets/**/*.json and ../test-midi/*.mid into web/public/ and writes presets/index.json:
//   { "presets": [ { "file": "factory/polyphonic/pads/slow-tide.json", "name": "Slow Tide", "group": "Polyphonic", "category": "Pads" }, ... ] }
// `file` is relative to presets/. The list is the plug-in's program order too: Init (group "Init"), then every
// Polyphonic preset, then every Monophonic one, each group by category and then name. A factory preset must sit at
// factory/<polyphonic|monophonic>/<category>/<name>.json (tools/check_presets.py derives the group from poly_mode and
// enforces it); anything else fails the build. Run by npm before dev, build and preview.
import { copyFileSync, mkdirSync, readdirSync, readFileSync, rmSync, writeFileSync, statSync } from 'node:fs';
import { dirname, join, relative } from 'node:path';
import { fileURLToPath } from 'node:url';

const here = dirname(fileURLToPath(import.meta.url));
const project = join(here, '..', '..');
const pub = join(here, '..', 'public');

const GROUPS = ['polyphonic', 'monophonic']; // menu order
// Plain code-unit order: the AU program order must not depend on the build host's locale.
const cmp = (a, b) => (a < b ? -1 : a > b ? 1 : 0);
const titleCase = (s) => s.replace(/^./, (c) => c.toUpperCase());

function* walk(dir) {
  for (const name of readdirSync(dir).sort()) {
    const p = join(dir, name);
    if (statSync(p).isDirectory()) yield* walk(p);
    else yield p;
  }
}

export function buildIndex(srcDir) {
  const init = [];
  const factory = [];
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
    const parts = rel.split('/');
    if (rel === 'init.json') {
      init.push({ file: rel, name, group: 'Init', category: '' });
    } else if (parts.length === 4 && parts[0] === 'factory' && GROUPS.includes(parts[1])) {
      factory.push({ file: rel, name, group: titleCase(parts[1]), category: titleCase(parts[2]) });
    } else {
      throw new Error(`${rel}: a preset must be init.json or factory/<polyphonic|monophonic>/<category>/<name>.json`);
    }
  }
  const order = (p) => GROUPS.indexOf(p.group.toLowerCase());
  factory.sort((a, b) => order(a) - order(b) || cmp(a.category, b.category) || cmp(a.name, b.name));
  return { presets: [...init, ...factory] };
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
