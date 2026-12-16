// Echo: a stereo delay with three characters. Maximum time 2.5 s per channel (analog: 600 ms).
//  - tape: up to three heads at 1x, 1.5x and 2x of the time (fixed ratio), summed with equal weight;
//    the feedback path is saturated (tanh), high-passed at 80 Hz and darkened by a low-pass of
//    2..8 kHz (echo_tone); slow wow and flutter from the echo's own smooth random walks.
//  - analog: one head, low-pass 2.5..5 kHz, soft clipping and bandlimited grain noise (-80 dBFS).
//  - ping-pong: the mono input enters the left line, left feeds right, right feeds left; low-pass 6..16 kHz.
// echo_spread offsets the right time by up to +12 %. Every type glides time changes over 150 ms (a
// tape-style pitch bend); mix, feedback and tone go through smoothers. Feedback >= 1 may
// self-oscillate: the saturator contains it. Dry/wet is equal-power. Time can be tempo-synced.
// No latency.
#pragma once
#include <cstdint>

#include "dsp/delay.h"
#include "dsp/filters.h"
#include "dsp/rng.h"
#include "dsp/trajectory.h"
#include "dsp/smoother.h"

namespace td {

struct EchoParams {
    int type = 0;          // 0 tape, 1 analog, 2 ping-pong
    float timeMs = 375.0f; // free time, 10..2000 ms
    int sync = 0;          // echo_sync enum index (0 = off): uses the tempo given to process()
    int heads = 1;         // 1..3 (tape only)
    float feedback = 0.4f; // 0..1.1
    float tone = 0.5f;     // 0..1
    float spread = 0.2f;   // 0..1: right time up to +12 %
    float wow = 0.3f;      // 0..1
    float mix = 0.2f;      // 0..1 equal power
};

class Echo {
public:
    static constexpr float kMaxTimeMs = 2500.0f;
    static constexpr float kAnalogMaxTimeMs = 600.0f;
    static constexpr float kMaxSpread = 0.12f;

    void prepare(float sampleRate);   // allocates the delay lines (max tap: 2.5 s x 2 x 1.12)
    void reset();                     // clears audio state; the next process() snaps its smoothers
    void reseed(std::uint64_t seed, std::uint64_t gridCounter);   // re-keys the random state (grid position)
    void setParams(const EchoParams& p);   // on the control grid
    void process(float* l, float* r, int n, float bpm);

    // Diagnostic: the left base delay in milliseconds at the last sample (after the 150 ms glide).
    float timeNowMs() const { return timeNowMs_; }
    // Diagnostic: bytes of delay memory.
    long memoryBytes() const { return static_cast<long>(line_[0].capacity()) * 2 * static_cast<long>(sizeof(float)); }

private:
    float sr_ = 48000.0f;
    EchoParams p_{};
    DelayLine line_[2];
    OnePoleLP lp_[2], grainLp_[2];
    OnePoleHP hp_[2];
    LinearSmoother timeL_, timeR_, fb_, mix_;
    // The tape wander (wow and flutter walks) is a random trajectory; a re-key fades a new one in over 2 s.
    struct Wander {
        SmoothRandom wowWalk, flutterWalk;
        RandomStream rsWow{streams::kEchoWow}, rsFlutter{streams::kEchoFlutter};
        void key(std::uint64_t seed, std::uint64_t gridCounter, float sampleRate);
        float tick(float wowSamples, float flutterSamples) {
            return wowSamples * wowWalk.tick(rsWow) + flutterSamples * flutterWalk.tick(rsFlutter);
        }
    };
    Trajectories<Wander> wander_;
    RandomStream rsGrain_[2] = {RandomStream(streams::kEchoGrainL), RandomStream(streams::kEchoGrainR)};
    float tFb_ = -1.0f, tMix_ = -1.0f, tTimeL_ = -1.0f, tTimeR_ = -1.0f;
    float lastTone_ = -1.0f;
    int lastType_ = -1;
    bool primed_ = false;
    float timeNowMs_ = 375.0f;
    std::uint64_t seed_ = 0, counter_ = 0;
};

}  // namespace td
