// Tolerant preset loader, the JS twin of native/render/preset.cpp (td::parsePreset): unknown ids are
// ignored, missing ids take their default, values are clamped with the generated clampPlain, and
// enum parameters also accept their value label ("saw", "pulse", ...).
import { PARAMS, PARAM_INDEX, clampPlain } from './generated/params.js';

// A parameter's index by id, or undefined. PARAM_INDEX is a plain object, so a bare lookup would also find
// everything on Object.prototype ("constructor", "toString", "__proto__"): only its own keys are parameters.
function indexOf(id) {
  return Object.hasOwn(PARAM_INDEX, id) ? PARAM_INDEX[id] : undefined;
}

function defaults() {
  return PARAMS.map((p) => p.def);
}

/**
 * @param {string} text preset JSON
 * @returns {{values:number[], ignored:string[], warnings:string[], name:string, error:string}}
 *   `values` is always fully populated, indexed by parameter index (defaults where absent); a
 *   non-empty `error` means the text was unusable and `values` are the defaults.
 */
export function parsePreset(text) {
  const r = { values: defaults(), ignored: [], warnings: [], name: '', error: '' };
  let j;
  try {
    j = JSON.parse(text);
  } catch (e) {
    r.error = `preset: ${e.message}`;
    return r;
  }
  if (j === null || typeof j !== 'object' || Array.isArray(j)) {
    r.error = 'preset: top level is not an object';
    return r;
  }
  if (j.format !== 'tapedream-preset') r.warnings.push('format is not "tapedream-preset"');
  if (!Number.isInteger(j.version) || j.version !== 1) r.warnings.push('unknown preset version (loaded best-effort)');
  if (typeof j.name === 'string') r.name = j.name;
  if (j.params !== null && typeof j.params === 'object' && !Array.isArray(j.params)) {
    for (const [key, v] of Object.entries(j.params)) {
      const idx = indexOf(key);
      if (idx === undefined) {
        r.ignored.push(key);
        continue;
      }
      if (PARAMS[idx].momentary) continue; // momentary buttons (Tape Stop, Freeze) never load held
      const d = presetValueToNumber(PARAMS[idx], v);
      if (d === null) {
        r.ignored.push(key);
        continue;
      }
      r.values[idx] = clampPlain(idx, Math.fround(d));
    }
  } else {
    r.warnings.push('no "params" object: all defaults');
  }
  return r;
}

function presetValueToNumber(p, v) {
  if (typeof v === 'number') return v;
  if (typeof v === 'boolean') return v ? 1 : 0;
  if (typeof v === 'string' && p.type === 'enum' && p.values) {
    const i = p.values.indexOf(v);
    return i >= 0 ? i : null;
  }
  return null;
}

/**
 * Parses an `id=value` override (as for `tapedream-render --set`): a number, or an enum label.
 * @returns {{index:number, value:number}} (value is not clamped: the engine clamps)
 * @throws {Error} on an unknown id or an unusable value
 */
export function parseSetArg(arg) {
  const eq = arg.indexOf('=');
  if (eq < 0) throw new Error(`--set: expected id=value, got '${arg}'`);
  const id = arg.slice(0, eq);
  const v = arg.slice(eq + 1);
  const idx = indexOf(id);
  if (idx === undefined) throw new Error(`--set: unknown parameter '${id}'`);
  const p = PARAMS[idx];
  if (p.type === 'enum' && p.values) {
    const i = p.values.indexOf(v);
    if (i >= 0) return { index: idx, value: i };
  }
  const d = v.trim() === '' ? NaN : Number(v);
  if (Number.isNaN(d)) throw new Error(`--set: bad value '${v}' for '${id}'`);
  return { index: idx, value: d };
}

/**
 * Writes a preset file's text (the format of presets/*.json): every parameter by id except the momentary buttons, plain values.
 * Floats are rounded to 7 significant digits (they are 32-bit in the engine, so nothing is lost).
 * @param {string} name
 * @param {ArrayLike<number>} values indexed by parameter index
 * @param {{author?:string, tags?:string[]}} [meta]
 */
export function serializePreset(name, values, meta = {}) {
  const params = {};
  for (const p of PARAMS) {
    if (p.momentary) continue; // never saved: a held button must not travel in a preset
    const v = Number(values[p.index]);
    params[p.id] = Number.isFinite(v) ? Number.parseFloat(clampPlain(p.index, v).toPrecision(7)) : p.def;
  }
  return `${JSON.stringify({
    format: 'tapedream-preset',
    version: 1,
    name,
    author: meta.author ?? '',
    tags: meta.tags ?? [],
    params,
  }, null, 2)}\n`;
}

/**
 * The factory presets listed in presets/index.json (written at build time by tools/preset-index.mjs).
 * @param {typeof fetch} fetchFn
 * @param {string} [base] URL prefix of the presets folder
 * @returns {Promise<{file:string, name:string, group:string}[]>} empty when the index is unavailable
 */
export async function loadFactoryList(fetchFn = globalThis.fetch, base = 'presets/') {
  try {
    const res = await fetchFn(`${base}index.json`);
    if (!res.ok) return [];
    const j = await res.json();
    return Array.isArray(j.presets) ? j.presets : [];
  } catch {
    return [];
  }
}

/** Small key/value memory over localStorage; every access is wrapped, so it works (as a no-op) where storage is blocked. */
export function createPresetMemory(storage) {
  const store = () => {
    try {
      return storage ?? globalThis.localStorage ?? null;
    } catch {
      return null;
    }
  };
  return {
    get(key) {
      try {
        return store()?.getItem(`tapedream.${key}`) ?? null;
      } catch {
        return null;
      }
    },
    set(key, value) {
      try {
        store()?.setItem(`tapedream.${key}`, value);
      } catch {
        /* storage blocked: the choice is simply not remembered */
      }
    },
  };
}
