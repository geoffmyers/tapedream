#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <vector>

#include "dsp/math.h"
#include "dsp/rng.h"
#include "voice/envelope.h"
#include "voice/ladder.h"
#include "voice/voice.h"

using namespace td;

namespace {

// RMS gain of the ladder for a sine at `hz` (after a settling second), amplitude kept small so
// the tanh stays in its linear region.
double ladderGain(float cutoff, float hz, float sr = 48000.0f) {
    Ladder f;
    f.prepare(sr);
    f.set(cutoff, 0.0f, 0.0f);
    const float amp = 0.01f;
    double acc = 0.0;
    const int total = static_cast<int>(2.0f * sr), settle = static_cast<int>(sr);
    for (int i = 0; i < total; ++i) {
        const float x = amp * fastSin2Pi(hz * static_cast<float>(i) / sr);
        const float y = f.process(x);
        if (i >= settle) acc += static_cast<double>(y) * y;
    }
    return std::sqrt(acc / (total - settle)) / (amp * 0.70710678);
}

double db(double g) { return 20.0 * std::log10(g); }

}  // namespace

TEST_CASE("ladder_lowpass_slope") {
    const double pass = ladderGain(1000.0f, 100.0f);
    CHECK(db(pass) > -0.5);
    CHECK(db(ladderGain(1000.0f, 4000.0f)) - db(pass) <= -22.0);
    CHECK(db(ladderGain(1000.0f, 8000.0f)) - db(pass) <= -44.0);
}

TEST_CASE("ladder_self_oscillates") {
    Ladder f;
    f.prepare(48000.0f);
    f.set(1000.0f, 1.0f, 0.0f);
    std::vector<float> y(96000);
    for (int i = 0; i < 96000; ++i) y[static_cast<size_t>(i)] = f.process(i == 0 ? 1.0f : 0.0f);
    float peak = 0.0f;
    for (float v : y) { REQUIRE(std::isfinite(v)); peak = std::max(peak, std::fabs(v)); }
    CHECK(peak <= 1.5f);
    // Sustained: the last half second is still a clear sine at 1 kHz (rising zero crossings).
    double sq = 0.0;
    std::vector<double> t;
    for (int i = 48000; i < 96000; ++i) {
        const float a = y[static_cast<size_t>(i) - 1], b = y[static_cast<size_t>(i)];
        sq += static_cast<double>(b) * b;
        if (a <= 0.0f && b > 0.0f) t.push_back(i - 1 + static_cast<double>(-a) / static_cast<double>(b - a));
    }
    CHECK(std::sqrt(sq / 48000.0) > 0.05);
    REQUIRE(t.size() > 10);
    const double hz = 48000.0 * static_cast<double>(t.size() - 1) / (t.back() - t.front());
    CHECK(std::fabs(hz - 1000.0) < 30.0);
}

TEST_CASE("ladder_stable_all_settings") {
    for (float cutoff : {20.0f, 200.0f, 2000.0f, 10000.0f, 21600.0f})
        for (float res : {0.0f, 0.5f, 1.0f})
            for (float drive : {0.0f, 0.5f, 1.0f}) {
                Ladder f;
                f.prepare(48000.0f);
                f.set(cutoff, res, drive);
                RandomStream rs(3);
                rs.reseed(1, 0);
                float peak = 0.0f;
                bool finite = true;
                for (int i = 0; i < 96000; ++i) {
                    const float y = f.process(rs.nextUniform() * 2.0f - 1.0f);
                    finite = finite && std::isfinite(y);
                    peak = std::max(peak, std::fabs(y));
                }
                INFO("cutoff " << cutoff << " res " << res << " drive " << drive);
                CHECK(finite);
                CHECK(peak < 4.0f);
            }
}

