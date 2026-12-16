// Task 16: VHS-style tracking errors, the tape stop, and the long extreme run.
#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

#include "fx/tapestop.h"
#include "fx/tracking.h"
#include "fx_off.h"
#include "tapedream/engine.h"
#include "test_util.h"

using namespace td;

namespace {

constexpr float kSr = 48000.0f;
constexpr double kPi = 3.14159265358979323846;

std::vector<float> sine(double hz, double seconds, float amp = 0.5f) {
    std::vector<float> x(static_cast<size_t>(seconds * kSr));
    for (size_t i = 0; i < x.size(); ++i) x[i] = amp * static_cast<float>(std::sin(2.0 * kPi * hz * static_cast<double>(i) / kSr));
    return x;
}

// A broadband test signal that is not periodic over the lag range (sum of unrelated sines).
std::vector<float> busy(double seconds) {
    std::vector<float> x(static_cast<size_t>(seconds * kSr));
    for (size_t i = 0; i < x.size(); ++i) {
        const double t = static_cast<double>(i) / kSr;
        x[i] = 0.2f * static_cast<float>(std::sin(2.0 * kPi * 220.0 * t) + std::sin(2.0 * kPi * 331.7 * t + 1.0) +
                                         0.7 * std::sin(2.0 * kPi * 1234.5 * t) + 0.5 * std::sin(2.0 * kPi * 3721.0 * t + 2.0));
    }
    return x;
}

// Runs the tracking stage on a mono signal copied to both channels, setting the control values on the grid.
long trackingBursts(float tracking, float drift, double seconds, std::uint32_t seed = 0, std::vector<float>* outL = nullptr) {
    TrackingErrors t;
    t.prepare(kSr);
    t.reseed(seed, 0);
    t.reset();
    const size_t total = static_cast<size_t>(seconds * kSr);
    std::vector<float> l(16, 0.0f), r(16, 0.0f);
    if (outL) outL->clear();
    for (size_t pos = 0; pos < total; pos += 16) {
        t.setParams(tracking, drift);
        for (int i = 0; i < 16; ++i) { l[static_cast<size_t>(i)] = 0.1f * static_cast<float>(std::sin(0.05 * static_cast<double>(pos + static_cast<size_t>(i)))); r[static_cast<size_t>(i)] = l[static_cast<size_t>(i)]; }
        t.process(l.data(), r.data(), 16);
        if (outL) outL->insert(outL->end(), l.begin(), l.end());
    }
    return t.burstCount();
}

// Runs the tape stop over `in` (mono, both channels), held in [heldFrom, heldTo) samples.
std::vector<float> runStop(const std::vector<float>& in, size_t heldFrom, size_t heldTo, float stopT = 1.2f, float startT = 0.6f,
                           std::vector<float>* speeds = nullptr) {
    TapeStop s;
    s.prepare(kSr);
    s.setTimes(stopT, startT);
    std::vector<float> l = in, r = in;
    if (speeds) speeds->assign(in.size(), 1.0f);
    for (size_t pos = 0; pos < in.size(); pos += 16) {
        s.setHeld(pos >= heldFrom && pos < heldTo);
        s.tick();
        const int n = static_cast<int>(std::min<size_t>(16, in.size() - pos));
        s.process(l.data() + pos, r.data() + pos, n);
        if (speeds) for (int i = 0; i < n; ++i) (*speeds)[pos + static_cast<size_t>(i)] = s.speed();
    }
    return l;
}

struct Change { ParamId id; float value; };

std::unique_ptr<Engine> makeEngine(std::initializer_list<Change> changes, int maxBlock = 512) {
    auto e = std::make_unique<Engine>();
    e->prepare(48000.0, maxBlock);
    tdtest::fxOff(*e);
    for (const auto& c : changes) e->setParam(c.id, c.value);
    e->reset();
    return e;
}

Event noteOn(int note) { return Event{0, EventType::NoteOn, 0, static_cast<uint8_t>(note), 100, 0.0f}; }
Event cc(int number, int value, int offset = 0) { return Event{offset, EventType::ControlChange, 0, static_cast<uint8_t>(number), static_cast<uint8_t>(value), 0.0f}; }

double rmsDb(const std::vector<float>& x, size_t from, size_t to) {
    double s = 0.0;
    for (size_t i = from; i < to; ++i) s += static_cast<double>(x[i]) * x[i];
    return 20.0 * std::log10(std::sqrt(s / static_cast<double>(to - from)) + 1e-30);
}

}  // namespace

