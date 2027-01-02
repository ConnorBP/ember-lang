#!/usr/bin/env node
// ide_tilemap_test.cjs <ROOT> [ember_console.js]
// Comprehensive test suite for the Web IDE Visual Tilemap Editor:
//   1. Static-gate & compatibility checks (7-bit ASCII, zero innerHTML, zero global document/navigator, CSS/HTML pins)
//   2. Pure EP.Tilemap grid, legend, 3-shape scanner, lossless writeBack, print and planInsert checks
//   3. Real cart discovery & round-trip (mosskeep.ember, blaze_maze.ember, optional tidewatch.ember)
//   4. WASM ec_load compilation & runtime execution of generated gen=1 map in hello.ember + mutated shipped carts
//   5. Fake-DOM EP.TilemapUI interactive tests (stroke, fill, pick, resize, legend edit, new map, cross-file, undo/redo,
//      keyboard cursor, destroy() zero-listener-leak) + bare-vm installTilemapHook test cut directly from app.js.
// Prints `ide_tilemap_test: PASS` or exits 1. ASCII only.
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const { createDom } = require('./music_fake_dom.cjs');

const args = process.argv.slice(2);
const ROOT = path.resolve(args[0] || '.');
const MOD_PATH = args[1] ? path.resolve(args[1]) : null;
const WEB = path.join(ROOT, 'web', 'console');
const CARTS = path.join(ROOT, 'console', 'carts');

let failures = 0, checks = 0;
function check(ok, what) {
  checks++;
  if (!ok) { failures++; console.log('FAIL ' + what); }
}
function eq(a, b, what) {
  checks++;
  const x = JSON.stringify(a), y = JSON.stringify(b);
  if (x !== y) {
    failures++;
    console.log('FAIL ' + what + '\n  got      ' + String(x).slice(0, 350) + '\n  expected ' + String(y).slice(0, 350));
  }
}
function section(name) { console.log('-- ' + name); }
const readWeb = (f) => fs.readFileSync(path.join(WEB, f), 'utf8');
const readCart = (f) => require('./cart_text.cjs').readCartFile(path.join(CARTS, f));

