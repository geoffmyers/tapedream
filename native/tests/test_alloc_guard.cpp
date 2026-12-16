#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

#include "alloc_guard.h"
#include "tapedream/engine.h"

using namespace td;

TEST_CASE("alloc_guard_counts_allocations") {
    const long before = tdtest::allocationCount();
    int* p = new int(3);
    asm volatile("" : : "r"(p) : "memory");   // keep the allocation from being optimised away
    delete p;
    CHECK(tdtest::allocationCount() > before);
}

// The guard must fail a test that allocates inside it (expected to fail: proves it bites).
TEST_CASE("alloc_guard_fails_on_allocation" * doctest::should_fail()) {
    tdtest::ScopedNoAlloc guard;
    int* p = new int(3);
    asm volatile("" : : "r"(p) : "memory");
    delete p;
}

TEST_CASE("process_does_not_allocate") {
    auto engine = std::make_unique<Engine>();
    engine->prepare(48000.0, 512);
    // Tape machine and noise floor fully active: every stage, event generator and noise source runs.
    for (ParamId id : {ParamId::tape_drive, ParamId::tape_bump, ParamId::tape_hf_loss, ParamId::tape_wow, ParamId::tape_flutter,
                       ParamId::tape_drift, ParamId::tape_sag, ParamId::tape_dropouts, ParamId::tape_azimuth, ParamId::tape_print,
                       ParamId::hiss, ParamId::hum, ParamId::crackle, ParamId::rumble})
        engine->setParam(id, 1.0f);
    engine->setParam(ParamId::age, 1.0f);
    engine->setParam(ParamId::tracking, 0.8f);
    engine->setParam(ParamId::tracking_drift, 1.0f);
    engine->setParam(ParamId::tape_generations, 3.0f);
    engine->setParam(ParamId::noise_gate, 1.0f);
    // Modulation and Pulse fully active: both LFO modes with random shapes, every kind of source and Pulse.
    engine->setParam(ParamId::lfo1_shape, 6.0f);
    engine->setParam(ParamId::lfo1_stereo, 120.0f);
    engine->setParam(ParamId::lfo2_shape, 5.0f);
    engine->setParam(ParamId::lfo2_mode, 1.0f);
    engine->setParam(ParamId::lfo2_sync, 10.0f);
    const float slots[6][3] = {{1, 1, 0.2f}, {2, 4, 0.5f}, {9, 7, 0.5f}, {1, 6, 0.4f}, {3, 5, 0.3f}, {1, 11, 0.5f}};
    const ParamId ids[6][3] = {{ParamId::mod1_src, ParamId::mod1_dst, ParamId::mod1_amount}, {ParamId::mod2_src, ParamId::mod2_dst, ParamId::mod2_amount},
                               {ParamId::mod3_src, ParamId::mod3_dst, ParamId::mod3_amount}, {ParamId::mod4_src, ParamId::mod4_dst, ParamId::mod4_amount},
                               {ParamId::mod5_src, ParamId::mod5_dst, ParamId::mod5_amount}, {ParamId::mod6_src, ParamId::mod6_dst, ParamId::mod6_amount}};
    for (int i = 0; i < 6; ++i)
        for (int k = 0; k < 3; ++k) engine->setParam(ids[i][k], slots[i][k]);
    engine->setParam(ParamId::pulse_on, 1.0f);
    engine->setParam(ParamId::pulse_rate, 12.0f);
    engine->setParam(ParamId::pulse_pattern, 0x5A5A);
    engine->setParam(ParamId::pulse_swing, 0.3f);
    engine->setParam(ParamId::pulse_cutoff, 0.5f);
    // Effects fully active: chorus I+II with hiss, tape echo with three heads, wow and synced time, shimmer reverb.
    engine->setParam(ParamId::chorus_mode, 3.0f);
    engine->setParam(ParamId::chorus_noise, 1.0f);
    engine->setParam(ParamId::echo_heads, 3.0f);
    engine->setParam(ParamId::echo_feedback, 1.0f);
    engine->setParam(ParamId::echo_wow, 1.0f);
    engine->setParam(ParamId::echo_mix, 0.5f);
    engine->setParam(ParamId::reverb_shimmer, 1.0f);
    engine->setParam(ParamId::reverb_mod, 1.0f);
    engine->setParam(ParamId::reverb_mix, 0.5f);
    engine->reset();

    const int block = 512;
    std::vector<float> l(block), r(block);
    std::vector<Event> notes;
    notes.push_back({0, EventType::NoteOn, 0, 60, 100, 0.0f});
    notes.push_back({10, EventType::NoteOn, 0, 64, 90, 0.0f});
    notes.push_back({20, EventType::ControlChange, 0, 64, 127, 0.0f});
    notes.push_back({30, EventType::PitchBend, 0, 0, 0, 0.5f});
    notes.push_back({40, EventType::ChannelPressure, 0, 0, 0, 0.7f});
    notes.push_back({50, EventType::NoteOff, 0, 60, 0, 0.0f});
    std::vector<Event> none;

    const int blocks = 10 * 48000 / block;
    long checksum = 0;
    {
        tdtest::ScopedNoAlloc guard;
        for (int b = 0; b < blocks; ++b) {
            if (b % 20 == 0) engine->setParam(ParamId::master_gain, (b % 40 == 0) ? -12.0f : 0.0f);
            if (b % 11 == 0) engine->setParam(ParamId::echo_type, static_cast<float>(b / 11 % 3));   // every echo type
            if (b % 13 == 0) engine->setParam(ParamId::echo_sync, static_cast<float>(b / 13 % 6));  // free and synced times glide
            if (b % 17 == 0) engine->setParam(ParamId::reverb_freeze, static_cast<float>(b / 17 % 2));
            if (b % 29 == 0) engine->setParam(ParamId::tape_stop, static_cast<float>(b / 29 % 2));   // tape stops and restarts
            if (b % 19 == 0) engine->setParam(ParamId::chorus_mode, static_cast<float>(b / 19 % 4));
            if (b % 23 == 0) engine->setParam(ParamId::reverb_size, static_cast<float>(b / 23 % 5) * 0.25f);
            if (b % 7 == 0) engine->setParam(ParamId::width, 0.5f + 0.01f * static_cast<float>(b % 100));
            // Eight-plus notes force stealing as well.
            const Event ev{(b % 5) * 40, EventType::NoteOn, 0, static_cast<uint8_t>(40 + b % 40), 100, 0.0f};
            if (b == 0) engine->process(l.data(), r.data(), block, notes.data(), static_cast<int>(notes.size()));
            else engine->process(l.data(), r.data(), block, &ev, 1);
            checksum += static_cast<long>(l[block - 1] * 1000.0f);
        }
        engine->process(l.data(), r.data(), block, none.data(), 0);
    }
    (void)checksum;
    CHECK(engine->sampleCounter() == static_cast<uint64_t>(blocks + 1) * block);
}

