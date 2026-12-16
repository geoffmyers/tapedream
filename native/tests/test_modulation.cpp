// LFOs, the modulation matrix and the Pulse gate (Task 14).
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

#include "fx/pulse.h"
#include "tapedream/engine.h"
#include "voice/allocator.h"
#include "voice/lfo.h"
#include "voice/modmatrix.h"

#include "fx_off.h"

using namespace td;

namespace {

constexpr float kSr = 48000.0f;

Event noteOn(int note, int vel = 100) { return Event{0, EventType::NoteOn, 0, static_cast<uint8_t>(note), static_cast<uint8_t>(vel), 0.0f}; }
Event cc(int number, int value) { return Event{0, EventType::ControlChange, 0, static_cast<uint8_t>(number), static_cast<uint8_t>(value), 0.0f}; }

struct Setting { ParamId id; float value; };

std::unique_ptr<Engine> makeEngine(std::initializer_list<Setting> settings) {
    auto e = std::make_unique<Engine>();
    e->prepare(48000.0, 4096);
    tdtest::fxOff(*e);
    e->setParam(ParamId::age, 0.0f);          // no tape wear: these tests listen to the synth
    e->setParam(ParamId::master_gain, 0.0f);   // 0 dB setting = +6 dB net (fixed makeup)
    for (const Setting& s : settings) e->setParam(s.id, s.value);
    e->reset();
    return e;
}

// Renders `total` samples in blocks of `block`; `events` go into the first block. The transport is
// set before every block: playing at the true sample position, or stopped.
void render(Engine& e, int total, int block, std::vector<float>& l, std::vector<float>& r, const std::vector<Event>& events = {},
            bool playing = true, double startPosition = 0.0, double bpm = 120.0) {
    l.assign(static_cast<size_t>(total), 0.0f);
    r.assign(static_cast<size_t>(total), 0.0f);
    for (int start = 0; start < total; start += block) {
        const int n = std::min(block, total - start);
        e.setTransport(Transport{playing, startPosition + start, bpm});
        if (start == 0) e.process(l.data(), r.data(), n, events.data(), static_cast<int>(events.size()));
        else e.process(l.data() + start, r.data() + start, n, nullptr, 0);
    }
}

double rms(const std::vector<float>& x, int from, int to) {
    double s = 0.0;
    for (int i = from; i < to; ++i) s += static_cast<double>(x[static_cast<size_t>(i)]) * x[static_cast<size_t>(i)];
    return std::sqrt(s / (to - from));
}

std::vector<int> risingZeroCrossings(Lfo& lfo, int ticks, int samplesPerTick) {
    std::vector<int> at;
    float prev = 0.0f;
    for (int t = 0; t < ticks; ++t) {
        const float v = lfo.tick();
        if (prev < 0.0f && v >= 0.0f) at.push_back(t * samplesPerTick);
        prev = v;
    }
    return at;
}

}  // namespace

TEST_CASE("lfo_rate_and_shape") {
    for (int spt : {1, 16}) {
        INFO("samples per tick " << spt);
        Lfo lfo;
        lfo.prepare(kSr, spt);
        lfo.seed(0, streams::kGlobalLfo1);
        lfo.setShape(LfoShape::Sine);
        lfo.setRate(2.0f);
        const auto at = risingZeroCrossings(lfo, 3 * 48000 / spt, spt);
        REQUIRE(at.size() >= 4);
        for (size_t i = 1; i < at.size(); ++i) CHECK(std::abs((at[i] - at[i - 1]) - 24000) <= 16);   // period 0.5 s
    }
    // One cycle of each periodic shape.
    CHECK(Lfo::periodic(LfoShape::Triangle, 0.0f) == doctest::Approx(0.0f));
    CHECK(Lfo::periodic(LfoShape::Triangle, 0.25f) == doctest::Approx(1.0f));
    CHECK(Lfo::periodic(LfoShape::Triangle, 0.75f) == doctest::Approx(-1.0f));
    CHECK(Lfo::periodic(LfoShape::Sine, 0.25f) == doctest::Approx(1.0f).epsilon(1e-4));
    CHECK(Lfo::periodic(LfoShape::Square, 0.25f) == 1.0f);
    CHECK(Lfo::periodic(LfoShape::Square, 0.75f) == -1.0f);
    CHECK(Lfo::periodic(LfoShape::SawUp, 0.0f) == doctest::Approx(-1.0f));
    CHECK(Lfo::periodic(LfoShape::SawUp, 0.999f) == doctest::Approx(1.0f).epsilon(0.01));
    CHECK(Lfo::periodic(LfoShape::SawDown, 0.0f) == doctest::Approx(1.0f));
    CHECK(Lfo::periodic(LfoShape::Sine, 1.25f) == Lfo::periodic(LfoShape::Sine, 0.25f));   // wraps
}

