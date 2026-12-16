// Console runner for the juce_core-only tests (PresetIO). Exit status 0 = all passed.
#include <juce_core/juce_core.h>

int main() {
    juce::UnitTestRunner runner;
    runner.setAssertOnFailure(false);
    runner.runTestsInCategory("tapedream");
    int failures = 0;
    for (int i = 0; i < runner.getNumResults(); ++i) failures += runner.getResult(i)->failures;
    return failures == 0 ? 0 : 1;
}
