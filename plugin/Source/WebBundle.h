// The web UI (the same bundle the browser app is built from: web/dist-plugin) and the factory presets inside it, embedded
// in the plugin as one zip (BinaryData::tapedream_web_zip, see plugin/CMakeLists.txt).
#pragma once
#include <optional>
#include <vector>

#include <juce_core/juce_core.h>
#include <juce_gui_extra/juce_gui_extra.h>

#include "PresetIO.h"

namespace tdplugin {

class WebBundle {
public:
    // The process-wide bundle (read once; the zip is immutable).
    static const WebBundle& get();

    // path as the WebView sends it: "/" or "/assets/index.js" (the query and fragment are ignored).
    std::optional<juce::WebBrowserComponent::Resource> resource(const juce::String& path) const;
    // The text of an entry ("presets/index.json"); empty when it does not exist.
    juce::String text(const juce::String& entry) const;
    int numEntries() const { return zip_.getNumEntries(); }

private:
    WebBundle();
    std::vector<std::byte> read(const juce::String& entry) const;

    juce::MemoryInputStream stream_;
    mutable juce::ZipFile zip_;
    mutable juce::CriticalSection lock_;
};

struct FactoryPreset {
    juce::String file;    // relative to presets/, e.g. "factory/polyphonic/pads/velvet-hour.json"
    juce::String name;    // the preset's own name ("Velvet Hour"): what state and the editor use
    juce::String group;   // "Init", "Polyphonic" or "Monophonic"
    juce::String category;  // "Pads", ""  for Init
    juce::String programName;  // the host's program menu text: "Poly", a middle dot, the name (or "Mono"); "Init" for Init
    ParamValues values{};
};

// The programs: presets/index.json in order: Init, then Polyphonic, then Monophonic (the index sorts them). Entries that cannot be read are skipped.
std::vector<FactoryPreset> loadFactoryPresets(const WebBundle& bundle);

}  // namespace tdplugin