TEST_CASE("lfo_random_shapes_are_bounded_and_reproducible") {
    for (LfoShape shape : {LfoShape::SampleHold, LfoShape::SmoothRandom}) {
        std::vector<float> a, b;
        for (std::vector<float>* out : {&a, &b}) {
            Lfo lfo;
            lfo.prepare(kSr, 16);
            lfo.seed(7, streams::kGlobalLfo2);
            lfo.setShape(shape);
            lfo.setRate(5.0f);
            for (int t = 0; t < 3000; ++t) out->push_back(lfo.tick());
        }
        CHECK(a == b);
        const auto [lo, hi] = std::minmax_element(a.begin(), a.end());
        CHECK(*lo >= -1.0f);
        CHECK(*hi <= 1.0f);
        CHECK(*hi - *lo > 0.5f);   // it moves
    }
}

TEST_CASE("lfo_sync_eighth_at_120bpm") {
    CHECK(syncRateHz(10, 120.0f) == doctest::Approx(4.0f));   // index 10 = 1/8: period 0.25 s
    CHECK(syncRateHz(7, 120.0f) == doctest::Approx(2.0f));    // 1/4
    CHECK(syncRateHz(11, 120.0f) == doctest::Approx(4.0f / 1.5f).epsilon(1e-5));   // 1/8 dotted
    CHECK(syncRateHz(0, 120.0f) == 0.0f);                     // off
    Lfo lfo;
    lfo.prepare(kSr, 1);
    lfo.seed(0, streams::kGlobalLfo1);
    lfo.setShape(LfoShape::Sine);
    lfo.setRate(syncRateHz(10, 120.0f));
    const auto at = risingZeroCrossings(lfo, 48000, 1);
    REQUIRE(at.size() >= 3);
    for (size_t i = 1; i < at.size(); ++i) CHECK(std::abs((at[i] - at[i - 1]) - 12000) <= 1);

    // Through the engine: lfo1_sync = 1/8 overrides the rate knob and follows the transport tempo.
    auto e = makeEngine({{ParamId::lfo1_shape, 1.0f}, {ParamId::lfo1_sync, 10.0f}, {ParamId::lfo1_rate, 0.05f}});
    std::vector<float> l(16), r(16);
    std::vector<int> crossings;
    float prev = 0.0f;
    for (int block = 0; block < 2 * 48000 / 16; ++block) {
        e->setTransport(Transport{true, block * 16.0, 120.0});
        e->process(l.data(), r.data(), 16, nullptr, 0);
        const float v = e->globalLfoValue(0);
        if (prev < 0.0f && v >= 0.0f) crossings.push_back(block * 16);
        prev = v;
    }
    REQUIRE(crossings.size() >= 6);
    for (size_t i = 1; i < crossings.size(); ++i) CHECK(std::abs((crossings[i] - crossings[i - 1]) - 12000) <= 16);
}

TEST_CASE("lfo_delay_fades_in") {
    Lfo lfo;
    lfo.prepare(kSr, 1);
    lfo.seed(0, streams::kGlobalLfo1);
    lfo.setShape(LfoShape::Square);
    lfo.setRate(1.0f);   // stays in the +1 half for the first 0.5 s
    lfo.setDelay(1.0f);
    CHECK(std::fabs(lfo.tick()) == 1.0f);   // full output before any note
    lfo.retrigger(0.0f);
    float v[3] = {};
    for (int i = 0; i < 48000 * 3 / 2; ++i) {
        const float x = lfo.tick();
        if (i == 12000) v[0] = std::fabs(x);
        if (i == 24000) v[1] = std::fabs(x);
        if (i == 60000) v[2] = std::fabs(x);
    }
    CHECK(v[0] == doctest::Approx(0.25f).epsilon(0.01));
    CHECK(v[1] == doctest::Approx(0.5f).epsilon(0.01));
    CHECK(v[2] == 1.0f);   // faded in
    lfo.restartDelay();
    CHECK(std::fabs(lfo.tick()) == 0.0f);
}

