#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstring>
#include <memory>
#include <vector>

#include "dsp/rng.h"
#include "fx/noisefloor.h"
#include "fx/output.h"
#include "fx/tape.h"
#include "tapedream/engine.h"

#include "fx_off.h"

using namespace td;

namespace {

constexpr float kSr = 48000.0f;
constexpr double kPi = 3.14159265358979323846;

// All tape controls at zero: an effective-parameter set with no damage at all.
TapeParams cleanParams() { return TapeParams{}; }

// Runs `in` (mono, copied to both channels) through the machine in blocks of `block`.
void runTape(TapeMachine& t, const std::vector<float>& in, std::vector<float>& outL, std::vector<float>& outR,
             int block = 480) {
    outL = in;
    outR = in;
    for (size_t pos = 0; pos < in.size(); pos += static_cast<size_t>(block)) {
        const int n = static_cast<int>(std::min<size_t>(static_cast<size_t>(block), in.size() - pos));
        t.process(outL.data() + pos, outR.data() + pos, n);
    }
}

std::vector<float> sine(double hz, double seconds, float amp = 0.5f) {
    std::vector<float> x(static_cast<size_t>(seconds * kSr));
    for (size_t i = 0; i < x.size(); ++i)
        x[i] = amp * static_cast<float>(std::sin(2.0 * kPi * hz * static_cast<double>(i) / kSr));
    return x;
}

double rms(const std::vector<float>& x, size_t from, size_t to) {
    double s = 0.0;
    for (size_t i = from; i < to; ++i) s += static_cast<double>(x[i]) * x[i];
    return std::sqrt(s / static_cast<double>(to - from));
}
double toDb(double v) { return 20.0 * std::log10(v + 1e-30); }

// Frequency of a sine over [from, from+len) from interpolated rising zero crossings.
double windowHz(const std::vector<float>& x, size_t from, size_t len) {
    std::vector<double> t;
    for (size_t i = from + 1; i < from + len; ++i)
        if (x[i - 1] <= 0.0f && x[i] > 0.0f)
            t.push_back(static_cast<double>(i - 1) + static_cast<double>(-x[i - 1]) / static_cast<double>(x[i] - x[i - 1]));
    if (t.size() < 3) return 0.0;
    return static_cast<double>(kSr) * static_cast<double>(t.size() - 1) / (t.back() - t.front());
}

void fft(std::vector<std::complex<double>>& a) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        const double ang = -2.0 * kPi / static_cast<double>(len);
        const std::complex<double> wl(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            std::complex<double> w(1.0);
            for (size_t j = 0; j < len / 2; ++j) {
                const auto u = a[i + j], v = a[i + j + len / 2] * w;
                a[i + j] = u + v;
                a[i + j + len / 2] = u - v;
                w *= wl;
            }
        }
    }
}

// Welch power spectrum (Hann, 4096, 50 % overlap) of x from `from`.
std::vector<double> psd(const std::vector<float>& x, size_t from) {
    const size_t N = 4096;
    std::vector<double> p(N / 2, 0.0);
    int count = 0;
    for (size_t s = from; s + N <= x.size(); s += N / 2) {
        std::vector<std::complex<double>> a(N);
        for (size_t i = 0; i < N; ++i)
            a[i] = static_cast<double>(x[s + i]) * (0.5 - 0.5 * std::cos(2.0 * kPi * static_cast<double>(i) / static_cast<double>(N)));
        fft(a);
        for (size_t k = 0; k < N / 2; ++k) p[k] += std::norm(a[k]);
        ++count;
    }
    for (double& v : p) v /= count;
    return p;
}

struct ParamChange { ParamId id; float value; };

std::unique_ptr<Engine> makeEngine(std::initializer_list<ParamChange> changes, int maxBlock = 512, double sr = 48000.0) {
    auto e = std::make_unique<Engine>();
    e->prepare(sr, maxBlock);
    tdtest::fxOff(*e);
    for (const auto& c : changes) e->setParam(c.id, c.value);
    e->reset();   // smoothers snap to the new values
    return e;
}

Event noteOn(int note, int vel = 100) { return Event{0, EventType::NoteOn, 0, static_cast<uint8_t>(note), static_cast<uint8_t>(vel), 0.0f}; }
Event noteOff(int note) { return Event{0, EventType::NoteOff, 0, static_cast<uint8_t>(note), 0, 0.0f}; }

