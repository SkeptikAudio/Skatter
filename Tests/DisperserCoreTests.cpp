// Skatter - phase disperser by Skeptik Audio
// Copyright (C) 2026 Skeptik Audio
// SPDX-License-Identifier: AGPL-3.0-only
// Free and open source: see LICENSE for the full terms (no warranty).

// Regression suite for Source/dsp/DisperserCore.h -- the pure all-pass
// cascade, tested in isolation (no plugin, no DAW). Checks: flat magnitude, group delay matching the exact digital formula,
// Amount = 0 being a perfect passthrough. Amount snaps to whole stages while
// held (stays flat) and crossfades only while the stage count changes
// (decision 2026-10-16).
#include "../Source/dsp/DisperserCore.h"
#include "../Source/dsp/StageLayout.h"
#include <complex>
#include <cstdio>
#include <vector>

using namespace skeptik::dsp;

static int checks = 0;
static int failures = 0;

#define CHECK(cond) do { \
    ++checks; \
    if (!(cond)) { ++failures; std::printf ("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
} while (0)

// Impulse response of a freshly prepared core (mono) with the given settings.
static std::vector<double> impulseResponse (double fs, double cutoff, double q, double amount, int length,
                                            double tilt = 0.0, double stretch = 0.0)
{
    DisperserCore<> core;
    core.setTargets (cutoff, q, amount, tilt, stretch);
    core.prepare (fs);              // reset() snaps the smoothed values to the targets
    std::vector<double> h ((size_t) length, 0.0);
    h[0] = 1.0;
    double* ch[] = { h.data() };
    core.process (ch, 1, length);
    return h;
}

// Frequency response of an impulse response at f (plain DFT sum).
static std::complex<double> responseAt (const std::vector<double>& h, double f, double fs)
{
    const double w = 2.0 * kPi * f / fs;
    std::complex<double> sum = 0.0;
    for (size_t n = 0; n < h.size(); ++n)
        sum += h[n] * std::polar (1.0, -w * (double) n);
    return sum;
}

static double magDb (std::complex<double> z) { return 20.0 * std::log10 (std::abs (z)); }

// Measured group delay (s) at f: minus the phase slope, from two nearby bins.
static double measuredGroupDelay (const std::vector<double>& h, double f, double fs)
{
    const double df = f * 1.0e-4;
    const auto a = responseAt (h, f - df, fs), b = responseAt (h, f + df, fs);
    double dphi = std::arg (b) - std::arg (a);
    while (dphi >  kPi) dphi -= 2.0 * kPi;
    while (dphi < -kPi) dphi += 2.0 * kPi;
    return -dphi / (2.0 * kPi * 2.0 * df);
}

static const double kProbeFreqs[] = { 30, 60, 100, 180, 250, 400, 700, 1000, 2000, 4000, 8000, 12000, 16000, 20000 };

static void flatMagnitudeCheck()
{
    struct Case { double fs, f0, q, n; };
    const Case cases[] = { { 48000, 250, 1.43, 13 }, { 44100, 1000, 0.5, 32 }, { 96000, 80, 3.0, 20 }, { 48000, 5000, 10.0, 32 } };
    double worst = 0.0;
    for (const auto& c : cases)
    {
        const auto h = impulseResponse (c.fs, c.f0, c.q, c.n, (int) (c.fs * 2.0));
        for (double f : kProbeFreqs)
            if (f < 0.5 * c.fs)
                worst = std::max (worst, std::abs (magDb (responseAt (h, f, c.fs))));
    }
    std::printf ("flatness: worst deviation %.2e dB over all cases\n", worst);
    CHECK (worst < 1.0e-6);
}

static void groupDelayMatchesFormulaCheck()
{
    const double fs = 48000, f0 = 250, q = 1.43, n = 13;
    const auto h = impulseResponse (fs, f0, q, n, (int) (fs * 2.0));
    double worstRel = 0.0;
    for (double f : kProbeFreqs)
    {
        const double expected = n * sectionGroupDelaySeconds (f, f0, q, fs);
        const double measured = measuredGroupDelay (h, f, fs);
        worstRel = std::max (worstRel, std::abs (measured - expected) / expected);
    }
    std::printf ("group delay: worst relative error vs exact formula %.2e\n", worstRel);
    CHECK (worstRel < 1.0e-3);

    // The core's own GUI helper agrees with the per-section formula x N.
    DisperserCore<> core;
    core.setTargets (f0, q, n);
    core.prepare (fs);
    CHECK (std::abs (core.totalGroupDelaySeconds (1000.0) - n * sectionGroupDelaySeconds (1000.0, f0, q, fs)) < 1e-12);
}

static void highFrequencyWarpingCheck()
{
    // The reason the exact digital formula is used: at the top end the analog
    // textbook formula is far off (+35% at 10 kHz). At low f the
    // two must agree.
    auto analog = [] (double f, double f0, double q)
    {
        const double w = 2 * kPi * f, w0 = 2 * kPi * f0, a = w0 * w0 - w * w, b = w * w0 / q;
        return 2 * (w0 / q) * (w0 * w0 + w * w) / (a * a + b * b);
    };
    const double fs = 48000;
    CHECK (std::abs (sectionGroupDelaySeconds (100, 250, 1.43, fs) / analog (100, 250, 1.43) - 1.0) < 1e-3);
    // cutoff AT 10 kHz, measured there: exact ratio 1.355
    CHECK (std::abs (sectionGroupDelaySeconds (10000, 10000, 1.43, fs) / analog (10000, 10000, 1.43) - 1.355) < 0.01);
}

static void amountZeroIsPassthroughCheck()
{
    const auto h = impulseResponse (48000, 250, 1.43, 0.0, 4800);
    bool exact = h[0] == 1.0;
    for (size_t i = 1; i < h.size(); ++i) exact = exact && h[i] == 0.0;
    CHECK (exact);
}

static void fractionalAmountSnapsToWholeStagesCheck()
{
    // A held fractional Amount is ROUNDED to whole stages (decision
    // 2026-10-16), so the cascade stays perfectly flat -- a blend of two
    // stage counts would notch at the cutoff (-4.4 dB at 12.8 stages, total
    // cancellation at x.5). 12.8 -> 13 stages, 6.5 -> 7, 6.4 -> 6.
    const double fs = 48000;
    double worst = 0.0;
    for (double amount : { 12.8, 6.5, 6.4 })
    {
        const auto h = impulseResponse (fs, 250, 0.5, amount, (int) (fs * 3.0));
        for (double f = 20; f < 20000; f *= 1.01)
            worst = std::max (worst, std::abs (magDb (responseAt (h, f, fs))));
        const double stages = std::round (amount);
        const double tau = measuredGroupDelay (h, 1000.0, fs);
        CHECK (std::abs (tau / (stages * sectionGroupDelaySeconds (1000.0, 250, 0.5, fs)) - 1.0) < 1e-3);
    }
    std::printf ("held fractional Amount: worst magnitude deviation %.2e dB (snapped to whole stages)\n", worst);
    CHECK (worst < 1.0e-6);

    DisperserCore<> core;
    core.setTargets (250, 1.43, 12.8);
    core.prepare (fs);
    CHECK (std::abs (core.totalGroupDelaySeconds (1000.0) - 13.0 * sectionGroupDelaySeconds (1000.0, 250, 1.43, fs)) < 1e-12);
}

static void stageChangeCrossfadesCheck()
{
    // Changing the stage count mid-signal crossfades over ~20 ms (no jump),
    // then the output is EXACTLY the new stage count's output -- every stage
    // always runs, so the new tap's history is already warm.
    const double fs = 48000;
    const int n = 9600, switchAt = 4800, fadeLen = (int) (0.020 * fs);
    std::vector<double> sig ((size_t) n);
    for (int i = 0; i < n; ++i) sig[(size_t) i] = ((i * 7919) % 2000) / 1000.0 - 1.0;

    auto run = [&] (double amountBefore, double amountAfter)
    {
        DisperserCore<> core;
        core.setTargets (250, 1.43, amountBefore);
        core.prepare (fs);
        auto buf = sig;
        double* ch[] = { buf.data() };
        core.process (ch, 1, switchAt);
        core.setTargets (250, 1.43, amountAfter);
        double* ch2[] = { buf.data() + switchAt };
        core.process (ch2, 1, n - switchAt);
        return buf;
    };
    const auto out = run (5, 6), ref5 = run (5, 5), ref6 = run (6, 6);

    // First sample after the switch is still (almost) all 5-stage signal...
    CHECK (std::abs (out[(size_t) switchAt] - ref5[(size_t) switchAt]) <= std::abs (ref6[(size_t) switchAt] - ref5[(size_t) switchAt]) * 0.01 + 1e-12);
    // ...every sample during the fade lies between the two stage counts' outputs...
    bool between = true;
    for (int i = switchAt; i < switchAt + fadeLen; ++i)
    {
        const double lo = std::min (ref5[(size_t) i], ref6[(size_t) i]) - 1e-12, hi = std::max (ref5[(size_t) i], ref6[(size_t) i]) + 1e-12;
        between = between && out[(size_t) i] >= lo && out[(size_t) i] <= hi;
    }
    CHECK (between);
    // ...and once the fade is over it is exactly the 6-stage output.
    bool exact = true;
    for (int i = switchAt + fadeLen + 2; i < n; ++i) exact = exact && out[(size_t) i] == ref6[(size_t) i];
    CHECK (exact);
}

// ---- Tilt + Stretch (the user's own additions) -----------------------------

// Exact expected total group delay of the chain StageLayout describes.
static double expectedChainDelay (double f, double f0, double q, int n, double tilt, double stretch, double fs)
{
    std::array<double, 128> c {};
    const int m = skeptik::dsp::layout::chainFrequencies<32, 128> (n, f0, tilt, stretch, c);
    double tau = 0.0;
    for (int j = 0; j < m; ++j) tau += sectionGroupDelaySeconds (f, c[(size_t) j], q, fs);
    return tau;
}

static void tiltedChainMatchesLayoutCheck()
{
    // The cascade's measured delay equals the sum over exactly the stages
    // StageLayout lists -- i.e. the core really runs per-stage cutoffs.
    const double fs = 48000;
    double worstRel = 0.0;
    for (double tilt : { -60.0, 45.0, 100.0 })
    {
        const auto h = impulseResponse (fs, 300, 2.0, 13, (int) (fs * 3.0), tilt, 0.0);
        for (double f : kProbeFreqs)
        {
            const double expected = expectedChainDelay (f, 300, 2.0, 13, tilt, 0.0, fs);
            worstRel = std::max (worstRel, std::abs (measuredGroupDelay (h, f, fs) - expected) / expected);
        }
    }
    std::printf ("tilt: worst relative delay error vs layout %.2e\n", worstRel);
    CHECK (worstRel < 1.0e-3);
}

static void stretchDoublesDelayCheck()
{
    // Stretch 2x (+50) = the same stage set twice: delay exactly doubles at
    // every frequency, same shape, same Tilt bias.
    const double fs = 48000;
    const auto h1 = impulseResponse (fs, 300, 4.0, 13, (int) (fs * 3.0), -60.0, 0.0);
    const auto h2 = impulseResponse (fs, 300, 4.0, 13, (int) (fs * 3.0), -60.0, 50.0);
    double worst = 0.0;
    for (double f : kProbeFreqs)
        worst = std::max (worst, std::abs (measuredGroupDelay (h2, f, fs) / measuredGroupDelay (h1, f, fs) - 2.0));
    std::printf ("stretch 2x: worst deviation of delay ratio from 2.0: %.2e\n", worst);
    CHECK (worst < 2.0e-3);

    // 4x uses the full 128-stage chain.
    const auto h4 = impulseResponse (fs, 300, 4.0, 32, (int) (fs * 3.0), 0.0, 100.0);
    CHECK (std::abs (measuredGroupDelay (h4, 1000.0, fs) / (128.0 * sectionGroupDelaySeconds (1000.0, 300, 4.0, fs)) - 1.0) < 1.0e-3);
}

static void tiltStretchStayFlatCheck()
{
    const double fs = 48000;
    double worst = 0.0;
    for (double tilt : { -100.0, -30.0, 70.0 })
        for (double stretch : { -100.0, -13.0, 33.0, 100.0 })
        {
            const auto h = impulseResponse (fs, 250, 3.0, 21, (int) (fs * 3.0), tilt, stretch);
            for (double f : kProbeFreqs)
                worst = std::max (worst, std::abs (magDb (responseAt (h, f, fs))));
        }
    std::printf ("tilt/stretch combos: worst magnitude deviation %.2e dB\n", worst);
    CHECK (worst < 1.0e-6);
}

static void totalGroupDelayHelperCheck()
{
    DisperserCore<> core;
    core.setTargets (250, 1.43, 13, 40.0, -20.0);
    core.prepare (48000);
    CHECK (std::abs (core.totalGroupDelaySeconds (700.0) / expectedChainDelay (700.0, 250, 1.43, 13, 40.0, -20.0, 48000) - 1.0) < 1e-12);
}

static void stretchChangeCrossfadesCheck()
{
    // Changing Stretch only changes how many stages are active (the cutoffs
    // stay put), so it uses the stage-count crossfade and then is EXACTLY
    // the new setting's output.
    const double fs = 48000;
    const int n = 9600, switchAt = 4800, fadeLen = (int) (0.020 * fs);
    std::vector<double> sig ((size_t) n);
    for (int i = 0; i < n; ++i) sig[(size_t) i] = ((i * 7919) % 2000) / 1000.0 - 1.0;
    auto run = [&] (double stretchBefore, double stretchAfter)
    {
        DisperserCore<> core;
        core.setTargets (250, 1.43, 13, -40.0, stretchBefore);
        core.prepare (fs);
        auto buf = sig;
        double* ch[] = { buf.data() };
        core.process (ch, 1, switchAt);
        core.setTargets (250, 1.43, 13, -40.0, stretchAfter);
        double* ch2[] = { buf.data() + switchAt };
        core.process (ch2, 1, n - switchAt);
        return buf;
    };
    const auto out = run (0.0, 50.0), ref = run (50.0, 50.0);
    bool differsDuringFade = false, exactAfter = true;
    for (int i = switchAt; i < switchAt + fadeLen; ++i) differsDuringFade = differsDuringFade || out[(size_t) i] != ref[(size_t) i];
    for (int i = switchAt + fadeLen + 2; i < n; ++i) exactAfter = exactAfter && out[(size_t) i] == ref[(size_t) i];
    CHECK (differsDuringFade);
    CHECK (exactAfter);
}

static void tiltMovesSmoothlyCheck()
{
    // Sweeping Tilt while audio runs (cutoffs glide) never blows up or clicks hard.
    const double fs = 48000;
    DisperserCore<> core;
    core.setTargets (250, 4.0, 20, -100.0, 0.0);
    core.prepare (fs);
    std::vector<double> buf (256);
    double prev = 0.0, worstStep = 0.0, peak = 0.0;
    for (int block = 0; block < 400; ++block)
    {
        for (size_t i = 0; i < buf.size(); ++i)
            buf[i] = 0.5 * std::sin (2.0 * kPi * 220.0 * (double) (block * 256 + (int) i) / fs);
        core.setTargets (250, 4.0, 20, block % 100 < 50 ? 100.0 : -100.0, 0.0);
        double* ch[] = { buf.data() };
        core.process (ch, 1, (int) buf.size());
        for (double s : buf) { worstStep = std::max (worstStep, std::abs (s - prev)); prev = s; peak = std::max (peak, std::abs (s)); }
    }
    const double natural = 0.5 * 2.0 * kPi * 220.0 / fs;
    std::printf ("tilt sweeps: max step %.4f (sine's own %.4f), peak %.3f\n", worstStep, natural, peak);
    CHECK (std::isfinite (peak) && peak < 3.0);
    CHECK (worstStep < 8.0 * natural);
}

static void smoothingStaysStableCheck()
{
    // Big parameter jumps mid-signal (smoothed internally) never blow up.
    DisperserCore<> core;
    core.setTargets (250, 1.43, 13);
    core.prepare (44100);
    std::vector<double> buf (44100);
    double peak = 0.0;
    for (int block = 0; block < 40; ++block)
    {
        for (size_t i = 0; i < buf.size() / 40; ++i)
            buf[i] = ((block * 977 + (int) i * 131) % 200) / 100.0 - 1.0;   // deterministic noise-ish
        core.setTargets (block % 2 ? 20.0 : 20000.0, block % 3 ? 0.5 : 10.0, block % 2 ? 32.0 : 0.5);
        double* ch[] = { buf.data() };
        core.process (ch, 1, (int) buf.size() / 40);
        for (size_t i = 0; i < buf.size() / 40; ++i) peak = std::max (peak, std::abs (buf[i]));
    }
    CHECK (std::isfinite (peak) && peak < 50.0);
}

int main()
{
    flatMagnitudeCheck();
    groupDelayMatchesFormulaCheck();
    highFrequencyWarpingCheck();
    amountZeroIsPassthroughCheck();
    fractionalAmountSnapsToWholeStagesCheck();
    stageChangeCrossfadesCheck();
    smoothingStaysStableCheck();
    tiltedChainMatchesLayoutCheck();
    stretchDoublesDelayCheck();
    tiltStretchStayFlatCheck();
    totalGroupDelayHelperCheck();
    stretchChangeCrossfadesCheck();
    tiltMovesSmoothlyCheck();

    std::printf ("%d/%d checks passed\n", checks - failures, checks);
    return failures == 0 ? 0 : 1;
}
