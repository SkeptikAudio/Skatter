// Skatter - phase disperser by Skeptik Audio
// Copyright (C) 2026 Skeptik Audio
// SPDX-License-Identifier: AGPL-3.0-only
// Free and open source: see LICENSE for the full terms (no warranty).

// Headless sample-rate / buffer-size sweep for SkatterProcessor -- no DAW, no
// editor, just direct processBlock calls on the real processor. Checks for
// NaN/Inf output, silence in -> silence out, mono-input safety, that the
// processor really runs the DisperserCore cascade with the knob laws from the
// GUI, click-free bypass and automation, saved-state round-trips/versioning,
// the frozen parameter set, and CPU cost.
#include "../Source/PluginProcessor.h"
#include <chrono>
#include <cstdio>
#include <cmath>
#include <random>
#include <vector>

static int checks = 0;
static int failures = 0;

#define CHECK(cond) do { \
    ++checks; \
    if (!(cond)) { ++failures; std::printf ("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
} while (0)

#define CHECK_NEAR(a, b, eps) CHECK(std::abs((double)(a) - (double)(b)) < (eps))

static bool allFinite (const juce::AudioBuffer<float>& buf)
{
    for (int ch = 0; ch < buf.getNumChannels(); ++ch)
    {
        const float* d = buf.getReadPointer (ch);
        for (int i = 0; i < buf.getNumSamples(); ++i)
            if (! std::isfinite (d[i]))
                return false;
    }
    return true;
}

static void setParam (juce::AudioProcessorValueTreeState& apvts, const juce::String& id, float rawValue)
{
    if (auto* p = apvts.getParameter (id))
        p->setValueNotifyingHost (p->convertTo0to1 (rawValue));
}

static float getParam (juce::AudioProcessorValueTreeState& apvts, const juce::String& id)
{
    return *apvts.getRawParameterValue (id);
}

static void prepare (SkatterProcessor& proc, double sampleRate, int blockSize)
{
    proc.setPlayConfigDetails (2, 2, sampleRate, blockSize);
    proc.prepareToPlay (sampleRate, blockSize);
}

// Runs `input` (stereo, interleaved per channel vectors) through the processor in blocks.
static std::vector<std::vector<float>> runThrough (SkatterProcessor& proc, const std::vector<std::vector<float>>& input, int blockSize)
{
    juce::MidiBuffer midi;
    const int total = (int) input[0].size();
    std::vector<std::vector<float>> out (2, std::vector<float> ((size_t) total));
    juce::AudioBuffer<float> buffer (2, blockSize);
    for (int pos = 0; pos < total; pos += blockSize)
    {
        const int n = std::min (blockSize, total - pos);
        buffer.setSize (2, n, false, false, true);
        for (int ch = 0; ch < 2; ++ch)
            buffer.copyFrom (ch, 0, input[(size_t) ch].data() + pos, n);
        proc.processBlock (buffer, midi);
        for (int ch = 0; ch < 2; ++ch)
            std::copy (buffer.getReadPointer (ch), buffer.getReadPointer (ch) + n, out[(size_t) ch].begin() + pos);
    }
    return out;
}

static std::vector<std::vector<float>> noise (int length, unsigned seed, float level = 0.7f)
{
    std::mt19937 rng (seed);
    std::uniform_real_distribution<float> dist (-level, level);
    std::vector<std::vector<float>> v (2, std::vector<float> ((size_t) length));
    for (auto& ch : v) for (auto& s : ch) s = dist (rng);
    return v;
}

static std::vector<std::vector<float>> sine (int length, double freq, double sampleRate, float level = 0.5f)
{
    std::vector<std::vector<float>> v (2, std::vector<float> ((size_t) length));
    for (int i = 0; i < length; ++i)
        v[0][(size_t) i] = v[1][(size_t) i] = level * (float) std::sin (2.0 * juce::MathConstants<double>::pi * freq * i / sampleRate);
    return v;
}

// --- sweep: every sample rate x block size, extreme settings, finite output --
static void runSweep (double sampleRate, int blockSize)
{
    SkatterProcessor proc;
    prepare (proc, sampleRate, blockSize);
    setParam (proc.apvts, "amount", 100.0f);
    setParam (proc.apvts, "stretch", 100.0f);   // longest chain (128 stages)
    setParam (proc.apvts, "pinch", 100.0f);
    setParam (proc.apvts, "freq", 60.0f);

    juce::MidiBuffer midi;
    juce::AudioBuffer<float> buffer (2, blockSize);
    std::mt19937 rng (12345);
    std::uniform_real_distribution<float> dist (-1.0f, 1.0f);
    bool finite = true;
    const int numBlocks = std::max (4, (int) (0.25 * sampleRate / blockSize));
    for (int b = 0; b < numBlocks; ++b)
    {
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < blockSize; ++i)
                buffer.setSample (ch, i, dist (rng));
        // sweep the knobs while audio runs
        if (b % 3 == 0) setParam (proc.apvts, "freq", b % 2 ? 20000.0f : 20.0f);
        if (b % 5 == 0) setParam (proc.apvts, "amount", (float) ((b * 37) % 101));
        if (b % 7 == 0) setParam (proc.apvts, "tilt", b % 2 ? 100.0f : -100.0f);
        if (b % 11 == 0) setParam (proc.apvts, "stretch", (float) ((b * 53) % 201 - 100));
        proc.processBlock (buffer, midi);
        finite = finite && allFinite (buffer);
    }
    CHECK (finite);
}

