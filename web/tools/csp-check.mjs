#!/usr/bin/env node
// Content-Security-Policy check: serves web/dist over HTTPS with the exact headers of web/public/_headers, loads the page
// in a Chrome reachable over CDP, starts the audio, plays a note, loads a preset and fails on any CSP violation, console
// error or page exception. Like longrun.mjs it uses a throwaway self-signed certificate (an https page is a secure context).
//   node web/tools/csp-check.mjs --cdp http://127.0.0.1:9232 --host <address the browser reaches this machine on> [--port 4444] [--headers FILE]
import { execFileSync } from 'node:child_process';
import { mkdtempSync, readFileSync, statSync } from 'node:fs';
import https from 'node:https';
import { tmpdir } from 'node:os';
import { dirname, extname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const here = dirname(fileURLToPath(import.meta.url));
const dist = resolve(here, '..', 'dist');
const args = process.argv.slice(2);
const opt = (n, d) => (args.includes(n) ? args[args.indexOf(n) + 1] : d);
const CDP = opt('--cdp', 'http://127.0.0.1:9232');
const HOST = opt('--host', '');
const PORT = Number(opt('--port', '4444'));
if (!HOST) { console.error('--host <address> is required'); process.exit(2); }

// web/public/_headers: "/*" then indented "Name: value" lines (only the all-paths block is used here).
const headers = {};
let inAll = false;
for (const line of readFileSync(opt('--headers', resolve(here, '..', 'public', '_headers')), 'utf8').split('\n')) {
  if (!line.trim() || line.startsWith('#')) continue;
  if (!line.startsWith(' ')) { inAll = line.trim() === '/*'; continue; }
  if (inAll) { const i = line.indexOf(':'); headers[line.slice(0, i).trim()] = line.slice(i + 1).trim(); }
}
if (!headers['Content-Security-Policy']) { console.error('no Content-Security-Policy in public/_headers'); process.exit(2); }

const TYPES = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css', '.wasm': 'application/wasm', '.json': 'application/json', '.svg': 'image/svg+xml', '.mid': 'audio/midi' };
const tmp = mkdtempSync(join(tmpdir(), 'td-cert-'));
execFileSync('openssl', ['req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-keyout', join(tmp, 'k.pem'), '-out', join(tmp, 'c.pem'), '-days', '1', '-subj', '/CN=tapedream-csp', '-addext', `subjectAltName=IP:${HOST}`], { stdio: 'ignore' });
const server = https.createServer({ key: readFileSync(join(tmp, 'k.pem')), cert: readFileSync(join(tmp, 'c.pem')) }, (req, res) => {
  const p = join(dist, decodeURIComponent(new URL(req.url, 'https://x').pathname));
  const file = p.startsWith(dist) && statSync(p, { throwIfNoEntry: false })?.isFile() ? p : join(dist, 'index.html');
  res.writeHead(200, { ...headers, 'content-type': TYPES[extname(file)] ?? 'application/octet-stream' });
  res.end(readFileSync(file));
});
await new Promise((r) => server.listen(PORT, '0.0.0.0', r));

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const target = await (await fetch(`${CDP}/json/new?about:blank`, { method: 'PUT' })).json();
const ws = new WebSocket(target.webSocketDebuggerUrl.replace(/ws:\/\/[^/]+/, `ws://${new URL(CDP).host}`));
await new Promise((res, rej) => { ws.onopen = res; ws.onerror = () => rej(new Error('CDP websocket failed')); });
let id = 1;
const pending = new Map();
const problems = [];
ws.onmessage = (ev) => {
  const m = JSON.parse(ev.data);
  if (m.id && pending.has(m.id)) { const { res, rej } = pending.get(m.id); pending.delete(m.id); m.error ? rej(new Error(m.error.message)) : res(m.result); }
  else if (m.method === 'Log.entryAdded' && ['error', 'warning'].includes(m.params.entry.level)) problems.push(`log ${m.params.entry.level}: ${m.params.entry.text} ${m.params.entry.url ?? ''}`);
  else if (m.method === 'Runtime.consoleAPICalled' && m.params.type === 'error') problems.push(`console.error: ${m.params.args.map((a) => a.value ?? a.description).join(' ')}`);
  else if (m.method === 'Runtime.exceptionThrown') problems.push(`exception: ${m.params.exceptionDetails.exception?.description ?? m.params.exceptionDetails.text}`);
};
const send = (method, params = {}) => new Promise((res, rej) => { const i = id++; pending.set(i, { res, rej }); ws.send(JSON.stringify({ id: i, method, params })); });
const evalJs = async (expression) => {
  const r = await send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
  if (r.exceptionDetails) throw new Error(r.exceptionDetails.exception?.description ?? r.exceptionDetails.text);
  return r.result.value;
};
let code = 0;
const check = (ok, what) => { console.log(`${ok ? 'ok  ' : 'FAIL'} ${what}`); if (!ok) code = 1; };
try {
  await send('Page.enable'); await send('Runtime.enable'); await send('Log.enable'); await send('Security.enable');
  await send('Security.setIgnoreCertificateErrors', { ignore: true });
  await send('Page.navigate', { url: `https://${HOST}:${PORT}/` });
  for (let i = 0; i < 100 && !(await evalJs('!!document.querySelector("#start")').catch(() => false)); i++) await sleep(200);
  const b = await evalJs('(() => { const r = document.querySelector("#start").getBoundingClientRect(); return [r.x + r.width / 2, r.y + r.height / 2]; })()');
  await send('Input.dispatchMouseEvent', { type: 'mousePressed', x: b[0], y: b[1], button: 'left', clickCount: 1 });
  await send('Input.dispatchMouseEvent', { type: 'mouseReleased', x: b[0], y: b[1], button: 'left', clickCount: 1 });
  for (let i = 0; i < 100 && !(await evalJs('!!window.__tapedream && window.__tapedream.host.running').catch(() => false)); i++) await sleep(200);
  check(await evalJs('window.__tapedream.host.running'), 'audio starts under the policy (the worklet and wasm load)');
  for (let i = 0; i < 50 && (await evalJs('!!document.querySelector("#overlay")')); i++) await sleep(100);
  check(!(await evalJs('!!document.querySelector("#overlay")')), 'the start overlay is gone');
  await evalJs('window.__tapedream.host.noteOn(60, 110)');
  let peak = 0;
  for (let i = 0; i < 30 && peak <= 0; i++) { await sleep(200); peak = await evalJs('window.__tapedream.host.meters().peakL'); }
  check(peak > 0, `sound is produced (peak ${peak.toFixed(3)})`);
  await sleep(500);
  const first = await evalJs('(() => { const s = document.querySelector("#preset"); return s.options.length > 1 ? s.options[1].value : ""; })()');
  if (first) {
    await evalJs(`(() => { const s = document.querySelector("#preset"); s.value = ${JSON.stringify(first)}; s.dispatchEvent(new Event("change")); })()`);
    await sleep(800);
    check((await evalJs('document.querySelector("#toast").textContent')).startsWith('Loaded'), 'a preset loads (fetch is allowed)');
  }
  await sleep(1000);
  check(problems.length === 0, `no CSP violation, console error or exception${problems.length ? `: ${problems.join(' | ')}` : ''}`);
} catch (e) {
  console.log('FAIL', e.message);
  code = 1;
} finally {
  ws.close(); server.close();
}
process.exit(code);
