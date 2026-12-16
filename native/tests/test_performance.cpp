// Performance MIDI and voice modes: poly / unison / mono, glide, bend, sustain and the CC map.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include "midi_file.h"
#include "tapedream/c_api.h"
#include "tapedream/engine.h"
#include "voice/allocator.h"

#include "fx_off.h"

using namespace td;

namespace {

constexpr double kSr = 48000.0;

struct AbsEvent { long time; Event ev; };

Event noteOn(int note, int vel) { return Event{0, EventType::NoteOn, 0, static_cast<uint8_t>(note), static_cast<uint8_t>(vel), 0.0f}; }
Event noteOff(int note) { return Event{0, EventType::NoteOff, 0, static_cast<uint8_t>(note), 0, 0.0f}; }
Event cc(int n, int v) { return Event{0, EventType::ControlChange, 0, static_cast<uint8_t>(n), static_cast<uint8_t>(v), 0.0f}; }
Event bend(float v) { return Event{0, EventType::PitchBend, 0, 0, 0, v}; }

// Renders `total` samples in 512-sample blocks, feeding events with block offsets. Appends to out.
void render(Engine& e, const std::vector<AbsEvent>& events, long from, long total, std::vector<float>& outL, std::vector<float>& outR) {
    size_t next = 0;
    while (next < events.size() && events[next].time < from) ++next;
    std::vector<Event> block;
    long start = from;
    const long end = from + total;
    std::vector<float> l(512), r(512);
    while (start < end) {
        const int n = static_cast<int>(std::min<long>(512, end - start));
        block.clear();
        while (next < events.size() && events[next].time < start + n) {
            Event ev = events[next].ev;
            ev.offset = static_cast<int>(events[next].time - start);
            block.push_back(ev);
            ++next;
        }
        e.process(l.data(), r.data(), n, block.data(), static_cast<int>(block.size()));
        outL.insert(outL.end(), l.begin(), l.begin() + n);
        outR.insert(outR.end(), r.begin(), r.begin() + n);
        start += n;
    }
}

// A pure drift-free sine from osc 2 with a neutral filter and a 1 ms attack (see test_engine.cpp).
void sinePatch(Engine& e) {
    tdtest::fxOff(e);
    e.setParam(ParamId::age, 0.0f);
    e.setParam(ParamId::master_gain, 0.0f);   // 0 dB setting = +6 dB net (fixed makeup in the output stage)
    e.setParam(ParamId::osc1_saw, 0.0f);
    e.setParam(ParamId::osc1_sub, 0.0f);
    e.setParam(ParamId::osc2_wave, 3.0f);
    e.setParam(ParamId::osc2_level, 1.0f);
    e.setParam(ParamId::osc2_fine, 0.0f);
    e.setParam(ParamId::drift, 0.0f);
    e.setParam(ParamId::voice_variance, 0.0f);
    e.setParam(ParamId::cutoff, 20000.0f);
    e.setParam(ParamId::resonance, 0.0f);
    e.setParam(ParamId::filter_drive, 0.0f);
    e.setParam(ParamId::filter_env, 0.0f);
    e.setParam(ParamId::key_track, 0.0f);
    e.setParam(ParamId::filter_velocity, 0.0f);
    e.setParam(ParamId::aftertouch_cutoff, 0.0f);
    e.setParam(ParamId::aenv_attack, 0.001f);
    e.setParam(ParamId::aenv_sustain, 1.0f);
    e.setParam(ParamId::aenv_release, 0.2f);
    e.setParam(ParamId::amp_velocity, 1.0f);
}

std::unique_ptr<Engine> sineEngine(float mode = 0.0f) {
    auto e = std::make_unique<Engine>();
    e->prepare(kSr, 4096);
    tdtest::fxOff(*e);
    sinePatch(*e);
    e->setParam(ParamId::poly_mode, mode);
    e->reset();   // snap the smoothers
    return e;
}

// Frequency from rising zero crossings (interpolated) over [from, from+len).
double measureHz(const std::vector<float>& x, long from, long len) {
    std::vector<double> t;
    for (long i = from + 1; i < from + len && i < static_cast<long>(x.size()); ++i)
        if (x[i - 1] <= 0.0f && x[i] > 0.0f)
            t.push_back(static_cast<double>(i - 1) + static_cast<double>(-x[i - 1]) / static_cast<double>(x[i] - x[i - 1]));
    if (t.size() < 3) return 0.0;
    return kSr * static_cast<double>(t.size() - 1) / (t.back() - t.front());
}

double centsBetween(double hz, double ref) { return 1200.0 * std::log2(hz / ref); }
double noteHz(double midi) { return 440.0 * std::pow(2.0, (midi - 69.0) / 12.0); }

float peakOf(const std::vector<float>& x, long from, long len) {
    float p = 0.0f;
    for (long i = from; i < from + len && i < static_cast<long>(x.size()); ++i) p = std::max(p, std::fabs(x[i]));
    return p;
}

}  // namespace

