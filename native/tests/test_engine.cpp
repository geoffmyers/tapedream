#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

#include "tapedream/c_api.h"
#include "tapedream/engine.h"
#include "voice/allocator.h"

#include "fx_off.h"

using namespace td;

namespace {

struct AbsEvent { long time; Event ev; };

Event noteOn(int note, int vel) { return Event{0, EventType::NoteOn, 0, static_cast<uint8_t>(note), static_cast<uint8_t>(vel), 0.0f}; }
Event noteOff(int note) { return Event{0, EventType::NoteOff, 0, static_cast<uint8_t>(note), 0, 0.0f}; }

struct ParamChange { long time; ParamId id; float value; };

// Renders `total` samples, split into blocks of `blockSize`, feeding events with block offsets.
// Param changes (times on a grid tick) end the current block so setParam is called at that time.
void render(Engine& e, const std::vector<AbsEvent>& events, int total, int blockSize,
            std::vector<float>& outL, std::vector<float>& outR,
            const std::vector<ParamChange>& params = {}) {
    outL.assign(static_cast<size_t>(total), 0.0f);
    outR.assign(static_cast<size_t>(total), 0.0f);
    size_t next = 0, nextParam = 0;
    std::vector<Event> block;
    int start = 0;
    while (start < total) {
        while (nextParam < params.size() && params[nextParam].time <= start) {
            e.setParam(params[nextParam].id, params[nextParam].value);
            ++nextParam;
        }
        int n = std::min(blockSize, total - start);
        if (nextParam < params.size() && params[nextParam].time < start + n)
            n = static_cast<int>(params[nextParam].time - start);
        block.clear();
        while (next < events.size() && events[next].time < start + n) {
            Event ev = events[next].ev;
            ev.offset = static_cast<int>(events[next].time - start);
            block.push_back(ev);
            ++next;
        }
        e.process(outL.data() + start, outR.data() + start, n, block.data(), static_cast<int>(block.size()));
        start += n;
    }
}

std::unique_ptr<Engine> makeEngine(double sr = 48000.0, int maxBlock = 4096) {
    auto e = std::make_unique<Engine>();
    e->prepare(sr, maxBlock);
    tdtest::fxOff(*e);
    // These tests check the synth voices: no tape wear (Age 0 leaves only the 1.5 ms latency) and a master_gain of 0 dB, which is +6 dB net (the output stage adds a fixed +6 dB makeup).
    e->setParam(ParamId::age, 0.0f);
    e->setParam(ParamId::master_gain, 0.0f);   // +6 dB net
    e->reset();
    return e;
}

// The default amp release is 1.2 s; tests that wait for a note to end use a short one.
constexpr float kShortRelease = 0.02f;

// A pure, drift-free sine from osc 2 (osc 1 silent): smooth waveform for the click and pitch tests.
void sinePatch(Engine& e) {
    tdtest::fxOff(e);
    e.setParam(ParamId::age, 0.0f);          // no tape wear or noise floor
    e.setParam(ParamId::master_gain, 0.0f);  // +6 dB net (fixed makeup), not unity
    e.setParam(ParamId::osc1_saw, 0.0f);
    e.setParam(ParamId::osc1_sub, 0.0f);
    e.setParam(ParamId::osc2_wave, 3.0f);
    e.setParam(ParamId::osc2_level, 1.0f);
    e.setParam(ParamId::osc2_fine, 0.0f);
    e.setParam(ParamId::drift, 0.0f);
    e.setParam(ParamId::voice_variance, 0.0f);
    // The filter is wide open and neutral, the amp envelope is a 1 ms attack, full sustain and a
    // 200 ms release, and velocity scales linearly: the voice behaves like a bare sine.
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
    e.reset();   // snap the smoothers to the new values so no ramp colours the first 20 ms
}

// Frequency from rising zero crossings, interpolated, over the steady part of the signal.
double measureHz(const std::vector<float>& x, double sr) {
    std::vector<double> t;
    for (size_t i = 1; i < x.size(); ++i)
        if (x[i - 1] <= 0.0f && x[i] > 0.0f)
            t.push_back(static_cast<double>(i - 1) + static_cast<double>(-x[i - 1]) / static_cast<double>(x[i] - x[i - 1]));
    if (t.size() < 3) return 0.0;
    return sr * static_cast<double>(t.size() - 1) / (t.back() - t.front());
}

}  // namespace

