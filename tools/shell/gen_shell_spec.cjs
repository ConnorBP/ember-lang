#!/usr/bin/env node
/* Generates everything derived from console/shell/shell_spec.json (the Ember Pocket border, one spec for web and native):
     console/shell/shell_spec.inc              constexpr ints, palettes and struct arrays (namespace ember::shell::spec) for the C++
     web/console/embed.js                      the SHELL_SCREEN_SHARE constants line (only that line)
     web/console/phone_shell.js                the SHELL_RATIO line (only that line)
     console/tests/shell_layout_vectors.json   layouts, fit sweeps and hit maps from the JS oracle tools/shell/shell_layout.cjs
   usage: node tools/shell/gen_shell_spec.cjs [--check] [REPO_ROOT]
   --check writes nothing and exits 1 when an output is stale, or when web/console/console.css (the shell rules with the html.embed-shell
   overrides) no longer derives the spec geometry, the palettes, the screen share or the stored trigonometry.
   Every file read is normalised from CRLF to LF first. The output is ASCII with LF line ends. */
'use strict';
const fs = require('fs'), path = require('path');
const args = process.argv.slice(2);
const check = args.includes('--check');
const root = path.resolve(args.filter((a) => a !== '--check')[0] || path.join(__dirname, '..', '..'));
const rd = (rel) => fs.readFileSync(path.join(root, rel), 'utf8').replace(/\r\n/g, '\n');
const oracle = require('./shell_layout.cjs');

const spec = JSON.parse(rd('console/shell/shell_spec.json'));
const errors = [];
const need = (cond, msg) => { if (!cond) errors.push(msg); };

