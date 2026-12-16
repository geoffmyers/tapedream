// Output stage: master gain (dB) plus a fixed +6 dB makeup, stereo width (mid/side) and a lookahead-free soft-knee limiter.
// The limiter is a linked static curve: below the knee (-3 dBFS) it is exactly transparent; above,
// the peak of the louder channel is bent smoothly (tanh) toward the ceiling (-0.3 dBFS), which it
// never reaches, and both channels share the resulting gain so the stereo image does not move.
#pragma once
#include <cmath>

#include "dsp/math.h"

namespace td {

class OutputStage {
public:
    void prepare(float sampleRate) {
        coef_ = 1.0f - fastExp2(-1.44269504f / (0.005f * sampleRate));   // 5 ms one-pole
        primed_ = false;
    }
    void reset() { primed_ = false; }
    // gainDb and width are held for the whole call (the engine passes grid-tick values).
    void process(float* l, float* r, int n, float gainDb, float width) {
        const float g = dbToGain(gainDb + kMakeupDb);
        if (!primed_) { gain_ = g; width_ = width; primed_ = true; }
        for (int i = 0; i < n; ++i) {
            gain_ += coef_ * (g - gain_);
            width_ += coef_ * (width - width_);
            float a = l[i], b = r[i];
            const float mid = 0.5f * (a + b), side = 0.5f * (a - b) * width_;
            a = (mid + side) * gain_;
            b = (mid - side) * gain_;
            const float m = std::fabs(a) > std::fabs(b) ? std::fabs(a) : std::fabs(b);
            if (m > kKnee) {
                const float y = kKnee + (kCeiling - kKnee) * fastTanh((m - kKnee) / (kCeiling - kKnee));
                const float k = y / m;
                a *= k;
                b *= k;
            }
            l[i] = a;
            r[i] = b;
        }
    }

private:
    static constexpr float kMakeupDb = 6.0f;         // fixed +6 dB makeup: the engine's raw level sits 6 dB low, so master_gain 0 dB is +6 dB net and -6 dB is unity
    static constexpr float kKnee = 0.70794578f;      // -3 dBFS
    static constexpr float kCeiling = 0.96605088f;   // -0.3 dBFS
    float coef_ = 0.004f, gain_ = 1.0f, width_ = 1.0f;
    bool primed_ = false;
};

}  // namespace td
