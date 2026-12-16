#pragma once
#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

#include "ParamLayout.h"
#include "PresetIO.h"
#include "WebBundle.h"
#include "tapedream/engine.h"

// Hosts the deterministic engine. Every engine parameter is a host parameter (ParamLayout.cpp); processBlock pushes the
// ones that changed to the engine, converts MIDI (and the on-screen keyboard's notes) to engine events, and passes the
// host transport. The state is the preset JSON (PresetIO), the factory presets are the programs.
//
// Real-time rules for processBlock: no allocation, locks or std::function. Parameters are read from atomics, events go
// into a fixed array, the editor's notes arrive through a lock-free FIFO and the meters leave through atomics.
class TapedreamProcessor : public juce::AudioProcessor {
public:
    TapedreamProcessor();
    ~TapedreamProcessor() override;

    void prepareToPlay(double sampleRate, int maxBlockSize) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    // Bypass: silence, and every held note is released once (the engine is not advanced, so a held note would otherwise
    // still be held when the plug-in comes back).
    void processBlockBypassed(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "Tapedream"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    // Release times and the reverb (decay up to 60 s) can outlast any fixed number: 20 s covers the factory sounds' tails,
    // so a host that stops after the tail (offline bounce) does not cut a normal one.
    double getTailLengthSeconds() const override { return 20.0; }

    // Programs = the factory presets (Init first).
    int getNumPrograms() override;
    int getCurrentProgram() override { return currentProgram_.load(); }
    void setCurrentProgram(int index) override;
    const juce::String getProgramName(int index) override;
    void changeProgramName(int, const juce::String&) override {}

    // State = the preset JSON of the current parameter values.
    void getStateInformation(juce::MemoryBlock& dest) override;
    void setStateInformation(const void* data, int size) override;

    // ---- for the editor and the tools (message thread unless noted) ----
    const std::vector<tdplugin::FactoryPreset>& factoryPresets() const { return factory_; }
    juce::String currentPresetName() const;
    // The factory preset the current name belongs to ("" when it is not one of them).
    juce::String currentFactoryFile() const;
    // The current parameter values as preset text (what getStateInformation stores).
    juce::String presetJson() const;
    // Sets every parameter from a preset text with the tolerant rules of PresetIO; the result says what was ignored.
    // A text that is not a preset (result.error) changes nothing.
    tdplugin::PresetLoad loadPresetJson(const juce::String& text);
    // The on-screen keyboard. vel 0 = note off. Single producer (the message thread).
    void noteFromUi(int note, int velocity);
    // The host selected a program: the listener runs on the message thread with the program's name and file.
    using ProgramListener = std::function<void(const juce::String& name, const juce::String& file)>;
    void setProgramListener(ProgramListener listener);

    struct Meters {
        float peakL = 0, peakR = 0;   // peak since the last call
        int voices = 0;
        float tapeSpeed = 1, wowNow = 0, dropoutNow = 0, trackingErrorNow = 0;
        float cpu = 0;                // share of the audio block's time the engine used (smoothed)
        float age = 0, dream = 0, tracking = 0;   // the engine's values (MIDI CC83/84/82 move them past the host parameters)
    };
    Meters takeMeters();   // any thread

    juce::AudioProcessorValueTreeState state;

private:
    struct UiNote { uint8_t note = 0, velocity = 0; };

    void setAllParameters(const tdplugin::ParamValues& values);
    // The engine value of parameter i: the exact value a preset loaded while the host parameter still holds what that load
    // left in it (normalised storage rounds to float and some sounds, e.g. sample-and-hold LFOs, are sensitive to the last
    // bit), otherwise the host parameter's own value.
    float engineValue(int i) const;
    void pushAllParameters();   // every host value to the engine, now (audio thread or before playing)
    void announceProgram(int index);
    int findFactoryProgram(const juce::String& name, const tdplugin::ParamValues& values) const;

    std::unique_ptr<td::Engine> engine_;
    std::array<std::atomic<float>*, td::kNumParams> raw_{};          // the host parameters' plain values
    std::array<juce::RangedAudioParameter*, td::kNumParams> params_{};
    std::array<float, td::kNumParams> last_{};                       // last value pushed to the engine
    // Per parameter: the host value after the last preset load (high 32 bits) and the exact plain value that load meant
    // (low 32 bits), packed so the audio thread reads both at once.
    std::array<std::atomic<std::uint64_t>, td::kNumParams> exact_{};
    std::array<td::Event, td::Engine::kEventQueue> events_{};

    static constexpr int kUiFifo = 256;
    juce::AbstractFifo uiFifo_{kUiFifo};
    std::array<UiNote, kUiFifo> uiNotes_{};
    std::atomic<bool> uiDropped_{false};   // set when the FIFO was full

    std::vector<tdplugin::FactoryPreset> factory_;
    mutable juce::CriticalSection nameLock_;   // never taken on the audio thread
    ProgramListener programListener_;
    juce::String presetName_ = "Init";
    std::atomic<int> currentProgram_{0};
    std::atomic<int> factoryIndex_{0};   // the factory program the sound is exactly, or -1 (Init at the start)

    double sampleRate_ = 48000.0;
    bool playingPrev_ = false;
    bool bypassedPrev_ = false;
    float cpu_ = 0.0f;
    std::atomic<float> peakL_{0}, peakR_{0}, cpuOut_{0};
    std::atomic<int> voices_{0};
    std::atomic<float> tapeSpeed_{1}, wowNow_{0}, dropoutNow_{0}, trackingErrorNow_{0};
    std::atomic<float> engineAge_{0}, engineDream_{0}, engineTracking_{0};

    JUCE_DECLARE_WEAK_REFERENCEABLE(TapedreamProcessor)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(TapedreamProcessor)
};
