#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <vector>

#include "dsp/rng.h"
#include "dsp/smoother.h"
#include "tapedream/engine.h"
#include "voice/oscillator.h"
#include "voice/voice.h"

using namespace td;

namespace {

constexpr float kSr = 48000.0f;

// Test-local radix-2 FFT (the core has none).
void fft(std::vector<std::complex<double>>& a) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        const double ang = -2.0 * M_PI / static_cast<double>(len);
        const std::complex<double> wl(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            std::complex<double> w(1.0, 0.0);
            for (size_t k = 0; k < len / 2; ++k) {
                const auto u = a[i + k], v = a[i + k + len / 2] * w;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
                w *= wl;
            }
        }
    }
}

// Upward zero crossings with linear interpolation; returns frequency from first to last crossing.
double zeroCrossingFreq(const std::vector<float>& x, double sr, size_t from = 0) {
    std::vector<double> t;
    for (size_t i = from + 1; i < x.size(); ++i)
        if (x[i - 1] < 0.0f && x[i] >= 0.0f)
            t.push_back(static_cast<double>(i - 1) + static_cast<double>(-x[i - 1]) / static_cast<double>(x[i] - x[i - 1]));
    if (t.size() < 3) return 0.0;
    return (static_cast<double>(t.size()) - 1.0) / ((t.back() - t.front()) / sr);
}

VoiceParams cleanParams() {
    VoiceParams p;
    p.osc1Saw = 1.0f; p.osc1Pulse = 0.0f; p.osc1Sub = 0.0f;
    p.osc2Level = 0.0f; p.osc2Ring = 0.0f; p.osc2Fm = 0.0f; p.osc2Sync = false;
    p.noiseLevel = 0.0f;
    p.drift = 0.0f; p.voiceVariance = 0.0f;
    p.bendSemitones = 0.0f;
    // Filter wide open and neutral, amp envelope at full level from 1 ms: the bare oscillator.
    p.cutoff = 20000.0f; p.resonance = 0.0f; p.filterDrive = 0.0f; p.filterEnv = 0.0f;
    p.keyTrack = 0.0f; p.filterVelocity = 0.0f; p.aftertouchCutoff = 0.0f;
    p.aenvAttack = 0.001f; p.aenvSustain = 1.0f; p.ampVelocity = 0.0f;
    return p;
}

// `index` is the voice slot; the note's random draws are keyed by its start position, not the slot, so the
// "other voice" of a comparison is the same note started at another position (gridNow = index).
std::vector<float> renderVoice(int index, int note, const VoiceParams& pIn, int n, double sr = 48000.0) {
    VoiceParams p = pIn;
    p.gridNow = static_cast<std::uint64_t>(index);
    Voice v;
    v.prepare(sr, index);
    v.noteOn(note, 127.0f);
    std::vector<float> l(static_cast<size_t>(n), 0.0f), r(static_cast<size_t>(n), 0.0f);
    int pos = 0;
    while (pos < n) {
        const int seg = std::min(16, n - pos);
        v.render(l.data() + pos, r.data() + pos, seg, p);
        pos += seg;
    }
    return l;
}

double centsBetween(double f, double ref) { return 1200.0 * std::log2(f / ref); }

}  // namespace

TEST_CASE("saw_pitch_accuracy") {
    const auto out = renderVoice(0, 69, cleanParams(), 96000);
    const double f = zeroCrossingFreq(out, 48000.0, 480);
    CHECK(std::fabs(f - 440.0) < 0.05);
}

// Strongest bin that is not within 6 bins of a harmonic of f0, in dB below the fundamental.
// `x` holds 8192 consecutive samples of a signal periodic at f0.
double worstAliasDbOf(const std::vector<float>& x, float f0) {
    const int n = 8192;
    std::vector<std::complex<double>> a(n);
    // Blackman-Harris window (sidelobes below -92 dB) so leakage cannot mask aliasing.
    for (int i = 0; i < n; ++i) {
        const double win = 0.35875 - 0.48829 * std::cos(2 * M_PI * i / (n - 1)) + 0.14128 * std::cos(4 * M_PI * i / (n - 1)) -
                           0.01168 * std::cos(6 * M_PI * i / (n - 1));
        a[static_cast<size_t>(i)] = x[static_cast<size_t>(i)] * win;
    }
    fft(a);
    const double binHz = 48000.0 / n;
    const double fundamental = std::abs(a[static_cast<size_t>(std::lround(f0 / binHz))]);
    double worst = 0.0;
    for (int k = 8; k < n / 2; ++k) {   // skip the DC main lobe (a pulse has DC)
        const double f = k * binHz;
        bool nearHarmonic = false;
        for (int h = 1; h * static_cast<double>(f0) < 24000.0 + 4 * binHz; ++h)
            if (std::fabs(f - h * static_cast<double>(f0)) < 6 * binHz) nearHarmonic = true;
        if (nearHarmonic) continue;
        worst = std::max(worst, std::abs(a[static_cast<size_t>(k)]));
    }
    return 20.0 * std::log10(worst / fundamental);
}

