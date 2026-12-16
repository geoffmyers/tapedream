// Analog-style ADSR. The attack heads for a 1.3 target and is clipped at 1.0, so it is fast at
// the start and eases into the top like a charging capacitor. Decay and release are
// exponentials: `decay` is the time for the distance to the sustain level to shrink to 1 %,
// `release` the time to fall 40 dB from where it was. The envelope never jumps: a gate while it
// is still releasing attacks from the current level.
#pragma once
#include "dsp/math.h"

namespace td {

class Envelope {
public:
    static constexpr float kOvershoot = 1.3f;
    static constexpr float kIdleLevel = 3e-4f;   // release ends below this (-70 dB)

    void prepare(float sampleRate) {
        sr_ = sampleRate;
        lastA_ = lastD_ = lastR_ = -1.0f;   // force the coefficients to be recomputed
        setADSR(0.01f, 0.1f, 0.8f, 0.1f);
        reset();
    }
    void reset() { stage_ = Stage::Idle; env_ = 0.0f; }

    // Times in seconds (floored at 0.5 ms), sustain 0..1. Cheap when nothing changed.
    void setADSR(float a, float d, float s, float r) {
        sustain_ = s;
        if (a == lastA_ && d == lastD_ && r == lastR_) return;
        lastA_ = a; lastD_ = d; lastR_ = r;
        attackCoef_ = 1.0f - perSample(0.23076923f, a);   // 1 - 1/1.3: reaches 1.0 after `a`
        decayMul_ = perSample(0.01f, d);
        releaseMul_ = perSample(0.01f, r);
    }

    // The velocity is applied by the owner (it differs per destination); the argument keeps the
    // gate interface in one place.
    void gate(bool on, [[maybe_unused]] float velocity = 1.0f) {
        if (on) stage_ = Stage::Attack;
        else if (stage_ != Stage::Idle) stage_ = Stage::Release;
    }

    float next() {
        switch (stage_) {
            case Stage::Attack:
                env_ += (kOvershoot - env_) * attackCoef_;
                if (env_ >= 1.0f) { env_ = 1.0f; stage_ = Stage::Decay; }
                break;
            case Stage::Decay: {
                const float d = (env_ - sustain_) * decayMul_;
                env_ = (d < 1e-20f && d > -1e-20f) ? sustain_ : sustain_ + d;   // keeps following a moving sustain
                break;
            }
            case Stage::Release:
                env_ *= releaseMul_;
                if (env_ < kIdleLevel) { env_ = 0.0f; stage_ = Stage::Idle; }
                break;
            case Stage::Idle: break;
        }
        return env_;
    }

    bool idle() const { return stage_ == Stage::Idle; }
    float value() const { return env_; }

private:
    enum class Stage : unsigned char { Idle, Attack, Decay, Release };

    // The per-sample multiplier m with m^n = ratio over `seconds`.
    float perSample(float ratio, float seconds) const {
        float n = (seconds < 0.0005f ? 0.0005f : seconds) * sr_;
        if (n < 1.0f) n = 1.0f;
        return fastExp2(fastLog2(ratio) / n);
    }

    Stage stage_ = Stage::Idle;
    float sr_ = 48000.0f;
    float env_ = 0.0f, sustain_ = 0.8f;
    float attackCoef_ = 0.01f, decayMul_ = 0.999f, releaseMul_ = 0.999f;
    float lastA_ = -1.0f, lastD_ = -1.0f, lastR_ = -1.0f;
};

}  // namespace td
