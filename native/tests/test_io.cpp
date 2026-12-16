#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "fingerprint.h"
#include "midi_file.h"
#include "preset.h"
#include "wav.h"

using namespace td;

namespace {

std::string tempPath(const char* name) {
    return std::string(TD_BUILD_DIR) + "/" + name;
}

void putBE32(std::vector<uint8_t>& v, uint32_t x) {
    for (int s = 24; s >= 0; s -= 8) v.push_back(static_cast<uint8_t>(x >> s));
}
void putBE16(std::vector<uint8_t>& v, uint16_t x) { v.push_back(static_cast<uint8_t>(x >> 8)); v.push_back(static_cast<uint8_t>(x)); }

std::vector<uint8_t> smf(int format, int division, const std::vector<std::vector<uint8_t>>& tracks) {
    std::vector<uint8_t> v = {'M', 'T', 'h', 'd'};
    putBE32(v, 6);
    putBE16(v, static_cast<uint16_t>(format));
    putBE16(v, static_cast<uint16_t>(tracks.size()));
    putBE16(v, static_cast<uint16_t>(division));
    for (const auto& t : tracks) {
        v.insert(v.end(), {'M', 'T', 'r', 'k'});
        putBE32(v, static_cast<uint32_t>(t.size()));
        v.insert(v.end(), t.begin(), t.end());
    }
    return v;
}

}  // namespace

TEST_CASE("wav_roundtrip") {
    WavData w;
    w.sampleRate = 44100;
    w.channels = 2;
    for (int i = 0; i < 1000; ++i) {
        w.samples.push_back(std::sin(0.01f * static_cast<float>(i)) * 0.9f);
        w.samples.push_back(static_cast<float>(i) / 1000.0f - 0.5f);
    }
    w.samples[10] = 1.5f;       // out-of-range floats survive too
    w.samples[11] = -1e-30f;
    const std::string p = tempPath("wav_roundtrip.wav");
    writeWavFloat(p, w);
    const WavData r = readWav(p);
    CHECK(r.sampleRate == 44100);
    CHECK(r.channels == 2);
    REQUIRE(r.samples.size() == w.samples.size());
    CHECK(std::memcmp(r.samples.data(), w.samples.data(), w.samples.size() * sizeof(float)) == 0);
    std::remove(p.c_str());
}