// --- silence in -> silence out ---------------------------------------------
static void runSilenceCheck (double sampleRate)
{
    SkatterProcessor proc;
    prepare (proc, sampleRate, 512);
    setParam (proc.apvts, "amount", 100.0f);
    const auto out = runThrough (proc, std::vector<std::vector<float>> (2, std::vector<float> (8192, 0.0f)), 512);
    float peak = 0.0f;
    for (auto& ch : out) for (float s : ch) peak = std::max (peak, std::abs (s));
    CHECK (peak == 0.0f);
}

// --- mono input: channel 1 holds garbage, must never be read --------------
static void runMonoInputCheck (double sampleRate, int blockSize)
{
    SkatterProcessor proc;
    proc.setPlayConfigDetails (1, 2, sampleRate, blockSize);
    proc.prepareToPlay (sampleRate, blockSize);
    juce::MidiBuffer midi;
    juce::AudioBuffer<float> buffer (2, blockSize);
    std::mt19937 rng (777);
    std::uniform_real_distribution<float> dist (-0.5f, 0.5f);
    bool identical = true, finite = true;
    for (int b = 0; b < 20; ++b)
    {
        for (int i = 0; i < blockSize; ++i)
        {
            buffer.setSample (0, i, dist (rng));
            buffer.setSample (1, i, 1.0e6f * dist (rng));   // undefined content in a mono layout
        }
        proc.processBlock (buffer, midi);
        finite = finite && allFinite (buffer);
        for (int i = 0; i < blockSize; ++i)
            identical = identical && buffer.getSample (0, i) == buffer.getSample (1, i);
    }
    CHECK (finite);
    CHECK (identical);
}

