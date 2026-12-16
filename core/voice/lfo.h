// Low-frequency oscillator. One class serves both uses: a global LFO ticks once per 16-sample
// control step (samplesPerTick = 16, the engine interpolates its value per sample), a per-voice
// LFO ticks every sample inside its voice. Output is bipolar (-1..1), faded in by the delay.
// Shapes follow the lfoN_shape enum order. The random shapes draw from the stream given to
// seed(), so they are a pure function of (variation, stream, tick count).
#pragma once
#include <cmath>
#include <cstdint>

#include "dsp/math.h"
#include "dsp/rng.h"

namespace td {

enum class LfoShape : uint8_t { Triangle, Sine, Square, SawUp, SawDown, SampleHold, SmoothRandom };

// Length in beats (quarter notes) of each sync division, indexed by the lfoN_sync enum value
// (0 = off). The Pulse rate enum is the same list without "off": use syncBeats(rate + 1).
inline constexpr float kSyncBeats[17] = {0.0f,  16.0f,  8.0f,       4.0f,  2.0f,  3.0f,   4.0f / 3.0f, 1.0f, 1.5f,
                                         2.0f / 3.0f, 0.5f, 0.75f, 1.0f / 3.0f, 0.25f, 0.375f, 1.0f / 6.0f, 0.125f};

inline float syncBeats(int index) { return kSyncBeats[index < 0 ? 0 : (index > 16 ? 16 : index)]; }

// Rate in Hz of a sync division at `bpm` (index 0 = off returns 0).
inline float syncRateHz(int index, float bpm) {
    const float beats = syncBeats(index);
    return beats > 0.0f ? bpm * (1.0f / 60.0f) / beats : 0.0f;
}

class Lfo {
public:
    // samplesPerTick: how many samples one tick() advances (1 per voice, 16 for the global LFOs).
    void prepare(float sampleRate, int samplesPerTick = 1) {
        sr_ = sampleRate;
        spt_ = samplesPerTick;
        setRate(rateHz_);
        reset();
    }
    // Back to phase 0, no delay elapsed (full output); streams keep their position.
    void reset() {
        phase_ = 0.0f;
        fading_ = false;
        elapsed_ = 0;
        lastPhase_ = 0.0f;
        lastFade_ = 1.0f;
        lastRaw_ = 0.0f;
    }
    // Restarts the random streams (counter 0) and draws the first held value.
    // `grid` is the transport position in grid ticks the streams are keyed to (0 = start of song).
    void seed(std::uint64_t seed, std::uint32_t stream, std::uint64_t grid = 0) {
        rs_ = RandomStream(stream);
        rs_.reseed(seed, grid);
        smooth_ = SmoothRandom{};
        smooth_.setRate(rateHz_, sr_ / static_cast<float>(spt_));
        held_ = rs_.nextBipolar();
    }

    // Re-keys a running LFO (live Variation change, transport jump): the streams restart at `grid`, a
    // smooth-random walk carries on from its current output and a sample-and-hold takes a fresh
    // value at once (its output steps at its own rate anyway). Phase and delay fade are untouched.
    void reseedLive(std::uint64_t seed, std::uint64_t grid) {
        rs_.reseed(seed, grid);
        smooth_.rekey(rs_);
        held_ = rs_.nextBipolar();
    }

    void setShape(LfoShape s) { shape_ = s; }
    void setRate(float hz) {
        rateHz_ = hz;
        inc_ = hz * static_cast<float>(spt_) / sr_;
        smooth_.setRate(hz, sr_ / static_cast<float>(spt_));
    }
    void setDelay(float seconds) {
        delaySamples_ = seconds > 0.0f ? static_cast<int>(seconds * sr_ + 0.5f) : 0;
    }
    // New note: phase restarts at `startPhase` (0..1), the delay fade starts again and a
    // sample-and-hold LFO takes a fresh value.
    void retrigger(float startPhase = 0.0f) {
        phase_ = startPhase - wrap1(startPhase);
        elapsed_ = 0;
        fading_ = true;
        held_ = rs_.nextBipolar();
    }
    // Starts only the delay fade again (a free-running global LFO keeps its phase).
    void restartDelay() { elapsed_ = 0; fading_ = true; }

    // Value at the current phase (times the delay fade); then the phase advances one tick.
    float tick() {
        float fade = 1.0f;
        if (fading_) {
            if (elapsed_ < delaySamples_) fade = static_cast<float>(elapsed_) / static_cast<float>(delaySamples_);
            else fading_ = false;
        }
        lastFade_ = fade;
        lastPhase_ = phase_;
        float raw;
        switch (shape_) {
            case LfoShape::SampleHold: raw = held_; break;
            case LfoShape::SmoothRandom: raw = smooth_.tick(rs_); break;
            default: raw = periodic(shape_, phase_); break;
        }
        lastRaw_ = raw;
        phase_ += inc_;
        if (phase_ >= 1.0f) {
            phase_ -= wrap1(phase_);
            if (shape_ == LfoShape::SampleHold) held_ = rs_.nextBipolar();
        }
        if (fading_) elapsed_ += spt_;
        return raw * fade;
    }

    // The last tick's value as if its phase were shifted by `cycles` (the stereo offset). The
    // random shapes have no phase to shift and return the tick's value unchanged.
    float valueAt(float cycles) const {
        if (shape_ == LfoShape::SampleHold || shape_ == LfoShape::SmoothRandom) return lastRaw_ * lastFade_;
        return periodic(shape_, lastPhase_ + cycles) * lastFade_;
    }

    // One cycle of a periodic shape at phase p (any finite value; wraps).
    static float periodic(LfoShape s, float p) {
        p -= wrap1(p);
        switch (s) {
            case LfoShape::Triangle: return p < 0.25f ? 4.0f * p : (p < 0.75f ? 2.0f - 4.0f * p : 4.0f * p - 4.0f);
            case LfoShape::Sine: return fastSin2Pi(p);
            case LfoShape::Square: return p < 0.5f ? 1.0f : -1.0f;
            case LfoShape::SawUp: return 2.0f * p - 1.0f;
            case LfoShape::SawDown: return 1.0f - 2.0f * p;
            default: return 0.0f;
        }
    }

private:
    static float wrap1(float x) { return std::floor(x); }   // integer part (floor), subtracted to wrap a phase

    float sr_ = 48000.0f;
    int spt_ = 1;
    LfoShape shape_ = LfoShape::Triangle;
    float rateHz_ = 1.0f, inc_ = 0.0f;
    int delaySamples_ = 0, elapsed_ = 0;
    bool fading_ = false;       // the delay fade-in is running (set by a retrigger, ends when it completes)
    float phase_ = 0.0f;
    float lastPhase_ = 0.0f, lastFade_ = 1.0f, lastRaw_ = 0.0f;
    float held_ = 0.0f;
    RandomStream rs_;
    SmoothRandom smooth_;
};

}  // namespace td
