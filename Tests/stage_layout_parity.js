// Skatter - phase disperser by Skeptik Audio
// Copyright (C) 2026 Skeptik Audio
// SPDX-License-Identifier: AGPL-3.0-only
// Free and open source: see LICENSE for the full terms (no warranty).

// Stage-layout parity check -- Skatter.   Run:  node Tests/stage_layout_parity.js <path to SkatterLayoutTests.exe>
//
// The GUI draws its group-delay curve from its OWN JavaScript copy of the
// stage layout (Tilt spread/warp, Stretch chain). The audio uses the C++ copy
// in Source/dsp/StageLayout.h. If the two ever drift apart, the display lies
// about the sound. This test runs both on a grid of settings and requires the
// same stage list, to within floating-point noise.
//
// The page's layout code sits between the markers
//   // <stage-layout>   ...   // </stage-layout>
// in Source/ui/public/index.html and must define
//   chainFrequencies(n, f0, tiltPct, stretchPct) -> array of ACTIVE cutoffs.
const fs = require('fs');
const path = require('path');
const { execFileSync } = require('child_process');

const exe = process.argv[2];
if (!exe || !fs.existsSync(exe)) { console.log('FAIL: pass the path to SkatterLayoutTests.exe'); process.exit(1); }

const html = fs.readFileSync(path.join(__dirname, '../Source/ui/public/index.html'), 'utf8');
const m = html.match(/\/\/ <stage-layout>([\s\S]*?)\/\/ <\/stage-layout>/);
if (!m) { console.log('FAIL: no // <stage-layout> ... // </stage-layout> block in index.html'); process.exit(1); }
const chainFrequencies = new Function(m[1] + '\nreturn chainFrequencies;')();

const cpp = JSON.parse(execFileSync(exe, ['--dump-layout'], { encoding: 'utf8' }));
let failures = 0, worst = 0;
for (const c of cpp) {
  const js = chainFrequencies(c.n, 250, c.tilt, c.stretch);
  if (js.length !== c.freqs.length) {
    failures++;
    console.log(`FAIL n=${c.n} tilt=${c.tilt} stretch=${c.stretch}: JS ${js.length} stages, C++ ${c.freqs.length}`);
    continue;
  }
  for (let j = 0; j < js.length; j++) worst = Math.max(worst, Math.abs(js[j] / c.freqs[j] - 1));
}
if (worst > 1e-12) { failures++; console.log(`FAIL worst relative cutoff difference ${worst}`); }
console.log(`${cpp.length} settings compared, worst relative difference ${worst.toExponential(2)}`);
console.log(failures ? `FAILURES: ${failures}` : 'ALL PASS');
process.exit(failures ? 1 : 0);
