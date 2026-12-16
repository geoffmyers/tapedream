#include "ParamLayout.h"

#include <algorithm>
#include <cmath>

namespace tdplugin {

namespace {

const char* groupTitle(const char* groupId) {
    for (const td::GroupInfo& g : td::kGroupInfo)
        if (juce::String(g.id) == groupId) return g.title;
    return "";
}

bool isPercent(const td::ParamInfo& p) { return p.unit != nullptr && juce::String(p.unit) == "%"; }

juce::String unitLabel(const td::ParamInfo& p) { return p.unit != nullptr ? juce::String(p.unit) : juce::String(); }

int decimalsFor(const td::ParamInfo& p) {
    const float span = std::fabs(p.max - p.min) * (isPercent(p) ? 100.0f : 1.0f);
    return span >= 1000.0f ? 0 : span >= 100.0f ? 1 : span >= 10.0f ? 2 : 3;
}

juce::String choiceLabel(const char* value) { return juce::String(value).replaceCharacter('_', ' '); }

// The attributes every parameter type shares: unit label and "hidden when deprecated".
template <typename Attributes>
Attributes common(const td::ParamInfo& p, Attributes a) {
    return a.withLabel(isPercent(p) ? juce::String("%") : unitLabel(p)).withAutomatable(!p.deprecated);
}

std::unique_ptr<juce::RangedAudioParameter> makeParameter(int index) {
    const auto id = static_cast<td::ParamId>(index);
    const td::ParamInfo& p = td::kParamInfo[index];  // static storage: safe to capture by reference
    const juce::ParameterID pid{p.id, 1};
    const juce::String name = parameterDisplayName(p);

    switch (p.type) {
        case td::ParamType::Float: {
            juce::NormalisableRange<float> range(
                p.min, p.max,
                [id](float, float, float norm) { return td::fromNormalised(id, norm); },
                [id](float, float, float plain) { return td::toNormalised(id, plain); });
            const float scale = isPercent(p) ? 100.0f : 1.0f;
            const int decimals = decimalsFor(p);
            auto toText = [scale, decimals](float plain, int) { return juce::String(plain * scale, decimals); };
            auto fromText = [id, scale](const juce::String& text) { return td::clampPlain(id, text.getFloatValue() / scale); };
            return std::make_unique<juce::AudioParameterFloat>(
                pid, name, range, p.def,
                common(p, juce::AudioParameterFloatAttributes()).withStringFromValueFunction(toText).withValueFromStringFunction(fromText));
        }
        case td::ParamType::Int:
            return std::make_unique<juce::AudioParameterInt>(
                pid, name, static_cast<int>(p.min), static_cast<int>(p.max), static_cast<int>(p.def),
                common(p, juce::AudioParameterIntAttributes()));
        case td::ParamType::Enum: {
            juce::StringArray labels;
            for (int k = 0; k < p.numValues; ++k) labels.add(choiceLabel(p.values[k]));
            return std::make_unique<juce::AudioParameterChoice>(pid, name, labels, static_cast<int>(p.def),
                                                                common(p, juce::AudioParameterChoiceAttributes()));
        }
        case td::ParamType::Bool:
            return std::make_unique<juce::AudioParameterBool>(pid, name, p.def >= 0.5f, common(p, juce::AudioParameterBoolAttributes()));
    }
    return nullptr;
}

}  // namespace

juce::String parameterDisplayName(const td::ParamInfo& p) {
    const juce::String g = p.group;
    return g == "macro" ? juce::String(p.name) : juce::String(groupTitle(p.group)) + " " + p.name;
}

juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout() {
    juce::AudioProcessorValueTreeState::ParameterLayout layout;
    for (int i = 0; i < td::kNumParams; ++i) layout.add(makeParameter(i));
    return layout;
}

}  // namespace tdplugin
