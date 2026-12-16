// The host parameters: one per engine parameter, in kParamInfo order, with the generated ids. Float parameters carry the
// engine's PLAIN value; their normalised (automation) value goes through td::toNormalised / td::fromNormalised, the same
// curve maths as the web app, so a DAW lane, the WebView slider and a preset file all mean the same number. Enum, Int and
// Bool parameters are discrete steps (AudioParameterChoice, AudioParameterInt, AudioParameterBool).
#pragma once
#include <juce_audio_processors/juce_audio_processors.h>

#include "generated/params.h"

namespace tdplugin {

// Parameter id = the generated id, version hint 1. Deprecated parameters are hidden from automation.
juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

// "Oscillator 1 Octave": the group's title and the parameter's name (display names are unique across the plugin);
// the Macros group carries no prefix ("Age").
juce::String parameterDisplayName(const td::ParamInfo& p);

}  // namespace tdplugin