// Task 21: the transport edges re-key the random state and, on a silent stop-to-play edge, reset every effect to a
// fresh deck inside one process() call. That path must not allocate either, and the reset must really have happened:
// the block after the edge equals what a brand-new engine (same settings, same Variation) renders from that position.
namespace {
void edgeSettings(Engine& engine) {
    for (ParamId id : {ParamId::tape_wow, ParamId::tape_flutter, ParamId::tape_drift, ParamId::tape_dropouts, ParamId::hiss, ParamId::crackle})
        engine.setParam(id, 1.0f);
    engine.setParam(ParamId::age, 1.0f);
    engine.setParam(ParamId::tracking, 0.6f);
    engine.setParam(ParamId::chorus_mode, 3.0f);
    engine.setParam(ParamId::echo_mix, 0.5f);
    engine.setParam(ParamId::echo_feedback, 0.5f);
    engine.setParam(ParamId::reverb_mix, 0.5f);
    engine.setParam(ParamId::reverb_shimmer, 1.0f);
}
}  // namespace

TEST_CASE("process_does_not_allocate_on_transport_edges") {
    auto engine = std::make_unique<Engine>();
    const int block = 128;
    engine->prepare(48000.0, block);
    edgeSettings(*engine);
    engine->reset();

    std::vector<float> l(block), r(block), edgeBlock(block, 0.0f);
    const Event on{0, EventType::NoteOn, 0, 60, 100, 0.0f};
    const Event off{0, EventType::NoteOff, 0, 60, 0, 0.0f};
    const int quietBlocks = 40 * 48000 / block;   // the tails (echo repeats, reverb, shimmer) fall below -110 dBFS, then 100 ms more
    int movedCounter = 0;
    const double edgePos = 96000.0 + 4800.0;   // cycle 1
    {
        tdtest::ScopedNoAlloc guard;
        double pos = 0.0;
        for (int cycle = 0; cycle < 6; ++cycle) {
            Transport t;
            t.playing = false;
            engine->setTransport(t);
            for (int b = 0; b < quietBlocks; ++b) engine->process(l.data(), r.data(), block, nullptr, 0);
            // The silent stop-to-play edge: a fresh deck at the new position.
            t.playing = true;
            pos = 96000.0 + 4800.0 * cycle;
            t.positionSamples = pos;
            engine->setTransport(t);
            engine->process(l.data(), r.data(), block, &on, 1);
            if (cycle == 1) for (int i = 0; i < block; ++i) edgeBlock[static_cast<size_t>(i)] = l[static_cast<size_t>(i)];   // no allocation: preallocated
            if (engine->sampleCounter() == static_cast<uint64_t>(pos) + block) ++movedCounter;
            // Sounding: a jump (an audible edge: the old random trajectories fade out over 2 s) and a loop wrap.
            for (int b = 1; b < 40; ++b) {
                pos += block;
                if (b == 10) pos = 24000.0 + 160.0 * cycle;   // jump back while sounding
                t.positionSamples = pos;
                engine->setTransport(t);
                engine->process(l.data(), r.data(), block, nullptr, 0);
            }
            engine->setParam(ParamId::variation, static_cast<float>(cycle + 1));   // a Variation change re-keys too
            engine->process(l.data(), r.data(), block, &off, 1);
        }
    }
    CHECK(movedCounter == 6);   // every stop-to-play edge moved the counter to its position

    // The reset fired on cycle 1: a new engine with the same settings and the Variation that cycle ran under (1) renders the
    // same block from the same position, bit for bit.
    auto fresh = std::make_unique<Engine>();
    fresh->prepare(48000.0, block);
    edgeSettings(*fresh);
    fresh->setParam(ParamId::variation, 1.0f);
    fresh->reset();
    Transport t;
    t.playing = true;
    t.positionSamples = edgePos;
    fresh->setTransport(t);
    fresh->process(l.data(), r.data(), block, &on, 1);
    int differing = 0;
    for (int i = 0; i < block; ++i) if (l[static_cast<size_t>(i)] != edgeBlock[static_cast<size_t>(i)]) ++differing;
    CHECK(differing == 0);
    float peak = 0.0f;
    for (float v : edgeBlock) peak = std::max(peak, std::fabs(v));
    CHECK(peak > 0.0f);
}

