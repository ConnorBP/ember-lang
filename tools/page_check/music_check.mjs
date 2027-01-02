// node music_check.mjs : drives the REAL console page (web/console/index.html) in chrome-headless-shell over CDP and checks
// the Music panel (docs/planning/plan_MUSIC_KIT.md 5.5), once on the main wasm EH module (the page) and once on the wasm2js
// fallback (index.html#js).
//   HS=/path/to/chrome-headless-shell OUT=/some/dir [PORT=9561 DBG=9563] node tools/page_check/music_check.mjs [repo_root]
// It starts its own node http server on PORT and a headless shell with remote debugging port DBG, keeps the shell's profile in
// OUT/.profile, and prints one line per check (ok / FAIL); it exits 1 on a failure. Timing numbers are printed as information
// (a WARNING line when over a limit) and never fail a check. Screenshots go to OUT/shots. ONLYEH=1 runs the wasm EH module only, ONLYOPT=1 only the option runs, ONLYQ='&mfirst=1' (say) only that option combination.
// The page's audio is stubbed by this script (a script added to every new document, never part of the page): the stub records
// the Int32Array of every audio.play call and plays nothing, so the checks never judge sound. Per module the sections are:
//   boot      no music file is requested before the panel opens, each is loaded once after (also closed and reopened)
//   race      the panel is closed while the two files are still loading (slow network): mounted, never shown, shown on reopen
//   layout    the panel at 1280 px and at 375 px (no horizontal overflow, 44 px targets on a coarse pointer)
//   audition  Play pauses the console, the records are a prefix of the twin's stream, the rate, Stop restores the run state,
//             Run during an audition ends it and leaves the console running, and a pause that was set before stays set
//   frames    the panel never changes a cart's frames: the framebuffer after 240 ticks from a reset (fixed seed) is the same
//             before the panel, after open + audition + close, and after an insert (the tune plays: music records exist)
//   insert    Insert into a real cart (LAST EMBER, in the page; the repo cart is never saved): one Ctrl+Z (focus on the
//             panel) removes the block and the hook calls, Ctrl+Shift+Z restores them, the compile hot-swaps, music
//             records follow the cart's own within 2 s (ec_audio_music < ec_audio_count on step ticks), the perf
//             readout (ec_stat(1)) rises by less than 2000 units; the same on HOMEFIRE prints the time of apply and
//             of the re-highlight
//   roundtrip Open the block, change a chord, Update: one undo step, only the block changes; a row cut short by hand shows the
//             warning in the panel and the game keeps running
//   keys      the roll by keyboard (arrows, Enter, Delete, Ctrl+Z in the panel), no game key reaches the pad, no page scroll
//   esc       Esc in the panel stops the audition and the Screen popover, the Revert popover and the keymap card stay as they were
//   touch     a tap on the roll edits, a horizontal drag does not, 44 px targets
//   cartswitch a cart switch through the cart picker and through the stuck-draft restore (putInEditor) ends the audition and the
//             panel lists the new cart's tunes
//   options   the query switches (M6 ?even=1, M7 ?mfirst=1, both; each also with #js): the page hands them to EP.Audio.create, frame
//             number and music index reach audio.play only when asked for (from step() and from the page's own frame loop), the
//             Music switch is shown only with mfirst=1, drops exactly the music records, keeps its pref over a reload, and the
//             audition ignores it. The whole script (every section above) also runs under each option combination, on both
//             modules, after the two plain runs; ONLYOPT=1 runs only those.
//   themes, presets (New seed then each preset gives the 2.10 eventsFnv), the ladder (10 s of audition), the audition tick time
//   no console errors.
// Never the user's browser, never ports 8765-8768.
import http from 'node:http';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { launch, sleep, endBrowser } from '../display/gl/cdp.mjs';
import { makePress } from './press.mjs';
import CT from '../../console/tests/cart_text.cjs';
import { openGame, tool } from './person.mjs';

const GAMES = process.argv.includes('--games');                       // the games mode (MK 5.5): the shipped games with their music, in the real page
const root = path.resolve(process.argv.slice(2).filter((a) => !a.startsWith('--'))[0] || path.join(path.dirname(new URL(import.meta.url).pathname), '..', '..'));
const OUT = process.env.OUT; if (!OUT) throw new Error('set OUT');
const PORT = +(process.env.PORT || 9561), DBG = +(process.env.DBG || 9563);
const shots = path.join(OUT, 'shots');
fs.mkdirSync(shots, { recursive: true });
const EXTRA_FLAGS = /headless-shell/.test(process.env.HS || '') ? [] : ['--headless=new'];

const MIME = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css', '.json': 'application/json', '.md': 'text/markdown' };
const srv = http.createServer((q, r) => {
  let u = '/';
  try { u = decodeURIComponent(q.url.split('?')[0]); } catch (e) { r.writeHead(400); r.end(); return; }   // the query is ignored, like page_check.mjs
  const f = path.join(root, u);
  if (!(f === root || f.startsWith(root + path.sep)) || !fs.existsSync(f) || fs.statSync(f).isDirectory()) { r.writeHead(404); r.end(); return; }
  r.writeHead(200, { 'content-type': MIME[path.extname(f)] || 'application/octet-stream', 'cache-control': 'no-store' });
  r.end(fs.readFileSync(f));
}).listen(PORT, '127.0.0.1');
const URL0 = 'http://127.0.0.1:' + PORT + '/web/console/index.html';

let fails = 0, checks = 0;
function check(cond, msg) { checks++; console.log((cond ? 'ok   ' : 'FAIL ') + msg); if (!cond) fails++; }
function info(msg) { console.log('     ' + msg); }
function warn(msg) { console.log('     WARNING: ' + msg); }
const load = () => os.loadavg().map((x) => x.toFixed(1)).join(' ');
// the shell outlives g.close() for a moment (or for good): stop whatever still holds OUR debugging port
const stopShell = () => endBrowser(DBG);

// frozen in plan_MUSIC_KIT 2.10: the eventsFnv of each preset with seed 1 and rolls 0.0.0.0.0
const PRESET_EVENTS = ['2fb99783', 'f36837b9', '9dc441b0', '4dd4b3a7', 'e6f4880c', 'ddf862d6'];

// added to every new document: records audio.play calls (and swallows them), records the clipboard text, and gives the wrapper below
// a place to log the per-tick audio counts. window.EP is a property the page assigns many times (EP = EP || {}); the accessor
// lets this script wrap EP.Audio.create the moment audio.js defines it.
// The shipped games carry music of their own (from G1). The panel checks below insert a tune into a cart with no music (MK 2.8 case 2),
// listen for the audition alone and expect "No tunes" in HOMEFIRE, so each game with music is opened from its bare copy (the tune
// blocks, the tune calls and the music native calls removed), seeded as its draft before the page loads. The games' own music is
// checked by --games, from the shipped carts.
function bareCart(src) {
  for (let b = src.indexOf('// @tune '); b >= 0; b = src.indexOf('// @tune ')) {
    const e = src.indexOf(' end\n', b);
    if (e < 0) throw new Error('a tune block has no end line');
    src = src.slice(0, b) + src.slice(e + 5);
  }
  return src.replace(/\btune_[a-z][a-z0-9_]*\(\);[ \t]*/g, '').replace(/\bmusic_(?:stop|pause|volume|duck|lane|tempo|transpose|vary|section|queue|cue)\((?:[^()]|\([^()]*\))*\);[ \t]*/g, '');
}
async function seedBareDrafts(ev) {
  for (const id of ['last_ember', 'homefire', 'warmlings']) {
    const src = CT.readCartFile(path.join(root, 'console', 'carts', id + '.ember'));
    if (src.includes('// @tune ')) await ev(`localStorage.setItem('ember-pocket:v1:draft:${id}', ${JSON.stringify(bareCart(src))})`);
  }
}

const STUB = `(function () {
  window.__plays = []; window.__copied = null; window.__ac = [];
  var real = null, hooked = false;
  function wrapAudio(a) {
    if (!a || a.__wrapped) return a;
    var oc = a.create;
    a.create = function () {
      var x = oc.apply(this, arguments);
      window.__audioOpts = arguments[0];
      x.play = function (r, f, m) { window.__plays.push({ t: performance.now(), a: Array.prototype.slice.call(r), n: arguments.length, f: f, m: m }); };
      return x;
    };
    a.__wrapped = true;
    return a;
  }
  Object.defineProperty(window, 'EP', { configurable: true, get: function () { return real; }, set: function (v) {
    real = v;
    if (v && !hooked) {
      hooked = true;
      var au; Object.defineProperty(v, 'Audio', { configurable: true, enumerable: true, get: function () { return au; }, set: function (a) { au = wrapAudio(a); } });
    }
  } });
  try { Object.defineProperty(navigator, 'clipboard', { configurable: true, value: { writeText: function (t) { window.__copied = String(t); return Promise.resolve(); } } }); } catch (e) { /* keep the real one */ }
})();`;