TEST_CASE("wav_reads_pcm16_and_pcm24") {
    for (int bits : {16, 24}) {
        const std::string p = tempPath("wav_pcm.wav");
        std::vector<uint8_t> d;
        const int bytes = bits / 8;
        const int frames = 3;
        const int dataLen = frames * 2 * bytes;
        auto le32 = [&](uint32_t x) { for (int s = 0; s < 32; s += 8) d.push_back(static_cast<uint8_t>(x >> s)); };
        auto le16 = [&](uint16_t x) { d.push_back(static_cast<uint8_t>(x)); d.push_back(static_cast<uint8_t>(x >> 8)); };
        d.insert(d.end(), {'R', 'I', 'F', 'F'}); le32(36 + dataLen);
        d.insert(d.end(), {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '}); le32(16);
        le16(1); le16(2); le32(48000); le32(48000 * 2 * bytes); le16(static_cast<uint16_t>(2 * bytes)); le16(static_cast<uint16_t>(bits));
        d.insert(d.end(), {'d', 'a', 't', 'a'}); le32(dataLen);
        // frames: (+half, -half), (0, full-negative), (tiny, 0)
        auto sample = [&](int32_t v) { for (int b = 0; b < bytes; ++b) d.push_back(static_cast<uint8_t>(v >> (8 * b))); };
        const int32_t half = (1 << (bits - 1)) / 2, neg = -(1 << (bits - 1));
        sample(half); sample(-half); sample(0); sample(neg); sample(1); sample(0);
        std::ofstream(p, std::ios::binary).write(reinterpret_cast<const char*>(d.data()), static_cast<std::streamsize>(d.size()));
        const WavData r = readWav(p);
        REQUIRE(r.frames() == 3);
        CHECK(r.samples[0] == doctest::Approx(0.5f));
        CHECK(r.samples[1] == doctest::Approx(-0.5f));
        CHECK(r.samples[3] == doctest::Approx(-1.0f));
        std::remove(p.c_str());
    }
}

TEST_CASE("midi_parse_running_status") {
    // Track: delta 0 NoteOn ch0 60 100; delta 96 (running status) NoteOn ch0 64 90;
    // delta 96 NoteOn ch0 60 0 (running); delta 0 pitch bend ch1 centre; delta 0 channel pressure ch1 127; end.
    const std::vector<uint8_t> trk = {
        0x00, 0x90, 60, 100,
        0x60, 64, 90,
        0x60, 60, 0,
        0x00, 0xE1, 0x00, 0x40,
        0x00, 0xD1, 127,
        0x00, 0xFF, 0x2F, 0x00};
    const auto ev = parseMidi(smf(0, 96, {trk}));
    REQUIRE(ev.size() == 5);
    CHECK(ev[0].type == EventType::NoteOn);
    CHECK(ev[0].data1 == 60);
    CHECK(ev[0].data2 == 100);
    CHECK(ev[1].type == EventType::NoteOn);
    CHECK(ev[1].data1 == 64);
    CHECK(ev[1].seconds == doctest::Approx(0.5));   // 96 ticks = 1 beat = 0.5 s at the default 120 BPM
    CHECK(ev[2].type == EventType::NoteOn);
    CHECK(ev[2].data2 == 0);
    CHECK(ev[2].seconds == doctest::Approx(1.0));
    CHECK(ev[3].type == EventType::PitchBend);
    CHECK(ev[3].channel == 1);
    CHECK(ev[3].value == doctest::Approx(0.0f));
    CHECK(ev[4].type == EventType::ChannelPressure);
    CHECK(ev[4].value == doctest::Approx(1.0f));
}

TEST_CASE("midi_tempo_change") {
    // 480 ticks/beat. Tempo 500000 us/beat (120 BPM) at 0, then 250000 (240 BPM) at tick 480.
    // A note at tick 960: 0.5 s for the first beat + 0.25 s for the second = 0.75 s.
    const std::vector<uint8_t> tempoTrk = {
        0x00, 0xFF, 0x51, 0x03, 0x07, 0xA1, 0x20,
        0x83, 0x60, 0xFF, 0x51, 0x03, 0x03, 0xD0, 0x90,  // delta 480 (VLQ 0x83 0x60)
        0x00, 0xFF, 0x2F, 0x00};
    const std::vector<uint8_t> noteTrk = {
        0x87, 0x40, 0x90, 60, 100,                        // delta 960 (VLQ 0x87 0x40)
        0x00, 0xFF, 0x2F, 0x00};
    const auto ev = parseMidi(smf(1, 480, {tempoTrk, noteTrk}));
    REQUIRE(ev.size() == 1);
    CHECK(std::llround(ev[0].seconds * 48000.0) == 36000);  // 0.75 s, exact to a sample
}

TEST_CASE("midi_rejects_garbage") {
    CHECK_THROWS(parseMidi({'n', 'o', 't', 'm', 'i', 'd', 'i'}));
    CHECK_THROWS(parseMidi(smf(0, 0x8000 | 25, {{0x00, 0xFF, 0x2F, 0x00}})));  // SMPTE division
}

TEST_CASE("preset_tolerant_load") {
    const char* text = R"({
      "format": "tapedream-preset", "version": 1, "name": "Tolerant", "author": "x", "tags": [],
      "params": { "no_such_param": 3, "cutoff": 99999, "resonance": "loud", "age": 0.9, "osc1_octave": 1.4 }
    })";
    PresetLoadResult r = parsePreset(text);
    CHECK(r.error.empty());
    CHECK(r.name == "Tolerant");
    const int cutoff = findParam("cutoff"), res = findParam("resonance"), age = findParam("age"), oct = findParam("osc1_octave");
    const int osc2 = findParam("osc2_level");
    CHECK(r.values[static_cast<size_t>(cutoff)] == 20000.0f);
    CHECK(r.values[static_cast<size_t>(res)] == kParamInfo[res].def);  // unusable value -> default
    CHECK(r.values[static_cast<size_t>(age)] == doctest::Approx(0.9f));
    CHECK(r.values[static_cast<size_t>(oct)] == 1.0f);                 // int param rounded
    CHECK(r.values[static_cast<size_t>(osc2)] == kParamInfo[osc2].def); // missing -> default
    auto has = [&](const char* k) { return std::find(r.ignored.begin(), r.ignored.end(), k) != r.ignored.end(); };
    CHECK(has("no_such_param"));
    CHECK(has("resonance"));
    CHECK(!has("cutoff"));
    CHECK(r.ignored.size() == 2);

    r = parsePreset(R"({"format":"tapedream-preset","version":7,"params":{"age":0.1}})");
    CHECK(r.error.empty());
    CHECK(r.values[static_cast<size_t>(age)] == doctest::Approx(0.1f));
    CHECK(!r.warnings.empty());

    r = parsePreset("{ this is not json");
    CHECK(!r.error.empty());
    for (int i = 0; i < kNumParams; ++i) CHECK(r.values[static_cast<size_t>(i)] == kParamInfo[i].def);

    r = loadPreset("/nonexistent/preset.json");
    CHECK(!r.error.empty());
}

