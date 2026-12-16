#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <vector>

#include "fx/chorus.h"
#include "fx/echo.h"
#include "fx/reverb.h"
#include "tapedream/engine.h"
#include "test_util.h"

#if defined(__SSE__)
#include <xmmintrin.h>
#endif

using namespace td;

namespace {

constexpr float kSr = 48000.0f;
constexpr double kPi = 3.14159265358979323846;

// Deterministic test noise (the tests may not use the engine's RNG streams for their own input).
struct TestNoise {
    std::uint32_t s = 12345u;
    float next() {
        s = s * 1664525u + 1013904223u;
        return static_cast<float>(s >> 8) * (1.0f / 8388608.0f) - 1.0f;
    }
};

double rmsOf(const std::vector<float>& x, size_t from, size_t to) {
    double a = 0.0;
    for (size_t i = from; i < to; ++i) a += static_cast<double>(x[i]) * static_cast<double>(x[i]);
    return std::sqrt(a / static_cast<double>(to - from));
}

// Amplitude of the component at `hz` over [from, to) (Goertzel).
double toneAmp(const std::vector<float>& x, double hz, size_t from, size_t to) {
    const double w = 2.0 * kPi * hz / static_cast<double>(kSr);
    const double c = 2.0 * std::cos(w);
    double s1 = 0.0, s2 = 0.0;
    for (size_t i = from; i < to; ++i) {
        const double s = static_cast<double>(x[i]) + c * s1 - s2;
        s2 = s1;
        s1 = s;
    }
    const double re = s1 - s2 * std::cos(w), im = s2 * std::sin(w);
    return 2.0 * std::sqrt(re * re + im * im) / static_cast<double>(to - from);
}

double dbOf(double x) { return 20.0 * std::log10(std::max(x, 1e-12)); }

// Runs a processor over l/r in blocks of `block` samples.
template <typename F>
void inBlocks(std::vector<float>& l, std::vector<float>& r, int block, F&& f) {
    for (size_t pos = 0; pos < l.size(); pos += static_cast<size_t>(block)) {
        const int n = static_cast<int>(std::min<size_t>(static_cast<size_t>(block), l.size() - pos));
        f(l.data() + pos, r.data() + pos, n);
    }
}

// ---------- chorus ----------

// Measures the modulation frequency and excursion of the left wet delay over `seconds`.
void measureChorusDelay(int mode, double seconds, double& hz, double& peakToPeakMs) {
    EnsembleChorus c;
    c.prepare(kSr);
    ChorusParams p;
    p.mode = mode;
    p.mix = 1.0f;
    p.noise = 0.0f;
    c.setParams(p);
    std::vector<float> l(16, 0.1f), r(16, 0.1f);
    std::vector<double> t;
    double prev = 0.0, lo = 1e9, hi = -1e9;
    const size_t blocks = static_cast<size_t>(seconds * kSr / 16.0);
    for (size_t b = 0; b < blocks; ++b) {
        std::fill(l.begin(), l.end(), 0.1f);
        std::fill(r.begin(), r.end(), 0.1f);
        c.process(l.data(), r.data(), 16);
        const double d = static_cast<double>(c.delayNowMs()) - 3.5;
        lo = std::min(lo, d);
        hi = std::max(hi, d);
        if (b > 0 && prev <= 0.0 && d > 0.0) t.push_back((static_cast<double>(b) - 1.0 + (-prev) / (d - prev)) * 16.0 / static_cast<double>(kSr));
        prev = d;
    }
    hz = t.size() >= 3 ? static_cast<double>(t.size() - 1) / (t.back() - t.front()) : 0.0;
    peakToPeakMs = hi - lo;
}

}  // namespace

TEST_CASE("chorus_mode_rates") {
    struct Case { int mode; double hz, depthMs; };
    for (const Case& k : {Case{1, 0.5, 1.8}, Case{2, 0.85, 1.8}, Case{3, 9.6, 0.25}}) {
        double hz = 0.0, pp = 0.0;
        measureChorusDelay(k.mode, 12.0, hz, pp);
        INFO("mode " << k.mode);
        CHECK(hz == doctest::Approx(k.hz).epsilon(0.02));
        CHECK(pp == doctest::Approx(2.0 * k.depthMs).epsilon(0.03));
    }
}