// Renders `seconds` of audio from the engine in blocks of 256, events given at block starts.
void renderEngine(Engine& e, double seconds, std::vector<float>& l, std::vector<float>& r,
                  const std::vector<std::pair<double, Event>>& events = {}, double sr = 48000.0) {
    const size_t total = static_cast<size_t>(seconds * sr);
    l.assign(total, 0.0f);
    r.assign(total, 0.0f);
    size_t next = 0;
    for (size_t pos = 0; pos < total; pos += 256) {
        const int n = static_cast<int>(std::min<size_t>(256, total - pos));
        std::vector<Event> block;
        for (; next < events.size() && static_cast<size_t>(events[next].first * sr) < pos + static_cast<size_t>(n); ++next) {
            Event ev = events[next].second;
            ev.offset = std::max(0, static_cast<int>(static_cast<long>(events[next].first * sr) - static_cast<long>(pos)));
            block.push_back(ev);
        }
        e.process(l.data() + pos, r.data() + pos, n, block.data(), static_cast<int>(block.size()));
    }
}

}  // namespace

TEST_CASE("age_zero_is_clean") {
    // Init preset values, every tape and playback control at 1.0, Age 0.
    const std::initializer_list<ParamChange> base = {
        {ParamId::age, 0.0f},         {ParamId::tape_drive, 1.0f},    {ParamId::tape_bump, 1.0f},
        {ParamId::tape_hf_loss, 1.0f}, {ParamId::tape_wow, 1.0f},     {ParamId::tape_flutter, 1.0f},
        {ParamId::tape_drift, 1.0f},  {ParamId::tape_sag, 1.0f},      {ParamId::tape_dropouts, 1.0f},
        {ParamId::tape_dropout_depth, 1.0f}, {ParamId::tape_azimuth, 1.0f}, {ParamId::tape_print, 1.0f},
        {ParamId::tape_generations, 6.0f}, {ParamId::hiss, 1.0f},     {ParamId::hum, 1.0f},
        {ParamId::crackle, 1.0f},     {ParamId::rumble, 1.0f}};
    const std::vector<std::pair<double, Event>> events = {
        {0.0, noteOn(48)}, {0.0, noteOn(55)}, {0.0, noteOn(60)}, {0.0, noteOn(64)}, {1.5, noteOff(48)},
        {1.5, noteOff(55)}, {1.5, noteOff(60)}, {1.5, noteOff(64)}};
    auto a = makeEngine(base);
    auto b = makeEngine(base);
    b->setTapeBypassForTest(true);
    a->setParam(ParamId::aenv_release, 0.05f);
    b->setParam(ParamId::aenv_release, 0.05f);
    a->reset();
    b->reset();
    std::vector<float> al, ar, bl, br;
    renderEngine(*a, 4.0, al, ar, events);
    renderEngine(*b, 4.0, bl, br, events);
    double diff = 0.0;
    for (size_t i = 0; i < al.size(); ++i) {
        diff += (static_cast<double>(al[i]) - bl[i]) * (al[i] - bl[i]) + (static_cast<double>(ar[i]) - br[i]) * (ar[i] - br[i]);
    }
    diff = std::sqrt(diff / (2.0 * static_cast<double>(al.size())));
    CHECK(toDb(diff) < -100.0);
    CHECK(rms(al, 0, 48000) > 0.001);   // the comparison is not of two silent renders
    // Silence after release is exactly zero: no noise floor at Age 0.
    for (size_t i = 3 * 48000; i < al.size(); ++i) {
        REQUIRE(al[i] == 0.0f);
        REQUIRE(ar[i] == 0.0f);
    }
}

TEST_CASE("noise_floor_is_exactly_zero_at_zero_levels") {
    NoiseFloor nf;
    nf.prepare(kSr);
    nf.reseed(0, 0);
    nf.setParams(NoiseParams{});   // every level 0
    std::vector<float> l(4800, 0.0f), r(4800, 0.0f);
    for (int k = 0; k < 20; ++k) nf.process(l.data(), r.data(), 4800, 1.0f, k % 2 == 0);
    for (size_t i = 0; i < l.size(); ++i) { REQUIRE(l[i] == 0.0f); REQUIRE(r[i] == 0.0f); }
}

TEST_CASE("latency_is_small_at_age_zero") {
    TapeMachine t;
    t.prepare(kSr, 512);
    t.reseed(0, 0);
    t.setParams(cleanParams());
    std::vector<float> in(4800, 0.0f);
    in[100] = 1.0f;
    std::vector<float> l, r;
    runTape(t, in, l, r);
    size_t peak = 0;
    for (size_t i = 0; i < l.size(); ++i) if (std::fabs(l[i]) > std::fabs(l[peak])) peak = i;
    CHECK(static_cast<double>(peak - 100) / 48.0 == doctest::Approx(1.5).epsilon(0.05));   // ~1.5 ms
    CHECK(t.speedNow() == 1.0f);
    CHECK(t.wowNow() == 0.0f);
    CHECK(t.dropoutNow() == 0.0f);
}

