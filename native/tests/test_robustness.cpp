// Engine hardening: hostile or odd input must never poison the engine, and the sample rate it is
// prepared at must never make it unsafe. (Final-review fix wave; see CLAUDE.md.)
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <vector>

#include "tapedream/c_api.h"
#include "tapedream/engine.h"
#include "test_util.h"

using namespace td;
using tdtest::allFinite;

namespace {

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
constexpr float kInf = std::numeric_limits<float>::infinity();

Event noteOn(int note, int vel) { return Event{0, EventType::NoteOn, 0, static_cast<uint8_t>(note), static_cast<uint8_t>(vel), 0.0f}; }
Event cc(int c, int v) { return Event{0, EventType::ControlChange, 0, static_cast<uint8_t>(c), static_cast<uint8_t>(v), 0.0f}; }

// Plays `blocks` blocks of `n` samples, returning false at the first non-finite sample and the peak through `peak`.
bool runFinite(Engine& e, int blocks, int n, float& peak, const Event* first = nullptr, int nFirst = 0) {
    std::vector<float> l(static_cast<size_t>(n)), r(static_cast<size_t>(n));
    peak = 0.0f;
    for (int b = 0; b < blocks; ++b) {
        e.process(l.data(), r.data(), n, b == 0 ? first : nullptr, b == 0 ? nFirst : 0);
        if (!allFinite(l) || !allFinite(r)) return false;
        for (float v : l) peak = std::max(peak, std::fabs(v));
    }
    return true;
}

std::unique_ptr<Engine> busyEngine(double sr = 48000.0) {
    auto e = std::make_unique<Engine>();
    e->prepare(sr, 512);
    // Feedback paths (echo, reverb, tape) on, so a single NaN would stay in them forever.
    e->setParam(ParamId::echo_mix, 0.4f);
    e->setParam(ParamId::echo_feedback, 0.7f);
    e->setParam(ParamId::reverb_mix, 0.4f);
    e->setParam(ParamId::age, 0.8f);
    e->reset();
    return e;
}

}  // namespace

TEST_CASE("nan_and_inf_bend_and_pressure_do_not_poison_the_engine") {
    for (float bad : {kNaN, kInf, -kInf, 1e30f, -1e30f}) {
        INFO("value " << bad);
        auto e = busyEngine();
        const Event evs[] = {noteOn(60, 100), Event{0, EventType::PitchBend, 0, 0, 0, bad},
                             Event{0, EventType::ChannelPressure, 0, 0, 0, bad}};
        float peak = 0.0f;
        CHECK(runFinite(*e, 4, 512, peak, evs, 3));
        // After the bad event a normal one must leave the engine healthy, and the note must still sound.
        const Event fine[] = {Event{0, EventType::PitchBend, 0, 0, 0, 0.0f}, Event{0, EventType::ChannelPressure, 0, 0, 0, 0.0f}, noteOn(64, 100)};
        CHECK(runFinite(*e, 200, 512, peak, fine, 3));
        CHECK(peak > 0.01f);
    }
}

TEST_CASE("c_api_sanitises_bend_pressure_and_event_values") {
    for (float bad : {kNaN, kInf, -kInf}) {
        INFO("value " << bad);
        td_engine* e = td_create(48000.0, 512);
        td_note_on(e, 60, 100);
        td_pitch_bend(e, bad);
        td_pressure(e, bad);
        td_queue_event(e, 0, static_cast<int>(EventType::PitchBend), 0, 0, 0, bad);
        td_queue_event(e, 0, static_cast<int>(EventType::ChannelPressure), 0, 0, 0, bad);
        bool finite = true;
        float peak = 0.0f;
        for (int b = 0; b < 100; ++b) {
            td_process(e, 512);
            for (int i = 0; i < 512; ++i) {
                finite = finite && std::isfinite(td_left(e)[i]) && std::isfinite(td_right(e)[i]);
                peak = std::max(peak, std::fabs(td_left(e)[i]));
            }
        }
        CHECK(finite);
        CHECK(peak > 0.01f);
        td_destroy(e);
    }
}

TEST_CASE("out_of_range_bend_and_pressure_are_clamped") {
    // A bend of 5 plays the same as a bend of 1; a pressure of -3 the same as 0.
    auto render = [](float bend, float pressure) {
        auto e = std::make_unique<Engine>();
        e->prepare(48000.0, 512);
        e->reset();
        const Event evs[] = {Event{0, EventType::PitchBend, 0, 0, 0, bend}, Event{0, EventType::ChannelPressure, 0, 0, 0, pressure}, noteOn(60, 100)};
        std::vector<float> l(512), r(512), all;
        for (int b = 0; b < 20; ++b) {
            e->process(l.data(), r.data(), 512, b == 0 ? evs : nullptr, b == 0 ? 3 : 0);
            all.insert(all.end(), l.begin(), l.end());
        }
        return all;
    };
    CHECK(render(5.0f, 0.0f) == render(1.0f, 0.0f));
    CHECK(render(-5.0f, 0.0f) == render(-1.0f, 0.0f));
    CHECK(render(0.0f, -3.0f) == render(0.0f, 0.0f));
    CHECK(render(0.0f, 9.0f) == render(0.0f, 1.0f));
    CHECK(render(kNaN, kNaN) == render(0.0f, 0.0f));
}