TEST_CASE("fingerprint_detects_band_energy_and_roundtrips") {
    WavData w;
    w.sampleRate = 48000;
    w.channels = 2;
    const int n = 48000;  // 1 s of a 1 kHz sine, left only
    for (int i = 0; i < n; ++i) {
        w.samples.push_back(0.5f * static_cast<float>(std::sin(2.0 * 3.14159265358979 * 1000.0 * i / 48000.0)));
        w.samples.push_back(0.0f);
    }
    const Fingerprint fp = computeFingerprint(w);
    REQUIRE(fp.rmsDb.size() == 2);
    CHECK(fp.rmsDb[0].size() == 10);
    CHECK(fp.rmsDb[0][3] == doctest::Approx(-9.03).epsilon(0.02));      // 0.5/sqrt2 = -9.03 dBFS
    CHECK(fp.rmsDb[1][3] == -90.0);
    const auto& b = fp.bandDb[0][3];
    CHECK(b[4] > b[3] + 30.0);  // 1 kHz band dominates 500 Hz band
    CHECK(b[4] > b[5] + 30.0);
    const Fingerprint back = fingerprintFromJson(fingerprintToJson(fp));
    const FingerprintDiff d = compareFingerprints(fp, back);
    CHECK(!d.shapeMismatch);
    CHECK(d.maxDiffDb < 0.01);
}

TEST_CASE("preset_loader_edge_cases_match_the_js_and_plugin_loaders") {
    // A format that is not a string only warns; the params still load.
    PresetLoadResult r = parsePreset(R"({"format": 7, "version": 1, "params": {"age": 0.25}})");
    CHECK(r.error.empty());
    CHECK(!r.warnings.empty());
    CHECK(r.values[static_cast<size_t>(findParam("age"))] == doctest::Approx(0.25f));
    r = parsePreset(R"({"format": null, "params": {"age": 0.5}})");
    CHECK(r.error.empty());
    CHECK(r.values[static_cast<size_t>(findParam("age"))] == doctest::Approx(0.5f));
    // Names that are properties of a JS object are plain unknown ids here (and in JS since the same fix): ignored, not fatal.
    r = parsePreset(R"({"format":"tapedream-preset","version":1,"params":{"constructor":1,"__proto__":2,"toString":3,"hasOwnProperty":4,"age":0.75}})");
    CHECK(r.error.empty());
    CHECK(r.ignored.size() == 4);
    CHECK(r.values[static_cast<size_t>(findParam("age"))] == doctest::Approx(0.75f));
    // An enum accepts its label or its index, a bool a JSON boolean; a momentary parameter never loads.
    const int wave = findParam("osc2_wave"), sync = findParam("osc2_sync");
    REQUIRE(kParamInfo[wave].numValues > 1);
    r = parsePreset(std::string(R"({"params":{"osc2_wave":")") + kParamInfo[wave].values[1] + R"(","osc2_sync":true,"tape_stop":1,"reverb_freeze":true}})");
    CHECK(r.values[static_cast<size_t>(wave)] == 1.0f);
    CHECK(r.values[static_cast<size_t>(sync)] == 1.0f);
    CHECK(r.values[static_cast<size_t>(findParam("tape_stop"))] == kParamInfo[findParam("tape_stop")].def);
    CHECK(r.values[static_cast<size_t>(findParam("reverb_freeze"))] == kParamInfo[findParam("reverb_freeze")].def);
}

TEST_CASE("midi_skips_chunks_that_are_not_mtrk") {
    // An unknown chunk between the header and the track (the SMF spec says readers skip it).
    const std::vector<uint8_t> trk = {0x00, 0x90, 60, 100, 0x00, 0xFF, 0x2F, 0x00};
    std::vector<uint8_t> v = {'M', 'T', 'h', 'd'};
    putBE32(v, 6);
    putBE16(v, 0);
    putBE16(v, 1);
    putBE16(v, 96);
    v.insert(v.end(), {'X', 'F', 'I', 'H'});
    putBE32(v, 3);
    v.insert(v.end(), {1, 2, 3});
    v.insert(v.end(), {'M', 'T', 'r', 'k'});
    putBE32(v, static_cast<uint32_t>(trk.size()));
    v.insert(v.end(), trk.begin(), trk.end());
    const auto ev = parseMidi(v);
    REQUIRE(ev.size() == 1);
    CHECK(ev[0].data1 == 60);
    // Fewer tracks than the header promises is still an error.
    std::vector<uint8_t> two = smf(1, 96, {trk});
    two[11] = 2;   // ntracks = 2
    CHECK_THROWS(parseMidi(two));
}