TEST_CASE("wow_reaches_severe_range") {
    TapeMachine t;
    t.prepare(kSr, 512);
    t.reseed(0, 0);
    TapeParams p = cleanParams();
    p.wow = 1.0f;
    t.setParams(p);
    const auto in = sine(1000.0, 21.0);
    std::vector<float> l, r;
    runTape(t, in, l, r);
    double maxC = -1e9, minC = 1e9;
    for (size_t s = 48000; s + 480 <= l.size(); s += 480) {   // 10 ms windows after the first second
        const double c = 1200.0 * std::log2(windowHz(l, s, 480) / 1000.0);
        maxC = std::max(maxC, c);
        minC = std::min(minC, c);
    }
    INFO("wow excursion " << minC << " .. " << maxC << " cents");
    CHECK(maxC >= 50.0);
    CHECK(maxC <= 70.0);
    CHECK(minC <= -50.0);
    CHECK(minC >= -70.0);
}

TEST_CASE("wow_motion_is_not_static") {
    // The damage must move: the pitch track changes continuously, not a fixed offset.
    TapeMachine t;
    t.prepare(kSr, 512);
    t.reseed(3, 0);
    TapeParams p = cleanParams();
    p.wow = 0.5f; p.flutter = 0.5f; p.drift = 0.5f; p.sag = 0.5f;
    t.setParams(p);
    const auto in = sine(1000.0, 30.0);
    std::vector<float> l, r;
    runTape(t, in, l, r);
    // 1 s means: spread of per-second mean pitch (drift) and per-window values (wow/flutter).
    double lo = 1e9, hi = -1e9;
    for (size_t s = 48000; s + 480 <= l.size(); s += 480) {
        const double c = 1200.0 * std::log2(windowHz(l, s, 480) / 1000.0);
        lo = std::min(lo, c); hi = std::max(hi, c);
    }
    CHECK(hi - lo > 20.0);
}

TEST_CASE("extra_wow_adds_at_age_zero") {
    // The mod wheel adds wow even when every Age-scaled wow is 0.
    TapeMachine t;
    t.prepare(kSr, 512);
    t.reseed(0, 0);
    TapeParams p = cleanParams();
    p.extraWow = 1.0f;
    t.setParams(p);
    const auto in = sine(1000.0, 10.0);
    std::vector<float> l, r;
    runTape(t, in, l, r);
    double maxC = -1e9;
    for (size_t s = 48000; s + 480 <= l.size(); s += 480)
        maxC = std::max(maxC, std::fabs(1200.0 * std::log2(windowHz(l, s, 480) / 1000.0)));
    CHECK(maxC >= 45.0);
    CHECK(maxC <= 70.0);
}

TEST_CASE("centre_delay_follows_depth_and_slews_slowly") {
    TapeMachine t;
    t.prepare(kSr, 512);
    t.reseed(0, 0);
    t.setParams(cleanParams());
    const auto tone = sine(220.0, 0.01);   // 480 samples; the input never falls silent, so the centre only slews
    std::vector<float> buf = tone, buf2 = tone;
    t.process(buf.data(), buf2.data(), 480);
    CHECK(t.centreDelayMs() == doctest::Approx(1.5f).epsilon(0.01));
    // Jump to heavy damage: the centre grows, but never faster than ~10 cents of speed error.
    TapeParams p = cleanParams();
    p.wow = 1.0f; p.drift = 1.0f; p.sag = 1.0f;
    t.setParams(p);
    float prev = t.centreDelayMs();
    float maxRate = 0.0f;   // ms of delay per ms of time == speed error
    for (int i = 0; i < 100; ++i) {   // 10 s
        for (int k = 0; k < 20; ++k) { buf = tone; buf2 = tone; t.process(buf.data(), buf2.data(), 480); }
        const float c = t.centreDelayMs();
        maxRate = std::max(maxRate, (c - prev) / 200.0f);
        prev = c;
    }
    CHECK(maxRate <= 0.0062f);
    CHECK(maxRate > 0.001f);
    CHECK(t.centreDelayMs() > 20.0f);
}

TEST_CASE("hf_loss_at_extreme") {
    TapeMachine t;
    t.prepare(kSr, 512);
    t.reseed(0, 0);
    TapeParams p = cleanParams();
    p.hfLoss = 1.0f;
    p.generations = 1.0f;
    t.setParams(p);
    RandomStream rs(9999);
    rs.reseed(1, 0);
    std::vector<float> in(48000 * 8);
    for (float& v : in) v = 0.3f * rs.nextBipolar();
    std::vector<float> l, r;
    runTape(t, in, l, r);
    const auto pin = psd(in, 48000), pout = psd(l, 48000);
    // Smooth over 15 bins (~176 Hz), find the first frequency where the response drops below -3 dB.
    const double binHz = static_cast<double>(kSr) / 4096.0;
    double f3 = 0.0;
    for (size_t k = 20; k + 15 < pin.size(); ++k) {
        double a = 0.0, b = 0.0;
        for (size_t j = 0; j < 15; ++j) { a += pout[k + j]; b += pin[k + j]; }
        if (10.0 * std::log10(a / b) <= -3.0) { f3 = (static_cast<double>(k) + 7.0) * binHz; break; }
    }
    INFO("-3 dB point " << f3 << " Hz");
    CHECK(f3 > 2400.0);
    CHECK(f3 < 3800.0);
}

