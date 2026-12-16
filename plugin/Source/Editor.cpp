#include "Editor.h"

#include "WebBundle.h"

namespace {
juce::var presetEntry(const tdplugin::FactoryPreset& f) {
    auto* o = new juce::DynamicObject();
    o->setProperty("file", f.file);
    o->setProperty("name", f.name);
    o->setProperty("group", f.group);
    o->setProperty("category", f.category);
    return juce::var(o);
}

juce::var stringArray(const juce::StringArray& a) {
    juce::Array<juce::var> out;
    for (const auto& s : a) out.add(s);
    return juce::var(out);
}
}  // namespace

std::vector<std::unique_ptr<juce::WebSliderRelay>> TapedreamEditor::makeRelays() {
    std::vector<std::unique_ptr<juce::WebSliderRelay>> relays;
    relays.reserve(td::kNumParams);
    for (int i = 0; i < td::kNumParams; ++i) relays.push_back(std::make_unique<juce::WebSliderRelay>(td::kParamInfo[i].id));
    return relays;
}

juce::WebBrowserComponent::Options TapedreamEditor::makeOptions() {
    using Completion = juce::WebBrowserComponent::NativeFunctionCompletion;
    auto options = juce::WebBrowserComponent::Options{}
        .withNativeIntegrationEnabled()
        .withKeepPageLoadedWhenBrowserIsHidden()
        .withResourceProvider([](const juce::String& url) { return tdplugin::WebBundle::get().resource(url); });
    for (auto& relay : relays_) options = options.withOptionsFrom(*relay);

    return options
        // loadPresetJson(text) -> {ok, error, name, ignored, warnings}
        .withNativeFunction("loadPresetJson", [this](const juce::Array<juce::var>& args, Completion done) {
            const auto r = processor_.loadPresetJson(args.isEmpty() ? juce::String() : args[0].toString());
            auto* o = new juce::DynamicObject();
            o->setProperty("ok", r.error.isEmpty());
            o->setProperty("error", r.error);
            o->setProperty("name", r.name);
            o->setProperty("ignored", stringArray(r.ignored));
            o->setProperty("warnings", stringArray(r.warnings));
            done(juce::var(o));
        })
        // savePresetJson() -> the current sound as preset text
        .withNativeFunction("savePresetJson", [this](const juce::Array<juce::var>&, Completion done) { done(processor_.presetJson()); })
        // listFactoryPresets() -> {presets: [{file, name, group}] in program order, current: {name, file}}
        .withNativeFunction("listFactoryPresets", [this](const juce::Array<juce::var>&, Completion done) {
            juce::Array<juce::var> list;
            for (const auto& f : processor_.factoryPresets()) list.add(presetEntry(f));
            auto* current = new juce::DynamicObject();
            current->setProperty("name", processor_.currentPresetName());
            current->setProperty("file", processor_.currentFactoryFile());
            auto* o = new juce::DynamicObject();
            o->setProperty("presets", juce::var(list));
            o->setProperty("current", juce::var(current));
            done(juce::var(o));
        })
        // getMeters() -> the numbers behind the level meters, the tape deck and the engine's Age/Dream/Tracking
        .withNativeFunction("getMeters", [this](const juce::Array<juce::var>&, Completion done) {
            const auto m = processor_.takeMeters();
            auto* o = new juce::DynamicObject();
            o->setProperty("peakL", m.peakL);
            o->setProperty("peakR", m.peakR);
            o->setProperty("voices", m.voices);
            o->setProperty("tapeSpeed", m.tapeSpeed);
            o->setProperty("wowNow", m.wowNow);
            o->setProperty("dropoutNow", m.dropoutNow);
            o->setProperty("trackingErrorNow", m.trackingErrorNow);
            o->setProperty("cpu", m.cpu);
            o->setProperty("age", m.age);
            o->setProperty("dream", m.dream);
            o->setProperty("tracking", m.tracking);
            done(juce::var(o));
        })
        // noteFromUi(note, velocity): the on-screen keyboard (velocity 0 = note off), into the processor's lock-free FIFO
        .withNativeFunction("noteFromUi", [this](const juce::Array<juce::var>& args, Completion done) {
            if (args.size() >= 2) {
                const int note = static_cast<int>(args[0]), velocity = static_cast<int>(args[1]);
                if (note >= 0 && note < 128) uiHeld_[static_cast<size_t>(note)] = velocity > 0;
                processor_.noteFromUi(note, velocity);
            }
            done(juce::var());
        });
}

bool TapedreamEditor::isExternalWebUrl(const juce::String& url) {
    const auto lower = url.trim().toLowerCase();
    return lower.startsWith("http://") || lower.startsWith("https://");
}

namespace {
void openExternally(const juce::String& url) {
    if (TapedreamEditor::isExternalWebUrl(url)) juce::URL(url).launchInDefaultBrowser();
}
}  // namespace

bool TapedreamEditor::Browser::pageAboutToLoad(const juce::String& newURL) {
    if (newURL.startsWith(juce::WebBrowserComponent::getResourceProviderRoot()) || newURL == "about:blank") return true;
    openExternally(newURL);
    return false;
}

void TapedreamEditor::Browser::newWindowAttemptingToLoad(const juce::String& newURL) { openExternally(newURL); }

TapedreamEditor::TapedreamEditor(TapedreamProcessor& p)
    : AudioProcessorEditor(&p), processor_(p), relays_(makeRelays()), web_(makeOptions()) {
    attachments_.reserve(relays_.size());
    for (int i = 0; i < td::kNumParams; ++i)
        attachments_.push_back(std::make_unique<juce::WebSliderParameterAttachment>(
            *p.state.getParameter(td::kParamInfo[i].id), *relays_[static_cast<size_t>(i)], nullptr));

    processor_.setProgramListener([this](const juce::String& name, const juce::String& file) {
        auto* o = new juce::DynamicObject();
        o->setProperty("name", name);
        o->setProperty("file", file);
        web_.emitEventIfBrowserIsVisible("presetChanged", juce::var(o));
    });

    addAndMakeVisible(web_);
    web_.goToURL(juce::WebBrowserComponent::getResourceProviderRoot());

    setResizable(true, true);
    setResizeLimits(640, 400, 2560, 1600);
    getConstrainer()->setFixedAspectRatio(1280.0 / 800.0);
    setSize(1280, 800);
}

TapedreamEditor::~TapedreamEditor() {
    processor_.setProgramListener(nullptr);
    // Closing the window with an on-screen key down: its note-off would never arrive (the page is gone), so release it here.
    for (int note = 0; note < 128; ++note)
        if (uiHeld_[static_cast<size_t>(note)]) processor_.noteFromUi(note, 0);
}

void TapedreamEditor::resized() { web_.setBounds(getLocalBounds()); }
