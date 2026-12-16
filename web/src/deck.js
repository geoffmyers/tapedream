// The cassette: reels turn at the engine's tape speed, the whole shell wobbles with the wow, the tape
// window dims with dropouts and a row of bars shows the tracking error. Purely a view of host.meters().
const SVG = 'http://www.w3.org/2000/svg';
const svg = (tag, attrs = {}, parent) => {
  const n = document.createElementNS(SVG, tag);
  for (const [k, v] of Object.entries(attrs)) n.setAttribute(k, String(v));
  if (parent) parent.append(n);
  return n;
};

const BARS = 24;

export function createDeck(host) {
  const root = svg('svg', { viewBox: '0 0 440 290', class: 'deck', role: 'img', 'aria-label': 'Cassette tape deck: the reels turn with the tape speed' });
  const shell = svg('g', { class: 'deck-shell' }, root);
  svg('rect', { x: 10, y: 10, width: 420, height: 262, rx: 16, class: 'cass-body' }, shell);
  // screws
  for (const [x, y] of [[28, 28], [412, 28], [28, 254], [412, 254]]) {
    svg('circle', { cx: x, cy: y, r: 6, class: 'cass-screw' }, shell);
    svg('line', { x1: x - 3.5, y1: y - 3.5, x2: x + 3.5, y2: y + 3.5, class: 'cass-screw-slot' }, shell);
  }
  // paper label
  svg('rect', { x: 44, y: 24, width: 352, height: 92, rx: 6, class: 'cass-label' }, shell);
  svg('rect', { x: 44, y: 24, width: 352, height: 24, rx: 6, class: 'cass-label-band' }, shell);
  svg('line', { x1: 64, y1: 80, x2: 376, y2: 80, class: 'cass-rule' }, shell);
  svg('line', { x1: 64, y1: 100, x2: 376, y2: 100, class: 'cass-rule' }, shell);
  const side = svg('text', { x: 58, y: 41, class: 'cass-side' }, shell);
  side.textContent = 'A';
  const nameEl = svg('text', { x: 64, y: 72, class: 'cass-name' }, shell);
  nameEl.textContent = 'Init';
  const ageEl = svg('text', { x: 376, y: 41, class: 'cass-age', 'text-anchor': 'end' }, shell);
  ageEl.textContent = 'Age 40 %';

  // window
  svg('rect', { x: 78, y: 126, width: 284, height: 84, rx: 42, class: 'cass-window' }, shell);
  const tape = svg('g', { class: 'tape-view' }, shell);
  svg('rect', { x: 100, y: 138, width: 240, height: 60, rx: 30, class: 'tape-pack' }, tape);
  const reels = [160, 280].map((cx) => {
    const g = svg('g', { transform: `translate(${cx} 168)` }, tape);
    svg('circle', { r: 26, class: 'reel-ring' }, g);
    const spin = svg('g', {}, g);
    for (let i = 0; i < 6; i++) svg('rect', { x: -2.5, y: -24, width: 5, height: 11, rx: 1.5, class: 'reel-spoke', transform: `rotate(${i * 60})` }, spin);
    svg('circle', { r: 9, class: 'reel-hub' }, spin);
    svg('circle', { r: 3, class: 'reel-pin' }, spin);
    return spin;
  });
  svg('line', { x1: 186, y1: 190, x2: 254, y2: 190, class: 'tape-run' }, tape);
  const dim = svg('rect', { x: 78, y: 126, width: 284, height: 84, rx: 42, class: 'dropout-veil', opacity: 0 }, shell);

  // lower trapezoid with tracking bars
  svg('path', { d: 'M 96 272 L 118 226 L 322 226 L 344 272 Z', class: 'cass-foot' }, shell);
  const bars = [];
  const bw = 6;
  for (let i = 0; i < BARS; i++) {
    bars.push(svg('rect', { x: 130 + i * (bw + 2.1), y: 262, width: bw, height: 2, rx: 1, class: 'trk-bar' }, shell));
  }
  svg('circle', { cx: 130, cy: 240, r: 5, class: 'cass-hole' }, shell);
  svg('circle', { cx: 310, cy: 240, r: 5, class: 'cass-hole' }, shell);

  // Reduced motion is read live: the setting can change while the page is open.
  const mq = globalThis.matchMedia?.('(prefers-reduced-motion: reduce)');
  let reduce = mq?.matches ?? false;
  mq?.addEventListener?.('change', (e) => { reduce = e.matches; });
  let angle = 0;
  let last = performance.now();
  const jitter = (i, t) => 0.5 + 0.5 * Math.sin(t * 9 + i * 12.9898) * Math.cos(t * 5.3 + i * 4.1);
  // Only an attribute whose text changed is written (most frames change few of them).
  const cache = new WeakMap();
  const put = (node, name, text) => {
    const key = `${name}`;
    let c = cache.get(node);
    if (!c) cache.set(node, (c = {}));
    if (c[key] !== text) { c[key] = text; node.setAttribute(name, text); }
  };

  function frame(now) {
    const dt = Math.min(0.1, (now - last) / 1000);
    last = now;
    const m = host.meters();
    if (!reduce) angle = (angle + m.tapeSpeed * 150 * dt) % 360;
    const rot = `rotate(${angle.toFixed(1)})`;
    put(reels[0], 'transform', rot);
    put(reels[1], 'transform', rot);
    const wow = reduce ? 0 : m.wowNow;
    put(shell, 'transform', `translate(0 ${(wow * 5).toFixed(2)}) rotate(${(wow * 1.6).toFixed(2)} 220 140)`);
    put(dim, 'opacity', (m.dropoutNow * 0.85).toFixed(3));
    const t = now / 1000;
    const err = Math.min(1, Math.abs(m.trackingErrorNow));
    for (let i = 0; i < BARS; i++) {
      const h = 2 + err * 16 * jitter(i, t);
      put(bars[i], 'height', h.toFixed(1));
      put(bars[i], 'y', (266 - h).toFixed(1));
    }
    requestAnimationFrame(frame);
  }
  requestAnimationFrame(frame);

  return {
    el: root,
    setName(name) {
      nameEl.textContent = name.length > 26 ? `${name.slice(0, 25)}…` : name;
    },
    setAge(v) {
      ageEl.textContent = `Age ${Math.round(v * 100)} %`;
    },
  };
}
