#pragma once
#include <array>
#include <memory>
#include <vector>

#include <juce_gui_extra/juce_gui_extra.h>

#include "Processor.h"

// The editor is the browser app's web UI in a WebView (juce::WebBrowserComponent), served from the embedded bundle.
// One WebSliderRelay per engine parameter, attached to the host parameter, so the page's controls, the DAW's automation
// and the programs all move the same values; notes, presets and meters go through native functions.
// Switching to a native (non-WebView) editor later only means replacing this class: the Processor does not know it.
class TapedreamEditor : public juce::AudioProcessorEditor {
public:
    explicit TapedreamEditor(TapedreamProcessor&);
    ~TapedreamEditor() override;
    void resized() override;
    // Only http and https links leave the plugin (a file:, custom-scheme or javascript: link is dropped).
    static bool isExternalWebUrl(const juce::String& url);

private:
    // Keeps the page inside the plugin: links open in the system browser.
    class Browser : public juce::WebBrowserComponent {
    public:
        using juce::WebBrowserComponent::WebBrowserComponent;
        bool pageAboutToLoad(const juce::String& newURL) override;
        void newWindowAttemptingToLoad(const juce::String& newURL) override;
    };

    static std::vector<std::unique_ptr<juce::WebSliderRelay>> makeRelays();
    juce::WebBrowserComponent::Options makeOptions();

    TapedreamProcessor& processor_;
    std::array<bool, 128> uiHeld_{};   // on-screen keys currently down (message thread), released when the editor closes
    std::vector<std::unique_ptr<juce::WebSliderRelay>> relays_;   // built before the browser: its options need them
    Browser web_;
    std::vector<std::unique_ptr<juce::WebSliderParameterAttachment>> attachments_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(TapedreamEditor)
};
