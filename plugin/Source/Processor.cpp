#include "Processor.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

#include "Editor.h"

namespace {
constexpr float kUnset = std::numeric_limits<float>::quiet_NaN();   // NaN never compares equal: forces a push

// Raises an atomic to at least `v` (single writer; the reader exchanges it back to 0).
void raiseTo(std::atomic<float>& a, float v) {
    if (v > a.load(std::memory_order_relaxed)) a.store(v, std::memory_order_relaxed);
}
}  // namespace

TapedreamProcessor::TapedreamProcessor()
    : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      state(*this, nullptr, "tapedream", tdplugin::createParameterLayout()),
      engine_(std::make_unique<td::Engine>()),
      factory_(tdplugin::loadFactoryPresets(tdplugin::WebBundle::get())) {
    for (int i = 0; i < td::kNumParams; ++i) {
        raw_[static_cast<size_t>(i)] = state.getRawParameterValue(td::kParamInfo[i].id);
        params_[static_cast<size_t>(i)] = state.getParameter(td::kParamInfo[i].id);
        jassert(raw_[static_cast<size_t>(i)] != nullptr && params_[static_cast<size_t>(i)] != nullptr);
    }
    last_.fill(kUnset);
}

TapedreamProcessor::~TapedreamProcessor() = default;

void TapedreamProcessor::prepareToPlay(double sampleRate, int maxBlockSize) {
    sampleRate_ = sampleRate;
    engine_->prepare(sampleRate, maxBlockSize);
    pushAllParameters();
    engine_->reset();   // the same order as tapedream-render (prepare, every parameter, reset): the smoothers start on the loaded values
    playingPrev_ = false;
    cpu_ = 0.0f;
}

bool TapedreamProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const {
    return layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}

void TapedreamProcessor::pushAllParameters() {
    for (int i = 0; i < td::kNumParams; ++i) {
        const float v = engineValue(i);
        last_[static_cast<size_t>(i)] = v;
        engine_->setParam(static_cast<td::ParamId>(i), v);
    }
}

namespace {
std::uint64_t pack(float hostValue, float exact) {
    std::uint32_t a, b;
    std::memcpy(&a, &hostValue, 4);
    std::memcpy(&b, &exact, 4);
    return (static_cast<std::uint64_t>(a) << 32) | b;
}
}  // namespace

float TapedreamProcessor::engineValue(int i) const {
    const float host = raw_[static_cast<size_t>(i)]->load(std::memory_order_relaxed);
    const std::uint64_t e = exact_[static_cast<size_t>(i)].load(std::memory_order_relaxed);
    if (e != 0 && static_cast<std::uint32_t>(e >> 32) == pack(host, 0.0f) >> 32) {
        const std::uint32_t bits = static_cast<std::uint32_t>(e);
        float exact;
        std::memcpy(&exact, &bits, 4);
        return exact;
    }
    return host;
}

void TapedreamProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) {
    juce::ScopedNoDenormals noDenormals;
    const auto startTicks = juce::Time::getHighResolutionTicks();
    const int n = buffer.getNumSamples();
    bypassedPrev_ = false;

    // Transport. A stopped-to-playing edge puts every parameter back on its host value, so a bounce does not start
    // from where a MIDI controller (CC82/83/84) left Age, Dream or Tracking on the last pass.
    td::Transport t;
    if (auto* ph = getPlayHead()) {
        if (auto pos = ph->getPosition()) {
            t.playing = pos->getIsPlaying();
            if (auto s = pos->getTimeInSamples()) t.positionSamples = static_cast<double>(*s);
            if (auto bpm = pos->getBpm()) t.bpm = *bpm;
        }
    }
    if (t.playing && !playingPrev_) last_.fill(kUnset);
    playingPrev_ = t.playing;
    engine_->setTransport(t);

    // Host parameters to the engine (only the ones that moved; momentary buttons included).
    for (int i = 0; i < td::kNumParams; ++i) {
        const float v = engineValue(i);
        if (v != last_[static_cast<size_t>(i)]) {
            last_[static_cast<size_t>(i)] = v;
            engine_->setParam(static_cast<td::ParamId>(i), v);
        }
    }

    // Events: the on-screen keyboard first (offset 0), then the host's MIDI (offsets are non-decreasing: MidiBuffer
    // iterates in time order).
    int count = 0;
    const int maxEvents = static_cast<int>(events_.size());
    {
        const auto scope = uiFifo_.read(uiFifo_.getNumReady());
        auto add = [&](int start, int size) {
            for (int k = 0; k < size && count < maxEvents; ++k) {
                const UiNote u = uiNotes_[static_cast<size_t>(start + k)];
                td::Event e{};
                e.offset = 0;
                e.type = u.velocity > 0 ? td::EventType::NoteOn : td::EventType::NoteOff;
                e.data1 = u.note;
                e.data2 = u.velocity;
                events_[static_cast<size_t>(count++)] = e;
            }
        };
        add(scope.startIndex1, scope.blockSize1);
        add(scope.startIndex2, scope.blockSize2);
    }
    // The FIFO was full and dropped a note (a note-off among them, perhaps): a stuck note is worse than a cut one, so
    // everything is released.
    if (uiDropped_.exchange(false, std::memory_order_relaxed) && count < maxEvents) {
        td::Event e{};
        e.offset = 0;
        e.type = td::EventType::AllNotesOff;
        events_[static_cast<size_t>(count++)] = e;
    }
    for (const auto meta : midi) {
        if (count >= maxEvents) break;
        const auto m = meta.getMessage();
        td::Event e{};
        e.offset = std::clamp(meta.samplePosition, 0, std::max(0, n - 1));
        e.channel = static_cast<uint8_t>(std::max(0, m.getChannel() - 1));
        if (m.isNoteOn()) {
            e.type = td::EventType::NoteOn;
            e.data1 = static_cast<uint8_t>(m.getNoteNumber());
            e.data2 = m.getVelocity();
        } else if (m.isNoteOff()) {
            e.type = td::EventType::NoteOff;
            e.data1 = static_cast<uint8_t>(m.getNoteNumber());
        } else if (m.isPitchWheel()) {
            e.type = td::EventType::PitchBend;
            e.value = (static_cast<float>(m.getPitchWheelValue()) - 8192.0f) / 8192.0f;
        } else if (m.isController()) {
            e.type = td::EventType::ControlChange;   // CC120 and CC123 included: the engine treats them as all sound/notes off
            e.data1 = static_cast<uint8_t>(m.getControllerNumber());
            e.data2 = static_cast<uint8_t>(m.getControllerValue());
        } else if (m.isChannelPressure()) {
            e.type = td::EventType::ChannelPressure;
            e.value = static_cast<float>(m.getChannelPressureValue()) / 127.0f;
        } else if (m.isAllNotesOff() || m.isAllSoundOff()) {
            e.type = td::EventType::AllNotesOff;
        } else {
            continue;
        }
        events_[static_cast<size_t>(count++)] = e;
    }
    midi.clear();

    buffer.clear();
    if (buffer.getNumChannels() >= 2) {
        engine_->process(buffer.getWritePointer(0), buffer.getWritePointer(1), n, events_.data(), count);

        const td::Meters& m = engine_->meters();
        raiseTo(peakL_, m.peakL);
        raiseTo(peakR_, m.peakR);
        voices_.store(m.activeVoices, std::memory_order_relaxed);
        tapeSpeed_.store(m.tapeSpeed, std::memory_order_relaxed);
        wowNow_.store(m.wowNow, std::memory_order_relaxed);
        dropoutNow_.store(m.dropoutNow, std::memory_order_relaxed);
        trackingErrorNow_.store(m.trackingErrorNow, std::memory_order_relaxed);
        engineAge_.store(engine_->getParam(td::ParamId::age), std::memory_order_relaxed);
        engineDream_.store(engine_->getParam(td::ParamId::dream), std::memory_order_relaxed);
        engineTracking_.store(engine_->getParam(td::ParamId::tracking), std::memory_order_relaxed);
    }

    if (n > 0 && sampleRate_ > 0.0) {
        const double used = juce::Time::highResolutionTicksToSeconds(juce::Time::getHighResolutionTicks() - startTicks);
        const float share = static_cast<float>(used / (static_cast<double>(n) / sampleRate_));
        cpu_ += 0.1f * (share - cpu_);
        cpuOut_.store(cpu_, std::memory_order_relaxed);
    }
}