TEST_CASE("per_voice_lfos_differ") {
    VoiceAllocator a;
    a.prepare(48000.0);
    VoiceParams p;
    p.voiceVariance = 0.0f;
    p.drift = 0.0f;
    p.mod[0] = ModSlot{ModSrc::Lfo1, ModDst::Pitch, 0.5f};
    p.modActive = true;
    p.lfoShape[0] = LfoShape::Sine;
    p.lfoRateHz[0] = 3.0f;
    p.lfoPerVoice[0] = true;
    float l[16], r[16];
    float maxDiff = 0.0f;
    a.noteOn(60, 100);
    for (int c = 0; c < 60; ++c) {
        if (c == 1) a.noteOn(60, 100);   // a second voice, started a cell later: a note's draws are keyed by where it starts
        p.gridNow = static_cast<std::uint64_t>(c);
        for (int i = 0; i < 16; ++i) l[i] = r[i] = 0.0f;
        a.render(l, r, 16, p);
        if (c >= 1) maxDiff = std::max(maxDiff, std::fabs(a.voicePitchSemitones(0) - a.voicePitchSemitones(1)));
    }
    CHECK(maxDiff > 0.5f);   // the two voices' LFOs started at different phases
}

TEST_CASE("global_lfo_shared") {
    VoiceAllocator a;
    a.prepare(48000.0);
    VoiceParams p;
    p.voiceVariance = 0.0f;
    p.drift = 0.0f;
    p.mod[0] = ModSlot{ModSrc::Lfo1, ModDst::Pitch, 0.5f};
    p.modActive = true;
    p.lfoPerVoice[0] = false;
    p.lfoPrev[0] = p.lfoCur[0] = LfoFrame{0.7f, 0.7f, 0.7f};
    a.noteOn(60, 100);
    a.noteOn(60, 100);
    float l[16], r[16];
    for (int c = 0; c < 10; ++c) {
        for (int i = 0; i < 16; ++i) l[i] = r[i] = 0.0f;
        a.render(l, r, 16, p);
        CHECK(a.voicePitchSemitones(0) == a.voicePitchSemitones(1));   // one value for every voice
        CHECK(a.voicePitchSemitones(0) == doctest::Approx(60.0f + 0.5f * 12.0f * 0.7f).epsilon(1e-5));
    }
}

TEST_CASE("matrix_destination_scales") {
    ModInputs in;
    in.lfo[0] = ModLfoValue{0.5f, 0.5f, 0.5f, true};
    in.filterEnv = 1.0f;
    ModOutputs out;
    ModSlot s[kModSlots];
    auto one = [&](ModSrc src, ModDst dst, float amt) {
        for (ModSlot& x : s) x = ModSlot{};
        s[0] = ModSlot{src, dst, amt};
        ModMatrix::evaluate(s, in, out);
    };
    one(ModSrc::Lfo1, ModDst::Pitch, 1.0f);      CHECK(out.pitch == doctest::Approx(6.0f));      // +-12 st at full
    one(ModSrc::Lfo1, ModDst::Osc2Pitch, -1.0f); CHECK(out.osc2Pitch == doctest::Approx(-6.0f));
    one(ModSrc::Lfo1, ModDst::PulseWidth, 1.0f); CHECK(out.pulseWidth == doctest::Approx(0.225f));
    one(ModSrc::Lfo1, ModDst::Cutoff, 1.0f);     CHECK(out.cutoff == doctest::Approx(2.5f));     // +-5 oct
    one(ModSrc::Lfo1, ModDst::Resonance, 1.0f);  CHECK(out.resonance == doctest::Approx(0.5f));
    one(ModSrc::Lfo1, ModDst::Pan, 1.0f);        CHECK(out.panL == doctest::Approx(0.5f));
    one(ModSrc::Lfo1, ModDst::Fm, 1.0f);         CHECK(out.fm == doctest::Approx(0.5f));
    one(ModSrc::Lfo1, ModDst::Ring, 1.0f);       CHECK(out.ring == doctest::Approx(0.5f));
    one(ModSrc::Lfo1, ModDst::Noise, 1.0f);      CHECK(out.noise == doctest::Approx(0.5f));
    one(ModSrc::Lfo1, ModDst::Amp, 1.0f);        CHECK(out.ampL == doctest::Approx(1.5f));       // x(1 + amt * src)
    one(ModSrc::Lfo1, ModDst::Amp, -1.0f);       CHECK(out.ampL == doctest::Approx(0.5f));
    one(ModSrc::FilterEnv, ModDst::Amp, -2.0f);  CHECK(out.ampL == 0.0f);                        // clamped at 0
    one(ModSrc::None, ModDst::Pitch, 1.0f);      CHECK(out.pitch == 0.0f);
    one(ModSrc::Lfo1, ModDst::None, 1.0f);       CHECK(out.pitch == 0.0f);
    // Slots add.
    for (ModSlot& x : s) x = ModSlot{};
    s[0] = ModSlot{ModSrc::Lfo1, ModDst::Cutoff, 1.0f};
    s[3] = ModSlot{ModSrc::FilterEnv, ModDst::Cutoff, 0.2f};
    ModMatrix::evaluate(s, in, out);
    CHECK(out.cutoff == doctest::Approx(2.5f + 1.0f));
}

