// Tolerant preset loader: plain values by id; unknown ids ignored, missing ids default, values clamped.
#pragma once
#include <array>
#include <string>
#include <vector>

#include "generated/params.h"

namespace td {

struct PresetLoadResult {
    std::array<float, kNumParams> values{};  // always fully populated (defaults where absent)
    std::vector<std::string> ignored;        // keys that were dropped (unknown id or unusable value)
    std::vector<std::string> warnings;       // e.g. unknown version
    std::string error;                       // non-empty: unreadable/malformed file, values are defaults
    std::string name;
};

// Never throws.
PresetLoadResult loadPreset(const std::string& path);
PresetLoadResult parsePreset(const std::string& jsonText);

}  // namespace td
