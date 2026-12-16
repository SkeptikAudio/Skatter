// Skatter - phase disperser by Skeptik Audio
// Copyright (C) 2026 Skeptik Audio
// SPDX-License-Identifier: AGPL-3.0-only
// Free and open source: see LICENSE for the full terms (no warranty).

#include "PluginEditor.h"
#include "BinaryData.h"
#include "GuiScaleSetting.h"

namespace
{
    // DEBUG BUILDS ONLY: dev-time path to the real mockup HTML, loaded via
    // file:// so editing the file and reopening the plugin window shows changes
    // immediately, no C++ recompile needed. RELEASE builds (what customers get,
    // and what gets installed for testing) never touch the disk: the GUI is
    // always the copy embedded in the binary via BinaryData (see CMakeLists.txt).
    // Previously this path was used in every build, so on the dev machine the
    // embedded copy customers actually run was never exercised by any test.
   #if JUCE_DEBUG
    const juce::File kUiFile { SKEPTIK_UI_DEV_FILE }; // set by CMakeLists.txt
   #else
    const juce::File kUiFile; // empty: existsAsFile() is false, the embedded UI is used
   #endif

    // The plugin version shown in the About panel comes from the one place it is
    // defined (project(Skatter VERSION ...) in CMakeLists.txt) via the
    // %%SKATTER_VERSION%% token in index.html, replaced when the page is served.
   #ifndef JucePlugin_VersionString
    #define JucePlugin_VersionString "dev"
   #endif

    // WebView2 needs a writable folder for its own profile data. Left
    // unspecified, it defaults to a location relative to the HOST executable
    // (e.g. the DAW's own install directory) — not writable by a standard
    // user, which makes environment creation fail.
    juce::File getWebView2UserDataFolder()
    {
        return juce::File::getSpecialLocation (juce::File::SpecialLocationType::userApplicationDataDirectory)
            .getChildFile ("SkeptikAudio").getChildFile ("Skatter").getChildFile ("WebView2");
    }

    // Every APVTS param the web UI can read/write, and how the "setState"
    // native function's values map onto them. One list drives both the
    // outgoing (APVTS -> JS) and incoming (JS -> APVTS) directions so they
    // can't drift out of sync with each other.
    constexpr const char* kSyncedParamIDs[] =
    {
        "amount", "stretch", "tilt", "pinch", "freq", "bypass"
    };
}

bool SinglePageBrowser::pageAboutToLoad (const juce::String& newURL)
{
   #if JUCE_DEBUG
    return newURL == kUiFile.getFullPathName().replace ("\\", "/")
        || newURL.startsWith ("file:")
        || newURL.startsWith (getResourceProviderRoot());
   #else
    // Release: the page may only ever navigate within the embedded UI.
    return newURL.startsWith (getResourceProviderRoot());
   #endif
}

void SinglePageBrowser::pageFinishedLoading (const juce::String& url)
{
    juce::ignoreUnused (url);
    if (onPageFinishedLoading) onPageFinishedLoading();
}