TEST_CASE("stereo_offset_splits_pan_and_amp") {
    ModInputs in;
    in.lfo[1] = ModLfoValue{0.0f, 1.0f, -1.0f, true};   // L and R half a cycle apart
    ModSlot s[kModSlots];
    s[0] = ModSlot{ModSrc::Lfo2, ModDst::Pan, 0.5f};
    s[1] = ModSlot{ModSrc::Lfo2, ModDst::Amp, 0.5f};
    ModOutputs out;
    ModMatrix::evaluate(s, in, out);
    CHECK(out.panL == doctest::Approx(0.5f));
    CHECK(out.panR == doctest::Approx(-0.5f));
    CHECK(out.ampL == doctest::Approx(1.5f));
    CHECK(out.ampR == doctest::Approx(0.5f));
    Lfo lfo;
    lfo.prepare(kSr, 1);
    lfo.setShape(LfoShape::Sine);
    lfo.setRate(1.0f);
    lfo.tick();
    for (int i = 0; i < 12000; ++i) lfo.tick();
    CHECK(lfo.valueAt(0.25f) == doctest::Approx(-lfo.valueAt(-0.25f)).epsilon(1e-4));
}

TEST_CASE("matrix_lfo_to_cutoff") {
    // A held saw through a 800 Hz filter: a 2 Hz LFO routed to the cutoff swings the loudness.
    auto swing = [](float amount) {
        auto e = makeEngine({{ParamId::lfo1_shape, 1.0f}, {ParamId::lfo1_rate, 2.0f}, {ParamId::cutoff, 800.0f}, {ParamId::resonance, 0.1f},
                             {ParamId::filter_env, 0.0f}, {ParamId::osc2_level, 0.0f}, {ParamId::osc1_sub, 0.0f},
                             {ParamId::mod1_src, 1.0f}, {ParamId::mod1_dst, 4.0f}, {ParamId::mod1_amount, amount}});
        std::vector<float> l, r;
        render(*e, 3 * 48000, 512, l, r, {noteOn(48)});
        double lo = 1e9, hi = 0.0;
        for (int w = 48000; w + 4800 <= 3 * 48000; w += 4800) {
            const double v = rms(l, w, w + 4800);
            lo = std::min(lo, v);
            hi = std::max(hi, v);
        }
        return hi / lo;
    };
    CHECK(swing(0.0f) < 1.05);
    CHECK(swing(0.6f) > 1.5);
}