TEST_CASE("chorus_wet_is_antiphase_and_off_is_dry") {
    TestNoise n;
    std::vector<float> inL(4800), inR(4800);
    for (size_t i = 0; i < inL.size(); ++i) { inL[i] = 0.3f * n.next(); inR[i] = 0.3f * n.next(); }
    {   // off: bit-exact dry, whatever the mix
        EnsembleChorus c;
        c.prepare(kSr);
        c.setParams({0, 1.0f, 1.0f});
        auto l = inL, r = inR;
        inBlocks(l, r, 100, [&](float* a, float* b, int k) { c.process(a, b, k); });
        CHECK(std::memcmp(l.data(), inL.data(), l.size() * sizeof(float)) == 0);
        CHECK(std::memcmp(r.data(), inR.data(), r.size() * sizeof(float)) == 0);
    }
    {   // mix 0 with the chorus on: also bit-exact dry
        EnsembleChorus c;
        c.prepare(kSr);
        c.setParams({1, 0.0f, 1.0f});
        auto l = inL, r = inR;
        inBlocks(l, r, 100, [&](float* a, float* b, int k) { c.process(a, b, k); });
        CHECK(std::memcmp(l.data(), inL.data(), l.size() * sizeof(float)) == 0);
    }
    {   // on at full mix, mono 500 Hz in: the wet differs between L and R (antiphase delays) and from the dry
        EnsembleChorus c;
        c.prepare(kSr);
        c.setParams({1, 1.0f, 0.0f});
        std::vector<float> l(48000), r(48000);
        for (size_t i = 0; i < l.size(); ++i) l[i] = r[i] = 0.5f * static_cast<float>(std::sin(2.0 * kPi * 500.0 * static_cast<double>(i) / kSr));
        const auto dry = l;
        inBlocks(l, r, 64, [&](float* a, float* b, int k) { c.process(a, b, k); });
        double dLR = 0.0, dDry = 0.0;
        for (size_t i = 24000; i < 48000; ++i) { dLR += std::fabs(l[i] - r[i]); dDry += std::fabs(l[i] - dry[i]); }
        CHECK(dLR / 24000.0 > 0.02);
        CHECK(dDry / 24000.0 > 0.02);
    }
}

// ---------- echo ----------

namespace {

EchoParams cleanEcho() {
    EchoParams p;
    p.timeMs = 375.0f;
    p.feedback = 0.0f;
    p.spread = 0.0f;
    p.wow = 0.0f;
    p.mix = 1.0f;
    return p;
}

// Impulse of 1 at sample 0, `seconds` of output; returns the left channel.
std::vector<float> echoImpulse(const EchoParams& p, float bpm, double seconds, int block = 16) {
    Echo e;
    e.prepare(kSr);
    e.setParams(p);
    std::vector<float> l(static_cast<size_t>(seconds * kSr), 0.0f), r(l.size(), 0.0f);
    l[0] = r[0] = 1.0f;
    inBlocks(l, r, block, [&](float* a, float* b, int n) { e.process(a, b, n, bpm); });
    return l;
}

size_t firstPeak(const std::vector<float>& x, size_t from) {
    size_t best = from;
    for (size_t i = from; i < x.size(); ++i)
        if (std::fabs(x[i]) > std::fabs(x[best])) best = i;
    return best;
}

}  // namespace

TEST_CASE("echo_time_and_sync") {
    auto free = echoImpulse(cleanEcho(), 120.0f, 1.0);
    const size_t p0 = firstPeak(free, 100);
    CHECK(std::labs(static_cast<long>(p0) - 18000) <= 16);   // 375 ms
    CHECK(std::fabs(free[p0]) > 0.9f);

    EchoParams s = cleanEcho();
    s.sync = 7;   // 1/4
    auto synced = echoImpulse(s, 100.0f, 1.0, 512);
    const size_t p1 = firstPeak(synced, 100);
    CHECK(std::labs(static_cast<long>(p1) - 28800) <= 16);   // one beat at 100 BPM = 600 ms

    s.sync = 10;   // 1/8 at 120 BPM = 250 ms
    auto eighth = echoImpulse(s, 120.0f, 1.0);
    CHECK(std::labs(static_cast<long>(firstPeak(eighth, 100)) - 12000) <= 16);

    // The analog type clamps its time to 600 ms.
    EchoParams a = cleanEcho();
    a.type = 1;
    a.timeMs = 1500.0f;
    auto analog = echoImpulse(a, 120.0f, 2.0);
    CHECK(std::labs(static_cast<long>(firstPeak(analog, 100)) - 28800) <= 16);
}

