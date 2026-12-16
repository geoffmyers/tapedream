// Unit tests for tdplugin::PresetIO: the same tolerant cases as native/tests/test_io.cpp (Task 4) plus the rules
// added since (momentary buttons never loaded or saved, enum labels).
#include <algorithm>
#include <cmath>

#include <juce_core/juce_core.h>

#include "PresetIO.h"

namespace {

class PresetIOTests : public juce::UnitTest {
public:
    PresetIOTests() : juce::UnitTest("PresetIO", "tapedream") {}

    static float at(const tdplugin::ParamValues& v, const char* id) { return v[static_cast<size_t>(td::findParam(id))]; }
    static float defOf(const char* id) { return td::kParamInfo[td::findParam(id)].def; }

    void runTest() override {
        beginTest("tolerant load: unknown id ignored, clamp, unusable value defaults, int rounded, missing default");
        {
            auto r = tdplugin::fromJson(R"({
              "format": "tapedream-preset", "version": 1, "name": "Tolerant", "author": "x", "tags": [],
              "params": { "no_such_param": 3, "cutoff": 99999, "resonance": "loud", "age": 0.9, "osc1_octave": 1.4 }
            })");
            expect(r.error.isEmpty());
            expectEquals(r.name, juce::String("Tolerant"));
            expectEquals(at(r.values, "cutoff"), 20000.0f);
            expectEquals(at(r.values, "resonance"), defOf("resonance"));
            expectWithinAbsoluteError(at(r.values, "age"), 0.9f, 1e-6f);
            expectEquals(at(r.values, "osc1_octave"), 1.0f);
            expectEquals(at(r.values, "osc2_level"), defOf("osc2_level"));
            expect(r.ignored.contains("no_such_param"));
            expect(r.ignored.contains("resonance"));
            expect(!r.ignored.contains("cutoff"));
            expectEquals(r.ignored.size(), 2);
            expect(r.warnings.isEmpty());
        }

        beginTest("unknown version loads best-effort with a warning");
        {
            auto r = tdplugin::fromJson(R"({"format":"tapedream-preset","version":7,"params":{"age":0.1}})");
            expect(r.error.isEmpty());
            expectWithinAbsoluteError(at(r.values, "age"), 0.1f, 1e-6f);
            expect(!r.warnings.isEmpty());
            r = tdplugin::fromJson(R"({"params":{"age":0.1}})");   // no format, no version
            expect(r.error.isEmpty());
            expectEquals(r.warnings.size(), 2);
        }

        beginTest("malformed JSON, non-object and empty text give an error and all defaults");
        for (const char* bad : {"{ this is not json", "[1,2]", "42", "null", "", "\"text\""}) {
            const auto r = tdplugin::fromJson(bad);
            expect(r.error.isNotEmpty(), juce::String("no error for: ") + bad);
            bool allDefault = true;
            for (int i = 0; i < td::kNumParams; ++i) allDefault = allDefault && r.values[static_cast<size_t>(i)] == td::kParamInfo[i].def;
            expect(allDefault);
        }

        beginTest("no params object: all defaults with a warning");
        {
            const auto r = tdplugin::fromJson(R"({"format":"tapedream-preset","version":1,"name":"Empty"})");
            expect(r.error.isEmpty());
            expect(!r.warnings.isEmpty());
            expectEquals(r.name, juce::String("Empty"));
        }

