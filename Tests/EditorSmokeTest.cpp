// Skatter - phase disperser by Skeptik Audio
// Copyright (C) 2026 Skeptik Audio
// SPDX-License-Identifier: AGPL-3.0-only
// Free and open source: see LICENSE for the full terms (no warranty).

// End-to-end smoke test of the REAL plugin editor: the real SkatterEditor, the real
// WebView2, the GUI served from the copy embedded in the binary (BinaryData) --
// exactly the path a customer's copy takes. Everything else in Tests/ tests the
// DSP or the page in isolation; this is the only test that proves the shipped
// GUI actually loads inside the plugin, talks to it, and fits the window the
// plugin gives it.
//
// Passes when the page has loaded, run its JavaScript and reported its size to
// the native side (the same call that sizes the host window), and the live page
// then fits its window exactly. In a RELEASE build it also requires that the GUI
// came from the embedded copy, not from disk.
//
// With SKATTER_TEXT_PROBE set (ctest sets it) it also checks, in the real
// window, that the display's text is ClearType-sharp: see runTextProbe().
// SKATTER_STRESS_MS=<ms> runs an optional load test (see below).
//
// Exit codes: 0 pass, 1 fail, 77 skipped (WebView2 runtime not installed).
// Needs an interactive desktop session; do not run while a DAW has Skatter open
// (they would share WebView2's profile folder).
#if JUCE_WINDOWS || defined (_WIN32)
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
#endif
#include "../Source/PluginProcessor.h"
#include "../Source/PluginEditor.h"
#include "../Source/GuiScaleSetting.h"
#include <cstdio>

static void pump (int milliseconds)
{
    const auto start = juce::Time::getMillisecondCounter();
    while (juce::Time::getMillisecondCounter() - start < (juce::uint32) milliseconds)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
}