TEST_CASE("echo_tape_three_heads") {
    EchoParams p = cleanEcho();
    p.timeMs = 200.0f;
    p.heads = 3;
    auto x = echoImpulse(p, 120.0f, 1.0);
    for (long centre : {9600L, 14400L, 19200L}) {
        float peak = 0.0f;
        for (long i = centre - 3; i <= centre + 3; ++i) peak = std::max(peak, std::fabs(x[static_cast<size_t>(i)]));
        INFO("head at " << centre);
        CHECK(peak > 0.25f);
        CHECK(peak < 0.45f);   // equal weight, 1/3 each
    }
    // Nothing else before 500 ms besides the three taps.
    float other = 0.0f;
    for (size_t i = 0; i < 24000; ++i) {
        bool near = false;
        for (long centre : {9600L, 14400L, 19200L}) near = near || std::labs(static_cast<long>(i) - centre) <= 3;
        if (!near) other = std::max(other, std::fabs(x[i]));
    }
    CHECK(other < 0.01f);

    p.heads = 1;
    auto one = echoImpulse(p, 120.0f, 1.0);
    CHECK(std::fabs(one[9600]) > 0.9f);
    CHECK(std::fabs(one[14400]) < 0.01f);
}

TEST_CASE("echo_feedback_self_osc_bounded") {
    for (int type = 0; type < 3; ++type) {
        Echo e;
        e.prepare(kSr);
        EchoParams p;
        p.type = type;
        p.timeMs = 120.0f;
        p.heads = 3;
        p.feedback = 1.1f;
        p.tone = 1.0f;
        p.mix = 1.0f;
        p.wow = 0.3f;
        e.setParams(p);
        TestNoise n;
        std::vector<float> l(static_cast<size_t>(30.0 * kSr)), r(l.size());
        for (size_t i = 0; i < 4800; ++i) l[i] = r[i] = 0.4f * n.next();   // a 100 ms burst, then silence
        inBlocks(l, r, 512, [&](float* a, float* b, int k) { e.process(a, b, k, 120.0f); });
        float peak = 0.0f;
        bool finite = true;
        for (size_t i = 0; i < l.size(); ++i) {
            finite = finite && std::isfinite(l[i]) && std::isfinite(r[i]);
            peak = std::max(peak, std::max(std::fabs(l[i]), std::fabs(r[i])));
        }
        INFO("echo type " << type);
        CHECK(finite);
        CHECK(peak < 2.0f);
        CHECK(peak > 0.01f);
        if (type == 0) CHECK(rmsOf(l, l.size() - 48000, l.size()) > 0.005);   // it really does self-oscillate
    }
}

TEST_CASE("echo_feedback_repeats_decay_and_darken") {
    EchoParams p = cleanEcho();
    p.feedback = 0.5f;
    p.tone = 0.0f;   // darkest
    p.timeMs = 100.0f;
    Echo e;
    e.prepare(kSr);
    e.setParams(p);
    TestNoise n;
    std::vector<float> l(48000), r(48000);
    for (size_t i = 0; i < 480; ++i) l[i] = r[i] = n.next();   // 10 ms of noise
    inBlocks(l, r, 64, [&](float* a, float* b, int k) { e.process(a, b, k, 120.0f); });
    // Repeats get quieter and (the darkening low-pass) duller: compare high-frequency share of repeat 1 and 3.
    auto hf = [&](size_t from) {
        double hi = 0.0, all = 0.0;
        for (size_t i = from + 1; i < from + 480; ++i) {
            const double d = static_cast<double>(l[i]) - static_cast<double>(l[i - 1]);
            hi += d * d;
            all += static_cast<double>(l[i]) * static_cast<double>(l[i]);
        }
        return hi / all;
    };
    const double r1 = rmsOf(l, 4800, 5280), r3 = rmsOf(l, 14400, 14880);
    CHECK(r3 < r1);
    CHECK(r3 > 0.0);
    CHECK(hf(14400) < hf(4800));
}

TEST_CASE("echo_ping_pong_alternates") {
    EchoParams p = cleanEcho();
    p.type = 2;
    p.feedback = 0.8f;
    p.timeMs = 100.0f;
    p.tone = 1.0f;
    Echo e;
    e.prepare(kSr);
    e.setParams(p);
    std::vector<float> l(48000, 0.0f), r(48000, 0.0f);
    l[0] = r[0] = 1.0f;
    inBlocks(l, r, 32, [&](float* a, float* b, int k) { e.process(a, b, k, 120.0f); });
    auto peakNear = [](const std::vector<float>& x, long c) {
        float m = 0.0f;
        for (long i = c - 8; i <= c + 8; ++i) m = std::max(m, std::fabs(x[static_cast<size_t>(i)]));
        return m;
    };
    CHECK(peakNear(l, 4800) > 0.3f);    // first on the left
    CHECK(peakNear(r, 4800) < 0.05f);
    CHECK(peakNear(r, 9600) > 0.1f);    // then the right
    CHECK(peakNear(l, 9600) < 0.05f);
    CHECK(peakNear(l, 14400) > 0.05f);  // and back
}

