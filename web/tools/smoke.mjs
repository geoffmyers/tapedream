#!/usr/bin/env node
// Browser smoke test for the built instrument (npm run build first), no dependencies beyond Node:
// drives a headless Chrome over the DevTools protocol (default: the host's chrome-isolated on :9232),
// loads `vite preview` (started here when nothing answers on :4173), clicks the start overlay, plays
// on-screen and computer keys and checks that the worklet posts a non-zero meter peak, that a preset
// loads and that the page logs no errors. Saves a screenshot.
//   node web/tools/smoke.mjs [--cdp http://127.0.0.1:9232] [--url http://localhost:4173/] [--shot PATH]
//                            [--relay <container> [--relay-host <docker gateway address>]]
// chrome-isolated runs in a container, so its `localhost` is itself and cannot see the host's preview
// server. `--relay <container>` starts the container's own tcp-forward.py (no socat in the image) so
// that localhost:4173 inside it reaches `vite preview` bound to the docker gateway, and stops it again:
// the page is then served from `localhost`, a secure context (AudioWorklet and Web MIDI need one).
import { execFileSync, spawn } from 'node:child_process';
import { mkdirSync, writeFileSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const here = dirname(fileURLToPath(import.meta.url));
const webDir = resolve(here, '..');
const args = process.argv.slice(2);
const opt = (name, dflt) => (args.includes(name) ? args[args.indexOf(name) + 1] : dflt);
const CDP = opt('--cdp', 'http://127.0.0.1:9232');
const URL_ = opt('--url', 'http://localhost:4173/');
const RELAY = opt('--relay', '');
const RELAY_HOST = opt('--relay-host', process.env.RELAY_HOST || '');
if (RELAY && !RELAY_HOST) {
  console.error('--relay needs the docker gateway address: pass --relay-host <address> or set RELAY_HOST');
  process.exit(2);
}
const SHOT = resolve(opt('--shot', join(webDir, '..', 'build', 'screenshot-task11.png')));

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const failures = [];
const check = (ok, what) => {
  process.stdout.write(`${ok ? 'ok  ' : 'FAIL'} ${what}\n`);
  if (!ok) failures.push(what);
};

async function reachable(url) {
  try {
    return (await fetch(url)).ok;
  } catch {
    return false;
  }
}

async function main() {
  let preview = null;
  const hostUrl = RELAY ? `http://${RELAY_HOST}:4173/` : URL_;
  if (!(await reachable(hostUrl))) {
    const vite = join(webDir, 'node_modules/vite/bin/vite.js');
    preview = spawn(process.execPath, [vite, 'preview', ...(RELAY ? ['--host', RELAY_HOST] : [])], { cwd: webDir, stdio: 'ignore' });
    for (let i = 0; i < 50 && !(await reachable(hostUrl)); i++) await sleep(200);
    if (!(await reachable(hostUrl))) throw new Error(`vite preview did not come up on ${hostUrl} (run npm run build first)`);
  }
  if (RELAY) {
    execFileSync('docker', ['exec', '-d', RELAY, 'sh', '-c',
      `echo $$ > /tmp/td-relay.pid; exec /lsiopy/bin/python3 /opt/myers/isolated/tcp-forward.py 4173 ${RELAY_HOST} 4173`]);
    await sleep(800);
  }
  try {
    await run();
  } finally {
    preview?.kill();
    if (RELAY) {
      try {
        execFileSync('docker', ['exec', RELAY, 'sh', '-c', 'kill $(cat /tmp/td-relay.pid) 2>/dev/null; rm -f /tmp/td-relay.pid']);
      } catch { /* already gone */ }
    }
  }
}

async function run() {
  const target = await (await fetch(`${CDP}/json/new?about:blank`, { method: 'PUT' })).json();
  const ws = new WebSocket(target.webSocketDebuggerUrl);
  await new Promise((res, rej) => { ws.onopen = res; ws.onerror = () => rej(new Error('CDP websocket failed')); });
  let nextId = 1;
  const pending = new Map();
  const consoleErrors = [];
  ws.onmessage = (ev) => {
    const m = JSON.parse(ev.data);
    if (m.id && pending.has(m.id)) {
      const { res, rej } = pending.get(m.id);
      pending.delete(m.id);
      if (m.error) rej(new Error(`${m.error.message}`)); else res(m.result);
    } else if (m.method === 'Runtime.consoleAPICalled' && m.params.type === 'error') {
      consoleErrors.push(m.params.args.map((a) => a.value ?? a.description).join(' '));
    } else if (m.method === 'Runtime.exceptionThrown') {
      consoleErrors.push(m.params.exceptionDetails.exception?.description ?? m.params.exceptionDetails.text);
    } else if (m.method === 'Log.entryAdded' && m.params.entry.level === 'error') {
      consoleErrors.push(`${m.params.entry.text} ${m.params.entry.url ?? ''}`);
    }
  };
  const send = (method, params = {}) => new Promise((res, rej) => {
    const id = nextId++;
    pending.set(id, { res, rej });
    ws.send(JSON.stringify({ id, method, params }));
  });
  const evalJs = async (expression) => {
    const r = await send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
    if (r.exceptionDetails) throw new Error(r.exceptionDetails.exception?.description ?? r.exceptionDetails.text);
    return r.result.value;
  };
  const waitFor = async (expr, ms = 8000) => {
    const t0 = Date.now();
    while (Date.now() - t0 < ms) {
      if (await evalJs(expr).catch(() => false)) return true;
      await sleep(100);
    }
    return false;
  };

  try {
    await send('Page.enable');
    await send('Runtime.enable');
    await send('Log.enable');
    await send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 1000, deviceScaleFactor: 1, mobile: false });
    await send('Page.navigate', { url: URL_ });
    check(await waitFor('document.readyState === "complete" && !!document.querySelector("#start")'), 'page loads and shows the start overlay');
    check(await waitFor('document.querySelectorAll(".panel").length === 17'), 'panels rendered');
    check(await waitFor('document.querySelectorAll("#preset option").length >= 1'), 'factory preset list loaded');
    check(await evalJs('document.querySelectorAll(".panel.pending").length === 0'), 'no panel is pending: every section is live');
    check(await evalJs('!!document.querySelector("a[href=\\"https://github.com/geoffmyers/tapedream\\"]") && document.body.textContent.includes("View source on GitHub")'), 'GitHub footer link');
    check(await evalJs('document.querySelectorAll("a[href=\\"https://www.geoffmyers.com\\"]").length >= 2'), 'home icon and Built by link to geoffmyers.com');

    // Click to start (a real mouse click is a user gesture).
    const b = await evalJs('(() => { const r = document.querySelector("#start").getBoundingClientRect(); return [r.x + r.width / 2, r.y + r.height / 2]; })()');
    await send('Input.dispatchMouseEvent', { type: 'mousePressed', x: b[0], y: b[1], button: 'left', clickCount: 1 });
    await send('Input.dispatchMouseEvent', { type: 'mouseReleased', x: b[0], y: b[1], button: 'left', clickCount: 1 });
    const started = await waitFor('!document.querySelector("#overlay") && window.__tapedream.host.running', 10000);
    check(started, 'start overlay click starts the audio context');
    if (!started) {
      process.stdout.write(`overlay note: ${await evalJs('document.querySelector("#ov-note")?.textContent')}\n`);
    }

    // On-screen key (middle C) held with the mouse.
    const k = await evalJs('(() => { const r = document.querySelector(".key.white[data-note=\\"60\\"]").getBoundingClientRect(); return [r.x + r.width / 2, r.y + r.height * 0.7]; })()');
    await send('Input.dispatchMouseEvent', { type: 'mousePressed', x: k[0], y: k[1], button: 'left', clickCount: 1 });
    const peaked = await waitFor('window.__tapedream.host.meters().peakL > 0 || window.__tapedream.host.meters().peakR > 0', 5000);
    check(peaked, 'pressing an on-screen key gives a meter peak > 0');
    const peak = await evalJs('Math.max(window.__tapedream.host.meters().peakL, window.__tapedream.host.meters().peakR)');
    process.stdout.write(`     peak ${peak}\n`);
    check(await waitFor('window.__tapedream.host.meters().voices >= 1', 3000), 'a voice is sounding');
    check(await evalJs('document.querySelector(".key.white[data-note=\\"60\\"]").classList.contains("down")'), 'pressed key is lit');
    // A computer-keyboard chord on top (D, G).
    for (const [code, key] of [['KeyD', 'd'], ['KeyG', 'g']]) {
      await send('Input.dispatchKeyEvent', { type: 'rawKeyDown', code, key, windowsVirtualKeyCode: key.toUpperCase().charCodeAt(0) });
    }
    await sleep(900);
    check(await evalJs('window.__tapedream.host.meters().voices >= 2'), 'computer keys add voices');
    check(await evalJs('window.__tapedream.host.meters().cpu >= 0'), 'cpu meter reports');

    // Preset load.
    const loaded = await evalJs(`(async () => {
      const sel = document.querySelector('#preset');
      sel.value = [...sel.options].find((o) => o.textContent.trim() === "Init").value; sel.dispatchEvent(new Event('change'));
      await new Promise((r) => setTimeout(r, 600));
      return document.querySelector('.name-input').value;
    })()`);
    check(loaded === 'Init', `preset loads (name box shows "${loaded}")`);
    // The menu: Init first and outside any group, then the Polyphonic and Monophonic optgroups; a preset from each loads.
    check(await evalJs('(() => { const s = document.querySelector("#preset"); return s.firstElementChild.tagName === "OPTION" && s.firstElementChild.textContent === "Init"; })()'), 'the preset menu starts with Init, outside any group');
    check(await evalJs('JSON.stringify([...document.querySelectorAll("#preset optgroup")].map((g) => g.label)) === JSON.stringify(["Polyphonic", "Monophonic"])'), 'the preset menu has the Polyphonic and Monophonic groups, in that order');
    for (const [group, label, want] of [['Polyphonic', 'Pads \u00b7 Slow Tide', 'Slow Tide'], ['Monophonic', 'Bass \u00b7 Warm Sub', 'Warm Sub']]) {
      const got = await evalJs(`(async () => {
        const o = [...document.querySelectorAll('#preset optgroup[label="${group}"] option')].find((x) => x.textContent === ${JSON.stringify(label)});
        if (!o) return 'missing';
        const sel = document.querySelector('#preset'); sel.value = o.value; sel.dispatchEvent(new Event('change'));
        await new Promise((r) => setTimeout(r, 600));
        return document.querySelector('.name-input').value;
      })()`);
      check(got === want, `a ${group} preset loads from its group ("${got}")`);
    }
    // Back to Init: the later checks (a jazz chord of 4+ voices) need a polyphonic sound, and the last one loaded is monophonic.
    await evalJs(`(async () => { const sel = document.querySelector('#preset'); sel.value = 'init.json'; sel.dispatchEvent(new Event('change')); await new Promise((r) => setTimeout(r, 600)); })()`);
    await evalJs('window.__tapedream.host.setParam(0, 0.8)'); // age to 80 %: the deck label follows
    await sleep(300);

    await sleep(500);
    mkdirSync(dirname(SHOT), { recursive: true });
    const shot = await send('Page.captureScreenshot', { format: 'png' });
    writeFileSync(SHOT, Buffer.from(shot.data, 'base64'));
    process.stdout.write(`screenshot: ${SHOT}\n`);

    // Release, then no stuck notes: Play twice quickly, then Stop, and every voice must end.
    await send('Input.dispatchMouseEvent', { type: 'mouseReleased', x: k[0], y: k[1], button: 'left', clickCount: 1 });
    for (const [code, key] of [['KeyD', 'd'], ['KeyG', 'g']]) {
      await send('Input.dispatchKeyEvent', { type: 'keyUp', code, key, windowsVirtualKeyCode: key.toUpperCase().charCodeAt(0) });
    }
    await evalJs('document.querySelector("#sessionbar select[aria-label=\\"Test phrase\\"]").value = "chord_pad"');
    await evalJs('(async () => { const play = [...document.querySelectorAll("#sessionbar .btn")].find((b) => b.textContent === "Play"); play.click(); await new Promise((r) => setTimeout(r, 400)); play.click(); await new Promise((r) => setTimeout(r, 600)); [...document.querySelectorAll("#sessionbar .btn")].find((b) => b.textContent === "Stop").click(); })()');
    check(await waitFor('window.__tapedream.host.meters().voices === 0', 3000), 'Play twice then Stop leaves no voices sounding');

    // Looping: Play keeps sounding, picking another phrase restarts the loop with it, Stop ends it.
    await evalJs('(async () => { const q = (t) => [...document.querySelectorAll("#sessionbar .btn")].find((b) => b.textContent === t); const sel = document.querySelector("#sessionbar select[aria-label=\\"Test phrase\\"]"); sel.value = "chord_pad"; q("Play").click(); await new Promise((r) => setTimeout(r, 800)); sel.value = "melody"; sel.dispatchEvent(new Event("change")); })()');
    check(await waitFor('window.__tapedream.host.meters().voices > 0', 3000), 'Play loops; changing the phrase restarts it with sound');
    // A wrap really happened: at 300 bpm a bar is 0.8 s, so the melody phrase wraps within seconds.
    await evalJs('window.__tapedream.host.setBpm(300)');
    await evalJs('(() => { const sel = document.querySelector("#sessionbar select[aria-label=\\"Test phrase\\"]"); sel.value = "chord_pad"; sel.dispatchEvent(new Event("change")); })()');
    check(await waitFor('window.__tapedream.host.meters().loops >= 1', 30000), 'the phrase wrapped at least once (worklet loop counter)');
    check(await waitFor('window.__tapedream.host.meters().voices > 0', 3000), 'voices still sound after the wrap');
    await evalJs('[...document.querySelectorAll("#sessionbar .btn")].find((b) => b.textContent === "Stop").click()');
    check(await waitFor('window.__tapedream.host.meters().voices === 0', 3000), 'Stop ends the loop and leaves no voices sounding');

    // A jazz phrase (test-midi/jazz/): selected from its optgroup, plays, stops.
    await evalJs('window.__tapedream.host.setBpm(84)');
    check(await evalJs('!!document.querySelector("#sessionbar select[aria-label=\\"Test phrase\\"] optgroup[label=Jazz] option[value=\\"jazz/blues-in-f\\"]")'), 'the Jazz optgroup lists the blues phrase');
    await evalJs('(() => { const sel = document.querySelector("#sessionbar select[aria-label=\\"Test phrase\\"]"); sel.value = "jazz/blues-in-f"; [...document.querySelectorAll("#sessionbar .btn")].find((b) => b.textContent === "Play").click(); })()');
    check(await waitFor('window.__tapedream.host.meters().voices >= 4', 5000), 'a jazz chord sounds (4+ voices)');
    check(await waitFor('document.querySelector("#sessionbar input[aria-label^=\\"Tempo\\"]").value === "84"', 3000), 'the jazz phrase sets the tempo to its own 84 BPM');
    await evalJs('[...document.querySelectorAll("#sessionbar .btn")].find((b) => b.textContent === "Stop").click()');
    check(await waitFor('window.__tapedream.host.meters().voices === 0', 8000), 'Stop ends the jazz phrase');

    // Narrow viewports: no horizontal scroll.
    for (const w of [520, 375, 360]) {
      await send('Emulation.setDeviceMetricsOverride', { width: w, height: 900, deviceScaleFactor: 1, mobile: false });
      await sleep(300);
      check(await evalJs('document.documentElement.scrollWidth <= window.innerWidth + 1'), `no horizontal scroll at ${w} px`);
      if (w === 375) {
        const shot375 = await send('Page.captureScreenshot', { format: 'png' });
        writeFileSync(SHOT.replace(/\.png$/, '-375.png'), Buffer.from(shot375.data, 'base64'));
      }
    }

    check(consoleErrors.length === 0, `no console errors${consoleErrors.length ? `: ${consoleErrors.join(' | ')}` : ''}`);
  } finally {
    ws.close();
    await fetch(`${CDP}/json/close/${target.id}`).catch(() => {});
  }
}

main().then(
  () => {
    if (failures.length) {
      process.stdout.write(`\n${failures.length} check(s) failed\n`);
      process.exit(1);
    }
    process.stdout.write('\nsmoke test passed\n');
    process.exit(0);
  },
  (e) => {
    process.stderr.write(`smoke: ${e.message}\n`);
    process.exit(2);
  },
);
