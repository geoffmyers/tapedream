// Shared helpers for the effects: dry/wet laws and the denormal guard of feedback paths.
#pragma once
#include "dsp/math.h"

namespace td {

// Equal-power dry/wet gains: dry = cos(mix pi/2), wet = sin(mix pi/2). Exact at the ends (mix 0 is
// a bit-exact dry pass, mix 1 is wet only).
inline void equalPowerGains(float mix, float& dry, float& wet) {
    if (mix <= 0.0f) { dry = 1.0f; wet = 0.0f; return; }
    if (mix >= 1.0f) { dry = 0.0f; wet = 1.0f; return; }
    dry = fastCos2Pi(mix * 0.25f);
    wet = fastSin2Pi(mix * 0.25f);
}

// WASM has no flush-to-zero: state variables of feedback paths snap to 0 before they go denormal.
inline float flushTiny(float x) { return (x < 1e-20f && x > -1e-20f) ? 0.0f : x; }

}  // namespace td