TEST_CASE("echo_time_change_glides") {
    Echo e;
    e.prepare(kSr);
    EchoParams p = cleanEcho();
    p.timeMs = 300.0f;
    e.setParams(p);
    std::vector<float> l(16, 0.0f), r(16, 0.0f);
    for (int i = 0; i < 100; ++i) e.process(l.data(), r.data(), 16, 120.0f);
    p.timeMs = 600.0f;
    e.setParams(p);
    e.process(l.data(), r.data(), 16, 120.0f);
    const float t1 = e.timeNowMs();
    CHECK(t1 > 300.0f);
    CHECK(t1 < 330.0f);   // it moves, it does not jump
    for (int i = 0; i < 400; ++i) e.process(l.data(), r.data(), 16, 120.0f);   // 133 ms later: still moving
    CHECK(e.timeNowMs() > 400.0f);
    CHECK(e.timeNowMs() < 600.0f);
    for (int i = 0; i < 400; ++i) e.process(l.data(), r.data(), 16, 120.0f);
    CHECK(e.timeNowMs() == doctest::Approx(600.0f));
}

TEST_CASE("echo_memory_fits_the_wasm_budget") {
    for (float sr : {44100.0f, 96000.0f}) {
        Echo e;
        e.prepare(sr);
        INFO("sample rate " << sr);
        CHECK(e.memoryBytes() < 12L * 1024 * 1024);
        // The longest tap (2.5 s x 2 heads x 1.12 spread) fits.
        CHECK(e.memoryBytes() / 2 / static_cast<long>(sizeof(float)) > static_cast<long>(5.6 * static_cast<double>(sr)));
    }
}

// ---------- reverb ----------

namespace {

ReverbParams cleanReverb() {
    ReverbParams p;
    p.size = 0.6f;
    p.decay = 4.0f;
    p.damping = 0.0f;
    p.mod = 0.0f;
    p.diffusion = 0.7f;
    p.predelayMs = 0.0f;
    p.shimmer = 0.0f;
    p.freeze = false;
    p.mix = 1.0f;
    return p;
}

// Energy-decay-curve T30 extrapolated to 60 dB, in seconds (Schroeder backward integration of L^2 + R^2).
double t30Extrapolated(const std::vector<float>& l, const std::vector<float>& r) {
    const size_t n = l.size();
    std::vector<double> edc(n);
    double acc = 0.0;
    for (size_t i = n; i-- > 0;) {
        acc += static_cast<double>(l[i]) * static_cast<double>(l[i]) + static_cast<double>(r[i]) * static_cast<double>(r[i]);
        edc[i] = acc;
    }
    const double total = edc[0];
    double t5 = -1.0, t35 = -1.0;
    for (size_t i = 0; i < n; ++i) {
        const double db = 10.0 * std::log10(edc[i] / total);
        if (t5 < 0.0 && db <= -5.0) t5 = static_cast<double>(i) / static_cast<double>(kSr);
        if (t35 < 0.0 && db <= -35.0) { t35 = static_cast<double>(i) / static_cast<double>(kSr); break; }
    }
    if (t5 < 0.0 || t35 < 0.0) return -1.0;
    return 2.0 * (t35 - t5);
}

std::vector<float> reverbImpulse(const ReverbParams& p, double seconds, std::vector<float>* right = nullptr) {
    AmbientReverb v;
    v.prepare(kSr);
    v.setParams(p);
    std::vector<float> l(static_cast<size_t>(seconds * kSr), 0.0f), r(l.size(), 0.0f);
    l[0] = r[0] = 1.0f;
    inBlocks(l, r, 512, [&](float* a, float* b, int n) { v.process(a, b, n); });
    if (right) *right = r;
    return l;
}

}  // namespace

