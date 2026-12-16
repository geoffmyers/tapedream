// Controls: SVG knobs, selects, switches, big hold-buttons and the 16-step pattern. Each factory takes
// (param, host, opts) and returns { el, set(plain) } where set() redraws from a value that arrived
// from outside (preset load, MIDI CC). Controls write through the Host only.
import { fromNormalised, toNormalised } from './generated/params.js';
import { formatValue } from './format.js';

const SVG = 'http://www.w3.org/2000/svg';
const svg = (tag, attrs = {}) => {
  const n = document.createElementNS(SVG, tag);
  for (const [k, v] of Object.entries(attrs)) n.setAttribute(k, String(v));
  return n;
};
const html = (tag, cls, text) => {
  const n = document.createElement(tag);
  if (cls) n.className = cls;
  if (text !== undefined) n.textContent = text;
  return n;
};

const START = -135; // degrees from straight up
const SWEEP = 270;
function arcPath(r, fromDeg, toDeg) {
  const pt = (d) => {
    const a = ((d - 90) * Math.PI) / 180;
    return [50 + r * Math.cos(a), 50 + r * Math.sin(a)];
  };
  const [x0, y0] = pt(fromDeg);
  const [x1, y1] = pt(toDeg);
  const large = Math.abs(toDeg - fromDeg) > 180 ? 1 : 0;
  return `M ${x0.toFixed(2)} ${y0.toFixed(2)} A ${r} ${r} 0 ${large} ${toDeg > fromDeg ? 1 : 0} ${x1.toFixed(2)} ${y1.toFixed(2)}`;
}

/** Rotary knob. opts: { size: 'normal'|'large'|'dial', detent: boolean (snap to the centre), label } */
export function createKnob(p, host, opts = {}) {
  const wrap = html('div', `ctl knob ${opts.size ?? 'normal'}`);
  const label = html('div', 'ctl-label', opts.label ?? p.name);
  const face = svg('svg', { viewBox: '0 0 100 100', class: 'knob-face', role: 'slider', tabindex: 0, 'aria-label': opts.label ?? p.name });
  const bipolar = p.min < 0 && p.max > 0;
  const track = svg('path', { d: arcPath(42, START, START + SWEEP), class: 'knob-track' });
  const value = svg('path', { class: 'knob-value' });
  const body = svg('circle', { cx: 50, cy: 50, r: 30, class: 'knob-body' });
  const ridge = svg('circle', { cx: 50, cy: 50, r: 30, class: 'knob-ridge' });
  const needle = svg('line', { x1: 50, y1: 50 - 12, x2: 50, y2: 50 - 28, class: 'knob-needle' });
  face.append(track, value, body, ridge, needle);
  if (bipolar || opts.detent) face.append(svg('line', { x1: 50, y1: 3, x2: 50, y2: 9, class: 'knob-centre' }));
  const readout = html('div', 'ctl-value');
  wrap.append(label, face, readout);

  let plain = host.getParam(p.index);
  const draw = () => {
    const n = toNormalised(p.index, plain);
    const deg = START + SWEEP * n;
    const zero = bipolar ? toNormalised(p.index, 0) : 0;
    const a = START + SWEEP * Math.min(zero, n);
    const b = START + SWEEP * Math.max(zero, n);
    value.setAttribute('d', b - a < 0.5 ? '' : arcPath(42, a, b));
    needle.setAttribute('transform', `rotate(${deg} 50 50)`);
    const text = formatValue(p, plain);
    readout.textContent = text;
    face.setAttribute('aria-valuenow', String(plain));
    face.setAttribute('aria-valuetext', `${p.name} ${text}`);
    face.setAttribute('aria-valuemin', String(p.min));
    face.setAttribute('aria-valuemax', String(p.max));
    wrap.title = `${p.name}: ${text}`;
  };

  const stepped = p.type !== 'float';
  const commit = (norm) => {
    let n = Math.min(1, Math.max(0, norm));
    if (opts.detent && Math.abs(n - 0.5) < 0.025) n = 0.5;
    plain = fromNormalised(p.index, n);
    host.setParam(p.index, plain);
    draw();
  };

  let drag = null;
  face.addEventListener('pointerdown', (e) => {
    if (e.button !== 0) return;
    e.preventDefault();
    face.focus();
    face.setPointerCapture(e.pointerId);
    drag = { y: e.clientY, norm: toNormalised(p.index, plain), id: e.pointerId };
    wrap.classList.add('active');
    host.beginGesture(p.index);
  });
  face.addEventListener('pointermove', (e) => {
    if (!drag || e.pointerId !== drag.id) return;
    const pixels = (opts.size === 'large' ? 260 : 190) * (e.shiftKey ? 8 : 1);
    drag.norm += (drag.y - e.clientY) / pixels;
    drag.y = e.clientY;
    drag.norm = Math.min(1, Math.max(0, drag.norm));
    commit(drag.norm);
  });
  const end = (e) => {
    if (!drag || e.pointerId !== drag.id) return;
    drag = null;
    wrap.classList.remove('active');
    host.endGesture(p.index);
  };
  face.addEventListener('pointerup', end);
  face.addEventListener('pointercancel', end);
  face.addEventListener('dblclick', () => {
    host.beginGesture(p.index);
    plain = p.def;
    host.setParam(p.index, plain);
    draw();
    host.endGesture(p.index);
  });
  face.addEventListener('wheel', (e) => {
    e.preventDefault();
    const dir = e.deltaY < 0 ? 1 : -1;
    host.beginGesture(p.index);
    if (stepped) {
      plain = Math.min(p.max, Math.max(p.min, plain + dir));
      host.setParam(p.index, plain);
      draw();
    } else {
      commit(toNormalised(p.index, plain) + dir * (e.shiftKey ? 0.002 : 0.02));
    }
    host.endGesture(p.index);
  }, { passive: false });
  face.addEventListener('keydown', (e) => {
    const dirs = { ArrowUp: 1, ArrowRight: 1, ArrowDown: -1, ArrowLeft: -1, PageUp: 10, PageDown: -10 };
    if (e.key === 'Home' || e.key === 'End' || e.key in dirs) {
      e.preventDefault();
      host.beginGesture(p.index);
      if (e.key === 'Home') plain = p.min;
      else if (e.key === 'End') plain = p.max;
      else if (stepped) plain = Math.min(p.max, Math.max(p.min, plain + dirs[e.key]));
      else plain = fromNormalised(p.index, toNormalised(p.index, plain) + dirs[e.key] * (e.shiftKey ? 0.002 : 0.02));
      host.setParam(p.index, plain);
      draw();
      host.endGesture(p.index);
    }
  });

  draw();
  return { el: wrap, set(v) { plain = v; draw(); } };
}

