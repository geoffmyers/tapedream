// tapedream-plugin-render: renders a MIDI file through the real plugin Processor (parameters, state, MIDI conversion,
// transport), headless. It is the plugin half of the AU <-> native parity check (plugin/ci/parity.sh), the twin of
// tapedream-render, and uses the same defaults and argument names.
//
//   tapedream-plugin-render --preset P.json --midi M.mid --out O.wav [--seed N] [--rate 48000] [--block 512]
//                           [--tail 4.0] [--bpm 120]
//
// The preset goes in through setStateInformation (what a DAW does), the MIDI through processBlock with a fake playhead
// (playing, 120 BPM, from sample 0).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

#include "Processor.h"
#include "midi_file.h"
#include "wav.h"

namespace {

void usage() {
    std::fprintf(stderr,
                 "usage: tapedream-plugin-render --preset P.json --midi M.mid --out O.wav [--seed N] [--rate 48000]\n"
                 "                               [--block 512] [--tail 4.0] [--bpm 120]\n");
}

class FakePlayHead : public juce::AudioPlayHead {
public:
    juce::Optional<PositionInfo> getPosition() const override {
        PositionInfo p;
        p.setIsPlaying(true);
        p.setBpm(bpm);
        p.setTimeInSamples(position);
        return p;
    }
    double bpm = 120.0;
    juce::int64 position = 0;
};

juce::MidiMessage toJuce(const td::TimedEvent& e) {
    const int ch = e.channel + 1;
    switch (e.type) {
        case td::EventType::NoteOn: return juce::MidiMessage::noteOn(ch, e.data1, static_cast<juce::uint8>(e.data2));
        case td::EventType::NoteOff: return juce::MidiMessage::noteOff(ch, e.data1, static_cast<juce::uint8>(0));
        case td::EventType::ControlChange: return juce::MidiMessage::controllerEvent(ch, e.data1, e.data2);
        case td::EventType::PitchBend:
            return juce::MidiMessage::pitchWheel(ch, std::clamp(static_cast<int>(std::lround(e.value * 8192.0f)) + 8192, 0, 16383));
        case td::EventType::ChannelPressure:
            return juce::MidiMessage::channelPressureChange(ch, static_cast<int>(std::lround(e.value * 127.0f)));
        case td::EventType::AllNotesOff: return juce::MidiMessage::allNotesOff(ch);
    }
    return {};
}

}  // namespace

int main(int argc, char** argv) {
    juce::ScopedJuceInitialiser_GUI juceInit;   // a MessageManager, as in a host

    std::string presetPath, midiPath, outPath;
    long seed = -1;
    int rate = 48000, block = 128;
    double tail = 4.0, bpm = 120.0;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : nullptr; };
        const char* v = nullptr;
        if (a == "--help" || a == "-h") { usage(); return 0; }
        if (a == "--preset" && (v = next())) presetPath = v;
        else if (a == "--midi" && (v = next())) midiPath = v;
        else if (a == "--out" && (v = next())) outPath = v;
        else if (a == "--seed" && (v = next())) seed = std::atol(v);
        else if (a == "--rate" && (v = next())) rate = std::atoi(v);
        else if (a == "--block" && (v = next())) block = std::atoi(v);
        else if (a == "--tail" && (v = next())) tail = std::atof(v);
        else if (a == "--bpm" && (v = next())) bpm = std::atof(v);
        else {
            std::fprintf(stderr, "tapedream-plugin-render: bad or incomplete argument '%s'\n", a.c_str());
            usage();
            return 2;
        }
    }
    if (presetPath.empty() || midiPath.empty() || outPath.empty()) { usage(); return 2; }
    if (rate < 8000 || rate > 192000 || block < 1 || block > 4096 || tail < 0.0 || bpm <= 0.0) {
        std::fprintf(stderr, "tapedream-plugin-render: argument out of range\n");
        return 2;
    }

    const juce::File presetFile(presetPath);
    if (!presetFile.existsAsFile()) { std::fprintf(stderr, "tapedream-plugin-render: cannot open %s\n", presetPath.c_str()); return 2; }
    juce::MemoryBlock presetBytes;
    presetFile.loadFileAsData(presetBytes);

    std::vector<td::TimedEvent> midi;
    try {
        midi = td::readMidiFile(midiPath);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "tapedream-plugin-render: %s\n", e.what());
        return 2;
    }

    TapedreamProcessor processor;
    const auto loaded = tdplugin::fromJson(juce::String::fromUTF8(static_cast<const char*>(presetBytes.getData()), static_cast<int>(presetBytes.getSize())));
    if (loaded.error.isNotEmpty()) { std::fprintf(stderr, "tapedream-plugin-render: %s\n", loaded.error.toRawUTF8()); return 2; }
    for (const auto& k : loaded.ignored) std::fprintf(stderr, "preset: ignored key '%s'\n", k.toRawUTF8());
    for (const auto& w : loaded.warnings) std::fprintf(stderr, "preset: warning: %s\n", w.toRawUTF8());
    processor.setStateInformation(presetBytes.getData(), static_cast<int>(presetBytes.getSize()));
    if (seed >= 0) {
        auto* variation = processor.state.getParameter("variation");
        variation->setValueNotifyingHost(variation->convertTo0to1(static_cast<float>(seed)));
    }

    processor.setPlayConfigDetails(0, 2, rate, block);
    processor.prepareToPlay(static_cast<double>(rate), block);
    FakePlayHead playHead;
    playHead.bpm = bpm;
    processor.setPlayHead(&playHead);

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
    juce::AudioBuffer<float> storage(2, block);
    juce::MidiBuffer buffer;
    size_t next = 0;
    for (long long start = 0; start < total; start += block) {
        const int n = static_cast<int>(std::min<long long>(block, total - start));
        buffer.clear();
        for (; next < midi.size() && times[next] < start + n; ++next)
            buffer.addEvent(toJuce(midi[next]), static_cast<int>(std::max<long long>(times[next] - start, 0)));
        playHead.position = start;
        juce::AudioBuffer<float> view(storage.getArrayOfWritePointers(), 2, n);
        processor.processBlock(view, buffer);
        for (int i = 0; i < n; ++i) {
            wav.samples[static_cast<size_t>(start + i) * 2] = view.getSample(0, i);
            wav.samples[static_cast<size_t>(start + i) * 2 + 1] = view.getSample(1, i);
        }
    }

    try {
        td::writeWavFloat(outPath, wav);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "tapedream-plugin-render: %s\n", e.what());
        return 2;
    }
    processor.releaseResources();
    return 0;
}