TEST_CASE("reverb_rt60") {
    for (float decay : {1.0f, 4.0f}) {
        ReverbParams p = cleanReverb();
        p.decay = decay;
        std::vector<float> r;
        auto l = reverbImpulse(p, static_cast<double>(decay) * 3.5, &r);
        const double t = t30Extrapolated(l, r);
        INFO("decay " << decay << " measured " << t);
        CHECK(t > 0.85 * static_cast<double>(decay));
        CHECK(t < 1.15 * static_cast<double>(decay));
    }
    ReverbParams p = cleanReverb();
    p.decay = 60.0f;
    std::vector<float> r;
    auto l = reverbImpulse(p, 100.0, &r);
    const double t = t30Extrapolated(l, r);
    INFO("decay 60 measured " << t);
    CHECK(t >= 45.0);
    CHECK(std::isfinite(rmsOf(l, 0, l.size())));
}

TEST_CASE("reverb_freeze_holds") {
    AmbientReverb w;
    w.prepare(kSr);
    ReverbParams p = cleanReverb();
    p.damping = 0.5f;
    p.mod = 0.5f;
    p.shimmer = 0.5f;   // the shimmer feed must fade out while frozen
    w.setParams(p);
    const size_t chordEnd = 48000;
    const double hz[3] = {220.0, 277.18, 329.63};
    std::vector<float> a(static_cast<size_t>(14.0 * kSr), 0.0f), b(a.size(), 0.0f);
    // 1 s of chord, then the input is gone and freeze goes on (at a block boundary just after).
    for (size_t i = 0; i < chordEnd; ++i) {
        double s = 0.0;
        for (double f : hz) s += std::sin(2.0 * kPi * f * static_cast<double>(i) / kSr);
        a[i] = b[i] = static_cast<float>(0.15 * s);
    }
    const size_t freezeAt = 49152;   // a multiple of 512 after the chord
    for (size_t pos = 0; pos < a.size(); pos += 512) {
        if (pos == freezeAt) { p.freeze = true; w.setParams(p); }
        const int n = static_cast<int>(std::min<size_t>(512, a.size() - pos));
        if (pos >= chordEnd) {   // the input is silent from the end of the chord on
            std::fill(a.begin() + static_cast<long>(pos), a.begin() + static_cast<long>(pos) + n, 0.0f);
            std::fill(b.begin() + static_cast<long>(pos), b.begin() + static_cast<long>(pos) + n, 0.0f);
        }
        w.process(a.data() + pos, b.data() + pos, n);
    }
    const size_t t0 = freezeAt + 4800;   // 100 ms after the freeze
    const double early = rmsOf(a, t0, t0 + 24000);
    const double late = rmsOf(a, t0 + 480000, t0 + 480000 + 24000);   // 10 s later
    INFO("early " << dbOf(early) << " dB, late " << dbOf(late) << " dB");
    CHECK(early > 0.01);
    CHECK(std::fabs(dbOf(late) - dbOf(early)) < 1.0);

    // Release: the tail decays again.
    p.freeze = false;
    w.setParams(p);
    std::vector<float> c(static_cast<size_t>(12.0 * kSr), 0.0f), d(c.size(), 0.0f);
    inBlocks(c, d, 512, [&](float* x, float* y, int n) { w.process(x, y, n); });
    CHECK(rmsOf(c, c.size() - 24000, c.size()) < 0.2 * rmsOf(c, 0, 24000));
}

TEST_CASE("shimmer_adds_octave") {
    auto render = [](float shimmer) {
        AmbientReverb v;
        v.prepare(kSr);
        ReverbParams p = cleanReverb();
        p.mod = 0.5f;
        p.shimmer = shimmer;
        v.setParams(p);
        std::vector<float> l(static_cast<size_t>(4.0 * kSr), 0.0f), r(l.size(), 0.0f);
        for (size_t i = 0; i < 24000; ++i) l[i] = r[i] = 0.3f * static_cast<float>(std::sin(2.0 * kPi * 220.0 * static_cast<double>(i) / kSr));
        inBlocks(l, r, 256, [&](float* a, float* b, int n) { v.process(a, b, n); });
        return l;
    };
    auto sh = render(1.0f);
    auto dry = render(0.0f);
    const size_t from = 72000, to = 144000;   // the tail, 1.5 s to 3 s
    const double rel = dbOf(toneAmp(sh, 440.0, from, to)) - dbOf(toneAmp(sh, 220.0, from, to));
    const double relOff = dbOf(toneAmp(dry, 440.0, from, to)) - dbOf(toneAmp(dry, 220.0, from, to));
    INFO("440 vs 220 Hz with shimmer " << rel << " dB, without " << relOff << " dB");
    CHECK(rel >= -20.0);
    CHECK(relOff < -30.0);
    CHECK(rmsOf(sh, from, to) < 1.0);
}