TEST_CASE("dropouts_occur_and_never_click") {
    TapeMachine t;
    t.prepare(kSr, 512);
    t.reseed(0, 0);
    TapeParams p = cleanParams();
    p.dropouts = 1.0f;
    p.dropoutDepth = 1.0f;
    t.setParams(p);
    const auto in = sine(1000.0, 30.0);
    std::vector<float> l, r;
    runTape(t, in, l, r);
    const double ref = rms(in, 0, 4800);
    const size_t W = 240;   // 5 ms windows
    int dips = 0;
    bool inDip = false;
    for (size_t s = 4800; s + W <= l.size(); s += W) {
        const bool dip = toDb(rms(l, s, s + W) / ref) < -12.0;
        if (dip && !inDip) ++dips;
        inDip = dip;
    }
    INFO("dropouts detected: " << dips);
    CHECK(dips >= 30);
    float stepIn = 0.0f, stepOut = 0.0f;
    for (size_t i = 1; i < in.size(); ++i) stepIn = std::max(stepIn, std::fabs(in[i] - in[i - 1]));
    for (size_t i = 1; i < l.size(); ++i) stepOut = std::max(stepOut, std::fabs(l[i] - l[i - 1]));
    CHECK(stepOut <= 2.0f * stepIn);
}

TEST_CASE("tape_is_deterministic_by_seed") {
    TapeParams p;
    p.drive = 0.5f; p.bump = 0.5f; p.hfLoss = 0.4f; p.wow = 0.7f; p.flutter = 0.6f; p.drift = 0.5f; p.sag = 0.8f;
    p.dropouts = 0.6f; p.dropoutDepth = 0.8f; p.azimuth = 0.7f; p.print = 0.5f; p.generations = 2.0f;
    const auto in = sine(440.0, 12.0);
    std::vector<float> l1, r1, l2, r2, l3, r3;
    for (int run = 0; run < 3; ++run) {
        TapeMachine t;
        t.prepare(kSr, 512);
        t.reseed(run == 2 ? 8u : 5u, 0);
        t.setParams(p);
        if (run == 0) runTape(t, in, l1, r1, 480);
        if (run == 1) runTape(t, in, l2, r2, 77);   // a different block size: still bit-identical
        if (run == 2) runTape(t, in, l3, r3, 480);
    }
    CHECK(std::memcmp(l1.data(), l2.data(), l1.size() * sizeof(float)) == 0);
    CHECK(std::memcmp(r1.data(), r2.data(), r1.size() * sizeof(float)) == 0);
    CHECK(std::memcmp(l1.data(), l3.data(), l1.size() * sizeof(float)) != 0);
}

TEST_CASE("different_variation_differs") {
    const std::initializer_list<ParamChange> base = {{ParamId::age, 1.0f}, {ParamId::master_gain, 0.0f}};
    std::vector<float> l[2], r[2];
    for (int v = 0; v < 2; ++v) {
        auto e = makeEngine(base);
        e->setParam(ParamId::variation, static_cast<float>(v));
        e->reset();
        renderEngine(*e, 3.0, l[v], r[v], {{0.0, noteOn(60)}, {0.0, noteOn(67)}});
    }
    CHECK(std::memcmp(l[0].data(), l[1].data(), l[0].size() * sizeof(float)) != 0);
    // The tape and noise floor differ, not just the voices: compare the silent run-in before any note sounds.
    auto e0 = makeEngine(base), e1 = makeEngine(base);
    e1->setParam(ParamId::variation, 1.0f);
    e1->reset();
    std::vector<float> a0, b0, a1, b1;
    renderEngine(*e0, 1.0, a0, b0);
    renderEngine(*e1, 1.0, a1, b1);
    CHECK(std::memcmp(a0.data(), a1.data(), a0.size() * sizeof(float)) != 0);
}

TEST_CASE("noise_floor_runs_without_notes") {
    auto e = makeEngine({{ParamId::age, 1.0f}, {ParamId::hiss, 1.0f}, {ParamId::hum, 0.0f},
                         {ParamId::master_gain, -6.0f}});   // -6 dB setting + 6 dB makeup = unity
    std::vector<float> l, r;
    renderEngine(*e, 3.0, l, r);
    const double db = toDb(0.5 * (rms(l, 48000, l.size()) + rms(r, 48000, r.size())));
    INFO("hiss RMS " << db << " dBFS");
    CHECK(db > -50.0);
    CHECK(db < -36.0);
}