TEST_CASE("tracking_centre_is_clean") {
    // Tracking 0 and Drift 0: no event, no latency, and the output equals the bypassed stage bit for bit.
    CHECK(trackingBursts(0.0f, 0.0f, 10.0) == 0);
    std::vector<float> withStage, bypassed;
    for (int pass = 0; pass < 2; ++pass) {
        auto e = makeEngine({{ParamId::age, 1.0f}, {ParamId::tracking, 0.0f}, {ParamId::tracking_drift, 0.0f}});
        e->setTrackingBypassForTest(pass == 1);
        const std::vector<Event> ev = {noteOn(48), noteOn(60), noteOn(67)};
        std::vector<float>& out = pass == 0 ? withStage : bypassed;
        out.assign(48000 * 3, 0.0f);
        std::vector<float> r(out.size());
        e->process(out.data(), r.data(), 512, ev.data(), 3);
        for (size_t pos = 512; pos < out.size(); pos += 512)
            e->process(out.data() + pos, r.data() + pos, static_cast<int>(std::min<size_t>(512, out.size() - pos)), nullptr, 0);
        CHECK(e->trackingBurstCount() == 0);
    }
    CHECK(rmsDb(withStage, 24000, 48000) > -60.0);
    CHECK(std::memcmp(withStage.data(), bypassed.data(), withStage.size() * sizeof(float)) == 0);
}

TEST_CASE("tracking_errors_scale_with_offset") {
    const long low = trackingBursts(0.3f, 0.0f, 20.0);
    const long high = trackingBursts(0.9f, 0.0f, 20.0);
    INFO("bursts at 0.3: " << low << ", at 0.9: " << high);
    CHECK(low > 0);
    CHECK(high > low);
    // The sign of the offset does not matter (m = |tracking|).
    CHECK(trackingBursts(-0.9f, 0.0f, 20.0) == high);
    // Below the 0.03 threshold nothing happens.
    CHECK(trackingBursts(0.02f, 0.0f, 20.0) == 0);
}

TEST_CASE("tracking_drift_causes_errors_at_centre") {
    auto e = makeEngine({{ParamId::tracking, 0.0f}, {ParamId::tracking_drift, 1.0f}, {ParamId::age, 1.0f}});
    const std::vector<Event> ev = {noteOn(48), noteOn(55)};
    std::vector<float> l(512), r(512);
    e->process(l.data(), r.data(), 512, ev.data(), 2);
    for (int b = 1; b < 60 * 48000 / 512; ++b) e->process(l.data(), r.data(), 512, nullptr, 0);
    CHECK(e->trackingBurstCount() >= 1);
}

TEST_CASE("tracking_buzz_is_bright_and_bounded") {
    std::vector<float> out;
    const long bursts = trackingBursts(1.0f, 0.0f, 5.0, 0, &out);
    CHECK(bursts > 20);
    float peak = 0.0f;
    for (float v : out) { CHECK(std::isfinite(v)); peak = std::max(peak, std::fabs(v)); }
    CHECK(peak < 4.0f);
}

TEST_CASE("tape_stop_pitch_falls") {
    const size_t press = 24000;   // 0.5 s
    const auto in = sine(1000.0, 4.0);
    const auto out = runStop(in, press, in.size());   // held to the end
    // Rising zero crossings: frequency of each cycle from the interval to the previous one.
    std::vector<double> at, hz;
    for (size_t i = press + 1; i < out.size(); ++i)
        if (out[i - 1] <= 0.0f && out[i] > 0.0f) {
            const double t = static_cast<double>(i - 1) + static_cast<double>(-out[i - 1]) / static_cast<double>(out[i] - out[i - 1]);
            if (!at.empty()) hz.push_back(static_cast<double>(kSr) / (t - at.back()));
            at.push_back(t);
        }
    REQUIRE(hz.size() > 50);
    // Smoothed (5 cycles) frequency never rises, and falls below 50 Hz.
    std::vector<double> sm;
    for (size_t k = 0; k + 5 <= hz.size(); ++k) sm.push_back((hz[k] + hz[k + 1] + hz[k + 2] + hz[k + 3] + hz[k + 4]) / 5.0);
    for (size_t k = 1; k < sm.size(); ++k) CHECK(sm[k] <= sm[k - 1] * 1.02);
    CHECK(sm.front() > 900.0);
    CHECK(hz.back() < 50.0);
    // Silent within tape_stop_time +- 5 % of the press.
    size_t lastLoud = 0;
    for (size_t i = press; i < out.size(); ++i) if (std::fabs(out[i]) > 1e-3f) lastLoud = i;
    const double stopSeconds = static_cast<double>(lastLoud - press) / kSr;
    INFO("silent after " << stopSeconds << " s");
    CHECK(stopSeconds > 1.2 * 0.95);
    CHECK(stopSeconds < 1.2 * 1.05);
    for (size_t i = lastLoud + 2000; i < out.size(); ++i) CHECK(out[i] == 0.0f);
}

