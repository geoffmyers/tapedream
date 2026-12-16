import assert from 'node:assert/strict';
import { test } from 'node:test';
import { createBrowserHost } from '../src/browser-host.js';

// Stand-ins for the Web Audio objects. A context is "running" once resume() has been called.
function fakeEnv({ sampleRate = 48000, rejectWorklet = false } = {}) {
  const created = [];
  const nodes = [];
  class Ctx {
    constructor(opts = {}) {
      this.sampleRate = opts.sampleRate ?? sampleRate;
      this.opts = opts;
      this.state = 'suspended';
      this.closed = false;
      this.destination = {};
      this.audioWorklet = { addModule: async () => { if (rejectWorklet) throw new Error('worklet refused'); } };
      created.push(this);
    }
    async resume() { this.state = 'running'; this.onstatechange?.(); }
    async close() { this.closed = true; this.state = 'closed'; }
  }
  class Node {
    constructor() {
      this.port = { postMessage: () => {}, onmessage: null };
      this.disconnected = false;
      nodes.push(this);
    }
    connect() {}
    disconnect() { this.disconnected = true; }
  }
  globalThis.AudioWorkletNode = Node;
  globalThis.fetch = async () => ({ ok: true, arrayBuffer: async () => Uint8Array.from([0, 0x61, 0x73, 0x6d, 1, 0, 0, 0]).buffer });
  return { Ctx, created, nodes };
}
const meters = { t: 'meters', peakL: 0, peakR: 0, voices: 0, tapeSpeed: 1, wowNow: 0, dropoutNow: 0, trackingErrorNow: 0, cpu: 0, loops: 0 };

test('start resolves only when the worklet reports (audio is flowing)', async () => {
  const { Ctx, nodes } = fakeEnv();
  const session = {};
  const host = createBrowserHost({ wasmUrl: 'x.wasm', workletUrl: 'w.js' }, { AudioContext: Ctx, audioSession: session, startTimeoutMs: 2000 });
  let done = false;
  const p = host.start().then(() => { done = true; });
  await new Promise((r) => setTimeout(r, 50));
  assert.equal(done, false, 'not resolved before the first meters message');
  nodes[0].port.onmessage({ data: meters });
  await p;
  assert.equal(done, true);
  assert.equal(host.running, true);
  assert.equal(session.type, 'playback', 'iOS silent switch: the session plays');
});

test('a start that times out or fails closes its context, so retries do not leak contexts', async () => {
  const slow = fakeEnv();
  const host = createBrowserHost({ wasmUrl: 'x.wasm', workletUrl: 'w.js' }, { AudioContext: slow.Ctx, audioSession: null, startTimeoutMs: 60 });
  await assert.rejects(host.start(), /did not start/);
  assert.equal(slow.created[0].closed, true);
  assert.equal(slow.nodes[0].disconnected, true);
  assert.equal(host.running, false);
  await assert.rejects(host.start(), /did not start/); // a retry builds a new context and closes that one too
  assert.equal(slow.created.length, 2);
  assert.equal(slow.created[1].closed, true);

  const bad = fakeEnv({ rejectWorklet: true });
  const host2 = createBrowserHost({ wasmUrl: 'x.wasm', workletUrl: 'w.js' }, { AudioContext: bad.Ctx, audioSession: null });
  await assert.rejects(host2.start(), /worklet refused/);
  assert.equal(bad.created[0].closed, true);
});

test('a device at an unsupported sample rate gets a 48 kHz context instead', async () => {
  for (const rate of [16000, 24000, 192000]) {
    const { Ctx, created, nodes } = fakeEnv({ sampleRate: rate });
    // A context asked for 48 kHz honours it; one created without a rate follows the device.
    class Dev extends Ctx { constructor(o = {}) { super({ ...o, sampleRate: o.sampleRate }); this.sampleRate = o.sampleRate ?? rate; } }
    const host = createBrowserHost({ wasmUrl: 'x.wasm', workletUrl: 'w.js' }, { AudioContext: Dev, audioSession: null, startTimeoutMs: 2000 });
    const p = host.start();
    await new Promise((r) => setTimeout(r, 30));
    nodes[0].port.onmessage({ data: meters });
    await p;
    assert.equal(created.length, 2, `rate ${rate}`);
    assert.equal(created[0].closed, true);
    assert.equal(created[1].opts.sampleRate, 48000);
    assert.equal(host.sampleRate, 48000);
  }
  for (const rate of [44100, 48000, 88200, 96000]) {
    const { Ctx, created, nodes } = fakeEnv({ sampleRate: rate });
    const host = createBrowserHost({ wasmUrl: 'x.wasm', workletUrl: 'w.js' }, { AudioContext: Ctx, audioSession: null, startTimeoutMs: 2000 });
    const p = host.start();
    await new Promise((r) => setTimeout(r, 30));
    nodes[0].port.onmessage({ data: meters });
    await p;
    assert.equal(created.length, 1, `rate ${rate} is kept`);
  }
});

test('running changes are reported and resume() wakes a suspended context', async () => {
  const { Ctx, created, nodes } = fakeEnv();
  const host = createBrowserHost({ wasmUrl: 'x.wasm', workletUrl: 'w.js' }, { AudioContext: Ctx, audioSession: null, startTimeoutMs: 2000 });
  const seen = [];
  host.onRunningChange((r) => seen.push(r));
  const p = host.start();
  await new Promise((r) => setTimeout(r, 30));
  nodes[0].port.onmessage({ data: meters });
  await p;
  created[0].state = 'interrupted'; // an iOS phone call
  created[0].onstatechange();
  assert.equal(host.running, false);
  assert.equal(seen.at(-1), false);
  host.resume();
  await new Promise((r) => setTimeout(r, 10));
  assert.equal(host.running, true);
  assert.equal(seen.at(-1), true);
});