TEST_CASE("noise_gate_silences") {
    auto e = makeEngine({{ParamId::age, 1.0f}, {ParamId::hiss, 1.0f}, {ParamId::hum, 1.0f}, {ParamId::noise_gate, 1.0f},
                         {ParamId::aenv_release, 0.02f}, {ParamId::master_gain, 0.0f}});
    std::vector<float> l, r;
    renderEngine(*e, 6.0, l, r, {{0.0, noteOn(60)}, {0.5, noteOff(60)}});
    // Shortly after the release the floor is still there; 2.5 s after it, exact zeros.
    CHECK(toDb(rms(l, static_cast<size_t>(1.0 * 48000), static_cast<size_t>(1.5 * 48000))) > -60.0);
    for (size_t i = static_cast<size_t>(3.0 * 48000); i < l.size(); ++i) {
        REQUIRE(l[i] == 0.0f);
        REQUIRE(r[i] == 0.0f);
    }
    // A new note brings the floor back.
    std::vector<float> l2, r2;
    renderEngine(*e, 1.0, l2, r2, {{0.0, noteOn(60)}});
    CHECK(toDb(rms(l2, 24000, 48000)) > -60.0);
}

TEST_CASE("limiter_ceiling") {
    auto e = makeEngine({{ParamId::age, 1.0f}, {ParamId::tape_drive, 1.0f}, {ParamId::master_gain, 6.0f}});
    std::vector<std::pair<double, Event>> ev;
    for (int n : {36, 43, 48, 52, 55, 60, 64, 67}) ev.push_back({0.0, noteOn(n, 127)});
    std::vector<float> l, r;
    renderEngine(*e, 3.0, l, r, ev);
    float peak = 0.0f;
    for (size_t i = 0; i < l.size(); ++i) peak = std::max(peak, std::max(std::fabs(l[i]), std::fabs(r[i])));
    INFO("peak " << toDb(static_cast<double>(peak)) << " dBFS");
    CHECK(toDb(static_cast<double>(peak)) <= -0.3 + 0.05);
}

TEST_CASE("output_stage_gain_width_and_transparency") {
    OutputStage o;
    o.prepare(kSr);
    std::vector<float> l(4800), r(4800);
    for (size_t i = 0; i < l.size(); ++i) { l[i] = 0.1f * std::sin(0.05f * static_cast<float>(i)); r[i] = 0.1f * std::sin(0.031f * static_cast<float>(i)); }
    auto l0 = l, r0 = r;
    for (int k = 0; k < 10; ++k) o.process(l.data(), r.data(), 4800, -6.0f, 1.0f);   // settle (the stage adds +6 dB makeup, so -6 dB is exactly unity)
    l = l0; r = r0;
    o.process(l.data(), r.data(), 4800, -6.0f, 1.0f);
    for (size_t i = 0; i < l.size(); ++i) { CHECK(l[i] == doctest::Approx(l0[i]).epsilon(1e-5)); CHECK(r[i] == doctest::Approx(r0[i]).epsilon(1e-5)); }
    // Width 0 collapses to mono; a -12.04 dB setting (-6 dB net of the makeup) halves.
    l = l0; r = r0;
    for (int k = 0; k < 10; ++k) { auto a = l0, b = r0; o.process(a.data(), b.data(), 4800, -12.0412f, 0.0f); }
    l = l0; r = r0;
    o.process(l.data(), r.data(), 4800, -12.0412f, 0.0f);
    for (size_t i = 0; i < l.size(); ++i) { CHECK(l[i] == doctest::Approx(r[i]).epsilon(1e-5)); CHECK(l[i] == doctest::Approx(0.25f * (l0[i] + r0[i])).epsilon(1e-3)); }
}

namespace {
double noiseRmsDb(const NoiseParams& np, float speed = 1.0f, float sr = kSr) {
    NoiseFloor nf;
    nf.prepare(sr);
    nf.reseed(1, 0);
    nf.setParams(np);
    const size_t total = static_cast<size_t>(sr / 480.0f) * 480 * 6;
    std::vector<float> l(total, 0.0f), r(total, 0.0f);
    for (size_t pos = 0; pos < l.size(); pos += 480) nf.process(l.data() + pos, r.data() + pos, 480, speed, true);
    return toDb(0.5 * (rms(l, total / 4, total) + rms(r, total / 4, total)));
}
}  // namespace

