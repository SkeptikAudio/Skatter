// Skatter - phase disperser by Skeptik Audio
// Copyright (C) 2026 Skeptik Audio
// SPDX-License-Identifier: AGPL-3.0-only
// Free and open source: see LICENSE for the full terms (no warranty).

#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>
#include "dsp/DisperserCore.h"
#include "dsp/InputAnalysis.h"

class SkatterProcessor : public juce::AudioProcessor
{
public:
    SkatterProcessor();
    ~SkatterProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override;
    const juce::String getName() const override;
    bool acceptsMidi() const override;
    bool producesMidi() const override;
    bool isMidiEffect() const override;
    double getTailLengthSeconds() const override;
    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram (int index) override;
    const juce::String getProgramName (int index) override;
    void changeProgramName (int index, const juce::String& newName) override;
    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    // Knob value -> DSP value laws, identical to the mockup's stagesOf()/qOf()
    // in index.html. Amount is handed over unrounded; the core rounds it to
    // whole stages (as the GUI's "13 stages" label does) and crossfades only
    // while the stage count changes (decision 2026-10-16).
    static constexpr int kMaxStages = 32;
    static double stagesFromAmount (double amountPct) noexcept { return juce::jlimit (0.0, 100.0, amountPct) / 100.0 * kMaxStages; }
    static double qFromPinch (double pinchPct) noexcept       { return 0.5 * std::pow (20.0, juce::jlimit (0.0, 100.0, pinchPct) / 100.0); }

    juce::UndoManager undoManager;
    juce::AudioProcessorValueTreeState apvts;

    // Display only: the input signal for the real spectrum bars and the
    // dispersion glow's hit detection. Written by processBlock, read by the
    // editor's timer (Source/dsp/InputAnalysis.h). Never affects the audio.
    skeptik::dsp::analysis::AnalysisTap analysisTap;

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

    // The all-pass cascade (Source/dsp/DisperserCore.h) with Tilt and Stretch
    // laid out by Source/dsp/StageLayout.h (up to 32 stages x 4 = 128). It
    // smooths its own cutoffs/Q and crossfades stage-count changes, so
    // automation never zippers or clicks.
    skeptik::dsp::DisperserCore<kMaxStages, 2> core;
    juce::AudioBuffer<float> wetScratchBuffer;

    // Bypass: an all-pass cascade adds no latency to report, so the dry
    // signal needs no delay line (unlike Konvex) -- just a 10 ms click-free
    // crossfade between processed and dry. The cascade keeps running while
    // bypassed so its states are warm and un-bypassing is seamless.
    juce::SmoothedValue<float> bypassMixSmoothed; // 0 = processed, 1 = bypassed (dry)

    // Version of the saved-state layout (getStateInformation). Bump it -- and
    // add a migration in setStateInformation -- whenever the saved layout or a
    // parameter's meaning changes, so customers' saved projects keep loading.
    static constexpr int kStateVersion = 1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SkatterProcessor)
};
