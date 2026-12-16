// Console runner for the plugin tests (PresetIO, ParamLayout, Processor state and programs, real-time safety).
// Exit status 0 = all passed.
#include <juce_audio_processors/juce_audio_processors.h>

int main() {
    juce::ScopedJuceInitialiser_GUI juceInit;
    juce::UnitTestRunner runner;
    runner.setAssertOnFailure(false);
    runner.runTestsInCategory("tapedream");
    int failures = 0;
    for (int i = 0; i < runner.getNumResults(); ++i) failures += runner.getResult(i)->failures;
    return failures == 0 ? 0 : 1;
}