// ---------------------------------------------------------------- CSS derivation (--check, and before any write)
function parseCss(text) {
  const css = text.replace(/\/\*[\s\S]*?\*\//g, ''), rules = [];
  const re = /([^{}]+)\{([^{}]*)\}/g;
  let m;
  while ((m = re.exec(css))) {
    const decl = {};
    for (const d of m[2].split(';')) { const i = d.indexOf(':'); if (i > 0) decl[d.slice(0, i).trim()] = d.slice(i + 1).trim(); }
    rules.push({ items: m[1].split(',').map((s) => s.trim()), decl: decl });
  }
  return rules;
}
const cssRules = parseCss(rd('web/console/console.css'));
const rulesFor = (sel) => cssRules.filter((r) => r.items.includes(sel));
function cssProp(sel, prop, nth) {
  const rs = rulesFor(sel).filter((r) => prop in r.decl);
  const r = nth === undefined ? rs[rs.length - 1] : rs[nth];
  if (!r) { errors.push('console.css: no ' + prop + ' in ' + sel); return ''; }
  return r.decl[prop];
}
function uvals(str) {            // calc(var(--u) * N) literals of a value, in order, as cu
  const out = [], re = /calc\(var\(--u\) \* (-?[0-9]*\.?[0-9]+)\)/g;
  let m;
  while ((m = re.exec(str))) out.push(Math.round(parseFloat(m[1]) * 100));
  return out;
}
const U = (sel, prop, nth) => uvals(cssProp(sel, prop, nth));
const U1 = (sel, prop, nth) => U(sel, prop, nth)[0];
const pxOf = (str) => { const m = /(-?[0-9.]+)px/.exec(str); return m ? parseFloat(m[1]) * 25 : NaN; };   // the fixed CSS px, scaled as 1 px = 25 cu (u = 4)
const pct = (str, size) => Math.round(parseFloat(str) * size / 100);
const eq = (a, b, what) => need(JSON.stringify(a) === JSON.stringify(b), 'spec and console.css disagree on ' + what + ': ' + JSON.stringify(a) + ' vs ' + JSON.stringify(b));
const hexOf = (str) => { const m = /#([0-9a-fA-F]{6})\b/.exec(str); return m ? '#' + m[1].toLowerCase() : null; };
const alphaOf = (str, re) => { const m = re.exec(str); return m ? Math.round(parseFloat(m[1]) * 255) : NaN; };

function checkCss() {
  const E = 'html.embed-shell ';
  // body, bezel, stripe, well
  const rad = U('.shell', 'border-radius');
  eq(rad, spec.shell.radii, 'shell.radii (.shell)');
  eq(U('.shell-body', 'border-radius'), spec.shell.radii, 'shell.radii (.shell-body)');
  need(/linear-gradient\(180deg, var\(--body-hi\), var\(--body\)\)/.test(cssProp('.shell-body', 'background')) && spec.shell.gradient.join() === 'body_hi,body', 'shell gradient is body-hi to body');
  const pad = U('.shell-body', 'padding'), padL = pad[1];
  const padTop = U1(E + '.shell-body', 'padding-top'), padBot = U1(E + '.shell-body', 'padding-bottom');
  need(pad.length === 3, '.shell-body padding has 3 values');
  const bz = U('.bezel', 'padding'), bzr = U('.bezel', 'border-radius');
  const st = { h: U1('.stripe', 'height'), mb: U1('.stripe', 'margin-bottom'), gap: U1('.stripe', 'gap') };
  const wellW = 10000 - 2 * (padL + bz[1]);
  need(/160 \/ 144/.test(cssProp('.well', 'aspect-ratio')), '.well aspect ratio is 160 / 144');
  const wellH = wellW * 144 / 160;
  need(Number.isInteger(wellH), 'well height is a whole number of cu');
  const bezelBottom = padTop + bz[0] + st.h + st.mb + wellH + bz[2];
  eq(spec.web.screen_share, wellW / 10000, 'web.screen_share');
  eq(wellW, 7920, 'well width 7920');
  eq(spec.bezel.rect, [padL, padTop, 10000 - padL, bezelBottom], 'bezel.rect');
  eq(bzr, spec.bezel.radii, 'bezel.radii');
  eq(spec.handheld_crop_y, bezelBottom, 'handheld_crop_y');
  eq(spec.well.rect, [padL + bz[1], padTop + bz[0] + st.h + st.mb, 10000 - padL - bz[1], padTop + bz[0] + st.h + st.mb + wellH], 'well.rect');
  eq(spec.stripe.rect, [padL + bz[1], padTop + bz[0], 10000 - padL - bz[1], padTop + bz[0] + st.h], 'stripe.rect');
  eq(spec.stripe.gap, st.gap, 'stripe.gap');
  eq(spec.well.radius, pxOf(cssProp('.well', 'border-radius')), 'well.radius (4px)');
  eq(spec.stripe.led.d, pxOf(cssProp('.led', 'width')), 'stripe.led.d (6px)');
  eq(spec.stripe.lines.thick, pxOf(cssProp('.stripe-lines i', 'height')), 'stripe.lines.thick (2px)');
  eq(spec.stripe.lines.gap, pxOf(cssProp('.stripe-lines', 'gap')), 'stripe.lines.gap (3px)');
  eq(spec.stripe.lines.radius, pxOf(cssProp('.stripe-lines i', 'border-radius')), 'stripe.lines.radius (1px)');
  eq(spec.stripe.name[1].gap, U1(E + '.stripe-name', 'gap'), 'stripe.name gap');
  eq(spec.stripe.name[2].track, Math.round(0.22 * 220), 'POCKET tracking (.22em of 2.2u)');
  need(/800 max\(6px, calc\(var\(--u\) \* 2\.2\)\)\/1/.test(cssProp(E + '.stripe-name span', 'font')) && cssProp(E + '.stripe-name span', 'letter-spacing') === '.22em', 'POCKET font 2.2u, letter-spacing .22em');
  need(/italic 800 max\(10px, calc\(var\(--u\) \* 4\.6\)\)\/1/.test(cssProp(E + '.stripe-name b', 'font')), 'EMBER font 4.6u');
  // controls band and shell height
  const bandTop = bezelBottom + U1('.controls', 'margin-top'), bandH = U1(E + '.controls', 'height');
  eq(spec.controls_rect, [padL, bandTop, 10000 - padL, bandTop + bandH], 'controls_rect');
  eq(spec.shell.h, bandTop + bandH + padBot, 'shell.h');
  eq(spec.shell.w, 10000, 'shell.w');
  need(spec.shell.h / 10000 <= spec.web.fit_aspect, 'shell.h/10000 <= fit_aspect');
  // d-pad
  const dpS = U1('.dpad', 'width'), dpX = padL + U1('.dpad', 'left'), dpY = bandTop + U1(E + '.dpad', 'top');
  eq(U1('.dpad', 'height'), dpS, 'a square d-pad');
  eq(spec.dpad.rect, [dpX, dpY, dpX + dpS, dpY + dpS], 'dpad.rect');
  const lo = pct(cssProp('.dpad::before', 'top'), dpS);
  eq([spec.dpad.bar_lo, spec.dpad.bar_hi], [lo, dpS - lo], 'dpad bars');
  const hubLo = pct(cssProp('.dpad .hub', 'left'), dpS);
  eq(spec.dpad.hub, [dpX + dpS / 2, dpY + dpS / 2, (dpS - 2 * hubLo) / 2], 'dpad.hub');
  eq(spec.dpad.bar_radius, U1('.dpad::before', 'border-radius'), 'dpad.bar_radius');
  eq(spec.dpad.arm_radius, U1('.dpad .arm', 'border-radius'), 'dpad.arm_radius');
  eq(spec.dpad.shadow_dy, pxOf(/0 (\d+px)/.exec(cssProp('.dpad::before', 'box-shadow'))[1]), 'dpad.shadow_dy');
  eq([spec.dpad.arrow.len, spec.dpad.arrow.half, spec.dpad.arrow.shift], [U1('.dpad .arm::after', 'border'), U1('.dpad .arm::after', 'border'), Math.abs(U1('.dpad .arm-l::after', 'margin-left'))], 'dpad.arrow');
  // A and B
  const abD = U1('.abtn', 'width');
  eq(U1('.abtn', 'height'), abD, 'round A/B buttons');
  const btn = (id) => spec.buttons.find((b) => b.id === id);
  eq(btn('b').circle, [padL + U1('.btn-b', 'left') + abD / 2, bandTop + U1(E + '.btn-b', 'top') + abD / 2, abD / 2], 'buttons b.circle');
  eq(btn('a').circle, [padL + U1('.btn-a', 'left') + abD / 2, bandTop + U1(E + '.btn-a', 'top') + abD / 2, abD / 2], 'buttons a.circle');
  for (const b of spec.buttons) eq(b.shadow_dy, pxOf(/0 (\d+px)/.exec(cssProp('.abtn', 'box-shadow'))[1]), 'buttons ' + b.id + '.shadow_dy');
  // pills
  const pw = U1('.pill', 'width'), ph = U1('.pill', 'height');
  const rotOf = (str) => { const m = /rotate\((-?[0-9.]+)deg\)/.exec(str); return m ? parseFloat(m[1]) : NaN; };
  const trig = (deg, what, c, s) => {
    const r = deg * Math.PI / 180;
    need(Math.abs(c - Math.round(Math.cos(r) * 65536)) <= 1 && Math.abs(s - Math.round(Math.sin(r) * 65536)) <= 1, what + ': cos_q16/sin_q16 are not within 1 of the trigonometry of ' + deg + ' degrees');
  };
  const lblTop = parseFloat(cssProp('.pill span', 'top')) / 100;
  need(/800 calc\(var\(--u\) \* 2\.2\)\/1/.test(cssProp('.pill span', 'font')), '.pill span font is 2.2u / 1');
  const lblY = Math.round(ph * lblTop - ph / 2 + 220 / 2);
  for (const p of spec.pills) {
    const sel = E + '.pill-' + p.id;
    eq(p.c, [padL + U1(sel, 'left') + pw / 2, bandTop + U1(sel, 'top') + ph / 2], 'pills ' + p.id + '.c');
    eq(p.half, [pw / 2, ph / 2], 'pills ' + p.id + '.half');
    eq(p.rot_deg, rotOf(cssProp('.pill', 'transform')), 'pills ' + p.id + '.rot_deg');
    trig(p.rot_deg, 'pills ' + p.id, p.cos_q16, p.sin_q16);
    eq(p.label_at, [0, lblY], 'pills ' + p.id + '.label_at');
    eq(p.label_track, Math.round(0.12 * 220), 'pills ' + p.id + '.label_track (.12em of 2.2u)');
    need(cssProp('.pill span', 'letter-spacing') === '.12em', '.pill span letter-spacing is .12em');
    eq(p.hit_pad, [Math.abs(U(E + '.pill::after', 'inset')[1]), Math.abs(U(E + '.pill::after', 'inset')[0])], 'pills ' + p.id + '.hit_pad');
    eq(p.shadow_dy, pxOf(/0 (\d+px)/.exec(cssProp('.pill', 'box-shadow'))[1]), 'pills ' + p.id + '.shadow_dy');
  }
  // grille
  const gap = U1('.grille', 'gap'), sw = U1('.grille i', 'width'), sh = U1(E + '.grille i', 'height');
  const gw = 6 * sw + 5 * gap, gr = 10000 - padL - U1(E + '.grille', 'right'), gb = bandTop + bandH - U1(E + '.grille', 'bottom');
  eq(spec.grille.c, [gr - gw / 2, gb - sh / 2], 'grille.c');
  eq(spec.grille.slot_half, [sw / 2, sh / 2], 'grille.slot_half');
  eq(spec.grille.slot_x, [0, 1, 2, 3, 4, 5].map((i) => Math.round((i - 2.5) * (sw + gap))), 'grille.slot_x');
  eq(spec.grille.rot_deg, rotOf(cssProp('.grille', 'transform')), 'grille.rot_deg');
  trig(spec.grille.rot_deg, 'grille', spec.grille.cos_q16, spec.grille.sin_q16);
  // palettes: :root (light), the dark media block's :root, and the two explicit blocks
  const keys = { page: '--page', body: '--body', body_hi: '--body-hi', bezel: '--bezel', ink: '--ink', sub: '--sub', dpad: '--dpad', ab: '--ab', pill: '--pill',
                 led_on: '--led-on', led_off: '--led-off', stripe_1: '--stripe-1', stripe_2: '--stripe-2', label: '--label' };
  const roots = rulesFor(':root');
  need(roots.length >= 2, 'console.css has the light :root block and the dark media block');
  const blocks = { light: [roots[0], rulesFor(':root[data-theme=light]')[0]], dark: [roots[1], rulesFor(':root[data-theme=dark]')[0]] };
  for (const name of ['light', 'dark']) {
    for (const blk of blocks[name]) {
      if (!blk) { errors.push('console.css: a ' + name + ' palette block is missing'); continue; }
      for (const k of Object.keys(keys)) need(hexOf(blk.decl[keys[k]] || '') === spec.palettes[name][k], 'palette ' + name + '.' + k + ' = ' + spec.palettes[name][k] + ' but console.css has ' + (blk.decl[keys[k]] || 'nothing'));
    }
  }
  eq(Object.keys(spec.palettes.dark), Object.keys(keys), 'palette keys');
  // fixed colours and alphas
  need(hexOf(cssProp('.well', 'background')) === spec.fixed_colors.well, 'fixed_colors.well is the .well background');
  need(spec.fixed_colors.bare === spec.fixed_colors.well, 'fixed_colors.bare equals the well colour (the bare embed page)');
  need(hexOf(cssProp(E + '.stripe-name b', 'color')) === spec.fixed_colors.name_hi, 'fixed_colors.name_hi is the EMBER colour');
  need(hexOf(cssProp('.dpad .arm-l::after', 'border-right-color')) === spec.fixed_colors.arrow, 'fixed_colors.arrow is the arrow colour');
  eq(spec.alpha.shadow, alphaOf(cssProp('.pill', 'box-shadow'), /rgba\(0,0,0,([0-9.]+)\)/), 'alpha.shadow');
  eq(spec.alpha.hub, alphaOf(cssProp('.dpad .hub', 'background'), /rgba\(0,0,0,([0-9.]+)\)/), 'alpha.hub');
  eq(spec.alpha.arrow, alphaOf('x' + parseFloat(cssProp('.dpad .arm::after', 'opacity')).toString(), /x([0-9.]+)/), 'alpha.arrow');
  eq(spec.alpha.ab_text, alphaOf(cssProp('.abtn', 'color'), /rgba\(255,255,255,([0-9.]+)\)/), 'alpha.ab_text');
  eq(spec.alpha.grille, alphaOf('x' + parseFloat(cssProp('.grille i', 'opacity')).toString(), /x([0-9.]+)/), 'alpha.grille');
  eq(spec.alpha.arm_down, alphaOf(cssProp('.dpad.dn-l .arm-l', 'background'), /rgba\(255,255,255,([0-9.]+)\)/), 'alpha.arm_down');
  eq(spec.press.dy, pxOf(/translateY\((\d+px)\)/.exec(cssProp('.abtn.down', 'transform'))[1]), 'press.dy');
  eq(spec.press.mul, Math.floor(256 * parseFloat(/brightness\(([0-9.]+)\)/.exec(cssProp('.controls .down', 'filter'))[1])), 'press.mul');
  // the web block against the constants it feeds
  eq(spec.web.fit_aspect, 1.33, 'web.fit_aspect');
}

// ---------------------------------------------------------------- outputs
const ascii = (s, what) => { if (/[^\x09\x0a\x20-\x7e]/.test(s)) errors.push(what + ' is not ASCII'); return s; };

const pascal = (s) => s.split('_').map((w) => w.charAt(0).toUpperCase() + w.slice(1)).join('');
const palKeys = Object.keys(spec.palettes.dark), fixedKeys = Object.keys(spec.fixed_colors);
const colorKeys = palKeys.concat(fixedKeys);
const isColorField = (k) => k === 'color' || /_color$/.test(k) || k === 'text_color';
const colRef = (v) => { if (!colorKeys.includes(v)) { errors.push('unknown colour ' + v); return 'Col::Page'; } return 'Col::' + pascal(v); };
const cstr = (s) => '"' + String(s).replace(/\\/g, '\\\\').replace(/"/g, '\\"') + '"';
const intv = (n, what) => { if (!Number.isInteger(n)) errors.push(what + ' is not an integer: ' + n); return String(n); };
const hex6 = (h) => '0x' + h.slice(1).toUpperCase();

function genInc() {
  const o = [];
  o.push('// Generated by tools/shell/gen_shell_spec.cjs from console/shell/shell_spec.json (version ' + spec.version + '). Do not edit.');
  o.push('// cu = 1/100 u, u = shell width / 100; absolute shell coordinates, origin top-left, y down; rects are x0,y0,x1,y1; radii TL,TR,BR,BL; circles cx,cy,r.');
  o.push('#pragma once');
  o.push('#include <cstdint>');
  o.push('');
  o.push('namespace ember::shell::spec {');
  o.push('');
  o.push('constexpr int kVersion = ' + spec.version + ';');
  o.push('constexpr double kScreenShare = ' + spec.web.screen_share + ';');
  o.push('constexpr double kFitAspect = ' + spec.web.fit_aspect + ';');
  o.push('constexpr int kMarginPx = ' + intv(spec.web.margin_px, 'web.margin_px') + ';');
  o.push('constexpr int kMinScreenW = ' + intv(spec.web.min_screen_w, 'web.min_screen_w') + ';');
  o.push('');
  o.push('enum class Col : uint8_t {');
  o.push('  ' + colorKeys.map(pascal).join(', '));
  o.push('};');
  o.push('struct Palette {');
  o.push('  ' + palKeys.map((k) => 'uint32_t ' + k + ';').join(' '));
  o.push('};');
  for (const name of ['dark', 'light']) o.push('constexpr Palette kPalette' + pascal(name) + '{' + palKeys.map((k) => hex6(spec.palettes[name][k])).join(', ') + '};');
  for (const k of fixedKeys) o.push('constexpr uint32_t kFixed' + pascal(k) + ' = ' + hex6(spec.fixed_colors[k]) + ';');
  o.push('constexpr uint32_t color(const Palette& p, Col c) {');
  o.push('  switch (c) {');
  for (const k of palKeys) o.push('    case Col::' + pascal(k) + ': return p.' + k + ';');
  for (const k of fixedKeys) o.push('    case Col::' + pascal(k) + ': return kFixed' + pascal(k) + ';');
  o.push('  }');
  o.push('  return 0;');
  o.push('}');
  o.push('');
  for (const k of Object.keys(spec.alpha)) o.push('constexpr int kAlpha' + pascal(k) + ' = ' + intv(spec.alpha[k], 'alpha.' + k) + ';');
  o.push('constexpr int kPressDy = ' + spec.press.dy + ';');
  o.push('constexpr int kPressMul = ' + spec.press.mul + ';');
  o.push('');

  const done = { format: 1, version: 1, _doc: 1, _omitted: 1, web: 1, palettes: 1, fixed_colors: 1, alpha: 1, press: 1, buttons: 1, pills: 1, hit_order: 1 };
  const flat = (prefix, obj) => {
    for (const k of Object.keys(obj)) {
      const v = obj[k], name = prefix + pascal(k), where = name;
      if (prefix === 'k' && done[k]) continue;
      if (where === 'kStripeName' || where === 'kNativeOnlyHintLabels') continue;
      if (typeof v === 'number') o.push('constexpr int ' + name + ' = ' + intv(v, where) + ';');
      else if (typeof v === 'string') {
        if (k === 'alpha') o.push('constexpr int ' + name + ' = ' + spec.alpha[v] + ';');
        else if (isColorField(k)) o.push('constexpr Col ' + name + ' = ' + colRef(v) + ';');
        else o.push('constexpr const char* ' + name + ' = ' + cstr(v) + ';');
      } else if (Array.isArray(v) && v.every((e) => typeof e === 'number')) o.push('constexpr int ' + name + '[' + v.length + '] = {' + v.map((e) => intv(e, where)).join(', ') + '};');
      else if (Array.isArray(v) && v.every((e) => typeof e === 'string')) o.push('constexpr Col ' + name + '[' + v.length + '] = {' + v.map(colRef).join(', ') + '};');
      else if (v && typeof v === 'object' && !Array.isArray(v)) flat(name, v);
      else errors.push('shell_spec.json: cannot emit ' + where);
    }
  };
  flat('k', spec);
  o.push('');
  o.push('struct Button { const char* id; int bit; int cx, cy, r; Col color; const char* text; int cap; int shadow_dy; };');
  o.push('constexpr Button kButtons[' + spec.buttons.length + '] = {');
  for (const b of spec.buttons) o.push('  {' + [cstr(b.id), b.bit, b.circle.join(', '), colRef(b.color), cstr(b.text), b.cap, b.shadow_dy].join(', ') + '},');
  o.push('};');
  o.push('struct Pill { const char* id; int bit; int cx, cy, hx, hy; int rot_deg, cos_q16, sin_q16; Col color; const char* label; int label_dx, label_dy, label_cap, label_track; Col label_color; int hit_pad_x, hit_pad_y; int shadow_dy; };');
  o.push('constexpr Pill kPills[' + spec.pills.length + '] = {');
  for (const p of spec.pills) o.push('  {' + [cstr(p.id), p.bit, p.c.join(', '), p.half.join(', '), p.rot_deg, p.cos_q16, p.sin_q16, colRef(p.color), cstr(p.label), p.label_at.join(', '), p.label_cap, p.label_track, colRef(p.label_color), p.hit_pad.join(', '), p.shadow_dy].join(', ') + '},');
  o.push('};');
  o.push('struct NameItem { const char* text; int cap; Col color; int track; int gap; };   // text == nullptr: a gap of `gap` cu');
  o.push('constexpr NameItem kStripeName[' + spec.stripe.name.length + '] = {');
  for (const n of spec.stripe.name) o.push('  {' + (n.text ? [cstr(n.text), n.cap, colRef(n.color), n.track, 0] : ['nullptr', 0, 'Col::Page', 0, n.gap]).join(', ') + '},');
  o.push('};');
  o.push('struct HintLabel { const char* target; const char* text; bool pill_local; int x, y; int cap; Col color; int alpha; };   // alpha 255 when none');
  o.push('constexpr HintLabel kHintLabels[' + spec.native_only.hint_labels.length + '] = {');
  for (const h of spec.native_only.hint_labels) {
    const at = h.at || h.pill_local;
    o.push('  {' + [cstr(h.for), cstr(h.text), h.at ? 'false' : 'true', at.join(', '), h.cap, colRef(h.color), h.alpha ? spec.alpha[h.alpha] : 255].join(', ') + '},');
  }
  o.push('};');
  o.push('constexpr const char* kHitOrder[' + spec.hit_order.length + '] = {' + spec.hit_order.map(cstr).join(', ') + '};');
  o.push('');
  o.push('}  // namespace ember::shell::spec');
  return ascii(o.join('\n') + '\n', 'shell_spec.inc');
}

const sw = spec.web;
const EMBED_LINE = '  const SHELL_SCREEN_SHARE = ' + sw.screen_share + ', SHELL_ASPECT = ' + sw.fit_aspect + ', SHELL_MARGIN = ' + sw.margin_px +
                   ', SHELL_MIN_SCREEN_W = ' + sw.min_screen_w + ';   // generated from console/shell/shell_spec.json (tools/shell/gen_shell_spec.cjs)';
const PHONE_LINE = '    SHELL_RATIO: ' + sw.page_shell_ratio + ',          // generated from console/shell/shell_spec.json (tools/shell/gen_shell_spec.cjs): shell height over width, measured at 288 to 418 px wide';

function replaceLine(text, re, line, what) {
  if (!re.test(text)) { errors.push(what + ': the line to rewrite was not found'); return text; }
  return text.replace(re, () => line);
}

function genVectors() {
  const Embed = require(path.join(root, 'web', 'console', 'embed.js'));
  const lay = (b, w, h, fit) => oracle.layout(spec, Embed, b, w, h, fit);
  const row = (L) => ({ border: L.border, w: L.w, h: L.h, fit: L.fit, mode: L.mode, cells: L.cells,
    screen: [L.screen.x, L.screen.y, L.screen.w, L.screen.h], shell: [L.shell.x, L.shell.y, L.shell.w], crop_y: L.crop_y, stripe: L.stripe,
    web: [L.web.cells, L.web.screenW, L.web.shellW], controls: [L.controls.x0, L.controls.y0, L.controls.x1, L.controls.y1] });
  const cases = [];
  for (const [w, h] of [[640, 480], [720, 720], [480, 320], [854, 480], [1280, 720], [1920, 1080], [160, 144], [300, 200]]) cases.push(['handheld', w, h, 0]);
  cases.push(['handheld', 640, 480, 1]);
  for (const [w, h] of [[1080, 1920], [1179, 2556], [720, 720], [1920, 1080], [430, 564], [429, 564], [640, 480], [228, 296], [100, 100], [632, 833], [1036, 1370], [1366, 768], [2560, 1440], [390, 844], [1170, 2532]]) cases.push(['full', w, h, 0]);
  cases.push(['full', 1080, 1920, 1]);
  for (const [w, h] of [[1, 1], [0, 0], [159, 143], [161, 145], [641, 481], [1081, 1921]]) { cases.push(['handheld', w, h, 0]); cases.push(['full', w, h, 0]); }
  const layouts = cases.map((c) => row(lay(c[0], c[1], c[2], c[3])));
  const digit = (w, h) => { const p = Embed.plan('game', w, h, 1, true); return p.shell ? p.screenW / 160 : 0; };
  const sweeps = [];
  for (const h of [296, 564, 833, 1102, 1370, 1920]) { let s = ''; for (let w = 160; w <= 1400; w++) s += digit(w, h); sweeps.push({ h: h, w0: 160, w1: 1400, cells: s }); }
  for (const w of [430, 632, 1036, 1080]) { let s = ''; for (let h = 200; h <= 2600; h++) s += digit(w, h); sweeps.push({ w: w, h0: 200, h1: 2600, cells: s }); }
  for (const s of sweeps) need(/^[0-9]+$/.test(s.cells), 'sweep digits are single digits');
  const hits = [];
  for (const [w, h, stride] of [[1080, 1920, 3], [720, 720, 1], [1179, 2556, 4]]) {
    const L = lay('full', w, h, 0), c = L.controls;
    const x0 = c.x0 - 4, y0 = c.y0 - 4, x1 = c.x1 + 4, y1 = c.y1 + 4, rows = [];
    for (let y = y0; y < y1; y += stride) {
      let s = '';
      for (let x = x0; x < x1; x += stride) {
        const t = oracle.hitTarget(spec, L, x, y);
        s += t === 'none' ? '.' : t === 'dpad' ? String.fromCharCode(97 + oracle.targetBits(spec, L, t, x, y)) :
             { a: 'A', b: 'B', start: 'S', select: 'E', menu: 'M', hints: 'H' }[t];
      }
      rows.push(s);
    }
    hits.push({ w: w, h: h, x0: x0, y0: y0, x1: x1, y1: y1, stride: stride, rows: rows });
  }
  const o = ['{'];
  o.push('"_doc": "Generated by tools/shell/gen_shell_spec.cjs from console/shell/shell_spec.json and tools/shell/shell_layout.cjs; do not edit. crop_y -1 = none. hits: pixel-centre samples, x0..x1 and y0..y1 exclusive; . none, a..p d-pad bits 0..15, A B S(tart) E(select) M(enu) H(ints).",');
  o.push('"version": ' + spec.version + ',');
  o.push('"layouts": [');
  o.push(layouts.map((r) => JSON.stringify(r)).join(',\n'));
  o.push('],');
  o.push('"sweeps": [');
  o.push(sweeps.map((r) => JSON.stringify(r)).join(',\n'));
  o.push('],');
  o.push('"hits": [');
  o.push(hits.map((r) => '{' + Object.keys(r).filter((k) => k !== 'rows').map((k) => '"' + k + '": ' + r[k]).join(', ') + ', "rows": [\n' + r.rows.map((s) => JSON.stringify(s)).join(',\n') + '\n]}').join(',\n'));
  o.push(']');
  o.push('}');
  return ascii(o.join('\n') + '\n', 'shell_layout_vectors.json');
}

// ---------------------------------------------------------------- run
checkCss();
const outputs = {};
outputs['console/shell/shell_spec.inc'] = genInc();
outputs['web/console/embed.js'] = replaceLine(rd('web/console/embed.js'), /^\s*const SHELL_SCREEN_SHARE = .*$/m, EMBED_LINE, 'web/console/embed.js');
outputs['web/console/phone_shell.js'] = replaceLine(rd('web/console/phone_shell.js'), /^\s*SHELL_RATIO: [0-9.]+,.*$/m, PHONE_LINE, 'web/console/phone_shell.js');
outputs['console/tests/shell_layout_vectors.json'] = genVectors();

if (errors.length) { for (const e of errors) console.error('gen_shell_spec: ' + e); process.exit(1); }
let bad = 0;
for (const rel of Object.keys(outputs)) {
  const f = path.join(root, rel);
  const have = fs.existsSync(f) ? fs.readFileSync(f, 'utf8').replace(/\r\n/g, '\n') : null;
  if (have === outputs[rel]) continue;
  if (check) { console.error(rel + ' is stale: run node tools/shell/gen_shell_spec.cjs'); bad++; }
  else { fs.writeFileSync(f, outputs[rel]); console.log('wrote ' + rel); }
}
process.exit(bad ? 1 : 0);