double worstAliasDb(OscWave w, float f0, float pw) {
    Oscillator o;
    o.prepare(kSr);
    o.reset(0.0f);
    for (int i = 0; i < 4096; ++i) o.tick(f0, pw, w, nullptr);   // settle
    std::vector<float> x(8192);
    for (auto& v : x) v = o.tick(f0, pw, w, nullptr);
    return worstAliasDbOf(x, f0);
}

// Osc 2 hard-synced to an 880 Hz saw master.
double syncedAliasDb(OscWave w, float slaveHz) {
    Oscillator master, slave;
    master.prepare(kSr);
    slave.prepare(kSr);
    master.reset(0.0f);
    slave.reset(0.0f);
    std::vector<float> x;
    for (int i = 0; i < 4096 + 8192; ++i) {
        bool wr = false;
        master.tick(880.0f, 0.5f, OscWave::Saw, &wr);
        if (wr) slave.syncReset(master.wrapFraction());
        const float v = slave.tick(slaveHz, 0.5f, w, nullptr);
        if (i >= 4096) x.push_back(v);
    }
    return worstAliasDbOf(x, 880.0f);
}

TEST_CASE("synced_osc2_aliasing") {
    // Measured: saw -36.8, pulse -34.8, triangle -41.7, sine -55.9 dB at a 1.5 ratio. Hard sync cannot be
    // corrected before the edge, so the limit is looser than the free-running 50 dB.
    for (OscWave w : {OscWave::Saw, OscWave::Pulse, OscWave::Triangle, OscWave::Sine}) {
        const double db = syncedAliasDb(w, 1320.0f);
        INFO("wave " << static_cast<int>(w) << ": " << db << " dB");
        CHECK(db <= -33.0);
    }
}

TEST_CASE("pitch_path_has_no_stair_steps") {
    // Mimic the engine: a full-range bend (12 semitones) jumps at a tick and a 5 ms ramp follows;
    // the voice must move its pitch smoothly per sample, not once per 16-sample cell.
    Voice v;
    v.prepare(48000.0, 0);
    v.noteOn(60, 100.0f);
    VoiceParams p = cleanParams();
    LinearSmoother bend;
    bend.setTime(5.0f, 48000.0f);
    bend.snap(0.0f);
    std::vector<float> l(1, 0.0f), r(1, 0.0f);
    float prevSemis = -1.0f, maxStep = 0.0f, last = 0.0f;
    for (int tick = 0; tick < 40; ++tick) {
        if (tick == 4) bend.setTarget(12.0f);
        p.bendPrevSemitones = p.bendSemitones;
        p.bendSemitones = bend.current();
        for (int i = 0; i < 16; ++i) {
            p.cellOffset = i;
            v.render(l.data(), r.data(), 1, p);
            if (prevSemis >= 0.0f) maxStep = std::max(maxStep, std::fabs(v.lastPitchSemitones() - prevSemis));
            prevSemis = v.lastPitchSemitones();
            bend.next();
        }
        last = v.lastPitchSemitones();
    }
    CHECK(last == doctest::Approx(72.0f).epsilon(0.001));   // the full 12 semitones arrive
    CHECK(maxStep > 0.0f);
    CHECK(maxStep <= 1.5f * 12.0f / 240.0f);   // the 5 ms ramp is 240 samples
}

TEST_CASE("saw_aliasing") {
    // 3520 Hz at 48 kHz: the 7th harmonic (24640 Hz) folds to 23360 Hz, the hardest case.
    const double db = worstAliasDb(OscWave::Saw, 3520.0f, 0.5f);
    INFO("worst non-harmonic bin " << db << " dB re fundamental");
    CHECK(db <= -50.0);
}