TEST_CASE("non_finite_transport_position_is_safe") {
    for (double bad : {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity(), 1e300, -1e300}) {
        INFO("position " << bad);
        auto e = busyEngine();
        const Event on = noteOn(60, 100);
        Transport t;
        t.playing = true;
        t.positionSamples = bad;
        e->setTransport(t);
        float peak = 0.0f;
        CHECK(runFinite(*e, 40, 512, peak, &on, 1));
        t.positionSamples = 0.0;
        t.bpm = std::numeric_limits<double>::quiet_NaN();
        e->setTransport(t);
        CHECK(runFinite(*e, 40, 512, peak));
    }
}

TEST_CASE("last_line_guard_zeroes_a_non_finite_block_and_recovers") {
    auto e = busyEngine();
    const Event on = noteOn(60, 100);
    float peak = 0.0f;
    REQUIRE(runFinite(*e, 20, 512, peak, &on, 1));
    e->poisonNextBlockForTest();
    std::vector<float> l(512), r(512);
    e->process(l.data(), r.data(), 512, nullptr, 0);
    CHECK(allFinite(l));
    CHECK(allFinite(r));
    for (float v : l) CHECK(v == 0.0f);
    CHECK(runFinite(*e, 50, 512, peak));   // and the engine carries on, finite
}

TEST_CASE("sustain_pedal_held_before_play_survives_the_fresh_deck_edge") {
    auto e = std::make_unique<Engine>();
    e->prepare(48000.0, 512);
    e->setParam(ParamId::aenv_release, 0.02f);
    e->setParam(ParamId::aenv_sustain, 1.0f);
    e->reset();
    std::vector<float> l(512), r(512);
    // Stopped transport: the pedal goes down.
    const Event pedal = cc(64, 127);
    e->process(l.data(), r.data(), 512, &pedal, 1);
    // Play starts (a silent stopped-to-playing edge: a fresh deck). The note is played and released while the pedal is held.
    Transport t;
    t.playing = true;
    t.positionSamples = 0.0;
    e->setTransport(t);
    const Event on = noteOn(60, 100);
    e->process(l.data(), r.data(), 512, &on, 1);
    const Event off{0, EventType::NoteOff, 0, 60, 0, 0.0f};
    t.positionSamples = 512.0;
    e->setTransport(t);
    e->process(l.data(), r.data(), 512, &off, 1);
    for (int b = 2; b < 100; ++b) {   // 1 s, far longer than the 20 ms release
        t.positionSamples = 512.0 * b;
        e->setTransport(t);
        e->process(l.data(), r.data(), 512, nullptr, 0);
    }
    CHECK(e->meters().activeVoices == 1);   // still held by the pedal
    // Pedal up releases it.
    const Event up = cc(64, 0);
    t.positionSamples = 512.0 * 100;
    e->setTransport(t);
    e->process(l.data(), r.data(), 512, &up, 1);
    for (int b = 101; b < 200; ++b) {
        t.positionSamples = 512.0 * b;
        e->setTransport(t);
        e->process(l.data(), r.data(), 512, nullptr, 0);
    }
    CHECK(e->meters().activeVoices == 0);
}

TEST_CASE("c_api_process_of_zero_frames_keeps_queued_events") {
    td_engine* e = td_create(48000.0, 512);
    td_note_on(e, 60, 100);
    td_process(e, 0);   // nothing to render: the queued note-on must wait for the next call
    float peak = 0.0f;
    for (int b = 0; b < 40; ++b) {
        td_process(e, 512);
        for (int i = 0; i < 512; ++i) peak = std::max(peak, std::fabs(td_left(e)[i]));
    }
    CHECK(peak > 0.01f);
    td_destroy(e);
}

