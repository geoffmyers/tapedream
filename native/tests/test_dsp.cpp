#include <doctest/doctest.h>

#include <cmath>
#include <vector>

#include "dsp/delay.h"
#include "dsp/filters.h"
#include "dsp/math.h"
#include "dsp/oversampler.h"
#include "dsp/rng.h"
#include "dsp/smoother.h"

using namespace td;

TEST_CASE("fast math accuracy") {
    double maxSin = 0, maxExp = 0, maxTanh = 0, maxLog = 0;
    for (int i = 0; i < 10000; ++i) {
        const double ph = -3.0 + 6.0 * i / 9999.0;
        maxSin = std::fmax(maxSin, std::fabs(fastSin2Pi((float)ph) - std::sin(2 * M_PI * ph)));
        maxSin = std::fmax(maxSin, std::fabs(fastCos2Pi((float)ph) - std::cos(2 * M_PI * ph)));
        const double x = -20.0 + 40.0 * i / 9999.0;
        const double e = std::exp2(x);
        maxExp = std::fmax(maxExp, std::fabs(fastExp2((float)x) - e) / e);
        const double t = -10.0 + 20.0 * i / 9999.0;
        maxTanh = std::fmax(maxTanh, std::fabs(fastTanh((float)t) - std::tanh(t)));
        CHECK(fastTanh(-(float)t) == -fastTanh((float)t));
        const double l = 1e-6 * std::pow(1e12, i / 9999.0);
        maxLog = std::fmax(maxLog, std::fabs(fastLog2((float)l) - std::log2(l)));
    }
    CHECK(maxSin < 2e-5);
    CHECK(maxExp < 1e-5);
    CHECK(maxTanh < 5e-5);
    CHECK(maxLog < 1e-5);
    CHECK(std::fabs(dbToGain(-6.0f) - 0.501187f) < 1e-5f);
    CHECK(std::fabs(semitonesToRatio(12.0f) - 2.0f) < 1e-5f);
    CHECK(fastExp2(0.0f) == 1.0f);
}

TEST_CASE("hash64 and RandomStream are deterministic") {
    CHECK(hash64(1, 2, 3) == hash64(1, 2, 3));
    CHECK(hash64(1, 2, 3) != hash64(1, 2, 4));
    CHECK(hash64(1, 2, 3) != hash64(1, 3, 3));
    CHECK(hash64(1, 2, 3) != hash64(2, 2, 3));
    double sum = 0;
    const int n = 1000000;
    bool inRange = true;
    for (int i = 0; i < n; ++i) {
        const float u = uniform01(hash64(42, 7, (std::uint64_t)i));
        inRange = inRange && u >= 0.0f && u < 1.0f;
        sum += u;
    }
    CHECK(inRange);
    CHECK(std::fabs(sum / n - 0.5) < 0.002);

    RandomStream a(5), b(5);
    a.reseed(99, 10); b.reseed(99, 10);
    for (int i = 0; i < 1000; ++i) CHECK(a.nextUniform() == b.nextUniform());
    a.reseed(99, 10);
    std::vector<float> first;
    for (int i = 0; i < 1000; ++i) first.push_back(a.nextBipolar());
    a.reseed(99, 10);
    for (int i = 0; i < 1000; ++i) CHECK(a.nextBipolar() == first[(size_t)i]);

    RandomStream g(1);
    g.reseed(3, 0);
    double s = 0, s2 = 0;
    for (int i = 0; i < 100000; ++i) { const double v = g.nextGaussianApprox(); s += v; s2 += v * v; }
    CHECK(std::fabs(s / 100000) < 0.02);
    CHECK(std::fabs(s2 / 100000 - 1.0) < 0.03);
}

TEST_CASE("SmoothRandom is bounded and smooth") {
    RandomStream rs(9);
    rs.reseed(1234, 0);
    SmoothRandom sr;
    sr.setRate(2.0f, 48000.0f);
    float prev = sr.tick(rs), maxStep = 0, lo = prev, hi = prev;
    for (int i = 0; i < 48000 * 20; ++i) {
        const float y = sr.tick(rs);
        maxStep = std::fmax(maxStep, std::fabs(y - prev));
        lo = std::fmin(lo, y); hi = std::fmax(hi, y);
        prev = y;
    }
    CHECK(lo >= -1.0f);
    CHECK(hi <= 1.0f);
    CHECK(hi - lo > 0.5f);   // it actually moves
    CHECK(maxStep < 0.01f);
}

TEST_CASE("LinearSmoother reaches target in exactly round(ms*sr) samples, monotonic") {
    for (float sr : {44100.0f, 48000.0f, 88200.0f, 96000.0f}) {
        LinearSmoother s;
        s.setTime(20.0f, sr);
        s.snap(0.0f);
        s.setTarget(1.0f);
        const int expected = (int)std::floor(0.02 * sr + 0.5);
        float prev = 0.0f;
        int n = 0;
        while (s.active()) {
            const float v = s.next();
            CHECK(v >= prev);
            prev = v;
            ++n;
        }
        CHECK(n == expected);
        CHECK(prev == 1.0f);
        CHECK(s.next() == 1.0f);
    }
}

