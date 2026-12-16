// ParamLayout, Processor (state, programs, MIDI/UI notes, meters) and real-time safety of processBlock.
#include <algorithm>
#include <cmath>
#include <memory>
#include <set>

#include <juce_audio_processors/juce_audio_processors.h>

#include "AllocCounter.h"
#include "ParamLayout.h"
#include "Editor.h"
#include "Processor.h"
#include "WebBundle.h"

namespace {

class PluginTests : public juce::UnitTest {
public:
    PluginTests() : juce::UnitTest("Plugin", "tapedream") {}

    static juce::RangedAudioParameter* param(TapedreamProcessor& p, const char* id) { return p.state.getParameter(id); }
    static void setPlain(TapedreamProcessor& p, const char* id, float plain) {
        auto* prm = param(p, id);
        prm->setValueNotifyingHost(prm->convertTo0to1(plain));
    }
    static float plainOf(TapedreamProcessor& p, const char* id) { return p.state.getRawParameterValue(id)->load(); }

    void renderBlocks(TapedreamProcessor& p, int blocks, int n, juce::MidiBuffer midi = {}) {
        juce::AudioBuffer<float> buf(2, n);
        for (int b = 0; b < blocks; ++b) {
            juce::MidiBuffer m;
            if (b == 0) m = midi;
            p.processBlock(buf, m);
        }
    }