SkatterEditor::SkatterEditor (SkatterProcessor& p)
    : AudioProcessorEditor (&p), audioProcessor (p), uiFile (kUiFile),
      webView (juce::WebBrowserComponent::Options{}
                   .withBackend (juce::WebBrowserComponent::Options::Backend::webview2)
                   .withWinWebView2Options (juce::WebBrowserComponent::Options::WinWebView2{}
                                                 .withUserDataFolder (getWebView2UserDataFolder()))
                   .withNativeIntegrationEnabled()
                   .withNativeFunction ("setState", [this] (const juce::Array<juce::var>& args, juce::WebBrowserComponent::NativeFunctionCompletion complete)
                       { handleSetParam (args, std::move (complete)); })
                   .withNativeFunction ("reportContentSize", [this] (const juce::Array<juce::var>& args, juce::WebBrowserComponent::NativeFunctionCompletion complete)
                       { handleReportContentSize (args, std::move (complete)); })
                   .withNativeFunction ("setScale", [this] (const juce::Array<juce::var>& args, juce::WebBrowserComponent::NativeFunctionCompletion complete)
                       { handleSetScale (args, std::move (complete)); })
                   // The remembered GUI size, available before the page's own scripts
                   // run, so it opens at that size without a visible jump.
                   .withInitialisationData ("guiScalePct", skeptik::guiscale::load ("Skatter"))
                   .withResourceProvider ([this] (const auto& url) { return getResource (url); }))
{
   #if JUCE_WINDOWS
    webView2RuntimeAvailable = juce::WebBrowserComponent::areOptionsSupported (
        juce::WebBrowserComponent::Options{}
            .withBackend (juce::WebBrowserComponent::Options::Backend::webview2)
            .withWinWebView2Options (juce::WebBrowserComponent::Options::WinWebView2{}
                                          .withUserDataFolder (getWebView2UserDataFolder())));
   #endif

    if (! webView2RuntimeAvailable)
    {
        // Don't try to load the UI into a browser backend that isn't there —
        // show a plain, actionable message instead of a silently blank
        // plugin window.
        missingRuntimeLabel.setText (
            "Skatter needs the Microsoft Edge WebView2 Runtime, which isn't "
            "installed on this system.\n\nInstall it (free, from Microsoft), "
            "then reopen this plugin:",
            juce::dontSendNotification);
        missingRuntimeLabel.setJustificationType (juce::Justification::centred);
        missingRuntimeLabel.setColour (juce::Label::textColourId, juce::Colours::white);
        addAndMakeVisible (missingRuntimeLabel);

        missingRuntimeLink = std::make_unique<juce::HyperlinkButton> (
            "Download WebView2 Runtime",
            juce::URL ("https://go.microsoft.com/fwlink/p/?LinkId=2124703"));
        addAndMakeVisible (*missingRuntimeLink);

        setSize (baseWidth, baseHeight);
        setResizable (false, false);
        return;
    }

    addAndMakeVisible (webView);

    webView.onPageFinishedLoading = [this]
    {
        // Forces the next timer tick to treat every synced param as
        // "changed", which pushes a full initial state to the page —
        // handles first load and any manual refresh() during development
        // identically, with no separate "send everything" code path.
        lastKnownParamValues.clear();
        lastSentSampleRate = 0.0;
    };

    webView.goToURL (uiFile.existsAsFile()
        ? "file:///" + uiFile.getFullPathName().replace ("\\", "/")
        : juce::WebBrowserComponent::getResourceProviderRoot());

    // Resizing only ever happens by correcting to the measured content size
    // (see handleReportContentSize) — the page's .plugin is a fixed
    // 620px-wide layout with no responsive breakpoints, so an arbitrary
    // drag-to-resize gesture would just clip content. Locking min==max via
    // setResizeLimits goes through the actual VST3 size-constraint protocol,
    // so even a host offering its own resize gesture snaps right back.
    currentScalePct = skeptik::guiscale::load ("Skatter");
    setResizable (true, false);
    applyScaledWindowSize();

    startTimerHz (30);
}

SkatterEditor::~SkatterEditor() { stopTimer(); }

void SkatterEditor::resized()
{
    if (! webView2RuntimeAvailable)
    {
        auto bounds = getLocalBounds().reduced (20);
        missingRuntimeLabel.setBounds (bounds.removeFromTop (bounds.getHeight() - 30));
        if (missingRuntimeLink != nullptr)
            missingRuntimeLink->setBounds (bounds);
        return;
    }

    // Some hosts resize the plugin's native window directly at the OS level
    // without going through VST3's checkSizeConstraint (see Refrakt's
    // PluginEditor.cpp for a concrete example) — self-correct back to the
    // current legit target whenever bounds drift from it.
    if (getWidth() != targetWidth || getHeight() != targetHeight)
    {
        setSize (targetWidth, targetHeight);
        return;
    }

    webView.setBounds (getLocalBounds());
}

// Polls APVTS for changes not caused by the web UI's own last "setState"
// call — host automation, undo/redo, a DAW project reloading saved state —
// and pushes them into JS. Diff-based rather than per-parameter-listener
// callbacks: APVTS listener callbacks can fire from the audio thread when a
// change originates from host automation, and touching the WebView from
// there would be unsafe; polling on this Timer keeps everything on the
// message thread with no extra locking.
void SkatterEditor::timerCallback()
{
    if (getWidth() != targetWidth || getHeight() != targetHeight)
        setSize (targetWidth, targetHeight);

    // The plugin window moved to a monitor with a different DPI/scale since
    // the last size correction (e.g. dragged there, or the host reopened it
    // on whichever monitor it now lives on) — re-measure so the correction
    // in handleReportContentSize is re-derived for the new monitor instead
    // of staying stuck at whatever the old one needed.
    if (auto* peer = getPeer())
    {
        const double currentScale = peer->getPlatformScaleFactor();
        if (currentScale > 0.01 && ! juce::approximatelyEqual (currentScale, lastKnownPeerScale))
        {
            lastKnownPeerScale = currentScale;
            webView.emitEventIfBrowserIsVisible ("remeasure", juce::var());
        }
    }

    // Ref-counted holder: an object built on a tick where nothing changed is
    // freed again instead of leaking (a raw `new` only gets an owner once it
    // is wrapped in the var below).
    juce::DynamicObject::Ptr obj (new juce::DynamicObject());
    bool anyChanged = false;

    for (auto* id : kSyncedParamIDs)
    {
        const float current = *audioProcessor.apvts.getRawParameterValue (id);
        auto it = lastKnownParamValues.find (id);
        if (it == lastKnownParamValues.end() || ! juce::approximatelyEqual (it->second, current))
        {
            lastKnownParamValues[id] = current;
            obj->setProperty (id, current);
            anyChanged = true;
        }
    }

    // Not a parameter: the host sample rate, for the display curve's exact
    // digital group-delay formula. Sent with the first state and on change.
    const double sr = audioProcessor.getSampleRate();
    if (sr > 0.0 && ! juce::approximatelyEqual (sr, lastSentSampleRate))
    {
        lastSentSampleRate = sr;
        obj->setProperty ("sampleRate", sr);
        anyChanged = true;
    }

    if (anyChanged)
        webView.emitEventIfBrowserIsVisible ("stateChanged", juce::var (obj.get()));

    sendAnalysis();
}