TEST_CASE("noise_floor_levels") {
    NoiseParams np;
    np.hiss = 1.0f;
    CHECK(noiseRmsDb(np) == doctest::Approx(-38.0).epsilon(0.02));
    np.hiss = 0.5f;
    CHECK(noiseRmsDb(np) == doctest::Approx(-64.0).epsilon(0.02));
    np = NoiseParams{};
    np.hum = 1.0f;
    CHECK(noiseRmsDb(np) == doctest::Approx(-30.0).epsilon(0.07));
    np = NoiseParams{};
    np.rumble = 1.0f;
    CHECK(noiseRmsDb(np) == doctest::Approx(-24.0).epsilon(0.05));
    np = NoiseParams{};
    np.crackle = 1.0f;
    const double c = noiseRmsDb(np);
    CHECK(c > -75.0);
    CHECK(c < -35.0);
    // Hiss follows the tape speed: level x sqrt(speed) (-3 dB at half speed) and a lower corner.
    np = NoiseParams{};
    np.hiss = 1.0f;
    CHECK(noiseRmsDb(np, 0.5f) < noiseRmsDb(np, 1.0f) - 3.0);
}

TEST_CASE("output_limiter_holds_ceiling_on_hot_signal") {
    OutputStage o;
    o.prepare(kSr);
    std::vector<float> l(48000), r(48000);
    for (size_t i = 0; i < l.size(); ++i) {
        l[i] = 3.0f * std::sin(0.03f * static_cast<float>(i));
        r[i] = -2.0f * std::sin(0.05f * static_cast<float>(i));
    }
    o.process(l.data(), r.data(), 48000, 6.0f, 1.0f);
    float peak = 0.0f;
    for (size_t i = 0; i < l.size(); ++i) peak = std::max(peak, std::max(std::fabs(l[i]), std::fabs(r[i])));
    CHECK(toDb(static_cast<double>(peak)) <= -0.3 + 0.05);
    CHECK(peak > 0.9f);
}

TEST_CASE("block_size_independence_with_tape") {
  for (double sr : {44100.0, 48000.0, 88200.0, 96000.0}) {
    // Every tape stage and the whole noise floor active, a variation change and an Age move mid-run.
    const std::initializer_list<ParamChange> base = {
        {ParamId::age, 1.0f},          {ParamId::tape_drive, 0.8f},  {ParamId::tape_wow, 1.0f},    {ParamId::tape_flutter, 1.0f},
        {ParamId::tape_drift, 1.0f},   {ParamId::tape_sag, 1.0f},    {ParamId::tape_dropouts, 1.0f}, {ParamId::tape_azimuth, 1.0f},
        {ParamId::tape_print, 1.0f},   {ParamId::tape_generations, 3.0f}, {ParamId::hiss, 1.0f},     {ParamId::hum, 1.0f},
        {ParamId::crackle, 1.0f},      {ParamId::rumble, 1.0f},      {ParamId::noise_gate, 1.0f}};
    const std::vector<std::pair<double, Event>> events = {
        {0.0, noteOn(48)}, {0.0, noteOn(60)}, {0.4, noteOn(67)}, {1.0, noteOff(48)}, {1.1, noteOff(60)}, {1.2, noteOff(67)},
        {1.3, Event{0, EventType::ControlChange, 0, 1, 100, 0.0f}}};
    std::vector<float> refL, refR;
    {
        auto e = makeEngine(base, 4096, sr);
        renderEngine(*e, 3.0, refL, refR, events, sr);
    }
    CHECK(rms(refL, static_cast<size_t>(sr / 2), static_cast<size_t>(sr)) > 0.001);
    for (int bs : {1, 7, 16, 100, 512, 4096}) {
        auto e = makeEngine(base, 4096, sr);
        std::vector<float> l(refL.size()), r(refL.size());
        size_t next = 0;
        for (size_t pos = 0; pos < l.size(); pos += static_cast<size_t>(bs)) {
            const int n = static_cast<int>(std::min<size_t>(static_cast<size_t>(bs), l.size() - pos));
            std::vector<Event> block;
            for (; next < events.size() && static_cast<size_t>(events[next].first * sr) < pos + static_cast<size_t>(n); ++next) {
                Event ev = events[next].second;
                ev.offset = std::max(0, static_cast<int>(static_cast<long>(events[next].first * sr) - static_cast<long>(pos)));
                block.push_back(ev);
            }
            e->process(l.data() + pos, r.data() + pos, n, block.data(), static_cast<int>(block.size()));
        }
        INFO("rate " << sr << " block size " << bs);
        CHECK(std::memcmp(l.data(), refL.data(), l.size() * sizeof(float)) == 0);
        CHECK(std::memcmp(r.data(), refR.data(), r.size() * sizeof(float)) == 0);
    }
  }
}

