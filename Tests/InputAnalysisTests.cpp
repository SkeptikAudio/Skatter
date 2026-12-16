// Skatter - phase disperser by Skeptik Audio
// Copyright (C) 2026 Skeptik Audio
// SPDX-License-Identifier: AGPL-3.0-only
// Free and open source: see LICENSE for the full terms (no warranty).

// Tests for Source/dsp/InputAnalysis.h -- the display's input analysis:
// hit (onset) detection, the 72 spectrum bars, and the lock-free tap that
// carries both from the audio thread to the editor. Standalone, no plugin.
#include "../Source/dsp/InputAnalysis.h"
#include <cmath>
#include <cstdio>
#include <vector>

using namespace skeptik::dsp::analysis;

static int checks = 0;
static int failures = 0;

#define CHECK(cond) do { \
    ++checks; \
    if (!(cond)) { ++failures; std::printf ("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
} while (0)

constexpr double kFs = 48000.0;
constexpr double kPi = 3.14159265358979323846;

// Synthetic kick: 55 Hz sine, sharp onset, exponential decay (80 ms).
static std::vector<float> kicks (int count, double spacingSec, float amp, int lengthSamples)
{
    std::vector<float> v ((size_t) lengthSamples, 0.0f);
    for (int k = 0; k < count; ++k)
    {
        const int start = (int) (k * spacingSec * kFs);
        for (int i = 0; i < (int) (0.4 * kFs) && start + i < lengthSamples; ++i)
            v[(size_t) (start + i)] = amp * (float) (std::sin (2.0 * kPi * 55.0 * i / kFs) * std::exp (-(double) i / (0.080 * kFs)));
    }
    return v;
}

static std::vector<Hit> detect (const std::vector<float>& sig)
{
    OnsetDetector d;
    d.prepare (kFs);
    std::vector<Hit> hits;
    for (float x : sig)
        if (d.process (x)) hits.push_back (d.lastHit());
    return hits;
}

static void kicksGiveOneHitEachCheck()
{
    const auto hits = detect (kicks (4, 0.5, 0.9f, (int) (2.2 * kFs)));
    std::printf ("4 kicks -> %d hits\n", (int) hits.size());
    CHECK (hits.size() == 4);
    bool onTime = hits.size() == 4;
    for (size_t k = 0; k < hits.size() && k < 4; ++k)
        onTime = onTime && std::abs ((double) hits[k].samplePos - k * 0.5 * kFs) <= 0.002 * kFs;
    CHECK (onTime);
}

static void sustainedToneNeverRetriggersCheck()
{
    std::vector<float> v ((size_t) (2.0 * kFs));
    for (size_t i = 0; i < v.size(); ++i)
        v[i] = 0.5f * (float) std::sin (2.0 * kPi * 220.0 * (double) i / kFs);
    const auto hits = detect (v);
    CHECK (hits.size() <= 1);
    bool lateHit = false;
    for (const auto& h : hits) lateHit = lateHit || h.samplePos > (int64_t) (0.1 * kFs);
    CHECK (! lateHit);
}

static void harderHitIsStrongerCheck()
{
    const auto loud = detect (kicks (1, 0.5, 0.9f, (int) kFs));
    const auto soft = detect (kicks (1, 0.5, 0.2f, (int) kFs));
    CHECK (loud.size() == 1 && soft.size() == 1);
    if (loud.size() == 1 && soft.size() == 1)
    {
        std::printf ("strength: loud %.2f, soft %.2f\n", loud[0].strength, soft[0].strength);
        CHECK (loud[0].strength > soft[0].strength + 0.1f);
        CHECK (loud[0].strength <= 1.0f && soft[0].strength > 0.0f);
    }
}

static void silenceLevelIsZeroCheck()
{
    OnsetDetector d;
    d.prepare (kFs);
    for (int i = 0; i < (int) kFs; ++i) d.process (0.0f);
    CHECK (d.level() < 0.05f);
}

// ---- spectrum bars ------------------------------------------------------

static std::vector<float> barsOf (const std::vector<float>& sig)
{
    SpectrumBars s;
    s.prepare (kFs);
    std::vector<float> out (SpectrumBars::kBars, -1.0f);
    s.compute (sig.data() + sig.size() - SpectrumBars::kSize, out.data());
    return out;
}

static std::vector<float> sine (double freq, float amp)
{
    std::vector<float> v (SpectrumBars::kSize * 2);
    for (size_t i = 0; i < v.size(); ++i) v[i] = amp * (float) std::sin (2.0 * kPi * freq * (double) i / kFs);
    return v;
}

static int barOf (double hz) { return (int) std::floor (72.0 * std::log (hz / 20.0) / std::log (1000.0)); }

static void sineLandsInItsBarCheck()
{
    const auto b = barsOf (sine (1000.0, 0.5f));
    const int k = barOf (1000.0);
    std::printf ("1 kHz sine amp 0.5 -> bar %d reads %.3f\n", k, b[(size_t) k]);
    CHECK (k == 40);
    CHECK (b[(size_t) k] > 0.42f && b[(size_t) k] < 0.52f);
    bool farQuiet = true;
    for (int i = 0; i < SpectrumBars::kBars; ++i)
        if (i <= k - 15 || i >= k + 15) farQuiet = farQuiet && b[(size_t) i] < 5.0e-4f;
    CHECK (farQuiet);
}

static void lowSineIsTheMaximumCheck()
{
    const auto b = barsOf (sine (50.0, 0.5f));
    int best = 0;
    for (int i = 1; i < SpectrumBars::kBars; ++i) if (b[(size_t) i] > b[(size_t) best]) best = i;
    std::printf ("50 Hz sine -> loudest bar %d (expected %d)\n", best, barOf (50.0));
    CHECK (best == barOf (50.0));
}

static void silenceGivesEmptyBarsCheck()
{
    const auto b = barsOf (std::vector<float> (SpectrumBars::kSize, 0.0f));
    bool allZero = true;
    for (float v : b) allZero = allZero && v == 0.0f;
    CHECK (allZero);
}

// ---- audio -> UI tap -----------------------------------------------------

static void tapCarriesHitsAndSamplesCheck()
{
    AnalysisTap tap;
    tap.prepare (kFs);
    const auto sig = kicks (4, 0.5, 0.9f, (int) (1.6 * kFs));   // ends inside the 4th kick
    for (size_t pos = 0; pos < sig.size(); pos += 512)
    {
        const int n = (int) std::min<size_t> (512, sig.size() - pos);
        tap.push (sig.data() + pos, sig.data() + pos, n);   // L == R
    }
    std::vector<Hit> hits;
    Hit h;
    while (tap.popHit (h)) hits.push_back (h);
    CHECK (hits.size() == 4);
    bool onTime = hits.size() == 4;
    for (size_t k = 0; k < hits.size() && k < 4; ++k)
        onTime = onTime && std::abs ((double) hits[k].samplePos - k * 0.5 * kFs) <= 0.002 * kFs;
    CHECK (onTime);
    CHECK (tap.sampleRate() == kFs);

    std::vector<float> snap (2048, -9.0f);
    const uint64_t count = tap.snapshot (snap.data(), 2048);
    CHECK (count == sig.size());
    bool same = true;
    for (int i = 0; i < 2048; ++i) same = same && snap[(size_t) i] == sig[sig.size() - 2048 + (size_t) i];
    CHECK (same);   // the latest samples, oldest first (mono = (L+R)/2 = L here)
}

// The editor re-reads the tap's ring buffer every tick. When the host stops
// calling processBlock (playback stopped in many DAWs) the buffer keeps the
// last audio, and the bars would freeze at their last height. InputActivity
// says when no new samples have arrived for a while: treat that as silence.
static void stalledInputCountsAsSilenceCheck()
{
    InputActivity a;
    CHECK (! a.isLive (0, 0.0));                    // nothing ever written: not live
    CHECK (a.isLive (512, 10.0));                   // samples arriving
    CHECK (a.isLive (1024, 20.0));
    CHECK (a.isLive (1024, 20.0 + InputActivity::kStallMs - 1.0));   // brief gap (one slow block): still live
    CHECK (! a.isLive (1024, 20.0 + InputActivity::kStallMs + 1.0)); // host stopped processing
    CHECK (! a.isLive (1024, 5000.0));
    CHECK (a.isLive (1536, 5010.0));                // audio resumes: live again at once
}

int main()
{
    kicksGiveOneHitEachCheck();
    sustainedToneNeverRetriggersCheck();
    harderHitIsStrongerCheck();
    silenceLevelIsZeroCheck();
    sineLandsInItsBarCheck();
    lowSineIsTheMaximumCheck();
    silenceGivesEmptyBarsCheck();
    tapCarriesHitsAndSamplesCheck();
    stalledInputCountsAsSilenceCheck();

    std::printf ("%d/%d checks passed\n", checks - failures, checks);
    return failures == 0 ? 0 : 1;
}
