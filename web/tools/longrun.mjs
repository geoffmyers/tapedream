#!/usr/bin/env node
// Browser long-run check (Task 21): plays a looping test phrase with the long_run_extremes settings for a while and
// reports the worklet's CPU meter, the voices and any audio glitches the browser counted, so it can be run in a neko room
// (or any Chrome reachable over CDP). Serves web/dist itself over HTTPS with a throwaway self-signed certificate and has the
// browser ignore the certificate error (an https page is a secure context; plain http to an IP address is not).
//   node web/tools/longrun.mjs --cdp http://<host>:<port> --host <address the browser reaches this machine on>
//        [--seconds 120] [--phrase chord_pad] [--port 4443]
import { execFileSync } from 'node:child_process';
import { mkdtempSync, readFileSync, statSync } from 'node:fs';
import https from 'node:https';
import { tmpdir } from 'node:os';
import { dirname, extname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { PARAM_INDEX } from '../src/generated/params.js';

const here = dirname(fileURLToPath(import.meta.url));
const dist = resolve(here, '..', 'dist');
const args = process.argv.slice(2);
const opt = (n, d) => (args.includes(n) ? args[args.indexOf(n) + 1] : d);
const CDP = opt('--cdp', 'http://127.0.0.1:9232');
const HOST = opt('--host', '');
const SECONDS = Number(opt('--seconds', '120'));
const PHRASE = opt('--phrase', 'chord_pad');
const PORT = Number(opt('--port', '4443'));
if (!HOST) { console.error('--host <address> is required'); process.exit(2); }

const TYPES = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css', '.wasm': 'application/wasm', '.json': 'application/json', '.svg': 'image/svg+xml', '.mid': 'audio/midi' };
const tmp = mkdtempSync(join(tmpdir(), 'td-cert-'));
execFileSync('openssl', ['req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-keyout', join(tmp, 'k.pem'), '-out', join(tmp, 'c.pem'), '-days', '1', '-subj', '/CN=tapedream-longrun', '-addext', `subjectAltName=IP:${HOST}`], { stdio: 'ignore' });
const server = https.createServer({ key: readFileSync(join(tmp, 'k.pem')), cert: readFileSync(join(tmp, 'c.pem')) }, (req, res) => {
  const p = join(dist, decodeURIComponent(new URL(req.url, 'https://x').pathname));
  const file = p.startsWith(dist) && statSync(p, { throwIfNoEntry: false })?.isFile() ? p : join(dist, 'index.html');
  res.writeHead(200, { 'content-type': TYPES[extname(file)] ?? 'application/octet-stream' });
  res.end(readFileSync(file));
});
await new Promise((r) => server.listen(PORT, '0.0.0.0', r));

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const target = await (await fetch(`${CDP}/json/new?about:blank`, { method: 'PUT' })).json();
const ws = new WebSocket(target.webSocketDebuggerUrl.replace(/ws:\/\/[^/]+/, `ws://${new URL(CDP).host}`));
await new Promise((res, rej) => { ws.onopen = res; ws.onerror = () => rej(new Error('CDP websocket failed')); });
let id = 1;
const pending = new Map();
ws.onmessage = (ev) => {
  const m = JSON.parse(ev.data);
  if (m.id && pending.has(m.id)) { const { res, rej } = pending.get(m.id); pending.delete(m.id); m.error ? rej(new Error(m.error.message)) : res(m.result); }
};
const send = (method, params = {}) => new Promise((res, rej) => { const i = id++; pending.set(i, { res, rej }); ws.send(JSON.stringify({ id: i, method, params })); });
const evalJs = async (expression) => {
  const r = await send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
  if (r.exceptionDetails) throw new Error(r.exceptionDetails.exception?.description ?? r.exceptionDetails.text);
  return r.result.value;
};
let code = 0;
try {
  await send('Page.enable'); await send('Runtime.enable'); await send('Security.enable');
  await send('Security.setIgnoreCertificateErrors', { ignore: true });
  // Keep the AudioContext so its state changes and playout statistics can be read.
  await send('Page.addScriptToEvaluateOnNewDocument', { source: `(() => { const C = window.AudioContext; window.__ctxs = []; window.__stateLog = [];
    window.AudioContext = class extends C { constructor(...a) { super(...a); window.__ctxs.push(this); this.addEventListener('statechange', () => window.__stateLog.push([performance.now() | 0, this.state])); } }; })();` });
  await send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 1000, deviceScaleFactor: 1, mobile: false });
  await send('Page.navigate', { url: `https://${HOST}:${PORT}/` });
  for (let i = 0; i < 100 && !(await evalJs('!!document.querySelector("#start")').catch(() => false)); i++) await sleep(200);
  const b = await evalJs('(() => { const r = document.querySelector("#start").getBoundingClientRect(); return [r.x + r.width / 2, r.y + r.height / 2]; })()');
  await send('Input.dispatchMouseEvent', { type: 'mousePressed', x: b[0], y: b[1], button: 'left', clickCount: 1 });
  await send('Input.dispatchMouseEvent', { type: 'mouseReleased', x: b[0], y: b[1], button: 'left', clickCount: 1 });
  for (let i = 0; i < 100 && !(await evalJs('!!window.__tapedream && window.__tapedream.host.running').catch(() => false)); i++) await sleep(200);
  if (!(await evalJs('window.__tapedream.host.running'))) throw new Error('audio did not start');
  // The long_run_extremes settings (native/tests/test_tracking_stop.cpp).
  const ext = { resonance: 1, echo_feedback: 1.1, reverb_shimmer: 1, echo_mix: 0.5, reverb_mix: 0.6, chorus_mode: 3, age: 1, tracking: 1,
    tape_drive: 1, tape_bump: 1, tape_hf_loss: 1, tape_wow: 1, tape_flutter: 1, tape_drift: 1, tape_sag: 1, tape_dropouts: 1,
    tape_dropout_depth: 1, tape_azimuth: 1, tape_print: 1, tape_generations: 6, hiss: 1, hum: 1, crackle: 1, rumble: 1, master_gain: 6 };
  for (const [k, v] of Object.entries(ext)) await evalJs(`window.__tapedream.host.setParam(${PARAM_INDEX[k]}, ${v})`);
  await evalJs(`(() => { const sel = document.querySelector('#sessionbar select[aria-label="Test phrase"]'); sel.value = ${JSON.stringify(PHRASE)};
    [...document.querySelectorAll('#sessionbar .btn')].find((x) => x.textContent === 'Play').click(); })()`);
  await sleep(1500);
  console.log('buttons:', await evalJs('[...document.querySelectorAll("#sessionbar .btn")].map((x) => x.textContent).join(",")'), 'sel', await evalJs('document.querySelector("#sessionbar select[aria-label=\\"Test phrase\\"]")?.value'));
  console.log('toast:', await evalJs('document.querySelector("#toast").textContent'), '| voices', await evalJs('window.__tapedream.host.meters().voices'));
  const samples = [];
  const t0 = Date.now();
  while (Date.now() - t0 < SECONDS * 1000) {
    await sleep(1000);
    samples.push(await evalJs('(() => { const m = window.__tapedream.host.meters(); return [m.cpu, m.voices, m.loops]; })()'));
  }
  const stats = await evalJs(`(() => { const c = window.__ctxs[0]; const ps = c && c.playoutStats; return { state: c?.state, sampleRate: c?.sampleRate, baseLatency: c?.baseLatency,
    stateLog: window.__stateLog, playout: ps ? { underrunDurationMs: ps.fallbackFramesDuration, underrunEvents: ps.fallbackFramesEvents, totalFramesDuration: ps.totalFramesDuration, avgLatency: ps.averageLatency, maxLatency: ps.maximumLatency } : 'playoutStats not available' }; })()`);
  const cpu = samples.map((s) => s[0]);
  const mean = cpu.reduce((a, c) => a + c, 0) / cpu.length;
  const sorted = [...cpu].sort((a, c) => a - c);
  console.log(JSON.stringify({ seconds: SECONDS, samples: samples.length, cpuMeanPct: +(mean * 100).toFixed(1), cpuP95Pct: +(sorted[Math.floor(sorted.length * 0.95)] * 100).toFixed(1),
    cpuMaxPct: +(sorted.at(-1) * 100).toFixed(1), maxVoices: Math.max(...samples.map((s) => s[1])), loops: samples.at(-1)[2], ...stats }, null, 2));
  if (sorted.at(-1) >= 0.5) { console.log('FAIL: CPU meter reached 50 %'); code = 1; }
  if (stats.state !== 'running') { console.log('FAIL: the audio context is not running'); code = 1; }
} finally {
  ws.close(); server.close();
}
process.exit(code);