TEST_CASE("bend_range_two_semitones") {
    auto e = sineEngine();
    std::vector<float> l, r;
    render(*e, {{0, noteOn(69, 100)}, {4800, bend(1.0f)}}, 0, 24000, l, r);
    CHECK(std::fabs(centsBetween(measureHz(l, 2400, 2000), 440.0)) < 1.0);          // before the bend
    CHECK(std::fabs(centsBetween(measureHz(l, 14400, 9600), 440.0) - 200.0) < 1.0);  // +1 -> +200 cents
}

TEST_CASE("unison_uses_all_voices") {
    auto e = sineEngine(1.0f);
    std::vector<float> l, r;
    render(*e, {{0, noteOn(60, 100)}}, 0, 9600, l, r);
    CHECK(e->meters().activeVoices == 8);
    double diff = 0.0;
    for (size_t i = 0; i < l.size(); ++i) diff += std::fabs(l[i] - r[i]);
    CHECK(diff > 1.0);   // the pan spread makes the sides differ

    // Scaling: with no detune and no spread the eight voices add coherently, 8 / sqrt(8) = sqrt(8).
    auto u = sineEngine(1.0f);
    u->setParam(ParamId::unison_detune, 0.0f);
    u->setParam(ParamId::unison_spread, 0.0f);
    u->reset();
    auto p = sineEngine(0.0f);
    std::vector<float> ul, ur, pl, pr;
    render(*u, {{0, noteOn(60, 100)}}, 0, 9600, ul, ur);
    render(*p, {{0, noteOn(60, 100)}}, 0, 9600, pl, pr);
    CHECK(peakOf(ul, 4800, 4800) / peakOf(pl, 4800, 4800) == doctest::Approx(std::sqrt(8.0)).epsilon(0.02));
}

TEST_CASE("unison_detune_and_pan_are_symmetric") {
    VoiceAllocator a;
    a.prepare(kSr);
    a.setMode(VoiceAllocator::Mode::Unison);
    VoiceParams p;
    p.drift = 0.0f;
    p.voiceVariance = 0.0f;
    p.unisonDetune = 40.0f;
    p.unisonSpread = 0.5f;
    a.noteOn(60, 100.0f);
    std::vector<float> l(16, 0.0f), r(16, 0.0f);
    a.render(l.data(), r.data(), 16, p);
    for (int i = 0; i < 8; ++i) {
        const float pos = (2.0f * static_cast<float>(i) - 7.0f) / 7.0f;
        CHECK(a.voicePitchSemitones(i) - 60.0f == doctest::Approx(0.4f * pos).epsilon(1e-4));
        CHECK(a.voicePan(i) == doctest::Approx(0.5f * pos).epsilon(1e-4));
        CHECK(a.voicePitchSemitones(i) + a.voicePitchSemitones(7 - i) == doctest::Approx(120.0f).epsilon(1e-5));
    }
}

TEST_CASE("mono_legato_no_retrigger") {
    auto e = sineEngine(2.0f);
    e->setParam(ParamId::aenv_attack, 0.2f);   // a retrigger would restart this attack
    e->reset();
    std::vector<float> l, r;
    // C4 held, E4 added at 0.8 s (legato), E4 released at 1.5 s (back to C4), C4 released at 2.0 s.
    render(*e, {{0, noteOn(60, 100)}, {38400, noteOn(64, 100)}, {72000, noteOff(64)}, {96000, noteOff(60)}}, 0, 96000 + 4800, l, r);
    const float before = peakOf(l, 38400 - 480, 480);
    const float after = peakOf(l, 38400, 480);
    CHECK(before > 0.1f);
    CHECK(after >= 0.95f * before);
    CHECK(std::fabs(centsBetween(measureHz(l, 43200, 9600), noteHz(64))) < 2.0);
    CHECK(std::fabs(centsBetween(measureHz(l, 76800, 9600), noteHz(60))) < 2.0);   // back to the key still held
    CHECK(e->meters().activeVoices == 1);
    render(*e, {}, 0, 24000, l, r);
    CHECK(e->meters().activeVoices == 0);
}