TEST_CASE("tape_stop_recovers_without_latency") {
    const auto in = busy(6.0);
    // Stop at 0.5 s, held 0.8 s past the standstill (1.2 + 0.8 s), then released: spin-up 0.6 s + 40 ms crossfade.
    const size_t press = 24000, release = press + static_cast<size_t>(2.0 * kSr);
    std::vector<float> speeds;
    const auto out = runStop(in, press, release, 1.2f, 0.6f, &speeds);
    const size_t settled = release + static_cast<size_t>((0.6 + 0.04 + 0.01) * kSr);
    REQUIRE(settled + 8192 < in.size());
    CHECK(speeds[settled] == 1.0f);
    // Cross-correlation of the recovered output with the un-stopped signal peaks at lag 0.
    double best = -1e30;
    int bestLag = 0;
    for (int lag = -64; lag <= 64; ++lag) {
        double acc = 0.0;
        for (size_t i = settled + 100; i < settled + 8192; ++i) acc += static_cast<double>(out[i]) * static_cast<double>(in[static_cast<size_t>(static_cast<long>(i) + lag)]);
        if (acc > best) { best = acc; bestLag = lag; }
    }
    CHECK(bestLag == 0);
    for (size_t i = settled; i < in.size(); ++i) CHECK(out[i] == in[i]);
    // Before the first press the stage is a bit-exact pass-through.
    for (size_t i = 0; i < press; ++i) CHECK(out[i] == in[i]);
}

TEST_CASE("tape_stop_no_clicks") {
    for (double hz : {200.0, 1000.0}) {
        const auto in = sine(hz, 6.0);
        // Two stops, the second released early (mid-stop re-start) and one held to standstill.
        const size_t a = 24000, b = a + static_cast<size_t>(0.5 * kSr), c = a + static_cast<size_t>(3.0 * kSr), d = c + static_cast<size_t>(0.4 * kSr);
        std::vector<float> l = in;
        TapeStop s;
        s.prepare(kSr);
        s.setTimes(1.2f, 0.6f);
        float prev = 0.0f, maxStep = 0.0f, peak = 0.0f;
        const double limit = 2.0 * kPi * hz / static_cast<double>(kSr) * 0.5 * 1.1 + 0.002;
        std::vector<float> r = in;
        for (size_t pos = 0; pos < in.size(); pos += 16) {
            s.setHeld((pos >= a && pos < b) || (pos >= c && pos < d));
            s.tick();
            s.process(l.data() + pos, r.data() + pos, 16);
            for (size_t i = pos; i < pos + 16; ++i) {
                if (i > 0) maxStep = std::max(maxStep, std::fabs(l[i] - prev));
                prev = l[i];
                peak = std::max(peak, std::fabs(l[i]));
            }
        }
        INFO("frequency " << hz << ": largest step " << maxStep << ", limit " << limit);
        CHECK(maxStep <= limit);
        CHECK(peak <= 0.5f + 1e-4f);
    }
}