// --- the processor really runs the cascade with the GUI's knob laws -------
// Output must equal DisperserCore fed the same signal with
// stagesFromAmount/qFromPinch -- proves the wiring (parameter IDs, laws,
// channel handling), not just "something finite comes out".
static void runMatchesCoreCheck()
{
    const double fs = 48000.0;
    SkatterProcessor proc;
    setParam (proc.apvts, "amount", 40.0f);   // 12.8 -> core rounds to 13 stages
    setParam (proc.apvts, "pinch", 35.0f);    // Q 1.43
    setParam (proc.apvts, "tilt", -35.0f);
    setParam (proc.apvts, "stretch", 30.0f);
    setParam (proc.apvts, "freq", 250.0f);
    prepare (proc, fs, 256);
    const auto in = noise (9600, 4242);
    const auto out = runThrough (proc, in, 256);

    skeptik::dsp::DisperserCore<32, 2> ref;
    ref.setTargets (getParam (proc.apvts, "freq"),
                   SkatterProcessor::qFromPinch (getParam (proc.apvts, "pinch")),
                   SkatterProcessor::stagesFromAmount (getParam (proc.apvts, "amount")),
                   getParam (proc.apvts, "tilt"), getParam (proc.apvts, "stretch"));
    ref.prepare (fs);
    auto expected = in;
    float* chans[] = { expected[0].data(), expected[1].data() };
    ref.process (chans, 2, (int) expected[0].size());

    double worst = 0.0;
    for (size_t ch = 0; ch < 2; ++ch)
        for (size_t i = 0; i < out[ch].size(); ++i)
            worst = std::max (worst, (double) std::abs (out[ch][i] - expected[ch][i]));
    CHECK (worst < 1.0e-6);

    // Laws identical to the mockup's qOf()/stagesOf() (unrounded).
    CHECK_NEAR (SkatterProcessor::qFromPinch (0.0), 0.5, 1e-12);
    CHECK_NEAR (SkatterProcessor::qFromPinch (100.0), 10.0, 1e-9);
    CHECK_NEAR (SkatterProcessor::qFromPinch (35.0), 0.5 * std::pow (20.0, 0.35), 1e-12);
    CHECK_NEAR (SkatterProcessor::stagesFromAmount (100.0), 32.0, 1e-12);
    CHECK_NEAR (SkatterProcessor::stagesFromAmount (40.0), 12.8, 1e-12);
}

// --- Amount 0 is a perfect passthrough --------------------------------------
static void runAmountZeroPassthroughCheck()
{
    SkatterProcessor proc;
    setParam (proc.apvts, "amount", 0.0f);
    prepare (proc, 44100.0, 512);
    const auto in = noise (8192, 99);
    const auto out = runThrough (proc, in, 512);
    CHECK (out == in);
}

// --- bypass: fully bypassed = exactly the dry input; toggling is click-free -
static void runBypassCheck()
{
    SkatterProcessor proc;
    setParam (proc.apvts, "amount", 100.0f);
    setParam (proc.apvts, "bypass", 1.0f);
    prepare (proc, 48000.0, 512);
    const auto in = noise (8192, 5150);
    const auto out = runThrough (proc, in, 512);
    CHECK (out == in);
}

static double maxStep (const std::vector<float>& v, size_t from, size_t to)
{
    double m = 0.0;
    for (size_t i = from + 1; i < to; ++i) m = std::max (m, (double) std::abs (v[i] - v[i - 1]));
    return m;
}

static void runBypassToggleSmoothnessCheck()
{
    // A low sine is delayed a lot by the cascade, so a hard switch between
    // wet and dry would jump. With the 10 ms crossfade, the biggest
    // sample-to-sample step around the toggle stays close to the sine's own.
    const double fs = 48000.0;
    const int block = 256;
    SkatterProcessor proc;
    setParam (proc.apvts, "amount", 100.0f);
    setParam (proc.apvts, "freq", 100.0f);
    prepare (proc, fs, block);
    const auto in = sine ((int) fs, 100.0, fs);
    juce::MidiBuffer midi;
    std::vector<float> out;
    juce::AudioBuffer<float> buffer (2, block);
    for (int pos = 0; pos + block <= (int) in[0].size(); pos += block)
    {
        if (pos == 24000 - (24000 % block)) setParam (proc.apvts, "bypass", 1.0f);
        for (int ch = 0; ch < 2; ++ch) buffer.copyFrom (ch, 0, in[(size_t) ch].data() + pos, block);
        proc.processBlock (buffer, midi);
        out.insert (out.end(), buffer.getReadPointer (0), buffer.getReadPointer (0) + block);
    }
    const double natural = 0.5 * 2.0 * juce::MathConstants<double>::pi * 100.0 / fs;   // sine's max slope per sample
    const double aroundToggle = maxStep (out, 23000, 26000);
    std::printf ("bypass toggle: max step %.5f (sine's own max step %.5f)\n", aroundToggle, natural);
    CHECK (aroundToggle < 3.0 * natural);
}