static double toneGainDb(Biquad& bq, float f, float sr) {
    bq.reset();
    double acc = 0;
    const int settle = 4800, meas = 48000;
    for (int i = 0; i < settle + meas; ++i) {
        const float x = (float)std::sin(2 * M_PI * f * i / sr);
        const float y = bq.process(x);
        if (i >= settle) acc += (double)y * y;
    }
    return 10 * std::log10(acc / (0.5 * meas));
}

TEST_CASE("Biquad responses") {
    Biquad bq;
    bq.setLowpass(1000.0f, 48000.0f, 0.707f);
    CHECK(std::fabs(toneGainDb(bq, 1000.0f, 48000.0f) - (-3.0)) < 0.1);
    CHECK(std::fabs(toneGainDb(bq, 50.0f, 48000.0f)) < 0.05);
    bq.setPeak(2000.0f, 48000.0f, 1.0f, 6.0f);
    CHECK(std::fabs(toneGainDb(bq, 2000.0f, 48000.0f) - 6.0) < 0.1);
    bq.setHighShelf(4000.0f, 48000.0f, -6.0f);
    CHECK(std::fabs(toneGainDb(bq, 18000.0f, 48000.0f) + 6.0) < 0.3);
    bq.setBandpass(1000.0f, 48000.0f, 2.0f);
    CHECK(std::fabs(toneGainDb(bq, 1000.0f, 48000.0f)) < 0.1);
}

TEST_CASE("One-pole filters and DC blocker") {
    OnePoleLP lp; lp.setCutoff(1000.0f, 48000.0f);
    float y = 0; for (int i = 0; i < 4800; ++i) y = lp.process(1.0f);
    CHECK(std::fabs(y - 1.0f) < 1e-4f);
    OnePoleHP hp; hp.setCutoff(100.0f, 48000.0f);
    for (int i = 0; i < 48000; ++i) y = hp.process(1.0f);
    CHECK(std::fabs(y) < 1e-3f);
    DcBlocker dc; dc.setCutoff(10.0f, 48000.0f);
    for (int i = 0; i < 96000; ++i) y = dc.process(0.5f);
    CHECK(std::fabs(y) < 1e-3f);
}

TEST_CASE("DelayLine interpolation") {
    DelayLine d;
    d.prepare(100);
    CHECK(d.capacity() == 128);
    // Linear ramp: x[t] = t. Hermite and linear reproduce a ramp exactly.
    for (int t = 0; t < 200; ++t) d.write((float)t);
    const float newest = 199.0f;
    CHECK(std::fabs(d.readHermite(10.5f) - (newest - 10.5f)) < 1e-4f);
    CHECK(std::fabs(d.readLinear(10.5f) - (newest - 10.5f)) < 1e-4f);
    CHECK(d.readLinear(0.0f) == newest);
    // Impulse: reproduces the Hermite weights; at integer delay it is exact.
    d.clear();
    d.write(1.0f);
    for (int i = 0; i < 20; ++i) d.write(0.0f);
    CHECK(d.readHermite(20.0f) == 1.0f);
    CHECK(d.readHermite(19.0f) == 0.0f);
    // Fractional: cubic Hermite of a delta at the symmetric point is 9/16 / -1/16 weights.
    CHECK(std::fabs(d.readHermite(19.5f) - 0.5625f) < 1e-6f);
    CHECK(std::fabs(d.readHermite(18.5f) - (-0.0625f)) < 1e-6f);
    CHECK(std::fabs(d.readHermite(20.5f) - 0.5625f) < 1e-6f);
}

TEST_CASE("Oversampler2x identity: flat to 18 kHz, exact constant latency") {
    const float sr = 48000.0f;
    for (float f : {100.0f, 1000.0f, 5000.0f, 10000.0f, 15000.0f, 18000.0f}) {
        Oversampler2x os; os.prepare(512);
        double acc = 0;
        const int settle = 200, meas = 48000;
        for (int i = 0; i < settle + meas; ++i) {
            const float x = (float)std::sin(2 * M_PI * f * i / sr);
            const float y = os.process(x, [](float v) { return v; });
            if (i >= settle) acc += (double)y * y;
        }
        const double db = 10 * std::log10(acc / (0.5 * meas));
        CHECK_MESSAGE(std::fabs(db) < 0.05, "f=", f, " db=", db);
    }
    Oversampler2x os; os.prepare(64);
    CHECK(os.latencySamples() == 15);
    int peakAt = -1; float peak = 0;
    for (int i = 0; i < 64; ++i) {
        const float y = os.process(i == 0 ? 1.0f : 0.0f, [](float v) { return v; });
        if (std::fabs(y) > peak) { peak = std::fabs(y); peakAt = i; }
    }
    CHECK(peakAt == os.latencySamples());
    CHECK(peak > 0.9f);
}