        beginTest("enum labels, booleans and numbers are accepted; a bad label or null is ignored");
        {
            const auto r = tdplugin::fromJson(R"({"format":"tapedream-preset","version":1,"params":{
              "poly_mode":"mono","osc2_wave":"triangle","osc2_sync":true,"pulse_on":false,"hiss":null,"lfo1_shape":"nonsense",
              "osc1_saw":"loud"}})");
            expectEquals(at(r.values, "poly_mode"), 2.0f);
            expectEquals(at(r.values, "osc2_wave"), 2.0f);
            expectEquals(at(r.values, "osc2_sync"), 1.0f);
            expectEquals(at(r.values, "pulse_on"), 0.0f);
            expect(r.ignored.contains("hiss"));
            expect(r.ignored.contains("lfo1_shape"));
            expect(r.ignored.contains("osc1_saw"));   // a label for a non-enum
            expectEquals(r.ignored.size(), 3);
        }

        beginTest("momentary buttons never load held (and are not reported as ignored)");
        {
            const auto r = tdplugin::fromJson(R"({"format":"tapedream-preset","version":1,"params":{"tape_stop":1,"reverb_freeze":true}})");
            expectEquals(at(r.values, "tape_stop"), defOf("tape_stop"));
            expectEquals(at(r.values, "reverb_freeze"), defOf("reverb_freeze"));
            expect(r.ignored.isEmpty());
        }

        beginTest("a version written as 1.0 warns exactly like the native loader (not an integer)");
        {
            const auto r = tdplugin::fromJson(R"({"format":"tapedream-preset","version":1.0,"params":{}})");
            expect(r.error.isEmpty());
            expectEquals(r.warnings.size(), 1);
        }

        beginTest("toJson: every parameter but the momentary ones, in index order, plain values, header fields");
        {
            auto values = tdplugin::defaultValues();
            values[static_cast<size_t>(td::findParam("cutoff"))] = 1234.5f;
            values[static_cast<size_t>(td::findParam("poly_mode"))] = 1.0f;
            values[static_cast<size_t>(td::findParam("tape_stop"))] = 1.0f;       // held: must not be written
            values[static_cast<size_t>(td::findParam("reverb_freeze"))] = 1.0f;
            const auto text = tdplugin::toJson(values, "My \"Pad\"", "me", juce::StringArray("pad", "warm"));
            juce::var j;
            expect(juce::JSON::parse(text, j).wasOk());
            expectEquals(j["format"].toString(), juce::String("tapedream-preset"));
            expectEquals((int) j["version"], 1);
            expectEquals(j["name"].toString(), juce::String("My \"Pad\""));
            expectEquals(j["author"].toString(), juce::String("me"));
            expectEquals(j["tags"].size(), 2);
            expectEquals(j["tags"][1].toString(), juce::String("warm"));
            const auto* obj = j["params"].getDynamicObject();
            expect(obj != nullptr);
            int k = 0;
            bool order = true;
            for (int i = 0; i < td::kNumParams; ++i) {
                if (td::kParamInfo[i].momentary) { expect(!obj->hasProperty(td::kParamInfo[i].id)); continue; }
                order = order && obj->getProperties().getName(k++).toString() == juce::String(td::kParamInfo[i].id);
            }
            expect(order);
            expectEquals(obj->getProperties().size(), k);
            expectEquals((double) j["params"]["cutoff"], 1234.5);
            expectEquals((int) j["params"]["poly_mode"], 1);
        }

        beginTest("toJson then fromJson round-trips every non-momentary value (float32 exact)");
        {
            auto values = tdplugin::defaultValues();
            for (int i = 0; i < td::kNumParams; ++i) {
                const td::ParamInfo& p = td::kParamInfo[i];
                const float mid = p.min + 0.371f * (p.max - p.min);
                values[static_cast<size_t>(i)] = td::clampPlain(static_cast<td::ParamId>(i), mid);
            }
            const auto back = tdplugin::fromJson(tdplugin::toJson(values, "Round"));
            expect(back.error.isEmpty());
            expect(back.warnings.isEmpty());
            expect(back.ignored.isEmpty());
            expectEquals(back.name, juce::String("Round"));
            for (int i = 0; i < td::kNumParams; ++i) {
                const float want = td::kParamInfo[i].momentary ? td::kParamInfo[i].def : values[static_cast<size_t>(i)];
                const float got = back.values[static_cast<size_t>(i)];
                // 7 significant digits: relative error below 1e-6 (the engine's values are float32, nothing audible is lost)
                expect(std::fabs(got - want) <= 1e-6f * std::max(1.0f, std::fabs(want)), juce::String("round trip of ") + td::kParamInfo[i].id);
            }
        }

        beginTest("a non-finite value is written as the default");
        {
            auto values = tdplugin::defaultValues();
            values[static_cast<size_t>(td::findParam("age"))] = std::nanf("");
            const auto back = tdplugin::fromJson(tdplugin::toJson(values, "X"));
            expectEquals(at(back.values, "age"), defOf("age"));
        }
    }
};

PresetIOTests presetIOTests;

}  // namespace
