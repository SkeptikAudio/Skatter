// Skatter - phase disperser by Skeptik Audio
// Copyright (C) 2026 Skeptik Audio
// SPDX-License-Identifier: AGPL-3.0-only
// Free and open source: see LICENSE for the full terms (no warranty).

// Glow maths check -- Skatter.   Run:  node Tests/glow_math_check.js
//
// The display's dispersion glow is computed by a self-contained block in
// Source/ui/public/index.html between
//   // <glow>   ...   // </glow>
// This extracts it -- together with the // <stage-layout> block it builds on
// -- and checks the promised behaviour: brightest at Frequency, each
// bar peaking when the plugin releases that frequency, Stretch slowing the
// sweep, outer frequencies arriving first, and no glow when nothing happens.
const fs = require('fs');
const path = require('path');

const html = fs.readFileSync(path.join(__dirname, '../Source/ui/public/index.html'), 'utf8');
const block = name => {
  const m = html.match(new RegExp('// <' + name + '>([\\s\\S]*?)// </' + name + '>'));
  if (!m) { console.log(`FAIL: no // <${name}> ... // </${name}> block in index.html`); process.exit(1); }
  return m[1];
};
const api = new Function(block('stage-layout') + block('glow') +
  '\nreturn { chainFrequencies, glowEnvelope, barDelays, pruneHits, barGlows, GLOW_FAINT, GLOW_MAX_HITS };')();

let failures = 0;
const check = (name, ok, info) => { console.log(ok ? 'ok  ' : 'FAIL', name, ok ? '' : (info ?? '')); if (!ok) failures++; };

// Same bar axis and analog all-pass delay as the page (the digital formula
// differs only at the top end; the behaviour checked here doesn't depend on it).
const BARS = 72;
const barFreqs = Array.from({ length: BARS }, (_, i) => 20 * Math.pow(1000, (i + 0.5) / BARS));
const delay = (f, f0, q) => {
  const w = 2 * Math.PI * f, w0 = 2 * Math.PI * f0, a = w0 * w0 - w * w, b = w * w0 / q;
  return 2 * (w0 / q) * (w0 * w0 + w * w) / (a * a + b * b);
};
const stagesOf = (n, f0, tilt, stretch) => {
  const counts = new Map();
  api.chainFrequencies(n, f0, tilt, stretch).forEach(f => counts.set(f, (counts.get(f) || 0) + 1));
  return Array.from(counts.entries());
};
const tausFor = (n, f0, tilt, stretch, q) => api.barDelays(barFreqs, stagesOf(n, f0, tilt, stretch), q, delay);

const Q = 1.43, N = 13, F0 = 250, freqBar = 26;   // defaults: Amount 40% -> 13 stages, 250 Hz -> bar 26
const taus = tausFor(N, F0, 0, 0, Q);
const hit = [{ time: 0, strength: 1 }];

// 1. Brightest bar = the most-delayed bar, which sits at the Frequency
//    setting: an all-pass's delay peaks slightly BELOW its cutoff at low Q
//    (here ~231 Hz = bar 25 for 250 Hz), so allow one bar either side.
const peaks = taus.map((t, i) => api.barGlows(taus, hit, t, 0, true, false)[i]);
const brightest = peaks.indexOf(Math.max(...peaks));
const longest = taus.indexOf(Math.max(...taus));
check('brightest bar = most-delayed bar', brightest === longest, `brightest , longest `);
check('...and it is at the Frequency setting (within one bar)', Math.abs(brightest - freqBar) <= 1, `got `);

// 2. Every bar peaks exactly when its frequency comes out: hit + tau.
let peaksOnTime = true;
for (let i = 0; i < BARS; i++) {
  const at = api.barGlows(taus, hit, taus[i], 0, true, false)[i];
  const early = api.barGlows(taus, hit, taus[i] - 0.005, 0, true, false)[i];
  const late = api.barGlows(taus, hit, taus[i] + 0.005, 0, true, false)[i];
  if (at > 0 && !(at >= early && at >= late)) peaksOnTime = false;
}
check('each bar peaks at hit + its delay', peaksOnTime);

// 3. Stretch 2x (+50) doubles every arrival time.
const taus2 = tausFor(N, F0, 0, 50, Q);
const worst = Math.max(...taus.map((t, i) => Math.abs(taus2[i] / t - 2)));
check('Stretch 2x doubles every bar\'s delay', worst < 1e-9, worst);

// 4. Outer frequencies arrive before the Frequency bar.
check('outer bars arrive before the Frequency bar', taus[0] < taus[freqBar] && taus[BARS - 1] < taus[freqBar]);

// 5. No glow when nothing happens / nothing is processed.
const allZero = a => a.every(v => v === 0);
check('silence: no hits, level 0 -> no glow', allZero(api.barGlows(taus, [], 0.3, 0, true, false)));
check('bypassed -> no glow', allZero(api.barGlows(taus, hit, taus[freqBar], 1, false, false)));
check('Amount 0 -> no glow', allZero(api.barGlows(tausFor(0, F0, 0, 0, Q), hit, 0.05, 1, true, false)));

// 6. Faint tint between hits: 0.15 x level at the Frequency bar.
const tint = api.barGlows(taus, [], 10, 1, true, false);
check('faint tint = 0.15 at the most-delayed bar for full level', Math.abs(tint[longest] - api.GLOW_FAINT) < 1e-9, tint[longest]);

// 7. Reduced motion: hits are ignored, only the tint remains.
check('reduced motion ignores hits', allZero(api.barGlows(taus, hit, taus[freqBar], 0, true, true)));

// 8. Envelope shape: 15 ms rise, peak 1 at arrival, ~gone after 1/4 s.
check('envelope: 0 before rise, 1 at arrival, <5% after 250 ms',
  api.glowEnvelope(-0.016) === 0 && api.glowEnvelope(0) === 1 && api.glowEnvelope(0.25) < 0.05);

// 9. Hit bookkeeping: old hits dropped, at most GLOW_MAX_HITS kept.
const many = Array.from({ length: 50 }, (_, i) => ({ time: i * 0.01, strength: 1 }));
const kept = api.pruneHits(many, 0.5, 0.05);
check('pruneHits caps the list', kept.length === api.GLOW_MAX_HITS && kept[kept.length - 1].time === many[49].time);
check('pruneHits drops hits older than tauMax + 1 s', api.pruneHits([{ time: 0, strength: 1 }], 1.2, 0.1).length === 0);

console.log(failures ? `FAILURES: ${failures}` : 'ALL PASS');
process.exit(failures ? 1 : 0);
