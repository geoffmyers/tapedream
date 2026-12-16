#include "fx/chorus.h"

#include "dsp/math.h"

namespace td {

namespace {

constexpr float kCentreMs = 3.5f;
constexpr float kHissPeak = 3.1622777e-4f;   // -70 dBFS
constexpr float kFadeMs = 20.0f;             // mode and mix changes
constexpr float kModMs = 60.0f;              // rate and depth changes

struct ModeShape { float hz, depthMs; };
constexpr ModeShape kModes[4] = {{0.5f, 1.8f}, {0.5f, 1.8f}, {0.85f, 1.8f}, {9.6f, 0.25f}};

void setIfChanged(LinearSmoother& s, float& last, float t) {
    if (t != last) { last = t; s.setTarget(t); }
}

}  // namespace

void EnsembleChorus::prepare(float sampleRate) {
    sr_ = sampleRate;
    line_.prepare(static_cast<int>(0.012f * sr_) + 8);
    for (Biquad& b : lp_) b.setLowpass(9000.0f, sr_, 0.70710678f);
    active_.setTime(kFadeMs, sr_);
    mix_.setTime(kFadeMs, sr_);
    noise_.setTime(kFadeMs, sr_);
    rate_.setTime(kModMs, sr_);
    depth_.setTime(kModMs, sr_);
    reset();
}

void EnsembleChorus::reset() {
    line_.clear();
    for (Biquad& b : lp_) b.reset();
    phase_ = 0.0f;
    delayNowMs_ = kCentreMs;
    primed_ = false;
    tRate_ = tDepth_ = tActive_ = tMix_ = tNoise_ = -1.0f;
    reseed(seed_, counter_);
}

void EnsembleChorus::reseed(std::uint64_t seed, std::uint64_t counter) {
    seed_ = seed;
    counter_ = counter;
    for (RandomStream& rs : rs_) rs.reseed(seed, counter);
}

void EnsembleChorus::setParams(const ChorusParams& p) {
    const int m = p.mode < 0 ? 0 : (p.mode > 3 ? 3 : p.mode);
    const float act = m == 0 ? 0.0f : 1.0f;
    const ModeShape& shape = kModes[m];
    if (!primed_) {
        primed_ = true;
        active_.snap(act);
        mix_.snap(p.mix);
        noise_.snap(p.noise);
        rate_.snap(shape.hz);
        depth_.snap(shape.depthMs);
        tActive_ = act; tMix_ = p.mix; tNoise_ = p.noise; tRate_ = shape.hz; tDepth_ = shape.depthMs;
        return;
    }
    setIfChanged(active_, tActive_, act);
    setIfChanged(mix_, tMix_, p.mix);
    setIfChanged(noise_, tNoise_, p.noise);
    if (m != 0) {   // switching off keeps the last shape while the wet fades out
        setIfChanged(rate_, tRate_, shape.hz);
        setIfChanged(depth_, tDepth_, shape.depthMs);
    }
}

void EnsembleChorus::process(float* l, float* r, int n) {
    for (int i = 0; i < n; ++i) {
        const float dryL = l[i], dryR = r[i];
        line_.write(0.5f * (dryL + dryR));
        const float rate = rate_.next(), depth = depth_.next(), mixLin = mix_.next() * active_.next(), noise = noise_.next();
        phase_ += rate / sr_;
        if (phase_ >= 1.0f) phase_ -= 1.0f;
        const float tri = phase_ < 0.5f ? 4.0f * phase_ - 1.0f : 3.0f - 4.0f * phase_;
        const float dl = kCentreMs + depth * tri, dr = kCentreMs - depth * tri;
        delayNowMs_ = dl;
        const float hissL = rs_[0].nextBipolar(), hissR = rs_[1].nextBipolar();
        const float wetL = lp_[0].process(line_.readHermite(dl * 0.001f * sr_)) + hissL * kHissPeak * noise;
        const float wetR = lp_[1].process(line_.readHermite(dr * 0.001f * sr_)) + hissR * kHissPeak * noise;
        l[i] = dryL * (1.0f - mixLin) + wetL * mixLin;
        r[i] = dryR * (1.0f - mixLin) + wetR * mixLin;
    }
}

}  // namespace td
