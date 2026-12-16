// VHS-style tracking errors, after the tape machine. Mis-tracking m = clamp(|tracking + drift
// wander|, 0, 1), where the wander is a 0.07 Hz smooth random scaled by the (Age-scaled) drift and
// 0.6. Below m = 0.03 (hysteresis: once engaged it stays until m < 0.02) nothing happens and the stage is a bit-exact pass-through with no latency.
// Above it the signal crossfades (150 ms) onto a path through a fixed 2 ms delay that carries:
//   - head-switching events at 29.97 Hz, each firing with probability m^2: a 0.5..3 ms time jump
//     (read position moved by up to +-1.5 ms x m, crossfaded over 0.3 ms, moved back when the event
//     ends) and a burst of bright buzz (2..6 kHz noise through a 60 Hz comb) at -50 + 30 m dBFS;
//   - level flutter, 15..25 Hz, depth 0.4 m;
//   - lock-loss episodes (Poisson 0.3 m per second, 100..600 ms): one channel drops by 6..30 dB or
//     the image collapses to mono; the recovery ramps over 30 ms.
// All randomness is drawn on named streams; the control values (m, flutter rate) change on the
// 16-sample grid only.
#pragma once
#include <cstdint>
#include <vector>

#include "dsp/delay.h"
#include "dsp/filters.h"
#include "dsp/poisson.h"
#include "dsp/rng.h"

namespace td {

class TrackingErrors {
public:
    void prepare(float sampleRate);
    void reset();                                              // clears audio and event state
    void reseed(std::uint64_t seed, std::uint64_t counter);
    // Grid tick. `tracking` -1..1, `drift` is the effective (Age-scaled) drift 0..1.
    void setParams(float tracking, float drift);
    void setBypassForTest(bool b) { bypass_ = b; }             // test only: the pure pass-through
    void process(float* l, float* r, int n);

    float errorNow() const { return errorNow_; }               // 0..1, for the deck animation
    float mistracking() const { return m_; }
    long burstCount() const { return bursts_; }                // buzz bursts started since reset

private:
    void startEvent();
    void startLockLoss();
    void retarget(float delaySamples);

    float sr_ = 48000.0f;
    bool bypass_ = false;
    bool engagedState_ = false;
    float m_ = 0.0f, tracking_ = 0.0f, drift_ = 0.0f;
    float fluttRate_ = 20.0f, errorNow_ = 0.0f;

    DelayLine line_[2];
    Biquad bp_[2];
    std::vector<float> comb_[2];
    int combLen_ = 1, combPos_ = 0;

    // Engagement (crossfade onto the delayed path).
    float engage_ = 0.0f;
    // Two-tap time jump.
    float baseDelay_ = 96.0f, delayA_ = 96.0f, delayB_ = 96.0f, fade_ = 1.0f;
    // Head-switch events.
    float headPhase_ = 0.0f;
    int eventLeft_ = 0;
    float eventOffset_ = 0.0f;
    int buzzLeft_ = 0, buzzTotal_ = 1;
    float buzzAmp_ = 0.0f;
    long bursts_ = 0;
    // Level flutter.
    float flutPhase_ = 0.0f;
    // Lock loss.
    int lockLeft_ = 0;
    float lockGainTarget_[2] = {1.0f, 1.0f}, lockMonoTarget_ = 0.0f;
    float lockGain_[2] = {1.0f, 1.0f}, lockMono_ = 0.0f;

    std::uint64_t seed_ = 0, counter_ = 0;
    RandomStream rsDrift_{streams::kTrackingDrift}, rsEvent_{streams::kTrackingEvent}, rsBuzz_{streams::kTrackingBuzz},
        rsLockTimer_{streams::kTrackingLockTimer}, rsLockDraw_{streams::kTrackingLockDraw},
        rsFlutRate_{streams::kTrackingFlutterRate};
    SmoothRandom srDrift_, srFlutRate_;
    PoissonTimer lockTimer_;
    float buzzNorm_ = 1.0f;
};

}  // namespace td
