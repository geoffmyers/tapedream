// Four-pole zero-delay-feedback (TPT) low-pass ladder with a tanh in every stage. Resonance 0..1
// feeds the output back to the input (self-oscillation takes hold at about 0.95, see kFeedbackMax); the input is scaled by
// 1 + resonance so the passband does not sag as the resonance rises. Drive 0..1 pushes the
// stages harder into the tanh (the saturator is normalised, so small signals keep unity gain).
#pragma once
#include <limits>

#include "dsp/math.h"

namespace td {

class Ladder {
public:
    // Feedback gain at resonance 1. A linear ladder oscillates at 4; the saturation lowers the
    // loop gain with level, so a little more lets the oscillation start and settle.
    static constexpr float kFeedbackMax = 4.2f;

    void prepare(float sampleRate) { sr_ = sampleRate; lastCutoff_ = std::numeric_limits<float>::quiet_NaN(); set(1000.0f, 0.0f, 0.0f); reset(); }
    void reset() { s1_ = s2_ = s3_ = s4_ = 0.0f; }

    // Safe to call every sample (it is the per-sample cutoff path).
    // The coefficients are a pure function of the three arguments, so a call with the same values as the last one (a held
    // note whose envelopes have settled) returns at once: the same bits, a fraction of the cost.
    void set(float cutoffHz, float resonance01, float drive01) {
        if (cutoffHz == lastCutoff_ && resonance01 == lastRes_ && drive01 == lastDrive_) return;
        lastCutoff_ = cutoffHz; lastRes_ = resonance01; lastDrive_ = drive01;
        const float maxHz = 0.45f * sr_;
        if (cutoffHz < 20.0f) cutoffHz = 20.0f;
        if (cutoffHz > maxHz) cutoffHz = maxHz;
        const float g = prewarpG(cutoffHz, sr_);
        G_ = g / (1.0f + g);
        k_ = kFeedbackMax * resonance01;
        inGain_ = 1.0f + resonance01;
        dg_ = 1.0f + 5.0f * drive01;
        idg_ = 1.0f / dg_;
        const float G2 = G_ * G_;
        G4_ = G2 * G2;
        G3_ = G2 * G_;
        G2_ = G2;
    }

    float process(float x) {
        const float h = 1.0f - G_;
        const float b1 = h * s1_, b2 = h * s2_, b3 = h * s3_, b4 = h * s4_;
        const float S = G3_ * b1 + G2_ * b2 + G_ * b3 + b4;           // what the four poles remember
        const float u = sat((x * inGain_ - k_ * S) / (1.0f + k_ * G4_));   // feedback solved without delay
        const float y1 = G_ * u + b1;
        const float y2 = G_ * sat(y1) + b2;
        const float y3 = G_ * sat(y2) + b3;
        const float y4 = G_ * sat(y3) + b4;
        s1_ = flush(2.0f * y1 - s1_);
        s2_ = flush(2.0f * y2 - s2_);
        s3_ = flush(2.0f * y3 - s3_);
        s4_ = flush(2.0f * y4 - s4_);
        return y4;
    }

private:
    float sat(float v) const { return fastTanh(v * dg_) * idg_; }
    static float flush(float v) { return (v < 1e-20f && v > -1e-20f) ? 0.0f : v; }

    float sr_ = 48000.0f;
    float lastCutoff_ = std::numeric_limits<float>::quiet_NaN(), lastRes_ = 0.0f, lastDrive_ = 0.0f;
    float G_ = 0.1f, G2_ = 0.01f, G3_ = 0.001f, G4_ = 0.0001f;
    float k_ = 0.0f, inGain_ = 1.0f, dg_ = 1.0f, idg_ = 1.0f;
    float s1_ = 0.0f, s2_ = 0.0f, s3_ = 0.0f, s4_ = 0.0f;
};

}  // namespace td