/** Drop-down for enum parameters. */
export function createSelect(p, host, opts = {}) {
  const wrap = html('label', 'ctl select');
  const label = html('span', 'ctl-label', opts.label ?? p.name);
  const sel = html('select');
  p.values.forEach((v, i) => {
    const o = html('option', '', v);
    o.value = String(i);
    sel.append(o);
  });
  sel.value = String(Math.round(host.getParam(p.index)));
  sel.addEventListener('change', () => {
    host.beginGesture(p.index);
    host.setParam(p.index, Number(sel.value));
    host.endGesture(p.index);
  });
  wrap.append(label, sel);
  return { el: wrap, set(v) { sel.value = String(Math.round(v)); } };
}

/** On/off switch for bool parameters. */
export function createSwitch(p, host, opts = {}) {
  const wrap = html('div', 'ctl switch');
  const label = html('div', 'ctl-label', opts.label ?? p.name);
  const b = html('button', 'toggle');
  b.type = 'button';
  b.setAttribute('role', 'switch');
  b.append(html('span', 'toggle-lamp'));
  const draw = (v) => {
    b.setAttribute('aria-checked', v >= 0.5 ? 'true' : 'false');
    b.setAttribute('aria-label', opts.label ?? p.name);
    b.classList.toggle('on', v >= 0.5);
  };
  b.addEventListener('click', () => {
    const v = host.getParam(p.index) >= 0.5 ? 0 : 1;
    host.beginGesture(p.index);
    host.setParam(p.index, v);
    host.endGesture(p.index);
    draw(v);
  });
  wrap.append(label, b);
  draw(host.getParam(p.index));
  return { el: wrap, set: draw };
}