// The display's real input spectrum + glow hits.
// Sends { bars:[72 amplitudes], hits:[{agoMs, strength}], level } -- each hit
// as "how long ago", measured on the audio's own sample clock, so the page can
// place it exactly despite this timer only running at 30 Hz.
void SkatterEditor::sendAnalysis()
{
    auto& tap = audioProcessor.analysisTap;
    const double fs = tap.sampleRate();
    if (fs <= 0.0) return;   // processor not prepared yet
    if (! juce::approximatelyEqual (fs, spectrumRate))
    {
        spectrumBars.prepare (fs);
        spectrumRate = fs;
    }

    using skeptik::dsp::analysis::SpectrumBars;
    const uint64_t now = tap.snapshot (analysisSamples.data(), SpectrumBars::kSize);
    float bars[SpectrumBars::kBars] {};
    // Host stopped sending audio (playback stopped): the ring buffer still
    // holds the last audio, so send empty bars instead of freezing on it.
    const bool live = inputActivity.isLive (tap.sampleCount(), juce::Time::getMillisecondCounterHiRes());
    if (live)
        spectrumBars.compute (analysisSamples.data(), bars);

    juce::Array<juce::var> barArr;
    barArr.ensureStorageAllocated (SpectrumBars::kBars);
    for (float b : bars) barArr.add (b);

    juce::Array<juce::var> hitArr;
    skeptik::dsp::analysis::Hit h;
    while (tap.popHit (h))
    {
        juce::DynamicObject::Ptr o (new juce::DynamicObject());
        o->setProperty ("agoMs", (double) ((int64_t) now - h.samplePos) / fs * 1000.0);
        o->setProperty ("strength", h.strength);
        hitArr.add (juce::var (o.get()));
    }

    juce::DynamicObject::Ptr msg (new juce::DynamicObject());
    msg->setProperty ("bars", barArr);
    msg->setProperty ("hits", hitArr);
    msg->setProperty ("level", live ? tap.level() : 0.0f);
    webView.emitEventIfBrowserIsVisible ("analysis", juce::var (msg.get()));
}

void SkatterEditor::handleSetParam (const juce::Array<juce::var>& args, juce::WebBrowserComponent::NativeFunctionCompletion complete)
{
    if (args.isEmpty() || ! args[0].isObject()) { complete ({}); return; }

    if (auto* obj = args[0].getDynamicObject())
    {
        for (auto& prop : obj->getProperties())
        {
            const auto paramID = prop.name.toString();
            if (auto* param = audioProcessor.apvts.getParameter (paramID))
            {
                const float natural = (float) prop.value;
                param->setValueNotifyingHost (param->convertTo0to1 (natural));
                lastKnownParamValues[paramID] = natural; // avoid immediately echoing this back to JS next tick
            }
        }
    }
    complete ({});
}

