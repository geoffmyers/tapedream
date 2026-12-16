// Anti-aliased oscillators, the two oscillator sections, the noise source.
//
// Saw and pulse use a band-limited step (BLEP) residual table, 24 taps (a 2-point polyBLEP
// cannot reach 50 dB at 3.5 kHz / 48 kHz); the triangle is a leaky integral of a BLEP square;
// the sine is fastSin2Pi. A tick advances the phase first and then evaluates, so the first
// sample after reset() is already non-zero. Hard sync is applied sub-sample (see syncReset).
#pragma once
#include <cstdint>

#include "dsp/rng.h"

namespace td {

// Order matches the osc2_wave enum values in params.yaml.
enum class OscWave : uint8_t { Saw, Pulse, Triangle, Sine };

class Oscillator {
public:
    void prepare(float sampleRate);
    void reset(float phase);   // phase in [0, 1)

    // Advances one sample and returns it. `wrapped` (optional) reports a phase wrap this sample;
    // wrapFraction() is then the time since the wrap, as a fraction of a sample (the master's
    // fractionalPos for syncReset()).
    float tick(float freqHz, float pw, OscWave w, bool* wrapped);

    // Hard sync: the master wrapped `fractionalPos` (0..1) of a sample before the end of the next
    // tick(). That tick restarts this oscillator at the wrap instant (phase = fractionalPos * inc)
    // and band-limits the discontinuity.
    void syncReset(float fractionalPos) { syncPending_ = true; syncFrac_ = fractionalPos; }

    float phase() const { return phase_; }
    float wrapFraction() const { return wrapFrac_; }

private:
    float invSr_ = 1.0f / 48000.0f;
    float phase_ = 0.0f;
    float tri_ = -1.0f;        // triangle integrator state
    float wrapFrac_ = 0.0f;
    float syncFrac_ = 0.0f;
    bool syncPending_ = false;
    bool syncActive_ = false;   // a sync step's post-edge tail is still being added
    float syncAmp_ = 0.0f;      // height of that step beyond the natural edge
    float syncX_ = 0.0f;        // samples since the reset instant
};

// Osc 1: saw + pulse + sub (one octave down square), all phase-locked. Saw is the master phase.
class Osc1Section {
public:
    void prepare(float sampleRate);
    void reset();
    // Returns saw*sawLevel + pulse*pulseLevel + sub*subLevel. `wrapped` / `wrapFraction` report
    // the master wrap for osc 2's hard sync. Oscillators advance even at level 0.
    float tick(float freqHz, float pw, float sawLevel, float pulseLevel, float subLevel, bool* wrapped,
               float* wrapFraction);

private:
    Oscillator saw_, pulse_, sub_;
};

// Osc 2: selectable wave, optionally hard-synced to osc 1. Its previous raw output drives the
// FM and ring cross-modulation (one-sample feedback, so the order of evaluation is fixed).
class Osc2Section {
public:
    void prepare(float sampleRate) { osc_.prepare(sampleRate); }
    void reset() { osc_.reset(0.0f); last_ = 0.0f; }
    // `syncNow`: osc 1 wrapped this sample, `syncFraction` as reported by Osc1Section.
    float tick(float freqHz, OscWave w, bool syncNow, float syncFraction);
    float last() const { return last_; }
    // Osc 1 phase-increment multiplier for FM amount `fm` (0..1): 1 + fm * 4 * osc2Out.
    float fmFactor(float fm) const { return 1.0f + fm * 4.0f * last_; }

private:
    Oscillator osc_;
    float last_ = 0.0f;
};

// White noise (RandomStream) crossfaded into pink (Paul Kellet's filter): color 0 = white, 1 = pink.
class NoiseSource {
public:
    explicit NoiseSource(std::uint32_t streamId = 0) : rs_(streamId) {}
    void reseed(std::uint64_t seed, std::uint64_t counter);
    void clearState();
    float tick(float color);

private:
    RandomStream rs_;
    float b0_ = 0, b1_ = 0, b2_ = 0, b3_ = 0, b4_ = 0, b5_ = 0, b6_ = 0;
};

}  // namespace td