TEST_CASE("mix_midpoint_is_minus_3_db_for_echo_and_reverb") {
    // Equal power: at mix 0.5 the dry and wet legs are each 1/sqrt(2).
    {
        EchoParams p = cleanEcho();
        p.mix = 0.5f;
        Echo e;
        e.prepare(kSr);
        e.setParams(p);
        std::vector<float> l(24000, 0.0f), r(l.size(), 0.0f);
        l[0] = r[0] = 1.0f;
        inBlocks(l, r, 64, [&](float* a, float* b, int n) { e.process(a, b, n, 120.0f); });
        CHECK(l[0] == doctest::Approx(0.70710678f).epsilon(0.001));          // dry leg
        CHECK(std::fabs(l[18000]) == doctest::Approx(0.70710678f).epsilon(0.001));   // wet leg (first echo)
    }
    {   // reverb: dry leg exact; wet leg = the mix-1 wet scaled by the same factor
        ReverbParams p = cleanReverb();
        p.mix = 0.5f;
        std::vector<float> half = reverbImpulse(p, 1.0);
        p.mix = 1.0f;
        std::vector<float> full = reverbImpulse(p, 1.0);
        CHECK(half[0] - 0.70710678f * full[0] == doctest::Approx(0.70710678f).epsilon(0.001));   // dry leg at sample 0
        double num = 0.0, den = 0.0;
        for (size_t i = 100; i < half.size(); ++i) { num += static_cast<double>(half[i]) * static_cast<double>(full[i]); den += static_cast<double>(full[i]) * static_cast<double>(full[i]); }
        CHECK(num / den == doctest::Approx(0.70710678).epsilon(0.001));
    }
}

TEST_CASE("reverb_mix_is_equal_power_and_dry_exact_at_zero") {
    ReverbParams p = cleanReverb();
    p.mix = 0.0f;
    AmbientReverb v;
    v.prepare(kSr);
    v.setParams(p);
    TestNoise n;
    std::vector<float> l(4800), r(4800);
    for (size_t i = 0; i < l.size(); ++i) { l[i] = n.next(); r[i] = n.next(); }
    const auto l0 = l, r0 = r;
    inBlocks(l, r, 77, [&](float* a, float* b, int k) { v.process(a, b, k); });
    CHECK(std::memcmp(l.data(), l0.data(), l.size() * sizeof(float)) == 0);
    CHECK(std::memcmp(r.data(), r0.data(), r.size() * sizeof(float)) == 0);
}

// ---------- denormals ----------

TEST_CASE("long_tail_never_touches_a_denormal") {
    tdtest::clearFlushToZero();   // earlier engine tests switch flush-to-zero on for this thread (x86 and arm64): undo it
    // Reverb and each echo type: noise for a second, then silence while the tail runs down through the denormal range.
    // The CPU's sticky exception flags say exactly whether a denormal operand or an underflow ever happened (a timing
    // comparison is noisy on a loaded host and the denormal window is short). Short decay and repeat times make the
    // tails cross the range within seconds. With the guards in core/ knocked out the flags are set (checked by hand).
    struct Unit {
        const char* name;
        std::function<void(float*, float*, int)> process;
    };
    AmbientReverb rv;
    rv.prepare(kSr);
    ReverbParams rp;
    rp.decay = 0.2f;
    rp.mix = 1.0f;
    rp.shimmer = 0.5f;
    rv.setParams(rp);
    std::vector<Unit> units = {{"reverb", [&](float* a, float* b, int n) { rv.process(a, b, n); }}};
    std::vector<std::unique_ptr<Echo>> echoes;
    for (int type = 0; type < 3; ++type) {
        auto ec = std::make_unique<Echo>();
        ec->prepare(kSr);
        EchoParams ep;
        ep.type = type;
        ep.feedback = 0.9f;
        ep.mix = 1.0f;
        ep.timeMs = 10.0f;
        ec->setParams(ep);
        Echo* raw = ec.get();
        echoes.push_back(std::move(ec));
        units.push_back({type == 0 ? "echo type 0" : (type == 1 ? "echo type 1" : "echo type 2"), [raw](float* a, float* b, int n) { raw->process(a, b, n, 120.0f); }});
    }
    for (Unit& u : units) {
        TestNoise noise;
        std::vector<float> l(512), r(512);
        for (int b = 0; b < 93; ++b) {
            for (size_t i = 0; i < 512; ++i) l[i] = r[i] = 0.5f * noise.next();
            u.process(l.data(), r.data(), 512);
        }
        tdtest::clearDenormalFlags();
        long subnormals = 0;
        for (int b = 0; b < 93 * 15; ++b) {   // 15 s of silence
            std::fill(l.begin(), l.end(), 0.0f);
            std::fill(r.begin(), r.end(), 0.0f);
            u.process(l.data(), r.data(), 512);
            for (size_t i = 0; i < 512; ++i)
                if (std::fpclassify(l[i]) == FP_SUBNORMAL || std::fpclassify(r[i]) == FP_SUBNORMAL) ++subnormals;
        }
        INFO(u.name);
        CHECK(subnormals == 0);
        CHECK(!tdtest::denormalFlagsSet());
    }
}

