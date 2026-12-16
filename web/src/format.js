// Display strings for parameter values, with units.

const trim = (n, digits) => {
  const s = n.toFixed(digits);
  return digits > 0 ? s.replace(/\.?0+$/, '') : s;
};

/** @param {object} p a PARAMS entry  @param {number} v the plain value */
export function formatValue(p, v) {
  if (p.type === 'enum' && p.values) return p.values[Math.max(0, Math.min(p.values.length - 1, Math.round(v)))] ?? String(v);
  if (p.type === 'bool') return v >= 0.5 ? 'on' : 'off';
  switch (p.unit) {
    case '%': return `${Math.round(v * 100)} %`;
    case 'Hz': return v >= 1000 ? `${trim(v / 1000, v >= 10000 ? 1 : 2)} kHz` : `${trim(v, v >= 100 ? 0 : 1)} Hz`;
    case 's': return v < 1 ? `${Math.round(v * 1000)} ms` : `${trim(v, v >= 10 ? 1 : 2)} s`;
    case 'ms': return `${trim(v, v >= 100 ? 0 : 1)} ms`;
    case 'dB': return `${v > 0 ? '+' : ''}${trim(v, 1)} dB`;
    case 'cents': return `${v > 0 ? '+' : ''}${trim(v, 1)} cents`;
    case 'st': return `${v > 0 ? '+' : ''}${Math.round(v)} st`;
    case 'oct': return `${v > 0 ? '+' : ''}${Math.round(v)} oct`;
    case 'deg': return `${Math.round(v)}°`;
    default:
      if (p.type === 'float') {
        if (p.min < 0 && v > 0) return `+${trim(v, 2)}`;
        return trim(v, 2);
      }
      return String(Math.round(v));
  }
}
