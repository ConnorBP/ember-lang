#!/usr/bin/env node
// skill_samples_test.cjs [REPO] [EMBER_CLI]: are the three skills that agents are given (ai-skills/*/SKILL.md) true? Every code sample is compiled (and
// run where it can run), every table of functions, buttons, limits and compiler messages is compared with the engine.
//   ember-console, ember-game-maker   by the console module of this repository (web/console/ember_console.js) and the kit itself
//   ember-language                    by the language runner (EMBER_CLI, the ember_cli of a build); without one those checks are left out, and it says so
// A sample, a table row or a statement without a check here is a failure too: what is added to a skill must be added here. ASCII only.
'use strict';
const fs = require('fs');
const path = require('path');
const { spawn, spawnSync } = require('child_process');
const { pathToFileURL } = require('url');
const { REPO, KIT, SITE_DIR, check, finish, fresh, write, serve, run } = require('./agent_kit_lib.cjs');

const CLI = process.argv[3] || process.env.EMBER_CLI || '';
const SKILLS = process.env.SKILLS_DIR || path.join(REPO, 'ai-skills');   // (another folder for the control at the end)
const skill = (n) => fs.readFileSync(path.join(SKILLS, n, 'SKILL.md'), 'utf8');
const repo = (...p) => fs.readFileSync(path.join(REPO, ...p), 'utf8');
const list = (a, n = 6) => (a.length ? ': ' + a.slice(0, n).join(' | ') + (a.length > n ? ' ... (' + a.length + ')' : '') : '');
/** The fenced blocks of a skill: { lang, text, name: "heading #n" }. */
function blocks(md) {
  const out = [];
  let head = '', n = 0, cur = null;
  for (const line of md.split('\n')) {
    const fence = /^\s*```(\w*)/.exec(line);
    if (cur) { if (/^\s*```\s*$/.test(line)) { out.push(cur); cur = null; } else cur.text += line + '\n'; continue; }
    if (fence) { cur = { lang: fence[1], text: '', name: head + ' #' + (++n) }; continue; }
    const h = /^#{1,4} (.*)/.exec(line);
    if (h) { head = h[1].trim(); n = 0; }
  }
  return out;
}