TEST_CASE("per_voice_source_to_wow_is_ignored") {
    ModInputs in;
    in.lfo[0] = ModLfoValue{0.5f, 0.5f, 0.5f, true};
    in.lfo[1] = ModLfoValue{0.5f, 0.5f, 0.5f, false};   // per-voice LFO 2
    in.filterEnv = in.ampEnv = in.velocity = 1.0f;
    in.keyTrack = in.noteRandom = 1.0f;
    in.modWheel = 0.8f;
    in.aftertouch = 0.6f;
    ModSlot s[kModSlots];
    ModOutputs out;
    for (ModSrc src : {ModSrc::FilterEnv, ModSrc::AmpEnv, ModSrc::Velocity, ModSrc::KeyTrack, ModSrc::NoteRandom, ModSrc::Lfo2}) {
        for (ModSlot& x : s) x = ModSlot{};
        s[0] = ModSlot{src, ModDst::Wow, 1.0f};
        ModMatrix::evaluate(s, in, out);
        CHECK(out.wow == 0.0f);
    }
    for (auto [src, expect] : {std::pair{ModSrc::Lfo1, 0.5f}, {ModSrc::ModWheel, 0.8f}, {ModSrc::Aftertouch, 0.6f}}) {
        for (ModSlot& x : s) x = ModSlot{};
        s[0] = ModSlot{src, ModDst::Wow, 1.0f};
        ModMatrix::evaluate(s, in, out);
        CHECK(out.wow == doctest::Approx(expect));
    }

    // Through the engine (wheel destination moved off wow so only the matrix speaks).
    std::vector<float> l, r;
    {
        auto e = makeEngine({{ParamId::modwheel_dest, 1.0f}, {ParamId::mod1_src, 3.0f}, {ParamId::mod1_dst, 11.0f}, {ParamId::mod1_amount, 1.0f}});
        render(*e, 4800, 512, l, r, {noteOn(60), cc(1, 127)});
        CHECK(e->modWow() == 0.0f);   // filter envelope: per voice
    }
    {
        auto e = makeEngine({{ParamId::modwheel_dest, 1.0f}, {ParamId::mod1_src, 6.0f}, {ParamId::mod1_dst, 11.0f}, {ParamId::mod1_amount, 1.0f}});
        render(*e, 4800, 512, l, r, {noteOn(60), cc(1, 127)});
        CHECK(e->modWow() == doctest::Approx(1.0f));   // mod wheel: global
    }
    for (float mode : {0.0f, 1.0f}) {
        auto e = makeEngine({{ParamId::lfo1_shape, 1.0f}, {ParamId::lfo1_rate, 4.0f}, {ParamId::lfo1_mode, mode},
                             {ParamId::mod1_src, 1.0f}, {ParamId::mod1_dst, 11.0f}, {ParamId::mod1_amount, 0.5f}});
        float peak = 0.0f;
        std::vector<float> bl(16), br(16);
        for (int block = 0; block < 48000 / 16; ++block) {
            e->process(bl.data(), br.data(), 16, nullptr, 0);
            peak = std::max(peak, std::fabs(e->modWow()));
        }
        if (mode == 0.0f) CHECK(peak > 0.4f);        // global LFO reaches the tape
        else CHECK(peak == 0.0f);                    // per-voice LFO contributes nothing
    }
}

TEST_CASE("wow_matrix_fills_the_tape_only_up_to_the_ceiling") {
    auto e = makeEngine({{ParamId::tape_wow, 1.0f}, {ParamId::age, 1.0f}, {ParamId::modwheel_dest, 1.0f},
                         {ParamId::mod1_src, 6.0f}, {ParamId::mod1_dst, 11.0f}, {ParamId::mod1_amount, 1.0f}, {ParamId::mod2_src, 6.0f},
                         {ParamId::mod2_dst, 11.0f}, {ParamId::mod2_amount, 1.0f}});
    std::vector<float> l, r;
    render(*e, 4800, 512, l, r, {cc(1, 127)});
    CHECK(e->effective().values[static_cast<int>(ParamId::tape_wow)] + e->modWow() <= 1.5f + 1e-6f);
    CHECK(e->modWow() == doctest::Approx(0.5f));
}

// ---- Pulse ----

namespace {

constexpr int kRate16th = 12;   // pulse_rate enum: index of "1/16"

PulseGate makeGate(std::uint32_t pattern, float depth, float smooth, float swing = 0.0f, int rate = kRate16th) {
    PulseGate g;
    g.prepare(kSr);
    g.setParams(true, rate, pattern, depth, smooth, swing, 0.0f);
    std::vector<float> w(2000, 0.0f);
    g.process(w.data(), w.data(), 2000, 0.0, 120.0);   // let the 10 ms on-ramp finish
    return g;
}

}  // namespace