TEST_CASE("cc80_triggers_stop") {
    auto e = makeEngine({{ParamId::age, 0.0f}, {ParamId::hiss, 0.0f}, {ParamId::hum, 0.0f}, {ParamId::aenv_sustain, 1.0f}});
    const std::vector<float> none;
    std::vector<float> l(512), r(512);
    std::vector<float> all;
    const size_t total = 48000 * 7;
    all.reserve(total);
    const std::vector<Event> start = {noteOn(48), noteOn(60), noteOn(67)};
    bool pressed = false, released = false;
    float minSpeed = 1.0f;
    for (size_t pos = 0; pos < total; pos += 512) {
        std::vector<Event> ev;
        if (pos == 0) ev = start;
        if (!pressed && pos >= 48000) { ev.push_back(cc(80, 127)); pressed = true; }
        if (!released && pos >= 48000 * 4) { ev.push_back(cc(80, 0)); released = true; }
        e->process(l.data(), r.data(), 512, ev.data(), static_cast<int>(ev.size()));
        all.insert(all.end(), l.begin(), l.end());
        minSpeed = std::min(minSpeed, e->tapeStopSpeed());
        if (pos >= 48000 * 3 && pos < 48000 * 3 + 512) CHECK(e->tapeStopSpeed() == 0.0f);   // 2 s after the press: standstill (stop time 1.2 s); pos is a multiple of 512, so 144000 itself is never visited
    }
    CHECK(minSpeed == 0.0f);
    CHECK(rmsDb(all, 24000, 48000) > -50.0);                        // playing before the press
    CHECK(rmsDb(all, 48000 * 5 / 2, 48000 * 4) < -90.0);            // silent at standstill
    CHECK(rmsDb(all, 48000 * 6, 48000 * 7) > -50.0);                // recovered after the release
    CHECK(e->tapeStopSpeed() == 1.0f);
}

TEST_CASE("tape_stop_hiss_follows_speed_but_hum_does_not") {
    auto noiseDb = [](float hiss, float hum, float speed) {
        NoiseFloor n;
        n.prepare(kSr);
        NoiseParams p;
        p.hiss = hiss;
        p.hum = hum;
        n.setParams(p);
        std::vector<float> l(48000, 0.0f), r(48000, 0.0f);
        n.process(l.data(), r.data(), 48000, speed, false);
        return rmsDb(l, 8000, 48000);
    };
    CHECK(noiseDb(1.0f, 0.0f, 0.25f) < noiseDb(1.0f, 0.0f, 1.0f) - 5.0);
    CHECK(noiseDb(1.0f, 0.0f, 0.0f) < -120.0);
    CHECK(std::fabs(noiseDb(0.0f, 1.0f, 0.1f) - noiseDb(0.0f, 1.0f, 1.0f)) < 0.01);
}

// Task 21 (Task 16's deferred tests): the hysteresis band, the 150 ms ramp and the stop-press latch.
namespace {

// Runs the tracking stage over `seconds` of `in` starting at `from`, setting tracking on every grid tick; returns the
// stage's error meter at the end of the segment and whether the output differs from the input anywhere in [checkFrom, end).
struct Segment { float errorNow; bool changed; };
Segment trackingSegment(TrackingErrors& t, const std::vector<float>& in, size_t from, double seconds, float tracking, size_t checkFrom) {
    const size_t end = from + static_cast<size_t>(seconds * kSr);
    std::vector<float> l(16), r(16);
    bool changed = false;
    for (size_t pos = from; pos < end; pos += 16) {
        t.setParams(tracking, 0.0f);
        for (size_t i = 0; i < 16; ++i) l[i] = r[i] = in[(pos + i) % in.size()];
        t.process(l.data(), r.data(), 16);
        if (pos >= checkFrom)
            for (size_t i = 0; i < 16; ++i)
                if (l[i] != in[(pos + i) % in.size()] || r[i] != in[(pos + i) % in.size()]) changed = true;
    }
    return {t.errorNow(), changed};
}

}  // namespace