(async () => {
  const K = await import(pathToFileURL(KIT).href);
  const site = await serve(SITE_DIR);
  const cache = fresh('cache');
  process.env.EMBER_KIT_CACHE = cache;
  const env = K.makeEnv({ siteUrl: site.url });
  let nth = 0;
  /** Boots a game text; { errors: [msg], g }. */
  const boot = async (text) => {
    const f = path.join(fresh('s' + (++nth)), 'main.ember');
    write(f, text);
    const g = await K.Game.boot(env, K.loadProject(f), { seed: 42 });
    return { g, errors: g.compile.errors.map((e) => e.line + ': ' + e.msg) };
  };
  const ENTRY = '@entry fn boot_() -> i64 { return 1; }\n';
  const inTick = (s) => ENTRY + '@on_tick fn tick_() {\n' + s + '\n}\n';

  // ============================ ember-console ============================
  console.log('-- ember-console');
  const con = skill('ember-console');
  // what the engine registers: reg<&n_x>(m, "x", RESULT, {ARGS})
  const truth = {};
  for (const m of repo('console', 'core', 'console_device.cpp').matchAll(/reg<&\w+>\(m, "(\w+)", (\w+), \{([^}]*)\}\)/g)) truth[m[1]] = { ret: m[2], args: m[3].split(',').map((s) => s.trim()).filter(Boolean) };
  const names = Object.keys(truth), TYPE = { i64: 'I', bool: 'B', 'u8[]': 'U8S' };
  check(names.length > 150, 'the engine\'s own list of natives is read (' + names.length + ')');
  check([...con.matchAll(/\b(\d{3}) (?:console )?natives/g)].every((m) => Number(m[1]) === names.length), 'the number of natives the skill gives is the engine\'s (' + [...con.matchAll(/\b(\d{3}) (?:console )?natives/g)].map((m) => m[1]).join(', ') + ')');
  const missing = names.filter((n) => !new RegExp('\\b' + n + '\\b').test(con) && !(n.startsWith('market_') && /`market_\*`/.test(con)));
  check(missing.length === 0, 'every native is named in the skill ("Complete Console Native Reference")' + list(missing, 20));
  const wrong = [];
  let sigs = 0;
  for (const b of blocks(con).filter((x) => x.lang === 'ember')) for (const line of b.text.split('\n')) {
    for (const [, name, args, ret] of line.replace(/\/\/.*$/, '').matchAll(/(?:^|;\s*|\/\s*)([a-z_0-9]+)\(([^()]*)\)(?:\s*->\s*(\w+))?(?=\s*(?:;|$|\/))/g)) {
      const a = args.trim() ? args.split(',').map((x) => x.trim()) : [];
      if (!truth[name] || !a.every((x) => /^[a-z_0-9]+(:\s*[\w[\]]+)?$/.test(x)) || a.some((x) => /^\d/.test(x))) continue;   // (a call in a sample, not a signature)
      sigs++;
      const t = truth[name];
      if (a.length !== t.args.length) wrong.push(name + ' takes ' + t.args.length);
      a.forEach((x, i) => { const ty = (x.split(':')[1] || '').trim(); if (ty && TYPE[ty] !== t.args[i]) wrong.push(name + ' ' + x); });
      if ((ret ? TYPE[ret] : 'V') !== t.ret) wrong.push(name + ' gives ' + t.ret);
    }
  }
  check(sigs > 100 && wrong.length === 0, sigs + ' signatures have the number, the types and the result the engine has' + list(wrong));
  // names that are called in the text
  const editor = await env.page.editor();
  const MATH = editor.MATH;
  const known = new Set([...names, ...MATH.map((m) => m[0]), 'f', 'push', 'pop', 'shader', 'grid', 'smoothstep', 'deep', 'walk', 'fill', 'shade', 'mut', 'len', 'cap', 'text', 'num']);
  const shaderText = repo('console', 'core', 'shader_glsl.cpp') + repo('console', 'core', 'shader_prep.cpp');
  const strange = (md) => [...new Set([...md.replace(/```[\s\S]*?```/g, '').matchAll(/`([^`]+)`/g)].flatMap((c) => [...c[1].matchAll(/([a-z_]\w*)\(/g)].map((x) => x[1])))].filter((n) => !known.has(n) && !(n.startsWith('vox_') && new RegExp('\\b' + n + '\\b').test(shaderText)));
  check(strange(con).length === 0, 'every function the text names exists' + list(strange(con)));
  // the math list: each name, with the types of its line
  const mathBad = [];
  let mathN = 0;
  for (const [ty, names_] of [...con.matchAll(/^- `(f32|f64|i64)`: (.*)\.$/gm)].map((m) => [m[1], [...m[2].matchAll(/`(\w+)`/g)].map((x) => x[1])])) {
    const tries = names_.map((n) => { mathN++; const s = MATH.find((m) => m[0] === n); const k = s ? (s[1].match(/:/g) || []).length : 1; return 'let v' + mathN + ': ' + ty + ' = ' + n + '(' + Array(k).fill(ty === 'i64' ? '2' : ty === 'f32' ? '0.5f' : '0.5').join(', ') + ');'; });
    for (const t of tries) { const r = await boot(inTick(t)); if (r.errors.length) mathBad.push(t + ' -> ' + r.errors[0]); }
  }
  check(mathN > 40 && mathBad.length === 0, mathN + ' math functions compile with the type of their line' + list(mathBad));
  // buttons and what pad_caps() says
  {
    const app = repo('web', 'console', 'app.js'), pad = repo('console', 'native', 'pad_map.hpp');
    const km = /const KEYMAP = \{([^}]*)\}/.exec(app)[1], bit = (code) => Number(new RegExp(code + ': (\\d+)').exec(km)[1]);
    const want = { Left: bit('ArrowLeft'), Right: bit('ArrowRight'), Up: bit('ArrowUp'), Down: bit('ArrowDown'), A: bit('KeyZ'), B: bit('KeyX'), Start: bit('Enter'), Select: bit('ShiftLeft'), X: bit('KeyC'), Y: bit('KeyV'), L: bit('KeyQ'), R: bit('KeyE') };
    const c = (n) => Number(new RegExp('\\b' + n + ' = 1 << (\\d+)').exec(pad)[1]);
    Object.assign(want, { L2: c('kPadL2'), R2: c('kPadR2'), L3: c('kPadL3'), R3: c('kPadR3') });
    const row = (/^Button bits: (.*)$/m.exec(con) || [])[1] || '';
    const said = Object.fromEntries([...row.matchAll(/`(\d+)` (\w+)/g)].map((m) => [m[2], Number(m[1])]));
    const off = Object.entries(want).filter(([n, b]) => said[n] !== b).map(([n, b]) => n + ' is ' + b + ', the skill says ' + said[n]);
    check(off.length === 0, 'the row "Button bits" of the skill is the page\'s key map and the handheld\'s pad map' + list(off, 20));
    check(new RegExp('`' + c('kPadDpadUp') + '\\.\\.' + c('kPadDpadRight') + '` physical D-pad alone \\(Up/Down/Left/Right\\)').test(row) && c('kPadDpadDown') === c('kPadDpadUp') + 1 && c('kPadDpadLeft') === c('kPadDpadUp') + 2, 'and so are the four bits of the D-pad alone');
    const wrongComments = [...(con + skill('ember-game-maker')).matchAll(/btn\w?\((\d)\)[^\n]*\/\/\s*(Left|Right|Up|Down)\b/g)].filter((m) => want[m[2]] !== Number(m[1])).map((m) => m[0]);
    const lists = [...(con + skill('ember-game-maker')).matchAll(/0 (\w+) 1 (\w+) 2 (\w+) 3 (\w+) 4 a 5 b 6 (\w+) 7 (\w+)/gi)].map((m) => m.slice(1).join(' ').toLowerCase());
    check(wrongComments.length === 0 && lists.length >= 1 && lists.every((l) => l === 'left right up down start select'), 'every list of buttons in a comment says the same (' + lists.length + ' lists)' + list(wrongComments));
    const caps = (/^`pad_caps\(\)` bits: (.*)$/m.exec(con) || [])[1] || '';
    const capOff = [['left stick', 'kCapLeftStick'], ['right stick', 'kCapRightStick'], ['X/Y', 'kCapXY'], ['shoulders', 'kCapShoulders'], ['triggers', 'kCapTriggers'], ['D-pad', 'kCapDpad'], ['stick clicks', 'kCapClicks'], ['keyboard', 'kCapKeyboard'], ['mouse', 'kCapMouse'], ['touch', 'kCapTouch']].filter(([w, k]) => !caps.includes('`' + c(k) + '` ' + w)).map((x) => x[0]);
    check(capOff.length === 0, 'the bits of pad_caps()' + list(capOff));
  }
  // the numbers of the tables
  {
    const hpp = ['ember_console', 'console_blob', 'console_shader', 'console_vox', 'console_vox_region', 'console_body', 'console_vox_body', 'shader_glsl'].map((f) => repo('console', 'core', f + '.hpp')).join('\n');
    const val = (k) => { const m = new RegExp('\\b' + k + ' = ([^,;]+)[,;]').exec(hpp); if (!m) return NaN; return Number(new Function('return (' + m[1].replace(/int64_t\((\w+)\)/g, '$1').replace(/k[A-Z]\w+/g, (x) => val(x)) + ')')()); };
    const N = (s) => Number(String(s).replace(/[,`]/g, ''));
    const facts = [
      [/Tick budget \| \*\*`([\d,]+)` units/, 'kDefaultTickBudget'], [/setup `@entry`: `([\d,]+)`/, 'kDefaultSetupBudget'], [/call depth: `(\d+)`/, 'kDefaultMaxDepth'],
      [/Handheld ANS13 JIT: ~`([\d.]+) ns/, 'kHandheldNsPerUnit'], [/web WASM: ~`([\d.]+) ns/, 'kBrowserCompiledNsPerUnit'], [/web interpreter: ~`(\d+) ns/, 'kBrowserNsPerUnit'],
      [/Sprites \| `(\d+)` slots/, 'kMaxSprites'], [/max `(\d+).32` px/, 'kMaxSpriteDim'], [/Audio queue \| `(\d+)` SFX/, 'kMaxAudioEvents'], [/kMusicEvents = (\d+)/, 'kMusicEvents'],
      [/Saves \| `(\d+)` `i32` slots/, 'kSaveSlots'], [/\+ `(\d+)` big blob slots/, 'kSlots'], [/blob_save\(data[^\n]*(?:slots 0\.\.(\d+))/, 'kSlots', -1], [/globals \| `([\d,]+)` bytes/, 'kMaxSourceBytes'], [/`runtime_version\(\)` returns `(\d+)`/, null],
      [/Max `(\d+)` `shade` calls/, 'kMaxShadeCalls'], [/Max `([\d,]+) ns\/px` cost/, 'kShaderPixelCostLimit'], [/`(\d+) ns\/px` hint/, 'kShaderPixelCostHint'], [/`([\d,]+)` loop turns/, 'kShaderTurnBudget'], [/`([\d,]+)` inlined steps/, 'kShaderSizeLimit'], [/`([\d,]+)` bytes GLSL/, 'kShaderTextLimit'], [/max \*\*`(\d)` shader arrays/, 'kMaxShaderArrays'],
      [/max `([\d,]+)` cells \(`4 MiB`\)/, 'kMaxCells'], [/Up to `(\d+)` block IDs/, 'kBlocks'], [/`(\d+)` 8.8 textures/, 'kTextures'], [/Physics bodies \(up to (\d+)\)/, 'kMax'], [/model m \(0\.\.(\d), /, 'kBodyModels', -1], [/(\d+) boxes each/, 'kBodyBoxes'],
    ];
    const off = [];
    for (const [re, k, plus = 0] of facts) {
      const m = re.exec(con), v = k ? val(k) + plus : (await (async () => { const { g } = await boot('global v: i64 = 0;\n' + ENTRY + '@on_tick fn t_() { v = runtime_version(); }'); g.step(); return g.get('v'); })());
      if (!m) off.push('not in the skill: ' + re.source.slice(0, 40)); else if (N(m[1]) !== v) off.push(m[0].slice(0, 60) + ' (the engine: ' + v + ')');
    }
    check(off.length === 0, facts.length + ' limits and costs of the tables are the engine\'s constants' + list(off));
    // ranges that only the function itself knows: [the words of the skill, the line of the engine that makes them true]
    const dev = repo('console', 'core', 'console_device.cpp');
    const ranges = [
      [/light\(level: i64\)[^\n]*0\.\.100 \(-1 = follow the backlight again/, /g_dev\.dl = level < 0 \? 255 : uint8_t\(std::min<int64_t>\(level, 100\)\)/],
      [/palette_fade\([^\n]*t: 0\.\.256, 256 = the target/, /const int64_t k = clampi\(t, 0, 256\)/],
      [/`2` while a chip draws but the block world is still being sent/, /return \(!vox::has_world\(\) \|\| vox::gpu_settled\(\)\) \? 1 : 2;/],
      [/spr_fit[\s\S]{0,120}w x h \(0\.\.4096\)/, /h = clampi\(h, 0, 4096\)/], [/textscale\(s: i64\)[^\n]*1\.\.4/, /tscale = int\(clampi\(s, 1, 4\)\)/], [/tone\([^\n]*\(20\.\.20000\), duration 1\.\.2000 ms/, /clampi\(f1, 20, 20000\)\);\s*e\[3\] = int32_t\(clampi\(ms, 1, \(g_dev\.vwave & kAudioSoft\) \? kSoftMaxMs : 2000\)\)/],
    ].filter(([said, is]) => !said.test(con) || !is.test(dev)).map(([said]) => said.source.slice(0, 50));
    check(ranges.length === 0, 'the ranges of light, palette_fade, gpu, spr_fit, textscale and tone are the ones the functions have' + list(ranges));
  }
  // the code blocks
  const TICKS = 'right 20, a 2, wait 20, left 10, up 5, b 2, down 5, start 2, wait 20';
  const playOut = async (g) => { for (const f of K.keyFrames(K.parseKeys(TICKS))) if (!g.step(f.mask, f.axes)) break; return g.fault ? 'line ' + g.fault.line + ': ' + g.fault.message : ''; };
  async function codeBlocks(which, md) {
    const seen = [], bad = [];
    for (const b of blocks(md)) {
      if (b.lang !== 'ember') continue;
      const body = b.text.replace(/\/\/.*$/gm, '').trim();
      let text = b.text, kind = '';
      if (!body) {   // a header: every line is a key the console knows
        const keys = [...b.text.matchAll(/@cart\.(\w+)/g)].map((m) => m[1]);
        const kn = repo('web', 'console', 'app.js') + repo('web', 'console', 'cart_files.js') + repo('web', 'console', 'cart_market.js') + repo('tools', 'bundle_carts.cjs') + repo('console', 'core', 'console_catalog.cpp') + repo('web', 'console', 'auth_publish_ui.js');
        const un = keys.filter((k) => !new RegExp('\\b' + k + '\\b').test(kn));
        seen.push('header'); if (un.length) bad.push(b.name + ': unknown header keys ' + un.join(' ')); continue;
      }
      if (/@entry|@on_tick/.test(body)) kind = 'game';
      else if (/^music\(r"""/.test(body)) { kind = 'tune'; text = 'global ok: i64 = 0;\n@entry fn boot_() -> i64 { ok = ' + body + ' return 1; }\n@on_tick fn tick_() { cls(1); }\n'; }
      else if (body.split('\n').every((l) => !l.trim() || /^[^=]*\)?\s*(->\s*\w+)?;?\s*$/.test(l) || /^\w+\(/.test(l.trim()))) { seen.push('signatures'); continue; }   // compared above
      if (kind === 'game' && !/@entry/.test(text)) text = ENTRY + text;
      if (kind === 'game' && !/@on_tick/.test(text)) text += '\n@on_tick fn tick_() { cls(1); }\n';
      const { g, errors } = await boot(text);
      seen.push(kind || '?');
      if (!kind) bad.push(b.name + ': no check knows this kind of block');
      else if (errors.length) bad.push(b.name + ': ' + errors[0]);
      else { const f = await playOut(g); if (f) bad.push(b.name + ': ' + f); if (kind === 'tune' && (g.get('ok') !== 1 || g.trace.length)) bad.push(b.name + ': the tune is refused: ' + g.trace.map((t) => t.text).join(' ')); }
    }
    check((seen.length > 0 || which === 'ember-game-maker') && bad.length === 0, which + ': all ' + seen.length + ' ember blocks are right (' + Object.entries(seen.reduce((o, k) => ({ ...o, [k]: (o[k] || 0) + 1 }), {})).map(([k, n]) => n + ' ' + k).join(', ') + ')' + list(bad));
  }
  await codeBlocks('ember-console', con);
  {
    // the big save of the skill, over two starts: what the first stores is there in the @entry of the second
    const f = path.join(fresh('big'), 'main.ember');
    write(f, blocks(con).find((b) => /@cart\.title: Big Save/.test(b.text)).text);
    const play = async (keep, keys) => { const g = await K.Game.boot(env, K.loadProject(f), { seed: 42, keep }); const start = g.get('gold'); for (const k of K.keyFrames(K.parseKeys(keys))) if (!g.step(k.mask, k.axes)) break; return { g, start, end: g.get('gold'), said: g.trace.map((t) => t.text).join(' ') }; };
    const a = await play(null, 'a 1, wait 2, a 1, wait 2, a 1, wait 1800'), b = await play({ saves: a.g.slots(), blobs: a.g.blobs }, 'wait 3');
    check(a.start === 0 && a.end === 3 && b.start === 3 && a.said + b.said === '', 'the big save of the skill: three pieces of gold are there again when the next start has run its @entry (' + [a.start, a.end, b.start, a.said + b.said].join(', ') + ')');
  }
  // the rules of section 2 and what the natives do: [words of the skill, what must fail or run, what must hold]
  const RULES = [
    ['no f-strings', inTick('let n = 3; text(f"HP {n}");'), 'f-strings are not available'],
    ['no string `+`', inTick('text("a" + "b");'), 'operator requires numeric operands'],
    ['No `mut` on parameters', 'fn f(mut x: i64) -> i64 { return x; }\n' + inTick(''), 'expected parameter name'],
    ['parameters are assignable without `mut`', 'fn f(x: i64) -> i64 { x += 1; return x; }\n' + inTick('num(f(2));'), null],
    ['No `auto` keyword', inTick('auto x = 5;'), "'auto' declarations have been removed"],
    ['No integer suffixes', inTick('let x = 3u;'), 'width suffixes are unsupported'],
    ['`3 as u32`, `0xFF as u8`', inTick('let a = 3 as u32; let b = 0xFF as u8;'), null],
    ['No `as bool`', inTick('let n: i64 = 3; let b: bool = n as bool;'), "invalid cast from 'i64' to 'bool'"],
    ['`bool as i32`', inTick('let b: bool = true; let c: i32 = b as i32;'), "invalid cast from 'bool' to 'i32'"],
    ['`n != 0` and `b ? 1 : 0`', inTick('let n: i64 = 3; let b: bool = n != 0; num(b ? 1 : 0);'), null],
    ['const SIZE: i64 = 8; global buf: u8[SIZE];', 'const SIZE: i64 = 8;\nglobal buf: u8[SIZE];\nglobal two: i64[SIZE] = [0; SIZE];\n' + inTick('num(buf[7] as i64);'), null],
    ['global initializer type mismatch', 'global buf: i64[8] = 0;\n' + inTick(''), 'global initializer type mismatch'],
    ['**local** `const` as array size does not parse', inTick('const N: i64 = 4; let a: i64[N] = [0; N];'), "array size 'N' must name"],
    ['Literal OOB index on a fixed array is a **compile error**', 'global a: i64[4];\n' + inTick('a[4] = 1;'), 'out of bounds for array of size 4'],
    ['variable/`const` index traps at runtime', 'global a: i64[4];\nglobal i: i64 = 9;\n' + inTick('a[i] = 1;'), 'FAULT bounds check: index out of range'],
    ['Method-call sugar works only on natives', 'global xs: i64[..4];\n' + inTick('let k: i64 = -3; num(k.abs_i64()); if (len(xs) < 4) { xs.push(1); }'), null],
    ['not on user-defined free functions', 'fn foo(x: i64) -> i64 { return x; }\n' + inTick('let k: i64 = 3; num(k.foo());'), "function 'foo' expects 1 args, got 0"],
    ['No mutable global slices', 'global s: u8[];\n' + inTick('s = "abc";'), ''],
    ['automatically dropped if your cart defines a function of the same name', 'fn gpu() -> i64 { return 77; }\nglobal v: i64 = 0;\n' + inTick('v = gpu();'), { v: 77 }],
    ['lowercase is drawn as uppercase, anything else as `?`', 'global v: i64 = 0;\nfn same(a: i64, b: i64, n: i64) -> i64 { let mut d: i64 = 0; for (y in 0..5) { for (x in 0..n) { if (pget(x, a + y) != pget(x, b + y)) { d += 1; } } } return d; }\n' + inTick('cls(0); color(7); cursor(0, 0); text("\u00e4a"); cursor(0, 10); text("??A"); cursor(0, 20); text("x?A"); v = same(0, 10, 12) == 0 && same(0, 20, 12) > 0 ? 1 : 0;'), { v: 1 }],
    ['MUST return >= 1', 'global v: i64 = 0;\n@entry fn b() -> i64 { return 0; }\n@on_tick fn t() { v = 1; }', ''],
    ['returns -127..127', 'global v: i64 = 0;\n' + inTick('v = stick(0, 0);'), { v: 100 }, 'ls=100/0 2'],
    ['just pressed this tick', 'global v: i64 = 0;\n' + inTick('if (btnp(4)) { v += 1; }'), { v: 1 }, 'a 9'],
    ['unflipped, pre-palmap pixel 0..15 or -1', 'global v: i64 = 0;\nglobal w: i64 = 0;\n' + ENTRY.replace('return', 'sprite("7.", 3); return') + '@on_tick fn t_() { v = sget(3, 0, 0); w = sget(3, 1, 0); }', { v: 7, w: -1 }],
    ['1 flip-x, 2 flip-y, 4 double size', 'global v: i64 = 0;\nglobal w: i64 = 0;\nglobal x: i64 = 0;\n' + ENTRY.replace('return', 'sprite("78\\n9a", 0); return') + '@on_tick fn t_() { cls(0); spr(0, 0, 0, 1); v = pget(0, 0); spr(0, 10, 0, 2); w = pget(10, 0); spr(0, 20, 0, 4); x = pget(23, 3); }', { v: 8, w: 9, x: 10 }],
    ['clear pixels are `.` in the sprite, never a color', 'global v: i64 = 0;\nglobal w: i64 = 0;\n' + ENTRY.replace('return', 'sprite("7.", 0); return') + '@on_tick fn t_() { cls(2); pal(7, 3); spr(0, 0, 0, 0); v = pget(0, 0); w = pget(1, 0); palreset(); }', { v: 3, w: 2 }],
    ['draw text at the cursor (4 px a letter), returns the cursor\'s x after it', 'global v: i64 = 0;\nglobal w: i64 = 0;\nglobal n: i64 = 0;\n' + inTick('cursor(10, 0); v = text("ABC"); w = textw("ABC"); n = num(12);'), { v: 22, w: 11, n: 30 }],
    ['zero-padded decimal (digits 1..19)', 'global v: i64 = 0;\n' + inTick('cursor(0, 0); v = numz(7, 4);'), { v: 16 }],
    ['0..n-1', 'global lo: i64 = 99;\nglobal hi: i64 = -99;\n' + inTick('for (i in 0..300) { let r = rnd(6); lo = min_i64(lo, r); hi = max_i64(hi, r); }'), { lo: 0, hi: 5 }],
    ['slot 0..63 (i32)', 'global v: i64 = 0;\n' + inTick('save(63, 123456); v = load(63);'), { v: 123456 }],
    ['returns 1 ok, 0 rejected + log line', 'global v: i64 = 5;\n' + ENTRY.replace('return', 'v = music("nonsense here"); return') + '@on_tick fn t_() { }', { v: 0 }],
    ['current step or -1', 'global v: i64 = 5;\n' + inTick('v = music_pos();'), { v: -1 }],
    ['`gpu()` returns `1` when GPU shaders are active, `0` on CPU fallback', 'global v: i64 = 5;\n' + inTick('v = gpu();'), { v: 0 }],
    ['states: 0 none, 1 writing, 2 stored', 'global v: i64 = 5;\nglobal w: i64 = 5;\nglobal b: u8[4];\nglobal n: i64 = 0;\n' + inTick('n += 1; if (n == 1) { v = blob_info(15, 0); blob_save(b[..], 15 + 16 * 4); } w = blob_info(15, 0);'), { v: 0, w: 2 }, 'wait 3'],
    ['arg = slot + 16 * length in bytes!', 'global v: i64 = 5;\nglobal w: i64 = 5;\nglobal x: i64 = 5;\nglobal b: u8[8];\nglobal c: u8[8];\n' + inTick('if (frame() == 1) { b[7] = 9; blob_save(b[..], 3 + 16 * 8); } v = blob_info(3, 1); w = blob_load(c[..], 3); x = c[7] as i64;'), { v: 8, w: 8, x: 9 }, 'wait 3'],
    ['length 0 empties the slot', 'global v: i64 = 5;\nglobal w: i64 = 5;\nglobal b: u8[8];\n' + inTick('if (frame() == 1) { blob_save(b[..], 3 + 16 * 8); } if (frame() == 2) { v = blob_load(b[..], 3); blob_save(b[..], 3); } if (frame() == 3) { w = blob_load(b[..], 3); }'), { v: 8, w: 0 }, 'wait 4'],
    ['minus the length if dst is too small', 'global v: i64 = 5;\nglobal b: u8[8];\nglobal c: u8[2];\n' + inTick('if (frame() == 1) { blob_save(b[..], 3 + 16 * 8); } v = blob_load(c[..], 3);'), { v: -8 }, 'wait 3'],
  ];
  const plain = con.replace(/\s+/g, ' ');
  async function rules(which, md, table) {
    const off = [];
    for (const [words, text, want, keys = 'wait 2'] of table) {
      if (!md.includes(words.replace(/\s+/g, ' ')) && !md.includes(words.replace(/^`|`$/g, ''))) { off.push('the skill no longer says "' + words + '"'); continue; }
      const { g, errors } = await boot(text);
      if (typeof want === 'string' && !want.startsWith('FAULT')) { if (!errors.length && !(words.startsWith('MUST') && (g.fault || g.get('v') === 0 || !g.loaded)) && !(want === '' && g.fault)) off.push('"' + words + '": nothing is wrong with it'); else if (want && !errors.some((e) => e.includes(want))) off.push('"' + words + '": the compiler says ' + errors[0]); continue; }
      if (errors.length) { off.push('"' + words + '": ' + errors[0]); continue; }
      for (const f of K.keyFrames(K.parseKeys(keys))) if (!g.step(f.mask, f.axes)) break;
      if (typeof want === 'string') { if (!g.fault || !g.fault.message.includes(want.slice(6))) off.push('"' + words + '": ' + (g.fault ? g.fault.message : 'no fault')); continue; }
      if (g.fault) { off.push('"' + words + '": ' + g.fault.message); continue; }
      if (want) for (const [k, v] of Object.entries(want)) if (g.get(k) !== v) off.push('"' + words + '": ' + k + ' is ' + g.get(k) + ', not ' + v);
    }
    check(off.length === 0, which + ': ' + table.length + ' rules and statements about functions hold in the engine' + list(off));
  }
  await rules('ember-console', plain, RULES);

  // ============================ ember-game-maker ============================
  console.log('-- ember-game-maker');
  const maker = skill('ember-game-maker');
  await codeBlocks('ember-game-maker', maker);
  const makerOk = (n) => !['hold', 'press', 'ground_set', 'ground_draw', 'wait', 'stick', 'aim', 'pad', 'get', 'pixel', 'shot', 'log', 'cost', 'until', 'restart', 'fn', 'expect', 'rand', 'print', 'if', 'for', 'boot', 'tick', 'moves', 'solve', 'solveAll', 'sortByPar', 'startOf', 'page_text', 'board', 'sent', 'explore', 'everyEnding', 'answersThatMatter', 'dlg_keep', 'dlg_tick', 'dlg_start', 'dlg_draw', 'dlg_more', 'lb_available', 'lb_status', 'lb_submit', 'lb_fetch', 'toBe'].includes(n);
  check(strange(maker).filter(makerOk).length === 0, 'every function the text names exists' + list(strange(maker).filter(makerOk)));
  // the table of messages: each row's first column fails with the second, the third column's form compiles
  const top = (s) => s + '\n' + inTick('');
  const ROWS = {
    'text("a" + "b")': [inTick('text("a" + "b");'), inTick('let n: i64 = 3; text("A "); num(n);')],
    'text(f"score {n}")': [inTick('let n: i64 = 1; text(f"score {n}");'), inTick('let n: i64 = 1; text("SCORE "); num(n);')],
    'global a: i64[4] = 0;': [top('global a: i64[4] = 0;'), top('global a: i64[4];\nglobal b: i64[4] = [0; 4];')],
    'let i = 0; ... i += 1;': [inTick('let i = 0; i += 1;'), inTick('let mut i: i64 = 0; i += 1; for (k in 0..4) { i += k; }'), inTick('for (let i = 0; i < 3; i += 1) { cls(1); }')],
    'if btn(0) { ... }': [inTick('if btn(0) { cls(1); }'), inTick('if (btn(0)) { cls(1); }')],
    'fn f(mut x: i64)': [top('fn f(mut x: i64) { }'), top('fn f(x: i64) { x += 1; }')],
    'let x = 5u;': [inTick('let x = 5u;'), inTick('let x = 5 as u32; let y = 255 as u8;')],
    'let n: i64 = flag as i64;': [inTick('let flag: bool = true; let n: i64 = flag as i64;'), inTick('let flag: bool = true; let n: i64 = flag ? 1 : 0;')],
    'tracen(bytes[1])': ['global bytes: u8[4];\n' + inTick('tracen(bytes[1]);'), 'global bytes: u8[4];\n' + inTick('tracen(bytes[1] as i64);')],
    'g = g + 1.5;': ['global g: i64 = 0;\n' + inTick('g = g + 1.5;'), 'global g: i64 = 0;\n' + inTick('g = g + 2; let f: f32 = g as f32 * 1.5f;')],
    'rect(1, 2, 3);': [inTick('rect(1, 2, 3);'), inTick('rect(1, 2, 3, 4);')],
    'let x: i64 = 3 cls(1);': [inTick('let x: i64 = 3 cls(1);'), inTick('let x: i64 = 3; cls(1);')],
    'struct P { x: i64, y: i64 }': [top('struct P { x: i64, y: i64 }'), 'struct P { x: i64; y: i64; }\n' + inTick('let p: P = P { x: 1, y: 2 }; num(p.x);')],
    'function that must return, with a missing path': [top('fn f(a: i64) -> i64 { if (a > 0) { return 1; } }'), top('fn f(a: i64) -> i64 { if (a > 0) { return 1; } return 0; }')],
    'pset(10, 10, 16)': [null, inTick('pset(10, 10, 16); spr(70, 1, 1, 0);')],
    'a[9]': ['global a: u8[4];\n' + inTick('a[9] = 1 as u8;'), 'global a: u8[4];\nglobal i: i64 = 9;\n' + inTick('a[clamp_i64(i, 0, 3)] = 1 as u8;')],
    'while (true) { }': [null, inTick('rect(0, 0, 160, 144);')],
  };
  {
    const rows = maker.split('\n').filter((l) => /^\| /.test(l) && !/^\| You wrote|^\|---|^\| File |^\| `\w+\.ember`/.test(l)).map((l) => l.split(/(?<!\\)\|/).map((c) => c.trim()).slice(1, 4));
    const off = [];
    let done = 0;
    for (const [wrote, says] of rows) {
      const key = Object.keys(ROWS).find((k) => wrote.includes(k));
      if (!key) { off.push('no check for the row ' + wrote); continue; }
      done++;
      const [bad, good, ...also] = ROWS[key];
      const quoted = [...says.matchAll(/`([^`]+)`/g)].map((m) => m[1].split('...').map((s) => s.trim()).filter(Boolean));
      for (const b of [bad, ...also].filter(Boolean)) {
        const r = await boot(b);
        const e = r.errors.join(' ');
        if (!r.errors.length) off.push(wrote + ': compiles');
        else if (!quoted[0].every((part) => e.replace(/`/g, '').replace(/'\w+'/g, "'x'").includes(part.replace(/'\w+'/g, "'x'")))) off.push(wrote + ': the compiler says "' + r.errors[0] + '"');
      }
      const r = await boot(good);
      if (r.errors.length) off.push(wrote + ': the advice does not compile: ' + r.errors[0]);
      else { r.g.step(); if (r.g.fault) off.push(wrote + ': the advice stops with ' + r.g.fault.message); }
    }
    check(rows.length >= 15 && done === Object.keys(ROWS).length && off.length === 0, 'the table "You wrote / the compiler says": all ' + rows.length + ' rows give that message, and what is advised compiles' + list(off));
    const { g } = await boot(inTick('while (true) { }')); g.step();
    const { g: g2 } = await boot('global a: u8[4];\nglobal i: i64 = 9;\n' + inTick('a[i] = 1 as u8;')); g2.step();
    check(/budget exceeded/.test(g.fault.message) && /bounds check: index out of range/.test(g2.fault.message), 'and the two faults named there are the ones that come');
  }
  await rules('ember-game-maker', maker.replace(/\s+/g, ' '), [
    ['`xs.push(v)`', 'struct Boat { x: i64; y: i64; }\nglobal xs: i64[..8];\nglobal boats: Boat[4];\nglobal m: map[i64]i64;\nglobal v: i64 = 0;\n' + ENTRY + '@on_tick fn t_() { if (len(xs) < 1) { xs.push(4); } boats[2].x = 3; m[7] = 5; v = xs[0] + boats[2].x + m[7] + len(xs); }', { v: 13 }],
    ['written `1.5f`', inTick('let f: f32 = 1.5f; let n: i64 = 3; let g: f32 = f * (n as f32);'), null],
    ['There is no `rand`, `print`', inTick('num(rand(3));'), "unknown function 'rand'"],
    ['`frame()` (ticks so far)', 'global v: i64 = 0;\n' + inTick('v = frame();'), { v: 2 }],
    ['screen x 0 to 159, y 0 to 143', 'global v: i64 = 0;\n' + inTick('cls(0); pset(159, 143, 7); v = pget(159, 143) + pget(160, 143);'), { v: 7 }],
  ]);
  {
    // the palette in words: the brightness of the slate ramp rises, and the named colours are what they are called
    const { g } = await boot(inTick('for (i in 0..16) { color(i); rect(i * 10, 0, 10, 10); }')); g.step();
    const p = g.picture(1).rgb, at = (i) => [0, 1, 2].map((c) => p[(5 * 160 + i * 10 + 5) * 3 + c]), sum = (c) => c[0] + c[1] + c[2];
    const ramp = [0, 1, 2, 3, 4, 5, 6, 7].every((i) => i === 0 || sum(at(i)) > sum(at(i - 1)));
    const red = (c) => c[0] > 50 && c[0] > 2 * c[1] && c[0] > 1.5 * c[2], blue = (c) => c[2] > c[0] && c[2] > 180;
    check(ramp && red(at(8)) && red(at(9)) && at(10)[0] > 200 && at(12)[1] > 150 && sum(at(14)) > 650 && blue(at(15)), 'the palette is as described: 0 to 7 dark to light, 8 and 9 red, 10 to 14 orange to cream, 15 blue (' + [8, 10, 12, 14, 15].map((i) => at(i).join('/')).join('  ') + ')');
  }
  {
    // the kit's commands and the sample test file, in a project with the skill's own smallest game
    const d = fresh('maker');
    // (the skill no longer shows a game of its own: the smallest one that its sample test file is written for)
    const smallest = 'global px: i64 = 80;\nglobal score: i64 = 0;\n@entry fn boot() -> i64 { return 1; }\n@on_tick fn tick() {\n    if (btn(0)) { px -= 1; }\n    if (btn(1)) { px += 1; }\n    if (btn(2)) { px -= 1; }\n    if (btnp(4)) { score += 1; }\n    cls(1); color(15); rect(px, 72, 8, 8);\n}\n';
    write(path.join(d, 'game', 'main.ember'), smallest);
    const o = { cwd: d, cache, site: site.url };
    const lines = [...new Set([...blocks(maker).filter((b) => !b.lang).map((b) => b.text).join('').split('\n'), ...[...maker.matchAll(/`(node ember-kit\.mjs [^`]+)`/g)].map((m) => m[1])].map((l) => l.replace(/\s+#.*$/, '').trim()).filter((l) => /^node ember-kit\.mjs (check|play|soak|docs|link)/.test(l)))];
    const off = [];
    for (const l of lines) {
      const args = [...l.slice('node ember-kit.mjs '.length).matchAll(/"([^"]*)"|(\S+)/g)].map((m) => m[1] ?? m[2]);
      if (args[0] === 'soak' && !args.includes('--runs')) args.push('--runs', '2', '--ticks', '300');
      const r = await run(KIT, args, o);
      const wants = args.includes('--watch') ? /lives=\? /.test(r.out) : true;   // (the sample's names are not all in the smallest game: it says so and goes on)
      if (r.code !== 0 || !wants) off.push(l + ' -> ' + r.code + ' ' + (r.err || r.out).slice(0, 120));
    }
    check(lines.length >= 6 && off.length === 0, 'the ' + lines.length + ' command lines of the skill run as they stand' + list(off));
    const js = blocks(maker).filter((b) => b.lang === 'js' && /catching a lamp scores/.test(b.text));
    check(js.length === 1, 'the skill shows one test file');
    write(path.join(d, 'tests', 'sample.test.mjs'), js[0].text);
    const r = await run(KIT, ['test'], o);
    check(r.code === 0 && / tests? passed/.test(r.out), 'and that test file passes against the skill\'s own smallest game' + (r.code ? ': ' + r.out.slice(0, 500) : ''));
    const said = [...new Set([...maker.slice(maker.indexOf('The game object:')).split('\n')[0].matchAll(/`(\w+)/g)].map((m) => m[1]))];
    const proto = Object.getOwnPropertyNames(K.TestGame.prototype), exp = Object.keys(K.expect(1)), rest = ['peakPct', 'len', 'items', 'fn', 'true', 'null', 'expect', 'not', 'message', 'file', 'line', 'tick'];
    const un = said.filter((n) => !proto.includes(n) && !exp.includes(n) && !rest.includes(n));
    const untold = [...proto, ...exp].filter((n) => !['constructor', 'alive', 'not', ...said].includes(n));
    check(un.length === 0 && untold.length === 0, 'the list of what a test can use is the kit\'s: nothing invented' + list(un) + ', nothing left out' + list(untold));
  }

  // ============================ ember-language ============================
  console.log('-- ember-language');
  const lang = skill('ember-language');
  if (!CLI || !fs.existsSync(CLI)) console.log('LEFT OUT: no ember_cli was given (second argument or EMBER_CLI), so the samples of ember-language were not compiled.');
  else {
    const dir = fresh('lang');
    write(path.join(dir, 'lib', 'part.ember'), 'fn part() -> i64 { return 1; }\n');
    let k = 0;
    const cli = (text, args = []) => {
      const f = path.join(dir, 'x' + (++k) + '.ember');
      fs.writeFileSync(f, text);
      const r = spawnSync(CLI, ['run', f, ...args], { cwd: dir, encoding: 'utf8', timeout: 20000 });
      const out = (r.stdout || '') + (r.stderr || '');
      return { ok: !/ember: (sema errors|parse error|lex error|import|link|error)|RUNTIME TRAP|rejected/.test(out) && r.status !== null, out, code: r.status };
    };
    const MAIN = '\nfn main() -> i64 { return 0; }\n';
    const body = (s, pre = '') => pre + '\nfn main() -> i64 {\n' + s + '\nreturn 0;\n}\n';
    const dots = (s) => s.replace(/\{ \.\.\. \}/g, '{ }');
    // each block without a language is ember (or a command line): how it becomes a program. A block that is not here is a failure.
    const HOW = {
      'Variable declaration #1': (t) => body(t),
      'Functions #1': (t) => t + MAIN,
      'Control flow #1': (t) => { const at = t.indexOf('// match:'); return 'enum Damage { Physical, Fire = 10, Ice }\nfn other(type: i64, base: i64) -> i64 {\n' + dots(t.slice(at)).replace(/case 1 \| 2: \.\.\.; break;\s+case 10\.\.=20: \.\.\.; break;/, 'case 1 | 2: n += 1; break; case 10..=20: n += 2; break;').replace('match (n) {', 'let mut n: i64 = 3; match (n) {') + '\nreturn 0;\n}\n' + body(dots(t.slice(0, at)).replace(/\{ \.\.\. break; \}/g, '{ total += 1; break; }'), 'global i: i64 = 0; global n: i64 = 3; global x: i64 = 1; global total: i64 = 0; global xs: i64[3] = [1, 2, 3];').replace('fn main() -> i64 {', 'fn main() -> i64 { let slice: i64[] = xs[..];'); },
      'Enums (untyped + typed) #1': (t) => t + MAIN,
      'Structs (POD value types, tight-packed layout) #1': (t) => { const d = t.split('\n'), decl = d.filter((l) => /^(struct|fn) /.test(l)), rest = d.filter((l) => !/^(struct|fn) /.test(l)); return decl.join('\n') + body(rest.join('\n').replace(/^match[\s\S]*?^\}/m, (m) => m)); },
      'Namespaces #1': (t) => t.replace('{ ... }', '{ return addr; }') + body('cs2::process(0x1234);'),
      'Defer (block-exit cleanup, LIFO) #1': (t) => 'global log: i64 = 0;\nfn close_it(n: i64) { log += n; }\n' + t + body('example(); assert(log == 1, "the deferred call ran");'),
      'Try / catch / throw (exceptions) #1': (t) => 'global bad: bool = true;\n' + t + body('assert(risky() == 42, "caught");'),
      'Coroutines / yield #1': (t) => t + MAIN,
      'Lambdas (with capture) #1': (t) => t + body('assert(make_adder(5) == 15, "15");'),
      'Static assertions #1': (t) => t + MAIN,
      'Type conversions (explicit `as` between kinds) #1': (t) => body(t),
      'Operators #1': (t) => (/^\+ {2}- {2}\*/.test(t) ? body('let mut a: i64 = 7; let b: i64 = 3; let c = a + b - a * b / b % b; let d = a & b | a ^ ~b << 1 >> 1; let e = a == b || a != b && a < b || a <= b || a > b || !(a >= b); a += 1; a -= 1; a *= 2; a /= 2; a %= 5; a &= 7; a |= 8; a ^= 1; a <<= 2; a >>= 1; a++; ++a; a--; --a; let f = e ? 1 : 0;') : null),
      'Literals #1': (t) => { let n = 0; return 'global x: i64 = 3;\n' + body(t.split('\n').filter((l) => l.trim() && !/^(true false|null)/.test(l)).map((l) => 'let v' + (++n) + ' = ' + l.replace(/\s*\/\/.*$/, '').replace('r"""..."""', 'r"""raw"""') + ';').join('\n') + '\nlet t = true; let f = false;'); },
      'Globals #1': (t) => t + MAIN,
      'Imports (textual include, not a C preprocessor) #1': (t) => t.split('\n')[0].replace('lib/cs2.ember', 'lib/part.ember') + '\n' + body('assert(part() == 1, "imported");'),
      'Method-call sugar #1': (t) => body(t),
      'Slices + fixed arrays #1': (t) => body(t),
      'Operator overloads (for registered handle types) #1': (t) => body(t),
    };
    const LEFT = {   // blocks that are not a program, and why nothing is lost
      'Annotations (19 recognized by sema) #1': 'each name is tried below', 'Cross-module linking #1': 'needs a compiled mod.em: the line is tried below',
      'Optimization + obfuscation passes (30 registered names / 29 unique classes) #1': 'the names are tried below', 'CLI reference #1': 'the switches are compared below', 'Running scripts #1': 'the switches are compared below',
      'VST3 audio plugins #1': 'a build', 'Build #1': 'a build',
    };
    const off = [], used = new Set();
    let n = 0;
    for (const b of blocks(lang)) {
      if (LEFT[b.name]) { used.add(b.name); continue; }
      const how = HOW[b.name];
      if (!how) { off.push('no check for the block "' + b.name + '"'); continue; }
      used.add(b.name);
      const text = how(b.text.replace(/^\/\/ .*\u274c[\s\S]*?$/gm, ''));
      if (text === null) { off.push(b.name + ' has changed'); continue; }
      const r = cli(text);
      n++;
      if (!r.ok) off.push('"' + b.name + '": ' + r.out.replace(/\s+/g, ' ').slice(0, 220));
    }
    const gone = [...Object.keys(HOW), ...Object.keys(LEFT)].filter((x) => !used.has(x));
    check(n >= 18 && off.length === 0 && gone.length === 0, n + ' samples of the language compile and run' + list(off, 20) + (gone.length ? '; no longer in the skill: ' + gone.join(', ') : ''));
    // the lines marked wrong and right
    const pairs = [], P = { 'float y = 1.5f;': 1 };
    void P;
    for (const m of lang.matchAll(/^- \u274c `([^`]+)`.*?\u2705 `([^`]+)`/gm)) pairs.push([m[1], m[2]]);
    const pairOff = pairs.filter(([a, b]) => cli(body(a)).ok || !cli(body(b)).ok).map((x) => x.join(' / '));
    check(pairs.length >= 4 && pairOff.length === 0, pairs.length + ' pairs of wrong and right declarations are wrong and right' + list(pairOff));
    const WRONG = [
      ['let f : f32 = i;', body('let i : i64 = 1; let f : f32 = i;')], ['`i32 + f32` is a compile error', body('let a: i32 = 1; let b: f32 = 1.0f; let c = a + b;')], ['`if (x)` is an error when `x` is `i32`', body('let x: i32 = 1; if (x) { }')],
      ['`i32 + i64` is an error', body('let a: i32 = 1; let b: i64 = 1; let c = a + b;')], ['`cast<T>(x)`', body('let c = cast<i32>(5);')], ['42u / 1u8 are a compile error', body('let c = 42u;')], ['int\u2192enum is rejected', 'enum C : i32 { R, G }' + body('let c: C = 1;')],
      ['A misspelled annotation', '@on_tik fn a() { }' + MAIN], ['no `let v = match ...`', body('let v = match (3) { _ => { 1 } };')], ['`let r = 0..5` fails', body('let r = 0..5;')], ['no default for a loop variable without `mut`', body('for (let i : i64 = 0; i < 3; i += 1) { }')],
      ['`let x = 5;` cannot be assigned again', body('let x = 5; x = 6;')],
    ];
    const wOff = WRONG.filter(([w, t]) => !lang.includes(w) || cli(t).ok).map((x) => x[0]);
    check(wOff.length === 0, WRONG.length + ' things the skill calls an error are one' + list(wOff));
    const RIGHT = [
      ['widening of the same signedness', body('let a: i32 = 1; let b: i64 = a; assert(b == 1, "b");')], ['`arr[i]` accepts any integer index', body('let a: i64[3] = [1, 2, 3]; let i: u8 = 1 as u8; let j: i32 = 2; assert(a[i] + a[j] == 5, "5");')],
      ['Builtins `push pop insert remove remove_swap clear resize len cap`', 'global c: i64[..8];' + body('c.push(1); push(c, 2); c.insert(0, 3); c.remove(0); c.remove_swap(0); c.resize(3); c.pop(); assert(len(c) == 2 && cap(c) == 8, "list"); c.clear(); for (i, x in c) { } let v: i64[] = c[..];')],
      ['`reserve(l, n)`', 'global l: i64[..];' + body('reserve(l, 40); l.push(1); let mut m: i64[..]; m = l; assert(len(m) == 1, "copy");')],
      ['`has(m, k)`, `get(m, k, d)`, `remove(m, k)`', 'global m: map[i64]i64; global ks: i64[..];' + body('m[1] = 2; m[1] += 3; assert(has(m, 1) && get(m, 9, 7) == 7 && m[1] == 5, "map"); for (k in m) { } for (k, v in m) { } ks = keys(m); ks = values(m); remove(m, 1); clear(m); assert(len(m) == 0, "empty");')],
      ['`map[string]V`', 'global m: map[string]i64; global t: map[i64]string;' + body('m["ab"] = 2; t[1] = "word"; assert(m["ab"] == 2, "text key");')],
      ['`*T`', 'struct N { v: i64; next: *N; }' + body('let p: *N = new N { v: 3, next: null }; assert(p.v == 3, "3"); delete p;')],
      ['`[v; N]` repeat literal', body('let a: i64[4] = [7; 4]; let mut s: i64 = 0; for (x in a) { s += x; } assert(s == 28, "28");')],
    ];
    const rOff = RIGHT.filter(([w, t]) => !lang.includes(w)).map((x) => 'not in the skill: ' + x[0]).concat(RIGHT.map(([w, t]) => [w, cli(t)]).filter((x) => !x[1].ok || x[1].code !== 0).map((x) => x[0] + ': ' + x[1].out.replace(/\s+/g, ' ').slice(0, 160)));
    check(rOff.length === 0, RIGHT.length + ' rows of the type table hold when run' + list(rOff));
    // annotations, passes, switches
    const ann = [...new Set([...blocks(lang).find((b) => b.name.startsWith('Annotations')).text.split('\n').map((l) => l.replace(/\/\/.*$/, '')).join('\n').matchAll(/@(\w+)/g)].map((m) => m[1]))];
    const semaAnn = repo('src', 'sema.cpp');
    const annOff = ann.filter((a) => !new RegExp('"' + a + '"').test(semaAnn));
    const nAnn = Number((/Annotations \((\d+) recognized/.exec(lang) || [])[1]);
    check(annOff.length === 0 && ann.length === nAnn, 'the ' + ann.length + ' annotations are the ones the compiler knows (the heading says ' + nAnn + ')' + list(annOff));
    const passes = [...lang.slice(lang.indexOf('**23 optimization pass names'), lang.indexOf('Write your own passes')).matchAll(/`([a-z_0-9-]+)`/g)].map((m) => m[1]).filter((p) => !['is_required'].includes(p));
    const uniq = [...new Set(passes)], pOff = uniq.filter((p) => /unknown pass/.test(cli(body(''), ['--passes', p]).out));
    check(uniq.length === 30 && pOff.length === 0, uniq.length + ' names of passes are taken by --passes' + list(pOff));
    const src = repo('examples', 'ember_cli.cpp') + repo('examples', 'ember_bundle.cpp');
    const sw = [...new Set([...blocks(lang).filter((b) => /^(CLI reference|Running scripts)/.test(b.name)).map((b) => b.text).join('').matchAll(/(--[a-z][a-z-]+)/g)].map((m) => m[1]))], sOff = sw.filter((s) => !src.includes('"' + s));
    check(sw.length > 15 && sOff.length === 0, sw.length + ' switches of the command line exist' + list(sOff));
    const link = cli('link "mod.em" as m;\nfn main() -> i64 { let v : i64 = m::do_thing(42); return v; }');
    check(/link 'mod\.em' rejected/.test(link.out), 'the link line parses (and asks for its module)');
  }

  {
    // what a game has and has not of the language
    const HAS = {
      structs: 'struct P { x: i64; y: i64; }\nglobal ps: P[3];\n' + inTick('for (i, p in ps) { num(p.x + i); } ps[1].x += 1;'), enums: 'enum Dir : i32 { Up, Down }\nglobal d: Dir = Dir::Up;\n' + inTick('d = Dir::Down; match (d) { Dir::Up => { num(1); }, Dir::Down => { num(2); } }'),
      'try': 'fn r() -> i64 { throw 42; }\n' + inTick('try { num(r()); } catch (e) { num(e); }'), 'defer': 'global v: i64 = 0;\n' + inTick('defer v += 1; num(v);'), lambdas: 'fn m(n: i64) -> i64 { let a = fn(x: i64) -> i64 { return x + n; }; return a(1); }\n' + inTick('num(m(2));'),
      namespaces: 'namespace a { fn f() -> i64 { return 3; } }\n' + inTick('num(a::f());'), constexpr: 'constexpr fn f(n: i64) -> i64 { return n * 2; }\nstatic_assert(f(2) == 4, "x");\n' + inTick('num(f(2));'), lists: inTick('let mut l: i64[..]; l.push(2); num(l[0]);'), maps: 'global m: map[string]i64;\n' + inTick('m["a"] = 1; num(m["a"]);'),
      f64: inTick('let x = 1.5; let y: f32 = 2.5f; if (x * 2.0 > 2.0) { cls(1); }'), 'switch': inTick('switch (frame() % 3) { case 0: { num(1); break; } default: { num(2); break; } }'),
    };
    const NOT = { 'f-strings': inTick('let s = f"{1}";'), 'string': inTick('let s: string = "a";'), 'new': 'struct N { v: i64; }\n' + inTick('let p: *N = new N { v: 3 };'), yield: 'fn g() -> i64 { yield 1; return 0; }\n' + inTick(''), link: 'link "a.em" as m;\n' + inTick(''), print: inTick('print_i64(3);'), array_: inTick('let a = array_new(1, 3);'), vec3: inTick('let a: vec3 = vec3_new(1.0f, 2.0f, 3.0f);') };
    const off = [];
    for (const [k, t] of Object.entries(HAS)) { const { g, errors } = await boot(t); if (errors.length) off.push(k + ': ' + errors[0]); else { g.step(); if (g.fault) off.push(k + ': ' + g.fault.message); } if (!lang.includes(k)) off.push('not named: ' + k); }
    for (const [k, t] of Object.entries(NOT)) { if (!(await boot(t)).errors.length) off.push(k + ' is there after all'); if (!lang.includes(k)) off.push('not named: ' + k); }
    const { g } = await boot(inTick('assert(1 < 0, "no way");')); g.step();
    if (!/assertion failed: no way/.test(g.fault.message)) off.push('assert');
    check(/## In a game for the Ember Pocket/.test(lang) && off.length === 0, 'the language in a game: ' + Object.keys(HAS).length + ' things are there and ' + Object.keys(NOT).length + ' are not, as the skill says' + list(off));
  }

  if (!process.env.SKILLS_DIR) {
    // CONTROL: the mistakes this test found when it was written, put back one by one into a copy: each must make it fail with its own line
    const OLD = [
      ['ember-console', 'Button bits: `0` Left, `1` Right, `2` Up, `3` Down,', 'Button bits: `0` Up, `1` Down, `2` Left, `3` Right,', /Button bits/],
      ['ember-console', 'lead saw 7 bass saw 9\n', 'lead saw 7 bass saw 9 pad triangle 6\n', /too many words on the line/],
      ['ember-console', 'slots 0..15, up to 128 KiB', 'slots 0..3, up to 128 KiB', /slots 0\.\.3/],
      ['ember-console', 'blob_save(sv[..], 0 + 16 * 16);', 'blob_save(sv[..], 0);', /big save of the skill/],
      ['ember-console', '(-1 = follow the backlight again', '(255 = follow the backlight again', /ranges of light/],
      ['ember-console', 't: 0..256, 256 = the target', 't: 0..255, 255 = the target', /ranges of light/],
      ['ember-console', 'rectb(x: i64, y: i64, w: i64, h: i64)', 'rectb(x: i64, y: i64, w: i64)', /rectb takes 4/],
      ['ember-console', '`abs_i64`, `min_i64`', '`absi_i64`, `min_i64`', /absi_i64/],
      ['ember-game-maker', '`expected parameter name`', '`no such words`', /the compiler says/],
      ['ember-game-maker', '`operator requires same-type operands`', '`operator is always fine`', /g = g \+ 1\.5|same-type/],
      ['ember-game-maker', '`shot(name)`', '`photo(name)`', /photo/],
      ...(CLI && fs.existsSync(CLI) ? [['ember-language', 'let arr : i64[8] = [0; 8];', 'let arr : i64[8] = 0;', /Slices \+ fixed arrays/], ['ember-language', '    defer close_it(1); ', '    defer { close_it(1); }', /Defer/], ['ember-language', '`peephole`', '`peepwhole`', /peepwhole/]] : []),
    ];
    const missed = [];
    const one = async ([name, now, old, says]) => {
      const d = fresh('control');
      for (const s of ['ember-console', 'ember-game-maker', 'ember-language']) {
        const text = skill(s);
        if (s === name && text.split(now).length < 2) missed.push('cannot be made: ' + now.slice(0, 40));
        write(path.join(d, s, 'SKILL.md'), s === name ? text.replace(now, () => old) : text);
      }
      const p = spawn(process.execPath, [__filename, REPO, CLI], { env: { ...process.env, SKILLS_DIR: d }, stdio: ['ignore', 'pipe', 'ignore'] });
      let out = '';
      p.stdout.on('data', (x) => { out += x; });
      const code = await new Promise((resolve) => p.on('close', resolve));
      if (code !== 1 || !out.split('\n').some((l) => l.startsWith('FAIL') && says.test(l))) missed.push(name + ': ' + old.slice(0, 50));
    };
    const queue = OLD.slice();
    await Promise.all([1, 2, 3, 4].map(async () => { while (queue.length) await one(queue.shift()); }));
    check(missed.length === 0, 'control: ' + OLD.length + ' mistakes put back into copies of the skills are each found' + list(missed));
  }

  await site.close();
  process.exit(finish('skill_samples_test'));
})().catch((e) => { console.log('skill_samples_test: FAIL ' + (e && e.stack || e)); process.exit(1); });
