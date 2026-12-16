#include "PresetIO.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace tdplugin {

ParamValues defaultValues() {
    ParamValues v{};
    for (int i = 0; i < td::kNumParams; ++i) v[static_cast<size_t>(i)] = td::kParamInfo[i].def;
    return v;
}

namespace {

bool isNumber(const juce::var& v) { return v.isInt() || v.isInt64() || v.isDouble(); }

// The plain value of a preset entry, or false when it is unusable (the key is then reported as ignored).
bool presetValueToNumber(const td::ParamInfo& p, const juce::var& v, double& out) {
    if (isNumber(v)) { out = static_cast<double>(v); return true; }
    if (v.isBool()) { out = static_cast<bool>(v) ? 1.0 : 0.0; return true; }
    if (v.isString() && p.type == td::ParamType::Enum) {   // an enum's value label, as the JS and native loaders accept
        const juce::String label = v.toString();
        for (int k = 0; k < p.numValues; ++k)
            if (label == juce::String(p.values[k])) { out = k; return true; }
    }
    return false;
}

juce::String quoted(const juce::String& s) { return juce::JSON::toString(juce::var(s), true); }

// The shortest text (7 to 9 significant digits) that reads back as exactly the same float.
juce::String number(float v, float fallback) {
    const float f = std::isfinite(v) ? v : fallback;
    char buf[40];
    for (int digits = 7; digits <= 9; ++digits) {
        std::snprintf(buf, sizeof buf, "%.*g", digits, static_cast<double>(f));
        if (static_cast<float>(std::strtod(buf, nullptr)) == f) break;
    }
    return buf;
}

}  // namespace

PresetLoad fromJson(const juce::String& text) {
    PresetLoad r;
    r.values = defaultValues();
    juce::var j;
    const juce::Result parsed = juce::JSON::parse(text, j);
    if (parsed.failed()) {
        r.error = "preset: " + parsed.getErrorMessage();
        return r;
    }
    const auto* root = j.getDynamicObject();
    if (root == nullptr) {
        r.error = "preset: top level is not an object";
        return r;
    }
    if (!(j["format"].isString() && j["format"].toString() == "tapedream-preset")) r.warnings.add("format is not \"tapedream-preset\"");
    const juce::var version = j["version"];
    if (!((version.isInt() || version.isInt64()) && static_cast<juce::int64>(version) == 1))
        r.warnings.add("unknown preset version (loaded best-effort)");
    if (j["name"].isString()) r.name = j["name"].toString();

    const auto* params = j["params"].getDynamicObject();
    if (params == nullptr) {
        r.warnings.add("no \"params\" object: all defaults");
        return r;
    }
    const auto& props = params->getProperties();
    for (int n = 0; n < props.size(); ++n) {
        const juce::String key = props.getName(n).toString();
        const int idx = td::findParam(key.toStdString());
        if (idx < 0) { r.ignored.add(key); continue; }
        const td::ParamInfo& p = td::kParamInfo[idx];
        if (p.momentary) continue;   // momentary buttons never load held
        double d = 0.0;
        if (!presetValueToNumber(p, props.getValueAt(n), d)) { r.ignored.add(key); continue; }
        r.values[static_cast<size_t>(idx)] = td::clampPlain(static_cast<td::ParamId>(idx), static_cast<float>(d));
    }
    return r;
}

juce::String toJson(const ParamValues& values, const juce::String& name, const juce::String& author, const juce::StringArray& tags) {
    juce::String out;
    out << "{\n  \"format\": \"tapedream-preset\",\n  \"version\": 1,\n  \"name\": " << quoted(name)
        << ",\n  \"author\": " << quoted(author) << ",\n  \"tags\": [";
    for (int i = 0; i < tags.size(); ++i) out << (i ? ", " : "") << quoted(tags[i]);
    out << "],\n  \"params\": {";
    bool first = true;
    for (int i = 0; i < td::kNumParams; ++i) {
        const td::ParamInfo& p = td::kParamInfo[i];
        if (p.momentary) continue;   // never saved: a held button must not travel in a preset
        const float v = td::clampPlain(static_cast<td::ParamId>(i), values[static_cast<size_t>(i)]);
        out << (first ? "\n    " : ",\n    ") << quoted(p.id) << ": " << number(v, p.def);
        first = false;
    }
    out << "\n  }\n}\n";
    return out;
}

}  // namespace tdplugin