TEST_CASE("envelope_timing") {
    const float sr = 48000.0f;
    {
        Envelope e;
        e.prepare(sr);
        e.setADSR(0.1f, 0.2f, 1.0f, 1.0f);
        e.gate(true, 1.0f);
        int reached = -1;
        for (int i = 0; i < 48000 && reached < 0; ++i)
            if (e.next() >= 1.0f) reached = i + 1;
        CHECK(std::fabs(reached / sr - 0.1f) < 0.005f);
        // Sustain 1: it holds at 1, then a 1 s release is 40 dB down after 1 s.
        for (int i = 0; i < 24000; ++i) CHECK(e.next() == 1.0f);
        e.gate(false);
        int down = -1;
        for (int i = 0; i < 96000 && down < 0; ++i)
            if (e.next() <= 0.01f) down = i + 1;
        CHECK(std::fabs(down / sr - 1.0f) < 0.1f);
        int idleAt = -1;
        for (int i = 0; i < 240000 && idleAt < 0; ++i) { e.next(); if (e.idle()) idleAt = i; }
        CHECK(idleAt > 0);
        CHECK(e.next() == 0.0f);
    }
    {   // decay lands within 1 % of the distance to sustain at `decay`
        Envelope e;
        e.prepare(sr);
        e.setADSR(0.001f, 0.2f, 0.4f, 0.5f);
        e.gate(true);
        while (e.next() < 1.0f) {}
        float v = 1.0f;
        for (int i = 0; i < 9600; ++i) v = e.next();
        CHECK(std::fabs(v - 0.4f) <= 0.01f * 0.6f * 1.1f);
        for (int i = 0; i < 480; ++i) v = e.next();   // 10 ms earlier it was not there yet
        CHECK(v >= 0.4f);
    }
}

TEST_CASE("envelope_retrigger_no_click") {
    Envelope e;
    e.prepare(48000.0f);
    e.setADSR(0.01f, 0.3f, 0.7f, 0.5f);
    e.gate(true);
    float prev = 0.0f, maxStep = 0.0f;
    auto run = [&](int n) {
        for (int i = 0; i < n; ++i) {
            const float v = e.next();
            maxStep = std::max(maxStep, std::fabs(v - prev));
            prev = v;
        }
    };
    run(4800);
    e.gate(false);
    run(2400);               // mid release
    CHECK(prev > 0.1f);
    e.gate(true);            // retrigger while releasing
    run(4800);
    CHECK(maxStep < 0.01f);
}

namespace {
VoiceParams openParams() {
    VoiceParams p;
    p.osc1Saw = 0.0f; p.osc1Pulse = 0.0f; p.osc1Sub = 0.0f;
    p.osc2Wave = OscWave::Sine; p.osc2Level = 1.0f; p.osc2Fine = 0.0f;
    p.drift = 0.0f; p.voiceVariance = 0.0f;
    p.cutoff = 20000.0f; p.resonance = 0.0f; p.filterDrive = 0.0f; p.filterEnv = 0.0f;
    p.keyTrack = 0.0f; p.filterVelocity = 0.0f; p.aftertouchCutoff = 0.0f;
    p.aenvAttack = 0.001f; p.aenvDecay = 0.1f; p.aenvSustain = 1.0f; p.aenvRelease = 0.1f;
    p.ampVelocity = 0.0f;
    return p;
}

void renderN(Voice& v, std::vector<float>& out, int n, const VoiceParams& p) {
    std::vector<float> r(static_cast<size_t>(n), 0.0f);
    out.assign(static_cast<size_t>(n), 0.0f);
    for (int pos = 0; pos < n; pos += 16) {
        const int seg = std::min(16, n - pos);
        v.render(out.data() + pos, r.data() + pos, seg, p);
    }
}

float peakOf(const std::vector<float>& x, size_t from, size_t to) {
    float m = 0.0f;
    for (size_t i = from; i < to && i < x.size(); ++i) m = std::max(m, std::fabs(x[i]));
    return m;
}
}  // namespace

TEST_CASE("voice_release_follows_amp_envelope_and_goes_idle") {
    Voice v;
    v.prepare(48000.0, 0);
    v.noteOn(69, 127.0f);
    VoiceParams p = openParams();
    std::vector<float> out;
    renderN(v, out, 4800, p);
    CHECK(peakOf(out, 2400, 4800) > 0.15f);
    v.noteOff();
    renderN(v, out, 480, p);                  // 10 ms into a 100 ms release
    CHECK_FALSE(v.isIdle());
    CHECK(peakOf(out, 0, 480) > 0.1f);
    renderN(v, out, 24000, p);
    CHECK(v.isIdle());
}

