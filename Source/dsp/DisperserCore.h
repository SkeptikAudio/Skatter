// Skatter - phase disperser by Skeptik Audio
// Copyright (C) 2026 Skeptik Audio
// SPDX-License-Identifier: AGPL-3.0-only
// Free and open source: see LICENSE for the full terms (no warranty).

// DisperserCore.h  --  Skeptik Audio (working title: Skatter)
//
// Clean-room all-pass "phase disperser" core. Header-only, no JUCE dependency,
// so it can be unit-tested outside the plugin and dropped into a JUCE
// AudioProcessor later.
//
// Written from first principles / published maths only:
//   * 2nd-order all-pass via a topology-preserving-transform (TPT) state
//     variable filter (A. Simper, "Linear Trapezoidal Integrated State
//     Variable Filter"; V. Zavalishin, "The Art of VA Filter Design").
//     allpass = x - 2 * k * bandpass,  k = 1/Q.
//   * Group delay of an analog 2nd-order all-pass and its bilinear mapping.
// No code from any third-party plugin or GPL/AGPL project is used.
//
// Tilt and Stretch (the user's own additions, not in Disperser) give every
// stage its own cutoff and repeat the set up to 4x in series; the layout
// maths lives in StageLayout.h.
//
// STATUS: base structure (N 2nd-order sections at one cutoff, Amount =
// number of sections, Pinch = Q) follows Kilohearts' public documentation and
// community measurements. The exact parameter LAW (Amount -> N, Pinch -> Q,
// range ends) is NOT public: see the calibration hooks marked CALIBRATE and
// use disperser_ir_analyzer.py on a trial copy to fill them in.

#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include "StageLayout.h"

namespace skeptik::dsp
{
constexpr double kPi = 3.14159265358979323846;

// ------------------------------------------------------------------ SVF ---
struct SvfCoeffs
{
    double a1 = 0, a2 = 0, a3 = 0, k = 1;
};

struct SvfState
{
    double ic1eq = 0.0, ic2eq = 0.0;
};

inline SvfCoeffs makeAllpassCoeffs (double cutoffHz, double q, double sampleRate) noexcept
{
    const double fc = std::clamp (cutoffHz, 5.0, 0.49 * sampleRate);
    const double g  = std::tan (kPi * fc / sampleRate);
    const double k  = 1.0 / q;
    const double a1 = 1.0 / (1.0 + g * (g + k));
    return { a1, g * a1, g * g * a1, k };
}

// One sample through one 2nd-order all-pass section (unity gain at all f).
inline double tickAllpass (SvfState& s, const SvfCoeffs& c, double v0) noexcept
{
    const double v3 = v0 - s.ic2eq;
    const double v1 = c.a1 * s.ic1eq + c.a2 * v3;
    const double v2 = s.ic2eq + c.a2 * s.ic1eq + c.a3 * v3;
    s.ic1eq = 2.0 * v1 - s.ic1eq;
    s.ic2eq = 2.0 * v2 - s.ic2eq;
    return v0 - 2.0 * c.k * v1;
}

// ------------------------------------------------------ display helper ---
// Exact DIGITAL group delay (seconds) of ONE section at frequency f, for a
// section prewarped so its cutoff lands exactly on f0 (what makeAllpassCoeffs
// builds). Multiply by the number of stages for the whole cascade. Use this
// for the GUI curve: the plain analog formula is >35% off above ~8 kHz.
inline double sectionGroupDelaySeconds (double f, double f0, double q, double sampleRate) noexcept
{
    const double fc  = std::clamp (f0, 5.0, 0.49 * sampleRate);
    const double tf  = std::tan (kPi * std::min (f, 0.4999 * sampleRate) / sampleRate);
    const double W   = 2.0 * sampleRate * tf;                                    // analog freq of f
    const double W0  = 2.0 * sampleRate * std::tan (kPi * fc / sampleRate);      // prewarped cutoff
    const double a   = W0 * W0 - W * W;
    const double b   = W * W0 / q;
    const double tauAnalog = 2.0 * (W0 / q) * (W0 * W0 + W * W) / (a * a + b * b);
    return tauAnalog * (1.0 + tf * tf);                                          // * dOmega/domega
}

// ------------------------------------------------------------- the core ---
// MaxStages = stages per SET (Amount's range, 32). The chain is 4 sets long
// (MaxChain = 128): Stretch runs the set up to 4x in series (StageLayout.h).
template <int MaxStages = 32, int MaxChannels = 2>
class DisperserCore
{
public:
    static constexpr int MaxChain = 4 * MaxStages;

