// Task 17: transport-aligned randomness and the Variation seed.
//
// A bounce that starts at a song position must come out the same every time, whatever the deck
// played before, and a live Variation change or a transport jump must never click.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

#include "tapedream/engine.h"

using namespace td;

namespace {

constexpr double kSr = 48000.0;

struct Setting { ParamId id; float value; };

std::unique_ptr<Engine> makeEngine(std::initializer_list<Setting> settings, int maxBlock = 512) {
    auto e = std::make_unique<Engine>();
    e->prepare(kSr, maxBlock);
    for (const Setting& s : settings) e->setParam(s.id, s.value);
    e->reset();   // smoothers snap to the new values
    return e;
}

Event noteOn(int note, int vel = 100) { return Event{0, EventType::NoteOn, 0, static_cast<uint8_t>(note), static_cast<uint8_t>(vel), 0.0f}; }

// Full tape wear: every random process on (wow, flutter, drift, azimuth, sag, dropouts, tracking errors,
// echo wander), echo and reverb at their defaults.
const std::initializer_list<Setting> kWorn = {
    {ParamId::age, 1.0f},          {ParamId::tape_wow, 1.0f},      {ParamId::tape_flutter, 1.0f},  {ParamId::tape_dropouts, 1.0f},
    {ParamId::tape_dropout_depth, 0.8f}, {ParamId::tape_sag, 1.0f}, {ParamId::tape_drift, 0.6f}, {ParamId::tape_azimuth, 0.6f},
    {ParamId::echo_wow, 1.0f},     {ParamId::echo_mix, 0.4f},
    {ParamId::tracking, 0.6f},     {ParamId::tracking_drift, 1.0f}, {ParamId::master_gain, 0.0f}};  // master_gain 0 dB = +6 dB net (fixed makeup)

// Plays `total` frames starting at song position `start` (block-aligned positions), `block` frames at a time.
// `events` are given at the first block's offsets. Returns the interleaved-free left/right buffers.
void renderFrom(Engine& e, double start, int total, int block, std::vector<float>& l, std::vector<float>& r,
                const std::vector<Event>& events = {}) {
    l.assign(static_cast<size_t>(total), 0.0f);
    r.assign(static_cast<size_t>(total), 0.0f);
    for (int pos = 0; pos < total; pos += block) {
        const int n = std::min(block, total - pos);
        e.setTransport(Transport{true, start + pos, 120.0});
        if (pos == 0) e.process(l.data(), r.data(), n, events.data(), static_cast<int>(events.size()));
        else e.process(l.data() + pos, r.data() + pos, n, nullptr, 0);
    }
}

struct MeterTrace {
    std::vector<float> wow, dropout, speed, tracking;
};

// Steps the engine one grid cell (16 frames) at a time and records the meters after each.
void traceFrom(Engine& e, double start, int cells, MeterTrace& t, bool playing = true) {
    std::vector<float> l(16), r(16);
    for (int c = 0; c < cells; ++c) {
        e.setTransport(Transport{playing, start + 16.0 * c, 120.0});
        e.process(l.data(), r.data(), 16, nullptr, 0);
        t.wow.push_back(e.meters().wowNow);
        t.dropout.push_back(e.meters().dropoutNow);
        t.speed.push_back(e.meters().tapeSpeed);
        t.tracking.push_back(e.meters().trackingErrorNow);
    }
}

bool sameBits(const std::vector<float>& a, const std::vector<float>& b, size_t from = 0) {
    if (a.size() != b.size()) return false;
    for (size_t i = from; i < a.size(); ++i)
        if (std::memcmp(&a[i], &b[i], sizeof(float)) != 0) return false;
    return true;
}

}  // namespace

TEST_CASE("bounce_repeatable") {
    // Four bars (8 s at 120 bpm) from song position 10 s, twice, in separate engines with different block sizes.
    const double start = 10.0 * kSr;
    const int total = static_cast<int>(8.0 * kSr);
    const std::vector<Event> chord = {noteOn(48), noteOn(60), noteOn(67)};
    std::vector<float> l1, r1, l2, r2;
    {
        auto e = makeEngine(kWorn, 4096);
        renderFrom(*e, start, total, 512, l1, r1, chord);
    }
    {
        auto e = makeEngine(kWorn, 4096);
        renderFrom(*e, start, total, 100, l2, r2, chord);
    }
    CHECK(sameBits(l1, l2));
    CHECK(sameBits(r1, r2));
    // The render is not silent (a bit-identical pair of silences would prove nothing).
    float peak = 0.0f;
    for (float v : l1) peak = std::max(peak, std::fabs(v));
    CHECK(peak > 0.01f);
}