TEST_CASE("pulse_pattern_steps") {
    PulseGate g = makeGate(0x5555u, 1.0f, 0.4f);   // steps 1, 3, 5, ... open
    const int step = 6000;                          // 1/16 at 120 BPM = 0.125 s
    std::vector<float> l(16 * step, 1.0f), r(16 * step, 1.0f);
    g.process(l.data(), r.data(), 16 * step, 0.0, 120.0);
    for (int s = 0; s < 16; ++s) {
        const float mid = l[static_cast<size_t>(s * step + step / 2)];
        INFO("step " << s + 1);
        if (s % 2 == 0) CHECK(mid > 0.99f);
        else CHECK(mid < 0.01f);
        CHECK(r[static_cast<size_t>(s * step + step / 2)] == mid);
    }
    // The pattern repeats every 16 steps.
    std::vector<float> l2(step * 2, 1.0f), r2 = l2;
    g.process(l2.data(), r2.data(), step * 2, 16 * 0.25, 120.0);   // beat 4 = step 17
    CHECK(l2[step / 2] > 0.99f);
    CHECK(l2[step + step / 2] < 0.01f);
}

TEST_CASE("pulse_depth_crossfades_and_swing_delays_even_steps") {
    PulseGate g = makeGate(0x5555u, 0.5f, 0.0f);
    std::vector<float> l(12000, 1.0f), r = l;
    g.process(l.data(), r.data(), 12000, 0.0, 120.0);
    CHECK(l[3000] == doctest::Approx(1.0f));    // open: unity
    CHECK(l[9000] == doctest::Approx(0.5f));    // closed: the dry half remains
    // Swing 0.5 at pattern 0b10 (only step 2 open): step 2 starts 0.5 * step / 2 = 1500 samples late.
    PulseGate sw = makeGate(0x0002u, 1.0f, 0.0f, 0.5f);
    std::vector<float> a(12000, 1.0f), b = a;
    sw.process(a.data(), b.data(), 12000, 0.0, 120.0);
    CHECK(a[6000 + 1000] < 0.01f);               // would be open without swing
    CHECK(a[6000 + 1700] > 0.99f);               // opens after the 1500-sample delay (+ the 2 ms ramp)
    CHECK(a[12000 - 100] > 0.99f);               // an even step stays lengthened until the next step edge
}

TEST_CASE("pulse_no_clicks_when_smooth") {
    for (float smooth : {0.1f, 0.4f, 1.0f, 0.0f}) {
        INFO("smooth " << smooth);
        PulseGate g = makeGate(0x5555u, 0.8f, smooth);
        const int n = 2 * 48000;
        std::vector<float> l(static_cast<size_t>(n)), r;
        for (int i = 0; i < n; ++i) l[static_cast<size_t>(i)] = 0.5f * fastSin2Pi(110.0f * static_cast<float>(i) / kSr);
        r = l;
        g.process(l.data(), r.data(), n, 0.0, 120.0);
        float worst = 0.0f;
        for (int i = 1; i < n; ++i) worst = std::max(worst, std::fabs(l[static_cast<size_t>(i)] - l[static_cast<size_t>(i - 1)]));
        CHECK(worst < 0.02f);   // smooth 0 is a hard gate with a >= 2 ms ramp
    }
    // Switching the gate off mid-note, and editing the pattern, do not click either.
    PulseGate g = makeGate(0xFFFFu, 1.0f, 0.4f);
    std::vector<float> l(9600), r;
    for (size_t i = 0; i < l.size(); ++i) l[i] = 0.5f * fastSin2Pi(110.0f * static_cast<float>(i) / kSr);
    r = l;
    g.process(l.data(), r.data(), 4800, 0.0, 120.0);
    g.setParams(false, kRate16th, 0xFFFFu, 1.0f, 0.4f, 0.0f, 0.0f);
    g.process(l.data() + 4800, r.data() + 4800, 4800, 4800.0 * 120.0 / (60.0 * 48000.0), 120.0);
    float worst = 0.0f;
    for (size_t i = 1; i < l.size(); ++i) worst = std::max(worst, std::fabs(l[i] - l[i - 1]));
    CHECK(worst < 0.02f);
    CHECK(g.active() == false);   // fully out: bypassed again
    PulseGate p = makeGate(0xFFFFu, 1.0f, 0.4f);
    std::vector<float> m(9600), mr;
    for (size_t i = 0; i < m.size(); ++i) m[i] = 0.5f * fastSin2Pi(110.0f * static_cast<float>(i) / kSr);
    mr = m;
    p.process(m.data(), mr.data(), 4800, 0.0, 120.0);
    p.setParams(true, kRate16th, 0x0000u, 1.0f, 0.4f, 0.0f, 0.0f);   // every step closed at once
    p.process(m.data() + 4800, mr.data() + 4800, 4800, 4800.0 * 120.0 / (60.0 * 48000.0), 120.0);
    worst = 0.0f;
    for (size_t i = 1; i < m.size(); ++i) worst = std::max(worst, std::fabs(m[i] - m[i - 1]));
    CHECK(worst < 0.02f);
}

