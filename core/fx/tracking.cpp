#include "fx/tracking.h"

#include <cmath>

#include "dsp/math.h"

namespace td {

namespace {
constexpr float kEngageThreshold = 0.03f;
constexpr float kDisengageThreshold = 0.02f;
constexpr float kEngageSeconds = 0.150f;
constexpr float kHeadHz = 29.97f;
float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
}  // namespace

void TrackingErrors::prepare(float sampleRate) {
    sr_ = sampleRate;
    const int maxDelay = static_cast<int>(0.008f * sampleRate) + 4;   // 8 ms line
    for (int c = 0; c < 2; ++c) {
        line_[c].prepare(maxDelay);
        bp_[c].setBandpass(3464.0f, sampleRate, 0.866f);   // geometric centre of 2..6 kHz, Q = centre / 4 kHz
    }
    combLen_ = static_cast<int>(sampleRate / 60.0f + 0.5f);
    for (auto& v : comb_) v.assign(static_cast<size_t>(combLen_), 0.0f);
    baseDelay_ = 0.002f * sampleRate;
    // White uniform noise (rms 0.577) through the band-pass (about 4 kHz of the 24 kHz): scale to rms 1.
    buzzNorm_ = 4.24f * std::sqrt(sampleRate / 48000.0f);
    srDrift_.setRate(0.07f, sampleRate / 16.0f);
    srFlutRate_.setRate(0.5f, sampleRate / 16.0f);
    reset();
}

void TrackingErrors::reset() {
    for (int c = 0; c < 2; ++c) {
        line_[c].clear();
        bp_[c].reset();
        for (float& v : comb_[c]) v = 0.0f;
    }
    combPos_ = 0;
    engage_ = 0.0f;
    delayA_ = delayB_ = baseDelay_;
    fade_ = 1.0f;
    headPhase_ = 0.0f;
    eventLeft_ = 0;
    eventOffset_ = 0.0f;
    buzzLeft_ = 0;
    buzzTotal_ = 1;
    buzzAmp_ = 0.0f;
    bursts_ = 0;
    flutPhase_ = 0.0f;
    lockLeft_ = 0;
    lockGainTarget_[0] = lockGainTarget_[1] = 1.0f;
    lockGain_[0] = lockGain_[1] = 1.0f;
    lockMonoTarget_ = lockMono_ = 0.0f;
    lockTimer_.reset();
    srDrift_ = SmoothRandom{};
    srFlutRate_ = SmoothRandom{};
    srDrift_.setRate(0.07f, sr_ / 16.0f);
    srFlutRate_.setRate(0.5f, sr_ / 16.0f);
    reseed(seed_, counter_);
    m_ = 0.0f;
    engagedState_ = false;
    errorNow_ = 0.0f;
}

void TrackingErrors::reseed(std::uint64_t seed, std::uint64_t counter) {
    seed_ = seed;
    counter_ = counter;
    rsDrift_.reseed(seed, counter);
    rsEvent_.reseed(seed, counter);
    rsBuzz_.reseed(seed, counter);
    rsLockTimer_.reseed(seed, counter);
    rsLockDraw_.reseed(seed, counter);
    rsFlutRate_.reseed(seed, counter);
    lockTimer_.reset();
    // The head-switch cadence (which field is the next candidate) is part of the random timing.
    headPhase_ = counter == 0 ? 0.0f
                              : uniform01(hash64(alignedSeed(seed, streams::kTrackingEvent, counter), streams::kTrackingEvent, 0x68656164u));
    // The drift and flutter-rate walks only steer the engage decision and the level flutter's speed, never a
    // position, so they restart from the new keys. Events in flight (a head switch, a lock loss) finish.
    srDrift_.restart();
    srFlutRate_.restart();
}

void TrackingErrors::setParams(float tracking, float drift) {
    tracking_ = tracking;
    drift_ = drift;
    const float wander = srDrift_.tick(rsDrift_) * clampf(drift, 0.0f, 1.0f) * 0.6f;
    float m = tracking + wander;
    if (m < 0.0f) m = -m;
    m_ = clampf(m, 0.0f, 1.0f);
    if (m_ >= kEngageThreshold) engagedState_ = true;
    else if (m_ < kDisengageThreshold) engagedState_ = false;
    fluttRate_ = 20.0f + 5.0f * srFlutRate_.tick(rsFlutRate_);
}

void TrackingErrors::retarget(float d) {
    if (fade_ < 1.0f) { delayA_ = delayB_; }   // a retarget cannot arrive inside a fade in practice (events last >= 0.5 ms)
    delayB_ = d;
    fade_ = 0.0f;
}

void TrackingErrors::startEvent() {
    const float durMs = 0.5f + 2.5f * rsEvent_.nextUniform();
    const float off = rsEvent_.nextBipolar() * 0.0015f * m_ * sr_;
    eventLeft_ = static_cast<int>(durMs * 0.001f * sr_);
    if (eventLeft_ < 1) eventLeft_ = 1;
    eventOffset_ = off;
    retarget(baseDelay_ + off);
    buzzTotal_ = eventLeft_ + static_cast<int>(0.002f * sr_);
    buzzLeft_ = buzzTotal_;
    buzzAmp_ = dbToGain(-50.0f + 30.0f * m_) * buzzNorm_;
    ++bursts_;
}

void TrackingErrors::startLockLoss() {
    const float lenS = 0.1f + 0.5f * rsLockDraw_.nextUniform();
    const float depthDb = 6.0f + 24.0f * rsLockDraw_.nextUniform();
    const float kind = rsLockDraw_.nextUniform();
    lockLeft_ = static_cast<int>(lenS * sr_);
    lockGainTarget_[0] = lockGainTarget_[1] = 1.0f;
    lockMonoTarget_ = 0.0f;
    if (kind < 0.35f) lockGainTarget_[0] = dbToGain(-depthDb);
    else if (kind < 0.7f) lockGainTarget_[1] = dbToGain(-depthDb);
    else lockMonoTarget_ = 1.0f;
}

void TrackingErrors::process(float* l, float* r, int n) {
    float* io[2] = {l, r};
    const bool want = !bypass_ && engagedState_;
    const float engageStep = 1.0f / (kEngageSeconds * sr_);
    const float fadeStep = 1.0f / (0.0003f * sr_);
    const float onsetStep = 1.0f / (0.005f * sr_), recoverStep = 1.0f / (0.030f * sr_);
    const float lockRate = 0.3f * m_ / sr_;
    const float flutDepth = 0.4f * m_;
    const float flutInc = fluttRate_ / sr_;
    const float headInc = kHeadHz / sr_;
    const float buzzAttack = 0.0002f * sr_;

    for (int i = 0; i < n; ++i) {
        const float in[2] = {io[0][i], io[1][i]};
        line_[0].write(in[0]);
        line_[1].write(in[1]);
        if (want) { if (engage_ < 1.0f) { engage_ += engageStep; if (engage_ > 1.0f) engage_ = 1.0f; } }
        else if (engage_ > 0.0f) {
            engage_ -= engageStep;
            if (engage_ <= 0.0f) {
                engage_ = 0.0f;   // fully dry: forget the episode so the next one starts clean
                eventLeft_ = 0; buzzLeft_ = 0; lockLeft_ = 0;
                lockGainTarget_[0] = lockGainTarget_[1] = 1.0f; lockMonoTarget_ = 0.0f;
                lockGain_[0] = lockGain_[1] = 1.0f; lockMono_ = 0.0f;
                delayA_ = delayB_ = baseDelay_; fade_ = 1.0f;
            }
        }
        if (engage_ <= 0.0f) continue;   // pass-through: the sample is untouched

        // Head-switching: one candidate per field; the draw is always consumed.
        headPhase_ += headInc;
        if (headPhase_ >= 1.0f) {
            headPhase_ -= 1.0f;
            const float u = rsEvent_.nextUniform();
            if (want && eventLeft_ == 0 && u < m_ * m_) startEvent();
        }
        if (eventLeft_ > 0 && --eventLeft_ == 0) retarget(baseDelay_);
        if (lockTimer_.advance(want ? lockRate : 0.0f, rsLockTimer_) && lockLeft_ == 0 && want) startLockLoss();
        if (lockLeft_ > 0 && --lockLeft_ == 0) { lockGainTarget_[0] = lockGainTarget_[1] = 1.0f; lockMonoTarget_ = 0.0f; }

        // Slew the lock-loss state: fast onset, 30 ms recovery.
        for (int c = 0; c < 2; ++c) {
            const float t = lockGainTarget_[c];
            const float step = t < lockGain_[c] ? onsetStep : recoverStep;
            lockGain_[c] = lockGain_[c] < t ? (lockGain_[c] + step > t ? t : lockGain_[c] + step)
                                            : (lockGain_[c] - step < t ? t : lockGain_[c] - step);
        }
        {
            const float step = lockMonoTarget_ > lockMono_ ? onsetStep : recoverStep;
            lockMono_ = lockMono_ < lockMonoTarget_ ? (lockMono_ + step > lockMonoTarget_ ? lockMonoTarget_ : lockMono_ + step)
                                                    : (lockMono_ - step < lockMonoTarget_ ? lockMonoTarget_ : lockMono_ - step);
        }

        // Buzz envelope and the level flutter.
        float buzz = 0.0f;
        if (buzzLeft_ > 0) {
            const float pos = static_cast<float>(buzzTotal_ - buzzLeft_);
            const float att = pos < buzzAttack ? pos / buzzAttack : 1.0f;
            buzz = buzzAmp_ * att * (static_cast<float>(buzzLeft_) / static_cast<float>(buzzTotal_));
            --buzzLeft_;
        }
        flutPhase_ += flutInc;
        if (flutPhase_ >= 1.0f) flutPhase_ -= 1.0f;
        const float flut = 1.0f - flutDepth * (0.5f + 0.5f * fastSin2Pi(flutPhase_));
        if (fade_ < 1.0f) { fade_ += fadeStep; if (fade_ >= 1.0f) { fade_ = 1.0f; delayA_ = delayB_; } }

        float wet[2];
        for (int c = 0; c < 2; ++c) {
            float s = line_[c].readHermite(delayA_);
            if (fade_ < 1.0f) s += fade_ * (line_[c].readHermite(delayB_) - s);
            const float noise = buzz > 0.0f ? rsBuzz_.nextBipolar() * buzz : 0.0f;
            const float y = bp_[c].process(noise);
            float& slot = comb_[c][static_cast<size_t>(combPos_)];
            const float combined = y + 0.6f * slot;
            slot = y;
            wet[c] = s * flut + combined;
        }
        if (++combPos_ >= combLen_) combPos_ = 0;
        if (lockMono_ > 0.0f) {
            const float mid = 0.5f * (wet[0] + wet[1]);
            wet[0] += lockMono_ * (mid - wet[0]);
            wet[1] += lockMono_ * (mid - wet[1]);
        }
        for (int c = 0; c < 2; ++c) {
            const float w = wet[c] * lockGain_[c];
            io[c][i] = in[c] + engage_ * (w - in[c]);
        }
    }
    // The animation value: the mis-tracking while engaged, pushed to the top while a buzz burst sounds.
    float err = m_ * engage_;
    if (buzzLeft_ > 0) err += 0.5f * engage_;
    errorNow_ = err > 1.0f ? 1.0f : err;
}

}  // namespace td