TEST_CASE("bounce_independent_of_history") {
    // Deck A plays 0 to 20 s with full wear (voices, echo, reverb, tape), is released and stopped until it
    // has gone silent, and restarts at 10 s; deck B starts fresh at 10 s. A stopped-to-playing edge on a
    // silent deck is a fresh deck, so from there the AUDIO is bit-identical (the noise floor included).
    const int total = static_cast<int>(4.0 * kSr);
    const std::vector<Event> chord = {noteOn(48), noteOn(60), noteOn(67)};
    std::vector<float> la, ra, lb, rb;
    {
        auto e = makeEngine(kWorn, 512);
        std::vector<float> l(512), r(512);
        for (int pos = 0; pos < static_cast<int>(20.0 * kSr) - 512; pos += 512) {
            std::vector<Event> ev;
            if (pos == 0) ev = chord;
            if (pos == 512 * 40) ev = {noteOn(55), noteOn(72), noteOn(64), noteOn(79)};   // the allocator moves on
            if (pos == 512 * 800) ev = {Event{0, EventType::ControlChange, 0, 123, 0, 0.0f}};   // notes off
            e->setTransport(Transport{true, static_cast<double>(pos), 120.0});
            e->process(l.data(), r.data(), 512, ev.data(), static_cast<int>(ev.size()));
        }
        for (int k = 0; k < static_cast<int>(60.0 * kSr / 512.0); ++k) {   // stopped: the tails die away
            e->setTransport(Transport{false, 20.0 * kSr, 120.0});
            e->process(l.data(), r.data(), 512, nullptr, 0);
        }
        renderFrom(*e, 10.0 * kSr, total, 512, la, ra, chord);
    }
    {
        auto e = makeEngine(kWorn, 512);
        renderFrom(*e, 10.0 * kSr, total, 512, lb, rb, chord);
    }
    CHECK(sameBits(la, lb));
    CHECK(sameBits(ra, rb));
    for (size_t i = 0; i < la.size(); ++i)
        if (std::memcmp(&la[i], &lb[i], sizeof(float)) != 0) { INFO("first difference at sample " << i << ": " << la[i] << " vs " << lb[i]); CHECK(false); break; }
    float peak = 0.0f;
    for (float v : lb) peak = std::max(peak, std::fabs(v));
    CHECK(peak > 0.01f);
}

TEST_CASE("audible_jump_converges_within_two_seconds") {
    // A deck with notes held jumps (a loop wrap): the new random trajectories fade in over 2 s, and then
    // the tape's meters are exactly those of a fresh deck at that position.
    const int cells = static_cast<int>(5.0 * kSr / 16.0);
    MeterTrace a, b;
    {
        auto e = makeEngine(kWorn, 512);
        std::vector<float> l, r;
        renderFrom(*e, 0.0, static_cast<int>(8.0 * kSr), 512, l, r, {noteOn(48), noteOn(60)});
        traceFrom(*e, 40.0 * kSr, cells, a);   // the notes are still held: an audible jump
    }
    {
        auto e = makeEngine(kWorn, 512);
        traceFrom(*e, 40.0 * kSr, cells, b);
    }
    const size_t fadeCells = static_cast<size_t>(2.0 * kSr / 16.0) + 1;
    CHECK_FALSE(sameBits(a.wow, b.wow));   // during the fade the old trajectory is still in the mix
    CHECK(sameBits(a.wow, b.wow, fadeCells));
    CHECK(sameBits(a.dropout, b.dropout, fadeCells));
    CHECK(sameBits(a.speed, b.speed, fadeCells));
    CHECK(sameBits(a.tracking, b.tracking, fadeCells + static_cast<size_t>(0.25 * kSr / 16.0)));
}

