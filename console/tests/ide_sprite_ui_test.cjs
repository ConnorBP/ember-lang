#!/usr/bin/env node
// ide_sprite_ui_test.cjs <ROOT>
// Node test of the lazy panel (web/console/ide_sprite_ui.js) on a fake DOM (sprite_fake_dom.cjs) and a fake editor ext built on
// the real EP.Lex.Highlighter and EP.History. It checks the plan's panel contract (docs/planning/plan_SPRITE_EDITOR.md
// 2.7, 2.9, 3, 6.1 item 10): the bare load, the mount, one ext.apply per operation with the exact text, the own/foreign
// edit rules, the New form and its keys, focus rules, and the static page rules. It does not judge pixels or layout:
// those need a browser. ASCII only.
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const { makeEnv, makeExt } = require('./sprite_fake_dom.cjs');

const ROOT = path.resolve(process.argv[2] || '.');
const WEB = path.join(ROOT, 'web', 'console');
const PRIVATE_RE = new RegExp(['pri', 'sm'].join(''), 'i');   // the private editor product name, kept out of the source text
let failures = 0, checks = 0;
function check(ok, what) { checks++; if (!ok) { failures++; console.log('FAIL ' + what); } }
function eq(a, b, what) {
  checks++;
  const x = JSON.stringify(a), y = JSON.stringify(b);
  if (x !== y) { failures++; console.log('FAIL ' + what + '\n  got      ' + String(x).slice(0, 500) + '\n  expected ' + String(y).slice(0, 500)); }
}
const read = (f) => fs.readFileSync(path.join(WEB, f), 'utf8');

// ---- Docs > Keys lists the sprite editor's keys (2.9): one row per key group, so deleting one fails here ------------------------
{
  const page = read('index.html'), at = page.indexOf('<strong>Sprite editor</strong>'), end = at < 0 ? -1 : page.indexOf('</table>', at);
  check(at >= 0 && end > at, 'Docs > Keys has a Sprite editor group');
  const tAt = page.indexOf('id="docsKeysTable"'), tEnd = tAt < 0 ? -1 : page.indexOf('</table>', tAt);
  check(tAt >= 0 && at > tAt && at < tEnd && end <= tEnd + 8, 'Docs > Keys: the sprite group is inside #docsKeysTable');
  const rows = tAt < 0 || tEnd < 0 ? '' : page.slice(Math.max(at, tAt), tEnd);
  // each row is a keycap cell and an action cell; compare the text with the tags taken out, as one pair
  const strip = (h) => h.replace(/<[^>]*>/g, '');
  const pairs = [...rows.matchAll(/<tr><td class="kk">(.*?)<\/td><td>(.*?)<\/td><\/tr>/g)].map((m) => [strip(m[1]), strip(m[2])]);
  // a row counts only when its own keys (the start of the cell) sit against its own action: no row may borrow another's
  const row = (keys, action) => pairs.some(([k, a]) => k.indexOf(keys) === 0 && a.indexOf(action) === 0);
  const groups = [['Alt+P', row('Alt+P', 'open the sprite editor')], ['Tab', row('Tab/Shift+Tab in the sprite editor', 'move through')], ['Esc', row('Esc in the sprite editor', 'cancel a line')],
    ['undo', row('Ctrl/Cmd+Z in the sprite editor', 'undo')], ['redo', row('Ctrl/Cmd+Shift+Z or Ctrl+Y in the sprite editor', 'redo')], ['Ctrl/Cmd+S', row('Ctrl/Cmd+S in the sprite editor', 'compile now')],
    ['colours 0-9', row('0-9 or a-f', 'pick that colour')], ['clear', row('.', 'pick clear')], ['[', row('[', 'previous colour')], [']', row(']', 'next colour')],
    ['P', row('P', 'tool: Pen')], ['X', row('X', 'tool: Erase')], ['G', row('G', 'tool: Fill')], ['L', row('L', 'tool: Line')], ['R', row('R', 'tool: Rect')], ['I', row('I', 'tool: Pick')],
    ['H', row('H', 'flip left-right')], ['V', row('V', 'flip up-down')], ['T', row('T', 'rotate 90 degrees')], ['M', row('M', 'mirror drawing in x')], ['Shift+M', row('Shift+M', 'mirror drawing in y')],
    ['Arrows', row('Arrows', 'move the keyboard cursor')], ['Shift+Arrows', row('Shift+Arrows', 'shift the sprite')], ['Space', row('Space or Enter', 'use the tool at the cursor')],
    ['Shift+Space', row('Shift+Space or Shift+Enter or Shift+click', 'the other form')],
    ['grid', row('#', 'grid on or off')], ['zoom in', row('+ or =', 'zoom in')], ['zoom out', row('-', 'zoom out')]];
  for (const [name, ok] of groups) check(ok, 'Docs > Keys sprite group has the row: ' + name);
}

// ---- static rules (3.9, 6.1 item 10) ----------------------------------------------------------------------------------------
// the panel's rules are the sprite block of console.css, fenced by two comments; every CSS check runs on that slice only,
// because console.css holds other panels' rules (.ide-pick and .ide-find are z-index 7, other .editor-wrap rules exist)
const CSS_ALL = read('console.css');
const FENCE_BEGIN = '/* ---- sprite editor (plan_SPRITE_EDITOR 2.10): begin ---- */', FENCE_END = '/* ---- sprite editor: end ---- */';
const fb = CSS_ALL.indexOf(FENCE_BEGIN), fe = CSS_ALL.indexOf(FENCE_END);
check(fb >= 0 && fe > fb, 'console.css has the sprite editor fence (begin and end comments, in that order)');
if (!(fb >= 0 && fe > fb)) { console.log('ide_sprite_ui_test: FAIL'); process.exit(1); }
// the toolbar button is the markup plan 2.8 pins (the same line as wave 0's dev page): no aria-label, a dialog popup hint
check(/<button type="button" role="tab" class="ws-tab" id="btnSprite" aria-controls="spritesPanel"[^>]* aria-keyshortcuts="Alt\+P">Sprites<\/button>/.test(read('index.html')),
  'index.html: #btnSprite is the tab of the sprites');