TEST_CASE("unsupported_sample_rates_fall_back_to_a_safe_engine") {
    // 0, NaN and negative rates, and rates far outside 44.1 to 96 kHz, must still give a working, finite engine.
    for (double sr : {0.0, -48000.0, std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(), 8000.0, 16000.0, 24000.0, 192000.0, 1e9}) {
        INFO("rate " << sr);
        auto e = busyEngine(sr);
        const Event on = noteOn(60, 100);
        float peak = 0.0f;
        CHECK(runFinite(*e, 100, 512, peak, &on, 1));
        CHECK(peak > 0.01f);
        CHECK(e->sampleRate() >= 44100.0);
        CHECK(e->sampleRate() <= 96000.0);
    }
    for (double sr : {44100.0, 48000.0, 88200.0, 96000.0}) {
        auto e = busyEngine(sr);
        CHECK(e->sampleRate() == sr);   // the supported rates are untouched
    }
    td_engine* c = td_create(16000.0, 512);
    CHECK(c != nullptr);
    td_note_on(c, 60, 100);
    td_process(c, 512);
    CHECK(std::isfinite(td_left(c)[100]));
    td_destroy(c);
}

namespace {

// The long_run_extremes settings (native/tests/test_tracking_stop.cpp), reverb freeze held after the reset.
void applyExtremes(Engine& e) {
    const std::pair<ParamId, float> p[] = {
        {ParamId::resonance, 1.0f},       {ParamId::echo_feedback, 1.1f},    {ParamId::reverb_shimmer, 1.0f},
        {ParamId::echo_mix, 0.5f},        {ParamId::reverb_mix, 0.6f},       {ParamId::chorus_mode, 3.0f},
        {ParamId::age, 1.0f},             {ParamId::tracking, 1.0f},         {ParamId::tape_drive, 1.0f},
        {ParamId::tape_bump, 1.0f},       {ParamId::tape_hf_loss, 1.0f},     {ParamId::tape_wow, 1.0f},
        {ParamId::tape_flutter, 1.0f},    {ParamId::tape_drift, 1.0f},       {ParamId::tape_sag, 1.0f},
        {ParamId::tape_dropouts, 1.0f},   {ParamId::tape_dropout_depth, 1.0f}, {ParamId::tape_azimuth, 1.0f},
        {ParamId::tape_print, 1.0f},      {ParamId::tape_generations, 6.0f}, {ParamId::hiss, 1.0f},
        {ParamId::hum, 1.0f},             {ParamId::crackle, 1.0f},          {ParamId::rumble, 1.0f},
        {ParamId::master_gain, 6.0f}};
    for (const auto& kv : p) e.setParam(kv.first, kv.second);
}

}  // namespace

TEST_CASE("extremes_stay_finite_and_bounded_at_every_supported_rate") {
    for (double sr : {44100.0, 48000.0, 88200.0, 96000.0}) {
        INFO("rate " << sr);
        Engine e;
        e.prepare(sr, 512);
        applyExtremes(e);
        e.reset();
        e.setParam(ParamId::reverb_freeze, 1.0f);   // momentary: held after the reset
        REQUIRE(e.getParam(ParamId::reverb_freeze) == 1.0f);
        const Event chord[] = {noteOn(36, 100), noteOn(48, 100), noteOn(55, 100), noteOn(60, 100), noteOn(64, 100), noteOn(67, 100), noteOn(72, 100)};
        float peak = 0.0f;
        CHECK(runFinite(e, static_cast<int>(8.0 * sr / 512.0), 512, peak, chord, 7));
        CHECK(peak > 0.01f);
        CHECK(peak <= 0.9716f);   // -0.25 dBFS ceiling
    }
}

TEST_CASE("engine_tails_never_touch_a_denormal_without_flush_to_zero") {
    // The WASM build has no flush-to-zero: the DSP's own guards must keep the feedback paths out of denormals. With the
    // hardware flag cleared (x86 and arm64) the CPU's sticky exception flags say exactly whether a denormal operand or
    // an underflowing result ever occurred, so this is deterministic (a timing test cannot be: denormal windows are
    // short and the loaded runner is noisy). With the guards in core/ knocked out the flags are set (checked by hand when
    // this test was written: MXCSR 0x32 against 0x20), and so is the subnormal count in the output.
    Engine e;
    e.prepare(48000.0, 512);
    e.disableFlushToZeroForTest();
    // Short echo repeats and a short reverb decay, so the tails run through the denormal range within seconds.
    const std::pair<ParamId, float> p[] = {{ParamId::echo_mix, 0.6f}, {ParamId::echo_feedback, 0.9f}, {ParamId::echo_time, 10.0f}, {ParamId::reverb_mix, 0.8f},
                                           {ParamId::reverb_decay, 0.2f}, {ParamId::reverb_shimmer, 0.5f}, {ParamId::chorus_mode, 3.0f},
                                           {ParamId::age, 0.5f}, {ParamId::hiss, 0.0f}, {ParamId::hum, 0.0f}, {ParamId::crackle, 0.0f},
                                           {ParamId::rumble, 0.0f}, {ParamId::aenv_release, 0.05f}};
    for (const auto& kv : p) e.setParam(kv.first, kv.second);
    e.reset();
    std::vector<float> l(512), r(512);
    const Event chord[] = {noteOn(48, 127), noteOn(60, 127), noteOn(67, 127)};
    for (int b = 0; b < 188; ++b) e.process(l.data(), r.data(), 512, b == 0 ? chord : nullptr, b == 0 ? 3 : 0);   // 2 s held
    const Event off[] = {Event{0, EventType::NoteOff, 0, 48, 0, 0.0f}, Event{0, EventType::NoteOff, 0, 60, 0, 0.0f}, Event{0, EventType::NoteOff, 0, 67, 0, 0.0f}};
    e.process(l.data(), r.data(), 512, off, 3);
    tdtest::clearDenormalFlags();
    long subnormals = 0;
    float lastPeak = 1.0f;
    for (int b = 0; b < 94 * 10; ++b) {   // ten seconds of silence after the release
        e.process(l.data(), r.data(), 512, nullptr, 0);
        lastPeak = 0.0f;
        for (int i = 0; i < 512; ++i) {
            const float a = l[static_cast<size_t>(i)], c = r[static_cast<size_t>(i)];
            if (std::fpclassify(a) == FP_SUBNORMAL || std::fpclassify(c) == FP_SUBNORMAL) ++subnormals;
            lastPeak = std::max(lastPeak, std::max(std::fabs(a), std::fabs(c)));
        }
    }
    const bool flagged = tdtest::denormalFlagsSet();
    CHECK(subnormals == 0);
    CHECK(!flagged);   // no denormal operand and no underflow anywhere in the engine
    CHECK(lastPeak < 1e-4f);   // the tails ran down from about 0.03 to the chorus hiss floor (so the test walked through the dangerous range)
}

