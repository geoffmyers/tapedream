#include "preset.h"

#include <fstream>
#include <sstream>

#include <nlohmann/json.hpp>

namespace td {

namespace {
void fillDefaults(PresetLoadResult& r) {
    for (int i = 0; i < kNumParams; ++i) r.values[static_cast<size_t>(i)] = kParamInfo[i].def;
}
}  // namespace

PresetLoadResult parsePreset(const std::string& jsonText) {
    PresetLoadResult r;
    fillDefaults(r);
    try {
        const nlohmann::json j = nlohmann::json::parse(jsonText);
        if (!j.is_object()) {
            r.error = "preset: top level is not an object";
            return r;
        }
        if (j.value("format", std::string()) != "tapedream-preset") r.warnings.push_back("format is not \"tapedream-preset\"");
        if (!j.contains("version") || !j["version"].is_number_integer() || j["version"].get<long long>() != 1)
            r.warnings.push_back("unknown preset version (loaded best-effort)");
        if (j.contains("name") && j["name"].is_string()) r.name = j["name"].get<std::string>();
        if (j.contains("params") && j["params"].is_object()) {
            for (const auto& [key, v] : j["params"].items()) {
                const int idx = findParam(key);
                if (idx < 0) { r.ignored.push_back(key); continue; }
                double d;
                if (v.is_number()) d = v.get<double>();
                else if (v.is_boolean()) d = v.get<bool>() ? 1.0 : 0.0;
                else { r.ignored.push_back(key); continue; }
                r.values[static_cast<size_t>(idx)] = clampPlain(static_cast<ParamId>(idx), static_cast<float>(d));
            }
        } else {
            r.warnings.push_back("no \"params\" object: all defaults");
        }
    } catch (const std::exception& e) {
        PresetLoadResult bad;
        fillDefaults(bad);
        bad.error = std::string("preset: ") + e.what();
        return bad;
    }
    return r;
}

PresetLoadResult loadPreset(const std::string& path) {
    std::ifstream f(path);
    if (!f) {
        PresetLoadResult r;
        fillDefaults(r);
        r.error = "preset: cannot open " + path;
        return r;
    }
    std::stringstream ss;
    ss << f.rdbuf();
    return parsePreset(ss.str());
}

}  // namespace td