TEST_CASE("tracking_hysteresis_band_engages_at_0_03_and_releases_below_0_02") {
    const auto in = busy(2.0);
    TrackingErrors t;
    t.prepare(kSr);
    t.reseed(0, 0);
    t.reset();
    size_t at = 0;
    // 0.025 from rest is below the engage threshold: a bit-exact pass-through.
    CHECK_FALSE(trackingSegment(t, in, at, 1.0, 0.025f, at).changed);
    at += 48000;
    // Just above 0.03 engages (after the 150 ms ramp the stage is audibly on).
    CHECK(trackingSegment(t, in, at, 1.0, 0.032f, at + 12000).changed);
    at += 48000;
    // Back inside the band (0.025: between 0.02 and 0.03) it stays engaged.
    CHECK(trackingSegment(t, in, at, 1.0, 0.025f, at + 12000).changed);
    at += 48000;
    CHECK(trackingSegment(t, in, at, 1.0, 0.021f, at + 12000).changed);
    at += 48000;
    // Below 0.02 it lets go and, after the ramp, is a bit-exact pass-through again.
    CHECK_FALSE(trackingSegment(t, in, at, 1.0, 0.019f, at + 12000).changed);
    at += 48000;
    // And the band holds from this side too: 0.025 does not re-engage it.
    CHECK_FALSE(trackingSegment(t, in, at, 1.0, 0.025f, at).changed);
}

TEST_CASE("tracking_engages_and_releases_over_150_ms") {
    const auto in = busy(1.0);
    // The error meter is m x engage: read the ramp back from it. 0.04 is far above the engage threshold and far below the
    // head-switch probability (m^2), so no buzz burst adds to the meter in the first quarter second.
    TrackingErrors t;
    t.prepare(kSr);
    t.reseed(0, 0);
    t.reset();
    const float m = 0.04f;
    // One grid cell is 16 samples; compare at whole cells.
    auto engageAfter = [&](double seconds) {
        TrackingErrors u;
        u.prepare(kSr);
        u.reseed(0, 0);
        u.reset();
        return trackingSegment(u, in, 0, seconds, m, 1 << 30).errorNow / m;
    };
    CHECK(engageAfter(0.0375) == doctest::Approx(0.25f).epsilon(0.02));
    CHECK(engageAfter(0.075) == doctest::Approx(0.5f).epsilon(0.02));
    CHECK(engageAfter(0.1125) == doctest::Approx(0.75f).epsilon(0.02));
    CHECK(engageAfter(0.1503) == doctest::Approx(1.0f).epsilon(0.02));
    CHECK(engageAfter(0.4) == doctest::Approx(1.0f).epsilon(0.001));
    // Release: fully engaged, then below the disengage threshold, it falls to 0 over the same 150 ms.
    const float low = 0.015f;
    auto releaseAfter = [&](double seconds) {
        TrackingErrors u;
        u.prepare(kSr);
        u.reseed(0, 0);
        u.reset();
        trackingSegment(u, in, 0, 0.5, m, 1 << 30);
        return trackingSegment(u, in, 0, seconds, low, 1 << 30).errorNow / low;
    };
    CHECK(releaseAfter(0.075) == doctest::Approx(0.5f).epsilon(0.02));
    CHECK(releaseAfter(0.1503) < 0.01f);
}

TEST_CASE("tape_stop_press_during_the_crossfade_is_latched") {
    const auto in = busy(8.0);
    auto run = [&](bool pressDuringCrossfade) {
        TapeStop s;
        s.prepare(kSr);
        s.setTimes(1.2f, 0.6f);
        std::vector<float> l = in, r = in;
        const size_t press = 24000, release = press + static_cast<size_t>(2.0 * kSr);
        long crossfadeStartTick = -1;
        long pulseTick = -1;
        float minSpeedAfter = 1.0f;
        bool crossfadeSeen = false;
        for (size_t pos = 0, tick = 0; pos < in.size(); pos += 16, ++tick) {
            bool held = pos >= press && pos < release;
            // The crossfade starts the tick the speed is back at 1 while the stage is still active: press for one tick,
            // five ticks in, and let go again before the crossfade (120 ticks) is over.
            if (crossfadeStartTick >= 0 && pressDuringCrossfade && static_cast<long>(tick) == crossfadeStartTick + 5) { held = true; pulseTick = static_cast<long>(tick); }
            s.setHeld(held);
            s.tick();
            if (pos >= release && crossfadeStartTick < 0 && s.speed() == 1.0f && s.active()) { crossfadeStartTick = static_cast<long>(tick); crossfadeSeen = true; }
            s.process(l.data() + pos, r.data() + pos, 16);
            if (crossfadeSeen && static_cast<long>(tick) > crossfadeStartTick + 100) minSpeedAfter = std::min(minSpeedAfter, s.speed());
        }
        CHECK(crossfadeSeen);
        if (pressDuringCrossfade) CHECK(pulseTick > 0);
        return minSpeedAfter;
    };
    CHECK(run(false) == 1.0f);   // nothing pressed: the tape stays at speed
    // A press during the 40 ms crossfade is not lost: when the crossfade ends the stop starts for the one tick it was held
    // (the speed dips by one 16-sample step of the 1.2 s stop curve, to 0.99956, then recovers). Without the latch it is
    // exactly 1 throughout.
    CHECK(run(true) < 0.9999f);
}