// --- automation: big jumps between blocks never click hard -----------------
static void runAutomationZipperCheck()
{
    const double fs = 48000.0;
    const int block = 128;
    SkatterProcessor proc;
    prepare (proc, fs, block);
    const auto in = sine ((int) fs, 440.0, fs);
    juce::MidiBuffer midi;
    std::vector<float> out;
    juce::AudioBuffer<float> buffer (2, block);
    int b = 0;
    for (int pos = 0; pos + block <= (int) in[0].size(); pos += block, ++b)
    {
        if (b % 40 == 20) { setParam (proc.apvts, "freq", (b / 40) % 2 ? 20.0f : 20000.0f); setParam (proc.apvts, "pinch", (b / 40) % 2 ? 0.0f : 100.0f); }
        for (int ch = 0; ch < 2; ++ch) buffer.copyFrom (ch, 0, in[(size_t) ch].data() + pos, block);
        proc.processBlock (buffer, midi);
        out.insert (out.end(), buffer.getReadPointer (0), buffer.getReadPointer (0) + block);
    }
    const double natural = 0.5 * 2.0 * juce::MathConstants<double>::pi * 440.0 / fs;
    const double worst = maxStep (out, 2000, out.size());
    std::printf ("automation jumps: max step %.4f (sine's own max step %.4f)\n", worst, natural);
    CHECK (worst < 6.0 * natural);
}

// --- state ------------------------------------------------------------------
static void runStateRoundTripTest()
{
    SkatterProcessor a;
    setParam (a.apvts, "amount", 77.0f);
    setParam (a.apvts, "stretch", -40.0f);
    setParam (a.apvts, "tilt", 25.0f);
    setParam (a.apvts, "pinch", 60.0f);
    setParam (a.apvts, "freq", 1234.0f);
    setParam (a.apvts, "bypass", 1.0f);
    juce::MemoryBlock saved;
    a.getStateInformation (saved);

    SkatterProcessor b;
    b.setStateInformation (saved.getData(), (int) saved.getSize());
    CHECK_NEAR (getParam (b.apvts, "amount"), 77.0f, 1e-3f);
    CHECK_NEAR (getParam (b.apvts, "stretch"), -40.0f, 1e-3f);
    CHECK_NEAR (getParam (b.apvts, "tilt"), 25.0f, 1e-3f);
    CHECK_NEAR (getParam (b.apvts, "pinch"), 60.0f, 1e-3f);
    CHECK_NEAR (getParam (b.apvts, "freq"), 1234.0f, 0.05f);
    CHECK_NEAR (getParam (b.apvts, "bypass"), 1.0f, 1e-6f);
}

static void runStateVersionCheck()
{
    SkatterProcessor a;
    setParam (a.apvts, "amount", 12.0f);
    setParam (a.apvts, "tilt", -60.0f);
    juce::MemoryBlock saved;
    a.getStateInformation (saved);
    auto readXml = [&] { return juce::AudioProcessor::getXmlFromBinary (saved.getData(), (int) saved.getSize()); };

    {   // the tag is written
        auto xml = readXml();
        CHECK (xml != nullptr && xml->getIntAttribute ("stateVersion", -1) == 1);
    }
    {   // legacy state with no tag loads
        auto xml = readXml();
        xml->removeAttribute ("stateVersion");
        juce::MemoryBlock legacy;
        juce::AudioProcessor::copyXmlToBinary (*xml, legacy);
        SkatterProcessor b;
        b.setStateInformation (legacy.getData(), (int) legacy.getSize());
        CHECK_NEAR (getParam (b.apvts, "amount"), 12.0f, 1e-3f);
        CHECK_NEAR (getParam (b.apvts, "tilt"), -60.0f, 1e-3f);
    }
    {   // state from a newer plugin (higher version + unknown parameter) still loads what we know
        auto xml = readXml();
        xml->setAttribute ("stateVersion", 99);
        auto* extra = xml->createNewChildElement ("PARAM");
        extra->setAttribute ("id", "someFutureParam");
        extra->setAttribute ("value", 0.5);
        juce::MemoryBlock future;
        juce::AudioProcessor::copyXmlToBinary (*xml, future);
        SkatterProcessor b;
        b.setStateInformation (future.getData(), (int) future.getSize());
        CHECK_NEAR (getParam (b.apvts, "amount"), 12.0f, 1e-3f);
    }
}