namespace {
void blockSizeIndependenceAt(double sr) {
    const Event bend{0, EventType::PitchBend, 0, 0, 0, 0.5f};
    const Event pressure{0, EventType::ChannelPressure, 0, 0, 0, 0.8f};
    const Event modWheel{0, EventType::ControlChange, 0, 1, 90, 0.0f};
    const Event pedalDown{0, EventType::ControlChange, 0, 64, 127, 0.0f};
    const Event pedalUp{0, EventType::ControlChange, 0, 64, 0, 0.0f};
    const std::vector<AbsEvent> events = {
        {0, noteOn(69, 100)},
        {500, bend},
        {1000, noteOn(72, 90)},
        {1001, noteOn(76, 80)},
        {1005, noteOff(76)},
        {2000, modWheel},
        {2500, pressure},
        {3000, pedalDown},
        {4800, noteOff(69)},
        {6000, pedalUp},
        {9001, noteOff(72)},
    };
    // Param changes on grid ticks; the run ends mid-glide (master_gain glides 960 samples).
    const std::vector<ParamChange> params = {
        // An LFO route (global LFO 1 -> cutoff, per-voice LFO 2 -> pan) and Pulse, from the start.
        {0, ParamId::lfo1_rate, 4.0f}, {0, ParamId::mod1_src, 1.0f}, {0, ParamId::mod1_dst, 4.0f}, {0, ParamId::mod1_amount, 0.5f},
        {0, ParamId::lfo2_mode, 1.0f}, {0, ParamId::mod2_src, 2.0f}, {0, ParamId::mod2_dst, 7.0f}, {0, ParamId::mod2_amount, 0.7f},
        {0, ParamId::pulse_on, 1.0f}, {0, ParamId::pulse_rate, 12.0f}, {0, ParamId::pulse_pattern, 0xB6B6}, {0, ParamId::pulse_cutoff, 0.4f},
        // The effects: chorus I+II, ping-pong echo (synced) with feedback and wow, shimmer reverb that freezes mid-run.
        {0, ParamId::chorus_mode, 3.0f}, {0, ParamId::chorus_mix, 0.7f}, {0, ParamId::chorus_noise, 1.0f},
        {0, ParamId::echo_type, 2.0f}, {0, ParamId::echo_sync, 7.0f}, {0, ParamId::echo_feedback, 0.6f}, {0, ParamId::echo_wow, 1.0f}, {0, ParamId::echo_mix, 0.4f},
        {0, ParamId::reverb_shimmer, 0.6f}, {0, ParamId::reverb_mod, 1.0f}, {0, ParamId::reverb_mix, 0.4f}, {0, ParamId::reverb_predelay, 40.0f},
        {2000, ParamId::echo_sync, 0.0f}, {2000, ParamId::echo_time, 700.0f},
        // Tracking errors (offset plus drift wander) and a tape stop that is released mid-run.
        {0, ParamId::age, 1.0f}, {0, ParamId::tracking, 0.8f}, {0, ParamId::tracking_drift, 1.0f},
        {0, ParamId::tape_stop_time, 0.1f}, {0, ParamId::tape_start_time, 0.1f},
        {1008, ParamId::tape_stop, 1.0f}, {7008, ParamId::tape_stop, 0.0f},
        {3200, ParamId::master_gain, 0.0f},
        {7008, ParamId::reverb_freeze, 1.0f}, {7008, ParamId::echo_type, 0.0f},
        {11008, ParamId::master_gain, -18.0f},
        {11008, ParamId::width, 0.25f},
    };
    const int total = 11500;
    std::vector<float> refL, refR;
    float refGain, refWidth;
    {
        auto e = makeEngine(sr);
        render(*e, events, total, 4096, refL, refR, params);
        refGain = e->smoothedParam(ParamId::master_gain);
        refWidth = e->smoothedParam(ParamId::width);
    }
    CHECK(*std::max_element(refL.begin(), refL.end()) > 0.01f);
    CHECK(refGain > -18.0f);    // still gliding at the end
    CHECK(refGain < 0.0f);
    for (int bs : {1, 7, 16, 128, 512, 4096}) {
        auto e = makeEngine(sr);
        std::vector<float> l, r;
        render(*e, events, total, bs, l, r, params);
        INFO("rate " << sr << " block size " << bs);
        CHECK(std::memcmp(l.data(), refL.data(), l.size() * sizeof(float)) == 0);
        CHECK(std::memcmp(r.data(), refR.data(), r.size() * sizeof(float)) == 0);
        const float g = e->smoothedParam(ParamId::master_gain), w = e->smoothedParam(ParamId::width);
        CHECK(std::memcmp(&g, &refGain, sizeof g) == 0);
        CHECK(std::memcmp(&w, &refWidth, sizeof w) == 0);
    }
}
}  // namespace