TEST_CASE("noise_floor_levels_do_not_depend_on_sample_rate") {
    for (float sr : {44100.0f, 88200.0f, 96000.0f}) {
        INFO("sample rate " << sr);
        NoiseParams np;
        np.hiss = 1.0f;
        CHECK(std::fabs(noiseRmsDb(np, 1.0f, sr) - noiseRmsDb(np)) < 0.5);
        np = NoiseParams{};
        np.hum = 1.0f;
        CHECK(std::fabs(noiseRmsDb(np, 1.0f, sr) - noiseRmsDb(np)) < 0.5);
        np = NoiseParams{};
        np.rumble = 1.0f;
        CHECK(std::fabs(noiseRmsDb(np, 1.0f, sr) - noiseRmsDb(np)) < 0.5);
        np = NoiseParams{};
        np.hiss = 1.0f;
        np.crackle = 0.0f;
        CHECK(std::fabs(noiseRmsDb(np, 1.0f, sr) - noiseRmsDb(np)) < 0.5);
    }
}

namespace {
// Pitch track of a 1 kHz sine in 10 ms windows, in cents, from `fromSec` on.
std::vector<double> centsTrack(const std::vector<float>& x, double fromSec, double toSec = 1e9) {
    std::vector<double> c;
    for (size_t s = static_cast<size_t>(fromSec * 48000.0); s + 480 <= x.size() && static_cast<double>(s) / 48000.0 < toSec; s += 480)
        c.push_back(1200.0 * std::log2(windowHz(x, s, 480) / 1000.0));
    return c;
}
double maxOf(const std::vector<double>& v) { return *std::max_element(v.begin(), v.end()); }
double minOf(const std::vector<double>& v) { return *std::min_element(v.begin(), v.end()); }

// Runs a mono sine through a tape machine with the given params, one block at a time.
std::vector<float> tapeSine(const TapeParams& p, double seconds, std::uint64_t seed = 0) {
    TapeMachine t;
    t.prepare(kSr, 512);
    t.reseed(seed, 0);
    t.setParams(p);
    std::vector<float> l, r;
    runTape(t, sine(1000.0, seconds), l, r);
    return l;
}
}  // namespace

TEST_CASE("flutter_reaches_its_severe_range") {
    TapeParams p = cleanParams();
    p.flutter = 1.0f;
    const auto c = centsTrack(tapeSine(p, 21.0), 1.0);
    INFO("flutter " << minOf(c) << " .. " << maxOf(c));
    CHECK(maxOf(c) >= 9.6);
    CHECK(maxOf(c) <= 14.4);
    CHECK(minOf(c) <= -9.6);
    CHECK(minOf(c) >= -14.4);
}

TEST_CASE("drift_stays_within_its_severe_range") {
    TapeParams p = cleanParams();
    p.drift = 1.0f;
    const auto c = centsTrack(tapeSine(p, 150.0), 1.0);
    INFO("drift " << minOf(c) << " .. " << maxOf(c));
    CHECK(maxOf(c) <= 30.0);
    CHECK(minOf(c) >= -30.0);
    CHECK(maxOf(c) - minOf(c) > 12.0);   // it does wander
}

TEST_CASE("sag_dips_reach_their_severe_range") {
    TapeParams p = cleanParams();
    p.sag = 1.0f;
    const auto c = centsTrack(tapeSine(p, 90.0), 1.0);
    INFO("sag min " << minOf(c));
    CHECK(minOf(c) <= -60.0);
    CHECK(minOf(c) >= -90.0);
}

TEST_CASE("wow_depth_drop_never_swoops") {
    // wow 1 -> 0 over 20 ms on a sustained sine: the pitch stays inside the severe-range bound.
    TapeMachine t;
    t.prepare(kSr, 512);
    t.reseed(2, 0);
    TapeParams p = cleanParams();
    p.wow = 1.0f;
    t.setParams(p);
    auto in = sine(1000.0, 12.0);
    std::vector<float> l = in, r = in;
    const size_t dropStart = static_cast<size_t>(5.0 * 48000.0), dropLen = 960;
    for (size_t pos = 0; pos < in.size(); pos += 16) {
        if (pos >= dropStart) {
            const float k = std::min(1.0f, static_cast<float>(pos - dropStart) / static_cast<float>(dropLen));
            p.wow = 1.0f - k;
            t.setParams(p);
        }
        t.process(l.data() + pos, r.data() + pos, static_cast<int>(std::min<size_t>(16, in.size() - pos)));
    }
    const auto c = centsTrack(l, 1.0);
    INFO("range " << minOf(c) << " .. " << maxOf(c));
    CHECK(maxOf(c) <= 70.0);
    CHECK(minOf(c) >= -70.0);
    // Afterwards (wow 0) only the offset's leak residue remains: a bias of at most ~10 cents that decays (8 s).
    const auto soon = centsTrack(l, 5.2, 7.0);
    CHECK(maxOf(soon) < 12.0);
    CHECK(minOf(soon) > -12.0);
    const auto later = centsTrack(l, 10.0);
    CHECK(maxOf(later) < 4.0);
    CHECK(minOf(later) > -4.0);
}