void TapedreamProcessor::processBlockBypassed(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) {
    juce::ScopedNoDenormals noDenormals;
    if (!bypassedPrev_ && buffer.getNumChannels() >= 2 && buffer.getNumSamples() > 0) {
        td::Event off{};
        off.offset = 0;
        off.type = td::EventType::AllNotesOff;
        engine_->process(buffer.getWritePointer(0), buffer.getWritePointer(1), buffer.getNumSamples(), &off, 1);   // output discarded
    }
    bypassedPrev_ = true;
    uiFifo_.read(uiFifo_.getNumReady());   // on-screen notes played while bypassed are dropped, not queued up
    uiDropped_.store(false, std::memory_order_relaxed);
    midi.clear();
    buffer.clear();
}

TapedreamProcessor::Meters TapedreamProcessor::takeMeters() {
    Meters m;
    m.peakL = peakL_.exchange(0.0f, std::memory_order_relaxed);
    m.peakR = peakR_.exchange(0.0f, std::memory_order_relaxed);
    m.voices = voices_.load(std::memory_order_relaxed);
    m.tapeSpeed = tapeSpeed_.load(std::memory_order_relaxed);
    m.wowNow = wowNow_.load(std::memory_order_relaxed);
    m.dropoutNow = dropoutNow_.load(std::memory_order_relaxed);
    m.trackingErrorNow = trackingErrorNow_.load(std::memory_order_relaxed);
    m.cpu = cpuOut_.load(std::memory_order_relaxed);
    m.age = engineAge_.load(std::memory_order_relaxed);
    m.dream = engineDream_.load(std::memory_order_relaxed);
    m.tracking = engineTracking_.load(std::memory_order_relaxed);
    return m;
}

void TapedreamProcessor::noteFromUi(int note, int velocity) {
    if (note < 0 || note > 127) return;
    const auto scope = uiFifo_.write(1);
    if (scope.blockSize1 > 0)
        uiNotes_[static_cast<size_t>(scope.startIndex1)] = {static_cast<uint8_t>(note), static_cast<uint8_t>(std::clamp(velocity, 0, 127))};
    else if (scope.blockSize2 > 0)
        uiNotes_[static_cast<size_t>(scope.startIndex2)] = {static_cast<uint8_t>(note), static_cast<uint8_t>(std::clamp(velocity, 0, 127))};
    else
        uiDropped_.store(true, std::memory_order_relaxed);   // full: the audio thread turns this into an all-notes-off
}

// ---------------------------------------------------------------- presets, programs, state

void TapedreamProcessor::setAllParameters(const tdplugin::ParamValues& values) {
    for (int i = 0; i < td::kNumParams; ++i) {
        auto* p = params_[static_cast<size_t>(i)];
        // A momentary button (Tape Stop, Freeze) is never loaded held: the values array already carries its default.
        // A parameter that already holds the value is not written at all (a host in Latch, Write or Touch would record
        // a no-op set as automation on every program change or project load); a real change is wrapped in a gesture.
        const float target = p->convertTo0to1(values[static_cast<size_t>(i)]);
        if (std::fabs(p->getValue() - target) > 1e-7f) {
            p->beginChangeGesture();
            p->setValueNotifyingHost(target);
            p->endChangeGesture();
        }
        exact_[static_cast<size_t>(i)].store(pack(raw_[static_cast<size_t>(i)]->load(), values[static_cast<size_t>(i)]), std::memory_order_relaxed);
    }
}

juce::String TapedreamProcessor::currentPresetName() const {
    const juce::ScopedLock sl(nameLock_);
    return presetName_;
}

juce::String TapedreamProcessor::currentFactoryFile() const {
    const int k = factoryIndex_.load();   // -1: the sound is nobody's factory preset (a user preset, edited values)
    if (k < 0 || k >= static_cast<int>(factory_.size())) return {};
    return factory_[static_cast<size_t>(k)].file;
}

