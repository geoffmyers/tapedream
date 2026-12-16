#!/usr/bin/env node
// Offline render of the WASM build in Node: the parity counterpart of `tapedream-render`.
//   node web/tools/render-wasm.mjs --preset P.json --midi M.mid --out O.wav [--seed N] [--rate 48000]
//        [--block 128] [--tail 4.0] [--bpm 120] [--set id=value ...] [--wasm web/public/tapedream.wasm]
// Same MIDI -> event conversion, event offsets (sampleTime - blockStart) and per-block transport
// (playing, position = samples rendered so far, bpm) as native/render/main.cpp, in 128-frame blocks
// (the browser's AudioWorklet quantum) by default. Writes a 32-bit float stereo WAV.
import { readFileSync, writeFileSync } from 'node:fs';
import { dirname, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { parseMidi } from '../src/midi-file.js';
import { parsePreset, parseSetArg } from '../src/presets.js';
import { PARAMS } from '../src/generated/params.js';

const here = dirname(fileURLToPath(import.meta.url));

function usage() {
  process.stderr.write(
    'usage: render-wasm.mjs --preset P.json --midi M.mid --out O.wav [--seed N] [--rate 48000]\n' +
      '                       [--block 128] [--tail 4.0] [--bpm 120] [--set id=value ...] [--wasm FILE]\n',
  );
}

// The only imports STANDALONE_WASM produces are libc's WASI file-descriptor calls (stdio teardown).
// They are stubbed to "bad file descriptor" and counted; any import outside this table is an error.
const WASI_STUBS = ['fd_close', 'fd_write', 'fd_seek', 'fd_read', 'fd_fdstat_get'];
const EBADF = 8;

export async function loadEngineModule(wasmPath) {
  const module = await WebAssembly.compile(readFileSync(wasmPath));
  const stubCalls = [];
  const wasi = {};
  for (const imp of WebAssembly.Module.imports(module)) {
    if (imp.module !== 'wasi_snapshot_preview1' || imp.kind !== 'function' || !WASI_STUBS.includes(imp.name))
      throw new Error(`unexpected WASM import ${imp.module}.${imp.name} (${imp.kind})`);
    wasi[imp.name] = () => {
      stubCalls.push(imp.name);
      return EBADF;
    };
  }
  const instance = await WebAssembly.instantiate(module, { wasi_snapshot_preview1: wasi });
  if (typeof instance.exports._initialize === 'function') instance.exports._initialize();
  return { exports: instance.exports, stubCalls };
}

function writeWavFloat(path, samples, rate, channels) {
  const dataBytes = samples.length * 4;
  const buf = Buffer.alloc(44 + dataBytes);
  buf.write('RIFF', 0);
  buf.writeUInt32LE(4 + (8 + 16) + (8 + dataBytes), 4);
  buf.write('WAVEfmt ', 8);
  buf.writeUInt32LE(16, 16);
  buf.writeUInt16LE(3, 20); // IEEE float
  buf.writeUInt16LE(channels, 22);
  buf.writeUInt32LE(rate, 24);
  buf.writeUInt32LE(rate * channels * 4, 28);
  buf.writeUInt16LE(channels * 4, 32);
  buf.writeUInt16LE(32, 34);
  buf.write('data', 36);
  buf.writeUInt32LE(dataBytes, 40);
  Buffer.from(samples.buffer, samples.byteOffset, dataBytes).copy(buf, 44);
  writeFileSync(path, buf);
}

function parseArgs(argv) {
  const o = { rate: 48000, block: 128, tail: 4.0, bpm: 120.0, seed: -1, overrides: [], wasm: resolve(here, '../public/tapedream.wasm') };
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    const need = () => {
      if (i + 1 >= argv.length) throw new Error(`bad or incomplete argument '${a}'`);
      return argv[++i];
    };
    switch (a) {
      case '--help':
      case '-h': usage(); process.exit(0); break;
      case '--preset': o.preset = need(); break;
      case '--midi': o.midi = need(); break;
      case '--out': o.out = need(); break;
      case '--wasm': o.wasm = need(); break;
      case '--seed': o.seed = parseInt(need(), 10); break;
      case '--rate': o.rate = parseInt(need(), 10); break;
      case '--block': o.block = parseInt(need(), 10); break;
      case '--tail': o.tail = parseFloat(need()); break;
      case '--bpm': o.bpm = parseFloat(need()); break;
      case '--set': o.overrides.push(parseSetArg(need())); break;
      default: throw new Error(`bad or incomplete argument '${a}'`);
    }
  }
  if (!o.preset || !o.midi || !o.out) throw new Error('--preset, --midi and --out are required');
  if (!(o.rate >= 8000 && o.rate <= 192000 && o.block >= 1 && o.block <= 4096 && o.tail >= 0 && o.bpm > 0))
    throw new Error('argument out of range');
  return o;
}