TEST_CASE("block_size_independence") {
    // Bit-exact at every supported rate (the grid, the smoothers and every effect run in samples, not seconds).
    for (double sr : {44100.0, 48000.0, 88200.0, 96000.0}) blockSizeIndependenceAt(sr);
}

// At Age 0 the tape machine is a pure delay of 1.5 ms (72 samples at 48 kHz).
constexpr int kTapeLatency = 72;

TEST_CASE("events_quantised_to_grid") {
    // CEIL to the grid: an event at absolute 1000 applies at the first tick >= 1000, which is 1008.
    for (int bs : {1, 7, 16, 100, 512, 4096}) {
        auto e = makeEngine();
        std::vector<float> l, r;
        render(*e, {{1000, noteOn(69, 100)}}, 1100 + kTapeLatency, bs, l, r);
        INFO("block size " << bs);
        CHECK(l[1007 + kTapeLatency] == 0.0f);
        CHECK(l[1008 + kTapeLatency] != 0.0f);
        CHECK(l[1000 + kTapeLatency] == 0.0f);
    }
    // An event exactly on a tick applies at that tick.
    auto e = makeEngine();
    std::vector<float> l, r;
    render(*e, {{992, noteOn(69, 100)}}, 1100, 64, l, r);
    CHECK(l[991 + kTapeLatency] == 0.0f);
    CHECK(l[992 + kTapeLatency] != 0.0f);
}

TEST_CASE("ninth_note_steals_oldest_released") {
    VoiceAllocator a;
    a.prepare(48000.0);
    int idx[8];
    for (int i = 0; i < 8; ++i) idx[i] = a.noteOn(60 + i, 100.0f);
    for (int i = 0; i < 8; ++i) CHECK(idx[i] == i);   // eight distinct voices
    CHECK(a.activeVoices() == 8);
    a.noteOff(63);    // released later than 62 but older than 66
    a.noteOff(66);
    a.noteOff(62);
    // Oldest released by note-on age is note 62 (voice 2).
    CHECK(a.noteOn(80, 100.0f) == 2);
    CHECK(a.voiceNote(2) == 80);
    // Next steal: note 63 (voice 3), then 66 (voice 6), then oldest held (note 60, voice 0).
    CHECK(a.noteOn(81, 100.0f) == 3);
    CHECK(a.noteOn(82, 100.0f) == 6);
    CHECK(a.noteOn(83, 100.0f) == 0);
}

TEST_CASE("sustain_pedal_holds_released_notes") {
    VoiceAllocator a;
    a.prepare(48000.0);
    VoiceParams p;
    p.aenvRelease = 0.05f;                                // 50 ms release: idle within ~90 ms
    a.noteOn(60, 100.0f);
    a.setSustain(true);
    a.noteOff(60);
    std::vector<float> l(48000, 0.0f), r(48000, 0.0f);
    a.render(l.data(), r.data(), 48000, p);               // 1 s: still sounding
    CHECK(a.activeVoices() == 1);
    a.setSustain(false);
    a.render(l.data(), r.data(), 9600, p);                // 200 ms > the release
    CHECK(a.activeVoices() == 0);
}

namespace {
// Voice 0 is a loud A4; seven barely audible low notes fill the other voices.
std::vector<AbsEvent> eightVoices() {
    std::vector<AbsEvent> ev;
    ev.push_back({0, noteOn(69, 127)});
    for (int i = 0; i < 7; ++i) ev.push_back({0, noteOn(40 + i, 1)});
    return ev;
}
float maxJump(const std::vector<float>& x, int from, int to) {
    float m = 0.0f;
    for (int i = from; i < to; ++i) m = std::max(m, std::fabs(x[i] - x[i - 1]));
    return m;
}
float peakIn(const std::vector<float>& x, int from, int to) {
    float m = 0.0f;
    for (int i = from; i < to; ++i) m = std::max(m, std::fabs(x[i]));
    return m;
}
}  // namespace

