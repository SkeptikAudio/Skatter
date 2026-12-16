// Skatter - phase disperser by Skeptik Audio
// Copyright (C) 2026 Skeptik Audio
// SPDX-License-Identifier: AGPL-3.0-only
// Free and open source: see LICENSE for the full terms (no warranty).

// Spectrum silence check -- Skatter.   Run:  node Tests/spectrum_silence_check.js
//
// The display's grey spectrum bars must show ONLY while sound goes through the
// plugin. Loads the real Source/ui/public/index.html in headless Edge with a
// stub of the JUCE bridge (so the page runs in plugin mode), feeds it
// 'analysis' events like PluginEditor.cpp's sendAnalysis(), and reads the bar
// geometry the page drew through its read-only test hook window.__skatterBars:
//   - before any analysis arrives: no bars (no decorative placeholder in the plugin);
//   - loud input: bars are drawn;
//   - silence afterwards: every bar falls back to nothing (no leftover stubs).
//
// Needs Microsoft Edge (Windows) and Node 22+; skips itself where Edge is missing.

const { spawn } = require('child_process');
const fs = require('fs');
const path = require('path');
const os = require('os');

const EDGE = [
  'C:/Program Files (x86)/Microsoft/Edge/Application/msedge.exe',
  'C:/Program Files/Microsoft/Edge/Application/msedge.exe',
].find(p => fs.existsSync(p));
if (!EDGE) { console.log('SKIP: Microsoft Edge not found'); process.exit(0); }

const page = 'file:///' + path.resolve(__dirname, '../Source/ui/public/index.html').replace(/\\/g, '/');
const port = 9300 + Math.floor(Math.random() * 500);
const userDir = fs.mkdtempSync(path.join(os.tmpdir(), 'skeptik-spec-'));
const edge = spawn(EDGE, ['--headless=new', '--disable-gpu', `--remote-debugging-port=${port}`,
  `--user-data-dir=${userDir}`, 'about:blank'], { stdio: 'ignore' });

// Kill Edge's whole process tree, not just the parent (see gui_fit_check.js).
function killEdge() {
  const cp = require('child_process');
  try { cp.execSync(`taskkill /pid ${edge.pid} /T /F`, { stdio: 'ignore' }); }
  catch (e) { try { edge.kill(); } catch (e2) {} }
  try {
    const ps = "Get-CimInstance Win32_Process -Filter \"Name='msedge.exe'\" | Where-Object { $_.CommandLine -like '*" + path.basename(userDir) + "*' } | ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }";
    cp.execFileSync('powershell', ['-NoProfile', '-Command', ps], { stdio: 'ignore' });
  } catch (e) {}
}
const sleep = ms => new Promise(r => setTimeout(r, ms));
let failures = 0;
function check(name, ok, info) { if (!ok) { failures++; console.log('FAIL', name, info ?? ''); } else console.log('ok  ', name); }

(async () => {
  let targets;
  for (let i = 0; i < 50; i++) {
    try { targets = await (await fetch(`http://127.0.0.1:${port}/json`)).json(); if (targets.length) break; } catch (e) {}
    await sleep(200);
  }
  const ws = new WebSocket(targets.find(t => t.type === 'page').webSocketDebuggerUrl);
  await new Promise(r => ws.addEventListener('open', r));
  let id = 0; const pending = new Map();
  ws.addEventListener('message', m => { const d = JSON.parse(m.data); if (d.id && pending.has(d.id)) { pending.get(d.id)(d); pending.delete(d.id); } });
  const send = (method, params = {}) => new Promise(r => { const i = ++id; pending.set(i, r); ws.send(JSON.stringify({ id: i, method, params })); });
  const evalJs = async expr => (await send('Runtime.evaluate', { expression: expr, returnByValue: true })).result.result.value;

  await send('Page.enable');
  await send('Emulation.setDeviceMetricsOverride', { width: 620, height: 397, deviceScaleFactor: 1, mobile: false });
  // JUCE bridge stub: plugin mode, and keeps the page's event handlers so the
  // test can emit 'analysis' events like the native editor does.
  await send('Page.addScriptToEvaluateOnNewDocument', { source:
    `window.__handlers={};window.__JUCE__={backend:{emitEvent(){},addEventListener(n,f){(window.__handlers[n]=window.__handlers[n]||[]).push(f)}}};
     window.__emit=(n,p)=>(window.__handlers[n]||[]).forEach(f=>f(p));` });
  await send('Page.navigate', { url: page });
  await sleep(1800);

  // Tallest bar the page drew on its last frame, in CSS px (0 = nothing drawn).
  const tallest = () => evalJs(`(() => { const b = window.__skatterBars; if (!b) return -1; let m = 0; for (const r of b) if (r) m = Math.max(m, r[3]); return m; })()`);
  const feed = async (amp, ms) => {
    const end = Date.now() + ms;
    while (Date.now() < end) {
      await evalJs(`window.__emit('analysis', { bars: new Array(72).fill(${amp}), hits: [], level: ${amp} })`);
      await sleep(33);   // ~30 events/s, like the editor timer
    }
  };

  check('test hook window.__skatterBars exists', (await tallest()) >= 0);
  check('no bars before any audio analysis arrives', (await tallest()) === 0, await tallest());

  await feed(0.3, 600);            // about -10 dBFS everywhere
  const loud = await tallest();
  check('bars drawn while sound plays', loud > 20, loud);

  await feed(0, 2500);             // silence: bars fall back
  check('no bars left after silence', (await tallest()) === 0, await tallest());

  await feed(1e-9, 1500);          // digital near-silence (denormal-level noise)
  check('no bars for near-silent input', (await tallest()) === 0, await tallest());

  killEdge();
  console.log(failures ? `${failures} FAILED` : 'all spectrum silence checks passed');
  process.exit(failures ? 1 : 0);
})().catch(e => { console.error(e); killEdge(); process.exit(1); });
