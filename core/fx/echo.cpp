#include "fx/echo.h"

#include "dsp/math.h"
#include "fx/mix.h"
#include "voice/lfo.h"   // syncBeats

namespace td {

namespace {

constexpr float kGlideMs = 150.0f;         // time changes: a tape-style pitch bend
constexpr float kSmoothMs = 20.0f;         // mix and feedback
constexpr float kHeadRatio[3] = {1.0f, 1.5f, 2.0f};
constexpr float kGrainPeak = 1.0e-4f;      // -80 dBFS
constexpr float kWowDepthMs = 1.5f;        // slow wander at full echo_wow
constexpr float kFlutterDepthMs = 0.05f;
constexpr float kWowRateHz = 0.6f;
constexpr float kFlutterRateHz = 9.0f;
constexpr float kAnalogGrainLpHz = 6000.0f;
constexpr float kFeedbackHighpassHz = 80.0f;

void setIfChanged(LinearSmoother& s, float& last, float t) {
    if (t != last) { last = t; s.setTarget(t); }
}

// Low-pass corner of the feedback path by type and tone (0..1).
float toneCutoffHz(int type, float tone) {
    if (tone < 0.0f) tone = 0.0f;
    if (tone > 1.0f) tone = 1.0f;
    switch (type) {
        case 0: return 2000.0f * fastExp2(2.0f * tone);          // 2..8 kHz
        case 1: return 2500.0f * fastExp2(1.0f * tone);          // 2.5..5 kHz
        default: return 6000.0f * fastExp2(1.4150375f * tone);   // 6..16 kHz
    }
}

}  // namespace

void Echo::prepare(float sampleRate) {
    sr_ = sampleRate;
    // The longest tap: 2.5 s x 2 (third head) x 1.12 (spread), plus the interpolation margin.
    line_[0].prepare(static_cast<int>((kMaxTimeMs * 0.001f * 2.0f * (1.0f + kMaxSpread)) * sr_) + 16);
    line_[1].prepare(static_cast<int>((kMaxTimeMs * 0.001f * 2.0f * (1.0f + kMaxSpread)) * sr_) + 16);
    timeL_.setTime(kGlideMs, sr_);
    timeR_.setTime(kGlideMs, sr_);
    fb_.setTime(kSmoothMs, sr_);
    mix_.setTime(kSmoothMs, sr_);
    wander_.setFadeSamples(static_cast<long>(kRekeyFadeSeconds * sr_));
    reset();
}

void Echo::reset() {
    line_[0].clear();
    line_[1].clear();
    for (int c = 0; c < 2; ++c) { lp_[c].reset(); grainLp_[c].reset(); hp_[c].reset(); }
    primed_ = false;
    tFb_ = tMix_ = tTimeL_ = tTimeR_ = -1.0f;
    lastTone_ = -1.0f;
    lastType_ = -1;
    wander_.collapse();
    wander_.at(0).key(seed_, counter_, sr_);
    for (RandomStream& rs : rsGrain_) rs.reseed(seed_, counter_);
}

void Echo::Wander::key(std::uint64_t seed, std::uint64_t gridCounter, float sampleRate) {
    *this = Wander{};
    rsWow.reseed(seed, gridCounter);
    rsFlutter.reseed(seed, gridCounter);
    wowWalk.setRate(kWowRateHz, sampleRate);
    flutterWalk.setRate(kFlutterRateHz, sampleRate);
}

void Echo::reseed(std::uint64_t seed, std::uint64_t counter) {
    seed_ = seed;
    counter_ = counter;
    for (RandomStream& rs : rsGrain_) rs.reseed(seed, counter);
    if (!primed_) { wander_.collapse(); wander_.at(0).key(seed, counter, sr_); return; }   // nothing has run yet
    wander_.begin().key(seed, counter, sr_);
}

void Echo::setParams(const EchoParams& p) {
    p_ = p;
    if (p_.type < 0) p_.type = 0;
    if (p_.type > 2) p_.type = 2;
    if (p_.heads < 1) p_.heads = 1;
    if (p_.heads > 3) p_.heads = 3;
    if (p_.type != 0) p_.heads = 1;
    if (!primed_) {
        fb_.snap(p_.feedback);
        mix_.snap(p_.mix);
        tFb_ = p_.feedback;
        tMix_ = p_.mix;
    } else {
        setIfChanged(fb_, tFb_, p_.feedback);
        setIfChanged(mix_, tMix_, p_.mix);
    }
    if (p_.type != lastType_ || p_.tone != lastTone_) {
        lastType_ = p_.type;
        lastTone_ = p_.tone;
        const float hz = toneCutoffHz(p_.type, p_.tone);
        for (int c = 0; c < 2; ++c) {
            lp_[c].setCutoff(hz, sr_);
            hp_[c].setCutoff(kFeedbackHighpassHz, sr_);
            grainLp_[c].setCutoff(kAnalogGrainLpHz, sr_);
        }
    }
}

void Echo::process(float* l, float* r, int n, float bpm) {
    // The base time: free, or one sync division at the held tempo; clamped by type.
    float baseMs = p_.timeMs;
    if (p_.sync > 0) {
        const float b = bpm >= 20.0f ? bpm : 120.0f;
        baseMs = syncBeats(p_.sync) * 60000.0f / b;
    }
    const float maxMs = p_.type == 1 ? kAnalogMaxTimeMs : kMaxTimeMs;
    if (baseMs > maxMs) baseMs = maxMs;
    if (baseMs < 10.0f) baseMs = 10.0f;
    const float tl = baseMs * 0.001f * sr_;
    const float tr = tl * (1.0f + kMaxSpread * p_.spread);
    if (!primed_) {
        primed_ = true;
        timeL_.snap(tl);
        timeR_.snap(tr);
        tTimeL_ = tl;
        tTimeR_ = tr;
    } else {
        setIfChanged(timeL_, tTimeL_, tl);
        setIfChanged(timeR_, tTimeR_, tr);
    }

    const int heads = p_.heads;
    const float headWeight = 1.0f / static_cast<float>(heads);
    const float wowSamples = p_.wow * kWowDepthMs * 0.001f * sr_;
    const float flutterSamples = p_.wow * kFlutterDepthMs * 0.001f * sr_;
    for (int i = 0; i < n; ++i) {
        const float tL = timeL_.next(), tR = timeR_.next();
        timeNowMs_ = tL * 1000.0f / sr_;
        const float fb = fb_.next();
        float dry, wet;
        equalPowerGains(mix_.next(), dry, wet);
        float wander = wander_.at(0).tick(wowSamples, flutterSamples);
        for (int t = 1; t < wander_.count(); ++t) {
            const float wt = wander_.at(t).tick(wowSamples, flutterSamples);
            wander += wander_.ramp(t) * (wt - wander);
        }
        wander_.advance();

        // Read before write: a delay of d samples is read at d - 1.
        const float times[2] = {tL, tR};
        float tap[2];
        for (int c = 0; c < 2; ++c) {
            float s = 0.0f;
            for (int h = 0; h < heads; ++h) s += line_[c].readHermite(times[c] * kHeadRatio[h] + wander - 1.0f);
            tap[c] = s * headWeight;
        }

        float inL = l[i], inR = r[i];
        float feed[2];   // what each line receives from the feedback path
        for (int c = 0; c < 2; ++c) {
            // Ping-pong crosses the channels: the left line is fed by the right tap and the other way round.
            const float src = p_.type == 2 ? tap[1 - c] : tap[c];
            float f;
            if (p_.type == 1) {
                // Analog: soft clipping plus bandlimited grain.
                f = fastTanh(1.5f * fb * src) * (1.0f / 1.5f);
                f += grainLp_[c].process(rsGrain_[c].nextBipolar()) * kGrainPeak;
            } else {
                f = fastTanh(fb * src);
            }
            f = hp_[c].process(f);
            f = lp_[c].process(f);
            feed[c] = flushTiny(f);
        }
        float wL, wR;
        if (p_.type == 2) {
            const float mono = 0.5f * (inL + inR);   // the mono input enters the left line
            wL = mono + feed[0];
            wR = feed[1];
        } else {
            wL = inL + feed[0];
            wR = inR + feed[1];
        }
        line_[0].write(flushTiny(wL));
        line_[1].write(flushTiny(wR));
        l[i] = inL * dry + tap[0] * wet;
        r[i] = inR * dry + tap[1] * wet;
    }
}

}  // namespace td