TEST_CASE("pulse_and_triangle_aliasing") {
    for (float f0 : {440.0f, 1760.0f, 3520.0f}) {
        INFO("f0 " << f0);
        CHECK(worstAliasDb(OscWave::Saw, f0, 0.5f) <= -50.0);
        CHECK(worstAliasDb(OscWave::Pulse, f0, 0.3f) <= -50.0);
        CHECK(worstAliasDb(OscWave::Triangle, f0, 0.5f) <= -50.0);
    }
}

TEST_CASE("triangle_is_unit_amplitude_and_dc_free") {
    Oscillator o;
    o.prepare(kSr);
    o.reset(0.0f);
    double sum = 0.0;
    float mx = -2.0f, mn = 2.0f;
    for (int i = 0; i < 48000; ++i) {
        const float v = o.tick(200.0f, 0.5f, OscWave::Triangle, nullptr);
        if (i >= 4800) { sum += v; mx = std::max(mx, v); mn = std::min(mn, v); }
    }
    CHECK(std::fabs(sum / 43200.0) < 0.01);
    CHECK(mx > 0.9f);
    CHECK(mx < 1.05f);
    CHECK(mn < -0.9f);
    CHECK(mn > -1.05f);
}

TEST_CASE("pulse_width_duty") {
    Oscillator o;
    o.prepare(kSr);
    o.reset(0.0f);
    double sum = 0.0;
    long high = 0;
    const int n = 48000;
    for (int i = 0; i < n; ++i) {
        const float v = o.tick(100.0f, 0.25f, OscWave::Pulse, nullptr);
        sum += v;
        if (v > 0.0f) ++high;
    }
    // High for the first 25 % of the cycle: duty 0.25, mean 2*0.25 - 1 = -0.5 (a 0.5 offset).
    CHECK(std::fabs(static_cast<double>(high) / n - 0.25) < 0.01);
    CHECK(std::fabs(sum / n - (-0.5)) < 0.01);
}

TEST_CASE("sub_is_one_octave_down") {
    VoiceParams p = cleanParams();
    p.osc1Saw = 0.0f;
    p.osc1Sub = 1.0f;
    const auto out = renderVoice(0, 69, p, 96000);
    long crossings = 0;
    for (size_t i = 481; i < out.size(); ++i)
        if (out[i - 1] < 0.0f && out[i] >= 0.0f) ++crossings;
    // 220 Hz for (96000 - 481) / 48000 s.
    const double expected = 220.0 * (96000.0 - 481.0) / 48000.0;
    CHECK(std::fabs(static_cast<double>(crossings) - expected) <= 1.5);
}

TEST_CASE("sync_resets_phase") {
    Oscillator slave;
    slave.prepare(kSr);
    slave.reset(0.37f);
    const float inc = 700.0f / kSr;
    slave.tick(700.0f, 0.5f, OscWave::Saw, nullptr);
    slave.syncReset(0.25f);   // the master wrapped a quarter of a sample ago
    slave.tick(700.0f, 0.5f, OscWave::Saw, nullptr);
    CHECK(std::fabs(slave.phase() - 0.25f * inc) < 1e-6f);

    // Voice level: at 44 kHz an A4 has an exact 100-sample period. With sync on, osc2 restarts
    // with osc1, so the output repeats every 100 samples; free-running it does not.
    VoiceParams p = cleanParams();
    p.osc1Saw = 0.0f;               // osc1 itself silent
    p.osc2Level = 1.0f;
    p.osc2Coarse = 18;              // osc2 is a non-integer multiple above osc1
    p.osc2Fine = 0.0f;
    p.osc2Wave = OscWave::Saw;
    auto mismatchFraction = [&](bool sync) {
        VoiceParams q = p;
        q.osc2Sync = sync;
        const auto out = renderVoice(0, 69, q, 20000, 44000.0);
        long bad = 0, total = 0;
        for (size_t i = 2000; i + 100 < out.size(); ++i, ++total)
            if (std::fabs(out[i + 100] - out[i]) > 0.01f) ++bad;
        return static_cast<double>(bad) / static_cast<double>(total);
    };
    CHECK(mismatchFraction(true) < 0.05);
    CHECK(mismatchFraction(false) > 0.3);
}

