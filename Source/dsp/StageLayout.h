// Skatter - phase disperser by Skeptik Audio
// Copyright (C) 2026 Skeptik Audio
// SPDX-License-Identifier: AGPL-3.0-only
// Free and open source: see LICENSE for the full terms (no warranty).

// StageLayout.h  --  Skeptik Audio / Skatter
//
// Pure maths (no JUCE, no state): turns Amount, Frequency, Tilt and Stretch
// into the list of cutoff frequencies for the all-pass chain in
// DisperserCore.h. A 1:1 port of the mockup's JS (stageFreqs(),
// stretchMultOf() in Source/ui/public/index.html); the page computes the very
// same list to draw its curve, and Tests/stage_layout_parity.js proves the
// two agree.
//
// Tilt  -- the user's own addition. |tilt| spreads the stages over up to 3
//          octaves around Frequency; its sign warps them toward the highs (+)
//          or lows (-). Tilt 0 puts every stage on Frequency (stock Disperser).
// Stretch -- the user's own addition: a pure time multiplier (0.25x..4x).
//          A 2nd-order all-pass's delay can't be scaled by 1.7, so Stretch
//          runs the same stage set k times in series (decision 2026-10-16):
//          whole multiples are exactly the set repeated. In-between and
//          below-1x values use part of a set; the set's stages are ORDERED so
//          that any first-m of them are spread evenly over it (greedy
//          farthest-point), so a partial set keeps the curve's shape as well
//          as m stages can, and changing Stretch only changes how many stages
//          are active -- the cutoffs never move, so the core's stage-count
//          crossfade handles it click-free.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>

namespace skeptik::dsp::layout
{
// 2^(s/50): -100 -> 0.25x, 0 -> 1x, +100 -> 4x.
inline double stretchMultiplier (double stretchPct) noexcept
{
    return std::pow (2.0, std::clamp (stretchPct, -100.0, 100.0) / 100.0 * 2.0);
}

// |tilt| -> spread in octaves: 0 -> 0, +-100 -> 3.
inline double tiltSpreadOctaves (double tiltPct) noexcept
{
    return std::abs (std::clamp (tiltPct, -100.0, 100.0)) / 100.0 * 3.0;
}

// Cutoffs of ONE set of n stages (the mockup's stageFreqs()). out[0..n-1].
inline void setFrequencies (int n, double f0, double tiltPct, double* out) noexcept
{
    const double spread = tiltSpreadOctaves (tiltPct);
    if (spread <= 1e-6)
    {
        for (int i = 0; i < n; ++i) out[i] = f0;
        return;
    }
    const double gamma = std::pow (2.0, -(std::clamp (tiltPct, -100.0, 100.0) / 100.0) * 2.0);
    for (int i = 0; i < n; ++i)
    {
        const double p = n == 1 ? 0.5 : (double) i / (double) (n - 1);
        out[i] = f0 * std::pow (2.0, -spread / 2.0 + spread * std::pow (p, gamma));
    }
}

// Order in which a set's stages are used: the centre stage first, then
// always the unused stage farthest from all stages already chosen (ties ->
// lowest index). out[0..n-1] is a permutation of 0..n-1.
inline void prefixOrder (int n, int* out) noexcept
{
    if (n <= 0) return;
    bool used[64] = {};
    out[0] = (n - 1) / 2;
    used[out[0]] = true;
    for (int k = 1; k < n; ++k)
    {
        int best = -1, bestDist = -1;
        for (int i = 0; i < n; ++i)
        {
            if (used[i]) continue;
            int d = n;
            for (int c = 0; c < k; ++c) d = std::min (d, std::abs (i - out[c]));
            if (d > bestDist) { bestDist = d; best = i; }
        }
        out[k] = best;
        used[best] = true;
    }
}

// Active stages for n stages per set at this Stretch: round(n x k), at least
// one while n > 0 (so a tiny Amount never vanishes at low Stretch).
inline int activeStageCount (int n, double stretchPct) noexcept
{
    if (n <= 0) return 0;
    return std::max (1, (int) std::lround ((double) n * stretchMultiplier (stretchPct)));
}

// The whole chain: stage j uses set stage order[j mod n], so the chain is the
// set repeated in prefix order. All MaxChain entries are filled (inactive
// stages keep running so their states are warm); returns the active count.
template <int MaxSetStages, int MaxChain>
inline int chainFrequencies (int n, double f0, double tiltPct, double stretchPct,
                             std::array<double, MaxChain>& out) noexcept
{
    static_assert (MaxSetStages <= 64, "prefixOrder's scratch is sized for 64");
    n = std::clamp (n, 0, MaxSetStages);
    if (n == 0)
    {
        out.fill (f0);
        return 0;
    }
    double f[MaxSetStages] {};
    int order[MaxSetStages] {};
    setFrequencies (n, f0, tiltPct, f);
    prefixOrder (n, order);
    for (int j = 0; j < MaxChain; ++j)
        out[(size_t) j] = f[order[j % n]];
    return std::min (activeStageCount (n, stretchPct), MaxChain);
}
} // namespace skeptik::dsp::layout
