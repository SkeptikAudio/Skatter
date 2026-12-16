// Skatter - phase disperser by Skeptik Audio
// Copyright (C) 2026 Skeptik Audio
// SPDX-License-Identifier: AGPL-3.0-only
// Free and open source: see LICENSE for the full terms (no warranty).

#include "PluginProcessor.h"
#include "PluginEditor.h"

SkatterProcessor::SkatterProcessor()
    : AudioProcessor (BusesProperties()
        .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
        .withOutput ("Output", juce::AudioChannelSet::stereo(), true))
    , apvts (*this, &undoManager, "STATE", createParameterLayout())
{
}

SkatterProcessor::~SkatterProcessor() {}

juce::AudioProcessorValueTreeState::ParameterLayout
SkatterProcessor::createParameterLayout()
{
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> params;
    // Ranges/defaults match the mockup's knob data-min/data-max and its
    // DEFAULTS object exactly (index.html). IDs are frozen from the first sale
    // on -- see runParameterFreezeCheck in Tests/AudioProcessingTests.cpp.
    params.push_back (std::make_unique<juce::AudioParameterFloat> ("amount", "Amount",
        juce::NormalisableRange<float> (0.0f, 100.0f), 40.0f, juce::AudioParameterFloatAttributes().withLabel ("%")));
    params.push_back (std::make_unique<juce::AudioParameterFloat> ("stretch", "Stretch",
        juce::NormalisableRange<float> (-100.0f, 100.0f), 0.0f));
    params.push_back (std::make_unique<juce::AudioParameterFloat> ("tilt", "Tilt",
        juce::NormalisableRange<float> (-100.0f, 100.0f), 0.0f));
    params.push_back (std::make_unique<juce::AudioParameterFloat> ("pinch", "Pinch",
        juce::NormalisableRange<float> (0.0f, 100.0f), 35.0f, juce::AudioParameterFloatAttributes().withLabel ("%")));
    // Frequency: logarithmic like the display's x-axis (20 Hz - 20 kHz), so
    // host automation lanes move evenly per octave. Centre = geometric mean.
    juce::NormalisableRange<float> freqRange (20.0f, 20000.0f);
    freqRange.setSkewForCentre (std::sqrt (20.0f * 20000.0f));
    params.push_back (std::make_unique<juce::AudioParameterFloat> ("freq", "Frequency",
        freqRange, 250.0f, juce::AudioParameterFloatAttributes().withLabel ("Hz")));
    params.push_back (std::make_unique<juce::AudioParameterBool> ("bypass", "Bypass", false));
    return { params.begin(), params.end() };
}

void SkatterProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    bypassMixSmoothed.reset (sampleRate, 0.01);
    bypassMixSmoothed.setCurrentAndTargetValue (*apvts.getRawParameterValue ("bypass") > 0.5f ? 1.0f : 0.0f);

    // Targets first: prepare() -> reset() snaps the smoothed values onto them,
    // so playback starts at the real settings instead of gliding in.
    core.setTargets (*apvts.getRawParameterValue ("freq"),
                     qFromPinch (*apvts.getRawParameterValue ("pinch")),
                     stagesFromAmount (*apvts.getRawParameterValue ("amount")),
                     *apvts.getRawParameterValue ("tilt"),
                     *apvts.getRawParameterValue ("stretch"));
    core.prepare (sampleRate);
    analysisTap.prepare (sampleRate);

    wetScratchBuffer.setSize (2, samplesPerBlock);
    setLatencySamples (0);
}

void SkatterProcessor::releaseResources() {}

bool SkatterProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    const auto in  = layouts.getMainInputChannelSet();
    if (out != juce::AudioChannelSet::stereo()) return false;
    if (in != juce::AudioChannelSet::stereo() && in != juce::AudioChannelSet::mono()) return false;
    return true;
}

void SkatterProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused (midiMessages);
    juce::ScopedNoDenormals noDenormals;

    core.setTargets (*apvts.getRawParameterValue ("freq"),
                     qFromPinch (*apvts.getRawParameterValue ("pinch")),
                     stagesFromAmount (*apvts.getRawParameterValue ("amount")),
                     *apvts.getRawParameterValue ("tilt"),
                     *apvts.getRawParameterValue ("stretch"));
    bypassMixSmoothed.setTargetValue (*apvts.getRawParameterValue ("bypass") > 0.5f ? 1.0f : 0.0f);

    const int numSamples = buffer.getNumSamples();
    const int numInCh = getTotalNumInputChannels();

    // Mono-in/stereo-out (declared supported by isBusesLayoutSupported) means
    // the host's buffer has 2 channels allocated but only channel 0 holds
    // real input -- channel 1's pre-existing content is undefined, not
    // silence, so it must never be read as if it were real audio.
    const auto* inL = buffer.getReadPointer (0);
    const auto* inR = numInCh > 1 ? buffer.getReadPointer (1) : inL;
    auto* outL = buffer.getWritePointer (0);
    auto* outR = buffer.getNumChannels() > 1 ? buffer.getWritePointer (1) : outL;

    // Display analysis sees the INPUT (read before anything is written back).
    analysisTap.push (inL, inR, numSamples);

    // A host may send a bigger block than announced in prepareToPlay; grow
    // rather than overrun (rare, and never in a well-behaved host).
    if (wetScratchBuffer.getNumSamples() < numSamples)
        wetScratchBuffer.setSize (2, numSamples, false, false, true);

    wetScratchBuffer.copyFrom (0, 0, inL, numSamples);
    wetScratchBuffer.copyFrom (1, 0, inR, numSamples);
    core.process (wetScratchBuffer.getArrayOfWritePointers(), 2, numSamples);

    const auto* wetL = wetScratchBuffer.getReadPointer (0);
    const auto* wetR = wetScratchBuffer.getReadPointer (1);

    for (int i = 0; i < numSamples; ++i)
    {
        // Dry input read BEFORE outL/outR are written: processBlock is in-place.
        const float dryL = inL[i], dryR = inR[i];
        const float bypassMix = bypassMixSmoothed.getNextValue();

        if (bypassMix >= 1.0f)      { outL[i] = dryL;    outR[i] = dryR; }
        else if (bypassMix <= 0.0f) { outL[i] = wetL[i]; outR[i] = wetR[i]; }
        else
        {
            outL[i] = wetL[i] * (1.0f - bypassMix) + dryL * bypassMix;
            outR[i] = wetR[i] * (1.0f - bypassMix) + dryR * bypassMix;
        }
    }
}

juce::AudioProcessorEditor* SkatterProcessor::createEditor()
{
    return new SkatterEditor (*this);
}

bool SkatterProcessor::hasEditor() const { return true; }
const juce::String SkatterProcessor::getName() const { return "Skatter"; }
bool SkatterProcessor::acceptsMidi() const  { return false; }
bool SkatterProcessor::producesMidi() const { return false; }
bool SkatterProcessor::isMidiEffect() const { return false; }

// The cascade keeps ringing after the input stops (that IS the effect: low
// frequencies arrive late). Report roughly how long, so hosts that stop
// processing on silence or trim offline renders don't cut the smear off:
// twice the peak group delay of the current settings (upper bound: every
// active stage counted at its own peak, as if Tilt had put them all on
// Frequency; Stretch multiplies the active count).
double SkatterProcessor::getTailLengthSeconds() const
{
    const double fs = getSampleRate() > 0.0 ? getSampleRate() : 48000.0;
    const double f0 = *apvts.getRawParameterValue ("freq");
    const int stagesPerSet = (int) std::lround (stagesFromAmount (*apvts.getRawParameterValue ("amount")));
    const int active = skeptik::dsp::layout::activeStageCount (stagesPerSet, *apvts.getRawParameterValue ("stretch"));
    const double peak = (double) active
                      * skeptik::dsp::sectionGroupDelaySeconds (f0, f0, qFromPinch (*apvts.getRawParameterValue ("pinch")), fs);
    return juce::jlimit (0.0, 60.0, 2.0 * peak + 0.05);
}

int SkatterProcessor::getNumPrograms()    { return 1; }
int SkatterProcessor::getCurrentProgram() { return 0; }
void SkatterProcessor::setCurrentProgram (int) {}
const juce::String SkatterProcessor::getProgramName (int) { return "Default"; } // Steinberg's validator rejects an empty name
void SkatterProcessor::changeProgramName (int, const juce::String&) {}

void SkatterProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    std::unique_ptr<juce::XmlElement> xml (state.createXml());
    xml->setAttribute ("stateVersion", kStateVersion);
    copyXmlToBinary (*xml, destData);
}

void SkatterProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xml (getXmlFromBinary (data, sizeInBytes));
    if (xml == nullptr || ! xml->hasTagName (apvts.state.getType()))
        return;
    // stateVersion: 1 (or absent) is the current layout. A HIGHER version was
    // saved by a newer plugin: still restore every parameter this version
    // knows (unknown ones are ignored) rather than rejecting the whole
    // project. Add migrations for older versions here when the layout changes.
    const int savedVersion = xml->getIntAttribute ("stateVersion", 1);
    juce::ignoreUnused (savedVersion);
    apvts.replaceState (juce::ValueTree::fromXml (*xml));
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new SkatterProcessor();
}
