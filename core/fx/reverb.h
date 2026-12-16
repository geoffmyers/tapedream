// Ambient reverb: an 8-line feedback delay network (orthonormal Hadamard matrix) behind a pre-delay
// and four input allpass diffusers. Delay lengths are the prime set 1301..4799 (at 48 kHz, scaled by
// the sample rate) times a size factor of 0.5..2; each line is modulated (0.1..1.2 Hz, deterministic
// phase-offset LFOs, depth by reverb_mod) and damped by a one-pole low-pass of 1.5..18 kHz. The
// loop gain per line is 10^(-3 len / (decay sr)), so every line decays 60 dB in `decay` seconds.
// Shimmer: an 8192-sample dual-grain pitch shifter (+12 semitones) taken from the line outputs and
// mixed back into the feedback (a fraction of at most 0.7, so the loop stays below unity).
// Freeze: the input is muted, the feedback gain goes to 1.0, the damping is bypassed and the shimmer
// feed fades out, all over 50 ms in and out. Dry/wet is equal-power. No latency.
#pragma once
#include "dsp/delay.h"
#include "dsp/filters.h"
#include "dsp/smoother.h"

namespace td {

struct ReverbParams {
    float size = 0.6f;       // 0..1
    float decay = 4.0f;      // seconds, 0.2..60
    float damping = 0.5f;    // 0..1
    float mod = 0.5f;        // 0..1
    float diffusion = 0.7f;  // 0..1
    float predelayMs = 20.0f;// 0..250
    float shimmer = 0.0f;    // 0..1
    bool freeze = false;
    float mix = 0.3f;        // 0..1 equal power
};

class AmbientReverb {
public:
    static constexpr int kLines = 8;
    static constexpr int kDiffusers = 4;
    static constexpr int kShimmerBuffer = 8192;

    void prepare(float sampleRate);   // allocates
    void reset();                     // clears audio state; the next setParams snaps its smoothers
    void setParams(const ReverbParams& p);   // on the control grid
    void process(float* l, float* r, int n);

    long memoryBytes() const;

private:
    struct Shifter {
        DelayLine line;
        float phase = 0.0f;
        void prepare();
        void reset();
        float process(float x);
    };
    void updateGains();

    float sr_ = 48000.0f, srScale_ = 1.0f;
    ReverbParams p_{};
    DelayLine pre_, ap_[kDiffusers], line_[kLines];
    int apLen_[kDiffusers] = {};
    float baseLen_[kLines] = {};   // samples at the sample rate, size factor 1
    OnePoleLP damp_[kLines];
    LinearSmoother size_, decayK_, damping_, mod_, diffusion_, predelay_, shimmer_, freeze_, mix_;
    float tSize_ = -1.0f, tDecayK_ = -1.0f, tDamping_ = -1.0f, tMod_ = -1.0f, tDiffusion_ = -1.0f, tPre_ = -1.0f,
          tShimmer_ = -1.0f, tFreeze_ = -1.0f, tMix_ = -1.0f;
    float gain_[kLines] = {};      // per-line loop gain at the current size and decay
    float norm_ = 1.0f;            // output level compensation for the decay time
    float lfoPhase_[kLines] = {};
    float lfoInc_[kLines] = {};
    Shifter shifter_;
    float lastCutoff_ = -1.0f;     // damping corner the lines' coefficients were last set for
    bool primed_ = false;
};

}  // namespace td
