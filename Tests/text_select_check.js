// Skatter - phase disperser by Skeptik Audio
// Copyright (C) 2026 Skeptik Audio
// SPDX-License-Identifier: AGPL-3.0-only
// Free and open source: see LICENSE for the full terms (no warranty).

// Text selection check -- Skatter.   Run:  node Tests/text_select_check.js
//
// A plugin GUI must never let the user select (highlight) its text: no blue
// selection boxes from a double-click, a drag across the GUI, or Ctrl+A.
// Only real text boxes (<input>, <textarea>) stay selectable, for typing values.
//
// Loads the real Source/ui/public/index.html in headless Edge and checks:
//   1. every visible element that shows text computes user-select: none;
//   2. real (CDP-dispatched) double-clicks on every text, a drag across the
//      whole GUI and Ctrl+A leave the page selection empty.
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
const userDir = fs.mkdtempSync(path.join(os.tmpdir(), 'skeptik-select-'));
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
  await send('Emulation.setDeviceMetricsOverride', { width: 1000, height: 800, deviceScaleFactor: 1, mobile: false });
  await send('Page.navigate', { url: page });
  await sleep(1800);

  // Visible elements that directly hold text (not inside an editable box).
  const TEXT_ELEMENTS = `(() => {
    const out = [];
    for (const el of document.body.querySelectorAll('*')) {
      if (el.closest('input,textarea,[contenteditable=""],[contenteditable="true"],script,style')) continue;
      const own = [...el.childNodes].some(n => n.nodeType === 3 && n.textContent.trim());
      if (!own) continue;
      const r = el.getBoundingClientRect(), cs = getComputedStyle(el);
      if (r.width < 1 || r.height < 1 || cs.visibility === 'hidden' || cs.display === 'none') continue;
      if (r.right < 0 || r.bottom < 0 || r.left > innerWidth || r.top > innerHeight) continue;
      out.push({ text: el.textContent.trim().slice(0, 24), sel: cs.userSelect || cs.webkitUserSelect,
                 x: r.left + r.width / 2, y: r.top + r.height / 2 });
    }
    return out;
  })()`;
  // Text pre-selected inside a type-in box (so typing replaces it) is fine.
  const selection = () => evalJs(`(() => { const a = document.activeElement;
    if (a && a.matches && a.matches('input,textarea')) return '';
    return getSelection().toString(); })()`);
  const clearSel = () => evalJs(`getSelection().removeAllRanges(); document.activeElement && document.activeElement.blur && document.activeElement.blur(); 0`);
  async function key(k, code, vk, modifiers = 0) {
    await send('Input.dispatchKeyEvent', { type: 'rawKeyDown', key: k, code, windowsVirtualKeyCode: vk, modifiers });
    await send('Input.dispatchKeyEvent', { type: 'keyUp', key: k, code, windowsVirtualKeyCode: vk, modifiers });
  }

  // 1. Style: every text element must refuse selection.
  const texts = await evalJs(TEXT_ELEMENTS);
  check(`found text elements to test (${texts.length})`, texts.length > 0);
  const selectable = texts.filter(t => t.sel !== 'none');
  check('every visible text is unselectable (user-select: none)', selectable.length === 0,
    selectable.slice(0, 8).map(t => `"${t.text}"=${t.sel}`).join(', '));

  // 2a. Real double-click on every text.
  const hits = [];
  for (const t of texts) {
    await clearSel();
    await send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: t.x, y: t.y });
    for (const n of [1, 2]) {
      await send('Input.dispatchMouseEvent', { type: 'mousePressed', x: t.x, y: t.y, button: 'left', buttons: 1, clickCount: n });
      await send('Input.dispatchMouseEvent', { type: 'mouseReleased', x: t.x, y: t.y, button: 'left', buttons: 0, clickCount: n });
    }
    await sleep(30);
    const s = await selection();
    if (s.trim()) hits.push(`"${t.text}" -> "${s.trim().slice(0, 20)}"`);
    await key('Escape', 'Escape', 27);
  }
  check('double-clicking any text selects nothing', hits.length === 0, hits.slice(0, 8).join(', '));

  // Reload: the double-clicks above may have opened boxes or toggled buttons.
  await send('Page.reload'); await sleep(1800);

  // 2b. Drag across the whole GUI.
  await clearSel();
  await send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: 2, y: 2 });
  await send('Input.dispatchMouseEvent', { type: 'mousePressed', x: 2, y: 2, button: 'left', buttons: 1, clickCount: 1 });
  for (let i = 1; i <= 10; i++)
    await send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: 2 + i * 99, y: 2 + i * 79, button: 'left', buttons: 1 });
  await send('Input.dispatchMouseEvent', { type: 'mouseReleased', x: 992, y: 792, button: 'left', buttons: 0, clickCount: 1 });
  const dragSel = await selection();
  check('dragging across the GUI selects nothing', !dragSel.trim(), `"${dragSel.trim().slice(0, 40)}"`);

  // 2c. Ctrl+A.
  await clearSel();
  await key('a', 'KeyA', 65, 2 /* Ctrl */);
  const allSel = await selection();
  check('Ctrl+A selects nothing', !allSel.trim(), `"${allSel.trim().slice(0, 40)}"`);

  ws.close(); killEdge();
  console.log(failures ? `${failures} FAILED` : 'ALL PASS');
  process.exit(failures ? 1 : 0);
})().catch(e => { console.error(e); killEdge(); process.exit(1); });