TEST_CASE("mod_wheel_wow_acts_within_300ms_at_age_zero") {
    TapeMachine t;
    t.prepare(kSr, 512);
    t.reseed(0, 0);
    TapeParams p = cleanParams();
    t.setParams(p);
    auto in = sine(1000.0, 3.0);
    std::vector<float> l = in, r = in;
    const size_t at = 48000;
    for (size_t pos = 0; pos < in.size(); pos += 16) {
        if (pos == at) { p.extraWow = 1.0f; t.setParams(p); }
        t.process(l.data() + pos, r.data() + pos, 16);
    }
    const auto c = centsTrack(l, 1.0, 1.3);
    INFO("first 300 ms " << minOf(c) << " .. " << maxOf(c));
    CHECK(std::max(maxOf(c), -minOf(c)) >= 20.0);
}

TEST_CASE("age_one_from_silence_is_fully_worn_from_the_first_note") {
    // Age 1 is set while nothing sounds; a note 100 ms later already shows the full wow.
    auto e = makeEngine({{ParamId::age, 0.0f},        {ParamId::master_gain, 0.0f},   {ParamId::osc1_saw, 0.0f},
                         {ParamId::osc1_sub, 0.0f},   {ParamId::osc2_wave, 3.0f},     {ParamId::osc2_level, 1.0f},
                         {ParamId::osc2_fine, 0.0f},  {ParamId::drift, 0.0f},         {ParamId::voice_variance, 0.0f},
                         {ParamId::cutoff, 20000.0f}, {ParamId::resonance, 0.0f},     {ParamId::filter_drive, 0.0f},
                         {ParamId::filter_env, 0.0f}, {ParamId::key_track, 0.0f},     {ParamId::aenv_attack, 0.001f},
                         {ParamId::aenv_sustain, 1.0f}, {ParamId::tape_wow, 1.0f},    {ParamId::tape_flutter, 0.0f},
                         {ParamId::tape_drift, 0.0f}, {ParamId::tape_sag, 0.0f},      {ParamId::tape_dropouts, 0.0f},
                         {ParamId::tape_drive, 0.0f}, {ParamId::tape_bump, 0.0f},     {ParamId::tape_hf_loss, 0.0f},
                         {ParamId::tape_azimuth, 0.0f}, {ParamId::tape_print, 0.0f},  {ParamId::hiss, 0.0f},
                         {ParamId::hum, 0.0f}});
    std::vector<float> l1, r1, l2, r2;
    renderEngine(*e, 0.2, l1, r1);
    e->setParam(ParamId::age, 1.0f);
    renderEngine(*e, 0.1, l2, r2);
    std::vector<float> l3, r3;
    renderEngine(*e, 4.0, l3, r3, {{0.0, noteOn(83, 100)}});   // B5, 987.8 Hz
    // Pitch relative to the note, 10 ms windows over the first 3 s of the note.
    std::vector<double> c;
    for (size_t s = 4800; s + 480 <= 3 * 48000; s += 480) c.push_back(1200.0 * std::log2(windowHz(l3, s, 480) / 987.7666));
    INFO("first 3 s " << minOf(c) << " .. " << maxOf(c));
    CHECK(maxOf(c) >= 40.0);
    CHECK(minOf(c) <= -40.0);
}

TEST_CASE("centre_snaps_to_target_when_the_input_is_silent") {
    // Latency (centre delay) at Age 0, the default Age 0.4 and Age 1 with every wear depth at 1.0.
    TapeMachine t;
    t.prepare(kSr, 512);
    t.reseed(0, 0);
    t.setParams(cleanParams());
    std::vector<float> a(4800, 0.0f), b(4800, 0.0f);
    t.process(a.data(), b.data(), 4800);
    CHECK(t.centreDelayMs() == doctest::Approx(1.5f).epsilon(0.01));
    TapeParams p = cleanParams();
    p.wow = 1.0f; p.flutter = 1.0f; p.drift = 1.0f; p.sag = 1.0f;
    t.setParams(p);
    for (int k = 0; k < 4; ++k) t.process(a.data(), b.data(), 4800);   // 400 ms of silence
    INFO("age-1 centre " << t.centreDelayMs() << " ms");
    CHECK(t.centreDelayMs() == doctest::Approx(81.7f).epsilon(0.02));   // 1.5 + 20 + 0.2 + 60
}