TEST_CASE("drift_zero_means_identical_voices") {
    VoiceParams p = cleanParams();
    p.drift = 0.0f;
    p.voiceVariance = 0.0f;
    const auto a = renderVoice(0, 69, p, 24000);
    const auto b = renderVoice(1, 69, p, 24000);
    CHECK(a == b);
}

TEST_CASE("drift_one_detunes_within_25_cents") {
    VoiceParams p = cleanParams();
    p.drift = 1.0f;
    const auto a = renderVoice(0, 69, p, 96000);
    const auto b = renderVoice(1, 69, p, 96000);
    CHECK(a != b);
    const double ca = centsBetween(zeroCrossingFreq(a, 48000.0, 480), 440.0);
    const double cb = centsBetween(zeroCrossingFreq(b, 48000.0, 480), 440.0);
    CHECK(std::fabs(ca) <= 25.5);
    CHECK(std::fabs(cb) <= 25.5);
    CHECK(std::fabs(ca - cb) > 0.01);
}

TEST_CASE("variance_deterministic_by_variation") {
    const VoiceVariance a1 = VoiceVariance::forVoice(7, 3).scaled(1.0f);
    const VoiceVariance a2 = VoiceVariance::forVoice(7, 3).scaled(1.0f);
    CHECK(a1.tuneCents == a2.tuneCents);
    CHECK(a1.cutoffMul == a2.cutoffMul);
    CHECK(a1.envTimeMul == a2.envTimeMul);
    const VoiceVariance b = VoiceVariance::forVoice(8, 3).scaled(1.0f);
    CHECK((b.tuneCents != a1.tuneCents || b.cutoffMul != a1.cutoffMul || b.envTimeMul != a1.envTimeMul));
    const VoiceVariance c = VoiceVariance::forVoice(7, 4).scaled(1.0f);
    CHECK(c.tuneCents != a1.tuneCents);
    for (int v = 0; v < 8; ++v) {
        const VoiceVariance m = VoiceVariance::forVoice(123, v).scaled(1.0f);
        CHECK(std::fabs(m.tuneCents) <= 6.0f);
        CHECK(std::fabs(m.cutoffMul - 1.0f) <= 0.08f + 1e-6f);
        CHECK(std::fabs(m.envTimeMul - 1.0f) <= 0.10f + 1e-6f);
        const VoiceVariance z = VoiceVariance::forVoice(123, v).scaled(0.0f);
        CHECK(z.tuneCents == 0.0f);
        CHECK(z.cutoffMul == 1.0f);
        CHECK(z.envTimeMul == 1.0f);
    }
    // Same variation -> same audio, different variation -> different pitch.
    VoiceParams p = cleanParams();
    p.voiceVariance = 1.0f;
    p.variation = 5;
    CHECK(renderVoice(2, 69, p, 4800) == renderVoice(2, 69, p, 4800));
    VoiceParams q = p;
    q.variation = 6;
    CHECK(renderVoice(2, 69, p, 4800) != renderVoice(2, 69, q, 4800));
}

TEST_CASE("stream_ids_do_not_collide") {
    using namespace td::streams;
    for (int v = 0; v < 8; ++v)
        for (int w = 0; w < 8; ++w) {
            CHECK(kVoiceVariance + v != kVoiceDrift + w);
            CHECK(kVoiceVariance + v != kVoiceNoise + w);
            CHECK(kVoiceDrift + v != kVoiceNoise + w);
            CHECK(kVoiceLfoPhase + v != kVoiceNoise + w);
        }
}

TEST_CASE("noise_is_bounded_and_deterministic") {
    NoiseSource a(streams::kVoiceNoise), b(streams::kVoiceNoise);
    a.reseed(3, 0);
    b.reseed(3, 0);
    float peak = 0.0f;
    for (int i = 0; i < 10000; ++i) {
        const float x = a.tick(0.5f);
        CHECK(x == b.tick(0.5f));
        peak = std::max(peak, std::fabs(x));
    }
    CHECK(peak > 0.1f);
    CHECK(peak < 2.0f);
}

