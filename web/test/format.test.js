import assert from 'node:assert/strict';
import { test } from 'node:test';
import { PARAMS, PARAM_INDEX } from '../src/generated/params.js';
import { formatValue } from '../src/format.js';

const P = (id) => PARAMS[PARAM_INDEX[id]];

test('formatValue: units, enums, bools', () => {
  assert.equal(formatValue(P('age'), 0.4), '40 %');
  assert.equal(formatValue(P('cutoff'), 2500), '2.5 kHz');
  assert.equal(formatValue(P('cutoff'), 800), '800 Hz');
  assert.equal(formatValue(P('aenv_attack'), 0.02), '20 ms');
  assert.equal(formatValue(P('aenv_release'), 1.2), '1.2 s');
  assert.equal(formatValue(P('master_gain'), -6), '-6 dB');
  assert.equal(formatValue(P('osc2_fine'), 7), '+7 cents');
  assert.equal(formatValue(P('osc2_coarse'), -12), '-12 st');
  assert.equal(formatValue(P('poly_mode'), 1), 'unison');
  assert.equal(formatValue(P('osc2_sync'), 1), 'on');
  assert.equal(formatValue(P('tracking'), 0.5), '+0.5');
  assert.equal(formatValue(P('variation'), 42), '42');
});