// ---- optional text-sharpness probe (Windows) ---------------------------------
// Set SKATTER_TEXT_PROBE=<file.png> to run it. Captures the REAL editor window
// from the screen and measures, per piece of text, the coloured sub-pixel
// fringes Windows ClearType leaves on text (mean |R-B| over the text's bright
// pixels; grey anti-aliasing gives ~0). The knob values (.kv) are the
// reference: plain page text, known to get ClearType. Every other probed text
// must reach at least half their fringe, or it is being drawn grey (softer):
// e.g. text drawn inside a <canvas>, or text the browser could not give
// sub-pixel AA because of what sits behind it. Skipped when ClearType is off
// on this machine (the reference itself has no fringe). The PNG is saved for
// looking at.
#if defined (_WIN32)
static int runTextProbe (juce::Component& editor, const juce::String& json, const juce::File& pngOut)
{
    auto* peer = editor.getPeer();
    if (peer == nullptr) { std::printf ("FAIL text probe: no window\n"); return 1; }
    auto hwnd = (HWND) peer->getNativeHandle();
    SetWindowPos (hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    SetForegroundWindow (hwnd);
    pump (800);

    RECT wr {};
    GetWindowRect (hwnd, &wr);
    const int W = wr.right - wr.left, H = wr.bottom - wr.top;
    HDC screen = GetDC (nullptr);
    HDC mem = CreateCompatibleDC (screen);
    HBITMAP bmp = CreateCompatibleBitmap (screen, W, H);
    auto old = SelectObject (mem, bmp);
    BitBlt (mem, 0, 0, W, H, screen, wr.left, wr.top, SRCCOPY);
    SelectObject (mem, old);
    BITMAPINFO bi {};
    bi.bmiHeader.biSize = sizeof (bi.bmiHeader);
    bi.bmiHeader.biWidth = W; bi.bmiHeader.biHeight = -H;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    std::vector<uint32_t> px ((size_t) (W * H));
    GetDIBits (mem, bmp, 0, (UINT) H, px.data(), &bi, DIB_RGB_COLORS);
    DeleteObject (bmp); DeleteDC (mem); ReleaseDC (nullptr, screen);
    SetWindowPos (hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);

    juce::Image img (juce::Image::RGB, W, H, false);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
        {
            const uint32_t c = px[(size_t) (y * W + x)];
            img.setPixelAt (x, y, juce::Colour ((juce::uint8) ((c >> 16) & 255), (juce::uint8) ((c >> 8) & 255), (juce::uint8) (c & 255)));
        }
    if (auto out = pngOut.createOutputStream())
    {
        out->setPosition (0); out->truncate();
        juce::PNGImageFormat().writeImageToStream (img, *out);
    }

    // Page CSS px -> screen px.
    const double scale = peer->getPlatformScaleFactor();
    auto fringe = [&] (const juce::var& r) -> double
    {
        const int x0 = (int) std::floor ((double) r["x"] * scale), y0 = (int) std::floor ((double) r["y"] * scale);
        const int x1 = (int) std::ceil (((double) r["x"] + (double) r["w"]) * scale), y1 = (int) std::ceil (((double) r["y"] + (double) r["h"]) * scale);
        // Fringe RELATIVE to the text's brightness (sum |R-B| / sum of max channel, x100),
        // so dim text (e.g. 35% white labels) is judged as fairly as bright white values.
        // Grey anti-aliasing has R == B and scores ~0 at any brightness.
        double diff = 0, bright = 0; int n = 0;
        for (int y = juce::jmax (0, y0); y < juce::jmin (H, y1); ++y)
            for (int x = juce::jmax (0, x0); x < juce::jmin (W, x1); ++x)
            {
                const auto c = img.getPixelAt (x, y);
                const int mx = juce::jmax (c.getRed(), c.getGreen(), c.getBlue());
                if (mx < 45) continue;   // background
                diff += std::abs ((int) c.getRed() - (int) c.getBlue()); bright += mx; ++n;
            }
        return n > 0 && bright > 0 ? 100.0 * diff / bright : -1.0;
    };

    const auto items = juce::JSON::parse (json);
    if (! items.isArray() || items.size() == 0) { std::printf ("FAIL text probe: page returned no text boxes\n"); return 1; }
    const double ref = fringe (items[0]);
    std::printf ("text probe (%s): %s fringe %.1f (reference)\n", pngOut.getFullPathName().toRawUTF8(), items[0]["name"].toString().toRawUTF8(), ref);
    if (ref < 5.0) { std::printf ("SKIP text probe: ClearType looks off on this machine\n"); return 0; }
    int failures = 0;
    for (int i = 1; i < items.size(); ++i)
    {
        const double f = fringe (items[i]);
        const bool ok = f >= ref * 0.5;
        std::printf ("%s text sharp (ClearType): %-28s fringe %.1f\n", ok ? "ok  " : "FAIL", items[i]["name"].toString().toRawUTF8(), f);
        if (! ok) ++failures;
    }
    return failures;
}
#endif


int main()
{
    juce::ScopedJuceInitialiser_GUI juceInit;

    // Settings go to a temporary folder: never read or change the user's own GUI size.
    const auto settingsDir = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                 .getNonexistentChildFile ("skatter-smoke-settings", {});
    skeptik::guiscale::folderOverride() = settingsDir;

    SkatterProcessor proc;
    proc.setPlayConfigDetails (2, 2, 44100.0, 512);
    proc.prepareToPlay (44100.0, 512);

    std::unique_ptr<juce::AudioProcessorEditor> base (proc.createEditor());
    auto* editor = dynamic_cast<SkatterEditor*> (base.get());
    if (editor == nullptr) { std::printf ("FAIL: createEditor() did not return a SkatterEditor\n"); return 1; }

    if (! editor->isWebViewAvailable())
    {
        std::printf ("SKIP: Microsoft Edge WebView2 Runtime is not installed\n");
        return 77;
    }

    editor->addToDesktop (0);
    editor->setVisible (true);
    const int initialW = editor->getWidth(), initialH = editor->getHeight();

    const auto start = juce::Time::getMillisecondCounter();
    while (! editor->hasReceivedSizeReport() && juce::Time::getMillisecondCounter() - start < 30000)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (100);

    int failures = 0;
    auto check = [&] (bool ok, const char* what) { std::printf ("%s %s\n", ok ? "ok  " : "FAIL", what); if (! ok) ++failures; };

    check (editor->hasReceivedSizeReport(), "page loaded, ran its JS and reported its size to the plugin");
   #if ! JUCE_DEBUG
    check (editor->usesEmbeddedUi(), "release build serves the GUI from the embedded copy (not from disk)");
   #endif

    // Let a couple of seconds of state-sync traffic (the 30 Hz timer, the page's
    // initial state push) and the window resize run, to catch crashes/hangs in
    // the live bridge.
    pump (2500);

    check (editor->getWidth() > 0 && editor->getHeight() > 0, "editor has a real size after correction");
    std::printf ("editor size: %dx%d (started at %dx%d)\n", editor->getWidth(), editor->getHeight(), initialW, initialH);

    // Ask the LIVE page how it fits the window it was given: layout size, drawn
    // size, the fit scale factor and the viewport. In the real WebView2 the window
    // must end up sized so the GUI fits exactly (scale 1, nothing cropped).
    juce::String fitJson;
    editor->evaluateScriptForTest (
        "(function(){var p=document.getElementById('plugin'),r=p.getBoundingClientRect();"
        "return JSON.stringify({lw:p.offsetWidth,lh:p.offsetHeight,dw:r.width,dh:r.height,"
        "vw:innerWidth,vh:innerHeight,fit:fitScale,dpr:devicePixelRatio,"
        "ov:getComputedStyle(document.body).overflow,ver:SKATTER_VERSION});})()",
        [&fitJson] (juce::String s) { fitJson = s; });
    const auto evalStart = juce::Time::getMillisecondCounter();
    while (fitJson.isEmpty() && juce::Time::getMillisecondCounter() - evalStart < 5000)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (50);

    check (fitJson.isNotEmpty() && fitJson != "ERROR", "can query the live page");
    if (fitJson.isNotEmpty() && fitJson != "ERROR")
    {
        std::printf ("live page: %s\n", fitJson.toRawUTF8());
        const auto v = juce::JSON::parse (fitJson);
        const double dw = v["dw"], dh = v["dh"], vw = v["vw"], vh = v["vh"], fit = v["fit"];
        check (dw <= vw + 0.5 && dh <= vh + 0.5, "GUI is fully inside the window (nothing cropped)");
        check (fit > 0.995, "GUI drawn at natural scale (window matches the GUI)");
        check (vw - dw <= 4.0 && vh - dh <= 6.0, "no dead space around the GUI");
        check (v["ov"].toString() == "hidden", "page cannot show a scrollbar");
       #if ! JUCE_DEBUG // debug builds load the page from disk (file://), where the token is never replaced
        check (v["ver"].toString() != "%%SKATTER_VERSION%%", "version token was replaced when the page was served");
       #endif
    }

    // The live input analysis reaches the page: the editor's timer sends
    // 'analysis' events and the page has switched from its decorative bars
    // to live bars + glow (it publishes the glow frame it drew).
    juce::String analysisJson;
    editor->evaluateScriptForTest (
        "(function(){var g=window.__skatterGlowFrame;return g?JSON.stringify({bars:g.glows.length,taus:g.taus.length}):'none';})()",
        [&analysisJson] (juce::String s) { analysisJson = s; });
    const auto aStart = juce::Time::getMillisecondCounter();
    while (analysisJson.isEmpty() && juce::Time::getMillisecondCounter() - aStart < 5000)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
    std::printf ("analysis on page: %s\n", analysisJson.toRawUTF8());
    check (analysisJson.contains ("\"bars\":72"), "live input analysis reaches the page (72 bars + glow)");

    // Optional load test: SKATTER_STRESS_MS=<ms> feeds the page loud fake
    // analysis (all bars high, a hit every 400 ms -> glow) at 30 Hz for that
    // long and prints the display's frame rate. Measure the WebView2 processes'
    // CPU from outside while it runs.
    {
        const int stressMs = juce::SystemStats::getEnvironmentVariable ("SKATTER_STRESS_MS", "0").getIntValue();
        if (stressMs > 0)
        {
            editor->evaluateScriptForTest (
                "(function(){var n=0;window.__frames=0;(function f(){window.__frames++;requestAnimationFrame(f);})();"
                "window.__stress=setInterval(function(){n++;var b=[];for(var i=0;i<72;i++)b.push(0.3);"
                "window.__JUCE__.backend.emitByBackend('analysis',JSON.stringify({bars:b,hits:(n%12===0)?[{agoMs:0,strength:1}]:[],level:0.3}));},33);"
                "return 'started';})()", [] (juce::String) {});
            pump (1000);
            editor->evaluateScriptForTest ("(function(){window.__frames=0;window.__d0=window.__skatterDrawn||0;window.__t0=performance.now();return 'ok';})()", [] (juce::String) {});
            pump (stressMs);
            juce::String fps;
            editor->evaluateScriptForTest ("(function(){clearInterval(window.__stress);var t=performance.now()-window.__t0;return (((window.__skatterDrawn||0)-window.__d0)*1000/t).toFixed(1)+' redraws/s (screen '+(window.__frames*1000/t).toFixed(0)+' Hz)';})()",
                                           [&fps] (juce::String s) { fps = s; });
            pump (300);
            std::printf ("stress: display %s under loud input + glow\n", fps.toRawUTF8());
        }
    }

   #if defined (_WIN32)
    {
        const auto probePath = juce::SystemStats::getEnvironmentVariable ("SKATTER_TEXT_PROBE", {});
        // Without a graphics card (e.g. GitHub's build machines) WebView2 draws in
        // software and gives text over a canvas grey anti-aliasing. Nothing in the
        // page can change that, so the sharpness check only means something with a GPU.
        juce::String renderer;
        if (probePath.isNotEmpty())
        {
            editor->evaluateScriptForTest (
                "(function(){try{var g=document.createElement('canvas').getContext('webgl');if(!g)return 'none';"
                "var e=g.getExtension('WEBGL_debug_renderer_info');return String(g.getParameter(e?e.UNMASKED_RENDERER_WEBGL:g.RENDERER));}"
                "catch(e){return 'none';}})()",
                [&renderer] (juce::String r) { renderer = r; });
            const auto rStart = juce::Time::getMillisecondCounter();
            while (renderer.isEmpty() && juce::Time::getMillisecondCounter() - rStart < 5000)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
            std::printf ("graphics: %s\n", renderer.toRawUTF8());
        }
        const bool softwareOnly = renderer == "none" || renderer.containsIgnoreCase ("SwiftShader")
                               || renderer.containsIgnoreCase ("Basic Render");
        if (probePath.isNotEmpty() && softwareOnly)
            std::printf ("SKIP text probe: no graphics card on this machine\n");
        else if (probePath.isNotEmpty())
        {
            // Boxes of the text to judge, in page CSS px. First = reference (a knob
            // value: plain page text). Elements marked data-text-probe="<name>" are
            // the display's text.
            juce::String boxes;
            editor->evaluateScriptForTest (
                "(function(){var out=[];function add(n,e){if(!e)return;var r=e.getBoundingClientRect();out.push({name:n,x:r.left,y:r.top,w:r.width,h:r.height});}"
                "add('knob value (.kv)',document.querySelector('.kv'));"
                "document.querySelectorAll('[data-text-probe]').forEach(function(e){add(e.dataset.textProbe,e);});"
                "var d=document.getElementById('display').getBoundingClientRect();"
                "if(!document.querySelector('[data-text-probe]')){"
                "out.push({name:'canvas: axis labels',x:d.left+8,y:d.bottom-20,w:d.width-16,h:14});"
                "out.push({name:'canvas: PEAK DELAY',x:d.right-150,y:d.top+16,w:140,h:14});"
                "add('FREQUENCY readout',document.querySelector('.freq-overlay'));}"
                "return JSON.stringify(out);})()",
                [&boxes] (juce::String s) { boxes = s; });
            const auto bStart = juce::Time::getMillisecondCounter();
            while (boxes.isEmpty() && juce::Time::getMillisecondCounter() - bStart < 5000)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
            failures += runTextProbe (*editor, boxes, juce::File (probePath));
        }
    }
   #endif

    // The GUI size is remembered: pick 150% as the Settings menu does, close the
    // plugin window, open a new one. It must come back at 150%, window and page.
    {
        const int naturalW = editor->getWidth(), naturalH = editor->getHeight();
        editor->evaluateScriptForTest ("(function(){applyScale(150);return 'ok';})()", [] (juce::String) {});
        pump (1500);
        check (editor->getWidth() > naturalW * 1.45, "GUI size 150% resizes the window");
        editor->setVisible (false);
        base.reset();

        base.reset (proc.createEditor());
        editor = dynamic_cast<SkatterEditor*> (base.get());
        check (editor->getWidth() > naturalW * 1.45, "reopened window starts at the remembered 150%");
        editor->addToDesktop (0);
        editor->setVisible (true);
        const auto t0 = juce::Time::getMillisecondCounter();
        while (! editor->hasReceivedSizeReport() && juce::Time::getMillisecondCounter() - t0 < 30000)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
        pump (1500);
        juce::String s;
        editor->evaluateScriptForTest (
            "(function(){var r=document.getElementById('plugin').getBoundingClientRect();"
            "document.getElementById('menu-btn').click();document.getElementById('menu-settings').click();"
            "var on=document.querySelector('.scale-btn.on');"
            "return JSON.stringify({pct:currentScalePct,fit:fitScale,dw:r.width,dh:r.height,vw:innerWidth,vh:innerHeight,on:on?on.textContent:''});})()",
            [&s] (juce::String r) { s = r; });
        pump (500);
        std::printf ("reopened page: %s  window %dx%d (natural %dx%d)\n", s.toRawUTF8(), editor->getWidth(), editor->getHeight(), naturalW, naturalH);
        const auto v = juce::JSON::parse (s);
        const double dw = v["dw"], dh = v["dh"], vw = v["vw"], vh = v["vh"], fit = v["fit"];
        check (fit > 1.49, "reopened GUI is drawn at 150%");
        check (dw <= vw + 0.5 && dh <= vh + 0.5 && vw - dw <= 4.0 && vh - dh <= 6.0, "reopened GUI fits its window exactly");
        check (v["on"].toString() == "150%", "Settings menu highlights 150%");

        // Damaged or out-of-range settings must fall back to 100%.
        skeptik::guiscale::save ("Skatter", 900.0);
        check (skeptik::guiscale::load ("Skatter") == 100.0, "out-of-range saved size falls back to 100%");
        skeptik::guiscale::settingsFile ("Skatter").replaceWithText ("not xml");
        check (skeptik::guiscale::load ("Skatter") == 100.0, "damaged settings file falls back to 100%");
    }

    editor->setVisible (false);
    base.reset();
    settingsDir.deleteRecursively();
    std::printf (failures == 0 ? "ALL PASS\n" : "FAILURES: %d\n", failures);
    return failures == 0 ? 0 : 1;
}
