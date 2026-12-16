// Ensemble chorus: the input is summed to mono and read by two BBD-style modulated delays in
// antiphase (left and right), centre 3.5 ms. Mode I: triangle 0.5 Hz, +-1.8 ms. Mode II: 0.85 Hz,
// +-1.8 ms. I+II: 9.6 Hz, +-0.25 ms (shallow). The BBD colour is a 2-pole low-pass at 9 kHz plus hiss
// (chorus_noise, -70 dBFS peak at full). The dry signal is passed as it is; the wet pair is
// L/R in antiphase; `mix` is a linear crossfade. Mode "off" is a bit-exact dry pass once its 20 ms
// fade has settled. Mode and mix changes go through smoothers (no clicks).
#pragma once
#include <cstdint>

#include "dsp/delay.h"
#include "dsp/filters.h"
#include "dsp/rng.h"
#include "dsp/smoother.h"

namespace td {

struct ChorusParams {
    int mode = 0;          // 0 off, 1 I, 2 II, 3 I+II
    float mix = 0.5f;      // 0..1 linear crossfade
    float noise = 0.3f;    // 0..1, BBD hiss
};

class EnsembleChorus {
public:
    static constexpr float kHissPeakLin = 3.1622777e-4f;   // -70 dBFS
    void prepare(float sampleRate);   // allocates
    void reset();                     // clears audio state; the next setParams snaps its smoothers
    void reseed(std::uint64_t seed, std::uint64_t counter);
    void setParams(const ChorusParams& p);   // on the control grid
    void process(float* l, float* r, int n);

    // Diagnostic: the left wet delay in milliseconds at the last sample.
    float delayNowMs() const { return delayNowMs_; }
    // Peak amplitude of the BBD hiss the chorus puts into the chain right now (it never goes quiet by itself).
    float hissFloor() const { return kHissPeakLin * noise_.current() * mix_.current() * active_.current(); }

private:
    float sr_ = 48000.0f;
    DelayLine line_;
    Biquad lp_[2];
    LinearSmoother active_, mix_, rate_, depth_, noise_;
    float phase_ = 0.0f, delayNowMs_ = 3.5f;
    bool primed_ = false;
    float tRate_ = -1.0f, tDepth_ = -1.0f, tActive_ = -1.0f, tMix_ = -1.0f, tNoise_ = -1.0f;
    RandomStream rs_[2] = {RandomStream(streams::kChorusHissL), RandomStream(streams::kChorusHissR)};
    std::uint64_t seed_ = 0, counter_ = 0;
};

}  // namespace td
