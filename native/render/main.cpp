// tapedream-render: offline renderer. See --help.
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "fingerprint.h"
#include "midi_file.h"
#include "preset.h"
#include "tapedream/engine.h"
#include "wav.h"

namespace {

void usage() {
    std::fprintf(stderr,
                 "usage: tapedream-render --preset P.json --midi M.mid --out O.wav [--seed N] [--rate 48000]\n"
                 "                        [--block 128] [--tail 4.0] [--bpm 120] [--set id=value ...]   (seed 0..999) [--fingerprint O.json]\n");
}

// Whole-string number parsing (atoi and atof read "abc" as 0 and "12x" as 12 without a word).
bool parseNumber(const char* s, long& out) {
    char* end = nullptr;
    errno = 0;
    const long v = std::strtol(s, &end, 10);
    if (end == s || *end != '\0' || errno != 0) return false;
    out = v;
    return true;
}
bool parseNumber(const char* s, double& out) {
    char* end = nullptr;
    errno = 0;
    const double v = std::strtod(s, &end);
    if (end == s || *end != '\0' || errno != 0 || !std::isfinite(v)) return false;
    out = v;
    return true;
}

// Accepts a number, or an enum value name for enum parameters.
bool parseSet(const std::string& arg, td::ParamId& id, float& value) {
    const size_t eq = arg.find('=');
    if (eq == std::string::npos) return false;
    const int idx = td::findParam(arg.substr(0, eq));
    if (idx < 0) {
        std::fprintf(stderr, "--set: unknown parameter '%s'\n", arg.substr(0, eq).c_str());
        return false;
    }
    const std::string v = arg.substr(eq + 1);
    const td::ParamInfo& p = td::kParamInfo[idx];
    id = static_cast<td::ParamId>(idx);
    if (p.type == td::ParamType::Enum && p.values)
        for (int i = 0; i < p.numValues; ++i)
            if (v == p.values[i]) { value = static_cast<float>(i); return true; }
    char* end = nullptr;
    const double d = std::strtod(v.c_str(), &end);
    if (end == v.c_str() || *end != '\0') {
        std::fprintf(stderr, "--set: bad value '%s' for '%s'\n", v.c_str(), p.id);
        return false;
    }
    value = static_cast<float>(d);
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    std::string presetPath, midiPath, outPath, fpPath;
    long seed = -1;
    int rate = 48000, block = 128;
    double tail = 4.0, bpm = 120.0;
    std::vector<std::pair<td::ParamId, float>> overrides;

    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : nullptr; };
        const char* v = nullptr;
        if (a == "--help" || a == "-h") { usage(); return 0; }
        if (a == "--preset" && (v = next())) presetPath = v;
        else if (a == "--midi" && (v = next())) midiPath = v;
        else if (a == "--out" && (v = next())) outPath = v;
        else if (a == "--fingerprint" && (v = next())) fpPath = v;
        else if (a == "--seed" && (v = next())) { if (!parseNumber(v, seed) || seed < 0 || seed > 999) { std::fprintf(stderr, "tapedream-render: --seed must be an integer from 0 to 999\n"); return 2; } }
        else if (a == "--rate" && (v = next())) { long r = 0; if (!parseNumber(v, r)) { std::fprintf(stderr, "tapedream-render: --rate must be an integer\n"); return 2; } rate = static_cast<int>(r); }
        else if (a == "--block" && (v = next())) { long b = 0; if (!parseNumber(v, b)) { std::fprintf(stderr, "tapedream-render: --block must be an integer\n"); return 2; } block = static_cast<int>(b); }
        else if (a == "--tail" && (v = next())) { if (!parseNumber(v, tail)) { std::fprintf(stderr, "tapedream-render: --tail must be a number of seconds\n"); return 2; } }
        else if (a == "--bpm" && (v = next())) { if (!parseNumber(v, bpm)) { std::fprintf(stderr, "tapedream-render: --bpm must be a number\n"); return 2; } }
        else if (a == "--set" && (v = next())) {
            td::ParamId id{};
            float val = 0;
            if (!parseSet(v, id, val)) return 2;
            overrides.emplace_back(id, val);
        } else {
            std::fprintf(stderr, "tapedream-render: bad or incomplete argument '%s'\n", a.c_str());
            usage();
            return 2;
        }
    }
    if (presetPath.empty() || midiPath.empty() || outPath.empty()) { usage(); return 2; }
    if (rate < 8000 || rate > 192000 || block < 1 || block > 4096 || tail < 0.0 || bpm <= 0.0) {
        std::fprintf(stderr, "tapedream-render: argument out of range\n");
        return 2;
    }

    const td::PresetLoadResult preset = td::loadPreset(presetPath);
    if (!preset.error.empty()) { std::fprintf(stderr, "tapedream-render: %s\n", preset.error.c_str()); return 2; }
    for (const std::string& k : preset.ignored) std::fprintf(stderr, "preset: ignored key '%s'\n", k.c_str());
    for (const std::string& w : preset.warnings) std::fprintf(stderr, "preset: warning: %s\n", w.c_str());

    std::vector<td::TimedEvent> midi;
    try {
        midi = td::readMidiFile(midiPath);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "tapedream-render: %s\n", e.what());
        return 2;
    }

    auto engine = std::make_unique<td::Engine>();
    engine->prepare(static_cast<double>(rate), block);
    for (int i = 0; i < td::kNumParams; ++i) engine->setParam(static_cast<td::ParamId>(i), preset.values[static_cast<size_t>(i)]);
    for (const auto& [id, val] : overrides) engine->setParam(id, val);
    if (seed >= 0) engine->setParam(td::ParamId::variation, static_cast<float>(seed));
    engine->reset();  // smoothers snap to the loaded values
    // Momentary parameters (Tape Stop, Freeze) are released by reset(), so an override of one is applied after it.
    for (const auto& [id, val] : overrides)
        if (td::kParamInfo[static_cast<int>(id)].momentary) engine->setParam(id, val);

    // Absolute sample time of every event; the tail runs from the last event (or note) onwards.
    std::vector<long long> times(midi.size());
    long long lastTime = 0;
    for (size_t i = 0; i < midi.size(); ++i) {
        times[i] = std::llround(midi[i].seconds * rate);
        lastTime = std::max(lastTime, times[i]);
    }
    const long long total = lastTime + std::llround(tail * rate);

    td::WavData wav;
    wav.sampleRate = rate;
    wav.channels = 2;
    wav.samples.resize(static_cast<size_t>(total) * 2);
    std::vector<float> left(static_cast<size_t>(block)), right(static_cast<size_t>(block));
    std::vector<td::Event> events;
    size_t next = 0;
    for (long long start = 0; start < total; start += block) {
        const int n = static_cast<int>(std::min<long long>(block, total - start));
        events.clear();
        for (; next < midi.size() && times[next] < start + n; ++next) {
            const td::TimedEvent& m = midi[next];
            td::Event e{static_cast<int>(std::max<long long>(times[next] - start, 0)), m.type, m.channel, m.data1, m.data2, m.value};
            events.push_back(e);
        }
        td::Transport t;
        t.playing = true;
        t.bpm = bpm;
        t.positionSamples = static_cast<double>(start);
        engine->setTransport(t);
        engine->process(left.data(), right.data(), n, events.data(), static_cast<int>(events.size()));
        for (int i = 0; i < n; ++i) {
            wav.samples[static_cast<size_t>(start + i) * 2] = left[static_cast<size_t>(i)];
            wav.samples[static_cast<size_t>(start + i) * 2 + 1] = right[static_cast<size_t>(i)];
        }
    }

    try {
        td::writeWavFloat(outPath, wav);
        if (!fpPath.empty()) {
            std::ofstream f(fpPath);
            if (!f) throw std::runtime_error("cannot write " + fpPath);
            f << td::fingerprintToJson(td::computeFingerprint(wav));
        }
    } catch (const std::exception& e) {
        std::fprintf(stderr, "tapedream-render: %s\n", e.what());
        return 2;
    }
    return 0;
}