    // CALIBRATE: measured ranges of the reference effect go here.
    struct Ranges
    {
        double minCutoffHz = 20.0, maxCutoffHz = 20000.0;
        double minQ        = 0.5;       // community report: lowest Pinch reads 0.5
        double maxQ        = 10.0;      // UNKNOWN - measure
    };

    void prepare (double sampleRate, double smoothingMs = 20.0)
    {
        fs = sampleRate;
        smoothCoef = 1.0 - std::exp (-1.0 / (0.001 * smoothingMs * fs));
        fadeStep   = 1.0 / std::max (1.0, 0.001 * smoothingMs * fs);
        reset();
    }

    void reset()
    {
        for (auto& ch : state)
            for (auto& s : ch)
                s = {};
        curLogF = tgtLogF;
        curLogQ = tgtLogQ;
        fromStages = toStages = tgtActive;
        fadePos = 1.0;
        moving = false;
        coeffsDirty = true;
    }

    // cutoffHz: Frequency. q: Pinch's Q (>= ~0.3). amountStages: stages per
    // set, 0..MaxStages; fractional values are ROUNDED to whole stages (see
    // process()). tiltPct / stretchPct: -100..100, laid out by StageLayout.h.
    // Cheap to call every block: the layout is only recomputed on change.
    void setTargets (double cutoffHz, double q, double amountStages, double tiltPct = 0.0, double stretchPct = 0.0) noexcept
    {
        tgtLogQ = std::log (std::clamp (q, 0.2, 50.0));
        const double f0 = std::clamp (cutoffHz, ranges.minCutoffHz, ranges.maxCutoffHz);
        const int n = int (std::lround (std::clamp (amountStages, 0.0, double (MaxStages))));
        if (n == lastN && f0 == lastF0 && tiltPct == lastTilt && stretchPct == lastStretch)
            return;
        lastN = n; lastF0 = f0; lastTilt = tiltPct; lastStretch = stretchPct;

        std::array<double, MaxChain> chain {};
        tgtActive = layout::chainFrequencies<MaxStages, MaxChain> (n, f0, tiltPct, stretchPct, chain);
        for (int j = 0; j < MaxChain; ++j)
            tgtLogF[(size_t) j] = std::log (std::clamp (chain[(size_t) j], ranges.minCutoffHz, ranges.maxCutoffHz));
    }

    // Normalised 0..1 helpers (mockup knob -> DSP). CALIBRATE both laws.
    static double amountFromNorm (double n) noexcept { return std::clamp (n, 0.0, 1.0) * MaxStages; }
    double qFromNorm (double n) const noexcept
    {
        return ranges.minQ * std::pow (ranges.maxQ / ranges.minQ, std::clamp (n, 0.0, 1.0));
    }

    // In-place. channels[c][i]. Same coefficients on every channel.
    template <typename Sample>
    void process (Sample* const* channels, int numChannels, int numSamples) noexcept
    {
        numChannels = std::min (numChannels, MaxChannels);

        for (int i = 0; i < numSamples; ++i)
        {
            stepSmoothing();
            stepStageFade();

            for (int c = 0; c < numChannels; ++c)
            {
                double x = double (channels[c][i]);
                double yFrom = x;           // output after `fromStages` stages
                double yTo   = x;           // output after `toStages` stages

                // All MaxChain stages always run (warm states => no click when
                // the tap moves, e.g. Stretch raising the active count);
                // ~128 x 12 flops / sample / ch.
                auto& st = state[size_t (c)];
                for (int s = 0; s < MaxChain; ++s)
                {
                    x = tickAllpass (st[size_t (s)], coeffs[size_t (s)], x);
                    if (s + 1 == fromStages) yFrom = x;
                    if (s + 1 == toStages)   yTo   = x;
                }

                // The active stage count is always WHOLE while it holds
                // still, so the cascade stays a true all-pass (flat magnitude).
                // A blend of two different stage counts is NOT flat: at the
                // cutoff one extra stage inverts the signal, so a 50/50 mix
                // cancels there completely (measured -55 dB; 12.8 stages would
                // sit -4.4 dB down). So the blend happens ONLY during a change
                // (Amount or Stretch): a short linear crossfade from the old
                // count to the new one, click-free, then flat again
                // (decision 2026-10-16).
                channels[c][i] = Sample (fadePos >= 1.0 ? yTo : yFrom + fadePos * (yTo - yFrom));
            }
        }
    }