namespace {

// A bright saw through a low filter: how much of the signal is high-frequency (RMS of the first difference over
// the RMS of the signal) tells how far the cutoff is open.
double brightness(const std::vector<float>& x, size_t from) {
    double d = 0.0, s = 0.0;
    for (size_t i = from + 1; i < x.size(); ++i) {
        const double a = static_cast<double>(x[i]), b = static_cast<double>(x[i - 1]);
        d += (a - b) * (a - b);
        s += a * a;
    }
    return std::sqrt(d / (s + 1e-30));
}

std::vector<float> darkSaw(const std::vector<Event>& events, ParamId id, float value) {
    Engine e;
    e.prepare(48000.0, 512);
    e.setParam(ParamId::echo_mix, 0.0f);
    e.setParam(ParamId::reverb_mix, 0.0f);
    e.setParam(ParamId::chorus_mode, 0.0f);
    e.setParam(ParamId::age, 0.0f);
    e.setParam(ParamId::cutoff, 400.0f);
    e.setParam(ParamId::filter_env, 0.0f);
    e.setParam(ParamId::key_track, 0.0f);
    e.setParam(ParamId::resonance, 0.0f);
    e.setParam(ParamId::osc1_saw, 1.0f);
    e.setParam(ParamId::drift, 0.0f);
    e.setParam(id, value);
    e.reset();
    std::vector<float> l(512), r(512), all;
    for (int b = 0; b < 60; ++b) {
        e.process(l.data(), r.data(), 512, b == 0 ? events.data() : nullptr, b == 0 ? static_cast<int>(events.size()) : 0);
        all.insert(all.end(), l.begin(), l.end());
    }
    return all;
}

}  // namespace

TEST_CASE("channel_pressure_opens_the_filter_end_to_end") {
    const Event press{0, EventType::ChannelPressure, 0, 0, 0, 1.0f};
    const double closed = brightness(darkSaw({noteOn(48, 100)}, ParamId::aftertouch_cutoff, 1.0f), 24000);
    const double open = brightness(darkSaw({noteOn(48, 100), press}, ParamId::aftertouch_cutoff, 1.0f), 24000);
    CHECK(open > 1.5 * closed);
    // With the aftertouch amount at 0 the pressure does nothing.
    const double none = brightness(darkSaw({noteOn(48, 100), press}, ParamId::aftertouch_cutoff, 0.0f), 24000);
    CHECK(none == doctest::Approx(closed).epsilon(0.02));
}

TEST_CASE("mod_wheel_opens_the_filter_when_it_is_the_destination") {
    const Event wheel = cc(1, 127);
    const double base = brightness(darkSaw({noteOn(48, 100)}, ParamId::modwheel_dest, 2.0f), 24000);   // 2 = cutoff
    const double open = brightness(darkSaw({noteOn(48, 100), wheel}, ParamId::modwheel_dest, 2.0f), 24000);
    CHECK(open > 1.5 * base);
    const double elsewhere = brightness(darkSaw({noteOn(48, 100), wheel}, ParamId::modwheel_dest, 3.0f), 24000);   // 3 = tremolo
    CHECK(elsewhere < 1.2 * base);
}