TEST_CASE("pulse_cutoff_opens_with_the_gate") {
    PulseGate g;
    g.prepare(kSr);
    g.setParams(true, kRate16th, 0x0001u, 0.8f, 0.0f, 0.0f, 0.5f);
    for (int i = 0; i < 40; ++i) g.update(0.0, 120.0);   // let the on-level settle
    g.update(0.125, 120.0);                               // mid step 1 (open; a 1/16 step is 0.25 beat)
    CHECK(g.cutoffModOct() == doctest::Approx(2.0f));     // 0.5 * 4 octaves
    g.update(0.375, 120.0);                               // mid step 2 (closed)
    CHECK(g.cutoffModOct() == doctest::Approx(0.0f).epsilon(1e-6));
    g.setParams(false, kRate16th, 0x0001u, 0.8f, 0.0f, 0.0f, 0.5f);
    for (int i = 0; i < 100; ++i) g.update(0.125, 120.0);
    CHECK(g.cutoffModOct() == 0.0f);
}

TEST_CASE("pulse_follows_transport_position") {
    // Only step 1 of 16 (a quarter-note step: 0.5 s at 120 BPM) is open.
    auto level = [](double startBeats) {
        auto e = makeEngine({{ParamId::pulse_on, 1.0f}, {ParamId::pulse_rate, 6.0f}, {ParamId::pulse_pattern, 1.0f},
                             {ParamId::pulse_depth, 1.0f}, {ParamId::pulse_smooth, 0.2f}});
        std::vector<float> l, r;
        render(*e, 24000, 512, l, r, {noteOn(60)}, true, startBeats * 24000.0);
        return rms(l, 4800, 19200);
    };
    CHECK(level(0.0) > 0.01);         // the transport says step 1: open
    CHECK(level(1.0) < 1e-4);         // one beat later: step 2, closed
    CHECK(level(16.0) > 0.01);        // 16 beats on: back to step 1
}

TEST_CASE("pulse_free_runs_when_the_transport_is_stopped") {
    auto e = makeEngine({{ParamId::pulse_on, 1.0f}, {ParamId::pulse_rate, 6.0f}, {ParamId::pulse_pattern, 1.0f},
                         {ParamId::pulse_depth, 1.0f}, {ParamId::pulse_smooth, 0.2f}});
    std::vector<float> l, r;
    render(*e, 48000, 512, l, r, {noteOn(60)}, false);
    CHECK(rms(l, 4800, 19200) > 0.01);     // step 1 (0..0.5 s)
    CHECK(rms(l, 28800, 43200) < 1e-4);    // then closed
}

TEST_CASE("pulse_off_leaves_the_signal_untouched") {
    auto on = makeEngine({});
    auto off = makeEngine({{ParamId::pulse_depth, 1.0f}, {ParamId::pulse_pattern, 0.0f}});   // configured but not switched on
    std::vector<float> a, b, ar, br;
    render(*on, 9600, 512, a, ar, {noteOn(60)});
    render(*off, 9600, 512, b, br, {noteOn(60)});
    CHECK(std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0);
}

// ---- determinism ----