// ---------- engine chain ----------

namespace {

struct P { ParamId id; float v; };

std::unique_ptr<Engine> fxEngine(std::initializer_list<P> ps, double sr = 48000.0, int maxBlock = 4096) {
    auto e = std::make_unique<Engine>();
    e->prepare(sr, maxBlock);
    e->setParam(ParamId::age, 0.0f);
    e->setParam(ParamId::master_gain, 0.0f);   // 0 dB setting = +6 dB net (fixed makeup)
    for (const P& p : ps) e->setParam(p.id, p.v);
    e->reset();
    return e;
}

Event note(int n, int vel) { return Event{0, EventType::NoteOn, 0, static_cast<uint8_t>(n), static_cast<uint8_t>(vel), 0.0f}; }

}  // namespace

TEST_CASE("engine_fx_chain_is_audible_and_defaults_are_on") {
    // Reverb only, a short note: the tail rings long after the note's release.
    auto wet = fxEngine({{ParamId::chorus_mode, 0.0f}, {ParamId::echo_mix, 0.0f}, {ParamId::reverb_mix, 1.0f}, {ParamId::reverb_decay, 4.0f},
                         {ParamId::aenv_release, 0.05f}, {ParamId::aenv_sustain, 1.0f}});
    auto dry = fxEngine({{ParamId::chorus_mode, 0.0f}, {ParamId::echo_mix, 0.0f}, {ParamId::reverb_mix, 0.0f},
                         {ParamId::aenv_release, 0.05f}, {ParamId::aenv_sustain, 1.0f}});
    std::vector<float> wl(static_cast<size_t>(6.0 * kSr)), wr(wl.size()), dl(wl.size()), dr(wl.size());
    // 0.3 s note: note-on, then note-off through a second block.
    for (Engine* e : {wet.get(), dry.get()}) {
        std::vector<float>& l = (e == wet.get()) ? wl : dl;
        std::vector<float>& r = (e == wet.get()) ? wr : dr;
        const Event on = note(60, 100);
        const Event off{0, EventType::NoteOff, 0, 60, 0, 0.0f};
        for (size_t pos = 0; pos < l.size(); pos += 512) {
            const int n = static_cast<int>(std::min<size_t>(512, l.size() - pos));
            if (pos == 0) e->process(l.data(), r.data(), n, &on, 1);
            else if (pos == 14336) e->process(l.data() + pos, r.data() + pos, n, &off, 1);
            else e->process(l.data() + pos, r.data() + pos, n, nullptr, 0);
        }
    }
    CHECK(rmsOf(dl, 96000, 144000) < 1e-4);                 // no tail without the reverb
    CHECK(rmsOf(wl, 96000, 144000) > 0.001);                // a tail with it, 1.5 s after the note ended

    // The defaults ship a working chain: chorus I, echo mix 0.2, reverb mix 0.3.
    CHECK(kParamInfo[static_cast<int>(ParamId::chorus_mode)].def == 1.0f);
    CHECK(kParamInfo[static_cast<int>(ParamId::echo_mix)].def == doctest::Approx(0.2f));
    CHECK(kParamInfo[static_cast<int>(ParamId::reverb_mix)].def == doctest::Approx(0.3f));
}