namespace {

// First window centre (seconds after `t0`) whose pitch is within 10 cents of `target`.
double secondsToWithin10Cents(const std::vector<float>& x, long t0, double target) {
    for (long c = t0; c + 480 < static_cast<long>(x.size()); c += 120) {
        const double hz = measureHz(x, c - 480, 960);
        if (hz > 0.0 && std::fabs(centsBetween(hz, target)) < 10.0) return static_cast<double>(c - t0) / kSr;
    }
    return -1.0;
}

}  // namespace

TEST_CASE("glide_time") {
    auto e = sineEngine(2.0f);
    e->setParam(ParamId::glide, 0.5f);
    e->reset();
    std::vector<float> l, r;
    render(*e, {{0, noteOn(60, 100)}, {24000, noteOn(72, 100)}}, 0, 72000, l, r);
    CHECK(std::fabs(centsBetween(measureHz(l, 14400, 9600), noteHz(60))) < 2.0);   // steady before
    const double t = secondsToWithin10Cents(l, 24000 + 480, noteHz(72));
    CHECK(t > 0.45 - 0.01);
    CHECK(t < 0.55 + 0.01);
    CHECK(std::fabs(centsBetween(measureHz(l, 60000, 9600), noteHz(72))) < 1.0);   // arrives
}

TEST_CASE("glide_in_poly_only_above_5ms") {
    auto run = [](float glide) {
        auto e = sineEngine(0.0f);
        e->setParam(ParamId::glide, glide);
        e->reset();
        std::vector<float> l, r;
        // C4 plays and ends; the next note reuses that voice and starts from its previous note.
        render(*e, {{0, noteOn(60, 100)}, {4800, noteOff(60)}, {48000, noteOn(72, 100)}}, 0, 72000, l, r);
        return centsBetween(measureHz(l, 48000 + 240, 960), noteHz(72));   // 5..25 ms after the onset
    };
    CHECK(std::fabs(run(0.004f)) < 2.0);    // no glide
    CHECK(run(0.3f) < -300.0);              // still gliding up from C4
}

TEST_CASE("sustain_pedal_holds") {
    SUBCASE("poly") {
        auto e = sineEngine();
        std::vector<float> l, r;
        render(*e, {{0, cc(64, 127)}, {16, noteOn(60, 100)}, {32, noteOn(64, 100)}, {4800, noteOff(60)}, {4800, noteOff(64)}, {48000, cc(64, 0)}}, 0, 36000, l, r);
        CHECK(e->meters().activeVoices == 2);
        CHECK(peakOf(l, 30000, 4800) > 0.2f);
        render(*e, {{48000, cc(64, 0)}}, 36000, 36000, l, r);
        CHECK(e->meters().activeVoices == 0);
    }
    SUBCASE("mono") {
        auto e = sineEngine(2.0f);
        std::vector<float> l, r;
        // C4 and E4 pressed; pedal down; E4 released (held by the pedal), pedal up -> back to C4.
        render(*e, {{0, noteOn(60, 100)}, {4800, noteOn(64, 100)}, {9600, cc(64, 127)}, {14400, noteOff(64)}, {48000, cc(64, 0)}}, 0, 96000, l, r);
        CHECK(std::fabs(centsBetween(measureHz(l, 33600, 9600), noteHz(64))) < 2.0);
        CHECK(std::fabs(centsBetween(measureHz(l, 76800, 9600), noteHz(60))) < 2.0);
        std::vector<float> l2, r2;
        render(*e, {{96000, noteOff(60)}}, 96000, 24000, l2, r2);
        CHECK(e->meters().activeVoices == 0);
    }
}