TEST_CASE("steal_is_declicked") {
    // A4 (voice 0, amplitude 0.2) is held and stolen on tick 4832, where its sine is near a
    // peak (phase ~0.30 cycles): a hard cut would jump by ~0.19, far above the 0.05 limit.
    auto ev = eightVoices();
    ev.push_back({4832, noteOn(72, 127)});
    auto e = makeEngine();
    sinePatch(*e);
    std::vector<float> l, r;
    render(*e, ev, 9600, 512, l, r);
    CHECK(peakIn(l, 4700 + kTapeLatency, 4832 + kTapeLatency) > 0.15f);             // the stolen voice was loud
    CHECK(maxJump(l, 4700 + kTapeLatency, 5400 + kTapeLatency) < 0.05f);           // fade out + attack of the new note: no click
    // The stolen note's replacement sounds after the 2 ms fade (96 samples) and attack.
    CHECK(peakIn(l, 4832 + 96 + 96 + kTapeLatency, 4832 + 96 + 96 + 200 + kTapeLatency) > 0.15f);
    CHECK(e->meters().activeVoices == 8);
}

TEST_CASE("steal_of_a_releasing_voice_starts_after_2ms_not_the_remaining_release") {
    // Voice 0 is released at 4000 (200 ms release = 9600 samples) and is the oldest released
    // voice, so the note-on at 4800 steals it mid-release: the fade is shortened to 2 ms.
    auto ev = eightVoices();
    ev.push_back({4000, noteOff(69)});
    ev.push_back({4800, noteOn(72, 127)});
    auto e = makeEngine();
    sinePatch(*e);
    std::vector<float> l, r;
    render(*e, ev, 9600, 512, l, r);
    CHECK(peakIn(l, 4700 + kTapeLatency, 4800 + kTapeLatency) > 0.1f);             // still releasing before the steal
    CHECK(peakIn(l, 4800 + 96 + 96 + kTapeLatency, 4800 + 96 + 96 + 200 + kTapeLatency) > 0.15f);   // new note audible ~4 ms later
    CHECK(maxJump(l, 4700 + kTapeLatency, 5400 + kTapeLatency) < 0.05f);
}

TEST_CASE("reprepare_changes_rate") {
    auto e = std::make_unique<Engine>();
    e->prepare(48000.0, 512);
    tdtest::fxOff(*e);
    sinePatch(*e);
    std::vector<float> l, r;
    render(*e, {{0, noteOn(69, 100)}}, 96000, 512, l, r);
    CHECK(std::fabs(measureHz(l, 48000.0) - 440.0) < 0.5);
    for (float v : l) REQUIRE(std::isfinite(v));

    e->prepare(96000.0, 256);   // no reset() in between
    CHECK(e->sampleRate() == 96000.0);
    render(*e, {{0, noteOn(69, 100)}}, 192000, 256, l, r);
    CHECK(std::fabs(measureHz(l, 96000.0) - 440.0) < 0.5);
    for (float v : l) REQUIRE(std::isfinite(v));
}

TEST_CASE("sustain_cc_holds_a_released_note_until_the_pedal_goes_up") {
    auto e = makeEngine();
    e->setParam(ParamId::aenv_release, kShortRelease);
    std::vector<float> l, r;
    const Event pedalDown{0, EventType::ControlChange, 0, 64, 127, 0.0f};
    const Event pedalUp{0, EventType::ControlChange, 0, 64, 0, 0.0f};
    render(*e, {{0, pedalDown}, {1, noteOn(60, 100)}, {100, noteOff(60)}}, 9600, 512, l, r);
    CHECK(e->meters().activeVoices == 1);   // pedal holds it
    render(*e, {{9600, pedalUp}}, 9700 + 4800, 512, l, r);
    CHECK(e->meters().activeVoices == 0);
}

TEST_CASE("params_clamp_and_smooth") {
    auto e = makeEngine();
    const ParamId id = ParamId::master_gain;   // -24..6 dB, smoothed 20 ms
    e->setParam(id, 100.0f);
    CHECK(e->getParam(id) == 6.0f);
    e->setParam(id, -3.0f);
    std::vector<float> l(2048), r(2048);
    e->process(l.data(), r.data(), 16, nullptr, 0);
    CHECK(e->smoothedParam(id) != -3.0f);   // still gliding after one tick
    e->process(l.data(), r.data(), 2048, nullptr, 0);
    CHECK(e->smoothedParam(id) == -3.0f);   // landed exactly
}