TEST_CASE("engine_cc81_freezes_the_reverb") {
    auto e = fxEngine({{ParamId::chorus_mode, 0.0f}, {ParamId::echo_mix, 0.0f}, {ParamId::reverb_mix, 1.0f}, {ParamId::reverb_decay, 1.0f},
                       {ParamId::reverb_damping, 0.0f}, {ParamId::aenv_release, 0.05f}, {ParamId::reverb_shimmer, 0.0f}});
    std::vector<float> l(512), r(512);
    const Event on = note(60, 100);
    e->process(l.data(), r.data(), 512, &on, 1);
    for (int b = 0; b < 40; ++b) e->process(l.data(), r.data(), 512, nullptr, 0);   // 0.43 s of held note
    const Event freeze{0, EventType::ControlChange, 0, 81, 127, 0.0f};
    const Event off{16, EventType::NoteOff, 0, 60, 0, 0.0f};
    e->process(l.data(), r.data(), 512, &freeze, 1);
    e->process(l.data(), r.data(), 512, &off, 1);
    for (int b = 0; b < 20; ++b) e->process(l.data(), r.data(), 512, nullptr, 0);   // note gone, frozen
    double early = 0.0;
    for (int b = 0; b < 10; ++b) { e->process(l.data(), r.data(), 512, nullptr, 0); for (float x : l) early += static_cast<double>(x) * static_cast<double>(x); }
    for (int b = 0; b < 1500; ++b) e->process(l.data(), r.data(), 512, nullptr, 0);   // 16 s
    double late = 0.0;
    for (int b = 0; b < 10; ++b) { e->process(l.data(), r.data(), 512, nullptr, 0); for (float x : l) late += static_cast<double>(x) * static_cast<double>(x); }
    CHECK(early > 1e-3);
    CHECK(std::fabs(10.0 * std::log10(late / early)) < 1.5);
}

TEST_CASE("fx_block_size_independence") {
    // Every effect on, every echo type, tempo sync, shimmer, freeze toggled by CC81, parameter moves mid-run.
    for (int type = 0; type < 3; ++type) {
        const std::initializer_list<P> base = {{ParamId::age, 0.6f},          {ParamId::chorus_mode, 3.0f},      {ParamId::chorus_mix, 0.8f},
                                               {ParamId::chorus_noise, 1.0f}, {ParamId::echo_type, static_cast<float>(type)}, {ParamId::echo_heads, 3.0f},
                                               {ParamId::echo_feedback, 0.7f}, {ParamId::echo_wow, 1.0f},        {ParamId::echo_mix, 0.5f},
                                               {ParamId::echo_spread, 1.0f},  {ParamId::echo_sync, 7.0f},        {ParamId::reverb_mix, 0.6f},
                                               {ParamId::reverb_shimmer, 0.6f}, {ParamId::reverb_mod, 1.0f},     {ParamId::reverb_predelay, 90.0f},
                                               {ParamId::dream, 0.7f}};
        const std::vector<Event> events = {note(48, 100), note(60, 90)};
        // Moves at absolute sample times need blocks that end on them; use a driver that splits.
        auto drive = [&](int block) {
            auto e = fxEngine(base, 48000.0, 4096);
            std::vector<float> l(static_cast<size_t>(3.0 * kSr)), r(l.size());
            struct Move { size_t at; int kind; };
            const Move moves[] = {{20000, 0}, {50000, 1}, {80000, 2}, {110000, 3}};
            size_t nextMove = 0, pos = 0;
            while (pos < l.size()) {
                size_t end = std::min(l.size(), pos + static_cast<size_t>(block));
                if (nextMove < 4 && moves[nextMove].at < end) end = std::max(pos + 1, moves[nextMove].at);
                if (nextMove < 4 && moves[nextMove].at == pos) {
                    switch (moves[nextMove].kind) {
                        case 0: e->setParam(ParamId::echo_time, 800.0f); e->setParam(ParamId::echo_sync, 0.0f); break;
                        case 1: e->setParam(ParamId::reverb_freeze, 1.0f); break;
                        case 2: e->setParam(ParamId::reverb_freeze, 0.0f); e->setParam(ParamId::chorus_mode, 2.0f); break;
                        default: e->setParam(ParamId::reverb_size, 1.0f); e->setParam(ParamId::reverb_decay, 20.0f); break;
                    }
                    ++nextMove;
                    continue;
                }
                const int n = static_cast<int>(end - pos);
                e->setTransport(Transport{true, static_cast<double>(pos), 97.0});
                if (pos == 0) e->process(l.data(), r.data(), n, events.data(), static_cast<int>(events.size()));
                else e->process(l.data() + pos, r.data() + pos, n, nullptr, 0);
                pos = end;
            }
            return std::make_pair(l, r);
        };
        const auto ref = drive(4096);
        CHECK(rmsOf(ref.first, 60000, 140000) > 0.001);
        for (int bs : {1, 7, 16, 100, 512}) {
            const auto got = drive(bs);
            INFO("echo type " << type << " block size " << bs);
            CHECK(std::memcmp(got.first.data(), ref.first.data(), got.first.size() * sizeof(float)) == 0);
            CHECK(std::memcmp(got.second.data(), ref.second.data(), got.second.size() * sizeof(float)) == 0);
        }
    }
}