namespace {

void messyRun(float mode) {
    const std::vector<TimedEvent> midi = readMidiFile(std::string(TD_SOURCE_DIR) + "/test-midi/messy.mid");
    REQUIRE(!midi.empty());
    auto e = std::make_unique<Engine>();
    e->prepare(kSr, 4096);
    tdtest::fxOff(*e);
    e->setParam(ParamId::age, 0.0f);
    e->setParam(ParamId::master_gain, 0.0f);   // 0 dB setting = +6 dB net (fixed makeup)
    e->setParam(ParamId::aenv_release, 0.1f);
    e->setParam(ParamId::poly_mode, mode);
    e->reset();
    std::vector<AbsEvent> events;
    int noteOns = 0;
    long last = 0;
    for (const TimedEvent& m : midi) {
        const long t = std::lround(m.seconds * kSr);
        events.push_back({t, Event{0, m.type, m.channel, m.data1, m.data2, m.value}});
        if (m.type == EventType::NoteOn && m.data2 > 0) ++noteOns;
        last = std::max(last, t);
    }
    std::vector<float> l, r;
    render(*e, events, 0, last + static_cast<long>(kSr), l, r);   // 1 s after the last event
    CHECK(e->meters().activeVoices == 0);
    CHECK(peakOf(l, static_cast<long>(l.size()) - 4800, 4800) < 1e-3f);
    if (mode == 0.0f) {
        CHECK(e->voiceNoteStarts() > 0);
        CHECK(e->voiceNoteStarts() <= noteOns);   // no note sounds twice
    }
}

}  // namespace

TEST_CASE("messy_midi_no_stuck_notes") {
    SUBCASE("poly") { messyRun(0.0f); }
    SUBCASE("unison") { messyRun(1.0f); }
    SUBCASE("mono") { messyRun(2.0f); }
}

TEST_CASE("cc_map_momentary_and_sound_off") {
    auto e = sineEngine();
    std::vector<float> l, r;
    render(*e, {{0, cc(80, 127)}, {0, cc(81, 64)}}, 0, 512, l, r);
    CHECK(e->getParam(ParamId::tape_stop) == 1.0f);
    CHECK(e->getParam(ParamId::reverb_freeze) == 1.0f);
    render(*e, {{512, cc(80, 63)}, {512, cc(81, 0)}}, 512, 512, l, r);
    CHECK(e->getParam(ParamId::tape_stop) == 0.0f);
    CHECK(e->getParam(ParamId::reverb_freeze) == 0.0f);

    SUBCASE("cc120_silences_within_the_fade") {
        std::vector<float> a, b;
        render(*e, {{0, noteOn(60, 100)}, {9600, cc(120, 0)}}, 0, 9600 + 512, a, b);
        CHECK(e->meters().activeVoices == 0);
        CHECK(peakOf(a, 9600 + 256, 256) < 1e-4f);
    }
    SUBCASE("cc123_releases_normally_and_clears_the_pedal_set") {
        std::vector<float> a, b;
        render(*e, {{0, cc(64, 127)}, {16, noteOn(60, 100)}, {4800, noteOff(60)}, {9600, cc(123, 0)}}, 0, 9600 + 512, a, b);
        CHECK(e->meters().activeVoices == 1);   // still in its 200 ms release
        render(*e, {}, 0, 24000, a, b);
        CHECK(e->meters().activeVoices == 0);
    }
}

TEST_CASE("velocity_zero_note_on_is_a_note_off") {
    auto e = sineEngine();
    std::vector<float> l, r;
    render(*e, {{0, noteOn(60, 100)}, {4800, noteOn(60, 0)}}, 0, 4800 + 24000, l, r);
    CHECK(e->meters().activeVoices == 0);

    td_engine* c = td_create(kSr, 512);
    REQUIRE(c != nullptr);
    td_set_param(c, static_cast<int>(ParamId::aenv_release), 0.02f);
    td_note_on(c, 60, 100);
    td_process(c, 512);
    td_note_on(c, 60, 0);
    for (int i = 0; i < 20; ++i) td_process(c, 512);
    CHECK(td_meter(c, 2) == 0.0f);   // active voices
    td_destroy(c);
}

TEST_CASE("switching_poly_mode_releases_everything") {
    auto e = sineEngine();
    std::vector<float> l, r;
    render(*e, {{0, noteOn(60, 100)}, {16, noteOn(64, 100)}, {32, noteOn(67, 100)}}, 0, 9600, l, r);
    CHECK(e->meters().activeVoices == 3);
    e->setParam(ParamId::poly_mode, 2.0f);
    render(*e, {}, 0, 24000, l, r);
    CHECK(e->meters().activeVoices == 0);
}