/** Large press-and-hold button (momentary parameter). Alt-click latches it; the next click releases. */
export function createBigButton(p, host, opts = {}) {
  const b = html('button', 'ctl bigbutton');
  b.type = 'button';
  const name = html('span', 'big-name', opts.label ?? p.name);
  const hint = html('span', 'big-hint', 'hold, or Alt-click to latch');
  b.append(name, hint);
  let latched = false;
  let held = false;
  const apply = (v) => {
    host.setParam(p.index, v);
    b.classList.toggle('on', v >= 0.5);
    b.setAttribute('aria-pressed', v >= 0.5 ? 'true' : 'false');
  };
  b.addEventListener('pointerdown', (e) => {
    if (e.button !== 0) return;
    e.preventDefault();
    if (latched) {
      latched = false;
      b.classList.remove('latched');
      host.endGesture(p.index);
      apply(0);
      return;
    }
    b.setPointerCapture(e.pointerId);
    host.beginGesture(p.index);
    if (e.altKey) {
      latched = true;
      b.classList.add('latched');
      apply(1);
      return;
    }
    held = true;
    apply(1);
  });
  const up = () => {
    if (!held) return;
    held = false;
    apply(0);
    host.endGesture(p.index);
  };
  // A click that no pointer or key made (assistive technology activating the button, detail 0) latches it, the next one releases.
  let keyActivated = false;
  b.addEventListener('click', (e) => {
    if (e.detail !== 0 || keyActivated) return;
    latched = !latched;
    b.classList.toggle('latched', latched);
    host.beginGesture(p.index);
    apply(latched ? 1 : 0);
    if (!latched) host.endGesture(p.index);
  });
  b.addEventListener('pointerup', up);
  b.addEventListener('pointercancel', up);
  b.addEventListener('lostpointercapture', up);
  b.addEventListener('blur', up);
  b.addEventListener('keydown', (e) => {
    if ((e.key === ' ' || e.key === 'Enter') && !e.repeat) {
      e.preventDefault();
      keyActivated = true;
      held = true;
      host.beginGesture(p.index);
      apply(1);
    }
  });
  b.addEventListener('keyup', (e) => {
    if (e.key === ' ' || e.key === 'Enter') {
      up();
      setTimeout(() => { keyActivated = false; }, 0); // the click the browser fires after Space's keyup is not a second press
    }
  });
  apply(host.getParam(p.index));
  return {
    el: b,
    set(v) {
      b.classList.toggle('on', v >= 0.5);
      b.setAttribute('aria-pressed', v >= 0.5 ? 'true' : 'false');
      if (v < 0.5 && latched) { // a preset or program change released the button in the engine: drop the latch
        latched = false;
        b.classList.remove('latched');
      }
    },
  };
}

/** Sixteen step toggles over a 16-bit mask parameter (bit 0 = step 1). */
export function createPattern16(p, host, opts = {}) {
  const wrap = html('div', 'ctl pattern');
  wrap.append(html('div', 'ctl-label', opts.label ?? p.name));
  const row = html('div', 'steps');
  const cells = [];
  for (let i = 0; i < 16; i++) {
    const c = html('button', 'step');
    c.type = 'button';
    c.setAttribute('aria-label', `Step ${i + 1}`);
    c.addEventListener('click', () => {
      const mask = host.getParam(p.index) ^ (1 << i);
      host.beginGesture(p.index);
      host.setParam(p.index, mask);
      host.endGesture(p.index);
      draw(mask);
    });
    cells.push(c);
    row.append(c);
  }
  const draw = (mask) => cells.forEach((c, i) => {
    const on = (mask >> i) & 1;
    c.classList.toggle('on', !!on);
    c.setAttribute('aria-pressed', on ? 'true' : 'false');
  });
  wrap.append(row);
  draw(host.getParam(p.index));
  return { el: wrap, set: draw };
}

/** Picks the control for a parameter: knob for float/int, select for enum, switch for bool. */
export function createControl(p, host, item = {}) {
  const kind = item.kind ?? (p.type === 'enum' ? 'select' : p.type === 'bool' ? 'switch' : 'knob');
  const label = item.label;
  switch (kind) {
    case 'select': return createSelect(p, host, { label });
    case 'switch': return createSwitch(p, host, { label });
    case 'bigbutton': return createBigButton(p, host, { label });
    case 'pattern16': return createPattern16(p, host, { label });
    case 'dial': return createKnob(p, host, { size: 'dial', detent: true, label });
    case 'large': return createKnob(p, host, { size: 'large', label });
    default: return createKnob(p, host, { label });
  }
}