#include "tapedream/c_api.h"

// The C API is what the WASM worklet and tools call: queueing events and processing must not allocate either
// (the queue is reserved in td_create).
TEST_CASE("c_api_queue_and_process_do_not_allocate") {
    td_engine* e = td_create(48000.0, 512);
    td_set_param(e, static_cast<int>(ParamId::echo_mix), 0.4f);
    td_set_param(e, static_cast<int>(ParamId::reverb_mix), 0.4f);
    td_reset(e);
    long sum = 0;
    {
        tdtest::ScopedNoAlloc guard;
        for (int b = 0; b < 200; ++b) {
            td_note_on(e, 40 + b % 30, 100);
            td_queue_event(e, 100, static_cast<int>(EventType::NoteOff), 0, 40 + (b + 25) % 30, 0, 0.0f);
            td_cc(e, 1, b % 128);
            td_pitch_bend(e, 0.001f * static_cast<float>(b % 50));
            td_pressure(e, 0.5f);
            td_set_transport(e, 1, 512.0 * b, 120.0);
            td_process(e, 512);
            sum += static_cast<long>(td_left(e)[100] * 1000.0f);
        }
    }
    (void)sum;
    td_destroy(e);
}

// Re-preparing a live engine (a host changing sample rate or block size with a note held) clears everything cleanly,
// and the engine is allocation-free again afterwards.
TEST_CASE("reprepare_with_a_held_note_then_process_does_not_allocate") {
    auto engine = std::make_unique<Engine>();
    engine->prepare(48000.0, 512);
    std::vector<float> l(512), r(512);
    const Event on{0, EventType::NoteOn, 0, 60, 100, 0.0f};
    engine->process(l.data(), r.data(), 512, &on, 1);
    for (int b = 0; b < 10; ++b) engine->process(l.data(), r.data(), 512, nullptr, 0);
    REQUIRE(engine->meters().activeVoices == 1);
    for (double sr : {96000.0, 44100.0, 88200.0}) {
        engine->prepare(sr, 256);   // allowed to allocate
        CHECK(engine->meters().activeVoices == 0);
        l.assign(256, 1.0f);
        r.assign(256, 1.0f);
        {
            tdtest::ScopedNoAlloc guard;
            engine->process(l.data(), r.data(), 256, &on, 1);
            for (int b = 0; b < 100; ++b) engine->process(l.data(), r.data(), 256, nullptr, 0);
        }
        CHECK(engine->meters().activeVoices == 1);
        for (float v : l) CHECK(std::isfinite(v));
    }
}
