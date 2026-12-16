// tapedream-bench: the engine's cost as a fraction of one core.
//
//   tapedream-bench [--seconds 60] [--rate 48000] [--block 128] [--max-fraction 0.10]
//       Eight held voices, every effect at its maximum (the long_run_extremes settings). Prints the real-time
//       fraction (processing time / audio time); exits 1 when it is above --max-fraction.
//   tapedream-bench --fresh-deck [--rate 96000] [--block 32] [--repeats 300] [--max-ratio 1.0]
//       The cost of the silent stop-to-play edge, where the engine becomes a fresh deck inside one block: the
//       95th-percentile such block against the budget of one block of audio (exits 1 above --max-ratio, when given).
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

#include "tapedream/engine.h"

using namespace td;
using Clock = std::chrono::steady_clock;

namespace {

// The long_run_extremes settings of native/tests/test_tracking_stop.cpp.
void applyExtremes(Engine& e) {
    const std::pair<ParamId, float> p[] = {
        {ParamId::resonance, 1.0f},       {ParamId::echo_feedback, 1.1f},    {ParamId::reverb_freeze, 1.0f},
        {ParamId::reverb_shimmer, 1.0f},  {ParamId::echo_mix, 0.5f},         {ParamId::reverb_mix, 0.6f},
        {ParamId::chorus_mode, 3.0f},     {ParamId::age, 1.0f},              {ParamId::tracking, 1.0f},
        {ParamId::tape_drive, 1.0f},      {ParamId::tape_bump, 1.0f},        {ParamId::tape_hf_loss, 1.0f},
        {ParamId::tape_wow, 1.0f},        {ParamId::tape_flutter, 1.0f},     {ParamId::tape_drift, 1.0f},
        {ParamId::tape_sag, 1.0f},        {ParamId::tape_dropouts, 1.0f},    {ParamId::tape_dropout_depth, 1.0f},
        {ParamId::tape_azimuth, 1.0f},    {ParamId::tape_print, 1.0f},       {ParamId::tape_generations, 6.0f},
        {ParamId::hiss, 1.0f},            {ParamId::hum, 1.0f},              {ParamId::crackle, 1.0f},
        {ParamId::rumble, 1.0f},          {ParamId::master_gain, 6.0f}};
    for (const auto& kv : p) e.setParam(kv.first, kv.second);
}

Event noteOn(int note, int offset = 0) { return Event{offset, EventType::NoteOn, 0, static_cast<uint8_t>(note), 100, 0.0f}; }

double seconds(Clock::time_point a, Clock::time_point b) { return std::chrono::duration<double>(b - a).count(); }

int runLoad(double secs, double rate, int block, double maxFraction) {
    auto e = std::make_unique<Engine>();
    e->prepare(rate, block);
    applyExtremes(*e);
    e->reset();
    e->setParam(ParamId::reverb_freeze, 1.0f);   // momentary: reset() released it, so it is held after the reset
    if (e->getParam(ParamId::reverb_freeze) != 1.0f) { std::printf("FAIL: the reverb freeze is not held\n"); return 1; }
    std::vector<float> l(static_cast<size_t>(block)), r(static_cast<size_t>(block));
    const std::vector<Event> chord = {noteOn(36), noteOn(48), noteOn(55), noteOn(60), noteOn(64), noteOn(67), noteOn(72), noteOn(76)};
    const long blocks = static_cast<long>(secs * rate / block);
    double sink = 0.0;
    const auto t0 = Clock::now();
    for (long b = 0; b < blocks; ++b) {
        if (b == 0) e->process(l.data(), r.data(), block, chord.data(), static_cast<int>(chord.size()));
        else e->process(l.data(), r.data(), block, nullptr, 0);
        sink += l[0];
    }
    const double dt = seconds(t0, Clock::now());
    if (e->meters().activeVoices != 8) {   // a gate that passes on silenced or stolen voices proves nothing
        std::printf("FAIL: %d voices sounding after the run, expected 8\n", e->meters().activeVoices);
        return 1;
    }
    const double audio = static_cast<double>(blocks) * block / rate;
    const double fraction = dt / audio;
    std::printf("voices=%d rate=%.0f block=%d audio=%.1fs cpu=%.2fs realtime_fraction=%.4f (%.2f%% of one core) [sink %.3g]\n",
                e->meters().activeVoices, rate, block, audio, dt, fraction, fraction * 100.0, sink);
    if (fraction > maxFraction) {
        std::printf("FAIL: above the limit of %.2f%% of one core\n", maxFraction * 100.0);
        return 1;
    }
    std::printf("PASS: within the limit of %.2f%% of one core\n", maxFraction * 100.0);
    return 0;
}

int runFreshDeck(double rate, int block, int repeats, double maxRatio) {
    auto e = std::make_unique<Engine>();
    e->prepare(rate, block);
    applyExtremes(*e);
    e->setParam(ParamId::reverb_freeze, 0.0f);
    e->setParam(ParamId::reverb_size, 1.0f);
    e->setParam(ParamId::echo_type, 2.0f);
    e->reset();
    std::vector<float> l(static_cast<size_t>(block)), r(static_cast<size_t>(block));
    const long quietBlocks = static_cast<long>(0.15 * rate / block) + 1;   // > 100 ms of silence
    std::vector<double> edge, normal;
    for (int n = 0; n < repeats; ++n) {
        Transport t;
        t.playing = false;
        e->setTransport(t);
        for (long b = 0; b < quietBlocks; ++b) e->process(l.data(), r.data(), block, nullptr, 0);
        t.playing = true;
        t.positionSamples = 480000.0 + 16.0 * n;
        e->setTransport(t);
        const auto a = Clock::now();
        e->process(l.data(), r.data(), block, nullptr, 0);   // the stop-to-play edge
        edge.push_back(seconds(a, Clock::now()));
        for (int b = 0; b < 4; ++b) {
            t.positionSamples += block;
            e->setTransport(t);
            const auto c = Clock::now();
            e->process(l.data(), r.data(), block, nullptr, 0);
            normal.push_back(seconds(c, Clock::now()));
        }
    }
    std::sort(edge.begin(), edge.end());
    std::sort(normal.begin(), normal.end());
    const double budgetUs = 1e6 * block / rate;
    auto us = [](double s) { return s * 1e6; };
    std::printf("fresh-deck edge: rate=%.0f block=%d budget=%.1f us; edge block median %.1f us, max %.1f us; ordinary block median %.1f us, max %.1f us\n",
                rate, block, budgetUs, us(edge[edge.size() / 2]), us(edge.back()), us(normal[normal.size() / 2]), us(normal.back()));
    // The gate is the 95th percentile (the max is one scheduler hiccup on a busy host); the max is printed for the record.
    const double p95 = edge[(edge.size() * 95) / 100 < edge.size() ? (edge.size() * 95) / 100 : edge.size() - 1];
    const double ratio = us(p95) / budgetUs;
    std::printf("edge p95 / budget = %.2f\n", ratio);
    if (maxRatio > 0.0 && ratio > maxRatio) {
        std::printf("FAIL: the edge block (p95) is above %.2f of one block's budget\n", maxRatio);
        return 1;
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    double secs = 60.0, rate = 48000.0, maxFraction = 0.10, maxRatio = 0.0;
    int block = 128, repeats = 300;
    bool fresh = false, rateSet = false, blockSet = false;
    for (int i = 1; i < argc; ++i) {
        auto next = [&](const char* name) -> const char* {
            if (i + 1 >= argc) { std::fprintf(stderr, "%s needs a value\n", name); std::exit(2); }
            return argv[++i];
        };
        if (!std::strcmp(argv[i], "--seconds")) secs = std::atof(next("--seconds"));
        else if (!std::strcmp(argv[i], "--rate")) { rate = std::atof(next("--rate")); rateSet = true; }
        else if (!std::strcmp(argv[i], "--block")) { block = std::atoi(next("--block")); blockSet = true; }
        else if (!std::strcmp(argv[i], "--max-fraction")) maxFraction = std::atof(next("--max-fraction"));
        else if (!std::strcmp(argv[i], "--max-ratio")) maxRatio = std::atof(next("--max-ratio"));
        else if (!std::strcmp(argv[i], "--repeats")) repeats = std::atoi(next("--repeats"));
        else if (!std::strcmp(argv[i], "--fresh-deck")) fresh = true;
        else { std::fprintf(stderr, "unknown argument %s\n", argv[i]); return 2; }
    }
    if (rate < 8000.0 || block < 1 || block > 4096 || secs <= 0.0 || repeats < 1) { std::fprintf(stderr, "bad arguments\n"); return 2; }
    if (fresh) return runFreshDeck(rateSet ? rate : 96000.0, blockSet ? block : 32, repeats, maxRatio);
    return runLoad(secs, rate, block, maxFraction);
}