    // GUI/tail: total group delay (s) of the target settings at frequency f
    // (sum over the active stages of the chain).
    double totalGroupDelaySeconds (double f) const noexcept
    {
        const double q = std::exp (tgtLogQ);
        double tau = 0.0;
        for (int j = 0; j < tgtActive; ++j)
            tau += sectionGroupDelaySeconds (f, std::exp (tgtLogF[(size_t) j]), q, fs);
        return tau;
    }

    Ranges ranges;

private:
    // Per-stage cutoffs (log Hz) and the shared Q glide toward their targets
    // (20 ms one-pole). While anything moves, coefficients are recomputed
    // every kCoeffInterval samples (one tan() per stage) -- smooth enough at
    // that rate, and it keeps a 128-stage glide cheap. Settled = no work.
    static constexpr int kCoeffInterval = 8;

    void stepSmoothing() noexcept
    {
        if (! moving && ! coeffsDirty)
        {
            bool changed = std::abs (tgtLogQ - curLogQ) > 1e-7;
            for (int j = 0; j < MaxChain && ! changed; ++j)
                changed = std::abs (tgtLogF[(size_t) j] - curLogF[(size_t) j]) > 1e-7;
            if (! changed) return;
            moving = true;
            coeffCountdown = 0;
        }

        if (moving)
        {
            double worst = std::abs (tgtLogQ - curLogQ);
            curLogQ += smoothCoef * (tgtLogQ - curLogQ);
            for (int j = 0; j < MaxChain; ++j)
            {
                const double d = tgtLogF[(size_t) j] - curLogF[(size_t) j];
                curLogF[(size_t) j] += smoothCoef * d;
                worst = std::max (worst, std::abs (d));
            }
            if (worst <= 1e-7)
            {
                curLogF = tgtLogF;
                curLogQ = tgtLogQ;
                moving = false;
                coeffsDirty = true;   // final, exact coefficients below
            }
        }

        if (coeffsDirty || (moving && --coeffCountdown <= 0))
        {
            const double q = std::exp (curLogQ);
            for (int j = 0; j < MaxChain; ++j)
                coeffs[(size_t) j] = makeAllpassCoeffs (std::exp (curLogF[(size_t) j]), q, fs);
            coeffsDirty = false;
            coeffCountdown = kCoeffInterval;
        }
    }

    // Starts a crossfade whenever the target active-stage count differs from
    // the one being faded to. A new target that arrives mid-fade waits for the
    // running fade to finish, then fades straight to the LATEST target (not
    // step by step), so a fast knob sweep lags by at most two fade times and
    // never jumps.
    void stepStageFade() noexcept
    {
        if (fadePos < 1.0)
            fadePos = std::min (1.0, fadePos + fadeStep);
        else if (tgtActive != toStages)
        {
            fromStages = toStages;
            toStages = tgtActive;
            fadePos = fadeStep;
        }
    }

    static std::array<double, MaxChain> makeFilled (double v) noexcept
    {
        std::array<double, MaxChain> a {};
        a.fill (v);
        return a;
    }

    double fs = 44100.0, smoothCoef = 0.01;
    std::array<double, MaxChain> tgtLogF = makeFilled (std::log (250.0));
    std::array<double, MaxChain> curLogF = tgtLogF;
    double tgtLogQ = std::log (0.7), curLogQ = tgtLogQ;
    int    tgtActive = 0;                     // active stages the targets ask for
    int    lastN = -1;                        // setTargets' change detection
    double lastF0 = 0.0, lastTilt = 0.0, lastStretch = 0.0;
    int    fromStages = 0, toStages = 0;      // stage counts being crossfaded
    double fadePos = 1.0, fadeStep = 0.001;   // 1 = settled on toStages
    bool   coeffsDirty = true, moving = false;
    int    coeffCountdown = 0;
    std::array<SvfCoeffs, MaxChain> coeffs {};
    std::array<std::array<SvfState, MaxChain>, MaxChannels> state {};
};

} // namespace skeptik::dsp