    void runTest() override {
        beginTest("layout: one host parameter per engine parameter, same ids in the same order, right types");
        {
            TapedreamProcessor p;
            const auto& params = p.getParameters();
            expectEquals(params.size(), td::kNumParams);
            for (int i = 0; i < td::kNumParams && i < params.size(); ++i) {
                const td::ParamInfo& info = td::kParamInfo[i];
                auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(params[i]);
                expect(withId != nullptr);
                if (withId == nullptr) continue;
                expectEquals(withId->paramID, juce::String(info.id));
                expectEquals(withId->getVersionHint(), 1);
                switch (info.type) {
                    case td::ParamType::Float: expect(dynamic_cast<juce::AudioParameterFloat*>(params[i]) != nullptr, info.id); break;
                    case td::ParamType::Int: expect(dynamic_cast<juce::AudioParameterInt*>(params[i]) != nullptr, info.id); break;
                    case td::ParamType::Enum:
                        expect(dynamic_cast<juce::AudioParameterChoice*>(params[i]) != nullptr, info.id);
                        if (auto* c = dynamic_cast<juce::AudioParameterChoice*>(params[i])) expectEquals(c->choices.size(), static_cast<int>(info.numValues));
                        break;
                    case td::ParamType::Bool: expect(dynamic_cast<juce::AudioParameterBool*>(params[i]) != nullptr, info.id); break;
                }
                expect(params[i]->isAutomatable() == !info.deprecated, info.id);
                if (info.type != td::ParamType::Float)   // discrete steps for the host's automation
                    expectEquals(params[i]->getNumSteps(), info.type == td::ParamType::Bool ? 2 : static_cast<int>(info.max - info.min) + 1);
            }
        }

        beginTest("layout: display names are unique and the default values are the engine defaults");
        {
            TapedreamProcessor p;
            std::set<juce::String> names;
            for (int i = 0; i < td::kNumParams; ++i) {
                const td::ParamInfo& info = td::kParamInfo[i];
                expect(names.insert(p.getParameters()[i]->getName(64)).second, juce::String("duplicate name for ") + info.id);
                const float want = info.def;
                const float got = plainOf(p, info.id);
                expect(std::fabs(got - want) <= 1e-5f * std::max(1.0f, std::fabs(want)), juce::String("default of ") + info.id);
            }
        }

        beginTest("layout: float parameters map through the engine's own curves (exp cutoff, linear age)");
        {
            TapedreamProcessor p;
            for (const char* id : {"cutoff", "age", "osc2_fine", "echo_time", "hpf"}) {
                const int idx = td::findParam(id);
                auto* prm = param(p, id);
                for (float n : {0.0f, 0.25f, 0.5f, 0.8f, 1.0f}) {
                    const float plain = prm->convertFrom0to1(n);
                    expectWithinAbsoluteError(plain, td::fromNormalised(static_cast<td::ParamId>(idx), n), 1e-3f * std::max(1.0f, std::fabs(plain)));
                    expectWithinAbsoluteError(prm->convertTo0to1(plain), n, 1e-5f);
                }
            }
        }

        beginTest("state: preset JSON round trip, momentary buttons never written");
        {
            TapedreamProcessor a;
            setPlain(a, "cutoff", 1234.0f);
            setPlain(a, "poly_mode", 2.0f);
            setPlain(a, "osc1_octave", -1.0f);
            setPlain(a, "pulse_on", 1.0f);
            setPlain(a, "tape_stop", 1.0f);   // held while the state is saved
            juce::MemoryBlock state;
            a.getStateInformation(state);
            const auto text = state.toString();
            expect(!text.contains("\"tape_stop\"") && !text.contains("\"reverb_freeze\""));
            expect(text.contains("\"tapedream-preset\""));

            TapedreamProcessor b;
            b.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
            expectWithinAbsoluteError(plainOf(b, "cutoff"), 1234.0f, 0.2f);
            expectEquals(plainOf(b, "poly_mode"), 2.0f);
            expectEquals(plainOf(b, "osc1_octave"), -1.0f);
            expectEquals(plainOf(b, "pulse_on"), 1.0f);
            expectEquals(plainOf(b, "tape_stop"), 0.0f);   // forced to its default
        }

        beginTest("state: tolerant (garbage and old formats change nothing; labels, unknown ids and out-of-range values are handled)");
        {
            TapedreamProcessor p;
            setPlain(p, "cutoff", 900.0f);
            const char* junk = "not a preset";
            p.setStateInformation(junk, 12);
            p.setStateInformation(junk, 0);
            expectWithinAbsoluteError(plainOf(p, "cutoff"), 900.0f, 0.1f);

            const juce::String text = R"({"format":"tapedream-preset","version":1,"name":"T","params":{
                "poly_mode":"unison","cutoff":99999,"no_such":3,"tape_stop":1,"reverb_freeze":true}})";
            p.setStateInformation(text.toRawUTF8(), static_cast<int>(text.getNumBytesAsUTF8()));
            expectEquals(plainOf(p, "poly_mode"), 1.0f);
            expectEquals(plainOf(p, "cutoff"), 20000.0f);
            expectEquals(plainOf(p, "tape_stop"), 0.0f);
            expectEquals(plainOf(p, "reverb_freeze"), 0.0f);
            expectEquals(p.currentPresetName(), juce::String("T"));
        }

        beginTest("programs: the factory presets, Init first; selecting one sets every parameter and releases held buttons");
        {
            TapedreamProcessor p;
            const auto& factory = p.factoryPresets();
            expect(factory.size() >= 2, "factory presets are embedded");
            expectEquals(p.getNumPrograms(), static_cast<int>(factory.size()));
            expectEquals(p.getProgramName(0), juce::String("Init"));
            // every program in the bundle's index loaded
            juce::var index;
            expect(juce::JSON::parse(tdplugin::WebBundle::get().text("presets/index.json"), index).wasOk());
            expectEquals(static_cast<int>(factory.size()), index["presets"].size());

            setPlain(p, "tape_stop", 1.0f);
            setPlain(p, "reverb_freeze", 1.0f);
            for (int k = 0; k < p.getNumPrograms(); ++k) {
                p.setCurrentProgram(k);
                expectEquals(p.getCurrentProgram(), k);
                expectEquals(p.currentPresetName(), factory[static_cast<size_t>(k)].name);
                const auto& want = factory[static_cast<size_t>(k)].values;
                for (int i = 0; i < td::kNumParams; ++i) {
                    const float w = td::kParamInfo[i].momentary ? td::kParamInfo[i].def : want[static_cast<size_t>(i)];
                    const float g = plainOf(p, td::kParamInfo[i].id);
                    expect(std::fabs(g - w) <= 1e-4f * std::max(1.0f, std::fabs(w)),
                           juce::String(td::kParamInfo[i].id) + " in program " + p.getProgramName(k));
                }
            }
            expectEquals(plainOf(p, "tape_stop"), 0.0f);
            expectEquals(plainOf(p, "reverb_freeze"), 0.0f);

            juce::String announced;
            p.setProgramListener([&](const juce::String& name, const juce::String&) { announced = name; });
            p.setCurrentProgram(1);
            expectEquals(announced, factory[1].name);
            p.setProgramListener(nullptr);
        }

        beginTest("programs: Init, then the Polyphonic group, then the Monophonic group, each named with its group prefix");
        {
            TapedreamProcessor p;
            const auto& factory = p.factoryPresets();
            const auto poly = juce::String::fromUTF8("Poly \xC2\xB7 "), mono = juce::String::fromUTF8("Mono \xC2\xB7 ");
            expectEquals(factory[0].group, juce::String("Init"));
            expectEquals(p.getProgramName(0), juce::String("Init"));
            int phase = 0;   // 0 Init, 1 Polyphonic, 2 Monophonic: only ever moves forward
            int nPoly = 0, nMono = 0;
            for (int k = 1; k < p.getNumPrograms(); ++k) {
                const auto& f = factory[static_cast<size_t>(k)];
                const int g = f.group == "Polyphonic" ? 1 : f.group == "Monophonic" ? 2 : 0;
                expect(g > 0, "program " + juce::String(k) + " is in a factory group");
                expect(g >= phase, "programs are grouped: " + f.name + " is out of order");
                phase = std::max(phase, g);
                (g == 1 ? nPoly : nMono)++;
                expectEquals(p.getProgramName(k), (g == 1 ? poly : mono) + f.name);
                expect(f.category.isNotEmpty(), f.name + " has a category");
            }
            expect(nPoly > 0 && nMono > 0, "both groups are populated");
            expectEquals(nPoly + nMono + 1, p.getNumPrograms());
        }

        beginTest("loadPresetJson (the editor's path): sets the sound, reports ignored keys, ignores a non-preset");
        {
            TapedreamProcessor p;
            auto r = p.loadPresetJson(R"({"format":"tapedream-preset","version":1,"name":"UI","params":{"cutoff":2500,"bogus":1}})");
            expect(r.error.isEmpty());
            expectEquals(r.ignored.size(), 1);
            expectWithinAbsoluteError(plainOf(p, "cutoff"), 2500.0f, 0.3f);
            expectEquals(p.currentPresetName(), juce::String("UI"));
            r = p.loadPresetJson("nonsense");
            expect(r.error.isNotEmpty());
            expectWithinAbsoluteError(plainOf(p, "cutoff"), 2500.0f, 0.3f);
        }

        beginTest("MIDI and the on-screen keyboard make sound; the meters see it");
        {
            TapedreamProcessor p;
            p.prepareToPlay(48000.0, 512);
            juce::MidiBuffer midi;
            midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8) 100), 10);
            renderBlocks(p, 8, 512, midi);
            auto m = p.takeMeters();
            expect(m.peakL > 0.0f && m.peakR > 0.0f, "host MIDI sounds");
            expect(m.voices >= 1);
            renderBlocks(p, 2, 512, [] { juce::MidiBuffer b; b.addEvent(juce::MidiMessage::allNotesOff(1), 0); return b; }());

            TapedreamProcessor q;
            q.prepareToPlay(48000.0, 512);
            q.noteFromUi(64, 90);
            renderBlocks(q, 8, 512);
            m = q.takeMeters();
            expect(m.peakL > 0.0f, "the UI's note sounds");
            q.noteFromUi(64, 0);
            q.noteFromUi(300, 90);   // out of range: ignored
            renderBlocks(q, 400, 512);
            expectEquals(q.takeMeters().voices, 0);
        }

        beginTest("final review: the tail covers the factory releases (20 s)");
        {
            TapedreamProcessor p;
            expect(p.getTailLengthSeconds() >= 20.0);
        }

        beginTest("final review: a program or project load writes no automation for values that did not change, and wraps real changes in gestures");
        {
            struct Counter : juce::AudioProcessorParameter::Listener {
                void parameterValueChanged(int, float) override { ++values; }
                void parameterGestureChanged(int, bool starting) override { (starting ? begins : ends)++; }
                int values = 0, begins = 0, ends = 0;
            } counter;
            TapedreamProcessor p;
            for (auto* prm : p.getParameters()) prm->addListener(&counter);
            p.setCurrentProgram(0);   // Init over a fresh Init: nothing changes
            expectEquals(counter.values, 0);
            expectEquals(counter.begins, 0);
            p.setCurrentProgram(1);
            expect(counter.values > 0, "a different program changes values");
            expect(counter.begins > 0 && counter.begins == counter.ends, "each change is a balanced gesture");
            const int after = counter.values;
            p.setCurrentProgram(1);   // the same program again: no-op
            expectEquals(counter.values, after);
            const auto text = p.presetJson();
            p.loadPresetJson(text);   // and a load of what is already there
            p.setStateInformation(text.toRawUTF8(), static_cast<int>(text.getNumBytesAsUTF8()));
            expectEquals(counter.values, after);
            for (auto* prm : p.getParameters()) prm->removeListener(&counter);
        }

        beginTest("final review: bypass releases held notes once and stays silent; notes played while bypassed are dropped");
        {
            TapedreamProcessor p;
            p.prepareToPlay(48000.0, 512);
            setPlain(p, "aenv_release", 0.02f);
            juce::MidiBuffer midi;
            midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8) 100), 0);
            renderBlocks(p, 8, 512, midi);
            expect(p.takeMeters().voices >= 1);
            juce::AudioBuffer<float> buf(2, 512);
            for (int b = 0; b < 4; ++b) {
                juce::MidiBuffer m;
                m.addEvent(juce::MidiMessage::noteOn(1, 64, (juce::uint8) 100), 0);   // ignored while bypassed
                p.noteFromUi(67, 100);
                for (int c = 0; c < 2; ++c) juce::FloatVectorOperations::fill(buf.getWritePointer(c), 1.0f, 512);
                p.processBlockBypassed(buf, m);
                expectEquals(buf.getMagnitude(0, 512), 0.0f);
                expectEquals(m.getNumEvents(), 0);
            }
            renderBlocks(p, 40, 512);   // back in the chain: the released note has ended, the dropped ones never started
            p.takeMeters();
            renderBlocks(p, 40, 512);
            expectEquals(p.takeMeters().voices, 0);
        }

        beginTest("final review: preparing at an unsupported sample rate is safe (finite output)");
        {
            for (double sr : {16000.0, 24000.0, 192000.0}) {
                TapedreamProcessor p;
                p.prepareToPlay(sr, 512);
                juce::MidiBuffer midi;
                midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8) 100), 0);
                juce::AudioBuffer<float> buf(2, 512);
                bool finite = true;
                float peak = 0.0f;
                for (int b = 0; b < 100; ++b) {
                    juce::MidiBuffer m;
                    if (b == 0) m = midi;
                    p.processBlock(buf, m);
                    for (int c = 0; c < 2; ++c)
                        for (int i = 0; i < 512; ++i) {
                            const float v = buf.getSample(c, i);
                            finite = finite && std::isfinite(v);
                            peak = std::max(peak, std::fabs(v));
                        }
                }
                expect(finite, "finite at " + juce::String(sr));
                expect(peak > 0.001f, "sounds at " + juce::String(sr));
            }
        }

        beginTest("real-time safety: processBlock does not allocate (MIDI, UI notes, transport, all parameters changing)");
        {
            TapedreamProcessor p;
            p.prepareToPlay(48000.0, 256);
            struct Head : juce::AudioPlayHead {
                juce::Optional<PositionInfo> getPosition() const override {
                    PositionInfo i;
                    i.setIsPlaying(true);
                    i.setBpm(100.0);
                    i.setTimeInSamples(pos);
                    return i;
                }
                juce::int64 pos = 0;
            } head;
            p.setPlayHead(&head);
            juce::AudioBuffer<float> buf(2, 256);
            setPlain(p, "age", 0.8f);
            setPlain(p, "tape_dropouts", 1.0f);
            setPlain(p, "pulse_on", 1.0f);
            long allocations = 0;
            for (int b = 0; b < 300; ++b) {
                juce::MidiBuffer midi;
                if (b % 20 == 0) {
                    midi.addEvent(juce::MidiMessage::noteOn(1, 48 + (b / 20) % 24, (juce::uint8) 100), 5);
                    midi.addEvent(juce::MidiMessage::controllerEvent(1, 83, (b / 20) * 8 % 128), 40);
                    midi.addEvent(juce::MidiMessage::pitchWheel(1, 9000), 80);
                    midi.addEvent(juce::MidiMessage::channelPressureChange(1, 70), 90);
                    midi.addEvent(juce::MidiMessage::noteOff(1, 40 + (b / 20) % 24, (juce::uint8) 0), 200);
                }
                if (b % 33 == 0) p.noteFromUi(60 + b % 12, b % 2 ? 0 : 100);
                setPlain(p, "cutoff", 200.0f + 40.0f * static_cast<float>(b));   // a parameter that moves every block
                head.pos = static_cast<juce::int64>(b) * 256;
                tdtest::armAllocCounter();
                p.processBlock(buf, midi);
                allocations += tdtest::disarmAllocCounter();
            }
            expectEquals(allocations, 0L);
            p.setPlayHead(nullptr);
        }

        beginTest("Task 21: a saved project reopens bit-identically (state saves the exact values a preset load meant)");
        {
            TapedreamProcessor a;
            const auto& factory = a.factoryPresets();
            for (size_t k = 1; k < factory.size(); ++k) {
                a.setCurrentProgram(static_cast<int>(k));
                juce::MemoryBlock state;
                a.getStateInformation(state);
                const auto r = tdplugin::fromJson(state.toString());
                expect(r.error.isEmpty());
                for (int i = 0; i < td::kNumParams; ++i) {
                    if (td::kParamInfo[i].momentary) continue;
                    const float want = factory[k].values[static_cast<size_t>(i)];
                    if (r.values[static_cast<size_t>(i)] != want) {
                        expect(false, juce::String(td::kParamInfo[i].id) + " in " + factory[k].name + ": saved " +
                                          juce::String(r.values[static_cast<size_t>(i)], 9) + ", loaded " + juce::String(want, 9));
                        break;
                    }
                }
            }
            // A value the host changed after the load is saved as the host has it.
            setPlain(a, "cutoff", 777.0f);
            juce::MemoryBlock state;
            a.getStateInformation(state);
            const auto r = tdplugin::fromJson(state.toString());
            expectWithinAbsoluteError(r.values[static_cast<size_t>(td::findParam("cutoff"))], 777.0f, 0.1f);
        }

        beginTest("Task 21: a full on-screen-keyboard FIFO never loses a note-off silently (all notes off instead)");
        {
            TapedreamProcessor p;
            p.prepareToPlay(48000.0, 512);
            for (int i = 0; i < 256; ++i) p.noteFromUi(60 + i % 12, 100);   // fills the FIFO (256 slots)
            p.noteFromUi(60, 0);                                           // dropped: the FIFO is full
            renderBlocks(p, 4, 512);                                       // drains the 256 note-ons and the all-notes-off
            renderBlocks(p, 800, 512);                                     // the release is fast after an all-notes-off
            expectEquals(p.takeMeters().voices, 0);
        }

        beginTest("Task 21: setStateInformation selects the matching program (by name and values, not by name alone)");
        {
            TapedreamProcessor a;
            expect(a.getNumPrograms() > 3);
            a.setCurrentProgram(3);
            juce::MemoryBlock state;
            a.getStateInformation(state);
            TapedreamProcessor b;
            b.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
            expectEquals(b.getCurrentProgram(), 3);
            expectEquals(b.currentFactoryFile(), a.factoryPresets()[3].file);
            // A same-named preset with other values is not that program.
            auto edited = tdplugin::fromJson(state.toString());
            edited.values[static_cast<size_t>(td::findParam("cutoff"))] = 1234.5f;
            const auto text = tdplugin::toJson(edited.values, a.factoryPresets()[3].name);
            TapedreamProcessor c;
            c.setCurrentProgram(1);
            c.setStateInformation(text.toRawUTF8(), static_cast<int>(text.getNumBytesAsUTF8()));
            expectEquals(c.currentFactoryFile(), juce::String());

            // The same name with other values, loaded over a program that IS that name: no stale file.
            TapedreamProcessor d;
            d.setCurrentProgram(3);
            expectEquals(d.currentFactoryFile(), a.factoryPresets()[3].file);
            d.setStateInformation(text.toRawUTF8(), static_cast<int>(text.getNumBytesAsUTF8()));
            expectEquals(d.currentPresetName(), a.factoryPresets()[3].name);
            expectEquals(d.currentFactoryFile(), juce::String());
            // The editor's path too.
            d.setCurrentProgram(3);
            d.loadPresetJson(text);
            expectEquals(d.currentFactoryFile(), juce::String());
            // And a program that does match comes back.
            d.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
            expectEquals(d.currentFactoryFile(), a.factoryPresets()[3].file);
        }

        beginTest("Task 21: the editor opens only http and https links in the system browser");
        {
            expect(TapedreamEditor::isExternalWebUrl("https://github.com/geoffmyers/tapedream"));
            expect(TapedreamEditor::isExternalWebUrl("HTTP://example.org/a"));
            expect(!TapedreamEditor::isExternalWebUrl("file:///Applications/Utilities/Terminal.app"));
            expect(!TapedreamEditor::isExternalWebUrl("x-apple.systempreferences:com.apple.preference.security"));
            expect(!TapedreamEditor::isExternalWebUrl("javascript:alert(1)"));
            expect(!TapedreamEditor::isExternalWebUrl("ftp://example.org/x"));
            expect(!TapedreamEditor::isExternalWebUrl(""));
        }

        beginTest("web bundle: the page is served, unknown paths and path escapes are not");
        {
            const auto& bundle = tdplugin::WebBundle::get();
            const auto root = bundle.resource("/");
            expect(root.has_value());
            if (root) expectEquals(root->mimeType, juce::String("text/html"));
            expect(bundle.resource("/index.html").has_value());
            expect(bundle.resource("/index.html?x=1").has_value());
            expect(!bundle.resource("/no/such/file.js").has_value());
            expect(!bundle.resource("/../secret").has_value());
            expect(bundle.numEntries() > 5);
        }
    }
};

PluginTests pluginTests;

}  // namespace
