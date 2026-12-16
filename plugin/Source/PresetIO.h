// Preset JSON for the plugin: the tolerant loader and the writer, the C++ twin of web/src/presets.js and
// native/render/preset.cpp (td::parsePreset). Same rules in all three: unknown ids are ignored, missing ids take
// their default, values are clamped (enum/int rounded), enum labels are accepted, and the momentary buttons
// (Tape Stop, Freeze) are never loaded held and never written. Needs juce_core only, so it is unit-tested on any host.
#pragma once
#include <array>

#include <juce_core/juce_core.h>

#include "generated/params.h"

namespace tdplugin {

using ParamValues = std::array<float, td::kNumParams>;  // plain values, indexed by parameter index

ParamValues defaultValues();

struct PresetLoad {
    ParamValues values{};         // always fully populated (defaults where absent)
    juce::StringArray ignored;    // keys that were dropped (unknown id or unusable value)
    juce::StringArray warnings;   // e.g. unknown version
    juce::String error;           // non-empty: unreadable or malformed text, values are the defaults
    juce::String name;
};

// Never throws.
PresetLoad fromJson(const juce::String& text);

// The text of a preset file (the format of presets/*.json). Floats are written with the fewest significant digits (7 to 9) that read back as the same float.
juce::String toJson(const ParamValues& values, const juce::String& name, const juce::String& author = {},
                    const juce::StringArray& tags = {});

}  // namespace tdplugin
