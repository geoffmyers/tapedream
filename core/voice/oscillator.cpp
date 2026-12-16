#include "voice/oscillator.h"

#include <cmath>

#include "dsp/math.h"

namespace td {

namespace {

// ---- Band-limited step residual -------------------------------------------------------------
//
// A Kaiser-windowed-sinc low-pass (cutoff 0.44 fs, +-12 samples, beta 6) integrated into a step
// response S(t); the table holds the residual r(t) = S(t) - H(t) for t >= 0 (r is odd, so the
// t < 0 half is -r(-t); the jump at t = 0 is kept exact by never interpolating across it).
// Adding D * r(t_sample - t_edge) for every edge of height D turns a naive saw/pulse into its
// band-limited version. A 2-point polyBLEP leaves the 7th harmonic of a 3.5 kHz saw only 25 dB
// below its own level once it folds back at 48 kHz; this kernel brings every alias below -60 dB.
// Built once, deterministically (no libm: only fastSin2Pi, sqrt and arithmetic).
constexpr int kBlepHalf = 12;     // samples each side of an edge
constexpr int kBlepRes = 64;      // table steps per sample
constexpr float kBlepCutoff = 0.44f;
constexpr float kBlepBeta = 6.0f;

double besselI0(double x) {
    double sum = 1.0, term = 1.0;
    const double q = x * x * 0.25;
    for (int k = 1; k < 40; ++k) {
        term *= q / (static_cast<double>(k) * static_cast<double>(k));
        sum += term;
    }
    return sum;
}

struct BlepTable {
    float post[kBlepHalf * kBlepRes + 1];