TEST_CASE("c_api_roundtrip") {
    td_engine* e = td_create(48000.0, 512);
    REQUIRE(e != nullptr);
    CHECK(td_num_params() == kNumParams);
    for (int i = 0; i < td_num_params(); ++i) {
        td_set_param(e, i, kParamInfo[i].max);
        CHECK(td_get_param(e, i) == kParamInfo[i].max);
        td_set_param(e, i, kParamInfo[i].max + 1000.0f);   // beyond the range clamps
        CHECK(td_get_param(e, i) == kParamInfo[i].max);
        td_set_param(e, i, kParamInfo[i].min - 1000.0f);
        CHECK(td_get_param(e, i) == kParamInfo[i].min);
        td_set_param(e, i, kParamInfo[i].max);
    }
    // Every parameter was loaded at max, momentary buttons included; a reset (as after a preset load) releases them.
    td_reset(e);
    for (int i = 0; i < td_num_params(); ++i)
        if (kParamInfo[i].momentary) CHECK(td_get_param(e, i) == kParamInfo[i].def);
    td_set_param(e, static_cast<int>(ParamId::aenv_attack), 0.001f);   // max attack (10 s) would keep the first second quiet
    td_set_transport(e, 1, 0.0, 120.0);
    td_note_on(e, 69, 100);
    td_cc(e, 64, 127);
    td_pitch_bend(e, 0.25f);
    td_pressure(e, 0.5f);
    bool finite = true;
    float peak = 0.0f;
    for (int b = 0; b < 94; ++b) {   // ~1 s
        td_process(e, 512);
        for (int i = 0; i < 512; ++i) {
            finite = finite && std::isfinite(td_left(e)[i]) && std::isfinite(td_right(e)[i]);
            peak = std::max(peak, std::fabs(td_left(e)[i]));
        }
    }
    CHECK(finite);
    CHECK(peak > 0.05f);
    CHECK(td_meter(e, 0) > 0.0f);
    CHECK(td_meter(e, 2) == 1.0f);
    CHECK(td_meter(e, 3) > 0.8f);    // tape speed 1 +- wow, flutter, drift, sag (every control at max)
    CHECK(td_meter(e, 3) < 1.2f);
    CHECK(std::fabs(td_meter(e, 4)) <= 1.0f);
    CHECK(td_meter(e, 5) >= 0.0f);
    CHECK(td_meter(e, 5) <= 1.0f);
    td_process(e, 100000);           // clamped to maxBlock, no overrun
    td_destroy(e);
}

TEST_CASE("c_api_queue_overflow_keeps_note_offs_and_pedal") {
    td_engine* e = td_create(48000.0, 512);
    td_set_param(e, static_cast<int>(ParamId::aenv_release), kShortRelease);
    td_note_on(e, 60, 100);
    td_cc(e, 64, 127);
    td_note_off(e, 60);                                    // held by the pedal
    for (int i = 0; i < 3000; ++i) td_cc(e, 7, i % 128);   // floods the 1024-event queue
    for (int i = 0; i < 3000; ++i) td_pitch_bend(e, 0.1f);
    td_process(e, 512);
    for (int i = 0; i < 10; ++i) td_process(e, 512);
    CHECK(td_meter(e, 2) == 1.0f);                         // the note sounds: the pedal (which survived the flood) still holds it
    td_cc(e, 64, 0);                                       // pedal up must survive too
    td_process(e, 512);
    for (int i = 0; i < 10; ++i) td_process(e, 512);       // release finishes within 50 ms
    CHECK(td_meter(e, 2) == 0.0f);

    // A queue full of note-ons: the note-off still gets in (an old note-on is dropped).
    for (int i = 0; i < 3000; ++i) td_note_on(e, 70, 100);
    td_note_off(e, 70);
    for (int i = 0; i < 12; ++i) td_process(e, 512);
    CHECK(td_meter(e, 2) == 0.0f);
    td_destroy(e);
}

