// Builds the panels from layout.json. A panel flagged "pending" is drawn dimmed and inert (none is today).
import layout from './layout.json' with { type: 'json' };
import { PARAMS, PARAM_INDEX } from './generated/params.js';
import { createControl, createKnob } from './controls.js';

/**
 * @param {HTMLElement} mount
 * @param {object} host
 * @returns {{ controls: Map<number, {set:(v:number)=>void}>, hero: HTMLElement, performance: HTMLElement }}
 */
export function renderPanels(mount, host) {
  const controls = new Map();
  const add = (item, extra = {}) => {
    const spec = typeof item === 'string' ? { id: item } : item;
    const p = PARAMS[PARAM_INDEX[spec.id]];
    if (!p) throw new Error(`layout.json names an unknown parameter '${spec.id}'`);
    const c = createControl(p, host, { ...spec, ...extra });
    controls.set(p.index, c);
    return c.el;
  };

  const hero = document.createElement('section');
  hero.className = 'hero-controls';
  hero.setAttribute('aria-label', 'Macros');
  const [age, dream] = layout.hero.macros.map((id) => {
    const p = PARAMS[PARAM_INDEX[id]];
    const c = createKnob(p, host, { size: 'large' });
    controls.set(p.index, c);
    c.el.classList.add(`macro-${id}`);
    return c.el;
  });
  hero.append(age, dream);

  const performance = panel(layout.performance, add);
  performance.classList.add('performance');

  for (const spec of layout.panels) mount.append(panel(spec, add));
  return { controls, hero, performance };
}

function panel(spec, add) {
  const sec = document.createElement('section');
  sec.className = 'panel';
  sec.dataset.panel = spec.id ?? 'performance';
  if (spec.wide) sec.classList.add('wide');
  const head = document.createElement('h2');
  head.textContent = spec.title;
  sec.append(head);
  const body = document.createElement('div');
  body.className = 'panel-body';
  for (const item of spec.items) body.append(add(item));
  sec.append(body);
  if (spec.pending) {
    sec.classList.add('pending');
    sec.setAttribute('inert', '');
  }
  return sec;
}

/** Every parameter id used by the layout, once each (for tests). */
export function layoutParamIds() {
  const ids = [...layout.hero.macros, layout.hero.variation, ...layout.performance.items.map((i) => i.id)];
  for (const p of layout.panels) for (const i of p.items) ids.push(typeof i === 'string' ? i : i.id);
  return ids;
}
