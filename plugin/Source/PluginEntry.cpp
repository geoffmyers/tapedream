// The factory every plugin wrapper (AU, Standalone) calls.
#include "Processor.h"

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new TapedreamProcessor(); }