const UI_SRC = read('ide_sprite_ui.js'), CSS_SRC = CSS_ALL.slice(fb, fe + FENCE_END.length);
for (const [name, src] of [['ide_sprite_ui.js', UI_SRC], ['ide_sprite.js', read('ide_sprite.js')]]) {
  for (const bad of ['innerHTML', 'insertAdjacentHTML', 'outerHTML', 'document.write', 'eval(', 'new Function', 'alert(', 'confirm(', 'prompt(', 'window.open', 'clipboard', 'createObjectURL', 'download']) {
    check(src.indexOf(bad) < 0, name + ' does not contain ' + bad);
  }
  check(/^[\x00-\x7f]*$/.test(src), name + ' is ASCII only');
  check(!PRIVATE_RE.test(src), name + ' names no private editor');
}
check(/^[\x00-\x7f]*$/.test(CSS_SRC) && !PRIVATE_RE.test(CSS_SRC), 'the sprite block of console.css is ASCII and clean');
check(!/\binnerHTML\b/.test(CSS_SRC), 'css has no script text');
// inline styles are numeric px only: the panel writes no .style at all except through the helper rules below
check(!/\.style\./.test(UI_SRC) || /\.style\.(left|top|width|height)\s*=\s*[^;]*'px'/.test(UI_SRC), 'inline styles are numeric px only');
// every rule that gives an element a display needs a [hidden] rule (node cannot see layout)
for (const sel of ['.ide-spr', '.ide-spr-new', '.ide-spr-chip', '.ide-spr-btn']) check(CSS_SRC.indexOf(sel + '[hidden]') >= 0, 'css has a [hidden] rule for ' + sel);
check(/@media \(max-width: 599px\)[^{]*\{[^}]*\.ide-spr[^}]*position: fixed/.test(CSS_SRC.replace(/\n/g, ' ')), 'css: the phone sheet is position fixed under 600px');
{
  const ruleBody = (css, sel) => { const m = new RegExp('(?:^|[\\s}])' + sel.replace(/[.]/g, '\\.') + '\\s*\\{([^}]*)\\}').exec(css); return m ? m[1] : null; };
  const media = /@media \(max-width: 599px\)\s*\{([\s\S]*)$/.exec(CSS_SRC), phone = media ? media[1] : '';
  const desk = CSS_SRC.slice(0, media ? media.index : CSS_SRC.length);
  const dRule = ruleBody(desk, '.ide-spr'), pRule = ruleBody(phone, '.ide-spr');
  check(dRule !== null && /z-index: 8\b/.test(dRule), 'css: the .ide-spr rule holds z-index 8 (above the go-to picker and the find bar at 7)');
  check(pRule !== null && /position: fixed/.test(pRule) && /z-index: 45\b/.test(pRule), 'css: the .ide-spr rule of the phone block holds position fixed and z-index 45');
}
check(/\.editor-wrap\s*\{\s*position: relative/.test(CSS_SRC), 'css: .editor-wrap is positioned');
check(/\.ide-spr-chip[^{]*\{[^}]*pointer-events: auto/.test(CSS_SRC.replace(/\n/g, ' ')), 'css: chip takes pointer events');

// ---- bare load: no DOM, no timers at load (6.1) -----------------------------------------------------------------------------
{
  const ctx = vm.createContext({ window: {}, performance, console });
  for (const f of ['ide_lex.js', 'ide_sym.js', 'ide_sprite.js', 'ide_sprite_ui.js']) vm.runInContext(read(f), ctx, { filename: f });
  const EP = ctx.window.EP;
  check(!!EP.SpriteUI, 'bare load: EP.SpriteUI defined');
  eq(['open', 'close', 'isOpen', 'stats'].map((k) => typeof EP.SpriteUI[k]), ['function', 'function', 'function', 'function'], 'bare load: the pinned API');
  check(EP.SpriteUI.isOpen() === false, 'bare load: closed');
  eq(EP.SpriteUI.stats(), {}, 'bare load: stats before any open');
  EP.SpriteUI.close('user');                       // closing a never-opened panel is a no-op
}

// ---- fixtures ---------------------------------------------------------------------------------------------------------------
const IND = '        ', CL = '    ';
function body(rows, ind, cl) { ind = ind === undefined ? IND : ind; cl = cl === undefined ? CL : cl; return '\n' + rows.map((r) => ind + r + '\n').join('') + cl; }
function cart(rows, extra) {
  return 'const S_A: i64 = 0;\n@on_reload\nfn load_sprites() {\n    sprite(r"""' + body(rows) + '""", S_A);\n}\n' + (extra || '') +
    '@entry\nfn boot() -> i64 {\n    load_sprites();\n    return 1;\n}\n';
}
const ROWS = ['....', '.1..', '....', '....'];
const TEXT = cart(ROWS);
const NAMES = ['VOID', 'NIGHT', 'DUSK', 'SLATE', 'STEEL', 'FOG', 'MIST', 'FROST', 'CINDER', 'EMBER', 'FLAME', 'BLAZE', 'AMBER', 'GLOW', 'SPARK', 'TIDE'];

function setup(text, o) {
  o = o || {};
  const env = makeEnv();
  if (o.coarse) env.coarse = true;
  env.stageSize = o.stage || [400, 400];                // what the fake layout reports for .ide-spr-stage
  const mk = env.document.createElement;
  env.document.createElement = (t) => {
    const n = mk(t);
    let own = 0;
    Object.defineProperty(n, 'clientWidth', { get: () => (n.className === 'ide-spr-stage' ? env.stageSize[0] : own), set: (v) => { own = v; }, configurable: true });
    Object.defineProperty(n, 'clientHeight', { get: () => (n.className === 'ide-spr-stage' ? env.stageSize[1] : own), set: (v) => { own = v; }, configurable: true });
    return n;
  };
  const ctx = vm.createContext(env.global);
  for (const f of ['ide_lex.js', 'ide_history.js', 'editor.js', 'ide_sym.js', 'ide_sprite.js', 'ide_sprite_ui.js']) vm.runInContext(read(f), ctx, { filename: f });
  const EP = env.global.EP, S = EP.Sprite;
  const X = makeExt(env, EP, text, { focusOnApply: !!o.focusOnApply });
  const calls = { compile: 0, logs: [], loads: 0 };
  const btn = env.document.createElement('button'); btn.id = 'btnSprite'; env.document.body.appendChild(btn);
  const opts = {
    palette: () => ({ rgba: null, names: NAMES.slice() }),
    status: () => ({ chip: 'LIVE', text: 'running' }),
    compileNow: () => { calls.compile++; },
    log: (m) => { calls.logs.push(m); },
    loadSpriteUI: () => { calls.loads++; return Promise.resolve(); },
  };
  if (o.noPalette) delete opts.palette;
  if (o.readOnly) X.ta.readOnly = true;
  const T = { env, EP, S, X, ext: X.ext, ta: X.ta, opts, calls, btn, text0: text };
  T.ui = EP.SpriteUI;
  T.at = (needle, k) => { const i = text.indexOf(needle); return i + (k || 0); };
  T.block = (off) => { X.ext.flush(); return S.findAt(X.ta.value, off, X.hl); };
  T.open = (off, how) => {
    X.ta.setSelectionRange(off === undefined ? text.indexOf('r"""') + 4 : off);
    const b = off === null ? null : T.block(X.ta.selectionStart);
    T.ui.open({ ext: X.ext, opts, block: b, how: how || 'chip', opener: X.ta });
    T.st = T.ui._state();
    T.cv = T.st.els.cv;
    T.setStage();
    return b;
  };
  T.setStage = (w, h) => {
    const E = T.st.els;
    if (w !== undefined) env.stageSize = [w, h === undefined ? w : h];   // a layout change; the panel's own resize pass runs
    T.cv.rect = { left: 0, top: 0, width: E.stage.clientWidth, height: E.stage.clientHeight };
    env.global.fireWindow('resize');
    env.flushRaf();
  };
  T.pt = (cx, cy) => ({ clientX: T.st.ox + cx * T.st.zoom + T.st.zoom / 2, clientY: T.st.oy + cy * T.st.zoom + T.st.zoom / 2 });
  let pid = 0;
  T.ptr = (type, cx, cy, extra) => {
    const e = new env.Event(type, Object.assign({ pointerId: (extra && extra.pointerId) || 1, button: 0, pointerType: 'mouse', shiftKey: false, altKey: false }, T.pt(cx, cy), extra || {}));
    T.cv.dispatchEvent(e); return e;
  };
  T.stroke = (cells, extra) => {
    T.ptr('pointerdown', cells[0][0], cells[0][1], extra);
    for (let i = 1; i < cells.length; i++) T.ptr('pointermove', cells[i][0], cells[i][1], extra);
    T.ptr('pointerup', cells[cells.length - 1][0], cells[cells.length - 1][1], extra);
  };
  T.key = (key, extra, target) => {
    const e = new env.Event('keydown', Object.assign({ key, code: '', ctrlKey: false, metaKey: false, shiftKey: false, altKey: false }, extra || {}));
    (target || T.cv).dispatchEvent(e); return e;
  };
  T.click = (node) => { node.dispatchEvent(new env.Event('click')); };
  T.btn_ = (label) => T.st.root.all((n) => n.tagName === 'BUTTON' && (n.textContent === label || n.getAttribute('aria-label') === label))[0];
  T.applies = () => X.log.applies;
  T.status = () => T.st.els.status.textContent;
  T.form = () => T.st.form;
  return T;
}
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

// =============================================================================================================================
async function main() {
  // ---- mount ------------------------------------------------------------------------------------------------------------
  {
    const T = setup(TEXT);
    const b = T.open();
    const st = T.st, root = st.root;
    check(!!b, 'mount: the fixture block is found');
    check(T.ui.isOpen(), 'mount: isOpen');
    check(root.parentNode === T.X.wrap, 'mount: the panel is a child of .editor-wrap');
    eq([root.getAttribute('role'), root.getAttribute('aria-label'), root.hidden], ['dialog', 'Sprite editor', false], 'mount: dialog role, label, visible');
    check(root.tabIndex === -1, 'mount: root tabindex -1');
    eq(root.byClass('sw-btn').length, 17, 'mount: 17 swatch buttons (16 colours and clear)');
    check(root.byClass('ide-spr-clear').length === 1 && root.byClass('pal-15').length === 1, 'mount: clear swatch and .pal-15');
    eq(root.byClass('ide-spr-tools')[0].getAttribute('role'), 'toolbar', 'mount: tools toolbar');
    eq(root.byClass('ide-spr-pal')[0].getAttribute('aria-label'), 'Colours', 'mount: palette toolbar label');
    eq([T.cv.getAttribute('role'), T.cv.getAttribute('aria-roledescription'), T.cv.tabIndex], ['application', 'pixel canvas', 0], 'mount: canvas role and tabindex');
    check(/^Sprite S_A, 4 by 4 pixels\./.test(T.cv.getAttribute('aria-label')), 'mount: canvas aria-label ' + T.cv.getAttribute('aria-label'));
    check(T.env.document.activeElement === T.cv, 'mount: focus is on the canvas');
    eq(st.els.title.textContent, 'sprite S_A 4x4 - line 4', 'mount: the title before describe needs no index');
    check(root.all((n) => n.tagName === 'FORM').length === 1 && T.form().el.hidden, 'mount: the New form exists and is hidden');
    T.env.runTimers(1);                               // the describe timer
    eq(st.els.title.textContent, 'sprite 0 S_A 4x4 - line 4 in load_sprites', 'mount: the title after describe');
    check(T.ui.stats().describeMs >= 0 && T.ui.stats().openMs >= 0, 'mount: stats are filled');
    check(T.st.pal.length === 16 && T.st.pal[0] === 'rgb(10,20,30)', 'mount: null palette falls back to the swatch colours');
    eq(st.swatches[10].lastChild.textContent, 'FLAME', 'mount: swatch names come from opts.palette()');
    check(st.swatches[10].getAttribute('aria-label') === 'Colour a FLAME' && st.swatches[16].getAttribute('aria-label') === 'Clear (transparent)', 'mount: swatch aria-labels');
    eq(st.els.cur.textContent, 'a FLAME', 'mount: the colour readout');
    check(T.st.els.cv._ctx.log.fillRect > 0, 'mount: the first paint drew pixels');
    T.env.runTimers(250);
    check(/LIVE/.test(T.status()), 'mount: opts.status() chip reaches the status line every 250 ms');
    check(root.all((n) => n.tagName === 'BUTTON' && !n.getAttribute('aria-label') && !n.textContent).length === 0, 'mount: every button has a name');
    // a second open reuses the DOM
    const nodes = root.all(() => true).length;
    T.ui.close('user');
    check(!T.ui.isOpen() && root.hidden === true, 'close: hidden and not open');
    T.open();
    check(T.st.root === root && root.all(() => true).length === nodes, 'reopen: the DOM is reused, not rebuilt');
    T.ui.close('user');
    T.env.runTimers(2000);
    check(T.env.timers.length === 0, 'close: no timer or interval is left running');
  }

  // ---- one stroke = exactly one apply ---------------------------------------------------------------------------------------
  {
    const T = setup(TEXT);
    T.open(); T.env.runTimers(1);
    const open = TEXT.indexOf('r"""'), bs = open + 4, be = TEXT.indexOf('""", S_A');
    T.ptr('pointerdown', 0, 0);
    T.ptr('pointermove', 1, 0); T.ptr('pointermove', 3, 0);
    eq(T.applies().length, 0, 'stroke: nothing is written during the drag');
    T.ptr('pointerup', 3, 0);
    eq(T.applies().length, 1, 'stroke: exactly one ext.apply');
    const a = T.applies()[0], expBody = body(['aaaa', '.1..', '....', '....']);
    eq([a.kind, a.start, a.end, a.selStart, a.selEnd], ['sprite', bs, be, open, open], 'stroke: kind, the body range and the caret on the opener');
    eq(a.text, expBody, 'stroke: the replacement text (string surgery, not serialize)');
    eq(T.ta.value, TEXT.slice(0, bs) + expBody + TEXT.slice(be), 'stroke: the cart text');
    check(T.st.block.body[1] - T.st.block.body[0] === expBody.length, 'stroke: the block extents follow the own edit');
    check(!T.st.els.undoBtn.disabled && T.st.els.redoBtn.disabled, 'stroke: panel Undo enabled, Redo disabled');
    eq(T.status(), 'written  |  LIVE', 'stroke: write status');
    check(T.env.document.activeElement === T.cv, 'stroke: focus stays on the canvas');
    // the same colour again: nothing to write
    T.stroke([[0, 0], [2, 0]]);
    eq(T.applies().length, 1, 'stroke: repainting the same colour writes nothing');
    // panel undo (one ext.undo)
    T.click(T.st.els.undoBtn);
    eq(T.X.log.undos, 1, 'undo: one ext.undo');
    eq(T.ta.value, TEXT, 'undo: the text is restored exactly');
    check(Array.from(T.st.g.px.slice(0, 4)).every((v) => v === 255), 'undo: the grid re-synced from the text');
    check(T.st.els.undoBtn.disabled && !T.st.els.redoBtn.disabled, 'undo: Undo disabled, Redo enabled');
    T.click(T.st.els.redoBtn);
    eq(T.ta.value, TEXT.slice(0, bs) + expBody + TEXT.slice(be), 'redo: the text is back');
    T.key('z', { ctrlKey: true });
    eq(T.ta.value, TEXT, 'keys: Ctrl+Z is the panel undo');
    T.key('Z', { ctrlKey: true, shiftKey: true });
    check(T.ta.value !== TEXT, 'keys: Ctrl+Shift+Z is redo');
    T.key('z', { metaKey: true });
    eq(T.ta.value, TEXT, 'keys: Cmd+Z is undo');
    T.key('y', { ctrlKey: true });
    check(T.ta.value !== TEXT, 'keys: Ctrl+Y is redo');
    T.key('s', { ctrlKey: true });
    eq(T.calls.compile, 1, 'keys: Ctrl+S calls opts.compileNow');
  }

  // ---- strokes that must not write -------------------------------------------------------------------------------------------
  {
    const T = setup(TEXT);
    T.open();
    T.ptr('pointerdown', 0, 0); T.ptr('pointermove', 2, 0);
    T.ptr('pointercancel', 2, 0);
    eq(T.applies().length, 0, 'cancel: pointercancel writes nothing');
    check(Array.from(T.st.g.px.slice(0, 4)).every((v) => v === 255), 'cancel: the grid is restored from the snapshot');
    T.ptr('pointerdown', 0, 0); T.ptr('pointermove', 2, 0);
    T.ui.close('user');
    eq(T.applies().length, 0, 'cancel: closing mid-stroke writes nothing');
    eq(T.ta.value, TEXT, 'cancel: the text is untouched');
    T.open();
    T.ptr('pointerdown', 0, 0); T.ptr('pointermove', 1, 0);
    T.cv.dispatchEvent(new T.env.Event('lostpointercapture', { pointerId: 1 }));
    T.ptr('pointerup', 1, 0);
    eq(T.applies().length, 0, 'cancel: lostpointercapture is a cancel and the later up is a no-op');
    // lostpointercapture after a normal up (real browsers) must not undo or double write
    T.stroke([[0, 3], [1, 3]]);
    T.cv.dispatchEvent(new T.env.Event('lostpointercapture', { pointerId: 1 }));
    eq(T.applies().length, 1, 'cancel: lostpointercapture after pointerup is ignored');
    // read-only
    const R = setup(TEXT, { readOnly: true });
    R.open();
    check(/read-only: no game is loaded/.test(R.status()), 'read-only: the note');
    R.stroke([[0, 0], [3, 0]]);
    eq(R.applies().length, 0, 'read-only: a stroke writes nothing');
    check(R.st.els.newBtn.disabled && R.st.tools['tool-pen'].disabled, 'read-only: New and the tools are disabled');
    R.click(R.st.els.newBtn);
    check(R.form().el.hidden, 'read-only: New does not open the form');
    // second pointer cancels
    const P = setup(TEXT);
    P.open();
    P.ptr('pointerdown', 0, 0); P.ptr('pointermove', 1, 0);
    P.ptr('pointerdown', 2, 2, { pointerId: 2, pointerType: 'touch' });
    P.ptr('pointermove', 3, 2, { pointerId: 2, pointerType: 'touch' });
    P.ptr('pointerup', 3, 2, { pointerId: 2, pointerType: 'touch' });
    P.ptr('pointerup', 1, 0);
    eq(P.applies().length, 0, 'pinch: a second pointer cancels the stroke and nothing is written');
    check(P.st.gest === null && P.st.pointers.size === 0, 'pinch: gesture state is cleared when every pointer is up');
    P.stroke([[0, 0], [1, 0]]);
    eq(P.applies().length, 1, 'pinch: drawing works again after the gesture');
  }

  // ---- tools: mirror, fill, line, rect, picker, long press, flips, resize, clear -------------------------------------------------
  {
    const T = setup(TEXT);
    T.open();
    const open = TEXT.indexOf('r"""'), bs = open + 4, be = TEXT.indexOf('""", S_A');
    const wrote = (rows) => body(rows);
    T.click(T.st.tools.mx);
    T.ptr('pointerdown', 0, 0); T.ptr('pointerup', 0, 0);
    eq(T.applies()[0].text, wrote(['a..a', '.1..', '....', '....']), 'mirror X: one pixel paints its mirror too');
    T.ui.close('user'); const T2 = setup(TEXT); T2.open();
    T2.key('g');                                              // fill
    check(T2.st.tool === 'fill', 'tools: G picks fill');
    T2.ptr('pointerdown', 0, 0); T2.ptr('pointerup', 0, 0);
    eq(T2.applies()[0].text, wrote(['aaaa', 'a1aa', 'aaaa', 'aaaa']), 'fill: 4-connected flood in one write');
    const T3 = setup(TEXT); T3.open();
    T3.key('3'); T3.key('l');
    T3.ptr('pointerdown', 0, 0); T3.ptr('pointermove', 3, 3);
    eq(T3.applies().length, 0, 'line: no write during the preview');
    T3.ptr('pointerup', 3, 3);
    eq(T3.applies().length, 1, 'line: one write');
    eq(T3.applies()[0].text, wrote(['3...', '.3..', '..3.', '...3']), 'line: the pixels (diagonal over the 1)');
    const T4 = setup(TEXT); T4.open();
    T4.key('c'); T4.key('r');
    T4.ptr('pointerdown', 0, 0); T4.ptr('pointerup', 3, 3);
    eq(T4.applies()[0].text, wrote(['cccc', 'c1.c', 'c..c', 'cccc']), 'rect: outline');
    const T5 = setup(TEXT); T5.open();
    T5.key('r'); T5.ptr('pointerdown', 0, 0, { shiftKey: true }); T5.ptr('pointerup', 1, 1, { shiftKey: true });
    eq(T5.applies()[0].text, wrote(['aa..', 'aa..', '....', '....']), 'rect: Shift fills it');
    const T6 = setup(TEXT); T6.open();
    T6.key('i'); T6.ptr('pointerdown', 1, 1); T6.ptr('pointerup', 1, 1);
    eq([T6.st.color, T6.st.tool, T6.applies().length], [1, 'pen', 0], 'picker: picks the colour, returns to the previous tool, writes nothing');
    T6.ptr('pointerdown', 1, 1, { button: 2 });
    T6.ptr('pointerup', 1, 1, { button: 2 });
    T6.ptr('pointerdown', 0, 0, { altKey: true }); T6.ptr('pointerup', 0, 0, { altKey: true });
    eq([T6.st.color, T6.applies().length], [255, 0], 'picker: right button and Alt+click pick, picking clear selects clear');
    const T7 = setup(TEXT); T7.open();
    T7.ptr('pointerdown', 1, 1, { pointerType: 'touch' });
    T7.env.runTimers(449); check(T7.st.color === 10, 'long press: not yet at 449 ms');
    T7.env.runTimers(2);
    eq(T7.st.color, 1, 'long press: picks the colour under the finger after 450 ms');
    T7.ptr('pointerup', 1, 1, { pointerType: 'touch' });
    eq(T7.applies().length, 0, 'long press: the lift writes nothing');
    const T8 = setup(TEXT); T8.open();
    T8.click(T8.btn_('Flip H'));
    eq(T8.applies()[0].text, wrote(['....', '..1.', '....', '....']), 'flip H: one write');
    T8.click(T8.btn_('Flip V'));
    eq(T8.applies().length, 2, 'flip V: one more write');
    const T9 = setup(TEXT); T9.open();
    T9.st.els.wIn.value = '6'; T9.st.els.hIn.value = '4';
    T9.click(T9.st.els.resizeBtn);
    eq(T9.applies()[0].text, wrote(['......', '.1....', '......', '......']), 'resize: extends from the top left with clear');
    T9.st.els.wIn.value = '0'; T9.click(T9.st.els.resizeBtn);
    eq(T9.applies().length, 1, 'resize: an invalid size writes nothing');
    check(/W and H must be whole numbers/.test(T9.status()), 'resize: invalid size note');
    const T10 = setup(TEXT); T10.open();
    T10.click(T10.btn_('Clear'));
    eq(T10.applies()[0].text, wrote(['....', '....', '....', '....']), 'clear: one write');
    T10.click(T10.btn_('Clear'));
    eq(T10.applies().length, 1, 'clear: clearing a clear sprite writes nothing');
    const T11 = setup(cart(['ab', 'cd'])); T11.open();
    T11.click(T11.btn_('Rotate'));
    eq(T11.applies()[0].text, body(['ca', 'db']), 'rotate: clockwise on a square sprite');
    const T12 = setup(TEXT); T12.open(); T12.setStage(400, 400);
    T12.st.g = T12.S.make(4, 3, 255); T12.st.els.wIn.value = '4';
    T12.key('t');
    check(/square/.test(T12.status()), 'rotate: a non-square sprite gives a status note');
  }

  // ---- keyboard ------------------------------------------------------------------------------------------------------------
  {
    const T = setup(TEXT);
    T.open();
    const open = TEXT.indexOf('r"""'), bs = open + 4;
    T.key('b'); eq(T.st.color, 11, 'keys: b picks colour b');
    T.key('F'); eq(T.st.color, 15, 'keys: F picks colour f');
    T.key('.'); eq(T.st.color, 255, 'keys: . picks clear');
    T.key('['); eq(T.st.color, 15, 'keys: [ steps back (wraps through clear)');
    T.key(']'); T.key(']'); eq(T.st.color, 0, 'keys: ] steps forward and wraps');
    T.key('a');
    for (const [k, t] of [['p', 'pen'], ['x', 'erase'], ['g', 'fill'], ['l', 'line'], ['r', 'rect'], ['i', 'pick']]) { T.key(k); eq(T.st.tool, t, 'keys: ' + k + ' is ' + t); }
    T.key('p');
    T.key('#'); check(!T.st.gridOn, 'keys: # toggles the grid');
    T.key('m'); check(T.st.mx, 'keys: m toggles mirror x');
    T.key('M', { code: 'KeyM', shiftKey: true }); check(T.st.my, 'keys: Shift+M toggles mirror y');
    T.key('m'); T.key('M', { code: 'KeyM', shiftKey: true });
    const z0 = T.st.zoom; T.key('-'); eq(T.st.zoom, z0 - 1, 'keys: - zooms out'); T.key('+'); eq(T.st.zoom, z0, 'keys: + zooms in'); T.key('='); eq(T.st.zoom, 32, 'keys: = zooms in, clamped at 32');
    T.key('-'); T.key('-'); T.key('+'); T.key('+');
    check(!T.st.cur.on === false, 'keys: the keyboard cursor appears after a key');
    eq([T.st.cur.x, T.st.cur.y], [0, 0], 'keys: the cursor starts at 0,0');
    T.key('ArrowRight'); T.key('ArrowDown'); eq([T.st.cur.x, T.st.cur.y], [1, 1], 'keys: arrows move the cursor');
    T.key('ArrowLeft'); T.key('ArrowUp'); T.key('ArrowUp');
    eq([T.st.cur.x, T.st.cur.y], [0, 0], 'keys: the cursor stays inside the sprite');
    eq(T.applies().length, 0, 'keys: so far nothing was written');
    T.key(' ');
    eq(T.applies().length, 1, 'keys: Space paints the cursor pixel, one write');
    eq(T.applies()[0].text, body(['a...', '.1..', '....', '....']), 'keys: the pixel under the cursor');
    T.key('ArrowRight', { shiftKey: true });
    eq(T.applies().length, 2, 'keys: Shift+Arrow shifts the sprite, one write');
    eq(T.applies()[1].text, body(['.a..', '..1.', '....', '....']), 'keys: the shift wraps and moves right');
    T.key('h');
    eq(T.applies().length, 3, 'keys: h flips');
    // line by keyboard: anchor, move, commit; Esc cancels an anchor first
    const L = setup(TEXT); L.open();
    L.key('l'); L.key('ArrowRight'); L.key('Enter');
    eq(L.applies().length, 0, 'keys: the first Enter on the line tool only sets the anchor');
    L.key('ArrowDown'); L.key('ArrowDown');
    check(L.st.op && L.st.op.kbd && !!L.st.snap, 'keys: the anchor keeps a snapshot');
    L.key('Escape');
    check(L.ui.isOpen() && !L.st.op, 'keys: Esc cancels the anchor first and the panel stays open');
    eq(L.applies().length, 0, 'keys: a cancelled anchor writes nothing');
    L.key('Enter'); L.key('ArrowRight'); L.key('Enter');
    eq(L.applies().length, 1, 'keys: anchor, move, Enter commits one line');
    // keys in fields and off the canvas are not shortcuts
    const F = setup(TEXT); F.open();
    const before = F.st.tool;
    F.key('x', {}, F.st.els.wIn); F.key('g', {}, F.st.els.hIn);
    eq(F.st.tool, before, 'keys: letters typed in the W/H inputs are not shortcuts');
    F.key('z', { ctrlKey: true }, F.st.els.wIn);
    eq(F.X.log.undos, 0, 'keys: Ctrl+Z in an input keeps its native undo');
    F.key('x', {}, F.st.els.closeBtn);
    eq(F.st.tool, before, 'keys: single keys work only while the canvas has focus');
    const e = F.key('Escape', {}, F.st.els.wIn);
    check(!F.ui.isOpen() && e.defaultPrevented && e._stop, 'keys: Esc in the W input closes the panel and is consumed');
    const AK = setup(TEXT); AK.open();
    const k1 = AK.key('p', { altKey: true }); check(!k1.defaultPrevented, 'keys: Alt+letter is not consumed');
    const k2 = AK.key('Tab'); check(!k2.defaultPrevented, 'keys: Tab is never trapped');
  }

  // ---- zoom and pan -------------------------------------------------------------------------------------------------------------
  {
    const T = setup(TEXT); T.open();
    eq(T.st.zoom, 32, 'zoom: the panel fits floor(min(stage / size)) clamped to 32 (400 / 4 = 100)');
    const FZ = setup(cart(['.'.repeat(16)].concat(Array(15).fill('.'.repeat(16)))), { stage: [200, 300] }); FZ.open();
    eq([FZ.st.sw, FZ.st.sh, FZ.st.zoom], [200, 300, 12], 'zoom: the panel fit of a 16x16 sprite in a 200x300 stage is 12 (its own measure, not the test arithmetic)');
    const F = setup(TEXT); F.open();
    F.cv.dispatchEvent(new F.env.Event('wheel', { ctrlKey: true, deltaY: -1, clientX: 10, clientY: 10 }));
    eq(F.st.zoom, 32, 'zoom: Ctrl+wheel in at the maximum stays at 32');
    F.cv.dispatchEvent(new F.env.Event('wheel', { ctrlKey: true, deltaY: 1, clientX: 10, clientY: 10 }));
    eq(F.st.zoom, 31, 'zoom: Ctrl+wheel out steps down by one');
    const Z = setup(TEXT); Z.open();
    Z.st.zoom = 10; Z.st.centre = true; Z.st.sw = 400; Z.st.sh = 400;
    const wheel = new Z.env.Event('wheel', { ctrlKey: true, deltaY: -1, clientX: 200, clientY: 200 });
    Z.cv.dispatchEvent(wheel);
    check(wheel.defaultPrevented && Z.st.zoom === 11, 'zoom: Ctrl+wheel steps by one and is consumed');
    Z.st.zoom = 32; Z.st.centre = false;
    const w2 = new Z.env.Event('wheel', { ctrlKey: false, deltaX: 0, deltaY: 500, clientX: 5, clientY: 5 });
    Z.st.g = Z.S.make(32, 32, 255); Z.st.ox = 0; Z.st.oy = 0;
    Z.cv.dispatchEvent(w2);
    check(Z.st.oy < 0 && Z.st.oy >= -(32 * 32 - 32), 'pan: wheel pans a zoomed sprite, clamped so a pixel stays visible');
  }

  // ---- previews, pinch and middle-button pan ---------------------------------------------------------------------------------------
  {
    const T = setup(TEXT); T.open(); T.env.flushRaf();
    const E = T.st.els;
    eq([E.pv1.width, E.pv1.height, E.pv4.width, E.pv4.height], [4, 4, 16, 16], 'preview: 1x and 4x canvases follow the sprite size');
    const n0 = E.pv1._ctx.log.fillRect;
    E.pvBg.value = '3'; E.pvBg.dispatchEvent(new T.env.Event('change')); T.env.flushRaf();
    check(E.pv1._ctx.log.fillRect > n0, 'preview: a background change repaints');
    check(E.pv1._ctx.log.fills.some((f) => f[0] === 'rgb(10,20,30)'), 'preview: a colour background fills clear pixels with that colour');
    // pinch: two touches moving apart raise the zoom, nothing is written
    const P = setup(TEXT); P.open(); P.setStage(400, 400);
    P.st.zoom = 10; P.st.centre = true;
    P.ptr('pointerdown', 0, 0, { pointerId: 1, pointerType: 'touch' });
    P.ptr('pointerdown', 3, 3, { pointerId: 2, pointerType: 'touch' });
    const z0 = P.st.zoom;
    P.cv.dispatchEvent(new P.env.Event('pointermove', { pointerId: 2, clientX: P.pt(3, 3).clientX + 100, clientY: P.pt(3, 3).clientY, pointerType: 'touch' }));
    P.cv.dispatchEvent(new P.env.Event('pointermove', { pointerId: 2, clientX: P.pt(3, 3).clientX + 100, clientY: P.pt(3, 3).clientY, pointerType: 'touch' }));
    check(P.st.zoom !== z0, 'pinch: moving two fingers apart changes the zoom (' + z0 + ' -> ' + P.st.zoom + ')');
    P.ptr('pointerup', 3, 3, { pointerId: 2, pointerType: 'touch' }); P.ptr('pointerup', 0, 0, { pointerId: 1, pointerType: 'touch' });
    eq(P.applies().length, 0, 'pinch: a gesture writes nothing');
    // middle button pans
    const M = setup(TEXT); M.open(); M.setStage(400, 400);
    M.st.g = M.S.make(32, 32, 255); M.st.zoom = 32; M.st.centre = false; M.st.ox = 0; M.st.oy = 0; M.st.sw = 400; M.st.sh = 400;
    M.cv.dispatchEvent(new M.env.Event('pointerdown', { pointerId: 1, button: 1, clientX: 100, clientY: 100, pointerType: 'mouse' }));
    M.cv.dispatchEvent(new M.env.Event('pointermove', { pointerId: 1, clientX: 60, clientY: 70, pointerType: 'mouse' }));
    eq([M.st.ox, M.st.oy], [-40, -30], 'pan: a middle-button drag moves the view');
    M.cv.dispatchEvent(new M.env.Event('pointerup', { pointerId: 1, button: 1, clientX: 60, clientY: 70, pointerType: 'mouse' }));
    eq(M.applies().length, 0, 'pan: writes nothing');
  }

  // ---- foreign edits, re-sync, close reasons ---------------------------------------------------------------------------------
  {
    const T = setup(TEXT); T.open(); T.env.runTimers(1);
    const open0 = T.st.block.open;
    T.X.typeAt(0, 0, '// a comment\n');                       // typing before the block shifts it
    check(T.ui.isOpen() && T.st.block.open === open0 + 13, 'edit: typing before the block shifts it and the panel stays open');
    eq(T.st.els.title.textContent.indexOf('line 5') > 0, true, 'edit: the title line follows (line 5)');
    check(T.st.info.stale === true, 'edit: a foreign edit marks info stale');
    T.env.runTimers(300);
    check(T.st.info.stale === false, 'edit: describe re-runs 300 ms after the last foreign edit');
    // typing inside the body replaces the grid
    const at = T.ta.value.indexOf('....') ;
    T.X.typeAt(at, 1, '7');
    eq(T.st.g.px[0], 7, 'edit: a foreign edit inside the body replaces the grid');
    // the toolbar undo (not the panel's) is a foreign edit
    T.X.ext.undo();
    eq(T.st.g.px[0], 255, 'edit: the toolbar undo re-syncs the grid');
    // delete the call: the panel closes with gone
    const s = T.ta.value.indexOf('sprite(r"""');
    T.X.typeAt(s, 6, 'sprint');
    check(!T.ui.isOpen(), 'edit: breaking the call closes the panel');
    check(T.calls.logs.some((m) => m === 'sprite editor closed: the game text was replaced'), 'edit: the close is reported');
    // buffer switch
    const B = setup(TEXT); B.open();
    B.X.setBuffer('fn x() {}\n');
    check(!B.ui.isOpen(), 'buffer: a buffer event closes the panel');
    check(B.calls.logs.length === 1, 'buffer: the close is reported once');
    // the panel's undo is disabled when the top step is somebody else's
    const U = setup(TEXT); U.open();
    U.stroke([[0, 0], [1, 0]]);
    check(!U.st.els.undoBtn.disabled, 'undo gate: enabled after our stroke');
    U.X.typeAt(0, 0, 'x');                                      // a code edit on top of it
    U.env.runTimers(250);
    check(U.st.els.undoBtn.disabled, 'undo gate: disabled when the top step is a code edit');
    // own edit bookkeeping on a non-canonical body (re-layout changes the body length)
    const rows = '\n    AB\n  .1  \n';
    const NC = 'const S_A: i64 = 0;\n@on_reload\nfn load_sprites() {\n    sprite(r"""' + rows + '""", S_A);\n}\n@entry\nfn boot() -> i64 {\n    load_sprites();\n    return 1;\n}\n';
    const N = setup(NC); N.open(); N.env.runTimers(1);
    const lit0 = N.st.info.lit, len0 = N.st.block.body[1] - N.st.block.body[0];
    N.stroke([[0, 1]]);
    check(/reformatted sprite 0 to one row per line/.test(N.status()), 'relayout: status ' + JSON.stringify(N.status()));
    const len1 = N.st.block.body[1] - N.st.block.body[0];
    check(len1 !== len0, 'relayout: the body length changed');
    eq(N.st.info.lit, lit0 + (len1 - len0), 'relayout: info.lit follows the exact body-length delta');
    N.X.ext.flush();
    const idx = N.EP.Sym.indexFor(N.ta.value), fresh = N.S.describe(N.ta.value, N.S.scanAll(N.ta.value, idx.toks)[0], idx, N.S.scanAll(N.ta.value, idx.toks));
    eq(N.st.info.lit, fresh.lit, 'relayout: the cached count equals a fresh litBytes');
    eq(N.st.info.fnRange[1], fresh.fnRange[1], 'relayout: the fn range end follows too');
    check(N.ui.isOpen(), 'relayout: the panel stays open (the own edit is not foreign)');
  }

  // ---- focus guard ----------------------------------------------------------------------------------------------------------------
  {
    const T = setup(TEXT, { focusOnApply: true }); T.open();
    T.stroke([[0, 0], [1, 0]]);
    check(T.env.document.activeElement === T.cv, 'focus: the canvas takes focus back after a commit moved it to the textarea');
    // a click on a panel button must not move focus (pointerdown default prevented); inputs and selects are exempt
    const btn = T.st.els.undoBtn;
    const d1 = new T.env.Event('pointerdown'); btn.dispatchEvent(d1);
    check(d1.defaultPrevented, 'focus: pointerdown on a panel button is default-prevented');
    const d2 = new T.env.Event('pointerdown'); T.st.els.wIn.dispatchEvent(d2);
    check(!d2.defaultPrevented, 'focus: pointerdown on an input is not');
    const sw = T.st.swatches[3].lastChild; const d3 = new T.env.Event('pointerdown'); sw.dispatchEvent(d3);
    check(d3.defaultPrevented, 'focus: pointerdown on a swatch child is prevented too');
    // focus lost to nothing: the canvas gets it back on the next frame
    T.cv.blur();
    T.env.flushRaf();
    check(T.env.document.activeElement === T.cv, 'focus: focusout with no related target refocuses the canvas');
    // close returns focus
    T.ui.close('user');
    check(T.env.document.activeElement === T.ta, 'close: focus returns to the textarea for the chip / key opener');
    check(T.X.log.reveals.length > 0 && T.ta.selectionStart === TEXT.indexOf('r"""'), 'close: the caret is at the block opener and revealed');
    const C = setup(TEXT, { coarse: true }); C.open(); C.ui.close('user');
    check(C.env.document.activeElement === C.btn, 'close: on a coarse pointer focus goes to the toolbar button, not the textarea');
    const Bn = setup(TEXT); Bn.ta.setSelectionRange(TEXT.indexOf('r"""') + 4);
    Bn.st = null; Bn.ui.open({ ext: Bn.X.ext, opts: Bn.opts, block: Bn.block(TEXT.indexOf('r"""') + 4), how: 'button', opener: Bn.btn });
    Bn.ui.close('user');
    check(Bn.env.document.activeElement === Bn.btn, 'close: the button opener gets focus back');
  }

  // ---- the New form ---------------------------------------------------------------------------------------------------------------
  {
    // (a) no block open, the caret outside a block, the cart has blocks: default "with the other sprites"
    const TXT = cart(ROWS) ;
    const T = setup(TXT);
    const off = TXT.indexOf('fn boot');
    T.open(off - 0);                                           // block is null here (caret not on a block)
    // open(undefined) is the block; open(off) finds null because the caret is outside it
    check(T.st.block === null && T.st.formOpen, 'new: opening with no block shows the form');
    const F = T.form();
    check(!F.el.hidden && T.st.root.classList.contains('ide-spr-formmode'), 'new: the form is visible and the panel is in form mode');
    check(F.w.value === '8' && F.h.value === '8' && F.id.value === '1', 'new: defaults 8x8 and the lowest free id 1');
    eq(F.where.children.length >= 1, true, 'new: at least one placement option');
    const want = T.S.insertPlan(TXT, off, T.X.hl, T.EP.Sym.indexFor(TXT), T.S.scanAll(TXT, T.EP.Sym.indexFor(TXT).toks), null, 8, 8, 1, 255, {});
    eq(want.options[want.pick].where, 'with', 'new: the engine default with no open block is "with"');
    check(F.create.disabled === false, 'new: Create is enabled');
    check(F.where.children[0].children[0].checked, 'new: the default option is selected');
    eq(F.where.children.map((c) => c.textContent), ['with the other sprites - after line 9 in fn load_sprites', 'at the caret - after line 12 in fn boot'], 'new: option labels');
    check(F.create.type === 'submit', 'new: Create is the submit button');
    const others = T.st.root.all((n) => n.tagName === 'BUTTON' && T.st.form.el.contains(n) && n !== F.create);
    check(others.length >= 5 && others.every((b) => b.type === 'button'), 'new: every other button in the form is type=button (' + others.length + ')');
    check(F.el.hasAttribute('novalidate'), 'new: the form has novalidate');
    check([F.w, F.h, F.id].every((i) => !i.hasAttribute('min') && !i.hasAttribute('max') && !i.hasAttribute('required')), 'new: W, H and Id carry no min, max or required');
    eq([F.where.getAttribute('role'), F.where.getAttribute('aria-label')], ['radiogroup', 'Where to insert'], 'new: the radio group');
    eq(F.where.all((n) => n.tagName === 'INPUT').every((n) => n.type === 'radio'), true, 'new: placement options are radios');
    // submit once: one apply
    F.el.dispatchEvent(new T.env.Event('submit'));
    eq(T.applies().length, 1, 'new: one submit makes one ext.apply');
    const a = T.applies()[0], o = want.options[want.pick];
    eq([a.start, a.end, a.text, a.selStart, a.selEnd, a.kind], [o.at, o.at, o.text, o.end, o.end, 'sprite-new'], 'new: apply(at, at, text, end, end, "sprite-new") equals the insertPlan option');
    check(T.ui.isOpen() && !T.form().el.hidden === false && T.st.formOpen === false, 'new: the form closes and the panel is open on the new sprite');
    check(T.st.block && T.st.g.w === 8 && T.st.g.h === 8, 'new: the panel opened the new 8x8 block');
    check(T.st.els.undoBtn.disabled && T.st.els.redoBtn.disabled, 'new: the panel Undo is disabled right after New');
    eq(T.status().split('  |  ')[0], 'sprite 1 added at line 10; Undo in the code removes it', 'new: the status text of 2.5 (line 10)');
    check(T.env.document.activeElement === T.cv, 'new: focus is on the canvas');
    eq(T.st.info.fn, 'load_sprites', 'new: info.fn from the form');
    eq(T.st.info.lit, T.S.litBytes(T.ta.value, T.EP.Sym.indexFor(T.ta.value).byName.get('load_sprites').body, T.EP.Sym.indexFor(T.ta.value).toks), 'new: info.lit equals a fresh litBytes (no second index needed)');
    // one more submit while no form: nothing
    eq(T.X.log.applies.length, 1, 'new: still one apply');
    // the code undo removes the sprite and the panel closes with gone
    T.X.ext.undo();
    check(!T.ui.isOpen(), 'new: the code Undo removes the sprite and closes the panel');
    eq(T.ta.value, TXT, 'new: the text is back to the original');

    // (b) New pressed on an open anchor block: default "after"
    const B = setup(TEXT); B.open();
    B.click(B.st.els.newBtn);
    check(B.st.formOpen && B.form().w.value === '4' && B.form().h.value === '4', 'new: from an open sprite the form starts as "same as this sprite"');
    eq(B.form().where_, 'after', 'new: default is "after this sprite"');
    eq(B.form().where.children.length, 2, 'new: two options listed');
    B.form().el.dispatchEvent(new B.env.Event('submit'));
    eq(B.applies().length, 1, 'new(b): one apply');
    const idxB = B.EP.Sym.indexFor(TEXT), plB = B.S.insertPlan(TEXT, TEXT.indexOf('r"""'), B.X.hl, idxB, B.S.scanAll(TEXT, idxB.toks), B.S.scanAll(TEXT, idxB.toks)[0], 4, 4, 1, 255, {});
    eq(B.applies()[0].text, plB.options[0].text, 'new(b): the text of the "after" option');
    eq(plB.options[0].where, 'after', 'new(b): the plan picks after');

    // (c) cart with no blocks, a safe caret line: "caret"
    const NB = 'fn ls() {\n    trace("x");\n}\n@entry\nfn boot() -> i64 {\n    ls();\n    return 1;\n}\n';
    const C = setup(NB);
    C.open(NB.indexOf('trace'), 'button');
    check(C.st.formOpen, 'new(c): opened on the form');
    eq(C.form().where_, 'caret', 'new(c): default "at the caret" when the cart has no blocks');
    C.form().el.dispatchEvent(new C.env.Event('submit'));
    eq(C.applies().length, 1, 'new(c): one apply');
    check(/^\s*sprite\(r"""\n/.test(C.applies()[0].text) && C.applies()[0].text.endsWith('""", 0);\n'), 'new(c): the inserted block');
    check(C.st.block && !C.st.formOpen, 'new(c): panel switched to the new block');

    // (d) no placement: Create disabled with the message
    const NB2 = 'const K: i64 = 1;\n' + NB;
    const D = setup(NB2);
    D.open(0);
    check(D.form().create.disabled, 'new(d): no option -> Create disabled');
    check(D.st.form.notes.textContent.indexOf('Put the caret on a line inside a function') === 0, 'new(d): the 2.5 message');
    D.form().el.dispatchEvent(new D.env.Event('submit'));
    eq(D.applies().length, 0, 'new(d): a submit while Create is disabled creates nothing');
    D.key('Enter', {}, D.form().w);
    eq(D.applies().length, 0, 'new(d): Enter in a field creates nothing while Create is disabled');

    // (e) field rules
    const E = setup(TEXT); E.open(TEXT.indexOf('fn boot'));
    const f = E.form();
    f.w.value = '0'; f.w.dispatchEvent(new E.env.Event('input'));
    check(f.create.disabled && /W and H must be whole numbers from 1 to 32/.test(f.notes.textContent), 'form: W of 0 disables Create with the note');
    f.w.value = '33'; f.w.dispatchEvent(new E.env.Event('input'));
    check(f.create.disabled, 'form: W of 33 disables Create');
    f.w.value = '2.5'; f.w.dispatchEvent(new E.env.Event('input'));
    check(f.create.disabled, 'form: a fractional W disables Create');
    f.w.value = '5'; f.w.dispatchEvent(new E.env.Event('input'));
    check(!f.create.disabled, 'form: a valid W enables Create');
    f.id.value = ''; f.id.dispatchEvent(new E.env.Event('input'));
    check(f.create.disabled && /pick a sprite id from 0 to 63/.test(f.notes.textContent), 'form: an empty id disables Create');
    f.id.value = '64'; f.id.dispatchEvent(new E.env.Event('input'));
    check(f.create.disabled, 'form: id 64 disables Create');
    f.id.value = '0'; f.id.dispatchEvent(new E.env.Event('input'));
    check(!f.create.disabled && /id 0 is already defined at line 4 \(S_A\); the later sprite\(\) call wins/.test(f.notes.textContent), 'form: a taken id only adds a note: ' + f.notes.textContent);
    // presets
    const p16 = E.st.root.all((n) => n.tagName === 'BUTTON' && n.textContent === '16x16')[0];
    E.click(p16);
    eq([f.w.value, f.h.value], ['16', '16'], 'form: the 16x16 preset');
    eq(E.applies().length, 0, 'form: presets create nothing');
    E.click(f.cancel);
    // form opened straight on the form: Cancel closes the panel
    check(!E.ui.isOpen(), 'form: Cancel closes the panel when it opened straight on the form');
    // Esc inside the form acts as Cancel and is consumed
    const E2 = setup(TEXT); E2.open(TEXT.indexOf('fn boot'));
    const esc = E2.key('Escape', {}, E2.form().w);
    check(esc.defaultPrevented && esc._stop && !E2.ui.isOpen(), 'form: Esc in a field cancels (the panel opened on the form, so it closes) and is consumed');
    // Esc order with a block open behind the form: anchor, then form, then panel
    const E3 = setup(TEXT); E3.open();
    E3.key('l'); E3.key('Enter');                              // an anchor
    check(!!E3.st.op, 'esc order: anchor set');
    E3.click(E3.st.els.newBtn);                               // showForm cancels the op itself
    check(E3.st.formOpen && !E3.st.op, 'esc order: opening New drops the anchor');
    E3.key('Escape', {}, E3.st.els.title);
    check(!E3.st.formOpen && E3.ui.isOpen(), 'esc order: Esc outside a field cancels the form and the panel (with a sprite behind) stays');
    check(E3.env.document.activeElement === E3.cv, 'esc order: focus returns to the canvas');
    E3.key('l'); E3.key('Enter');
    E3.key('Escape');
    check(E3.ui.isOpen() && !E3.st.op, 'esc order: the anchor first');
    E3.key('Escape');
    check(!E3.ui.isOpen(), 'esc order: then the panel closes');
    // an edit while the form is open re-indexes the form
    const E4 = setup(TEXT); E4.open(TEXT.indexOf('fn boot'));
    E4.X.typeAt(0, 0, '// hi\n');
    check(E4.form().text === E4.ta.value, 'form: a foreign edit refreshes the form index');
    // stale text at Create
    const E5 = setup(TEXT); E5.open(TEXT.indexOf('fn boot'));
    E5.form().text = 'stale';
    E5.form().el.dispatchEvent(new E5.env.Event('submit'));
    eq(E5.applies().length, 0, 'form: Create on a stale form writes nothing and refreshes');
    // 64 ids used
    let many = 'fn load_sprites() {\n';
    for (let i = 0; i < 64; i++) many += '    sprite(r"""\n        ..\n    """, ' + i + ');\n';
    many += '}\n@on_reload\nfn rl() { load_sprites(); }\n@entry\nfn boot() -> i64 { return 1; }\n';
    const M = setup(many); M.open(many.indexOf('fn boot') + 2);
    eq(M.form().id.value, '', 'form: all ids used -> the id field starts empty');
    check(/^all 64 sprite ids are used/.test(M.form().notes.textContent) && M.form().create.disabled, 'form: the all-ids note and Create disabled');
  }

  // ---- bad body and the Pad rows repair -------------------------------------------------------------------------------------------
  {
    const rows = ['....', '.1.', '....', '....'];
    const T = setup(cart(rows)); T.open();
    check(T.st.bad && T.st.g === null, 'bad: the canvas does not open on a bad body');
    check(/row 2 has 3 px, expected 4/.test(T.status()), 'bad: the device message in the status');
    const pb = T.st.els.padBtn;
    check(!pb.hidden && pb.textContent === 'Pad rows to 4 px', 'bad: Pad rows offered: ' + pb.textContent);
    T.click(pb);
    eq(T.applies().length, 1, 'pad: one write');
    eq(T.applies()[0].text, body(['....', '.1..', '....', '....']), 'pad: the padded canonical body');
    check(!T.st.bad && T.st.g.w === 4, 'pad: the panel then opens the grid');
    const W = setup(cart(['.'.repeat(40), '.'.repeat(5)])); W.open();
    check(W.st.els.padBtn.textContent === 'Pad rows to 32 px (crop to 32)', 'bad: crop label: ' + W.st.els.padBtn.textContent);
    const X2 = setup(cart(['..z.'])); X2.open();
    check(X2.st.bad && X2.st.els.padBtn.hidden, 'bad: no repair for a bad char');
    check(/bad char 'z'/.test(X2.status()), 'bad: the bad char message');
  }

  // ---- review fixes: regressions (S0 review problems 1 to 11) ---------------------------------------------------------------------
  {
    const sp = (rows, id) => 'sprite(r"""' + body(rows) + '""", ' + id + ');\n';
    const PAD = '// pad one\n// pad two\n// pad three\n';
    const TXT = 'const S_A: i64 = 0;\n' + PAD + '@on_reload\nfn load_sprites() {\n    ' + sp(ROWS, 'S_A') + '}\n@entry\nfn boot() -> i64 {\n    load_sprites();\n    trace(1);\n    return 1;\n}\n';
    try {
      // problem 1: a foreign edit while the New form is open with no block behind it must plan on fresh line starts
      const T = setup(TXT);
      const caret = TXT.indexOf('trace(1)');
      T.open(caret);
      check(T.st.formOpen && T.st.block === null, 'r1: the form is open with no block');
      const ds = TXT.indexOf(PAD);
      T.ext.apply(ds, ds + PAD.length, '', caret - PAD.length, caret - PAD.length, 'type');   // lines deleted above the caret
      const v = T.ta.value, F = T.form();
      const hl2 = new T.EP.Lex.Highlighter(); hl2.update(v);
      const idx2 = T.EP.Sym.indexFor(v), fresh = T.S.insertPlan(v, T.ta.selectionStart, hl2, idx2, T.S.scanAll(v, idx2.toks), null, 8, 8, Number(F.id.value), 255, {});
      check(!!F.plan && !fresh.error, 'r1: a plan exists after the foreign edit');
      eq(F.plan.options.map((o) => [o.where, o.at, o.text]), fresh.options.map((o) => [o.where, o.at, o.text]), 'r1: the form plan equals a plan on a fresh highlighter');
      check(F.plan.options.every((o) => o.at === 0 || v.charAt(o.at - 1) === '\n'), 'r1: every placement starts at a line start');
      F.el.dispatchEvent(new T.env.Event('submit'));
      check(T.S.parse(T.ta.value.slice(T.st.block.body[0], T.st.block.body[1])).ok && /\n\s*sprite\(r"""/.test(T.ta.value), 'r1: Create then writes a whole sprite block');
      check(T.ta.value.indexOf('trace(1);\n') > 0 && /\n    trace\(1\);/.test(T.ta.value), 'r1: the caret line is not split');

    } catch (e) { check(false, 'r1 threw ' + (e && e.message)); }
    try {
      // problem 2: the placement default and the size start fresh in each form session
      const T2 = setup(TXT), off2 = TXT.indexOf('trace(1)');
      T2.open(off2);
      const F2 = T2.form();
      eq(F2.where_, 'with', 'r2: the first form starts on the default placement');
      const radios = () => F2.where.all((n) => n.tagName === 'INPUT');
      radios()[1].checked = true; radios()[1].dispatchEvent(new T2.env.Event('change'));
      eq(F2.where_, 'caret', 'r2: choosing the caret option sets it');
      F2.w.value = '99';
      T2.click(F2.cancel);
      check(!T2.ui.isOpen(), 'r2: Cancel on a form with no block closes the panel');
      T2.open(off2);
      eq([T2.form().where_, radios()[0].checked, radios()[1].checked, T2.form().w.value, T2.form().h.value], ['with', true, false, '8', '8'], 'r2: the next form starts on the default placement and 8x8');
      const B2 = setup(cart(ROWS)); B2.open();
      B2.click(B2.st.els.newBtn);
      check(B2.st.els.newBtn.disabled, 'r12: New is disabled while the form is open');
      const rb = B2.form().where.all((n) => n.tagName === 'INPUT'); rb[rb.length - 1].checked = true; rb[rb.length - 1].dispatchEvent(new B2.env.Event('change'));
      B2.click(B2.form().cancel);
      check(B2.ui.isOpen() && !B2.st.els.newBtn.disabled, 'r12: Cancel with a block returns to it and enables New');
      B2.click(B2.st.els.newBtn);
      eq(B2.form().where_, 'after', 'r2: from a block the default is "after" again');

    } catch (e) { check(false, 'r2 threw ' + (e && e.message)); }
    try {
      // problem 3: a click on blank panel space puts focus on the root; the keys must still work
      const T3 = setup(TEXT); T3.open();
      T3.cv.blur(); T3.st.root.focus();                 // what the browser does for a click on a blank area
      check(T3.env.document.activeElement === T3.cv, 'r3: focus on the panel root is handed to the canvas');
      T3.key('ArrowRight');
      eq([T3.st.cur.on, T3.st.cur.x], [true, 1], 'r3: an arrow key then moves the keyboard cursor');

    } catch (e) { check(false, 'r3 threw ' + (e && e.message)); }
    try {
      // problem 4: Space and Enter never write in the middle of a pointer drag
      const T4 = setup(TEXT); T4.open();
      T4.ptr('pointerdown', 0, 0); T4.ptr('pointermove', 1, 0);
      T4.key(' ');
      eq(T4.applies().length, 0, 'r4: Space during a pen drag writes nothing');
      T4.ptr('pointermove', 3, 0); T4.ptr('pointerup', 3, 0);
      eq([T4.applies().length, T4.ta.value.indexOf('aaaa') > 0], [1, true], 'r4: the whole drag is one write at pointer up');
      const L4 = setup(TEXT); L4.open(); L4.key('l');
      L4.ptr('pointerdown', 0, 0); L4.ptr('pointermove', 3, 0);
      L4.key('Enter');
      check(L4.st.op && !L4.st.op.kbd && L4.applies().length === 0, 'r4: Enter during a line drag starts no keyboard anchor');
      L4.ptr('pointerup', 3, 0);
      eq(L4.applies().length, 1, 'r4: the line drag commits once at pointer up');

    } catch (e) { check(false, 'r4 threw ' + (e && e.message)); }
    try {
      // problem 5: the info bookkeeping
      const T5t = 'const S_A: i64 = 0;\n@on_reload\nfn load_sprites() {\n    trace(2);\n    ' + sp(ROWS, 3) + '}\n@entry\nfn boot() -> i64 {\n    load_sprites();\n    return 1;\n}\n';
      const T5 = setup(T5t); T5.open(T5t.indexOf('trace(2)'));
      const F5 = T5.form(); F5.id.value = '3'; F5.id.dispatchEvent(new T5.env.Event('input'));
      const r5 = F5.where.all((n) => n.tagName === 'INPUT'), caretOpt = F5.plan.options.findIndex((o) => o.where === 'caret');
      r5[caretOpt].checked = true; r5[caretOpt].dispatchEvent(new T5.env.Event('change'));
      F5.el.dispatchEvent(new T5.env.Event('submit'));
      const lines5 = T5.ta.value.split('\n'), calls5 = [];
      lines5.forEach((l, i) => { if (l.indexOf('sprite(r"""') >= 0) calls5.push(i + 1); });
      check(T5.ui.isOpen() && !T5.st.formOpen && calls5.length === 2 && T5.st.info.dupLine === calls5[1] && T5.st.line === calls5[0], 'r5: Create with a taken id points at the other sprite below the insertion (' + T5.st.info.dupLine + ' vs ' + calls5 + ')');
      const T5b = 'const S_A: i64 = 0;\n@on_reload\nfn load_sprites() {\n    ' + sp(['....', '.1.', '....', '....'], 0) + '    ' + sp(ROWS, 0) + '}\n@entry\nfn boot() -> i64 {\n    load_sprites();\n    return 1;\n}\n';
      const B5 = setup(T5b); B5.open(T5b.indexOf('r"""') + 4); B5.env.runTimers(1);
      check(B5.st.bad && B5.st.info && B5.st.info.dupLine > 0, 'r5: a bad body opens in repair mode with the duplicate known');
      B5.click(B5.st.els.padBtn);
      const second = B5.ta.value.split('\n').map((l, i) => (l.indexOf('sprite(r"""') >= 0 ? i + 1 : 0)).filter(Boolean)[1];
      check(!B5.st.bad && B5.st.els.title.textContent.indexOf('also defined at line ' + second) > 0 && B5.st.els.title.textContent.indexOf('NaN') < 0, 'r5: the duplicate note survives Pad rows: ' + B5.st.els.title.textContent);

    } catch (e) { check(false, 'r5 threw ' + (e && e.message)); }
    try {
      // problem 6: an id outside 0..63 shows the device text
      const T6t = 'const S_A: i64 = 0;\n@on_reload\nfn load_sprites() {\n    ' + sp(ROWS, 64) + '}\n@entry\nfn boot() -> i64 {\n    load_sprites();\n    return 1;\n}\n';
      const T6 = setup(T6t); T6.open(T6t.indexOf('r"""') + 4); T6.env.runTimers(1);
      check(T6.st.els.title.textContent.indexOf('sprite: id 64 out of range 0..63') === 0 && T6.status().indexOf('sprite: id 64 out of range 0..63') === 0, 'r6: the device text for id 64 in the title and the status: ' + T6.st.els.title.textContent + ' / ' + T6.status());

    } catch (e) { check(false, 'r6 threw ' + (e && e.message)); }
    try {
      // problem 7: the cursor readout ends on the real position
      const T7 = setup(TEXT); T7.open(); T7.env.runTimers(300);
      T7.key('ArrowRight'); T7.key('ArrowRight'); T7.key('ArrowRight');
      eq(T7.st.cur.x, 3, 'r7: three quick arrows move the cursor to x 3');
      check(T7.status().indexOf('x 1 y 0') === 0, 'r7: the first update is immediate: ' + T7.status());
      T7.env.runTimers(260);
      check(T7.status().indexOf('x 3 y 0') === 0, 'r7: the readout catches up at the end of the window: ' + T7.status());
      T7.key('ArrowRight'); T7.key('ArrowRight');
      T7.ui.close('user'); T7.env.runTimers(2000);
      check(T7.env.timers.length === 0, 'r7: close clears the readout timer');

    } catch (e) { check(false, 'r7 threw ' + (e && e.message)); }
    try {
      // problem 8: the zoom is fit when the stage first gets a size (it has none while the form or repair view shows)
      const T8 = setup(TXT, { stage: [0, 0] }); T8.open(TXT.indexOf('trace(1)'));
      T8.env.stageSize = [0, 0]; T8.env.global.fireWindow('resize');
      T8.form().el.dispatchEvent(new T8.env.Event('submit'));
      check(T8.st.g && T8.st.g.w === 8 && T8.st.needFit, 'r8: Create made an 8x8 sprite while the stage was unmeasured');
      T8.env.stageSize = [343, 200]; T8.env.global.fireWindow('resize');
      eq([T8.st.sw, T8.st.sh, T8.st.zoom, T8.st.oy], [343, 200, 25, 0], 'r8: the first real measure fits the zoom (25) and keeps the sprite on the canvas');
      const T8b = setup(TXT, { stage: [0, 0] }); T8b.open(TXT.indexOf('trace(1)'));
      T8b.env.stageSize = [343, 200];                    // the form hides and the stage gets its size at Create
      T8b.form().el.dispatchEvent(new T8b.env.Event('submit'));
      eq([T8b.st.zoom, T8b.st.oy], [25, 0], 'r8: Create fits against the stage it can measure');

    } catch (e) { check(false, 'r8 threw ' + (e && e.message)); }
    try {
      // problem 9: a hover inside one cell schedules no redraw; the previews repaint only with the grid
      const T9 = setup(TEXT); T9.open();
      T9.ptr('pointermove', 1, 1); T9.env.flushRaf();
      const pvBefore = T9.st.els.pv1._ctx.log.fillRect, mainBefore = T9.cv._ctx.log.fillRect;
      const inCell = { clientX: T9.pt(1, 1).clientX + 3, clientY: T9.pt(1, 1).clientY - 2 };
      T9.cv.dispatchEvent(new T9.env.Event('pointermove', Object.assign({ pointerId: 1, pointerType: 'mouse' }, inCell)));
      eq(T9.env.rafs.length, 0, 'r9: a move inside the same cell schedules no redraw');
      T9.ptr('pointermove', 2, 2); T9.env.flushRaf();
      check(T9.cv._ctx.log.fillRect > mainBefore, 'r9: a new hover cell redraws the canvas');
      eq(T9.st.els.pv1._ctx.log.fillRect, pvBefore, 'r9: a hover change does not repaint the previews');
      T9.stroke([[0, 0], [1, 0]]); T9.env.flushRaf();
      check(T9.st.els.pv1._ctx.log.fillRect > pvBefore, 'r9: a changed grid repaints the previews');

    } catch (e) { check(false, 'r9 threw ' + (e && e.message)); }
    try {
      // problem 10: the focus and pressed rules of the css
      const cssN = CSS_SRC.replace(/\n/g, ' ');
      check(/\.ide-spr-btn\[aria-pressed=true\]:focus-visible\s*\{[^}]*inset 0 -4px 0[^}]*0 0 0 4px/.test(cssN), 'r10: a focused pressed tool keeps its inset border and bar');
      check(/\.ide-spr-pal \.sw-btn\[aria-pressed=true\]:focus-visible\s*\{[^}]*outline[^}]*var\(--ed-text\)/.test(cssN), 'r10: the selected swatch has its own focus ring');
      check(/\.ide-spr \.ide-spr-cv:focus-visible\s*\{[^}]*outline-offset: -\d+px/.test(cssN), 'r10: the canvas focus ring is drawn inside the canvas');

    } catch (e) { check(false, 'r10 threw ' + (e && e.message)); }
    try {
      // nits: no soft keyboard from the form on a phone; typed sizes survive other refreshes
      const T13 = setup(TXT, { coarse: true }); T13.open(TXT.indexOf('trace(1)'));
      check(T13.env.document.activeElement !== T13.form().w && T13.env.document.activeElement.tagName !== 'INPUT', 'r13: on a coarse pointer the New form does not focus an input');
      const T14 = setup(TEXT); T14.open(); T14.st.els.wIn.value = '12';
      T14.click(T14.st.swatches[3]); T14.key('l', {}, T14.cv);
      eq(T14.st.els.wIn.value, '12', 'r14: a half-typed width survives colour and tool changes');
    } catch (e) { check(false, 'r13 threw ' + (e && e.message)); }
  }

  // ---- the hook part opens the panel (end to end through EP.IDE) -----------------------------------------------------------------
  {
    const T = setup(TEXT);
    T.EP.IDE.attach({ ext: T.ext }, T.opts);
    T.ta.setSelectionRange(TEXT.indexOf('r"""') + 4);
    const kd = new T.env.Event('keydown', { key: 'p', code: 'KeyP', altKey: true, ctrlKey: false, metaKey: false });
    const consumed = T.X.emit('keydown', kd);
    check(consumed === true, 'hook: Alt+P is consumed');
    await sleep(5);
    check(T.calls.loads === 1 && T.ui.isOpen(), 'hook: Alt+P loads the UI and opens the panel');
    T.st = T.ui._state();
    check(T.st.root.parentNode === T.X.wrap && T.st.block && T.st.block.open === TEXT.indexOf('r"""'), 'hook: the panel opened on the caret block');
    T.ui.close('user');
    T.EP.Sprite.openAt(TEXT.indexOf('r"""') + 4);                // a picture of the wall was pressed
    await sleep(5);
    check(T.ui.isOpen() && T.st.opener === T.btn && T.st.block, 'hook: a sprite of the wall opens with the tab as the opener');
    T.ui.close('user');
    // Alt+P where there is no sprite shows the wall of all sprites
    let wall = 0;
    T.opts.showSprites = () => { wall++; };
    T.ta.setSelectionRange(0);
    T.X.emit('keydown', new T.env.Event('keydown', { key: 'p', code: 'KeyP', altKey: true, ctrlKey: false, metaKey: false }));
    await sleep(5);
    check(wall === 1 && !T.ui.isOpen(), 'hook: no block at the caret shows the sprites of the game');
  }

  console.log('checks: ' + checks + ', failures: ' + failures);
  console.log('ide_sprite_ui_test: ' + (failures ? 'FAIL' : 'PASS'));
  process.exit(failures ? 1 : 0);
}
main().catch((e) => { console.log('FAIL exception: ' + (e && e.stack || e)); process.exit(1); });