// The factory program a loaded preset is: the name must match and, when the values are known, so must they (a
// same-named preset with other values is the user's own). -1 when it is none.
int TapedreamProcessor::findFactoryProgram(const juce::String& name, const tdplugin::ParamValues& values) const {
    for (size_t k = 0; k < factory_.size(); ++k) {
        if (factory_[k].name != name) continue;
        bool same = true;
        for (int i = 0; i < td::kNumParams && same; ++i) {
            if (td::kParamInfo[i].momentary) continue;
            const float a = factory_[k].values[static_cast<size_t>(i)], b = values[static_cast<size_t>(i)];
            same = std::fabs(a - b) <= 1e-6f * std::max(1.0f, std::fabs(a));
        }
        if (same) return static_cast<int>(k);
    }
    return -1;
}

juce::String TapedreamProcessor::presetJson() const {
    tdplugin::ParamValues v{};
    // The values the engine is playing (the exact ones while a preset load still stands), so reopening a project is bit-identical.
    for (int i = 0; i < td::kNumParams; ++i) v[static_cast<size_t>(i)] = engineValue(i);
    return tdplugin::toJson(v, currentPresetName());
}

tdplugin::PresetLoad TapedreamProcessor::loadPresetJson(const juce::String& text) {
    auto r = tdplugin::fromJson(text);
    if (r.error.isNotEmpty()) return r;
    setAllParameters(r.values);
    {
        const juce::ScopedLock sl(nameLock_);
        presetName_ = r.name.isNotEmpty() ? r.name : juce::String("Untitled");
    }
    const int k = findFactoryProgram(r.name, r.values);
    if (k >= 0) currentProgram_.store(k);
    factoryIndex_.store(k);
    return r;
}

int TapedreamProcessor::getNumPrograms() { return std::max(1, static_cast<int>(factory_.size())); }

const juce::String TapedreamProcessor::getProgramName(int index) {
    if (index >= 0 && index < static_cast<int>(factory_.size())) return factory_[static_cast<size_t>(index)].programName;
    return "Init";
}

void TapedreamProcessor::setCurrentProgram(int index) {
    if (index < 0 || index >= static_cast<int>(factory_.size())) return;
    const auto& f = factory_[static_cast<size_t>(index)];
    setAllParameters(f.values);
    {
        const juce::ScopedLock sl(nameLock_);
        presetName_ = f.name;
    }
    currentProgram_.store(index);
    factoryIndex_.store(index);
    announceProgram(index);
}

void TapedreamProcessor::setProgramListener(ProgramListener listener) {
    const juce::ScopedLock sl(nameLock_);
    programListener_ = std::move(listener);
}

void TapedreamProcessor::announceProgram(int index) {
    juce::WeakReference<TapedreamProcessor> self(this);
    auto notify = [self, index] {
        if (self == nullptr || index >= static_cast<int>(self->factory_.size())) return;
        ProgramListener listener;
        {
            const juce::ScopedLock sl(self->nameLock_);
            listener = self->programListener_;
        }
        const auto& f = self->factory_[static_cast<size_t>(index)];
        if (listener) listener(f.name, f.file);
    };
    if (juce::MessageManager::existsAndIsCurrentThread()) notify();
    else if (juce::MessageManager::getInstanceWithoutCreating() != nullptr) juce::MessageManager::callAsync(notify);
}

void TapedreamProcessor::getStateInformation(juce::MemoryBlock& dest) {
    const auto text = presetJson();
    dest.replaceAll(text.toRawUTF8(), text.getNumBytesAsUTF8());
}

void TapedreamProcessor::setStateInformation(const void* data, int size) {
    // Tolerant: a text that is not a preset (an empty session, an older format) leaves the sound as it is.
    const auto r = tdplugin::fromJson(juce::String::fromUTF8(static_cast<const char*>(data), size));
    if (r.error.isNotEmpty()) return;
    setAllParameters(r.values);
    {
        const juce::ScopedLock sl(nameLock_);
        presetName_ = r.name.isNotEmpty() ? r.name : juce::String("Init");
    }
    const int k = findFactoryProgram(r.name, r.values);
    if (k >= 0) currentProgram_.store(k);
    factoryIndex_.store(k);
}

juce::AudioProcessorEditor* TapedreamProcessor::createEditor() { return new TapedreamEditor(*this); }