TEST_CASE("block_size_independence_with_modulation") {
    // Every kind of route at once: global and per-voice LFOs with random shapes and stereo
    // offset, every source, the wow destination, and Pulse with swing and cutoff.
    const std::initializer_list<Setting> settings = {
        {ParamId::lfo1_shape, 6.0f}, {ParamId::lfo1_rate, 3.0f}, {ParamId::lfo1_stereo, 90.0f}, {ParamId::lfo1_delay, 0.2f},
        {ParamId::lfo2_shape, 5.0f}, {ParamId::lfo2_rate, 6.0f}, {ParamId::lfo2_mode, 1.0f}, {ParamId::lfo2_stereo, 180.0f},
        {ParamId::mod1_src, 1.0f}, {ParamId::mod1_dst, 1.0f}, {ParamId::mod1_amount, 0.1f},
        {ParamId::mod2_src, 2.0f}, {ParamId::mod2_dst, 4.0f}, {ParamId::mod2_amount, 0.3f},
        {ParamId::mod3_src, 9.0f}, {ParamId::mod3_dst, 7.0f}, {ParamId::mod3_amount, 0.6f},
        {ParamId::mod4_src, 1.0f}, {ParamId::mod4_dst, 6.0f}, {ParamId::mod4_amount, 0.4f},
        {ParamId::mod5_src, 5.0f}, {ParamId::mod5_dst, 5.0f}, {ParamId::mod5_amount, 0.3f},
        {ParamId::mod6_src, 1.0f}, {ParamId::mod6_dst, 11.0f}, {ParamId::mod6_amount, 0.5f},
        {ParamId::modwheel_dest, 1.0f}, {ParamId::age, 0.5f}, {ParamId::tape_wow, 0.5f},
        {ParamId::pulse_on, 1.0f}, {ParamId::pulse_rate, 12.0f}, {ParamId::pulse_pattern, 0xA5A5}, {ParamId::pulse_swing, 0.3f},
        {ParamId::pulse_cutoff, 0.5f}, {ParamId::pulse_depth, 0.9f}, {ParamId::pulse_smooth, 0.3f}};
    const std::vector<Event> events = {noteOn(48), noteOn(60, 80), cc(1, 100)};
    for (bool playing : {true, false}) {
        INFO("transport playing " << playing);
        std::vector<float> refL, refR;
        {
            auto e = makeEngine(settings);
            render(*e, 40000, 4096, refL, refR, events, playing, 1234.0);
        }
        CHECK(rms(refL, 20000, 40000) > 0.001);
        for (int bs : {1, 7, 16, 100, 512}) {
            auto e = makeEngine(settings);
            std::vector<float> l, r;
            render(*e, 40000, bs, l, r, events, playing, 1234.0);
            INFO("block size " << bs);
            CHECK(std::memcmp(l.data(), refL.data(), l.size() * sizeof(float)) == 0);
            CHECK(std::memcmp(r.data(), refR.data(), r.size() * sizeof(float)) == 0);
        }
    }
}

TEST_CASE("mod_wheel_vibrato_and_tremolo_use_lfo1") {
    // Wheel -> vibrato: LFO 1 moves the pitch by up to 0.5 st; LFO 1 routed nowhere.
    VoiceAllocator a;
    a.prepare(48000.0);
    VoiceParams p;
    p.voiceVariance = 0.0f;
    p.drift = 0.0f;
    p.vibratoDepth = 0.5f;
    p.lfoPrev[0] = p.lfoCur[0] = LfoFrame{1.0f, 1.0f, 1.0f};
    a.noteOn(60, 100);
    float l[16] = {}, r[16] = {};
    a.render(l, r, 16, p);
    CHECK(a.voicePitchSemitones(0) == doctest::Approx(60.5f).epsilon(1e-5));

    // Tremolo: amplitude x (1 - depth * (0.5 - 0.5 * lfo1)): lfo1 = -1 at depth 1 silences the voice.
    auto level = [](float lfo, float depth) {
        VoiceAllocator v;
        v.prepare(48000.0);
        VoiceParams q;
        q.tremoloDepth = depth;
        q.lfoPrev[0] = q.lfoCur[0] = LfoFrame{lfo, lfo, lfo};
        q.aenvAttack = 0.001f;
        v.noteOn(60, 127);
        float x[4800] = {}, y[4800] = {};
        v.render(x, y, 4800, q);
        double s = 0.0;
        for (int i = 2400; i < 4800; ++i) s += static_cast<double>(x[i]) * x[i];
        return std::sqrt(s / 2400.0);
    };
    const double full = level(1.0f, 1.0f), half = level(0.0f, 1.0f), none = level(-1.0f, 1.0f);
    CHECK(none < 1e-6);
    CHECK(half == doctest::Approx(full * 0.5).epsilon(0.02));
    CHECK(level(-1.0f, 0.0f) == doctest::Approx(full).epsilon(1e-6));   // tremolo off at depth 0
}
