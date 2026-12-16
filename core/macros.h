// Macro layer: turns the raw (smoothed) parameter values plus the mod wheel into the effective
// values every consumer reads (voices, tape machine, FX). Pure and deterministic: no state, no
// libm, 2^x via fastExp2. Rules are pinned in the project constraints ("Macro rules").
#pragma once
#include "generated/params.h"

namespace td {

struct EffectiveParams {
    float values[kNumParams];
    float extraWow = 0.0f;         // mod wheel -> wow: added to the effective wow by the tape (0..1)
    float vibratoDepth = 0.0f;     // mod wheel -> vibrato: semitones of LFO1 vibrato (0..0.5)
    float cutoffBoostOct = 0.0f;   // mod wheel -> cutoff: octaves added to the filter cutoff (0..3)
    float tremoloDepth = 0.0f;     // mod wheel -> tremolo: LFO1 amplitude depth (0..1)
};

// Smoothstep: 0 -> 0, 0.5 -> 0.5, 1 -> 1. `age` is clamped to 0..1.
float ageCurve(float age);

// raw has kNumParams plain values (age and dream included); modWheel is 0..1.
void computeEffective(const float* raw, float modWheel, EffectiveParams& out);

}  // namespace td
