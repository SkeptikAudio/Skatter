// Skatter - phase disperser by Skeptik Audio
// Copyright (C) 2026 Skeptik Audio
// SPDX-License-Identifier: AGPL-3.0-only
// Free and open source: see LICENSE for the full terms (no warranty).

// InputAnalysis.h  --  Skeptik Audio / Skatter
//
// Analysis of the INPUT signal for the display only (it never touches the
// audio): hit detection for the dispersion glow, the 72 spectrum bars, and a
// lock-free tap that carries both from the audio thread to the editor.
// JUCE-free so it can be unit-tested on its own (Tests/InputAnalysisTests.cpp).
#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace skeptik::dsp::analysis
{
// A detected hit: where it started (in samples since prepare) and how hard
// it was (0..1).
struct Hit { int64_t samplePos = 0; float strength = 0.0f; };

// 0..1 loudness scale shared by hit strength and level: -40 dBFS -> 0, 0 dBFS -> 1.
inline float strengthFromAmplitude (double v) noexcept
{
    const double db = 20.0 * std::log10 (std::max (v, 1.0e-6));
    return (float) std::clamp ((db + 40.0) / 40.0, 0.0, 1.0);
}

// ------------------------------------------------------- onset detector ---
// A hit = a sudden jump in loudness: a fast envelope (0.5 ms attack, 30 ms
// release) rising to more than 2x a slow one (150 ms), above a -40 dBFS
// floor, at least 50 ms after the previous hit. The hit is reported once its
// peak is known (20 ms after the onset) but keeps its exact onset position.
// It re-arms only once the fast envelope has fallen back near the slow one,
// so a sustained tone (fast stays above slow) never re-triggers, while a
// kick (decays fast) re-arms well before the next one.
class OnsetDetector
{
public:
    void prepare (double sampleRate) noexcept
    {
        fs = sampleRate;
        fastAttack  = coef (0.0005);
        fastRelease = coef (0.030);
        slowCoef    = coef (0.150);
        levelCoef   = coef (0.300);
        minGap      = (int64_t) (0.050 * fs);
        peakWindow  = (int64_t) (0.020 * fs);
        reset();
    }

    void reset() noexcept
    {
        fast = slow = lvl = peak = 0.0;
        armed = true;
        pending = false;
        pos = onsetPos = 0;
        sinceHit = minGap;
        hit = {};
    }

    // One mono sample. Returns true when a hit has just been completed; its
    // onset position and strength are then in lastHit().
    bool process (float x) noexcept
    {
        const double a = std::abs ((double) x);
        fast += (a > fast ? fastAttack : fastRelease) * (a - fast);
        slow += slowCoef * (a - slow);
        lvl  += levelCoef * (a - lvl);

        bool done = false;
        if (pending)
        {
            peak = std::max (peak, fast);
            if (pos - onsetPos >= peakWindow)
            {
                pending = false;
                hit = { onsetPos, strengthFromAmplitude (peak) };
                done = true;
            }
        }
        else if (armed && sinceHit >= minGap && fast > kFloor && fast > kTriggerRatio * slow)
        {
            pending = true;
            armed = false;
            onsetPos = pos;
            peak = fast;
            sinceHit = 0;
        }
        if (! armed && ! pending && fast < kRearmRatio * slow)
            armed = true;

        ++pos;
        ++sinceHit;
        return done;
    }

    Hit lastHit() const noexcept { return hit; }

    // Smoothed input loudness (300 ms), 0..1 on the same scale as strength.
    float level() const noexcept { return strengthFromAmplitude (lvl); }

private:
    static constexpr double kFloor = 0.01, kTriggerRatio = 2.0, kRearmRatio = 1.2;

    double coef (double seconds) const noexcept { return 1.0 - std::exp (-1.0 / (seconds * fs)); }

    double fs = 48000.0;
    double fastAttack = 0.0, fastRelease = 0.0, slowCoef = 0.0, levelCoef = 0.0;
    double fast = 0.0, slow = 0.0, lvl = 0.0, peak = 0.0;
    bool armed = true, pending = false;
    int64_t pos = 0, onsetPos = 0, sinceHit = 0, minGap = 2400, peakWindow = 960;
    Hit hit;
};
// ------------------------------------------------------- spectrum bars ---
// The latest 2048 input samples -> 72 bars on the display's own axis
// (20 Hz-20 kHz, logarithmic: bar i spans 20*1000^(i/72)..20*1000^((i+1)/72)).
// Hann window + radix-2 FFT; each bar = the strongest bin inside it (or, for
// the narrow low bars that contain no bin, the spectrum interpolated at the
// bar's centre). Scaled so a sine of amplitude A reads ~A in its bar, so the
// page needs no FFT knowledge. Runs on the editor's timer, never on the
// audio thread; no allocation after prepare().
class SpectrumBars
{
public:
    static constexpr int kOrder = 11, kSize = 1 << kOrder, kBars = 72;

    void prepare (double sampleRate)
    {
        fs = sampleRate;
        windowSum = 0.0;
        for (int i = 0; i < kSize; ++i)
        {
            window[i] = 0.5 - 0.5 * std::cos (2.0 * kPiD * i / kSize);
            windowSum += window[i];
        }
        for (int i = 0; i < kSize / 2; ++i)
        {
            cosT[i] = std::cos (-2.0 * kPiD * i / kSize);
            sinT[i] = std::sin (-2.0 * kPiD * i / kSize);
        }
        for (int i = 0; i < kSize; ++i)
        {
            int r = 0;
            for (int b = 0; b < kOrder; ++b) r |= ((i >> b) & 1) << (kOrder - 1 - b);
            bitRev[i] = r;
        }
        const double binHz = fs / kSize;
        for (int b = 0; b < kBars; ++b)
        {
            const double lo = 20.0 * std::pow (1000.0, (double) b / kBars);
            const double hi = 20.0 * std::pow (1000.0, (double) (b + 1) / kBars);
            barLo[b] = std::max (1, (int) std::ceil (lo / binHz));
            barHi[b] = std::min (kSize / 2 - 1, (int) std::ceil (hi / binHz) - 1);
            barCentreBin[b] = std::sqrt (lo * hi) / binHz;
        }
    }

    // samples: the latest kSize input samples, oldest first. out: kBars values.
    void compute (const float* samples, float* out) noexcept
    {
        for (int i = 0; i < kSize; ++i)
        {
            re[bitRev[i]] = (double) samples[i] * window[i];
            im[bitRev[i]] = 0.0;
        }
        for (int len = 2; len <= kSize; len <<= 1)
        {
            const int half = len >> 1, step = kSize / len;
            for (int start = 0; start < kSize; start += len)
                for (int k = 0; k < half; ++k)
                {
                    const double wr = cosT[k * step], wi = sinT[k * step];
                    const int a = start + k, b = a + half;
                    const double tr = re[b] * wr - im[b] * wi, ti = re[b] * wi + im[b] * wr;
                    re[b] = re[a] - tr; im[b] = im[a] - ti;
                    re[a] += tr;        im[a] += ti;
                }
        }
        const double scale = 2.0 / windowSum;
        for (int k = 0; k <= kSize / 2; ++k)
            amp[k] = std::sqrt (re[k] * re[k] + im[k] * im[k]) * scale;

        for (int b = 0; b < kBars; ++b)
        {
            double v = 0.0;
            if (barHi[b] - barLo[b] + 1 >= kMinBinsPerBar)
                for (int k = barLo[b]; k <= barHi[b]; ++k) v = std::max (v, amp[k]);
            else
                v = amplitudeAt (samples, barCentreBin[b]) * scale;
            out[b] = (float) v;
        }
    }

private:
    static constexpr double kPiD = 3.14159265358979323846;
    // Bars narrower than this many FFT bins (the low end: at 48 kHz a bin is
    // 23 Hz wide, bar 9 only 4 Hz) can't be judged by "loudest bin inside" --
    // a 50 Hz kick would land a bar too low. Those bars instead measure the
    // windowed spectrum at exactly their centre frequency (direct DTFT sum,
    // ~25 bars x 2048 samples per frame -- trivial at 30 Hz).
    static constexpr int kMinBinsPerBar = 3;

    // |windowed DTFT| at a fractional bin position (unscaled).
    double amplitudeAt (const float* samples, double bin) const noexcept
    {
        const double w = 2.0 * kPiD * bin / kSize;
        const double c = std::cos (w), s = std::sin (w);
        double cr = 1.0, ci = 0.0, sr = 0.0, si = 0.0;   // running e^{-iwn}
        for (int n = 0; n < kSize; ++n)
        {
            const double x = (double) samples[n] * window[n];
            sr += x * cr;
            si += x * ci;
            const double nr = cr * c + ci * s;            // multiply by e^{-iw}
            ci = ci * c - cr * s;
            cr = nr;
        }
        return std::sqrt (sr * sr + si * si);
    }

    double fs = 48000.0, windowSum = 1.0;
    double window[kSize] {}, re[kSize] {}, im[kSize] {}, amp[kSize / 2 + 1] {};
    double cosT[kSize / 2] {}, sinT[kSize / 2] {};
    int bitRev[kSize] {};
    int barLo[kBars] {}, barHi[kBars] {};
    double barCentreBin[kBars] {};
};

// ----------------------------------------------------- audio -> UI tap ---
// The only analysis work on the AUDIO thread: push() mixes the input to mono,
// writes it into a ring buffer and runs the onset detector. Everything else
// (FFT, building the bars) happens on the editor's timer, reading through
// snapshot()/popHit()/level(). One writer (audio), one reader (editor):
// lock-free, no allocation. A snapshot taken while the audio thread writes
// may mix two blocks' worth of samples -- harmless for a display.
class AnalysisTap
{
public:
    static constexpr int kRingSize = 8192, kHitQueueSize = 64;   // powers of two

    void prepare (double sampleRate) noexcept
    {
        fs.store (sampleRate, std::memory_order_relaxed);
        detector.prepare (sampleRate);
        for (auto& s : ring) s.store (0.0f, std::memory_order_relaxed);
        writeCount.store (0, std::memory_order_relaxed);
        hitHead.store (0, std::memory_order_relaxed);
        hitTail.store (0, std::memory_order_relaxed);
        levelValue.store (0.0f, std::memory_order_relaxed);
    }

    // Audio thread. l/r: this block's input (pass the same pointer twice for mono).
    void push (const float* l, const float* r, int n) noexcept
    {
        const uint64_t w = writeCount.load (std::memory_order_relaxed);
        for (int i = 0; i < n; ++i)
        {
            const float m = 0.5f * (l[i] + r[i]);
            ring[(size_t) ((w + (uint64_t) i) & (kRingSize - 1))].store (m, std::memory_order_relaxed);
            if (detector.process (m))
                pushHit (detector.lastHit());
        }
        writeCount.store (w + (uint64_t) n, std::memory_order_release);
        levelValue.store (detector.level(), std::memory_order_relaxed);
    }

    // Reader: copies the latest n (<= kRingSize) samples, oldest first, into
    // dst (zeros before the first sample) and returns the total sample count
    // so far -- the clock hit positions are measured on.
    uint64_t snapshot (float* dst, int n) const noexcept
    {
        const uint64_t w = writeCount.load (std::memory_order_acquire);
        for (int j = 0; j < n; ++j)
        {
            const int64_t idx = (int64_t) w - n + j;
            dst[j] = idx < 0 ? 0.0f : ring[(size_t) ((uint64_t) idx & (kRingSize - 1))].load (std::memory_order_relaxed);
        }
        return w;
    }

    // Reader: next hit, oldest first. If the reader is away (editor closed),
    // the queue fills and later hits are dropped until it drains again.
    bool popHit (Hit& out) noexcept
    {
        const uint32_t t = hitTail.load (std::memory_order_relaxed);
        if (t == hitHead.load (std::memory_order_acquire)) return false;
        out = hits[t & (kHitQueueSize - 1)];
        hitTail.store (t + 1, std::memory_order_release);
        return true;
    }

    uint64_t sampleCount() const noexcept { return writeCount.load (std::memory_order_acquire); }
    float level() const noexcept { return levelValue.load (std::memory_order_relaxed); }
    double sampleRate() const noexcept { return fs.load (std::memory_order_relaxed); }

private:
    void pushHit (const Hit& h) noexcept
    {
        const uint32_t hd = hitHead.load (std::memory_order_relaxed);
        if (hd - hitTail.load (std::memory_order_acquire) >= (uint32_t) kHitQueueSize) return;   // full: drop
        hits[hd & (kHitQueueSize - 1)] = h;
        hitHead.store (hd + 1, std::memory_order_release);
    }

    OnsetDetector detector;
    std::atomic<float> ring[kRingSize] {};
    std::atomic<uint64_t> writeCount { 0 };
    Hit hits[kHitQueueSize] {};
    std::atomic<uint32_t> hitHead { 0 }, hitTail { 0 };
    std::atomic<float> levelValue { 0.0f };
    std::atomic<double> fs { 0.0 };
};

// Editor side: is audio still flowing through the plugin? The editor polls the
// tap's sampleCount() each timer tick with the current time. Many hosts stop
// calling processBlock when playback stops; the ring buffer then keeps its
// last audio forever and the display would freeze on it. Once no new samples
// have arrived for kStallMs, the input counts as silent. Message thread only.
class InputActivity
{
public:
    // Longer than the gap between two blocks at any real buffer size
    // (8192 samples at 44.1 kHz = 186 ms), so big buffers never flicker.
    static constexpr double kStallMs = 300.0;

    bool isLive (uint64_t sampleCount, double nowMs) noexcept
    {
        if (sampleCount != lastCount)
        {
            lastCount = sampleCount;
            lastChangeMs = nowMs;
            return true;
        }
        return sampleCount > 0 && nowMs - lastChangeMs <= kStallMs;
    }

private:
    uint64_t lastCount = 0;
    double lastChangeMs = 0.0;
};
} // namespace skeptik::dsp::analysis