TEST_CASE("voice_steal_fade_is_independent_of_envelope") {
    Voice v;
    v.prepare(48000.0, 0);
    v.noteOn(69, 127.0f);
    VoiceParams p = openParams();
    p.aenvRelease = 10.0f;
    std::vector<float> out;
    renderN(v, out, 4800, p);
    v.noteOff();                              // 10 s release...
    renderN(v, out, 480, p);
    v.startFadeOut(2.0f);                     // ...but a steal still takes 2 ms
    CHECK(v.fadeSamplesLeft() == 96);
    renderN(v, out, 96, p);
    CHECK(v.isIdle());
}

TEST_CASE("velocity_scales_amplitude_by_amp_velocity") {
    VoiceParams p = openParams();
    auto level = [&](float vel, float amount) {
        Voice v;
        v.prepare(48000.0, 0);
        v.noteOn(69, vel);
        VoiceParams q = p;
        q.ampVelocity = amount;
        std::vector<float> out;
        renderN(v, out, 4800, q);
        return peakOf(out, 2400, 4800);
    };
    CHECK(std::fabs(level(32.0f, 0.0f) - level(127.0f, 0.0f)) < 1e-4f);
    CHECK(std::fabs(level(63.5f, 1.0f) / level(127.0f, 1.0f) - 0.5f) < 0.01f);
    CHECK(std::fabs(level(63.5f, 0.5f) / level(127.0f, 0.5f) - 0.75f) < 0.01f);
}

TEST_CASE("filter_cutoff_envelope_keytrack_and_variance_apply") {
    // A saw through a low cutoff is much quieter than through an open one; a filter envelope
    // that opens the filter makes the attack brighter than the settled sound.
    auto rms = [](const std::vector<float>& x, size_t from, size_t to) {
        double a = 0.0;
        for (size_t i = from; i < to; ++i) a += static_cast<double>(x[i]) * x[i];
        return std::sqrt(a / static_cast<double>(to - from));
    };
    auto render = [&](VoiceParams p, int note, int variationVoice) {
        p.gridNow = static_cast<std::uint64_t>(variationVoice);   // a note's draws are keyed by where it starts, not its slot
        Voice v;
        v.prepare(48000.0, variationVoice);
        v.noteOn(note, 127.0f);
        std::vector<float> out;
        renderN(v, out, 9600, p);
        return out;
    };
    VoiceParams p = openParams();
    p.osc1Saw = 1.0f; p.osc2Level = 0.0f;
    const auto open = render(p, 81, 0);
    p.cutoff = 300.0f;
    const auto closed = render(p, 81, 0);
    CHECK(rms(closed, 4800, 9600) < 0.5 * rms(open, 4800, 9600));
    // Key tracking: +1 raises the cutoff with the note, so a high note gets through more.
    VoiceParams kt = p;
    kt.keyTrack = 1.0f;
    CHECK(rms(render(kt, 81, 0), 4800, 9600) > 1.5 * rms(closed, 4800, 9600));
    // Filter envelope: opens the filter at the attack, decaying back to a closed sustain.
    VoiceParams fe = p;
    fe.filterEnv = 1.0f; fe.fenvAttack = 0.001f; fe.fenvDecay = 0.05f; fe.fenvSustain = 0.0f; fe.fenvRelease = 0.1f;
    const auto swept = render(fe, 81, 0);
    CHECK(rms(swept, 480, 2400) > 1.5 * rms(swept, 7200, 9600));
    // Variance moves the cutoff per note (the same note started elsewhere differs when variance is on).
    VoiceParams vv = p;
    vv.voiceVariance = 1.0f; vv.variation = 5;
    const auto a = render(vv, 81, 0), b = render(vv, 81, 1);
    CHECK(a != b);
}