TEST_CASE("oscillator_section_is_block_size_independent") {
    // Sync, FM, ring, noise, drift, variance and bend all on: chunking must not change a bit.
    auto run = [](int block) {
        Engine e;
        e.prepare(48000.0, 4096);
        e.setParam(ParamId::osc1_pulse, 0.5f);
        e.setParam(ParamId::osc2_wave, 2.0f);
        e.setParam(ParamId::osc2_sync, 1.0f);
        e.setParam(ParamId::osc2_coarse, 7.0f);
        e.setParam(ParamId::osc2_fm, 0.3f);
        e.setParam(ParamId::osc2_ring, 0.4f);
        e.setParam(ParamId::noise_level, 0.3f);
        e.setParam(ParamId::drift, 1.0f);
        e.setParam(ParamId::voice_variance, 1.0f);
        e.setParam(ParamId::variation, 42.0f);
        e.reset();
        std::vector<float> l(24000), r(24000);
        int pos = 0;
        bool first = true;
        while (pos < 24000) {
            const int n = std::min(block, 24000 - pos);
            std::vector<Event> ev;
            if (first) {
                ev.push_back(Event{0, EventType::NoteOn, 0, 60, 100, 0.0f});
                ev.push_back(Event{0, EventType::NoteOn, 0, 67, 100, 0.0f});
                ev.push_back(Event{0, EventType::PitchBend, 0, 0, 0, 0.5f});
                first = false;
            }
            e.process(l.data() + pos, r.data() + pos, n, ev.data(), static_cast<int>(ev.size()));
            pos += n;
        }
        return l;
    };
    const auto ref = run(512);
    CHECK(ref == run(1));
    CHECK(ref == run(7));
    CHECK(ref == run(333));
    float peak = 0.0f;
    for (float v : ref) peak = std::max(peak, std::fabs(v));
    CHECK(peak > 0.05f);
}

// Task 21: the pink filter runs on every white draw whatever the noise level, so noise that rises later (the knob, or a
// mod-matrix route into it with the knob at 0) starts from a warm filter. Reference: the same patch with the level at 1e-30,
// where the noise is drawn and filtered in any implementation and adds nothing audible (1e-31 on a signal of order 0.1).
namespace {
std::vector<float> noiseRise(float startLevel, bool viaMatrix) {
    Engine e;
    e.prepare(48000.0, 128);
    e.setParam(ParamId::noise_level, startLevel);
    e.setParam(ParamId::noise_color, 0.5f);
    e.setParam(ParamId::aenv_sustain, 1.0f);
    if (viaMatrix) {
        e.setParam(ParamId::mod1_src, 6.0f);   // mod wheel
        e.setParam(ParamId::mod1_dst, 10.0f);  // noise
        e.setParam(ParamId::mod1_amount, 1.0f);
    }
    e.reset();
    std::vector<float> out;
    std::vector<float> l(128), r(128);
    const Event on{0, EventType::NoteOn, 0, 57, 100, 0.0f};
    for (int b = 0; b < 300; ++b) {
        std::vector<Event> ev;
        if (b == 0) ev.push_back(on);
        if (b == 150) {   // the noise comes up mid-note
            if (viaMatrix) ev.push_back(Event{0, EventType::ControlChange, 0, 1, 127, 0.0f});
            else e.setParam(ParamId::noise_level, 0.6f);
        }
        e.process(l.data(), r.data(), 128, ev.data(), static_cast<int>(ev.size()));
        out.insert(out.end(), l.begin(), l.end());
    }
    return out;
}
}  // namespace

TEST_CASE("noise_rising_mid_note_starts_from_a_warm_filter") {
    for (bool viaMatrix : {false, true}) {
        const auto a = noiseRise(0.0f, viaMatrix);
        const auto b = noiseRise(1e-30f, viaMatrix);
        REQUIRE(a.size() == b.size());
        double maxDiff = 0.0, peak = 0.0;
        for (size_t i = 0; i < a.size(); ++i) { maxDiff = std::max(maxDiff, static_cast<double>(std::fabs(a[i] - b[i]))); peak = std::max(peak, static_cast<double>(std::fabs(a[i]))); }
        INFO("via matrix " << viaMatrix << ": max difference " << maxDiff << ", peak " << peak);
        CHECK(peak > 0.01);   // there is sound, and the noise did come up
        CHECK(maxDiff < 1e-9);
    }
}
