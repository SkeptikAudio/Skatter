// Skatter - phase disperser by Skeptik Audio
// Copyright (C) 2026 Skeptik Audio
// SPDX-License-Identifier: AGPL-3.0-only
// Free and open source: see LICENSE for the full terms (no warranty).

// Knob mouse behaviour check -- Skatter.   Run:  node Tests/knob_mouse_check.js
//
// Loads the real Source/ui/public/index.html in headless Edge and drives it
// with real (CDP-dispatched) mouse and keyboard input:
//   - double-click a knob opens a type-in box; Enter applies, Escape cancels,
//     garbage is ignored, values are clamped, Stretch takes the multiplier;
//   - right-click a knob resets it to its default, without dragging it and
//     without the browser's own context menu ("Save image as...");
//   - right-click anywhere else is swallowed too (no browser menu in a plugin).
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
const userDir = fs.mkdtempSync(path.join(os.tmpdir(), 'skeptik-knob-'));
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
  await send('Emulation.setDeviceMetricsOverride', { width: 800, height: 600, deviceScaleFactor: 1, mobile: false });
  // Record whether any context menu event got through un-cancelled.
  await send('Page.addScriptToEvaluateOnNewDocument', { source:
    `window.__menus=[];addEventListener('contextmenu',e=>{setTimeout(()=>window.__menus.push(e.defaultPrevented),0)});` });
  await send('Page.navigate', { url: page });
  await sleep(1800);

  const centre = async sel => evalJs(`(() => { const r = document.querySelector('${sel}').getBoundingClientRect(); return { x: r.left + r.width / 2, y: r.top + r.height / 2 }; })()`);
  const knob = p => `canvas.knob[data-param="${p}"]`;
  const value = p => evalJs(`+document.querySelector('${knob(p)}').getAttribute('aria-valuenow')`);
  const readout = p => evalJs(`document.getElementById('${p}-kv').textContent`);
  const hasInput = () => evalJs(`!!document.querySelector('.val-input')`);
  const menus = () => evalJs(`window.__menus.slice()`);

  async function click(pt, button = 'left', clickCount = 1) {
    const buttons = button === 'left' ? 1 : 2;
    await send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: pt.x, y: pt.y });
    await send('Input.dispatchMouseEvent', { type: 'mousePressed', x: pt.x, y: pt.y, button, buttons, clickCount });
    await send('Input.dispatchMouseEvent', { type: 'mouseReleased', x: pt.x, y: pt.y, button, buttons: 0, clickCount });
  }
  async function dblclick(pt) { await click(pt, 'left', 1); await click(pt, 'left', 2); await sleep(50); }
  async function type(text) { await send('Input.insertText', { text }); }
  async function key(k) {
    const code = { Enter: 13, Escape: 27 }[k];
    await send('Input.dispatchKeyEvent', { type: 'rawKeyDown', key: k, code: k, windowsVirtualKeyCode: code });
    await send('Input.dispatchKeyEvent', { type: 'keyUp', key: k, code: k, windowsVirtualKeyCode: code });
    await sleep(50);
  }
  async function typeIn(p, text, finish = 'Enter') {
    await dblclick(await centre(knob(p)));
    check(`${p}: double-click opens type-in box`, await hasInput());
    await send('Runtime.evaluate', { expression: `document.querySelector('.val-input').select()` });
    // KNOB_SHOT=<file.png>: save a picture of the open box, to eyeball its look.
    if (process.env.KNOB_SHOT && p === 'tilt') {
      const shot = await send('Page.captureScreenshot', { format: 'png' });
      fs.writeFileSync(process.env.KNOB_SHOT, Buffer.from(shot.result.data, 'base64'));
    }
    await type(text);
    await key(finish);
  }

  // ---- double-click: type a value ----
  const amount0 = await value('amount');
  await typeIn('amount', '75');
  check('amount: Enter applies typed 75', await value('amount') === 75, await value('amount'));
  check('amount: box closes after Enter', !(await hasInput()));
  check('amount: double-click no longer resets to default', amount0 === 40 && await value('amount') !== 40);

  await typeIn('amount', '12', 'Escape');
  check('amount: Escape cancels', await value('amount') === 75, await value('amount'));
  check('amount: box closes after Escape', !(await hasInput()));

  await typeIn('amount', 'abc');
  check('amount: garbage ignored', await value('amount') === 75, await value('amount'));

  await typeIn('pinch', '250%');
  check('pinch: clamped to 100', await value('pinch') === 100, await value('pinch'));

  await typeIn('tilt', '-30');
  check('tilt: negative value applies', await value('tilt') === -30, await value('tilt'));

  await typeIn('stretch', '2x');
  check('stretch: typed multiplier 2x -> 2.00x', await readout('stretch') === '2.00x', await readout('stretch'));
  check('stretch: 2x is +50 internally', await value('stretch') === 50, await value('stretch'));

  // Clicking elsewhere applies (blur), like Konvex.
  await dblclick(await centre(knob('amount')));
  await send('Runtime.evaluate', { expression: `document.querySelector('.val-input').select()` });
  await type('20');
  await click(await centre('.sec-lbl'));
  await sleep(50);
  check('amount: clicking away applies', await value('amount') === 20, await value('amount'));

  // ---- right-click: reset to default, no browser menu ----
  for (const [p, def] of [['amount', 40], ['pinch', 35], ['tilt', 0], ['stretch', 0]]) {
    await click(await centre(knob(p)), 'right');
    await sleep(50);
    check(`${p}: right-click resets to default ${def}`, await value(p) === def, await value(p));
  }
  // A right-button drag must not move the knob.
  const k = await centre(knob('amount'));
  await send('Input.dispatchMouseEvent', { type: 'mousePressed', x: k.x, y: k.y, button: 'right', buttons: 2, clickCount: 1 });
  await send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: k.x, y: k.y - 60, button: 'right', buttons: 2 });
  await send('Input.dispatchMouseEvent', { type: 'mouseReleased', x: k.x, y: k.y - 60, button: 'right', buttons: 0, clickCount: 1 });
  await sleep(50);
  check('amount: right-button drag does not move the knob', await value('amount') === 40, await value('amount'));

  // Right-click elsewhere: the display canvas, a section card.
  await click(await centre('#display'), 'right');
  await click(await centre('.sec-lbl'), 'right');
  await sleep(50);
  const m = await menus();
  check('every right-click had its browser context menu cancelled', m.length >= 7 && m.every(Boolean), JSON.stringify(m));

  killEdge();
  console.log(failures ? `${failures} FAILED` : 'all knob mouse checks passed');
  process.exit(failures ? 1 : 0);
})().catch(e => { console.error(e); killEdge(); process.exit(1); });