TEST_CASE("per_note_draws_do_not_depend_on_the_voice_slot") {
    // The same note at the same song position sounds the same whichever voice the allocator picks and
    // whatever was played before (drift, noise, variance, LFO random are keyed by the note).
    const std::initializer_list<Setting> base = {
        {ParamId::age, 0.0f},        {ParamId::drift, 1.0f},         {ParamId::voice_variance, 1.0f}, {ParamId::noise_level, 0.3f},
        {ParamId::chorus_mode, 0.0f}, {ParamId::echo_mix, 0.0f},     {ParamId::reverb_mix, 0.0f},     {ParamId::hiss, 0.0f},
        {ParamId::hum, 0.0f},        {ParamId::crackle, 0.0f},       {ParamId::rumble, 0.0f},         {ParamId::master_gain, 0.0f}};
    const double at = 5.0 * kSr;
    std::vector<float> lx, rx, ly, ry;
    {
        auto e = makeEngine(base, 512);
        renderFrom(*e, at, 24000, 512, lx, rx, {noteOn(60)});
    }
    {
        auto e = makeEngine(base, 512);
        std::vector<float> l(512), r(512);
        for (int pos = 0; pos < static_cast<int>(at); pos += 512) {   // plays and releases a few other notes first
            std::vector<Event> ev;
            if (pos == 0) ev = {noteOn(72), noteOn(40)};
            if (pos == 512 * 20) ev = {Event{0, EventType::ControlChange, 0, 123, 0, 0.0f}};
            e->setTransport(Transport{true, static_cast<double>(pos), 120.0});
            e->process(l.data(), r.data(), 512, ev.data(), static_cast<int>(ev.size()));
        }
        renderFrom(*e, at, 24000, 512, ly, ry, {noteOn(60)});
    }
    // The notes before are long gone (96 blocks of release at least); compare the new note's first half second.
    CHECK(sameBits(lx, ly));
    CHECK(sameBits(rx, ry));
}

TEST_CASE("variation_changes_character") {
    // The same song position under two Variation seeds draws different random trajectories.
    MeterTrace a, b;
    for (int v = 0; v < 2; ++v) {
        auto e = makeEngine(kWorn, 512);
        e->setParam(ParamId::variation, static_cast<float>(v * 7));
        e->reset();
        traceFrom(*e, 10.0 * kSr, static_cast<int>(2.0 * kSr / 16.0), v == 0 ? a : b);
    }
    CHECK_FALSE(sameBits(a.wow, b.wow));
    CHECK_FALSE(sameBits(a.dropout, b.dropout));
    // And the same seed at two song positions differs too (the position is part of the key).
    MeterTrace c, d;
    {
        auto e = makeEngine(kWorn, 512);
        traceFrom(*e, 10.0 * kSr, static_cast<int>(2.0 * kSr / 16.0), c);
    }
    {
        auto e = makeEngine(kWorn, 512);
        traceFrom(*e, 11.0 * kSr, static_cast<int>(2.0 * kSr / 16.0), d);
    }
    CHECK_FALSE(sameBits(c.wow, d.wow));
}

