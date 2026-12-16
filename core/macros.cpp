#include "macros.h"

#include "dsp/math.h"

namespace td {

namespace {
float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
constexpr int kWheelWow = 0, kWheelVibrato = 1, kWheelCutoff = 2, kWheelTremolo = 3, kWheelDream = 4;
}  // namespace

float ageCurve(float a) {
    a = clampf(a, 0.0f, 1.0f);
    return a * a * (3.0f - 2.0f * a);
}

void computeEffective(const float* raw, float modWheel, EffectiveParams& out) {
    const float wheel = clampf(modWheel, 0.0f, 1.0f);
    const int dest = static_cast<int>(raw[static_cast<int>(ParamId::modwheel_dest)] + 0.5f);

    const float curve = ageCurve(raw[static_cast<int>(ParamId::age)]);
    float dream = raw[static_cast<int>(ParamId::dream)];
    if (dest == kWheelDream) dream += wheel * (1.0f - dream);
    dream = clampf(dream, 0.0f, 1.0f);
    const float d = dream / 0.5f;
    const float decayMul = fastExp2((dream - 0.5f) * 3.0f);

    for (int i = 0; i < kNumParams; ++i) {
        const ParamInfo& info = kParamInfo[i];
        float v = raw[i];
        if (info.ageScaled) {
            if (static_cast<ParamId>(i) == ParamId::tape_generations) v = 1.0f + (v - 1.0f) * curve;
            else v *= curve;
        }
        switch (info.dream) {
            case DreamRole::Mix:
            case DreamRole::Scale: v = clampf(v * d, 0.0f, 1.0f); break;
            case DreamRole::Decay: v = clampf(v * decayMul, 0.2f, 60.0f); break;
            case DreamRole::Feedback: {
                const float f = v * (0.75f + 0.25f * d);
                v = f < 1.1f ? f : 1.1f;
                break;
            }
            case DreamRole::None: break;
        }
        out.values[i] = v;
    }

    out.extraWow = dest == kWheelWow ? wheel : 0.0f;
    out.vibratoDepth = dest == kWheelVibrato ? 0.5f * wheel : 0.0f;
    out.cutoffBoostOct = dest == kWheelCutoff ? 3.0f * wheel : 0.0f;
    out.tremoloDepth = dest == kWheelTremolo ? wheel : 0.0f;
}

}  // namespace td