static void runCorruptStateDoesNotCrash()
{
    SkatterProcessor b;
    setParam (b.apvts, "pinch", 42.0f);
    std::vector<char> garbage (64);
    for (size_t i = 0; i < garbage.size(); ++i)
        garbage[i] = (char) (i * 37 + 3);
    b.setStateInformation (garbage.data(), (int) garbage.size()); // must not crash
    CHECK_NEAR (getParam (b.apvts, "pinch"), 42.0f, 1e-3f);
}

// --- Parameter freeze ------------------------------------------------------
// From the first sale on, parameter IDs / ranges / defaults are a promise: a
// rename, removal or range change silently breaks customers' saved projects and
// automation. This pins the released set; changing it must be a deliberate,
// migrated decision (bump the state version, add migration), never an accident.
static void runParameterFreezeCheck()
{
    SkatterProcessor proc;
    struct Frozen { const char* id; float lo, hi, def; };
    const Frozen frozen[] = {
        { "amount",     0.0f,   100.0f,  40.0f },
        { "stretch", -100.0f,   100.0f,   0.0f },
        { "tilt",    -100.0f,   100.0f,   0.0f },
        { "pinch",      0.0f,   100.0f,  35.0f },
        { "freq",      20.0f, 20000.0f, 250.0f },
        { "bypass",     0.0f,     1.0f,   0.0f },
    };
    CHECK (proc.getParameters().size() == (int) (sizeof (frozen) / sizeof (frozen[0])));
    for (const auto& f : frozen)
    {
        auto* p = dynamic_cast<juce::RangedAudioParameter*> (proc.apvts.getParameter (f.id));
        CHECK (p != nullptr);
        if (p == nullptr) continue;
        CHECK_NEAR (p->getNormalisableRange().start, f.lo, 1e-6f);
        CHECK_NEAR (p->getNormalisableRange().end, f.hi, 1e-6f);
        CHECK_NEAR (p->convertFrom0to1 (p->getDefaultValue()), f.def, 1e-3f);
    }
    // Frequency's automation curve is logarithmic: the halfway point is the
    // geometric centre of 20 Hz - 20 kHz (632 Hz).
    if (auto* p = proc.apvts.getParameter ("freq"))
        CHECK_NEAR (p->convertFrom0to1 (0.5f), std::sqrt (20.0f * 20000.0f), 0.5f);
}

// --- display analysis tap ---------------------------------------------------
// The processor feeds its INPUT to the display's analysis tap: a kick pattern
// played through processBlock must come out as one hit per kick, and the
// tap's sample clock must follow the audio.
static void runAnalysisTapCheck()
{
    const double fs = 48000.0;
    const int block = 512;
    SkatterProcessor proc;
    prepare (proc, fs, block);
    const int total = (int) (2.2 * fs);
    std::vector<std::vector<float>> in (2, std::vector<float> ((size_t) total, 0.0f));
    for (int k = 0; k < 4; ++k)
        for (int i = 0; i < (int) (0.4 * fs); ++i)
        {
            const float s = 0.9f * (float) (std::sin (2.0 * juce::MathConstants<double>::pi * 55.0 * i / fs) * std::exp (-(double) i / (0.080 * fs)));
            in[0][(size_t) (k * (int) (0.5 * fs) + i)] = in[1][(size_t) (k * (int) (0.5 * fs) + i)] = s;
        }
    runThrough (proc, in, block);

    int hits = 0;
    skeptik::dsp::analysis::Hit h;
    while (proc.analysisTap.popHit (h)) ++hits;
    CHECK (hits == 4);
    CHECK (proc.analysisTap.sampleCount() == (uint64_t) total);
    CHECK (proc.analysisTap.sampleRate() == fs);
}

