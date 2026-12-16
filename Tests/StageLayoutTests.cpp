// Skatter - phase disperser by Skeptik Audio
// Copyright (C) 2026 Skeptik Audio
// SPDX-License-Identifier: AGPL-3.0-only
// Free and open source: see LICENSE for the full terms (no warranty).

// Tests for Source/dsp/StageLayout.h -- the pure maths that turns Amount,
// Frequency, Tilt and Stretch into the list of all-pass stage cutoffs.
// Ported 1:1 from the mockup's JS (stageFreqs(), stretchMultOf()), so the
// expected values here are re-derived independently from those formulas.
//
//   StageLayoutTests                 run the checks
//   StageLayoutTests --dump-layout   print the C++ layout for a grid of
//                                    settings as JSON (used by
//                                    Tests/stage_layout_parity.js to prove the
//                                    page's JS computes exactly the same stages)
#include "../Source/dsp/StageLayout.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace skeptik::dsp::layout;

static int checks = 0;
static int failures = 0;

#define CHECK(cond) do { \
    ++checks; \
    if (!(cond)) { ++failures; std::printf ("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
} while (0)

#define CHECK_NEAR(a, b, eps) CHECK(std::abs((double)(a) - (double)(b)) < (eps))

constexpr int kSet = 32, kChain = 128;

static void stretchMultiplierCheck()
{
    // 0 -> 1x, -100 -> 0.25x, +100 -> 4x, +-50 -> 2x / 0.5x (2^(s/50)).
    CHECK_NEAR (stretchMultiplier (0.0), 1.0, 1e-12);
    CHECK_NEAR (stretchMultiplier (-100.0), 0.25, 1e-12);
    CHECK_NEAR (stretchMultiplier (100.0), 4.0, 1e-12);
    CHECK_NEAR (stretchMultiplier (50.0), 2.0, 1e-12);
    CHECK_NEAR (stretchMultiplier (-50.0), 0.5, 1e-12);
}

static void tiltSpreadCheck()
{
    // |tilt| sets the spread: 0 -> 0 octaves, +-100 -> 3 octaves.
    CHECK_NEAR (tiltSpreadOctaves (0.0), 0.0, 1e-12);
    CHECK_NEAR (tiltSpreadOctaves (100.0), 3.0, 1e-12);
    CHECK_NEAR (tiltSpreadOctaves (-100.0), 3.0, 1e-12);
    CHECK_NEAR (tiltSpreadOctaves (-30.0), 0.9, 1e-12);
}

// Independent re-derivation of the mockup's stageFreqs().
static double expectedSetFreq (int i, int n, double f0, double tilt)
{
    const double spread = std::abs (tilt) / 100.0 * 3.0;
    if (spread <= 1e-6) return f0;
    const double gamma = std::pow (2.0, -(tilt / 100.0) * 2.0);
    const double p = n == 1 ? 0.5 : (double) i / (double) (n - 1);
    return f0 * std::pow (2.0, -spread / 2.0 + spread * std::pow (p, gamma));
}

static void setFrequenciesCheck()
{
    double f[kSet] {};
    setFrequencies (13, 250.0, 0.0, f);
    bool allF0 = true;
    for (int i = 0; i < 13; ++i) allF0 = allF0 && f[i] == 250.0;
    CHECK (allF0);   // Tilt 0 = every stage on Frequency (stock Disperser)

    double worst = 0.0;
    for (double tilt : { -100.0, -60.0, -1.5, 30.0, 100.0 })
        for (int n : { 1, 2, 7, 13, 32 })
        {
            setFrequencies (n, 400.0, tilt, f);
            for (int i = 0; i < n; ++i)
                worst = std::max (worst, std::abs (f[i] / expectedSetFreq (i, n, 400.0, tilt) - 1.0));
        }
    CHECK (worst < 1e-12);

    // Positive tilt clusters toward the highs: the median stage sits above f0.
    setFrequencies (13, 400.0, 60.0, f);
    CHECK (f[6] > 400.0);
    setFrequencies (13, 400.0, -60.0, f);
    CHECK (f[6] < 400.0);
}

static void prefixOrderCheck()
{
    // Greedy farthest-point order: start at the centre, then always the
    // unused stage farthest from every stage already chosen (ties -> lowest
    // index). Any prefix of it is spread evenly over the set.
    int o[kSet] {};
    prefixOrder (5, o);
    CHECK (o[0] == 2 && o[1] == 0 && o[2] == 4 && o[3] == 1 && o[4] == 3);
    prefixOrder (1, o);
    CHECK (o[0] == 0);
    prefixOrder (4, o);
    CHECK (o[0] == 1 && o[1] == 3 && o[2] == 0 && o[3] == 2);

    bool allPermutations = true;
    for (int n = 1; n <= kSet; ++n)
    {
        prefixOrder (n, o);
        std::vector<int> seen ((size_t) n, 0);
        for (int i = 0; i < n; ++i)
            if (o[i] >= 0 && o[i] < n) ++seen[(size_t) o[i]];
        for (int s : seen) allPermutations = allPermutations && s == 1;
    }
    CHECK (allPermutations);
}

static void activeStageCountCheck()
{
    CHECK (activeStageCount (13, 0.0) == 13);     // 1x
    CHECK (activeStageCount (13, 50.0) == 26);    // 2x
    CHECK (activeStageCount (13, 100.0) == 52);   // 4x
    CHECK (activeStageCount (32, 100.0) == 128);  // the longest chain
    CHECK (activeStageCount (13, -50.0) == 7);    // 0.5x: 6.5 -> 7
    CHECK (activeStageCount (13, -100.0) == 3);   // 0.25x: 3.25 -> 3
    CHECK (activeStageCount (1, -100.0) == 1);    // never below one stage while Amount > 0
    CHECK (activeStageCount (0, 100.0) == 0);     // Amount 0 stays a passthrough
}

static void chainIsRepeatedSetCheck()
{
    // Whole multiples are EXACTLY the set repeated (Stretch = "same race,
    // k times"): at 2x, stages N..2N-1 repeat stages 0..N-1.
    std::array<double, kChain> c {};
    const int m = chainFrequencies<kSet, kChain> (13, 250.0, -60.0, 50.0, c);
    CHECK (m == 26);
    bool repeats = true;
    for (int j = 0; j < 13; ++j) repeats = repeats && c[(size_t) j] == c[(size_t) (j + 13)];
    CHECK (repeats);

    // ...and the first N are the set itself, in prefix order.
    double f[kSet] {};
    int o[kSet] {};
    setFrequencies (13, 250.0, -60.0, f);
    prefixOrder (13, o);
    bool ordered = true;
    for (int j = 0; j < 13; ++j) ordered = ordered && c[(size_t) j] == f[o[j]];
    CHECK (ordered);

    // Below 1x: the active prefix is an evenly spread subset of the set.
    const int half = chainFrequencies<kSet, kChain> (13, 250.0, -60.0, -50.0, c);
    CHECK (half == 7);
    CHECK (c[0] == f[6] && c[1] == f[0] && c[2] == f[12]);   // centre, then both ends
}

static void dumpLayout()
{
    std::printf ("[");
    bool first = true;
    for (int n : { 0, 1, 2, 5, 13, 32 })
        for (double tilt : { -100.0, -37.0, 0.0, 12.5, 100.0 })
            for (double stretch : { -100.0, -50.0, -13.0, 0.0, 33.0, 100.0 })
            {
                std::array<double, kChain> c {};
                const int m = chainFrequencies<kSet, kChain> (n, 250.0, tilt, stretch, c);
                std::printf ("%s{\"n\":%d,\"tilt\":%g,\"stretch\":%g,\"freqs\":[", first ? "" : ",", n, tilt, stretch);
                for (int j = 0; j < m; ++j) std::printf ("%s%.17g", j ? "," : "", c[(size_t) j]);
                std::printf ("]}");
                first = false;
            }
    std::printf ("]\n");
}

int main (int argc, char** argv)
{
    if (argc > 1 && std::strcmp (argv[1], "--dump-layout") == 0) { dumpLayout(); return 0; }

    stretchMultiplierCheck();
    tiltSpreadCheck();
    setFrequenciesCheck();
    prefixOrderCheck();
    activeStageCountCheck();
    chainIsRepeatedSetCheck();

    std::printf ("%d/%d checks passed\n", checks - failures, checks);
    return failures == 0 ? 0 : 1;
}