namespace {

// A sustained pure sine through the whole chain (effects on, tape at Age 1, noise floor off so only the
// reseed can make a step).
const std::initializer_list<Setting> kSineBase = {
    {ParamId::age, 1.0f},        {ParamId::osc1_saw, 0.0f},    {ParamId::osc1_sub, 0.0f},   {ParamId::osc2_wave, 3.0f},
    {ParamId::osc2_level, 1.0f}, {ParamId::osc2_fine, 0.0f},   {ParamId::cutoff, 18000.0f}, {ParamId::resonance, 0.0f},
    {ParamId::aenv_attack, 0.005f}, {ParamId::aenv_sustain, 1.0f}, {ParamId::drift, 0.0f},  {ParamId::voice_variance, 0.0f},
    {ParamId::hiss, 0.0f},       {ParamId::hum, 0.0f},         {ParamId::crackle, 0.0f},    {ParamId::rumble, 0.0f},
    {ParamId::master_gain, 0.0f}};

// Largest per-sample step of `x` (left channel) in [from, to).
float maxStep(const std::vector<float>& x, size_t from, size_t to) {
    float m = 0.0f;
    for (size_t i = std::max<size_t>(from, 1); i < to && i < x.size(); ++i) m = std::max(m, std::fabs(x[i] - x[i - 1]));
    return m;
}

// Renders a held sine note (200 Hz or 1 kHz), applying `act(engine, positionSamples)` at 3 s, and
// checks that the largest per-sample step in the second after the action is no bigger than 1.5 x the
// steepest step of the second before it (a click is a step of the order of the whole amplitude).
template <typename Act>
void checkNoClick(double hz, Act act, bool jumpsPosition) {
    const int note = hz < 500.0 ? 55 : 83;   // G3 196 Hz, B5 987.8 Hz
    auto e = makeEngine(kSineBase, 512);
    const int total = 468 * 512;   // about 5 s, a whole number of blocks
    std::vector<float> l(static_cast<size_t>(total)), r(static_cast<size_t>(total));
    const size_t at = 281 * 512;   // about 3 s, on a block boundary
    double offset = 0.0;   // song position minus the sample counter
    for (size_t pos = 0; pos < static_cast<size_t>(total); pos += 512) {
        if (pos == at) { act(*e, static_cast<double>(pos), offset); if (jumpsPosition) offset = 40.0 * kSr; }
        e->setTransport(Transport{true, static_cast<double>(pos) + offset, 120.0});
        std::vector<Event> ev;
        if (pos == 0) ev.push_back(noteOn(note));
        e->process(l.data() + pos, r.data() + pos, 512, ev.data(), static_cast<int>(ev.size()));
    }
    const float before = maxStep(l, at - static_cast<size_t>(kSr), at);
    const float after = maxStep(l, at, at + static_cast<size_t>(kSr));
    INFO("frequency " << hz << ": largest step before " << before << ", after " << after);
    CHECK(before > 1e-4f);   // the tone is there
    CHECK(after <= 1.5f * before);
    const float beforeR = maxStep(r, at - static_cast<size_t>(kSr), at);
    const float afterR = maxStep(r, at, at + static_cast<size_t>(kSr));
    CHECK(afterR <= 1.5f * beforeR);
}

}  // namespace

namespace {

// Instantaneous pitch of a sine: rising zero crossings (linear interpolation), one period per cycle, in cents
// relative to `refHz`. Returns {crossing time in samples, cents}.
std::vector<std::pair<double, double>> pitchTrack(const std::vector<float>& x, double refHz) {
    std::vector<std::pair<double, double>> out;
    double last = -1.0;
    for (size_t i = 1; i < x.size(); ++i) {
        if (x[i - 1] < 0.0f && x[i] >= 0.0f) {
            const double t = static_cast<double>(i - 1) + static_cast<double>(-x[i - 1]) / static_cast<double>(x[i] - x[i - 1]);
            if (last >= 0.0) out.push_back({t, 1200.0 * std::log2(kSr / refHz / (t - last))});
            last = t;
        }
    }
    return out;
}

// The largest change of pitch between consecutive cycles whose time lies in [from, to).
double maxCycleStep(const std::vector<std::pair<double, double>>& p, double from, double to) {
    double m = 0.0;
    for (size_t k = 1; k < p.size(); ++k)
        if (p[k].first >= from && p[k].first < to) m = std::max(m, std::fabs(p[k].second - p[k - 1].second));
    return m;
}

// A 1 kHz-ish sine through the tape at Age 1 with wow and flutter at 1 (chorus, echo and reverb off, so only the
// tape moves the pitch); `act` happens at block 281 (about 3 s). Returns the pitch steps before and after it.
template <typename Act>
void pitchSteps(Act act, bool jump, double& before, double& after) {
    auto e = makeEngine({{ParamId::age, 1.0f},        {ParamId::osc1_saw, 0.0f},   {ParamId::osc1_sub, 0.0f},      {ParamId::osc2_wave, 3.0f},
                         {ParamId::osc2_level, 1.0f}, {ParamId::osc2_fine, 0.0f},  {ParamId::cutoff, 18000.0f},    {ParamId::resonance, 0.0f},
                         {ParamId::aenv_attack, 0.005f}, {ParamId::aenv_sustain, 1.0f}, {ParamId::drift, 0.0f},    {ParamId::voice_variance, 0.0f},
                         {ParamId::tape_wow, 1.0f},   {ParamId::tape_flutter, 1.0f}, {ParamId::tape_drift, 0.5f},  {ParamId::tape_sag, 1.0f},
                         {ParamId::hiss, 0.0f},       {ParamId::hum, 0.0f},        {ParamId::crackle, 0.0f},        {ParamId::rumble, 0.0f},
                         {ParamId::chorus_mode, 0.0f}, {ParamId::echo_mix, 0.0f},  {ParamId::reverb_mix, 0.0f},     {ParamId::master_gain, 0.0f}},
                        512);
    const int total = 468 * 512;
    std::vector<float> l(static_cast<size_t>(total)), r(static_cast<size_t>(total));
    const size_t at = 281 * 512;
    double offset = 0.0;
    for (size_t pos = 0; pos < static_cast<size_t>(total); pos += 512) {
        if (pos == at) { act(*e); if (jump) offset = 40.0 * kSr; }
        e->setTransport(Transport{true, static_cast<double>(pos) + offset, 120.0});
        std::vector<Event> ev;
        if (pos == 0) ev.push_back(noteOn(83));
        e->process(l.data() + pos, r.data() + pos, 512, ev.data(), static_cast<int>(ev.size()));
    }
    const auto track = pitchTrack(l, 987.77);
    before = maxCycleStep(track, static_cast<double>(at) - kSr, static_cast<double>(at));
    after = maxCycleStep(track, static_cast<double>(at), static_cast<double>(at) + 2.2 * kSr);
}

}  // namespace