// --- misc host-facing behaviour ---------------------------------------------
static void runHostFacingChecks()
{
    SkatterProcessor proc;
    prepare (proc, 48000.0, 512);
    CHECK (proc.getLatencySamples() == 0);
    const double tail = proc.getTailLengthSeconds();
    CHECK (std::isfinite (tail) && tail > 0.0 && tail <= 60.0);
    setParam (proc.apvts, "amount", 100.0f);
    setParam (proc.apvts, "pinch", 100.0f);
    setParam (proc.apvts, "freq", 20.0f);
    CHECK (proc.getTailLengthSeconds() > tail);
    const double tail1x = proc.getTailLengthSeconds();
    setParam (proc.apvts, "stretch", 100.0f);   // 4x: the smear lasts ~4x longer
    CHECK (proc.getTailLengthSeconds() > 3.0 * tail1x || proc.getTailLengthSeconds() >= 60.0);

    // A host sending a bigger block than announced must not crash.
    juce::MidiBuffer midi;
    juce::AudioBuffer<float> big (2, 4096);
    big.clear();
    big.setSample (0, 0, 1.0f);
    proc.processBlock (big, midi);
    CHECK (allFinite (big));
}

// --- CPU cost --------------------------------------------------------------
static void runPerformanceReport()
{
    const double sampleRate = 44100.0;
    const int blockSize = 512;
    const double seconds = 6.0;
    juce::MidiBuffer midi;

    SkatterProcessor proc;
    prepare (proc, sampleRate, blockSize);
    setParam (proc.apvts, "amount", 100.0f);
    setParam (proc.apvts, "stretch", 100.0f);   // worst case: 128 active stages

    std::mt19937 rng (97531);
    std::uniform_real_distribution<float> dist (-0.7f, 0.7f);
    juce::AudioBuffer<float> buffer (2, blockSize);
    const int numBlocks = (int) (seconds * sampleRate / blockSize);
    double busy = 0.0;
    for (int b = 0; b < numBlocks; ++b)
    {
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < blockSize; ++i)
                buffer.setSample (ch, i, dist (rng));
        if (b % 10 == 0) setParam (proc.apvts, "freq", 50.0f + (float) (b % 200) * 50.0f);   // keep the smoother busy
        if (b % 10 == 5) setParam (proc.apvts, "tilt", (float) ((b * 29) % 201 - 100));
        const auto t0 = std::chrono::steady_clock::now();
        proc.processBlock (buffer, midi);
        busy += std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
    }
    const double cpuPercent = 100.0 * busy / ((double) numBlocks * blockSize / sampleRate);
    std::printf ("Performance: %.2f%% of one core (stereo, 44.1 kHz, 128 stages, frequency + tilt moving)\n", cpuPercent);
    CHECK (cpuPercent < 25.0);

    // Default settings, knobs untouched: the everyday cost.
    SkatterProcessor idle;
    prepare (idle, sampleRate, blockSize);
    double idleBusy = 0.0;
    for (int b = 0; b < numBlocks; ++b)
    {
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < blockSize; ++i)
                buffer.setSample (ch, i, dist (rng));
        const auto t0 = std::chrono::steady_clock::now();
        idle.processBlock (buffer, midi);
        idleBusy += std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
    }
    const double idlePercent = 100.0 * idleBusy / ((double) numBlocks * blockSize / sampleRate);
    std::printf ("Performance: %.2f%% of one core (stereo, 44.1 kHz, default settings, knobs still)\n", idlePercent);
    CHECK (idlePercent < 25.0);
}

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInit;

    const double sampleRates[] = { 44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0 };
    const int blockSizes[] = { 1, 16, 32, 64, 128, 256, 512, 1024, 2048, 4096 };

    for (double sr : sampleRates)
        for (int bs : blockSizes)
            runSweep (sr, bs);

    for (double sr : sampleRates)
        runSilenceCheck (sr);

    for (double sr : sampleRates)
        for (int bs : { 64, 512, 4096 })
            runMonoInputCheck (sr, bs);

    runMatchesCoreCheck();
    runAmountZeroPassthroughCheck();
    runBypassCheck();
    runBypassToggleSmoothnessCheck();
    runAutomationZipperCheck();
    runStateRoundTripTest();
    runStateVersionCheck();
    runCorruptStateDoesNotCrash();
    runParameterFreezeCheck();
    runAnalysisTapCheck();
    runHostFacingChecks();
    runPerformanceReport();

    std::printf ("%d/%d checks passed\n", checks - failures, checks);
    return failures == 0 ? 0 : 1;
}