TEST_CASE("long_run_extremes") {
    // Review Focus 1: ten minutes at every extreme, a held chord, the reverb frozen. Finite, never above -0.25 dBFS, and
    // the last minutes cost (CPU time, medians of three) no more than 1.5x the first (nothing accumulates).
    auto e = makeEngine({{ParamId::resonance, 1.0f},     {ParamId::echo_feedback, 1.1f}, {ParamId::reverb_freeze, 1.0f},
                         {ParamId::reverb_shimmer, 1.0f}, {ParamId::echo_mix, 0.5f},      {ParamId::reverb_mix, 0.6f},
                         {ParamId::chorus_mode, 3.0f},    {ParamId::age, 1.0f},           {ParamId::tracking, 1.0f},
                         {ParamId::tape_drive, 1.0f},     {ParamId::tape_bump, 1.0f},     {ParamId::tape_hf_loss, 1.0f},
                         {ParamId::tape_wow, 1.0f},       {ParamId::tape_flutter, 1.0f},  {ParamId::tape_drift, 1.0f},
                         {ParamId::tape_sag, 1.0f},       {ParamId::tape_dropouts, 1.0f}, {ParamId::tape_dropout_depth, 1.0f},
                         {ParamId::tape_azimuth, 1.0f},   {ParamId::tape_print, 1.0f},    {ParamId::tape_generations, 6.0f},
                         {ParamId::hiss, 1.0f},           {ParamId::hum, 1.0f},           {ParamId::crackle, 1.0f},
                         {ParamId::rumble, 1.0f},         {ParamId::master_gain, 6.0f}});
    // The reverb freeze is momentary: reset() releases it, so it is held here, after the reset, and checked.
    e->setParam(ParamId::reverb_freeze, 1.0f);
    REQUIRE(e->getParam(ParamId::reverb_freeze) == 1.0f);
    const int block = 512;
    const int blocksPerMinute = 60 * 48000 / block;
    std::vector<float> l(block), r(block);
    const std::vector<Event> chord = {noteOn(36), noteOn(48), noteOn(55), noteOn(60), noteOn(64), noteOn(67), noteOn(72)};
    std::vector<double> minutes;   // CPU seconds of this thread per minute of audio (not wall-clock)
    float peak = 0.0f;
    bool finite = true;
    for (int minute = 0; minute < 10; ++minute) {
        const double t0 = tdtest::threadCpuSeconds();
        for (int b = 0; b < blocksPerMinute; ++b) {
            if (minute == 0 && b == 0) e->process(l.data(), r.data(), block, chord.data(), static_cast<int>(chord.size()));
            else e->process(l.data(), r.data(), block, nullptr, 0);
            for (int i = 0; i < block; ++i) {
                const float a = std::fabs(l[static_cast<size_t>(i)]), c = std::fabs(r[static_cast<size_t>(i)]);
                if (!std::isfinite(a) || !std::isfinite(c)) finite = false;
                peak = std::max(peak, std::max(a, c));
            }
        }
        minutes.push_back(tdtest::threadCpuSeconds() - t0);
    }
    auto median3 = [&](size_t from) { std::vector<double> m(minutes.begin() + static_cast<long>(from), minutes.begin() + static_cast<long>(from) + 3); std::sort(m.begin(), m.end()); return m[1]; };
    const double firstMinutes = median3(0), lastMinutes = median3(7);
    INFO("first minutes " << firstMinutes << " s, last minutes " << lastMinutes << " s, peak " << peak);
    CHECK(e->getParam(ParamId::reverb_freeze) == 1.0f);
    CHECK(finite);
    CHECK(peak <= 0.9716f);   // -0.25 dBFS
    CHECK(peak > 0.01f);
    CHECK(lastMinutes <= 1.5 * firstMinutes);
}