    BlepTable() {
        constexpr int n = 2 * kBlepHalf * kBlepRes + 1;
        static double h[n], step[n];   // build scratch (static: keeps the large arrays off the stack)
        const double i0Beta = besselI0(kBlepBeta);
        for (int i = 0; i < n; ++i) {
            const double t = static_cast<double>(i - kBlepHalf * kBlepRes) / kBlepRes;
            const double a = t / kBlepHalf;
            const double win = besselI0(kBlepBeta * std::sqrt(1.0 - a * a)) / i0Beta;
            const double x = 2.0 * static_cast<double>(kBlepCutoff) * t;   // sinc(x) = sin(pi x) / (pi x)
            const double sinc = i == kBlepHalf * kBlepRes
                                    ? 1.0
                                    : static_cast<double>(fastSin2Pi(static_cast<float>(0.5 * x))) / (pi * x);
            h[i] = 2.0 * kBlepCutoff * sinc * win;
        }
        for (int i = 0; i < n; ++i) h[i] = 0.5 * (h[i] + h[n - 1 - i]);   // exactly symmetric
        double acc = 0.0;
        for (int i = 0; i < n; ++i) {
            acc += h[i];
            step[i] = acc - 0.5 * h[i];
        }
        const double total = step[n - 1];
        for (int i = 0; i < n; ++i) step[i] /= total;
        for (int i = 0; i <= kBlepHalf * kBlepRes; ++i) {
            const double odd = 0.5 + 0.5 * (step[kBlepHalf * kBlepRes + i] - step[kBlepHalf * kBlepRes - i]);   // S(0) = 0.5
            post[i] = static_cast<float>(odd - 1.0);
        }
        post[kBlepHalf * kBlepRes] = 0.0f;
    }
};

const BlepTable& blepTable() {
    static const BlepTable table;
    return table;
}

// r(x) for x in samples relative to a +1 step (x >= 0 is after the edge).
float residual(float x) {
    const float a = x < 0.0f ? -x : x;
    if (a >= static_cast<float>(kBlepHalf)) return 0.0f;
    const float pos = a * static_cast<float>(kBlepRes);
    const int i = static_cast<int>(pos);
    const float fr = pos - static_cast<float>(i);
    const float* t = blepTable().post;
    const float v = t[i] * (1.0f - fr) + t[i + 1] * fr;
    return x < 0.0f ? -v : v;
}

// Sum of residuals of the edges at phase q + n (n integer) seen from a sample at phase 0, i.e.
// the correction for a unit step at `edge` evaluated at phase q = phase - edge.
float blepSum(float q, float inc) {
    if (inc <= 0.0f) return 0.0f;
    const float reach = static_cast<float>(kBlepHalf) * inc;
    float n = std::ceil(q - reach);
    const float hi = std::floor(q + reach);
    float sum = 0.0f;
    for (; n <= hi; n += 1.0f) sum += residual((q - n) / inc);
    return sum;
}

float wrap01(float x) { return x < 0.0f ? x + 1.0f : x; }

float naiveSaw(float p) { return 2.0f * p - 1.0f; }
float naivePulse(float p, float pw) { return p < pw ? 1.0f : -1.0f; }

// Saw edge: drop of 2 at phase 0. Pulse edges: +2 at phase 0, -2 at phase pw.
float bandLimitedSaw(float p, float inc) { return naiveSaw(p) - 2.0f * blepSum(p, inc); }
float bandLimitedPulse(float p, float inc, float pw) {
    return naivePulse(p, pw) + 2.0f * blepSum(p, inc) - 2.0f * blepSum(p - pw, inc);
}

constexpr float kTriLeakPerCycle = 0.02f;   // integrator leak, per cycle: removes DC without audible droop

}  // namespace

void Oscillator::prepare(float sampleRate) {
    invSr_ = 1.0f / sampleRate;
    blepTable();   // build the kernel table here, never inside the audio callback
}

void Oscillator::reset(float phase) {
    phase_ = phase;
    wrapFrac_ = 0.0f;
    syncPending_ = false;
    syncActive_ = false;
    tri_ = phase < 0.5f ? 4.0f * phase - 1.0f : 3.0f - 4.0f * phase;
}

float Oscillator::tick(float freqHz, float pw, OscWave w, bool* wrapped) {
    float inc = freqHz * invSr_;
    if (inc < 0.0f) inc = 0.0f;
    if (inc > 0.45f) inc = 0.45f;

    phase_ += inc;
    bool wrap = false;
    if (phase_ >= 1.0f) {
        phase_ -= 1.0f;
        wrap = true;
        wrapFrac_ = inc > 0.0f ? phase_ / inc : 0.0f;
    }

    // Sub-sample restart. `extra` completes the natural edge at phase 0 (which assumes the wave
    // was at its end-of-cycle value) to the real jump from the wave's value at the reset instant.
    float extra = 0.0f;
    if (syncPending_) {
        syncPending_ = false;
        const float d = syncFrac_;
        const float atReset = wrap01(phase_ - d * inc);   // phase at the reset instant
        float jump = 0.0f, natural = 0.0f;
        switch (w) {
            case OscWave::Saw: jump = -1.0f - naiveSaw(atReset); natural = -2.0f; break;
            case OscWave::Pulse: jump = 1.0f - naivePulse(atReset, pw); natural = 2.0f; break;
            case OscWave::Triangle: jump = 1.0f - naivePulse(atReset, 0.5f); natural = 2.0f; break;
            case OscWave::Sine: jump = 0.0f - fastSin2Pi(atReset); natural = 0.0f; break;
        }
        phase_ = d * inc;
        wrap = false;
        // The jump is a step like any other: its post-edge tail runs for kBlepHalf samples, so keep
        // (height, time since the reset) and add it on every following tick too. Only the post-edge
        // half exists: a live oscillator cannot look ahead at the master's wrap.
        syncAmp_ = jump - natural;
        syncX_ = d;
        syncActive_ = true;
    } else if (syncActive_) {
        syncX_ += 1.0f;
    }
    if (syncActive_) {
        if (syncX_ >= static_cast<float>(kBlepHalf)) syncActive_ = false;
        else extra = syncAmp_ * residual(syncX_);
    }
    if (wrapped) *wrapped = wrap;

    switch (w) {
        case OscWave::Saw: return bandLimitedSaw(phase_, inc) + extra;
        case OscWave::Pulse: return bandLimitedPulse(phase_, inc, pw) + extra;
        case OscWave::Sine: return fastSin2Pi(phase_) + extra;
        case OscWave::Triangle: {
            const float sq = bandLimitedPulse(phase_, inc, 0.5f) + extra;
            tri_ = tri_ * (1.0f - kTriLeakPerCycle * inc) + 4.0f * inc * sq;
            return tri_;
        }
    }
    return 0.0f;
}

void Osc1Section::prepare(float sampleRate) {
    saw_.prepare(sampleRate);
    pulse_.prepare(sampleRate);
    sub_.prepare(sampleRate);
}

void Osc1Section::reset() {
    saw_.reset(0.0f);
    pulse_.reset(0.0f);
    sub_.reset(0.0f);
}

float Osc1Section::tick(float freqHz, float pw, float sawLevel, float pulseLevel, float subLevel, bool* wrapped,
                        float* wrapFraction) {
    const float s = saw_.tick(freqHz, 0.5f, OscWave::Saw, wrapped);
    const float p = pulse_.tick(freqHz, pw, OscWave::Pulse, nullptr);
    const float b = sub_.tick(freqHz * 0.5f, 0.5f, OscWave::Pulse, nullptr);
    if (wrapFraction) *wrapFraction = saw_.wrapFraction();
    return s * sawLevel + p * pulseLevel + b * subLevel;
}

float Osc2Section::tick(float freqHz, OscWave w, bool syncNow, float syncFraction) {
    if (syncNow) osc_.syncReset(syncFraction);
    last_ = osc_.tick(freqHz, 0.5f, w, nullptr);
    return last_;
}

void NoiseSource::reseed(std::uint64_t seed, std::uint64_t counter) { rs_.reseed(seed, counter); }

void NoiseSource::clearState() { b0_ = b1_ = b2_ = b3_ = b4_ = b5_ = b6_ = 0.0f; }

float NoiseSource::tick(float color) {
    const float white = rs_.nextBipolar();
    // Paul Kellet's refined pink filter.
    b0_ = 0.99886f * b0_ + white * 0.0555179f;
    b1_ = 0.99332f * b1_ + white * 0.0750759f;
    b2_ = 0.96900f * b2_ + white * 0.1538520f;
    b3_ = 0.86650f * b3_ + white * 0.3104856f;
    b4_ = 0.55000f * b4_ + white * 0.5329522f;
    b5_ = -0.7616f * b5_ - white * 0.0168980f;
    const float pink = (b0_ + b1_ + b2_ + b3_ + b4_ + b5_ + b6_ + white * 0.5362f) * 0.11f;
    b6_ = white * 0.115926f;
    float* const st[6] = {&b0_, &b1_, &b2_, &b3_, &b4_, &b5_};
    for (float* s : st)
        if (*s < 1e-20f && *s > -1e-20f) *s = 0.0f;   // keep the feedback path out of denormals
    return white * (1.0f - color) + pink * color;
}

}  // namespace td