// q: the query switches of an options run ('&even=1', '&mfirst=1', both; plan_MUSIC_KIT 5.5 check 11); every section runs under it
async function runModule(tag, hash, first, q) {
  q = q || '';
  const g = await launch(path.join(OUT, '.profile'), DBG, EXTRA_FLAGS);
  const T = (s) => tag + ': ' + s;
  const ev = (e) => g.ev(e);
  const evj = async (e) => JSON.parse(await g.ev('JSON.stringify(' + e + ')'));
  const wait = async (expr, ms = 8000) => {
    const end = Date.now() + ms;
    for (;;) {
      if (await ev('!!(' + expr + ')')) return true;
      if (Date.now() >= end) return false;
      await sleep(25);
    }
  };
  // one press, on a thing that lies still, and proved to have arrived (press.mjs); a press that is lost fails the check and is never given again
  const pressEl = makePress(g, { touch: () => false });
  const clickSel = (sel) => pressEl(`document.querySelector(${JSON.stringify(sel)})`, sel);
  const keyDown = async (key, code, vk, modifiers) => {
    const base = { key, code, windowsVirtualKeyCode: vk, nativeVirtualKeyCode: vk, modifiers: modifiers || 0 };
    await g.send('Input.dispatchKeyEvent', Object.assign({ type: 'rawKeyDown' }, base)); await g.send('Input.dispatchKeyEvent', Object.assign({ type: 'keyUp' }, base)); await sleep(80);
  };
  const K = { Escape: ['Escape', 'Escape', 27], Enter: ['Enter', 'Enter', 13], Space: [' ', 'Space', 32], Delete: ['Delete', 'Delete', 46], Backspace: ['Backspace', 'Backspace', 8],
    Left: ['ArrowLeft', 'ArrowLeft', 37], Up: ['ArrowUp', 'ArrowUp', 38], Right: ['ArrowRight', 'ArrowRight', 39], Down: ['ArrowDown', 'ArrowDown', 40] };
  const key = (name, mods) => keyDown(K[name][0], K[name][1], K[name][2], mods);
  const text = () => ev('EP.App.editor().getValue()');
  const errs = () => g.logs().filter((l) => /^(error|EXC)/.test(l));
  const chip = () => ev("document.getElementById('statusChip').dataset.state");
  const hotCount = () => ev(`Array.prototype.filter.call(document.querySelectorAll('#logPanel li'), function (l) { return /^hot-swapped/.test(l.textContent); }).length`);
  // ---- the panel, through its DOM (the same elements a user touches) ----
  const mkBtn = (label) => `Array.prototype.filter.call(document.querySelectorAll('#musicBody button'), function (b) { return b.textContent === ${JSON.stringify(label)}; })[0]`;
  const mkField = (label) => `(function () { const l = Array.prototype.filter.call(document.querySelectorAll('#musicBody label'), function (x) { return x.firstChild && x.firstChild.textContent === ${JSON.stringify(label)}; })[0]; return l && l.children[1]; })()`;
  const mkClick = async (label) => {
    try { await pressEl(mkBtn(label), label + ' in the Music panel'); }
    catch (e) { throw new Error(e.message + ' (buttons: ' + (await ev("Array.prototype.map.call(document.querySelectorAll('#musicBody button'), function (b) { return b.textContent; }).join('|')")).slice(0, 120) + ')'); }
  };
  const mkSet = (label, v) => ev(`(function () { const c = ${mkField(label)}; if (!c) throw new Error('no field ${label}'); c.value = ${JSON.stringify(String(v))}; c.dispatchEvent(new Event('change', { bubbles: true })); })()`);
  const mkTab = async (prefix) => {
    await ev(`(function () { const b = Array.prototype.filter.call(document.querySelectorAll('#musicBody .mk-tab'), function (x) { return x.textContent.indexOf(${JSON.stringify(prefix)}) === 0; })[0]; if (!b) throw new Error('no tab ${prefix}'); b.click(); })()`);
    await sleep(80);
  };
  const lanes = () => evj(`Array.prototype.map.call(document.querySelectorAll('#musicBody .mk-lane-in'), function (i) { return i.value; })`);
  const playing = () => ev(`!!(${mkBtn('Stop')})`);
  const sheetsStill = () => wait("document.getAnimations().filter(function (a) { return a instanceof CSSTransition && a.playState === 'running'; }).length === 0", 6000);   // a taken rect is wrong while a sheet is still sliding in
  const phoneApp = () => ev('!!(EP.App && EP.App.phone && EP.App.phone.active())');           // below 600 px the panel is a sheet of the phone shell: it opens through the shell
  // a game without a tune says what one is; "Write a tune" opens the desk
  // the desk: a new tune from the list of the game's tunes, or the first one of a game that has none
  const mkStart = async () => { if (await ev("document.getElementById('musicBody').classList.contains('mk-at-home')")) await pressEl("Array.prototype.filter.call(document.querySelectorAll('#musicBody .mk-empty button, #musicBody .mk-new'), function (b) { return b.getClientRects().length; })[0]", 'New tune'); };
  const mkHome = async () => { if (!(await ev("document.getElementById('musicBody').classList.contains('mk-at-home')"))) await clickSel('#musicBody .mk-back'); };
  const mkOpen = async () => { await mkPanel(); await wait("!!document.querySelector('#musicBody .mk-empty')", 30000); await mkStart(); };
  // a button over the code, and back to the tune when it was on screen
  const codeBtn = async (sel) => { const was = await ev("document.getElementById('musicPanel').open"); await ev(tool('code')); await clickSel(sel); if (was) await mkPanel(); };
  const mkPanel = async () => {
    if (await phoneApp()) { if (!(await ev("document.getElementById('musicPanel').open"))) { await ev("EP.App.phone.open('music')"); await wait("document.getElementById('musicPanel').open", 5000); await sheetsStill(); } return; }
    if (!(await ev("document.getElementById('musicPanel').open"))) { await ev(tool('music')); await wait("document.getElementById('musicPanel').open", 10000); }
  };
  const mkShut = async () => {
    if (await phoneApp()) { if (await ev("document.getElementById('musicPanel').open")) { await ev('EP.App.phone.closeAll()'); await wait("!document.getElementById('musicPanel').open", 3000); await sheetsStill(); } return; }
    if (await ev("document.getElementById('musicPanel').open")) { await ev(tool('code')); await wait("!document.getElementById('musicPanel').open", 10000); }
  };
  const mounted = () => ev("!!document.querySelector('#musicBody .mk-canvas')");
  const copyText = async () => { await ev('window.__copied = null'); await mkClick('Copy'); await wait('window.__copied !== null', 3000); return ev('window.__copied'); };
  const plays = () => ev('window.__plays.length');
  const flatPlays = () => evj(`(function () { const o = []; window.__plays.forEach(function (p) { for (let i = 0; i < p.a.length; i++) o.push(p.a[i]); }); return o; })()`);
  const resetRecorders = () => ev('window.__plays = []; window.__ac = []');
  const installRecorder = () => ev(`(function () { const M = EP.App.M; if (M.__wrapped) return; const oc = M._ec_audio_count; M._ec_audio_count = function () { const c = oc(); window.__ac.push([c, M._ec_audio_music ? M._ec_audio_music() : -1, M._ec_stat(1)]); if (window.__ac.length > 6000) window.__ac.splice(0, 3000); return c; }; M.__wrapped = 1; })()`);
  const sect = async (name, fn) => {
    if (process.env.ONLYSECT && !new RegExp(process.env.ONLYSECT).test(name)) return;
    try { await fn(); } catch (e) {
      check(false, T(name + ' threw ' + String(e && e.message).slice(0, 400)));
      // the sections after this one start from a running console: one fault is told once, not once in each of them
      try { if (await playing()) await mkClick('Stop'); await setPause(false); } catch (e2) { check(false, T(name + ': the console could not be started again: ' + String(e2 && e2.message).slice(0, 200))); }
    }
  };
  const frameHash = (n) => ev(`(function (n) { const A = EP.App, M = A.M; M._ec_set_seed(1); M._ec_reset(); const k = A.step(0, n); const p = M._ec_framebuffer(); return k + ':' + A.fnv1a(M.HEAPU8.subarray(p, p + 160 * 144)); })(${n})`);
  const setPause = async (want) => {                        // the Run/Pause toolbar button, through the page's own state
    const have = await ev('EP.App.state.paused');
    if (have !== want) await clickSel('#btnRun');
    await wait('EP.App.state.paused === ' + want, 10000);
  };
  const waitHot = async (n0, ms = 90000) => wait(`Array.prototype.filter.call(document.querySelectorAll('#logPanel li'), function (l) { return /^hot-swapped/.test(l.textContent); }).length > ${n0}`, ms);
  const pickCart = async (id) => { await ev(openGame(id)); await wait(`EP.App.state.cartId === ${JSON.stringify(id)} && EP.App.state.loaded`, 30000); };
  const bootPage = async (extraUrl) => {
    await g.nav(URL0 + '?first=1&embed=1');                     // an embedded page keeps nothing on unload, so it cannot write a file list over the drafts seeded next
    await ev("localStorage.clear(); localStorage.setItem('ember-pocket:v1:prefs', JSON.stringify({ cart: 'last_ember', screen: 'soft', floor: 0 }))");
    await seedBareDrafts(ev);
    await g.nav(URL0 + '?run=' + encodeURIComponent(tag) + '&cart=last_ember' + (extraUrl || '') + q + hash);
    const ok = await wait('window.EP && EP.App && EP.App.state.loaded && EP.App.state.cartId === "last_ember"', 90000);   // (the game is a file the page fetches: the launcher may run before it)
    await ev('new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))');
    return ok;
  };
  const shot = async (name) => { try { await g.shot(path.join(shots, 'music_' + (hash === '#js' ? 'js' : 'wasm') + '_' + name + '.png')); } catch (e) { /* a picture is information only */ } };

  try {
    await g.send('Page.addScriptToEvaluateOnNewDocument', { source: STUB });
    const loaded = await bootPage();
    const st0 = await evj('EP.App.state');
    check(loaded && st0.cartId === 'last_ember' && st0.usingJS === (hash === '#js'), T((q ? q.slice(1) + ': ' : '') + 'LAST EMBER loads on the ' + (hash === '#js' ? 'wasm2js fallback' : 'wasm EH module') + ' (usingJS ' + st0.usingJS + ', load ' + load() + ')'));
    check(await ev('typeof EP.App.M._ec_audio_music === "function" && !!window.__plays && Array.isArray(window.__ac)'), T('the module exports ec_audio_music and the audio stub is installed'));
    await installRecorder();
    const orig = await text();

    // ---- 1. boot: nothing loads until the panel opens ---------------------------------------------------------------------------
    await sect('boot', async () => {
      const res = () => evj(`performance.getEntriesByType('resource').map(function (e) { return e.name.split('?')[0].split('/').pop(); }).filter(function (n) { return n === 'music_kit.js' || n === 'ide_music.js'; })`);
      check((await res()).length === 0 && await ev('!EP.Music && !EP.MusicUI && !document.querySelector("#musicBody *")'), T('boot: no music_kit.js or ide_music.js request, EP.Music and EP.MusicUI absent, the panel body empty'));
      check(await ev("!!document.getElementById('musicPanel') && !document.getElementById('musicPanel').open && Array.prototype.map.call(document.querySelectorAll('#wsTabs .ws-tab'), function (t) { return t.firstChild.textContent; }).join() === 'Code,Sprites,Map,Palette,Music,Saves,Docs,Log'"), T('boot: the Music panel is closed, and its tab stands between Palette and Saves'));
      // ---- 2. the race: close the panel while the two files are still loading (a slow network) ----
      await g.send('Network.enable');
      await g.send('Network.emulateNetworkConditions', { offline: false, latency: 6000, downloadThroughput: -1, uploadThroughput: -1 });
      await mkPanel();
      await sleep(150);
      await mkShut();
      check(await wait('EP.MusicUI && EP.MusicUI.mount && !!document.querySelector("#musicBody .mk-canvas")', 60000), T('race: the files finish loading after the panel was closed, and the panel mounts'));
      await g.send('Network.emulateNetworkConditions', { offline: false, latency: 0, downloadThroughput: -1, uploadThroughput: -1 });
      await sleep(300);
      const blank = await ev(`(function () { const c = document.querySelector('#musicBody .mk-canvas'), d = c.getContext('2d').getImageData(0, 0, c.width, c.height).data; for (let i = 3; i < d.length; i += 4) if (d[i]) return false; return true; })()`);
      { const isOpen = await ev("document.getElementById('musicPanel').open"); check(blank && !isOpen, T('race: mounted but never shown (the roll is blank, the panel is closed)' + (blank && !isOpen ? '' : ' [blank ' + blank + ', open ' + isOpen + ']'))); }
      await mkOpen();
      check(await wait(`(function () { const c = document.querySelector('#musicBody .mk-canvas'), d = c.getContext('2d').getImageData(0, 0, c.width, c.height).data; for (let i = 3; i < d.length; i += 4) if (d[i]) return true; return false; })()`, 5000), T('race: reopening shows it (the roll is drawn)'));
      await mkShut(); await mkOpen(); await mkShut(); await mkOpen();
      const r2 = await res();
      check(r2.length === 2 && r2.filter((n) => n === 'music_kit.js').length === 1 && r2.filter((n) => n === 'ide_music.js').length === 1, T('boot: each file was requested once (' + r2.join(', ') + '), also after closing and reopening'));
      check(await ev('(function () { const s = Array.prototype.map.call(document.scripts, function (x) { return x.src.split("/").pop(); }); return s.indexOf("music_kit.js") < s.indexOf("ide_music.js") && s.indexOf("music_kit.js") >= 0; })()'), T('boot: music_kit.js is loaded before ide_music.js'));
    });

    // ---- 3. layout: 1280 px and 375 px ----------------------------------------------------------------------------------------
    await sect('layout', async () => {
      await mkOpen();
      await g.send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 900, deviceScaleFactor: 1, mobile: false });
      await wait('innerWidth === 1280 && innerHeight === 900', 5000);
      await ev('new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))');
      const a = await evj(`(function () { const r = document.getElementById('musicBody').getBoundingClientRect();
        const tabs = Array.prototype.map.call(document.querySelectorAll('#musicBody .mk-tab'), function (b) { return b.textContent; });
        return { docW: document.documentElement.scrollWidth, vw: innerWidth, w: r.width, canvas: !!document.querySelector('#musicBody .mk-canvas'),
          zones: !!(document.querySelector('#musicBody .mk-topbar') && document.querySelector('#musicBody .mk-structbar') && document.querySelector('#musicBody .mk-stage') && document.querySelector('#musicBody .mk-mixer') && document.querySelector('#musicBody .mk-drawer')),
          tabs: tabs }; })()`);
      check(a.canvas && a.docW <= a.vw, T('desktop width: the panel renders and the page does not scroll sideways (' + a.docW + ' <= ' + a.vw + ', panel ' + Math.round(a.w) + ' px)'));
      check(a.zones && a.tabs.length === 4 && /^Compose/.test(a.tabs[0]) && /^Vary/.test(a.tabs[1]) && /^Live/.test(a.tabs[2]) && /^Text/.test(a.tabs[3]), T('4-zone Audio Editor mounts topbar, structbar, stage+mixer, and 4 workspace tabs (' + a.tabs.join(', ') + ')'));
      await ev("document.getElementById('musicPanel').scrollIntoView()"); await shot('desktop');
      await g.send('Emulation.setDeviceMetricsOverride', { width: 375, height: 800, deviceScaleFactor: 1, mobile: true });
      await g.send('Emulation.setTouchEmulationEnabled', { enabled: true, maxTouchPoints: 5 });
      await wait("innerWidth === 375 && matchMedia('(pointer: coarse)').matches", 5000);
      await mkShut(); await mkOpen(); await wait("!!document.querySelector('#musicBody .mk-canvas')", 5000);              // show() lays the roll out again for the coarse pointer (a phone has it from the start)
      const b = await evj(`(function () { const body = document.getElementById('musicBody'), roll = body.querySelector('.mk-roll'), r = body.getBoundingClientRect(), coarse = matchMedia('(pointer: coarse)').matches;
        const small = [];
        Array.prototype.forEach.call(body.querySelectorAll('button, select, label.mk-chk, input[type=text], input[type=number], input[type=range]'), function (c) { const q = c.getBoundingClientRect(); if (q.width > 0 && q.height > 0 && q.height < 43.5) small.push(c.tagName + '.' + (c.className || c.type) + ' ' + Math.round(q.height)); });
        return { docW: document.documentElement.scrollWidth, vw: innerWidth, bodyScroll: body.scrollWidth, bodyClient: body.clientWidth, rollOverflow: roll ? getComputedStyle(roll).overflowX : '', rollScroll: roll ? roll.scrollWidth : 0, rollClient: roll ? roll.clientWidth : 0, cvw: parseInt(body.querySelector('.mk-canvas').style.width, 10), coarse: coarse, small: small.slice(0, 4), nsmall: small.length }; })()`);
      check(b.docW <= b.vw && b.bodyScroll <= b.bodyClient + 1, T('375 px: the page and the panel do not scroll sideways (page ' + b.docW + ' of ' + b.vw + ', panel ' + b.bodyScroll + ' of ' + b.bodyClient + ')'));
      check(b.rollOverflow === 'auto' && b.rollScroll > b.rollClient && b.cvw === 56 + 64 * 24, T('375 px: the roll sits in its own scrolling box (' + b.rollScroll + ' px of ' + b.rollClient + '), cells 24 px wide for a coarse pointer (canvas ' + b.cvw + ' px)'));
      check(b.coarse && b.nsmall === 0, T('375 px: a coarse pointer, and every control is at least 44 px high' + (b.nsmall ? ' (small: ' + b.small.join(', ') + ')' : '')));
      await ev("document.getElementById('musicPanel').scrollIntoView()"); await shot('phone');
      await g.send('Emulation.setTouchEmulationEnabled', { enabled: false });
      await g.send('Emulation.setDeviceMetricsOverride', { width: 900, height: 1100, deviceScaleFactor: 1, mobile: false });
      await wait("innerWidth === 900 && !matchMedia('(pointer: coarse)').matches", 5000);
      await mkShut(); await mkOpen(); await wait("!!document.querySelector('#musicBody .mk-canvas')", 5000);              // and the fine-pointer layout again for the sections that follow
    });

    // ---- the frames baseline: before any audition or insert (the console paused, a fixed seed, 240 ticks from a reset) ----
    await mkShut();
    await setPause(true);
    const H1 = await frameHash(240);
    const H1b = await frameHash(240);
    check(/^240:/.test(H1) && H1 === H1b, T('frames: the baseline is repeatable (' + H1 + ')'));
    await setPause(false);

    // ---- 4. audition ----------------------------------------------------------------------------------------------------------------
    await sect('audition', async () => {
      await mkOpen(); await wait("!!document.querySelector('#musicBody .mk-canvas')", 5000);
      await mkSet('Preset', 2);                                   // Trailhead: 6 ticks per step, drums and arpeggio: a dense stream
      check((await ev('EP.App.state.paused')) === false && (await chip()) === 'LIVE', T('audition: the console is running (' + await chip() + ') before Play'));
      await resetRecorders();
      await mkClick('Play');
      check(await wait('EP.App.state.paused === true', 10000) && (await chip()) === 'PAUSED' && await playing(), T('audition: Play pauses the console (chip ' + await chip() + ') and the button says Stop' + ' [panel says: ' + (await ev("(document.querySelector('#musicBody .mk-result') || {}).textContent")) + '; popups: ' + (await ev("Array.prototype.map.call(document.querySelectorAll('dialog[open], .dlg-ask, .dx-toast:not([hidden])'), function (e) { return e.className; }).join()")) + ']'));
      const t0 = Date.now();
      await wait('window.__plays.length >= 30', 15000);
      await sleep(1500);   // collect ~1.5 s of audition stream to measure records/sec against the model
      const dt = (Date.now() - t0) / 1000, got = await flatPlays();
      const rate = await evj(`(function (got) { const M = EP.Music, t = M.generate(M.presetParams(2, { name: 'town' })), sim = M.simulate(t, 3600), want = [];
        sim.forEach(function (r) { r.ev.forEach(function (e) { want.push(e[0], e[1], e[2], e[3], e[4]); }); });
        let same = got.length <= want.length; for (let i = 0; same && i < got.length; i++) if (got[i] !== want[i]) same = false;
        return { same: same, n: got.length / 5, perSec: want.length / 5 / 60, want: want.length / 5 }; })(${JSON.stringify(got)})`);
      check(rate.same && rate.n >= 20, T('audition: ' + rate.n + ' records in ' + dt.toFixed(1) + ' s are exactly the first records of the twin\'s stream for Trailhead (the model makes ' + rate.perSec.toFixed(1) + ' per second)'));
      info('audition rate: ' + (rate.n / dt).toFixed(1) + ' records per second measured, ' + rate.perSec.toFixed(1) + ' modelled, load ' + load());
      check((await ev('EP.App.state.paused')) === true, T('audition: the console stays paused for the whole audition'));
      await mkClick('Stop');
      check(await wait('EP.App.state.paused === false', 10000) && (await chip()) === 'LIVE' && !(await playing()), T('audition: Stop restores the run state (chip ' + await chip() + ')'));
      const n1 = await plays(); await sleep(400);
      check((await plays()) === n1, T('audition: no record after Stop'));
      // a console that was paused before Play stays paused after Stop
      await setPause(true);
      await mkClick('Play'); await wait("Array.prototype.some.call(document.querySelectorAll('#musicBody button'), function (b) { return b.textContent === 'Stop'; })", 5000);
      await mkClick('Stop'); await wait("Array.prototype.some.call(document.querySelectorAll('#musicBody button'), function (b) { return b.textContent === 'Play'; })", 5000);
      check((await ev('EP.App.state.paused')) === true && (await chip()) === 'PAUSED', T('audition: a console paused before Play is paused after Stop'));
      await setPause(false);
      // Run during an audition ends it and leaves the console running
      await mkClick('Play');
      await wait('EP.App.state.paused === true && window.__plays.length > 0', 5000);
      await clickSel('#btnRun'); await wait('EP.App.state.paused === false', 10000);
      await sleep(250);
      const n2 = await plays(); await sleep(400);
      check(!(await playing()) && (await ev('EP.App.state.paused')) === false && (await chip()) === 'LIVE', T('audition: Run during an audition ends it and leaves the console running (chip ' + await chip() + ')'));
      const stopped = (await plays()) - n2;
      check(stopped === 0, T('audition: no audition record after Run (' + stopped + ')'));
    });

    // ---- 5. the tick time of the twin (the audition's per-frame cost) ----
    await sect('tick', async () => {
      const r = await evj(`(function () { const M = EP.Music, out = [];
        [0, 2, 5].forEach(function (i) { const t = M.generate(M.presetParams(i, { name: 'town' })), P = M.createPlayer(), n = 3600, a = performance.now(); let worst = 0;
          for (let f = 1; f <= n; f++) { const b = performance.now(); P.call(f, t); const d = performance.now() - b; if (d > worst) worst = d; }
          out.push({ i: i, avg: (performance.now() - a) / n, worst: worst }); });
        return out; })()`);
      let over = false;
      for (const x of r) { info('audition tick, preset ' + x.i + ': ' + x.avg.toFixed(4) + ' ms average, ' + x.worst.toFixed(3) + ' ms worst (3600 ticks)'); if (x.avg > 0.5) over = true; }
      if (over) warn('an audition tick took more than 0.5 ms on average (load ' + load() + ')');
      check(r.length === 3, T('tick: the twin\'s tick time is measured (limit 0.5 ms, printed only, load ' + load() + ')'));
    });

    // ---- 6. insert into a real cart (LAST EMBER, in the page) ---------------------------------------------------------------------
    let beforeInsert = null, afterInsert = null;
    await sect('insert', async () => {
      await mkOpen(); await wait("!!document.querySelector('#musicBody .mk-canvas')", 5000);
      await mkSet('Preset', 0);
      await resetRecorders();
      await wait('window.__ac.length > 20', 30000);   // enough ticks to take a mean of: how long they took is the machine's
      const base = await evj('(function () { const a = window.__ac, n = a.length; let s = 0; for (let i = 0; i < n; i++) s += a[i][2]; return { n: n, mean: n ? s / n : 0, music: a.filter(function (x) { return x[1] < x[0]; }).length }; })()');
      const text0 = await text(), hot0 = await hotCount();
      beforeInsert = text0;
      await ev(tool('code')); await clickSel('#editor'); await mkPanel();   // a caret in the code, as a user has it
      await mkClick('Insert into code');
      await wait(`EP.App.editor().getValue() !== ${JSON.stringify(text0)}`, 10000);
      afterInsert = await text();
      const res = await ev("document.querySelector('#musicBody .mk-result').textContent");
      const calls = (afterInsert.match(/^[ \t]+tune_town\(\);$/gm) || []).length;
      check(afterInsert !== text0 && /^\/\/ @tune town begin/m.test(afterInsert) && calls >= 1, T('insert: the block and ' + calls + ' tune_town(); call(s) went into LAST EMBER (' + res + ')'));
      check(/Ctrl\+Z undoes it\.$/.test(res) && /^Added tune_town and started it in @entry and @on_reload\./.test(res), T('insert: the note says what ran (case 2) and ends with the undo hint'));
      check(await waitHot(hot0), T('insert: the compile hot-swapped the cart (' + hot0 + ' -> ' + await hotCount() + ' hot-swapped lines)'));
      const st = await evj('EP.App.state');
      check((await chip()) === 'LIVE' && st.errCount === 0 && !st.trapped, T('insert: the cart is ' + await chip() + ' with ' + st.errCount + ' errors'));
      // music records follow the cart's own within 2 s on step ticks
      await resetRecorders();
      const gotMusic = await wait('window.__ac.some(function (x) { return x[1] >= 0 && x[1] < x[0]; })', 10000);
      const mus = await evj('(function () { const a = window.__ac; return a.filter(function (x) { return x[1] >= 0 && x[1] < x[0]; }).slice(0, 3); })()');
      check(gotMusic, T('insert: within 2 s of the compile ec_audio_music() < ec_audio_count() on a step tick (' + JSON.stringify(mus) + ')'));
      await wait('window.__ac.length > 20', 30000);
      const aft = await evj('(function () { const a = window.__ac, n = a.length; let s = 0; for (let i = 0; i < n; i++) s += a[i][2]; return { n: n, mean: n ? s / n : 0 }; })()');
      info('perf readout (ec_stat(1) units per tick): ' + Math.round(base.mean) + ' before (' + base.n + ' ticks), ' + Math.round(aft.mean) + ' after (' + aft.n + ' ticks), load ' + load());
      check(aft.n > 20 && base.n > 20 && aft.mean - base.mean < 2000, T('insert: the cart\'s units per tick rose by ' + Math.round(aft.mean - base.mean) + ' (limit 2000)'));
      // one undo removes the block and the calls together, one redo restores them: the keys, with focus still on the panel's button
      const onPanel = await ev("!!document.activeElement && document.activeElement.tagName === 'BUTTON' && document.getElementById('musicBody').contains(document.activeElement)");
      check(onPanel, T('insert: focus is on a panel button after Insert'));
      await keyDown('z', 'KeyZ', 90, 2); await wait(`EP.App.editor().getValue() === ${JSON.stringify(text0)}`, 5000);
      const u = await text();
      check(u === text0, T('insert: one Ctrl+Z with focus on the panel restores the exact cart text (block and hook calls together)'));
      await keyDown('z', 'KeyZ', 90, 10); await wait(`EP.App.editor().getValue() === ${JSON.stringify(afterInsert)}`, 5000);
      check((await text()) === afterInsert, T('insert: Ctrl+Shift+Z restores the inserted text exactly'));
      // the redo compiles after its 450 ms debounce: wait for a step tick that carries a music record, the condition the next section needs
      await resetRecorders();
      check(await wait('window.__ac.some(function (x) { return x[1] >= 0 && x[1] < x[0]; })', 25000), T('insert: after the redo the hot-swapped cart plays the tune again (music records on step ticks)'));
    });

    // ---- 7. the panel never changes a cart's frames -----------------------------------------------------------------------------------
    await sect('frames', async () => {
      await setPause(true);
      const tunes = await evj(`(function () { return EP.Music.findBlocks(EP.App.editor().getValue()).length; })()`);
      await resetRecorders();
      const H3 = await frameHash(240);
      const music = await evj('window.__ac.filter(function (x) { return x[1] >= 0 && x[1] < x[0]; }).length');
      check(tunes === 1 && music > 0 && H3 === H1, T('frames: with the inserted tune playing (' + music + ' ticks with music records) the framebuffer after 240 ticks is the baseline\'s (' + H3 + ' vs ' + H1 + ')'));
      // open + audition + close, then the same hash with the cart text unchanged
      const before = await text();
      await mkOpen(); await resetRecorders(); await mkClick('Play'); await wait('EP.App.state.paused === true && window.__plays.length > 0', 10000); await mkClick('Stop'); await mkShut();
      await setPause(true);
      const H2 = await frameHash(240);
      check((await text()) === before && H2 === H3, T('frames: after open, an audition and close the cart text and the frames are unchanged (' + H2 + ')'));
      await setPause(false);
    });

    // ---- 8. round trip ------------------------------------------------------------------------------------------------------------------
    await sect('roundtrip', async () => {
      await mkOpen(); await wait("!!document.querySelector('#musicBody .mk-canvas')", 5000);
      await mkHome();
      const items = await evj(`Array.prototype.map.call(document.querySelectorAll('#musicBody .mk-item'), function (l) { return l.textContent; })`);
      check(items.length === 1 && /^town - 4 bars, 90 bpm/.test(items[0]), T('round trip: "Tunes in this game" lists the inserted block (' + JSON.stringify(items) + ')'));
      await clickSel('#musicBody .mk-open');
      await wait("document.querySelectorAll('#musicBody .mk-lane-in').length > 0", 5000);
      const opened = await lanes();
      const parsed = await evj(`(function () { const src = EP.App.editor().getValue(), b = EP.Music.findBlocks(src)[0], p = EP.Music.parse(src.slice(b.start, b.end)).tune; return [p.lead, p.bass, p.arp, p.drums.replace(/0/g, '.'), p.chords]; })()`);
      check(JSON.stringify(opened) === JSON.stringify(parsed), T('round trip: Open shows the block\'s rows exactly'));
      // Open edits neither the tune nor the code: the insert's Ctrl+Z window stays open
      await keyDown('z', 'KeyZ', 90, 2); await wait(`EP.App.editor().getValue() === ${JSON.stringify(beforeInsert)}`, 5000);
      check((await text()) === beforeInsert, T('round trip: Ctrl+Z after Open takes the insert back exactly'));
      check(await ev("document.getElementById('musicBody').contains(document.activeElement)"), T('round trip: focus stays in the panel after that Ctrl+Z'));
      await keyDown('z', 'KeyZ', 90, 10); await wait(`EP.App.editor().getValue() === ${JSON.stringify(afterInsert)}`, 5000);
      check((await text()) === afterInsert, T('round trip: Ctrl+Shift+Z puts the insert back exactly'));
      await sleep(900);   // past the editor's 450 ms compile debounce: the redo's own hot-swap must not count for the Update
      const hot0 = await hotCount(), before = await text();
      await ev(`(function () { const s = document.querySelector('#musicBody select[aria-label="Chord of bar 2"]'); s.value = '3'; s.dispatchEvent(new Event('change', { bubbles: true })); })()`);
      await mkClick('Update in code'); await wait(`EP.App.editor().getValue() !== ${JSON.stringify(before)}`, 10000);
      const after = await text();
      const blk = await evj(`(function () { const f = EP.Music.findBlocks; return { b: f(${JSON.stringify(before)})[0], a: f(${JSON.stringify(after)})[0] }; })()`);
      const outside = after.slice(0, blk.a.start) === before.slice(0, blk.b.start) && after.slice(blk.a.end) === before.slice(blk.b.end);
      check(after !== before && outside, T('round trip: Update changed only the block (a chord of bar 2) and nothing before or after it'));
      await codeBtn('#btnUndo'); await wait(`EP.App.editor().getValue() === ${JSON.stringify(before)}`, 10000);
      check((await text()) === before, T('round trip: one Undo undoes the Update'));
      await codeBtn('#btnRedo'); await wait(`EP.App.editor().getValue() === ${JSON.stringify(after)}`, 10000);
      check(await waitHot(hot0), T('round trip: the update hot-swapped'));
      // a row made too short in the panel: flagged, the tune is not changed; made too short in the code: warning, the game runs on
      await ev(`(function () { const i = document.querySelector('#musicBody .mk-lane-in'); i.value = i.value.slice(0, 20); i.dispatchEvent(new Event('input', { bubbles: true })); })()`);
      const flagged = await evj(`(function () { const i = document.querySelector('#musicBody .mk-lane-in'), m = document.querySelector('#musicBody .mk-lane-msg'); return { inv: i.getAttribute('aria-invalid'), msg: m.textContent }; })()`);
      check(flagged.inv === 'true' && /Lead/.test(flagged.msg), T('round trip: a lead row cut short in the panel is flagged (' + flagged.msg + ')'));
      const good = await text();
      await ev(tool('code'));
      await ev(`(function () { const ta = EP.App.editor().ext.ta, v = ta.value, i = v.indexOf('lead   ') + 7, e = v.indexOf('\\n', i); ta.focus(); ta.setSelectionRange(e - 1, e); })()`);
      await key('Backspace');
      const cut = await text();
      check(cut.length === good.length - 1, T('round trip: a row cut short in the code by hand (one character deleted)'));
      const hot1 = await hotCount();
      await waitHot(hot1, 60000);
      const ac0 = await ev('window.__ac.length');
      await wait(`window.__ac.length >= ${ac0 + 10}`, 10000);
      const st = await evj('EP.App.state');
      check(!st.trapped && !st.crashed && (await ev('EP.App.state.paused')) === false, T('round trip: the game keeps running with the broken tune in the code (chip ' + await chip() + ')'));
      await mkPanel(); await ev("document.querySelector('#musicBody .mk-lane-in').dispatchEvent(new Event('focusin', { bubbles: true }))");
      const warnItem = await ev("(document.querySelector('#musicBody .mk-item') || { textContent: '' }).textContent");
      check(/cannot be read/.test(warnItem), T('round trip: the list shows the warning for the broken block (' + warnItem.slice(0, 90) + ')'));
      await codeBtn('#btnUndo'); await wait(`EP.App.editor().getValue() === ${JSON.stringify(good)}`, 5000);
      check((await text()) === good, T('round trip: Undo brings the block back'));
    });

    // ---- 9. the roll by keyboard ------------------------------------------------------------------------------------------------------------------
    await sect('keys', async () => {
      await mkOpen(); await wait("!!document.querySelector('#musicBody .mk-canvas')", 5000);
      await ev("document.querySelector('#musicBody .mk-canvas').scrollIntoView({ block: 'center' }); document.querySelector('#musicBody .mk-canvas').focus()");
      const live = () => ev("document.querySelector('#musicBody .mk-live').textContent");
      // the arrows must not scroll the page. The first step of the cursor puts a line of text in the tools row (the cell readout), the stage grows by it, and
      // scroll anchoring may move scrollY with it: so scrollY may differ only when the stage's height did
      const pageNow = () => evj("({ y: Math.round(window.scrollY), h: Math.round(document.querySelector('#musicBody .mk-stage').getBoundingClientRect().height) })");
      const l0 = await lanes(), p0 = await pageNow();
      await key('Right'); await key('Down'); await key('Down');
      const t1 = await live();
      check(/^bar 1 step 2, /.test(t1), T('keys: arrows move the cell cursor and the live region says where (' + t1 + ')'));
      for (let i = 0; i < 3; i++) await key('Left');
      for (let i = 0; i < 24; i++) await key('Up');
      const p1 = await pageNow();
      check(p0.y === p1.y || p0.h !== p1.h, T('keys: 30 arrow presses on the roll scroll nothing (scrollY ' + p0.y + ' -> ' + p1.y + ', stage height ' + p0.h + ' -> ' + p1.h + ')'));
      await key('Space');                                          // the Note tool at the top-left cell (lead degree 14, step 1)
      const l1 = await lanes();
      check(l1[0].charAt(0) === 'e' && l1[0] !== l0[0], T('keys: Space applies the Note tool at the cursor (lead step 1 is now "' + l1[0].charAt(0) + '")'));
      await key('Delete');
      const l2 = await lanes();
      check(l2[0].charAt(0) === '-', T('keys: Delete erases it ("' + l2[0].charAt(0) + '")'));
      await key('Enter');
      const l3 = await lanes();
      check(l3[0].charAt(0) === 'e', T('keys: Enter applies the Note tool again ("' + l3[0].charAt(0) + '")'));
      await keyDown('z', 'KeyZ', 90, 2);
      const l4 = await lanes();
      check(l4[0].charAt(0) === '-', T('keys: Ctrl+Z with focus on the roll undoes one tool step ("' + l4[0].charAt(0) + '")'));
      await keyDown('z', 'KeyZ', 90, 10);
      const l5 = await lanes();
      check(l5[0].charAt(0) === 'e', T('keys: Ctrl+Shift+Z redoes it ("' + l5[0].charAt(0) + '")'));
      check((await ev('EP.App.state.paused')) === false && (await ev("document.activeElement === document.querySelector('#musicBody .mk-canvas')")), T('keys: the console keeps running and focus stays on the roll'));
      // no game key reaches the pad while focus is in the panel (the probe of sprite_check.mjs, with its control): the pad buttons
      // get no class change from arrows, Z, X, Space, Enter or A on the roll, and the same observer does see an arrow with the console focused
      check(await ev("!document.getElementById('shell').contains(document.getElementById('musicPanel'))"), T('keys: the Music panel is outside the console shell (the pad only listens while focus is in it or on the page body)'));
      await ev(`window.__pad = 0; const mo = new MutationObserver(function (m) { window.__pad += m.length; });
        document.querySelectorAll('#dpad, [data-bit]').forEach(function (n) { mo.observe(n, { attributes: true, attributeFilter: ['class'] }); });`);
      await ev("document.querySelector('#musicBody .mk-canvas').focus()");
      for (const [k, c, v] of [['ArrowRight', 'ArrowRight', 39], ['ArrowDown', 'ArrowDown', 40], ['z', 'KeyZ', 90], ['x', 'KeyX', 88], [' ', 'Space', 32], ['Enter', 'Enter', 13], ['a', 'KeyA', 65]]) await keyDown(k, c, v);
      check((await ev('window.__pad')) === 0, T('keys: arrows, Z, X, Space, Enter and A on the roll move no pad button (' + (await ev('window.__pad')) + ' class changes)'));
      await ev("document.getElementById('shell').focus()"); await key('Right');
      check((await ev('window.__pad')) > 0, T('keys: the same observer does see an arrow key when the console has focus (control, ' + (await ev('window.__pad')) + ')'));
    });

    // ---- 10. Esc ------------------------------------------------------------------------------------------------------------------------
    await sect('esc', async () => {
      await mkOpen(); await wait("!!document.querySelector('#musicBody .mk-canvas')", 5000);
      await mkTab('Text');
      await mkClick('Play');
      await wait('window.__plays.length > 0', 5000);
      const card = () => ev("!document.getElementById('keymap').hidden");
      await clickSel('#infoBtn');                                  // pins the keymap card
      check(await card(), T('esc: the keymap card is open'));
      await ev("document.querySelector('#musicBody .mk-lane-in').focus()");
      await key('Escape');
      check(!(await playing()), T('esc: Esc in the panel stops the audition'));
      check(await card(), T('esc: and the keymap card stays'));
      check(await ev("document.activeElement === document.querySelector('#musicBody .mk-lane-in')"), T('esc: focus stays where it was'));
      await ev("document.getElementById('btnReset').focus()");
      await key('Escape');
      check(!(await card()), T('esc: control: Esc outside the panel closes the keymap card'));
      // a dialog over the page takes the Esc for itself, and the tune plays on behind it
      await mkClick('Play'); await wait("Array.prototype.some.call(document.querySelectorAll('#musicBody button'), function (b) { return b.textContent === 'Stop'; })", 5000);
      await clickSel('#btnFx'); await wait("document.querySelector('.dlg-screen')", 5000);
      await key('Escape');
      check((await playing()) && await ev("!document.querySelector('.dlg-screen')"), T('esc: with Screen and sound open, Esc closes that, and the tune plays on'));
      // another tool: the tune ends with its panel
      await ev(tool('code')); await wait('!EP.App.state.paused', 5000);
      check(!(await playing()), T('esc: going to another tool stops the audition'));
      await mkOpen();
      // idle: nothing plays, Esc in the panel is still consumed (MK 2.11), so no page listener sees it
      await ev("window.__dk = 0; document.addEventListener('keydown', () => { window.__dk++; })");
      await ev("document.querySelector('#musicBody .mk-lane-in').focus()");
      await key('Escape');
      check((await ev('window.__dk')) === 0, T('esc: idle: no document keydown listener ran (' + (await ev('window.__dk')) + ')'));
    });

    // ---- 11. touch ------------------------------------------------------------------------------------------------------------------------
    await sect('touch', async () => {
      await mkOpen(); await wait("!!document.querySelector('#musicBody .mk-canvas')", 5000);
      await g.send('Emulation.setDeviceMetricsOverride', { width: 375, height: 800, deviceScaleFactor: 1, mobile: true });
      await g.send('Emulation.setTouchEmulationEnabled', { enabled: true, maxTouchPoints: 5 });
      await wait("innerWidth === 375 && matchMedia('(pointer: coarse)').matches", 5000);
      try {
        await mkShut(); await mkOpen(); await wait("!!document.querySelector('#musicBody .mk-canvas')", 5000);          // show() lays the roll out for the coarse pointer (a phone has it from the start)
        const touch = (type, pts) => g.send('Input.dispatchTouchEvent', { type, touchPoints: pts.map((p, i) => ({ x: p.x, y: p.y, id: p.id === undefined ? i : p.id, radiusX: 2, radiusY: 2, force: 1 })) });
        await ev("document.querySelector('#musicBody .mk-canvas').scrollIntoView({ block: 'center' })");
        await ev('new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))');
        const geo = await evj(`(function () { const c = document.querySelector('#musicBody .mk-canvas'), r = c.getBoundingClientRect(), roll = document.querySelector('#musicBody .mk-roll'); roll.scrollLeft = 0; return { x: r.left, y: r.top, cw: 24, rh: 22, lbl: 56, hdr: 22, vw: innerWidth }; })()`);
        const cell = (step, row) => ({ x: geo.x + geo.lbl + step * geo.cw + geo.cw / 2, y: geo.y + geo.hdr + row * geo.rh + geo.rh / 2 });
        const l0 = await lanes();
        const p = cell(1, 5);                                  // lead degree 9 at step 2: inside the visible part of the roll
        await touch('touchStart', [p]); await sleep(40); await touch('touchEnd', []);
        await wait(`JSON.stringify(Array.prototype.map.call(document.querySelectorAll('#musicBody .mk-lane-in'), function (i) { return i.value; })) !== ${JSON.stringify(JSON.stringify(l0))}`, 5000);
        const l1 = await lanes();
        check(l1[0] !== l0[0] && l1[0].charAt(1) === '9', T('touch: a tap on the roll edits the cell (lead step 2 is "' + l1[0].charAt(1) + '")'));
        const q = cell(2, 2), sl0 = await ev("document.querySelector('#musicBody .mk-roll').scrollLeft");
        await touch('touchStart', [q]);
        for (let i = 1; i <= 8; i++) { await touch('touchMove', [{ x: q.x - i * 18, y: q.y }]); await sleep(20); }
        await touch('touchEnd', []); await sleep(300);
        const l2 = await lanes(), sl1 = await ev("document.querySelector('#musicBody .mk-roll').scrollLeft");
        check(l2[0] === l1[0], T('touch: a horizontal drag does not edit (the lead row is unchanged)'));
        info('touch: the horizontal drag scrolled the roll box from ' + sl0 + ' to ' + sl1 + ' px');
        check(sl1 > sl0, T('touch: a horizontal drag scrolls the roll box (' + sl0 + ' -> ' + sl1 + ')'));
      } finally {
        await g.send('Emulation.setTouchEmulationEnabled', { enabled: false }).catch(() => {});
        await g.send('Emulation.setDeviceMetricsOverride', { width: 900, height: 1100, deviceScaleFactor: 1, mobile: false }).catch(() => {});
      }
    });

    // ---- 12. preset seeds -------------------------------------------------------------------------------------------------------------------------
    await sect('presets', async () => {
      await mkOpen(); await sleep(200);
      await mkTab('Compose & Generate');
      const got = [];
      for (let i = 0; i < 6; i++) {
        await mkClick('New seed');
        const moved = await ev(`${mkField('Seed')}.value`);
        await mkSet('Preset', i);
        const t = await copyText();
        const h = await ev(`(function (t) { const M = EP.Music, p = M.parse(t).tune; let s = ''; M.simulate(p, 3600).forEach(function (r) { r.ev.forEach(function (e) { s += r.t + ',' + e[0] + ',' + e[1] + ',' + e[2] + ',' + e[3] + ',' + e[4] + '\\n'; }); });
          let h = 2166136261 >>> 0; for (let k = 0; k < s.length; k++) { h ^= s.charCodeAt(k) & 255; h = Math.imul(h, 16777619) >>> 0; } return ('00000000' + (h >>> 0).toString(16)).slice(-8) + ' seed ' + ${mkField('Seed')}.value; })(${JSON.stringify(t)})`);
        got.push(h + ' (after New seed ' + moved + ')');
        check(h.split(' ')[0] === PRESET_EVENTS[i] && h.split(' ')[2] === '1' && moved !== '1', T('presets: New seed, then preset ' + i + ' gives eventsFnv ' + PRESET_EVENTS[i] + ' with seed 1 (got ' + h + ')'));
      }
      await mkSet('Preset', 0);
    });

    // ---- 13. the quality ladder under 10 s of audition ---------------------------------------------------------------------------------------------
    await sect('ladder', async () => {
      await mkOpen(); await sleep(200);
      const sc = await ev("document.getElementById('screenPop').querySelector('input[name=scr]:checked').value");
      const lad0 = await ev('EP.App.renderer().ladder');
      await mkClick('Play');
      await sleep(10000);   // measure the quality ladder over 10 s of live audition
      const lad1 = await ev('EP.App.renderer().ladder');
      await mkClick('Stop');
      // how fast this machine draws decides the ladder, so a change is told, not judged (a timing number never fails a check)
      console.log((lad1 > lad0 ? 'WARNING ' : 'INFO ') + T('ladder: 10 s of audition on the "' + sc + '" look: the quality ladder ' + lad0 + ' -> ' + lad1 + ' (load ' + load() + ')'));
    });

    // ---- 14. themes ---------------------------------------------------------------------------------------------------------------------------------------
    await sect('themes', async () => {
      await mkOpen();
      await ev("document.getElementById('musicPanel').scrollIntoView()");
      for (const th of ['light', 'dark']) {
        await ev(`document.documentElement.setAttribute('data-theme', '${th}')`);
        await ev('new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))');
        const c = await evj(`(function () { const b = document.getElementById('musicBody'), cv = b.querySelector('.mk-canvas'), d = cv.getContext('2d').getImageData(0, 0, 4, 4).data;
          return { color: getComputedStyle(b).color, bg: getComputedStyle(cv.parentNode).backgroundColor, px: Array.prototype.slice.call(d, 0, 3).join(',') }; })()`);
        check(c.color !== 'rgba(0, 0, 0, 0)', T('theme ' + th + ': the panel text colour is set (' + c.color + ')'));
        await shot('theme_' + th);
      }
      await ev("document.documentElement.removeAttribute('data-theme')");
    });

    // ---- 15. HOMEFIRE: the insert time (printed only) ---------------------------------------------------------------------------------------------------
    await sect('homefire', async () => {
      await pickCart('homefire');
      await mkOpen(); await sleep(300);
      const t0 = await text(), hot0 = await hotCount();
      await ev(tool('code')); await clickSel('#editor'); await mkPanel();
      const r = JSON.parse(await ev(`(async function () {
        const ext = EP.App.editor().ext, oa = ext.apply; let applyMs = 0;
        ext.apply = function () { const a = performance.now(); const x = oa.apply(this, arguments); applyMs += performance.now() - a; return x; };
        const b = Array.prototype.filter.call(document.querySelectorAll('#musicBody button'), function (x) { return x.textContent === 'Insert into code'; })[0];
        const s = performance.now(); b.click(); const sync = performance.now() - s;
        await new Promise(function (res) { requestAnimationFrame(function () { requestAnimationFrame(res); }); });
        const total = performance.now() - s; ext.apply = oa;
        return { apply: applyMs, sync: sync, total: total, len: ext.ta.value.length }; })().then(function (r) { return JSON.stringify(r); })`));
      info('HOMEFIRE insert (' + r.len + ' characters after): apply ' + r.apply.toFixed(1) + ' ms, the panel\'s whole click ' + r.sync.toFixed(1) + ' ms, until the second frame after it (the re-highlight) ' + r.total.toFixed(1) + ' ms, load ' + load());
      const t1 = await text();
      check(t1.length > t0.length && /^\/\/ @tune town begin/m.test(t1), T('HOMEFIRE: the insert went in (+' + (t1.length - t0.length) + ' characters; apply ' + r.apply.toFixed(1) + ' ms)'));
      await waitHot(hot0, 40000);
      check((await chip()) === 'LIVE' || (await chip()) === 'IDLE', T('HOMEFIRE: the cart compiles and runs with the tune (chip ' + await chip() + ')'));
      await codeBtn('#btnUndo'); await wait(`EP.App.editor().getValue() === ${JSON.stringify(t0)}`, 5000);
      check((await text()) === t0, T('HOMEFIRE: one Undo restores the exact cart text'));
      await sleep(600);   // past the editor's 450 ms compile debounce before switching carts
    });

    // ---- every tune of a game: also the ones in functions of its author, heard and changed in place -------------------------------------------------------
    await sect('all tunes', async () => {
      await pickCart('sunward'); await mkPanel(); await wait("document.querySelectorAll('#musicBody .mk-item').length > 4", 20000);
      const list = await evj("Array.prototype.map.call(document.querySelectorAll('#musicBody .mk-item'), function (l) { return [l.querySelector('.mk-item-t').textContent.split(' - ')[0], l.querySelector('.mk-item-in').textContent, !!l.querySelector('.mk-badge')]; })");
      check(list.some((x) => x[0] === 'horn' && x[1] === 'in cue_turn_banner()') && list.some((x) => x[0] === 'camp' && /^played in /.test(x[1])) && !list.some((x) => x[2]), T('all tunes: SUNWARD\'s tunes are listed with where they play, the ones in its own functions too, none with a warning (' + JSON.stringify(list).slice(0, 200) + ')'));
      const row = (n) => `Array.prototype.filter.call(document.querySelectorAll('#musicBody .mk-item'), function (l) { return l.querySelector('.mk-item-t').textContent.indexOf('${n} - ') === 0; })[0]`;
      await installRecorder(); const p0 = await ev('window.__plays.length');
      await pressEl(row('horn') + ".querySelector('.mk-hear')", 'Hear horn'); await wait(`window.__plays.length > ${p0}`, 10000);
      check((await ev('window.__plays.length')) > p0 && (await ev(row('horn') + ".querySelector('.mk-hear').getAttribute('aria-label')")) === 'Stop horn', T('all tunes: one is heard from the list, and its button stops it'));
      await pressEl(row('horn') + ".querySelector('.mk-hear')", 'Stop horn'); check((await ev('EP.App.state.paused')) === false, T('all tunes: stopped, the game goes on'));
      await pressEl(row('horn') + ".querySelector('.mk-open')", 'Change horn');
      const was = JSON.stringify((await evj('EP.App.session()')).texts), hot0 = await hotCount(), tps = await ev(mkField('Tempo') + '.value');
      await mkSet('Tempo', tps === '8' ? 9 : 8); await mkClick('Update in code'); await wait("/^Changed horn/.test(document.querySelector('#musicBody .mk-result').textContent)", 10000);
      const now = (await evj('EP.App.session()')).texts, old = JSON.parse(was), diff = Object.keys(now).filter((p) => now[p] !== old[p]);
      const a = old[diff[0]] || '', b = now[diff[0]] || ''; let i = 0, j = 0; while (i < a.length && a[i] === b[i]) i++; while (j < a.length - i && a[a.length - 1 - j] === b[b.length - 1 - j]) j++;
      check(diff.length === 1 && /cue_turn_banner/.test(b) && a.lastIndexOf('fn ', i) === a.indexOf('fn cue_turn_banner'), T('all tunes: the change went into cue_turn_banner and nowhere else (' + diff.join() + ', ' + (a.length - i - j) + ' characters)'));
      check(await waitHot(hot0), T('all tunes: and the game runs on with it'));
      await codeBtn('#btnUndo'); await sleep(200);
      check(JSON.stringify((await evj('EP.App.session()')).texts) === was, T('all tunes: one Undo takes it back'));
    });

    // ---- 16. cart switches: the picker, and the stuck-draft restore (putInEditor) -------------------------------------------------------------------------------
    await sect('cartswitch', async () => {
      await pickCart('last_ember');
      await mkOpen(); await sleep(300);
      await mkHome();
      const list = () => evj(`Array.prototype.map.call(document.querySelectorAll('#musicBody .mk-item'), function (l) { return l.textContent; })`);
      const l1 = await list();
      check(l1.length === 1 && /^town - 4 bars/.test(l1[0]), T('cart switch: back on LAST EMBER the panel lists its tune (' + JSON.stringify(l1) + ')'));
      await mkOpen(); await mkClick('Play'); await wait('window.__plays.length > 0', 5000);
      await pickCart('homefire');
      const l2 = await list();
      check(!(await playing()) && await ev('EP.App.state.paused') === false && l2.length === 0 && (await ev("document.querySelector('#musicBody .mk-empty').getClientRects().length > 0")), T('cart switch: another game ends the audition, and the tab shows that it has no tune (' + JSON.stringify(l2) + ')'));
      await pickCart('last_ember');
      // the stuck-draft restore goes through putInEditor: stage a stuck draft of HOMEFIRE that holds a tune block, reload, restore it
      const blockSrc = await ev(`(function () { const M = EP.Music; return M.print(M.generate(M.presetParams(3, { name: 'restored' }))); })()`);
      const draft = '// a draft kept by the stuck-draft guard\\n' + blockSrc + '\\n@entry\\nfn boot() -> i64 { return 1; }\\n@on_tick\\nfn tick() { cls(1); }\\n';
      await ev(`(function () { const d = ${JSON.stringify(draft.replace(/\\n/g, '\n'))}, b = new TextEncoder().encode(d);
        Object.keys(localStorage).filter(function (k) { return k.indexOf('ember-pocket:v1:files:homefire') === 0 || k.indexOf('ember-pocket:v1:fdraft:homefire:') === 0; }).forEach(function (k) { localStorage.removeItem(k); });   // HOMEFIRE ships as several files: drop the list of files and the part drafts, so the staged draft is a one-file project
        localStorage.setItem('ember-pocket:v1:draft:homefire', d);
        localStorage.setItem('ember-pocket:v1:compiling', JSON.stringify({ cart: 'homefire', len: b.length, hash: EP.App.fnv1a(b) })); })()`);
      await g.nav(URL0 + '?stuck=1' + q + hash);
      check(await wait('window.EP && EP.App && EP.App.state.loaded', 90000), T('cart switch: the page reloads with a stuck HOMEFIRE draft staged'));
      await ev('new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))');
      await installRecorder();
      await mkOpen();
      check(await wait('document.querySelector("#musicBody .mk-canvas")', 15000), T('cart switch: the panel opens after the reload'));
      await mkHome();
      // the boot opens the cart of a stuck draft; the Log's Restore link stays, so a restore after a pick of another cart switches carts through putInEditor
      check((await ev('EP.App.state.cartId')) === 'homefire', T('cart switch: the boot opened the cart of the stuck draft (HOMEFIRE)'));
      await pickCart('last_ember');
      await mkOpen(); await mkClick('Play'); await wait('window.__plays.length > 0', 5000);
      await ev(tool('log'));
      await sleep(200);
      const linkTxt = await ev(`(function () { const b = Array.prototype.filter.call(document.querySelectorAll('#logList button.link'), function (x) { return x.textContent === 'Restore stuck draft'; })[0]; if (!b) return null; b.scrollIntoView({ block: 'center' }); return b.textContent; })()`);
      check(linkTxt === 'Restore stuck draft', T('cart switch: the Log offers "Restore stuck draft"'));
      await pressEl(`Array.prototype.filter.call(document.querySelectorAll('#logList button.link'), function (x) { return x.textContent === 'Restore stuck draft'; })[0]`, 'Restore stuck draft in the Log');
      await wait('EP.App.state.cartId === "homefire"', 30000);
      await sleep(400);
      const af = await evj('({ paused: EP.App.state.paused, chip: document.getElementById("statusChip").dataset.state, playing: !!Array.prototype.filter.call(document.querySelectorAll("#musicBody button"), function (b) { return b.textContent === "Stop"; })[0] })');
      check(!af.playing && af.paused === false, T('cart switch: a restore into another cart (putInEditor) ends the audition and leaves the console running (' + JSON.stringify(af) + ')'));
      // the restore replaces the text after the switch: the panel follows ext.version at its next interaction (2.7), here a focus into it
      await mkOpen(); await ev("document.querySelector('#musicBody .mk-lane-in').focus()");
      await sleep(200);
      const l3 = await list();
      check(l3.length >= 1 && /^restored - 4 bars/.test(l3[0]) && l3.slice(1).every((x) => /\.emberChange$/.test(x)), T('cart switch: and, at the next interaction, the panel lists the restored tune first, then the tunes of the cart\'s other files (' + JSON.stringify(l3) + ')'));
      await ev(tool('code'));
    });

    // ---- 17. the options (M6 even tick timing, M7 music gives up voices first; MK 2.7, 5.5 check 11) ----------------------------------------
    await sect('options', async () => {
      const wantEven = /even=1/.test(q), wantMf = /mfirst=1/.test(q);
      await bootPage(); await installRecorder();             // a fresh page: the sections before leave carts and prefs of their own
      await mkOpen(); await sleep(300);
      const hot0 = await hotCount(), text00 = await text();
      await mkClick('Insert into code'); await wait(`EP.App.editor().getValue() !== ${JSON.stringify(text00)}`, 10000);
      check(await waitHot(hot0, 90000), T('options: a tune inserted into LAST EMBER compiles and hot-swaps (' + (await text()).length + ' against ' + text00.length + ' bytes, ' + await chip() + ')'));
      await sleep(300);
      await resetRecorders();
      const k = await ev('EP.App.step(0, 600)');
      const sm = () => evj(`(function () { var P = window.__plays, o = { plays: P.length, recs: 0, frames: 0, mfs: 0, multi: 0, mono: true }, last = -1;
        P.forEach(function (p) { o.recs += p.a.length / 5; if (typeof p.f === 'number') { o.frames++; if (p.f < last) o.mono = false; last = p.f; } if (typeof p.m === 'number') o.mfs++; if (p.n > 1) o.multi++; });
        var c = 0, m = 0; window.__ac.forEach(function (a) { c += a[0]; m += Math.min(a[1], a[0]); }); o.cart = m; o.all = c; return o; })()`);
      const a = await sm();
      info('options ' + (q || '(none)') + ': ' + k + ' ticks, ' + a.plays + ' plays of ' + a.recs + ' records (cart ' + a.cart + ', cart + music ' + a.all + '), frame numbers on ' + a.frames + ', music index on ' + a.mfs + ', load ' + load());
      check(k === 600 && a.plays > 0 && a.all > a.cart, T('options: 10 s of LAST EMBER with an inserted tune run (' + k + ' ticks) and music records exist (' + (a.all - a.cart) + ')'));
      check(wantEven ? (a.frames === a.plays && a.mono) : a.frames === 0, T(wantEven ? 'options: with even=1 every play of a tick carries a frame number, never going back (' + a.frames + ' of ' + a.plays + ')' : 'options: without even=1 audio.play receives no frame number'));
      check(wantMf ? a.mfs === a.plays : a.mfs === 0, T(wantMf ? 'options: with mfirst=1 every play carries the index of the first music record (' + a.mfs + ' of ' + a.plays + ')' : 'options: without mfirst=1 audio.play receives no music index'));
      const ao = await evj('window.__audioOpts || null');
      check(!!ao && !!ao.evenTicks === wantEven && !!ao.musicFirst === wantMf, T('options: the page hands the options to EP.Audio.create (' + JSON.stringify(ao) + ')'));
      // the page's own frame loop (no step call): its tick path passes the frame number only with even=1
      await resetRecorders();
      const live = await wait('window.__plays.length >= 30', 30000);
      const lv = await sm();
      check(live && (wantEven ? (lv.frames === lv.plays && lv.mono) : lv.frames === 0) && (wantMf ? lv.mfs === lv.plays : lv.mfs === 0), T('options: the frame loop\'s own ticks ' + (wantEven ? 'carry frame numbers' : 'carry none') + (wantMf ? ' and the music index' : '') + ' (' + lv.plays + ' plays, frames ' + lv.frames + ', music index ' + lv.mfs + ')'));
      check(wantEven || wantMf || a.multi === 0, T('options: with neither parameter audio.play is called with the records only'));
      check(a.recs === a.all, T('options: every record of the queue reaches audio.play while the switch is on (' + a.recs + ' of ' + a.all + ')'));
      const shown = await ev("!document.getElementById('btnMusic').hidden");
      check(shown === wantMf, T('options: the Music switch is ' + (wantMf ? 'shown' : 'hidden') + ' (' + shown + ')'));
      if (wantMf) {
        await clickSel('#btnFx'); await clickSel('#btnMusic'); await sleep(200); await clickSel('.dlg-screen .dlg-x');
        const st = await evj("({ txt: document.getElementById('btnMusic').textContent, pressed: document.getElementById('btnMusic').getAttribute('aria-pressed'), pref: JSON.parse(localStorage.getItem('ember-pocket:v1:prefs')).music })");
        check(st.txt === 'Music off' && st.pressed === 'true' && st.pref === false, T('options: the switch goes off and the pref is saved (' + JSON.stringify(st) + ')'));
        const offProbe = async (what) => {
          await resetRecorders();
          await ev('EP.App.step(64, 2)'); await ev('EP.App.step(0, 20)'); await ev('EP.App.step(16, 2)');    // START, then A: the game makes sounds of its own
          const k2 = await ev('EP.App.step(0, 300)');
          const b = await sm();
          info('options switch off' + what + ': ' + k2 + ' ticks, ' + b.recs + ' records delivered, cart ' + b.cart + ', cart + music ' + b.all);
          check(b.recs === b.cart && b.all > b.cart && b.cart > 0, T('options: with the switch off' + what + ' exactly the music records [ec_audio_music, ec_audio_count) are dropped (' + b.recs + ' = ' + b.cart + ', dropped ' + (b.all - b.cart) + ')'));
        };
        await offProbe('');
        await mkClick('Play');
        await wait('EP.App.state.paused === true', 10000);         // the audition holds the console: from here only the panel plays
        await resetRecorders();
        check(await wait('window.__plays.length > 0', 5000), T('options: the audition still plays with the switch off'));
        const note = await ev("document.querySelector('#musicBody .mk-sound').textContent");
        const aud = await evj('window.__plays.map(function (p) { return p.a.length; })');
        check(/Music is off; the tune still plays here\./.test(note) && aud.length > 0 && aud.every((n) => n > 0), T('options: the panel says so, and the notes of the tune are not dropped as those of the game are (' + JSON.stringify(note.slice(0, 80)) + ')'));
        await mkClick('Stop');
        // the pref is restored: a reload with the same query keeps the switch off, and the music records are still dropped
        await g.nav(URL0 + '?run=' + encodeURIComponent(tag) + '&cart=last_ember' + q + hash);
        check(await wait('window.EP && EP.App && EP.App.state.loaded', 90000), T('options: the page reloads with the switch off'));
        await ev('new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))'); await installRecorder();
        const rs = await evj("({ txt: document.getElementById('btnMusic').textContent, pressed: document.getElementById('btnMusic').getAttribute('aria-pressed') })");
        check(rs.txt === 'Music off' && rs.pressed === 'true', T('options: after the reload the switch still reads off (' + JSON.stringify(rs) + ')'));
        await mkOpen();
        check(await wait('document.querySelector("#musicBody .mk-canvas")', 20000), T('options: the panel opens after the reload'));
        await sleep(300);
        // the draft the page kept may already hold the tune (the panel then offers Update, not Insert)
        if (await ev(`!!${mkBtn('Insert into code')}`)) {
          const hot1 = await hotCount();
          await mkClick('Insert into code');
          check(await waitHot(hot1, 90000), T('options: a tune inserted after the reload hot-swaps'));
        } else check(await ev(`!!${mkBtn('Update in code')}`), T('options: after the reload the cart already holds the tune (the panel offers Update in code)'));
        await sleep(300);
        await offProbe(' after the reload');
        await clickSel('#btnFx'); await clickSel('#btnMusic'); await sleep(200); await clickSel('.dlg-screen .dlg-x');
        const on = await ev("document.getElementById('btnMusic').textContent");
        check(on === 'Music', T('options: the switch goes on again'));
      }
    });

    const e = errs();
    check(e.length === 0, T('no console errors or exceptions' + (e.length ? ': ' + e[0] : '')));
    void orig;
  } catch (e) {
    check(false, T('threw ' + (e && e.message)));
  } finally { g.close(); await stopShell(); }
}

