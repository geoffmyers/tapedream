#include "fx/reverb.h"

#include <cmath>

#include "dsp/math.h"
#include "fx/mix.h"

namespace td {

namespace {

// Delay lengths at 48 kHz: primes, spread over 27 ms .. 100 ms.
constexpr int kBaseLens48k[AmbientReverb::kLines] = {1301, 1637, 1993, 2371, 2909, 3511, 4093, 4799};
// Input diffuser lengths at 48 kHz (primes).
constexpr int kApLens48k[AmbientReverb::kDiffusers] = {113, 197, 277, 379};
constexpr float kSizeMin = 0.5f, kSizeMax = 2.0f;           // size factor at reverb_size 0 and 1
constexpr float kModDepth48k = 12.0f;                       // line modulation excursion at full reverb_mod, samples at 48 kHz
constexpr float kModRateMinHz = 0.1f, kModRateMaxHz = 1.2f;
constexpr float kDampMinHz = 1500.0f, kDampMaxHz = 18000.0f;
constexpr float kMaxPredelayMs = 250.0f;
constexpr float kFreezeMs = 50.0f;
constexpr float kSmoothMs = 30.0f;
constexpr float kSizeGlideMs = 200.0f;                      // size and decay changes bend the tail slowly
constexpr float kShimmerMaxFraction = 0.7f;                 // of the feedback replaced by the shifted signal at full shimmer
constexpr float kInvSqrt8 = 0.35355339f;
constexpr float kDiffuserMaxG = 0.7f;
constexpr float kLog2Of10Times3 = 9.9657843f;               // 3 * log2(10)
constexpr float kLevelTrim = 6.0f;                          // output level so the wet sits near the dry at the defaults

// Signs for the input and shimmer injection vector (unit norm after kInvSqrt8) and the two output taps.
constexpr float kInject[AmbientReverb::kLines] = {1, -1, 1, 1, -1, 1, -1, -1};
constexpr float kTapL[AmbientReverb::kLines] = {1, 0, 0, -1, 1, 0, 0, -1};
constexpr float kTapR[AmbientReverb::kLines] = {0, 1, -1, 0, 0, 1, -1, 0};

void setIfChanged(LinearSmoother& s, float& last, float t) {
    if (t != last) { last = t; s.setTarget(t); }
}

// In-place Hadamard (fast Walsh-Hadamard) transform of 8 values, scaled to be orthonormal.
void hadamard8(float* x) {
    for (int len = 1; len < 8; len <<= 1)
        for (int i = 0; i < 8; i += len << 1)
            for (int j = i; j < i + len; ++j) {
                const float a = x[j], b = x[j + len];
                x[j] = a + b;
                x[j + len] = a - b;
            }
    for (int i = 0; i < 8; ++i) x[i] *= kInvSqrt8;
}

}  // namespace

// ---- pitch shifter: two overlapping grains reading the buffer at twice the write speed ----

void AmbientReverb::Shifter::prepare() { line.prepare(kShimmerBuffer); reset(); }
void AmbientReverb::Shifter::reset() { line.clear(); phase = 0.0f; }

float AmbientReverb::Shifter::process(float x) {
    line.write(flushTiny(x));
    // Grain length W = half the buffer; a grain's delay sweeps W..0 as its phase goes 0..1, which
    // reads the buffer one sample faster per sample: +12 semitones. The sin^2 windows of the two
    // grains (half a cycle apart) sum to 1.
    constexpr float kGrain = static_cast<float>(kShimmerBuffer / 2);
    float out = 0.0f;
    for (int g = 0; g < 2; ++g) {
        float ph = phase + 0.5f * static_cast<float>(g);
        if (ph >= 1.0f) ph -= 1.0f;
        const float c = fastCos2Pi(0.5f * ph);   // cos(pi ph)
        const float window = 1.0f - c * c;        // sin^2(pi ph)
        out += window * line.readHermite(kGrain * (1.0f - ph));
    }
    phase += 1.0f / kGrain;
    if (phase >= 1.0f) phase -= 1.0f;
    return out;
}

// ---- reverb ----

void AmbientReverb::prepare(float sampleRate) {
    sr_ = sampleRate;
    srScale_ = sr_ / 48000.0f;
    pre_.prepare(static_cast<int>(kMaxPredelayMs * 0.001f * sr_) + 8);
    for (int i = 0; i < kDiffusers; ++i) {
        apLen_[i] = static_cast<int>(static_cast<float>(kApLens48k[i]) * srScale_ + 0.5f);
        ap_[i].prepare(apLen_[i] + 4);
    }
    for (int i = 0; i < kLines; ++i) {
        baseLen_[i] = static_cast<float>(kBaseLens48k[i]) * srScale_;
        line_[i].prepare(static_cast<int>(baseLen_[i] * kSizeMax + kModDepth48k * srScale_) + 8);
        const float t = static_cast<float>(i) / static_cast<float>(kLines - 1);
        lfoInc_[i] = (kModRateMinHz + (kModRateMaxHz - kModRateMinHz) * t) / sr_;
    }
    shifter_.prepare();
    size_.setTime(kSizeGlideMs, sr_);
    decayK_.setTime(kSizeGlideMs, sr_);
    damping_.setTime(kSmoothMs, sr_);
    mod_.setTime(kSmoothMs, sr_);
    diffusion_.setTime(kSmoothMs, sr_);
    predelay_.setTime(kSizeGlideMs * 0.5f, sr_);
    shimmer_.setTime(kSmoothMs, sr_);
    freeze_.setTime(kFreezeMs, sr_);
    mix_.setTime(kSmoothMs, sr_);
    reset();
}

long AmbientReverb::memoryBytes() const {
    long samples = pre_.capacity() + shifter_.line.capacity();
    for (int i = 0; i < kDiffusers; ++i) samples += ap_[i].capacity();
    for (int i = 0; i < kLines; ++i) samples += line_[i].capacity();
    return samples * static_cast<long>(sizeof(float));
}

void AmbientReverb::reset() {
    pre_.clear();
    for (DelayLine& a : ap_) a.clear();
    for (int i = 0; i < kLines; ++i) {
        line_[i].clear();
        damp_[i].reset();
        lfoPhase_[i] = static_cast<float>(i) / static_cast<float>(kLines);
    }
    shifter_.reset();
    primed_ = false;
    lastCutoff_ = -1.0f;
    tSize_ = tDecayK_ = tDamping_ = tMod_ = tDiffusion_ = tPre_ = tShimmer_ = tFreeze_ = tMix_ = -1.0f;
}

void AmbientReverb::setParams(const ReverbParams& p) {
    p_ = p;
    float size = p.size < 0.0f ? 0.0f : (p.size > 1.0f ? 1.0f : p.size);
    size = kSizeMin + (kSizeMax - kSizeMin) * size;
    float decay = p.decay < 0.2f ? 0.2f : (p.decay > 60.0f ? 60.0f : p.decay);
    const float k = kLog2Of10Times3 / (sr_ * decay);   // loop gain of a line: 2^(-k len)
    const float damp = p.damping < 0.0f ? 0.0f : (p.damping > 1.0f ? 1.0f : p.damping);
    const float pre = (p.predelayMs < 0.0f ? 0.0f : (p.predelayMs > kMaxPredelayMs ? kMaxPredelayMs : p.predelayMs)) * 0.001f * sr_;
    const float frz = p.freeze ? 1.0f : 0.0f;
    if (!primed_) {
        primed_ = true;
        size_.snap(size); decayK_.snap(k); damping_.snap(damp); mod_.snap(p.mod); diffusion_.snap(p.diffusion);
        predelay_.snap(pre); shimmer_.snap(p.shimmer); freeze_.snap(frz); mix_.snap(p.mix);
        tSize_ = size; tDecayK_ = k; tDamping_ = damp; tMod_ = p.mod; tDiffusion_ = p.diffusion;
        tPre_ = pre; tShimmer_ = p.shimmer; tFreeze_ = frz; tMix_ = p.mix;
        updateGains();
        return;
    }
    setIfChanged(size_, tSize_, size);
    setIfChanged(decayK_, tDecayK_, k);
    setIfChanged(damping_, tDamping_, damp);
    setIfChanged(mod_, tMod_, p.mod);
    setIfChanged(diffusion_, tDiffusion_, p.diffusion);
    setIfChanged(predelay_, tPre_, pre);
    setIfChanged(shimmer_, tShimmer_, p.shimmer);
    setIfChanged(freeze_, tFreeze_, frz);
    setIfChanged(mix_, tMix_, p.mix);
}

// Per-line loop gain from the current size and decay, and the output level compensation.
void AmbientReverb::updateGains() {
    const float size = size_.current(), k = decayK_.current();
    float sumSq = 0.0f;
    for (int i = 0; i < kLines; ++i) {
        gain_[i] = fastExp2(-k * baseLen_[i] * size);
        sumSq += gain_[i] * gain_[i];
    }
    // The impulse response energy grows like 1 / (1 - g^2): normalise it so a long decay is not louder.
    const float meanSq = sumSq * (1.0f / static_cast<float>(kLines));
    norm_ = kLevelTrim * std::sqrt(1.0f - (meanSq > 0.9999f ? 0.9999f : meanSq));
}

void AmbientReverb::process(float* l, float* r, int n) {
    for (int i = 0; i < n; ++i) {
        const bool glide = size_.active() || decayK_.active();
        const float size = size_.next();
        decayK_.next();
        if (glide) updateGains();
        const float damping = damping_.next(), modAmt = mod_.next(), diffusion = diffusion_.next();
        const float preSamples = predelay_.next(), shimAmt = shimmer_.next(), frz = freeze_.next();
        float dry, wet;
        equalPowerGains(mix_.next(), dry, wet);
        const float inL = l[i], inR = r[i];

        // Input: pre-delay, then the four diffusers.
        pre_.write(flushTiny(0.5f * (inL + inR)));
        float x = pre_.readLinear(preSamples);
        const float apG = kDiffuserMaxG * diffusion;
        for (int a = 0; a < kDiffusers; ++a) {
            const float d = ap_[a].readLinear(static_cast<float>(apLen_[a] - 1));
            const float v = flushTiny(x - apG * d);
            ap_[a].write(v);
            x = d + apG * v;
        }
        x *= 1.0f - frz;   // frozen: the input is muted

        // Lines: modulated read, damping (bypassed while frozen), loop gain (-> 1.0 while frozen).
        const float cutoff = kDampMaxHz * fastExp2(damping * -3.5849625f);   // 18 kHz .. 1.5 kHz (log2(1.5/18) = -3.585)
        if (cutoff != lastCutoff_) {   // one coefficient for all lines, only when the damping moves
            lastCutoff_ = cutoff;
            for (int k = 0; k < kLines; ++k) damp_[k].setCutoff(cutoff, sr_);
        }
        float y[kLines];
        const float modDepth = modAmt * kModDepth48k * srScale_;
        for (int k = 0; k < kLines; ++k) {
            float ph = lfoPhase_[k] + lfoInc_[k];
            if (ph >= 1.0f) ph -= 1.0f;
            lfoPhase_[k] = ph;
            const float len = baseLen_[k] * size + modDepth * fastSin2Pi(ph);
            const float raw = line_[k].readHermite(len - 1.0f);
            const float lp = damp_[k].process(raw);
            const float damped = lp + frz * (raw - lp);
            y[k] = damped * (gain_[k] + (1.0f - gain_[k]) * frz);
        }

        // Output taps (before the feedback matrix), normalised for the decay time.
        float oL = 0.0f, oR = 0.0f;
        for (int k = 0; k < kLines; ++k) { oL += kTapL[k] * y[k]; oR += kTapR[k] * y[k]; }
        const float tapScale = 0.5f * norm_;
        oL *= tapScale;
        oR *= tapScale;

        // Feedback: Hadamard mix, then the shimmer fraction (fading out while frozen).
        float proj = 0.0f;
        for (int k = 0; k < kLines; ++k) proj += kInject[k] * kInvSqrt8 * y[k];
        const float shifted = shifter_.process(proj);
        hadamard8(y);
        const float a = kShimmerMaxFraction * shimAmt * (1.0f - frz);
        for (int k = 0; k < kLines; ++k) {
            const float fbk = (1.0f - a) * y[k] + a * kInject[k] * kInvSqrt8 * shifted;
            line_[k].write(flushTiny(fbk + kInject[k] * kInvSqrt8 * x));
        }

        l[i] = inL * dry + oL * wet;
        r[i] = inR * dry + oR * wet;
    }
}

}  // namespace td
