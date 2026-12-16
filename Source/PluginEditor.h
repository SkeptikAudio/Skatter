// Skatter - phase disperser by Skeptik Audio
// Copyright (C) 2026 Skeptik Audio
// SPDX-License-Identifier: AGPL-3.0-only
// Free and open source: see LICENSE for the full terms (no warranty).

#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_extra/juce_gui_extra.h>
#include "PluginProcessor.h"

// Same WebView2-hosting strategy as Refrakt (see that project's PluginEditor.h
// for the full rationale): the mockup's hand-rolled canvas knobs aren't
// standard HTML form controls, so this uses a small custom native-function
// bridge rather than WebSliderRelay/WebToggleButtonRelay — JS pushes changes
// out via a registered native function, and a polling Timer here detects
// APVTS changes (host automation, preset loads) and pushes them back into JS.
struct SinglePageBrowser : juce::WebBrowserComponent
{
    using WebBrowserComponent::WebBrowserComponent;

    bool pageAboutToLoad (const juce::String& newURL) override;
    void pageFinishedLoading (const juce::String& url) override;

    std::function<void()> onPageFinishedLoading;
};

class SkatterEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit SkatterEditor (SkatterProcessor&);
    ~SkatterEditor() override;

    void resized() override;

    // Test hooks (Tests/EditorSmokeTest.cpp): did the WebView2 runtime start, is
    // the GUI coming from the copy embedded in the plugin (always true in
    // release builds), and has the loaded page run its JS and reported its size.
    bool isWebViewAvailable() const noexcept  { return webView2RuntimeAvailable; }
    bool usesEmbeddedUi() const noexcept      { return ! uiFile.existsAsFile(); }
    bool hasReceivedSizeReport() const noexcept { return receivedSizeReport; }

    /** Runs JS in the live page and hands back the result as a string (test use only). */
    void evaluateScriptForTest (const juce::String& script, std::function<void (juce::String)> onResult)
    {
        webView.evaluateJavascript (script, [onResult] (juce::WebBrowserComponent::EvaluationResult r)
        {
            if (auto* v = r.getResult()) onResult (v->toString());
            else                          onResult ("ERROR");
        });
    }

private:
    void timerCallback() override;

    void handleSetParam (const juce::Array<juce::var>& args, juce::WebBrowserComponent::NativeFunctionCompletion complete);
    void handleReportContentSize (const juce::Array<juce::var>& args, juce::WebBrowserComponent::NativeFunctionCompletion complete);
    void handleSetScale (const juce::Array<juce::var>& args, juce::WebBrowserComponent::NativeFunctionCompletion complete);

    // Resizes the real window to (natural size baseWidth/baseHeight) x currentScalePct.
    void applyScaledWindowSize();

    std::optional<juce::WebBrowserComponent::Resource> getResource (const juce::String& url);

    SkatterProcessor& audioProcessor;
    juce::File uiFile; // resolved Source/ui/public/index.html on disk — loaded via file:// so edits show up on refresh(), no build step

    SinglePageBrowser webView;

    // See Refrakt's PluginEditor.h for why this defaults true and why the
    // check only runs on Windows.
    std::unique_ptr<juce::HyperlinkButton> missingRuntimeLink;
    juce::Label missingRuntimeLabel;
    bool webView2RuntimeAvailable = true;
    bool receivedSizeReport = false;

    std::unordered_map<juce::String, float> lastKnownParamValues;

    // Detects the plugin window moving to a differently-scaled monitor while
    // already open (e.g. dragged from a 100% display to a 150% one) so the
    // size correction in handleReportContentSize can be re-run for the new
    // DPI — see that function's comment. Checked once per timer tick rather
    // than via a peer-DPI-changed callback since the 30Hz timer already runs
    // for parameter sync.
    double lastKnownPeerScale = 0.0;

    // Sample rate last sent to the page (its display curve uses the exact
    // digital group-delay formula, which depends on it). 0 = not sent yet.
    double lastSentSampleRate = 0.0;

    // Display analysis (spectrum bars + glow hits), computed here on the
    // timer -- only while the window is open -- from the processor's
    // analysisTap. See sendAnalysis().
    void sendAnalysis();
    skeptik::dsp::analysis::SpectrumBars spectrumBars;
    std::vector<float> analysisSamples = std::vector<float> ((size_t) skeptik::dsp::analysis::SpectrumBars::kSize);
    double spectrumRate = 0.0;
    skeptik::dsp::analysis::InputActivity inputActivity;   // empties the bars when the host stops processing

    // .plugin is a fixed 620px-wide layout (Konvex's width, see the page's
    // CSS); 397px is its natural height, measured via a headless render of
    // this exact file (getBoundingClientRect on #plugin), not guessed.
    // Height isn't fixed by CSS -- it flows from content -- so baseHeight is
    // only a starting estimate, corrected by handleReportContentSize once
    // the real layout settles.
    int baseWidth = 620, baseHeight = 397;
    int targetWidth = baseWidth, targetHeight = baseHeight;

    // GUI scale chosen in the Settings menu (75-150%). baseWidth/baseHeight always stay the NATURAL
    // (100%) window size; the actual window is base x this. Remembered per user
    // (GuiScaleSetting.h): loaded in the constructor, saved by handleSetScale.
    double currentScalePct = 100.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SkatterEditor)
};