// JS reports two things: .plugin's own fixed-width CSS size (pluginW/H —
// doesn't change with viewport size, see the mockup's CSS), and the WebView's
// actual live CSS viewport size (viewportW/H, i.e. window.innerWidth/Height)
// for whatever logical size this editor last asked the Component to be
// (getWidth()/getHeight() at the moment this fires).
//
// An earlier version instead divided by a hardcoded "scale/1.5" guess —
// reverse-engineered from ONE monitor where WebView2 happened to render
// pages at ~1.1667x whatever logical size JUCE requested, present from the
// very first frame. That ratio was never a general fact about WebView2 or
// DPI scaling, just this one machine's leftover error at one specific
// display scale (175%) — confirmed broken exactly as expected the moment a
// second monitor with a different scale was used: the fixed formula no
// longer matched, so the window ended up too big for its content (or too
// small), instead of self-correcting.
//
// Fixed by measuring the real mismatch instead of guessing it: viewportW is
// what WebView2 ACTUALLY rendered as its CSS viewport for a requested
// logical width of getWidth() — their ratio IS this monitor's true
// JUCE/WebView2 DPI mismatch, whatever it is, on whatever display this
// happens to be. Dividing the content's real size by that live ratio gives
// the logical size that will make WebView2's viewport end up exactly
// matching the content, on any monitor, without needing to know why the
// mismatch happens at all.
void SkatterEditor::handleReportContentSize (const juce::Array<juce::var>& args, juce::WebBrowserComponent::NativeFunctionCompletion complete)
{
    if (args.size() >= 4)
    {
        receivedSizeReport = true;
        const double pluginW = (double) (int) args[0];
        const double pluginH = (double) (int) args[1];
        const double viewportW = (double) (int) args[2];
        const double viewportH = (double) (int) args[3];

        const double requestedW = (double) getWidth();
        const double requestedH = (double) getHeight();

        const double ratioW = (viewportW > 0.5 && requestedW > 0.5) ? viewportW / requestedW : 1.0;
        const double ratioH = (viewportH > 0.5 && requestedH > 0.5) ? viewportH / requestedH : 1.0;

        // Round UP (with a hair of epsilon so exact values don't gain a pixel):
        // rounding down can leave the window a fraction of a pixel shorter than
        // the content, which makes the WebView show a scrollbar.
        const int w = (int) std::ceil (pluginW / ratioW - 1.0e-6);
        const int h = (int) std::ceil (pluginH / ratioH - 1.0e-6);
        if (w > 0 && h > 0 && (w != baseWidth || h != baseHeight))
        {
            baseWidth = w; baseHeight = h;
            applyScaledWindowSize(); // keeps the user's chosen GUI scale if a re-measure ever happens
        }
    }
    complete ({});
}

void SkatterEditor::applyScaledWindowSize()
{
    // Round UP (epsilon so exact values don't gain a pixel), same reasoning as handleReportContentSize.
    const int w = (int) std::ceil ((double) baseWidth  * currentScalePct / 100.0 - 1.0e-6);
    const int h = (int) std::ceil ((double) baseHeight * currentScalePct / 100.0 - 1.0e-6);
    targetWidth = w; targetHeight = h;
    // Limits move together with the size (min == max) so the host can't drag it to another size, and a
    // stale limit at the old scale can't clamp this setSize() straight back.
    setResizeLimits (w, h, w, h);
    setSize (w, h);
}

// GUI scale from the Settings menu (75-150%). The page asks; the window resizes; the page then scales
// itself to fill the new window (fitToViewport in index.html).
void SkatterEditor::handleSetScale (const juce::Array<juce::var>& args, juce::WebBrowserComponent::NativeFunctionCompletion complete)
{
    if (! args.isEmpty())
    {
        currentScalePct = juce::jlimit (skeptik::guiscale::kMinPct, skeptik::guiscale::kMaxPct, (double) args[0]);
        applyScaledWindowSize();
        skeptik::guiscale::save ("Skatter", currentScalePct);
    }
    complete ({});
}

std::optional<juce::WebBrowserComponent::Resource> SkatterEditor::getResource (const juce::String& url)
{
    juce::ignoreUnused (url); // single asset (index.html) — no per-URL branching needed, unlike Refrakt's separate logo SVG

    // This is what every machine other than the dev one actually uses (the
    // dev-time source path in uiFile only ever exists
    // here) — the UI is embedded in the binary via BinaryData (see
    // CMakeLists.txt) rather than read from disk, so a packaged build works
    // on a tester's machine with no extra files alongside it.
    // Serve index.html with the plugin version substituted for its token.
    const auto html = juce::String::fromUTF8 (BinaryData::index_html, BinaryData::index_htmlSize)
                          .replace ("%%SKATTER_VERSION%%", JucePlugin_VersionString);
    const auto utf8 = html.toUTF8();
    const auto* data = reinterpret_cast<const std::byte*> (utf8.getAddress());
    std::vector<std::byte> bytes (data, data + utf8.sizeInBytes() - 1); // - 1: drop the trailing NUL
    return std::make_optional (juce::WebBrowserComponent::Resource { std::move (bytes), juce::String ("text/html") });
}