TEST_CASE("engine_queue_overflow_keeps_note_offs_and_pedal") {
    auto e = makeEngine(48000.0, 512);
    e->setParam(ParamId::aenv_release, kShortRelease);
    std::vector<Event> ev;
    ev.push_back(noteOn(60, 100));
    ev.push_back(Event{0, EventType::ControlChange, 0, 64, 127, 0.0f});
    ev.push_back(noteOff(60));
    for (int i = 0; i < 3000; ++i) ev.push_back(Event{0, EventType::ControlChange, 0, 7, static_cast<uint8_t>(i % 128), 0.0f});
    std::vector<float> l(512), r(512);
    e->process(l.data(), r.data(), 512, ev.data(), static_cast<int>(ev.size()));
    for (int i = 0; i < 12; ++i) e->process(l.data(), r.data(), 512, nullptr, 0);
    CHECK(e->meters().activeVoices == 1);   // the note sounds: the pedal (which survived the flood) still holds it
    const Event pedalUp{0, EventType::ControlChange, 0, 64, 0, 0.0f};
    e->process(l.data(), r.data(), 512, &pedalUp, 1);
    for (int i = 0; i < 12; ++i) e->process(l.data(), r.data(), 512, nullptr, 0);
    CHECK(e->meters().activeVoices == 0);

    ev.assign(3000, noteOn(70, 100));
    ev.push_back(noteOff(70));
    e->process(l.data(), r.data(), 512, ev.data(), static_cast<int>(ev.size()));
    for (int i = 0; i < 12; ++i) e->process(l.data(), r.data(), 512, nullptr, 0);
    CHECK(e->meters().activeVoices == 0);
}

TEST_CASE("c_api_queue_event_places_events_at_exact_offsets") {
    // td_queue_event(offset N) must match Engine::process with the same events at offset N, bit for
    // bit. The tape line delays the note by its latency, so render enough blocks to hear it.
    constexpr int kBlocks = 120;
    auto renderRef = [&](int off1, int off2) {
        Engine eng;
        eng.prepare(48000.0, 512);
        eng.setParam(ParamId::aenv_attack, 0.001f);
        eng.reset();
        std::vector<float> l(512), r(512), out;
        const Event evs[2] = {{off1, EventType::NoteOn, 0, 60, 100, 0.0f}, {off2, EventType::NoteOn, 0, 67, 90, 0.0f}};
        for (int b = 0; b < kBlocks; ++b) {
            eng.process(l.data(), r.data(), 512, b == 0 ? evs : nullptr, b == 0 ? 2 : 0);
            out.insert(out.end(), l.begin(), l.end());
        }
        return out;
    };
    auto renderApi = [&](int off1, int off2) {
        td_engine* e = td_create(48000.0, 512);
        td_set_param(e, static_cast<int>(ParamId::aenv_attack), 0.001f);
        td_reset(e);
        td_queue_event(e, off1, static_cast<int>(EventType::NoteOn), 0, 60, 100, 0.0f);
        td_queue_event(e, off2, static_cast<int>(EventType::NoteOn), 0, 67, 90, 0.0f);
        std::vector<float> out;
        for (int b = 0; b < kBlocks; ++b) {
            td_process(e, 512);
            out.insert(out.end(), td_left(e), td_left(e) + 512);
        }
        // Out-of-range input is sanitised: unknown type ignored (a note-on of an unused note would start a voice if it
        // were not), negative offset clamps to 0 (the note-off is applied, not lost or misplaced).
        const float voicesBefore = td_meter(e, 2);
        td_queue_event(e, -5, 99, 0, 80, 100, 0.0f);
        td_queue_event(e, -5, static_cast<int>(EventType::NoteOff), 0, 60, 0, 0.0f);
        td_process(e, 64);
        CHECK(td_meter(e, 2) == voicesBefore);   // no voice started by the unknown type; the released ones still ring out
        for (int i = 0; i < 400; ++i) td_process(e, 512);
        CHECK(td_meter(e, 2) == 1.0f);           // note 60 released and gone; note 67 still held
        td_destroy(e);
        return out;
    };
    const std::vector<float> ref = renderRef(100, 300), api = renderApi(100, 300), other = renderApi(200, 300);
    float peak = 0.0f;
    for (float v : api) peak = std::max(peak, std::fabs(v));
    CHECK(peak > 0.05f);
    CHECK(std::memcmp(api.data(), ref.data(), api.size() * sizeof(float)) == 0);
    CHECK(std::memcmp(api.data(), other.data(), api.size() * sizeof(float)) != 0);   // the offset is honoured
}

TEST_CASE("reset_releases_momentary_params") {
    Engine e;
    e.prepare(48000.0, 512);
    e.setParam(ParamId::tape_stop, 1.0f);
    e.setParam(ParamId::reverb_freeze, 1.0f);
    e.reset();
    std::vector<float> l(512), r(512);
    const Event on{0, EventType::NoteOn, 0, 60, 100, 0.0f};
    e.process(l.data(), r.data(), 512, &on, 1);
    for (int b = 0; b < 200; ++b) e.process(l.data(), r.data(), 512, nullptr, 0);
    CHECK(e.tapeStopSpeed() == 1.0f);
}