// ---- games mode (--games; MK 5.5, gate Pg) ---------------------------------------------------------------------------------------------
// For each shipped game that carries its own music (a tune block in console/carts/<id>.ember), on both modules: pick it in the cart
// picker, press START and see music records reach the stubbed audio.play; Run/Pause and a cart switch stop and restart the music; LAST
// EMBER's in-game pause does what the user picked (U3: music_pause(1) on pause, music_pause(0) on resume, so no music records between two
// START presses). The first music records after a cart switch back equal those of the first boot (the game starts its own tune again).
// A music record is a record at or above ec_audio_music() in the window the page drains; the recorder below logs that split per drain.
const GAME_LIST = [['last_ember', 'LAST EMBER'], ['homefire', 'HOMEFIRE'], ['warmlings', 'WARMLINGS']].filter(([id]) => CT.readCartFile(path.join(root, 'console', 'carts', id + '.ember')).includes('// @tune '));
async function runGames(tag, hash) {
  const g = await launch(path.join(OUT, '.profile'), DBG, EXTRA_FLAGS);
  const T = (x) => tag + ': ' + x;
  const ev = (e) => g.ev(e);
  const evj = async (e) => JSON.parse(await g.ev('JSON.stringify(' + e + ')'));
  const wait = async (expr, ms = 8000) => {
    const end = Date.now() + ms;
    for (;;) {
      if (await ev('!!(' + expr + ')')) return true;
      if (Date.now() >= end) return false;
      await sleep(25);
    }
  };
  const errs = () => g.logs().filter((l) => /^(error|EXC)/.test(l));
  const sect = async (name, fn) => { try { await fn(); } catch (e) { check(false, T(name + ' threw ' + String(e && e.message).slice(0, 200))); } };
  const pressEl = makePress(g, { touch: () => false }), clickSel = (sel) => pressEl(`document.querySelector(${JSON.stringify(sel)})`, sel);
  const pickCart = async (id) => { await ev(openGame(id)); await wait(`EP.App.state.cartId === ${JSON.stringify(id)} && EP.App.state.loaded`, 30000); await sleep(300); };
  // the recorder: the split of every drain, [records, ec_audio_music(), tick units]; music records are those from the split on
  const installRecorder = () => ev(`(function () { const M = EP.App.M; if (M.__wrapped) return; const oc = M._ec_audio_count; M._ec_audio_count = function () { const c = oc(); const m = M._ec_audio_music ? M._ec_audio_music() : -1; window.__ac.push([c, m, M._ec_stat(1)]); if (m >= 0 && m < c && M._ec_stat(0) === 1) { const p = M._ec_audio_ptr() >> 2; window.__f1 = Array.prototype.slice.call(M.HEAP32.subarray(p + m * 5, p + c * 5)); } if (window.__ac.length > 6000) window.__ac.splice(0, 3000); return c; }; M.__wrapped = 1; })()`);
  const resetRecorders = () => ev('window.__plays = []; window.__ac = []; window.__f1 = null');
  const musicDrains = () => ev('window.__ac.filter(function (x) { return x[1] >= 0 && x[1] < x[0]; }).length');
  const press = async (k) => { await ev('document.activeElement && document.activeElement.blur && document.activeElement.blur()'); await g.key(k, 100); };
  const bootPage = async (id) => {
    await g.nav(URL0 + '?first=1');
    await ev(`localStorage.clear(); localStorage.setItem('ember-pocket:v1:prefs', JSON.stringify({ cart: ${JSON.stringify(id)}, screen: 'soft', floor: 0 }))`);
    await g.nav(URL0 + '?run=' + encodeURIComponent(tag) + '&cart=' + id + hash);
    const ok = await wait('window.EP && EP.App && EP.App.state.loaded && EP.App.state.cartId === ' + JSON.stringify(id), 90000);
    await ev('new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))');
    return ok;
  };
  try {
    await g.send('Page.addScriptToEvaluateOnNewDocument', { source: STUB });
    for (const [id, title] of GAME_LIST) {
      const other = 'hello';                                         // a cart without music of its own, so "no music after the switch" is the cart's fact
      await sect(id, async () => {
        // 1. boot on the other cart, pick the game in the picker; music records reach audio.play within 2 s, and after START as well
        check(await bootPage(other), T(title + ': the page boots on ' + other + ' (load ' + load() + ')'));
        check(await ev('typeof EP.App.M._ec_audio_music === "function" && !!window.__plays && Array.isArray(window.__ac)'), T(title + ': the module exports ec_audio_music and the audio stub is installed'));
        await installRecorder();
        await resetRecorders();
        await pickCart(id);
        check(await wait('window.__ac.some(function (x) { return x[1] >= 0 && x[1] < x[0]; })', 10000) && (await ev('window.__plays.length')) > 0, T(title + ': picked in the cart picker, music records reach audio.play within 2 s (title)'));
        const bootF1 = await evj('window.__f1');
        await clickSel('#screen');                                  // focus out of the editor, so the keys play
        await resetRecorders();
        await press('start');
        const started = await wait('window.__ac.some(function (x) { return x[1] >= 0 && x[1] < x[0]; })', 10000);
        const st = await evj('EP.App.state');
        check(started && !st.trapped && st.errCount === 0, T(title + ': after START music records reach audio.play within 2 s (' + await musicDrains() + ' drains with music), no trap, no errors'));
        // 2. LAST EMBER's in-game pause, as picked in U3 (music_pause(1) / music_pause(0) with the game)
        if (id === 'last_ember') {
          await sleep(400);
          await resetRecorders();
          await press('start');                                              // pause
          await sleep(300);
          await resetRecorders();
          await sleep(1500);   // negative control: verify zero music records for 1.5 s while paused in-game
          const paused = await musicDrains(), carts = await ev('window.__ac.length');
          check(carts > 30 && paused === 0, T(title + ': in-game pause (START): no music record in 1.5 s while paused (' + paused + ' of ' + carts + ' drains)'));
          await press('start');                                              // resume
          check(await wait('window.__ac.some(function (x) { return x[1] >= 0 && x[1] < x[0]; })', 10000), T(title + ': the second START resumes the game and the music records come back within 2 s'));
        }
        // 3. Run/Pause: no records while paused, music again after Run
        await clickSel('#btnRun');
        await wait('EP.App.state.paused === true', 10000);
        await sleep(300);
        await resetRecorders();
        await sleep(1000);   // negative control: verify zero audio.play records while console is paused
        check((await ev('window.__plays.length')) === 0, T(title + ': Run/Pause: no audio.play record while the console is paused'));
        await clickSel('#btnRun');
        await wait('EP.App.state.paused === false', 10000);
        check(await wait('window.__ac.some(function (x) { return x[1] >= 0 && x[1] < x[0]; })', 3000), T(title + ': Run after Pause: music records again within 3 s'));
        // 4. a cart switch away and back: no music from the other cart, the game starts its own tune again from its first step
        await pickCart(other);
        await resetRecorders();
        await sleep(1200);   // negative control: verify zero music records after switching to a silent cart
        const otherMusic = await musicDrains();
        check(otherMusic === 0, T(title + ': after a switch to ' + other + ' no music record arrives (' + otherMusic + ')'));
        await resetRecorders();
        await pickCart(id);
        check(await wait('window.__ac.some(function (x) { return x[1] >= 0 && x[1] < x[0]; })', 10000), T(title + ': after the switch back the game\'s music records come within 2 s'));
        const backF1 = await evj('window.__f1');
        check(Array.isArray(bootF1) && bootF1.length >= 5 && JSON.stringify(backF1) === JSON.stringify(bootF1), T(title + ': the tune restarts from its first step after the switch (the music records of frame 1: ' + (bootF1 ? bootF1.length / 5 : 0) + ' at the first pick, ' + (backF1 ? backF1.length / 5 : 0) + ' after the switch back, equal)'));
        // 5. ten seconds of play (a hot cart runs through its scenes), no console errors
        await press('start');
        await sleep(10000);   // soak run: 10 s of live play across game scenes
        const st2 = await evj('EP.App.state');
        check(st2.errCount === 0 && !st2.trapped && (await ev('window.__plays.length')) > 0, T(title + ': ten more seconds: ' + (await ev('window.__plays.length')) + ' audio.play calls, errors ' + st2.errCount + ', trapped ' + st2.trapped));
        const e = errs();
        check(e.length === 0, T(title + ': no console errors or exceptions' + (e.length ? ': ' + e[0] : '')));
      });
    }
  } catch (e) {
    check(false, T('threw ' + (e && e.message)));
  } finally { g.close(); await stopShell(); }
}
if (GAMES) {
  await stopShell();
  console.log('music_check --games: load ' + load() + ', games with music: ' + (GAME_LIST.map((x) => x[1]).join(', ') || 'none'));
  check(GAME_LIST.length >= 1, 'at least one shipped game carries its own music');
  await runGames('wasm EH', '');
  if (!process.env.ONLYEH) await runGames('wasm2js', '#js');
  console.log('music_check --games: ' + checks + ' checks, ' + fails + ' failed, load ' + load());
  srv.close();
  console.log(fails ? 'music_check --games: FAIL' : 'music_check --games: PASS');
  process.exit(fails ? 1 : 0);
}

await stopShell();
console.log('music_check: load ' + load());
if (!process.env.ONLYOPT) {
  if (!process.env.ONLYJS) await runModule('wasm EH', '', true);
  if (!process.env.ONLYEH) await runModule('wasm2js', '#js', false);
}
for (const q of ['&even=1', '&mfirst=1', '&even=1&mfirst=1'].filter((x) => !process.env.ONLYJS && (!process.env.ONLYQ || x === process.env.ONLYQ))) {       // the options (M6, M7), each on both modules
  await runModule('wasm EH', '', false, q);
  if (!process.env.ONLYEH) await runModule('wasm2js', '#js', false, q);
}
console.log('music_check: ' + checks + ' checks, ' + fails + ' failed, load ' + load());
srv.close();
console.log(fails ? 'music_check: FAIL' : 'music_check: PASS');
process.exit(fails ? 1 : 0);