// Golden values: pin the exact bits so cross-compiler drift (GCC / Emscripten / Apple Clang)
// shows up as a unit-test failure. Values generated with GCC 16.2, -ffp-contract=off.
TEST_CASE("RNG golden values") {
    CHECK(hash64(12345, 7, 0) == 5634979956975776296ull);
    CHECK(hash64(12345, 7, 1) == 10049546207827688481ull);
    CHECK(hash64(12345, 7, 2) == 9371762851269098773ull);
    CHECK(uniform01(hash64(12345, 7, 0)) == 0.305472851f);
    CHECK(uniform01(hash64(12345, 7, 1)) == 0.54478699f);
    CHECK(uniform01(hash64(12345, 7, 2)) == 0.508044243f);

    RandomStream r(3);
    r.reseed(777, 0);
    CHECK(r.nextGaussianApprox() == -0.829455078f);
    CHECK(r.nextGaussianApprox() == -0.901703715f);
    CHECK(r.nextGaussianApprox() == -1.44995308f);
    CHECK(r.counter() == 12);

    RandomStream q(4);
    q.reseed(55, 0);
    SmoothRandom s;
    s.setRate(2000.0f, 48000.0f);
    for (int i = 0; i < 2000; ++i) {
        const float y = s.tick(q);
        if (i == 0) CHECK(y == -0.88554132f);
        if (i == 500) CHECK(y == 0.171904057f);
        if (i == 1000) CHECK(y == 0.384689629f);
        if (i == 1500) CHECK(y == -0.343502939f);
    }
}

TEST_CASE("prewarpG accuracy") {
    double worst = 0;
    for (float fs : {44100.0f, 48000.0f, 88200.0f, 96000.0f}) {
        for (int i = 0; i <= 4000; ++i) {
            const float fc = 20.0f + (0.45f * fs - 20.0f) * static_cast<float>(i) / 4000.0f;
            const double ref = std::tan(M_PI * static_cast<double>(fc) / static_cast<double>(fs));
            worst = std::fmax(worst, std::fabs(prewarpG(fc, fs) - ref) / ref);
        }
    }
    CHECK(worst < 1e-4);
}

// Task 21: clear() is what a fresh-deck reset costs, on a stop-to-play edge inside one audio block. It must not touch
// the whole buffer (megabytes at 96 kHz), and a cleared line must still read exactly like a fresh one.
#include <algorithm>
#include <chrono>

TEST_CASE("DelayLine clear reads as zero and behaves exactly like a fresh line") {
    DelayLine used, fresh;
    used.prepare(300);
    fresh.prepare(300);
    for (int i = 0; i < 1000; ++i) used.write(0.5f + static_cast<float>(i % 7));   // dirty, wrapped twice
    used.clear();
    for (int k = 0; k < 280; ++k) {
        CHECK(used.readLinear(static_cast<float>(k) + 0.25f) == fresh.readLinear(static_cast<float>(k) + 0.25f));
        CHECK(used.readHermite(static_cast<float>(k) + 1.5f) == fresh.readHermite(static_cast<float>(k) + 1.5f));
    }
    // The same input from here on gives the same output at every delay, through the first wrap and beyond.
    for (int i = 0; i < 2000; ++i) {
        const float x = static_cast<float>((i * 37) % 101) * 0.01f - 0.5f;
        used.write(x);
        fresh.write(x);
        const float d = static_cast<float>((i * 13) % 290) + 1.3f;
        REQUIRE(used.readHermite(d) == fresh.readHermite(d));
        REQUIRE(used.readLinear(d - 1.0f) == fresh.readLinear(d - 1.0f));
    }
    // Cleared again part-way through a wrap.
    used.clear();
    fresh.clear();
    for (int i = 0; i < 100; ++i) { used.write(1.0f); fresh.write(1.0f); }
    for (int k = 1; k < 200; ++k) CHECK(used.readHermite(static_cast<float>(k)) == fresh.readHermite(static_cast<float>(k)));
}

TEST_CASE("DelayLine clear costs the same whatever the capacity") {
    DelayLine big;
    big.prepare(1 << 24);   // 64 MiB of floats: a memset takes milliseconds
    for (int i = 0; i < (1 << 24); i += 4096) big.write(1.0f);
    double best = 1e9;
    for (int n = 0; n < 20; ++n) {
        const auto t0 = std::chrono::steady_clock::now();
        big.clear();
        best = std::min(best, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
    }
    CHECK(best < 100e-6);
}