async function main() {
  let o;
  try {
    o = parseArgs(process.argv.slice(2));
  } catch (e) {
    process.stderr.write(`render-wasm: ${e.message}\n`);
    usage();
    return 2;
  }
  const preset = parsePreset(readFileSync(o.preset, 'utf8'));
  if (preset.error) {
    process.stderr.write(`render-wasm: ${preset.error}\n`);
    return 2;
  }
  for (const k of preset.ignored) process.stderr.write(`preset: ignored key '${k}'\n`);
  for (const w of preset.warnings) process.stderr.write(`preset: warning: ${w}\n`);
  const midi = parseMidi(new Uint8Array(readFileSync(o.midi)));

  const { exports: w, stubCalls } = await loadEngineModule(o.wasm);
  if (w.td_num_params() !== PARAMS.length)
    throw new Error(`WASM has ${w.td_num_params()} parameters but generated/params.js has ${PARAMS.length}: rebuild the wasm`);
  const eng = w.td_create(o.rate, o.block);
  if (!eng) throw new Error('td_create failed');
  for (let i = 0; i < PARAMS.length; i++) w.td_set_param(eng, i, preset.values[i]);
  for (const { index, value } of o.overrides) w.td_set_param(eng, index, value);
  if (o.seed >= 0) w.td_set_param(eng, PARAMS.findIndex((p) => p.id === 'variation'), o.seed);
  w.td_reset(eng); // smoothers snap to the loaded values

  // Absolute sample time of every event; the tail runs from the last event onwards.
  const times = midi.map((m) => Math.round(m.seconds * o.rate));
  const lastTime = times.reduce((a, b) => Math.max(a, b), 0);
  const total = lastTime + Math.round(o.tail * o.rate);

  const out = new Float32Array(total * 2);
  const left = new Float32Array(w.memory.buffer, w.td_left(eng), o.block);
  const right = new Float32Array(w.memory.buffer, w.td_right(eng), o.block);
  let next = 0;
  for (let start = 0; start < total; start += o.block) {
    const n = Math.min(o.block, total - start);
    for (; next < midi.length && times[next] < start + n; ++next) {
      const m = midi[next];
      w.td_queue_event(eng, Math.max(times[next] - start, 0), m.type, m.channel, m.data1, m.data2, m.value);
    }
    w.td_set_transport(eng, 1, start, o.bpm);
    w.td_process(eng, n);
    for (let i = 0; i < n; i++) {
      out[(start + i) * 2] = left[i];
      out[(start + i) * 2 + 1] = right[i];
    }
  }
  w.td_destroy(eng);
  if (stubCalls.length) process.stderr.write(`render-wasm: warning: WASI stubs were called: ${stubCalls.join(',')}\n`);
  writeWavFloat(o.out, out, o.rate, 2);
  return 0;
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  main().then(
    (code) => process.exit(code),
    (e) => {
      process.stderr.write(`render-wasm: ${e.message}\n`);
      process.exit(2);
    },
  );
}
