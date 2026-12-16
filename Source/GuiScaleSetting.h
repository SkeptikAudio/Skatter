// Skatter - phase disperser by Skeptik Audio
// Copyright (C) 2026 Skeptik Audio
// SPDX-License-Identifier: AGPL-3.0-only
// Free and open source: see LICENSE for the full terms (no warranty).

// GuiScaleSetting.h  --  Skeptik Audio
//
// Remembers the GUI size picked in the Settings menu (75-150%), so the plugin
// reopens at that size. One small settings file per plugin and per user, NOT
// part of the project state: the right size depends on the screen, not on the
// song, and a project opened on another PC must use that PC's size.
#pragma once
#include <juce_data_structures/juce_data_structures.h>

namespace skeptik::guiscale
{
    constexpr double kDefaultPct = 100.0, kMinPct = 75.0, kMaxPct = 150.0;

    // Tests point this at a temporary folder so they never touch the user's setting.
    inline juce::File& folderOverride() { static juce::File f; return f; }

    inline juce::File settingsFile (const juce::String& pluginName)
    {
        if (folderOverride() != juce::File())
            return folderOverride().getChildFile ("settings.xml");

        auto base = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory);
       #if JUCE_MAC
        base = base.getChildFile ("Application Support"); // JUCE returns ~/Library itself there
       #endif
        return base.getChildFile ("SkeptikAudio").getChildFile (pluginName).getChildFile ("settings.xml");
    }

    // Missing, damaged or out-of-range settings fall back to 100%.
    inline double load (const juce::String& pluginName)
    {
        const auto file = settingsFile (pluginName);
        if (! file.existsAsFile()) return kDefaultPct;
        juce::PropertiesFile props (file, {});
        const double pct = props.getDoubleValue ("guiScalePct", kDefaultPct);
        return pct >= kMinPct && pct <= kMaxPct ? pct : kDefaultPct;
    }

    inline void save (const juce::String& pluginName, double pct)
    {
        juce::PropertiesFile props (settingsFile (pluginName), {});
        props.setValue ("guiScalePct", pct);
        props.saveIfNeeded();
    }
}