TEST_CASE("re_key_has_no_pitch_rate_step") {
    // A re-key restarts nothing the ear can follow: the pitch changes from one cycle to the next by no more
    // than the wow and flutter themselves do (about 2 cents per 1 ms cycle at these depths), never by the tens
    // of cents a restarted wow or sag would give.
    double before = 0.0, after = 0.0;
    pitchSteps([](Engine& e) { e.setParam(ParamId::variation, 321.0f); }, false, before, after);
    INFO("variation change: largest cycle-to-cycle pitch step before " << before << " cents, after " << after);
    CHECK(before > 0.05);
    CHECK(after <= 2.0 * before + 0.5);
    pitchSteps([](Engine&) {}, true, before, after);
    INFO("jump: largest cycle-to-cycle pitch step before " << before << " cents, after " << after);
    CHECK(after <= 2.0 * before + 0.5);
}

TEST_CASE("variation_change_no_click") {
    for (double hz : {200.0, 1000.0})
        checkNoClick(hz, [](Engine& e, double, double) { e.setParam(ParamId::variation, 123.0f); }, false);
}

TEST_CASE("transport_jump_no_click") {
    for (double hz : {200.0, 1000.0})
        checkNoClick(hz, [](Engine&, double, double) {}, /*jumpsPosition=*/true);
}

TEST_CASE("block_size_independence_with_transport_jump") {
    // A jump mid-render (to 40 s, at a point every block size divides) and a Variation change after it; the
    // jump lands on a grid boundary, or 7 samples into a 16-sample cell.
    const int total = static_cast<int>(3.0 * kSr);
    const int jumpAt = 48000;       // divisible by every block size below
    const int varAt = 96000;
    for (int into : {0, 7}) {
        auto render = [&](int block, std::vector<float>& l, std::vector<float>& r) {
            auto e = makeEngine(kWorn, 4096);
            l.assign(static_cast<size_t>(total), 0.0f);
            r.assign(static_cast<size_t>(total), 0.0f);
            for (int pos = 0; pos < total; pos += block) {
                const int n = std::min(block, total - pos);
                if (pos == varAt) e->setParam(ParamId::variation, 5.0f);
                const double song = pos < jumpAt ? static_cast<double>(pos) : 40.0 * kSr + into + (pos - jumpAt);
                e->setTransport(Transport{true, song, 120.0});
                std::vector<Event> ev;
                if (pos == 0) ev = {noteOn(48), noteOn(60), noteOn(67)};
                e->process(l.data() + pos, r.data() + pos, n, ev.data(), static_cast<int>(ev.size()));
            }
        };
        std::vector<float> rl, rr;
        render(480, rl, rr);   // 480 divides both the jump and the variation change
        float peak = 0.0f;
        for (float v : rl) peak = std::max(peak, std::fabs(v));
        REQUIRE(peak > 0.01f);
        for (int bs : {1, 16, 100, 240, 1600, 4000}) {   // each divides the jump and the variation change
            std::vector<float> l, r;
            render(bs, l, r);
            INFO("jump " << into << " samples into a cell, block size " << bs);
            CHECK(sameBits(l, rl));
            CHECK(sameBits(r, rr));
        }
    }
}