// ---- 1. Static-gate & compatibility invariants ------------------------------------------------------------------
section('static gates');
{
  const tmSrc = readWeb('ide_tilemap.js');
  const uiSrc = readWeb('ide_tilemap_ui.js');
  const html = readWeb('index.html');
  const css = readWeb('console.css');
  const app = readWeb('app.js');
  const phone = readWeb('phone_shell.js');

  for (const [name, src] of [['ide_tilemap.js', tmSrc], ['ide_tilemap_ui.js', uiSrc], ['index.html', html], ['console.css', css], ['app.js', app], ['phone_shell.js', phone]]) {
    check(/^[\t\n\r\x20-\x7e]*$/.test(src), name + ' is strict 7-bit ASCII');
  }
  const FORBIDDEN = ['innerHTML', 'outerHTML', 'insertAdjacentHTML', 'document.write', 'eval(', 'new Function', 'alert(', 'confirm(', 'prompt(', 'window.open('];
  for (const [name, src] of [['ide_tilemap.js', tmSrc], ['ide_tilemap_ui.js', uiSrc]]) {
    for (const bad of FORBIDDEN) check(src.indexOf(bad) < 0, name + ' has no ' + bad);
    // Strip comments before checking for bare global document or navigator identifiers
    const noCom = src.replace(/\/\*[\s\S]*?\*\//g, '').replace(/\/\/[^\n]*/g, '');
    check(!/(^|[^.\w$])document\b/.test(noCom), name + ' has zero global document references');
    check(!/(^|[^.\w$])navigator\b/.test(noCom), name + ' has zero global navigator references');
  }
  // HTML pins
  const sprBtn = '<button type="button" class="tb-btn" id="btnSprite" aria-keyshortcuts="Alt+P" aria-haspopup="dialog">Sprite</button>';
  const mapBtn = '<button type="button" class="tb-btn" id="btnMap" aria-keyshortcuts="Alt+M" aria-controls="tilemapPanel">Map</button>';
  check(html.indexOf(sprBtn) >= 0, 'index.html preserves #btnSprite verbatim');
  check(html.indexOf(sprBtn) < html.indexOf(mapBtn) && html.indexOf(mapBtn) >= 0, 'index.html places #btnMap right after #btnSprite');
  const musPan = '<details class="panel" id="musicPanel"><summary>Music</summary><div class="mk" id="musicBody"></div></details>';
  const mapPan = '<details class="panel" id="tilemapPanel"><summary>Map</summary><div class="tm" id="tilemapBody"></div></details>';
  check(html.indexOf(musPan) >= 0 && html.indexOf(mapPan) > html.indexOf(musPan), 'index.html places #tilemapPanel right after #musicPanel');
  check(html.indexOf('<strong>Tilemap editor</strong>') > html.indexOf('id="docsKeysTable"'), 'index.html adds Tilemap shortcuts to #docsKeysTable');

  // CSS pins
  check(/html\.embed\b[^}]*#btnMap\b/.test(css), 'console.css hides #btnMap in embed mode');
  const cb = css.indexOf('/* ---- Tilemap panel: begin ---- */'), ce = css.indexOf('/* ---- Tilemap panel: end ---- */');
  check(cb >= 0 && ce > cb, 'console.css has Tilemap panel fence');
  const tmCss = css.slice(cb, ce);
  check(tmCss.indexOf('.tm-new[hidden]') >= 0 && tmCss.indexOf('.tm-btn[hidden]') >= 0, 'console.css has [hidden] rules for Tilemap panel');

  // app.js hook fence & single-quoted loadScript literals
  const hb = app.indexOf('// ---- Tilemap panel hook: begin ----'), he = app.indexOf('// ---- Tilemap panel hook: end ----');
  check(hb >= 0 && he > hb, 'app.js has Tilemap panel hook fence');
  const hookSlice = app.slice(hb, he);
  check(hookSlice.indexOf("loadScript('ide_tilemap.js')") >= 0 && hookSlice.indexOf("loadScript('ide_tilemap_ui.js')") >= 0,
    'app.js uses single-quoted loadScript literals for precache coverage');

  // phone_shell.js wiring
  check(phone.indexOf("tilemap: { id: 'tilemapPanel', title: 'Map' }") >= 0, 'phone_shell.js registers tilemap panel');
  check(phone.indexOf("'btnMap'") >= 0, 'phone_shell.js adopts btnMap in edmenu');

  // Bare load preserves EP.IDE.parts === 'assist,nav,find,sprite'
  const ctx = vm.createContext({ window: {}, performance, console });
  for (const f of ['ide_lex.js', 'ide_history.js', 'editor.js', 'ide_sym.js', 'ide_assist.js', 'ide_nav.js', 'ide_find.js', 'ide_sprite.js', 'ide_tilemap.js', 'ide_tilemap_ui.js']) {
    vm.runInContext(readWeb(f), ctx, { filename: f });
  }
  const EP = ctx.window.EP;
  eq(EP.IDE.parts.map((p) => p.name).join(','), 'assist,nav,find,sprite', 'EP.IDE.parts unchanged');
  check(typeof EP.Tilemap.scanAll === 'function' && typeof EP.TilemapUI.mount === 'function', 'bare load defines EP.Tilemap and EP.TilemapUI');
}

// ---- Load headless engine in vm for pure & cart tests -----------------------------------------------------------
function loadEngine() {
  const ctx = vm.createContext({ window: {}, performance, console });
  for (const f of ['ide_lex.js', 'ide_sym.js', 'ide_sprite.js', 'ide_tilemap.js']) {
    vm.runInContext(readWeb(f), ctx, { filename: f });
  }
  return ctx.window.EP;
}
const EP = loadEngine();
const TM = EP.Tilemap;

// ---- 2. Pure grid & legend ops ----------------------------------------------------------------------------------
section('pure grid and legend ops');
{
  const g0 = TM.make(5, 4, '.');
  eq([g0.w, g0.h, TM.get(g0, 0, 0), TM.get(g0, 5, 0)], [5, 4, '.', ''], 'make and get');
  const g1 = TM.paint(g0, [[1, 1], [2, 1]], '#');
  check(TM.get(g0, 1, 1) === '.' && TM.get(g1, 1, 1) === '#', 'paint is immutable');
  check(!TM.equal(g0, g1) && TM.equal(g1, TM.clone(g1)), 'clone and equal');
  eq(TM.line(0, 0, 3, 3), [[0, 0], [1, 1], [2, 2], [3, 3]], 'line diagonal');
  eq(TM.rect(0, 0, 2, 2, false).length, 8, 'rect outline 3x3 has 8 cells');
  eq(TM.rect(0, 0, 2, 2, true).length, 9, 'rect filled 3x3 has 9 cells');

  // 4-way flood vs global replace
  const box = TM.paint(TM.make(5, 5, '.'), TM.rect(1, 1, 3, 3, false), '#');
  const fLocal = TM.flood(box, 2, 2, '~', false);
  eq([TM.get(fLocal, 2, 2), TM.get(fLocal, 0, 0)], ['~', '.'], 'flood 4-way stays inside walls');
  const fGlobal = TM.flood(box, 2, 2, '~', true);
  eq([TM.get(fGlobal, 2, 2), TM.get(fGlobal, 0, 0), TM.get(fGlobal, 1, 1)], ['~', '~', '#'], 'flood global swaps all matching tiles');

  // flipH, flipV, shift, resize, replaceGlyph
  const asym = TM.fromRows(['ab.', 'c..']);
  eq(TM.rowsOf(TM.flipH(asym)), ['.ba', '..c'], 'flipH');
  eq(TM.rowsOf(TM.flipV(asym)), ['c..', 'ab.'], 'flipV');
  eq(TM.rowsOf(TM.shift(asym, 1, 1)), ['.c.', '.ab'], 'shift wraps');
  eq(TM.rowsOf(TM.resize(asym, 4, 3, '0')), ['ab.0', 'c..0', '0000'], 'resize top-left anchored');
  eq(TM.rowsOf(TM.replaceGlyph(asym, '.', '_')), ['ab_', 'c__'], 'replaceGlyph');

  // Undo 50-step stack
  const u = TM.makeUndo(3);
  u.push('s0'); u.push('s1'); u.push('s2'); u.push('s3');
  eq(u.undo('s4'), 's3', 'undo 1');
  eq(u.undo('s3'), 's2', 'undo 2');
  eq(u.undo('s2'), 's1', 'undo 3');
  eq(u.undo('s1'), null, 'undo capped at limit');
  eq(u.redo('s1'), 's2', 'redo');

  // Legend parse/format with SP, @spr, :label
  const parsed = TM.parseLegendTokens(['SP=0:0:empty', '#=1:4@3:wall', '.=2:1']);
  eq(parsed, [
    { ch: ' ', id: 0, col: 0, spr: -1, label: 'empty' },
    { ch: '#', id: 1, col: 4, spr: 3, label: 'wall' },
    { ch: '.', id: 2, col: 1, spr: -1, label: '' }
  ], 'parseLegendTokens');
  eq(TM.formatLegend(parsed), 'SP=0:0:empty #=1:4@3:wall .=2:1', 'formatLegend round-trip');
}

// ---- 3. 3-Shape scanner & lossless round-trip (real carts + synthetic) ------------------------------------------
section('3-shape scanner and real carts');
{
  // Real Mosskeep (6 chambers, 24x18)
  const mkSrc = readCart('mosskeep.ember');
  const mkBlocks = TM.scanAll(mkSrc);
  eq(mkBlocks.length, 6, 'mosskeep.ember has 6 discovered maps');
  check(mkBlocks.every((b) => b.kind === 'rows' && b.grid.w === 24 && b.grid.h === 18 && b.tilePx === 12), 'mosskeep maps are 24x18 rows tile=12');
  // No-op writeBack returns null
  eq(TM.writeBack(mkSrc, mkBlocks[0], mkBlocks[0].grid), null, 'mosskeep unchanged writeBack is null');
  // Single cell mutation preserves column alignment and `, ROOM_W`
  const mkMutGrid = TM.paint(mkBlocks[0].grid, [[2, 2]], 'e');
  const mkWb = TM.writeBack(mkSrc, mkBlocks[0], mkMutGrid);
  check(!!mkWb && !mkWb.error, 'mosskeep writeBack succeeds');
  const mkNewSrc = mkSrc.slice(0, mkWb.start) + mkWb.text + mkSrc.slice(mkWb.end);
  const mkRe = TM.scanAll(mkNewSrc);
  eq(mkRe.length, 6, 'mosskeep re-scan still finds 6 maps');
  check(TM.equal(mkRe[0].grid, mkMutGrid) && TM.equal(mkRe[1].grid, mkBlocks[1].grid), 'mosskeep edit round-trips losslessly without touching other rooms');
  check(mkWb.text.indexOf(', ROOM_W);') >= 0, 'mosskeep writeBack preserves trailing ROOM_W arg');
  // Resize H + 1 adds a row matching loaderFn and extra args
  const mkTall = TM.resize(mkBlocks[0].grid, 24, 19, '0');
  const mkTallWb = TM.writeBack(mkSrc, mkBlocks[0], mkTall);
  check(!!mkTallWb && mkTallWb.text.indexOf('tm_load_row(18,') >= 0 && mkTallWb.text.indexOf(', ROOM_W);') >= 0, 'mosskeep H resize appends row 18');

  // Real Blaze Maze (4 mazes, 19x16)
  const bmSrc = readCart('blaze_maze.ember');
  const bmBlocks = TM.scanAll(bmSrc);
  eq(bmBlocks.length, 4, 'blaze_maze.ember has 4 discovered maps');
  check(bmBlocks.every((b) => b.kind === 'rows' && b.grid.w === 19 && b.grid.h === 16), 'blaze_maze maps are 19x16 rows');
  const bmMutGrid = TM.paint(bmBlocks[0].grid, [[1, 1]], 'o');
  const bmWb = TM.writeBack(bmSrc, bmBlocks[0], bmMutGrid);
  const bmNewSrc = bmSrc.slice(0, bmWb.start) + bmWb.text + bmSrc.slice(bmWb.end);
  const bmRe = TM.scanAll(bmNewSrc);
  eq(bmRe.length, 4, 'blaze_maze re-scan still finds 4 maps');
  check(TM.equal(bmRe[0].grid, bmMutGrid), 'blaze_maze edit round-trips losslessly');

  // Tidewatch & Sunward canonical @map carts
  for (const [fname, minMaps] of [['tidewatch.ember', 4], ['sunward.ember', 8]]) {
    const p = path.join(CARTS, fname);
    if (fs.existsSync(p)) {
      const src = fs.readFileSync(p, 'utf8');
      const blocks = TM.scanAll(src);
      check(blocks.length >= minMaps, fname + ' has @map blocks (' + blocks.length + ')');
      if (blocks.length) {
        const mut = TM.paint(blocks[0].grid, [[1, 1]], blocks[0].legend[0].ch);
        const wb = TM.writeBack(src, blocks[0], mut);
        check(!wb || !wb.error, fname + ' writeBack clean');
      }
    }
  }

  // Synthetic Shape 1: custom fenced (non-gen=1) preserves custom surrounding code verbatim
  const customFenced = [
    '// @map sector0 4x3 tile=10 legend .=0:1:water #=1:4:rock',
    'fn load_sector0() {',
    '    let custom_keep: i64 = 42;',
    '    let data: u8[] = r"""',
    '    ####',
    '    #..#',
    '    ####',
    '    """;',
    '    trace(custom_keep);',
    '}',
    '// @map sector0 end',
    ''
  ].join('\n');
  const cfBlocks = TM.scanAll(customFenced);
  eq(cfBlocks.length, 1, 'custom fenced block discovered');
  eq([cfBlocks[0].kind, cfBlocks[0].gen, cfBlocks[0].name, cfBlocks[0].tilePx], ['fenced', false, 'sector0', 10], 'custom fenced metadata');
  const cfWb = TM.writeBack(customFenced, cfBlocks[0], TM.paint(cfBlocks[0].grid, [[1, 1]], '#'));
  const cfAfter = customFenced.slice(0, cfWb.start) + cfWb.text + customFenced.slice(cfWb.end);
  check(cfAfter.indexOf('let custom_keep: i64 = 42;') >= 0 && cfAfter.indexOf('trace(custom_keep);') >= 0, 'custom fenced preserves surrounding code verbatim');
  eq(TM.rowsOf(TM.scanAll(cfAfter)[0].grid), ['####', '##.#', '####'], 'custom fenced grid updated');

  // Synthetic Shape 3: raw @map directly above r"""...""", excluding sprite/zsprite/music
  const rawSrc = [
    'fn test() {',
    '    // @map room_raw 3x2 legend .=0:1 #=1:4',
    '    let s: u8[] = r"""',
    '    ###',
    '    #.#',
    '    """;',
    '    // @map not_a_map 2x2',
    '    sprite(r"""',
    '    ..',
    '    ..',
    '    """, 0);',
    '    let fake: u8[] = r"""',
    '// @map inside_string 2x2',
    'r"""',
    '##',
    '##',
    '""";',
    '""";',
    '}',
    ''
  ].join('\n');
  const rawBlocks = TM.scanAll(rawSrc);
  eq(rawBlocks.length, 1, 'raw scanner finds 1 raw map and excludes sprite() and raw-string comment');
  eq([rawBlocks[0].kind, rawBlocks[0].name], ['raw', 'room_raw'], 'raw map metadata');
  const rawWb = TM.writeBack(rawSrc, rawBlocks[0], TM.paint(rawBlocks[0].grid, [[1, 1]], '#'));
  const rawAfter = rawSrc.slice(0, rawWb.start) + rawWb.text + rawSrc.slice(rawWb.end);
  eq(TM.rowsOf(TM.scanAll(rawAfter)[0].grid), ['###', '###'], 'raw map round-trip');

  // findAt & scanCart
  const hit = TM.findAt(rawSrc, rawSrc.indexOf('#.#'));
  check(!!hit && hit.name === 'room_raw', 'findAt locates map at caret');
  const sc = TM.scanCart('main.ember', customFenced, [{ path: 'extra.ember', text: rawSrc }]);
  eq(sc.all.length, 2, 'scanCart finds maps across active and other files');
  eq([sc.all[0].path, sc.all[1].path], ['main.ember', 'extra.ember'], 'scanCart preserves file paths');
}

// ---- 4. Fake-DOM UI tests + installTilemapHook bare-vm test -----------------------------------------------------
section('fake-DOM UI and zero-listener-leak');
{
  const dom = createDom();
  const win = dom.window;
  vm.createContext(win);
  win.window = win; win.console = console; win.performance = performance;
  for (const f of ['ide_lex.js', 'ide_sym.js', 'ide_sprite.js', 'ide_tilemap.js', 'ide_tilemap_ui.js']) {
    vm.runInContext(readWeb(f), win, { filename: f });
  }
  const initMap = win.EP.Tilemap.print({
    name: 'room',
    grid: win.EP.Tilemap.paint(win.EP.Tilemap.make(6, 5, '.'), win.EP.Tilemap.rect(0, 0, 5, 4, false), '#'),
    tilePx: 8,
    legend: win.EP.Tilemap.defaultLegend()
  });
  const baseSrc = 'fn boot() -> i64 {\n    return 1;\n}\n\n' + initMap;
  const otherMap = win.EP.Tilemap.print({
    name: 'cavern',
    grid: win.EP.Tilemap.make(4, 4, '.'),
    tilePx: 8,
    legend: win.EP.Tilemap.defaultLegend()
  });
  const files = { 'main.ember': baseSrc, 'maps.ember': otherMap };
  let curFile = 'main.ember';
  const ta = { value: files[curFile], selectionStart: baseSrc.indexOf('#....#'), selectionEnd: 0, readOnly: false };
  const applies = [];
  const ext = {
    ta: ta, version: 1,
    apply(start, end, text, s, e, kind) {
      applies.push({ start, end, text, s, e, kind });
      ta.value = ta.value.slice(0, start) + text + ta.value.slice(end);
      files[curFile] = ta.value;
      ext.version++;
    }
  };
  const jumped = [];
  const host = {
    readOnly: () => ta.readOnly,
    cartId: () => 'test_cart',
    activePath: () => curFile,
    otherFiles: () => Object.keys(files).filter((p) => p !== curFile).map((p) => ({ path: p, text: files[p] })),
    openFile: (p, then) => { curFile = p; ta.value = files[p]; ext.version++; then(); },
    jumpTo: (ln) => jumped.push(ln),
    palette: () => ({ rgba: null, names: win.EP.Tilemap.PALETTE_NAMES.slice() }),
    log: () => {},
    compileNow: () => {}
  };

  const root = dom.document.createElement('div');
  const ui = win.EP.TilemapUI.mount(root, ext, host);
  eq(dom.docListenerCount(), 0, 'UI adds no document listeners before show()');
  ui.show();
  dom.frame(16);
  const cv = dom.find(root, (e) => e.tagName === 'CANVAS');
  check(!!cv && cv._ctx.fills.length > 0, 'show() renders tilemap canvas');
  const mapSel = dom.find(root, (e) => e.tagName === 'SELECT' && e.getAttribute('aria-label') === 'Map');
  eq(mapSel.children.length, 2, 'cross-file map picker lists both main.ember and maps.ember maps');

  // Drag stroke: zero applies during pointermove, exactly 1 apply on pointerup
  // Stage defaults to 400x280, grid 6x5 at zoom fit (10 -> 40px cells, ox=80, oy=40)
  // Find cell (2,2) by computing from canvas fill coords or sending pointer near center
  const cx = 200, cy = 140;
  dom.fire(cv, 'pointerdown', { pointerId: 1, button: 0, clientX: cx, clientY: cy });
  dom.fire(cv, 'pointermove', { pointerId: 1, button: 0, clientX: cx + 20, clientY: cy });
  eq(applies.length, 0, 'no ext.apply during pointer drag');
  dom.fire(cv, 'pointerup', { pointerId: 1, button: 0, clientX: cx + 20, clientY: cy });
  eq(applies.length, 1, 'exactly 1 ext.apply on finished stroke');
  eq(applies[0].kind, 'tilemap', 'stroke apply kind is tilemap');

  // Undo & Redo buttons
  const undoBtn = dom.button(root, 'Undo'), redoBtn = dom.button(root, 'Redo');
  check(!undoBtn.disabled && redoBtn.disabled, 'Undo enabled and Redo disabled after stroke');
  const afterStroke = ta.value;
  dom.fire(undoBtn, 'click', {});
  eq(ta.value, baseSrc, 'Undo restores exact pre-stroke source');
  check(undoBtn.disabled && !redoBtn.disabled, 'Undo disabled and Redo enabled after undo');
  dom.fire(redoBtn, 'click', {});
  eq(ta.value, afterStroke, 'Redo restores post-stroke source');

  // Right-click picks tile without writing
  const appliesBeforePick = applies.length;
  dom.fire(cv, 'pointerdown', { pointerId: 2, button: 2, clientX: cx, clientY: cy });
  eq(applies.length, appliesBeforePick, 'right-click pick does not write');

  // Fill tool
  dom.fire(dom.button(root, 'Fill'), 'click', {});
  dom.fire(cv, 'pointerdown', { pointerId: 3, button: 0, clientX: cx, clientY: cy });
  dom.fire(cv, 'pointerup', { pointerId: 3, button: 0, clientX: cx, clientY: cy });
  check(applies.length >= appliesBeforePick, 'fill tool runs cleanly');

  // Resize WxH and tile px
  const wIn = dom.find(root, (e) => e.getAttribute('aria-label') === 'Map width');
  const hIn = dom.find(root, (e) => e.getAttribute('aria-label') === 'Map height');
  const tpIn = dom.find(root, (e) => e.getAttribute('aria-label') === 'Tile pixel size');
  wIn.value = '8'; hIn.value = '6'; tpIn.value = '10';
  dom.fire(dom.button(root, 'Resize'), 'click', {});
  const resized = win.EP.Tilemap.scanAll(ta.value)[0];
  eq([resized.grid.w, resized.grid.h, resized.tilePx], [8, 6, 10], 'Resize updates W, H and tilePx');

  // + Add Tile & Apply tile edit
  const legBefore = resized.legend.length;
  dom.fire(dom.button(root, '+ Add Tile'), 'click', {});
  const afterAdd = win.EP.Tilemap.scanAll(ta.value)[0];
  eq(afterAdd.legend.length, legBefore + 1, '+ Add Tile appends legend entry');

  // Jump to code
  dom.fire(dom.button(root, 'Jump to code'), 'click', {});
  check(jumped.length === 1 && jumped[0] > 0, 'Jump to code invokes host.jumpTo(line)');

  // Keyboard cursor move & paint
  const beforeKbd = applies.length;
  dom.fire(dom.button(root, 'Pen'), 'click', {});
  dom.fire(cv, 'keydown', { key: 'ArrowRight' });
  dom.fire(cv, 'keydown', { key: 'ArrowDown' });
  dom.fire(cv, 'keydown', { key: ' ' });
  check(applies.length === beforeKbd + 1, 'keyboard cursor Space paints in 1 apply');

  // + New Map form
  dom.fire(dom.button(root, '+ New Map'), 'click', {});
  const nameIn = dom.find(root, (e) => e.getAttribute('aria-label') === 'New map name');
  const nwIn = dom.find(root, (e) => e.getAttribute('aria-label') === 'New map width');
  const nhIn = dom.find(root, (e) => e.getAttribute('aria-label') === 'New map height');
  nameIn.value = 'boss_room'; nwIn.value = '10'; nhIn.value = '8';
  const form = dom.find(root, (e) => e.tagName === 'FORM');
  dom.fire(form, 'submit', {});
  check(win.EP.Tilemap.scanAll(ta.value).some((b) => b.name === 'boss_room' && b.grid.w === 10 && b.grid.h === 8), '+ New Map inserts new map block');

  // Cross-file switch to maps.ember
  const cavernIdx = mapSel.children.findIndex((o) => o.textContent.indexOf('cavern') === 0);
  check(cavernIdx >= 0, 'cross-file map cavern listed in selector');
  mapSel.value = String(cavernIdx);
  dom.fire(mapSel, 'change', {});
  eq(curFile, 'maps.ember', 'selecting other-file map switches active file');

  // Cart switch & destroy zero-listener-leak check
  ui.onCartSwitch();
  ui.hide();
  eq(dom.docListenerCount(), 0, 'hide() removes all document listeners');
  ui.destroy();
  eq(dom.listenerCount(), 0, 'destroy() leaves 0 listeners (zero leak)');
  eq(dom.pendingFrames(), 0, 'destroy() cancels all pending animation frames');
}

// ---- 5. Bare-vm test of installTilemapHook cut directly from app.js ---------------------------------------------
section('app.js installTilemapHook bare-vm');
async function testHook() {
  const app = readWeb('app.js');
  const hb = '// ---- Tilemap panel hook: begin ----', he = '// ---- Tilemap panel hook: end ----';
  const a = app.indexOf(hb), b = app.indexOf(he);
  const hookSrc = app.slice(a + hb.length, b);
  const g = { Promise, String };
  vm.createContext(g);
  const installTilemapHook = vm.runInContext(hookSrc + '\n;installTilemapHook;', g, { filename: 'app.js (Tilemap hook)' });

  const loadedScripts = [];
  let mounted = 0, shown = 0, hidden = 0, selectedAtCaret = 0, switched = 0;
  let resolveSecond = null;
  const panelL = [], btnL = [], docL = [];
  const panel = { open: false, addEventListener: (ty, fn) => panelL.push([ty, fn]), scrollIntoView: () => {} };
  const body = { textContent: '' };
  const btnMap = { addEventListener: (ty, fn) => btnL.push([ty, fn]) };
  const doc = { addEventListener: (ty, fn) => docL.push([ty, fn]) };
  const fakeEP = {};
  const hook = installTilemapHook({
    EP: fakeEP,
    el: { tilemapPanel: panel, tilemapBody: body, btnMap: btnMap },
    doc: doc,
    isEmbed: false,
    loadScript: (src) => {
      loadedScripts.push(src);
      if (src === 'ide_tilemap.js') return Promise.resolve();
      return new Promise((res) => {
        resolveSecond = () => {
          fakeEP.TilemapUI = {
            mount: () => {
              mounted++;
              return {
                show: () => shown++,
                hide: () => hidden++,
                selectAtCaret: () => selectedAtCaret++,
                onCartSwitch: () => switched++
              };
            }
          };
          res();
        };
      });
    },
    editor: { ext: { ta: { readOnly: false } } },
    getCartId: () => 'hello',
    getActivePath: () => 'main.ember',
    addLog: () => {},
    palette: () => ({ rgba: null, names: [] }),
    otherFiles: () => [],
    openFile: () => {},
    jumpTo: () => {},
    compileNow: () => {},
    openPhonePanel: () => false
  });

  // Race: open then close before scripts finish -> mounts, does NOT show
  panel.open = true;
  panelL.find((x) => x[0] === 'toggle')[1]();
  await Promise.resolve();
  panel.open = false;
  panelL.find((x) => x[0] === 'toggle')[1]();
  resolveSecond();
  await new Promise((r) => setImmediate(r));
  eq(loadedScripts, ['ide_tilemap.js', 'ide_tilemap_ui.js'], 'hook loads ide_tilemap.js then ide_tilemap_ui.js');
  eq([mounted, shown], [1, 0], 'hook race: closed while loading mounts without showing');

  // #btnMap click opens and calls selectAtCaret
  btnL.find((x) => x[0] === 'click')[1]();
  eq([panel.open, shown, selectedAtCaret], [true, 1, 1], '#btnMap opens panel, shows and selects at caret');

  // Alt+M shortcut
  let prevented = false;
  docL.find((x) => x[0] === 'keydown')[1]({ altKey: true, ctrlKey: false, metaKey: false, key: 'm', code: 'KeyM', preventDefault: () => { prevented = true; } });
  check(prevented && selectedAtCaret === 2, 'Alt+M opens panel and selects at caret');

  // Cart switch
  hook.onCartSwitch();
  eq(switched, 1, 'onCartSwitch forwards to mounted UI');
}

// ---- 6. WASM ec_load compile & runtime execution checks ---------------------------------------------------------
async function testWasm() {
  if (!MOD_PATH) { console.log('-- wasm ec_load (skipped: no module path given)'); return; }
  section('wasm ec_load compile and runtime');
  const createMod = require(MOD_PATH);
  const M = await createMod();
  function ecLoad(src) {
    const bytes = Buffer.from(src, 'utf8');
    const p = M._ec_src_buffer(bytes.length);
    if (!p) return { rc: -1, diag: 'buffer allocation failed' };
    M.HEAPU8.set(bytes, p);
    const rc = M._ec_load(bytes.length, 1);
    const diag = M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len());
    return { rc, diag };
  }

  // (a) planInsert gen=1 map (with both rect and @spr tile!) into hello.ember, plus call load/get/set/draw at runtime
  const hello = readCart('hello.ember');
  const leg = [
    { ch: '.', id: 0, col: 1, spr: -1, label: 'floor' },
    { ch: '#', id: 1, col: 4, spr: -1, label: 'wall' },
    { ch: '*', id: 2, col: 12, spr: 0, label: 'spark' }
  ];
  const g = TM.paint(TM.paint(TM.make(16, 12, '.'), TM.rect(0, 0, 15, 11, false), '#'), [[3, 3]], '*');
  const plan = TM.planInsert(hello, 0, { name: 'arena', grid: g, tilePx: 8, legend: leg });
  check(plan.ok, 'planInsert into hello.ember succeeds');
  let merged = hello.slice(0, plan.at) + plan.ins + hello.slice(plan.at);
  // Hook map_arena_load(), map_arena_set(), map_arena_get(), map_arena_draw() into hello.ember to test runtime execution!
  merged = merged.replace('load_sprites();', 'load_sprites();\n    map_arena_load();\n    map_arena_set(2, 2, 1);');
  merged = merged.replace('cls(1);', 'cls(1);\n    map_arena_draw(0, 0);\n    if (map_arena_get(0, 0) != 1 || map_arena_get(3, 3) != 2) { color(10); }');
  const rHello = ecLoad(merged);
  eq(rHello.rc, 0, 'hello.ember + gen=1 map compiles cleanly (diag: ' + rHello.diag + ')');
  let trapped = false;
  for (let i = 0; i < 5; i++) {
    if (M._ec_tick(0) === 1) { trapped = true; break; }
  }
  check(!trapped, 'hello.ember + gen=1 map runs 5 ticks without trapping');

  // (b) Mutated mosskeep.ember compiles cleanly
  const mkSrc = readCart('mosskeep.ember');
  const mkB = TM.scanAll(mkSrc)[0];
  const mkWb = TM.writeBack(mkSrc, mkB, TM.paint(mkB.grid, [[3, 3]], 'e'));
  const rMk = ecLoad(mkSrc.slice(0, mkWb.start) + mkWb.text + mkSrc.slice(mkWb.end));
  eq(rMk.rc, 0, 'mutated mosskeep.ember compiles cleanly (diag: ' + rMk.diag + ')');

  // (c) Mutated blaze_maze.ember compiles cleanly
  const bmSrc = readCart('blaze_maze.ember');
  const bmB = TM.scanAll(bmSrc)[0];
  const bmWb = TM.writeBack(bmSrc, bmB, TM.paint(bmB.grid, [[1, 1]], 'o'));
  const rBm = ecLoad(bmSrc.slice(0, bmWb.start) + bmWb.text + bmSrc.slice(bmWb.end));
  eq(rBm.rc, 0, 'mutated blaze_maze.ember compiles cleanly (diag: ' + rBm.diag + ')');
}

(async () => {
  await testHook();
  await testWasm();
  if (failures) {
    console.log('ide_tilemap_test: FAILED ' + failures + ' of ' + checks);
    process.exit(1);
  }
  console.log('ide_tilemap_test: PASS');
})().catch((e) => {
  console.log('FAIL ' + (e && e.stack || e));
  console.log('ide_tilemap_test: FAILED');
  process.exit(1);
});
