/* EP.KeysCard: the card behind the ? on the handheld: which key is which button, drawn as little keys where they lie on the keyboard, one line for each way to hold one's hands.
 * It shows what THIS game reads (X and Y, the shoulders, the sticks only where the code asks for them), and the buttons of a gamepad instead when one is connected.
 *   usesOf(text) -> { bits: { 8: true, ... }, sticks: [left, right], unsure }      pure: what the code of a game reads
 *   place(v) -> [{ x, y, w, h, why }]      pure: where the card may lie, the best first: never outside the window, never over the picture of the game or the ? itself
 *   create(env) -> { draw(), layout() }    env: { card, keys (the KEYMAP of app.js), code() -> the game's text, pad() -> the gamepad or null, touch() -> only a finger, screen(), shell(), button(), floor(), safe() } */
(function () {
  'use strict';
  var EP = typeof window !== 'undefined' ? (window.EP = window.EP || {}) : {};

  // The code is read as text, not run: btn(8), btn(BTN_X) with `const BTN_X: i64 = 8;`, and a helper of the game's own whose first value goes on into btn().
  function usesOf(text) {
    var t = String(text || '').replace(/"(?:[^"\\\n]|\\.)*"/g, '""').replace(/\/\/[^\n]*/g, ''), named = {}, readers = { btn: 1, btnp: 1 }, m, r = { bits: {}, sticks: [false, false], unsure: false };
    var consts = /\bconst\s+(\w+)\s*(?::\s*\w+)?\s*=\s*(\d+)\s*;/g;
    while ((m = consts.exec(t))) named[m[1]] = +m[2];
    for (var round = 0, more = true; more && round < 4; round++) {
      more = false;
      var fns = /\bfn\s+(\w+)\s*\(\s*(\w+)\s*:/g;
      while ((m = fns.exec(t))) {
        var end = t.indexOf('\n}', m.index), one = t.indexOf('\n', m.index), line = t.slice(m.index, one < 0 ? t.length : one), body = /\}\s*$/.test(line) ? line : t.slice(m.index, end < 0 ? t.length : end);
        if (!readers[m[1]] && new RegExp('\\b(?:' + Object.keys(readers).join('|') + ')\\s*\\(\\s*' + m[2] + '\\b').test(body)) { readers[m[1]] = m[2]; more = true; }
      }
    }
    var inner = {}; Object.keys(readers).forEach(function (n) { if (readers[n] !== 1) inner[readers[n]] = true; });
    var calls = new RegExp('(\\bfn\\s+)?\\b(' + Object.keys(readers).join('|') + ')\\s*\\(\\s*([^,()]*)([,()])', 'g');
    while ((m = calls.exec(t))) {
      if (m[1]) continue;
      if (m[4] === '(') { r.unsure = true; continue; }
      m[3].split('?').slice(-1)[0].split(':').forEach(function (x) {                       // (b ? BTN_A : BTN_B reads both)
        var a = x.trim(), n = /^\d+$/.test(a) ? +a : Object.prototype.hasOwnProperty.call(named, a) ? named[a] : -1, loop = null;
        if (n >= 0) { r.bits[n] = true; return; }
        if (/^\w+$/.test(a)) { var all = t.slice(Math.max(0, m.index - 400), m.index).match(new RegExp('\\bfor\\s*\\(\\s*let\\s+mut\\s+' + a + '\\s*:\\s*\\w+\\s*=\\s*\\d+\\s*;\\s*' + a + '\\s*<\\s*\\w+', 'g')); loop = all && /=\s*(\d+)\s*;[^<]*<\s*(\w+)/.exec(all[all.length - 1]); }
        var to = loop ? (/^\d+$/.test(loop[2]) ? +loop[2] : named[loop[2]]) : 0;            // for (let mut b: i64 = 0; b < 8; ...) reads the first eight
        if (to > 0) { for (var i = +loop[1]; i < to && i < 20; i++) r.bits[i] = true; } else if (!inner[a]) r.unsure = true;
      });
    }
    if (!/\bfn\s+stick\s*\(/.test(t)) {
      var sticks = /\bstick\s*\(\s*(\w+)/g;
      while ((m = sticks.exec(t))) { var k = /^\d+$/.test(m[1]) ? +m[1] : named[m[1]]; if (k === 0 || k === 1) r.sticks[k] = true; else r.sticks = [true, true]; }
    }
    return r;
  }

  // v: { w, h (the window), safe: { l, t, r, b } (what a notch and a round corner take of it), floor (its lower edge, or the top of a bar there), screen, shell, button: { l, t, r, b } }
  function place(v) {
    var G = 8, safe = v.safe || { l: 0, t: 0, r: 0, b: 0 }, L = Math.max(G, safe.l), T = Math.max(G, safe.t), R = v.w - Math.max(G, safe.r), low = Math.min(v.floor - G, v.h - Math.max(G, safe.b)), s = v.screen, c = v.shell, mid = (v.button.t + v.button.b) / 2, all = [
      { why: 'beside the handheld', x: c.r + G, y: T, w: R - (c.r + G), h: low - T, from: mid },
      { why: 'under the picture', x: L, y: s.b + G, w: R - L, h: low - (s.b + G), to: v.button.r },
      { why: 'right of the picture', x: s.r + G, y: T, w: R - (s.r + G), h: low - T, from: mid },
      { why: 'left of the picture', x: L, y: T, w: s.l - G - L, h: low - T, from: mid },
      { why: 'over the picture', x: L, y: T, w: R - L, h: s.t - G - T, to: v.button.r }
    ];
    // the ? itself stays free, for the press that closes the card: a place it lies in becomes the parts above, below and beside it
    var b = { l: v.button.l - G, t: v.button.t - G, r: v.button.r + G, b: v.button.b + G }, parts = [];
    all.forEach(function (a) {
      if (b.l >= a.x + a.w || b.r <= a.x || b.t >= a.y + a.h || b.b <= a.y) { parts.push(a); return; }
      var part = function (x, y, w, h) { parts.push({ why: a.why, x: x, y: y, w: w, h: h, from: a.from, to: a.to }); };
      part(a.x, a.y, a.w, b.t - a.y); part(a.x, b.b, a.w, a.y + a.h - b.b); part(a.x, a.y, b.l - a.x, a.h); part(b.r, a.y, a.x + a.w - b.r, a.h);
    });
    // where nothing is left for it there, whole over the ? is better than half of it beside (Esc and a press beside it close it, too)
    return parts.concat(all.map(function (a) { return Object.assign({ covers: true }, a); })).filter(function (a) { return a.w >= 150 && a.h >= 60; });
  }

  function create(env) {
    var card = env.card, hands = card.querySelector('.km-hands'), row = card.querySelector('.km-row'), words = card.querySelector('.km-words'), mouse = card.querySelector('.km-mouse'), labels = null;
    function h(tag, cls, text) { var e = document.createElement(tag); if (cls) e.className = cls; if (text !== undefined) e.textContent = text; return e; }
    // what stands on the keys of this keyboard (a French one has Q where W A S D begins); a browser that does not say has the English ones
    if (navigator.keyboard && navigator.keyboard.getLayoutMap) navigator.keyboard.getLayoutMap().then(function (m) { labels = m; if (!card.hidden) draw(); }, function () { /* the English ones */ });
    var NAMES = { ArrowUp: '\u2191', ArrowDown: '\u2193', ArrowLeft: '\u2190', ArrowRight: '\u2192', Enter: 'Enter', ShiftLeft: 'Shift', Space: 'Space' }, BITS = ['', '', '', '', 'A', 'B', 'START', 'SELECT', 'X', 'Y', 'L1', 'R1', 'L2', 'R2', '', '', '', '', 'L3', 'R3'];
    function letter(code) { return NAMES[code] || (labels && labels.get(code) ? labels.get(code).toUpperCase() : code.replace(/^Key/, '')); }
    // one key: its cap and, under it, the button it is; at: [column, row]
    function key(code, at, says) {
      var k = h('span', 'km-key'), bit = env.keys[code], name = says !== undefined ? says : BITS[bit] || '';
      k.dataset.code = code; k.appendChild(h('kbd', '', letter(code))); k.appendChild(h('b', bit === 4 || bit === 5 ? 'is-ab' : '', name));
      if (at) { k.style.gridColumn = at[0]; k.style.gridRow = at[1]; }
      return k;
    }
    function cluster(list, caption) { var c = h('span', 'km-cluster'), g = h('span', 'km-grid'); list.forEach(function (k) { g.appendChild(k); }); c.appendChild(g); if (caption) c.appendChild(h('span', 'km-cap', caption)); return c; }
    function hand(name, parts) { var g = h('div', 'km-hand'); g.setAttribute('role', 'group'); g.setAttribute('aria-label', name); parts.forEach(function (p) { g.appendChild(p); }); hands.appendChild(g); }
    function item(keys, text) { var i = h('span', 'km-item'); keys.forEach(function (k, n) { if (n) i.appendChild(document.createTextNode('+')); i.appendChild(h('kbd', '', k)); }); i.appendChild(document.createTextNode(' ' + text)); row.appendChild(i); }

    function keyboard(u) {
      var has = function (b) { return !!u.bits[b]; }, xy = has(8) || has(9), two = u.sticks[1];
      var left = [key('KeyW', [2, 1], ''), key('KeyA', [1, 2], ''), key('KeyS', [2, 2], ''), key('KeyD', [3, 2], '')];
      [['KeyQ', 1, 1], ['KeyE', 3, 1], ['KeyR', 4, 1], ['KeyF', 4, 2], ['KeyG', 5, 2], ['KeyH', 6, 2]].forEach(function (k) { if (has(env.keys[k[0]])) left.push(key(k[0], [k[1], k[2]])); });
      var right = [key('KeyJ', [1, 2]), key('KeyK', [2, 2])]; if (xy) right.unshift(key('KeyU', [1, 1]), key('KeyI', [2, 1]));
      var arrows = [key('ArrowUp', [2, 1], ''), key('ArrowLeft', [1, 2], ''), key('ArrowDown', [2, 2], ''), key('ArrowRight', [3, 2], '')];
      var low = [key('KeyZ', [1, 2]), key('KeyX', [2, 2])]; if (xy) low.push(key('KeyC', [3, 2]), key('KeyV', [4, 2]));
      hand('W A S D and J K' + (xy ? ' U I' : ''), [cluster(left, u.sticks[0] ? 'left stick' : 'move'), cluster(right)]);
      hand('Arrows and Z X' + (xy ? ' C V' : ''), [cluster(low), cluster(arrows, two ? 'right stick' : 'move')]);
      item([NAMES.Enter], 'START'); item([NAMES.ShiftLeft], 'SELECT'); item([NAMES.Space], 'A'); item([letter('KeyM')], 'sound'); item([NAMES.ShiftLeft, NAMES.Enter], 'menu');
      words.textContent = 'A gamepad works too.' + (u.unsure && !xy ? ' The game may use more keys than these.' : '');
    }
    // the buttons of a gamepad lie as they do on every one: A below, B right, X left, Y above (a PlayStation has cross, circle, square and triangle there)
    function gamepad(p, u) {
      var sony = /054c|playstation|dualshock|dualsense|wireless controller/i.test(p.id || ''), nin = /057e|nintendo|switch|joy-con/i.test(p.id || ''), has = function (b) { return !!u.bits[b]; };
      var sign = sony ? ['\u2715', '\u25cb', '\u25a1', '\u25b3'] : nin ? ['B', 'A', 'Y', 'X'] : ['A', 'B', 'X', 'Y'], spot = [[2, 3], [3, 2], [1, 2], [2, 1]];
      var face = [4, 5, 8, 9].map(function (b, i) { if (i > 1 && !has(b)) return null; var k = h('span', 'km-key is-pad'); k.appendChild(h('kbd', '', sign[i])); k.appendChild(h('b', i < 2 ? 'is-ab' : '', BITS[b])); k.style.gridColumn = spot[i][0]; k.style.gridRow = spot[i][1]; return k; }).filter(Boolean);
      hand('Gamepad', [cluster(face)]);
      var say = ['D-pad or left stick: ' + (u.sticks[0] ? 'move, the stick finely' : 'move')]; if (u.sticks[1]) say.push('Right stick: look or aim'); var top = [10, 11, 12, 13].filter(has).map(function (b) { return BITS[b]; }).join(', '); if (top) say.push(top + ': the shoulders'); if (has(18)) say.push('Left stick pressed: L3'); if (has(19)) say.push('Right stick pressed: R3');
      var list = h('div', 'km-say'); say.forEach(function (s) { list.appendChild(h('span', '', s)); }); hands.lastChild.appendChild(list);
      var st = sony ? ['Options', 'Share'] : nin ? ['+', '-'] : ['Start', 'Select']; item([st[0]], 'START'); item([st[1]], 'SELECT'); item([st[1], st[0]], 'menu');
      words.textContent = 'Your gamepad is connected. The keys work as well.';
    }
    function draw() {
      var u = usesOf(env.code()), p = env.pad();
      hands.textContent = ''; row.textContent = ''; mouse.hidden = mouse.dataset.can !== '1' || !u.sticks[1] || !!p;
      if (p) gamepad(p, u);
      else if (env.touch()) words.textContent = 'The buttons on the handheld play. The speaker beside the ? is the sound. A gamepad works too.';
      else keyboard(u);
      hands.hidden = !hands.firstChild; row.hidden = !row.firstChild;
      layout();
    }
    function box(e) { var r = e.getBoundingClientRect(); return { l: r.left, t: r.top, r: r.right, b: r.bottom }; }
    // the first place where it is whole; else the one that shows the most of it, and it scrolls there
    function layout() {
      if (card.hidden) return;
      var w = document.documentElement.clientWidth, hh = window.innerHeight, b = box(env.button()), best = null, st = card.style;
      st.left = st.top = '0px'; st.maxWidth = st.maxHeight = ''; var zero = card.getBoundingClientRect();        // (a fixed box counts from a parent that is turned or moved, when there is one)
      place({ w: w, h: hh, safe: env.safe && env.safe(), floor: env.floor(), screen: box(env.screen()), shell: box(env.shell()), button: b }).some(function (a) {
        st.maxWidth = Math.floor(a.w) + 'px'; var cw = card.offsetWidth, ch = card.offsetHeight, whole = ch <= a.h && card.scrollWidth <= card.clientWidth + 1;
        var x = a.to !== undefined ? Math.max(a.x, Math.min(a.to - cw, a.x + a.w - cw)) : a.x, y = a.from !== undefined ? Math.max(a.y, Math.min(a.from - ch / 2, a.y + a.h - ch)) : a.y, got = { x: x, y: y, w: a.w, h: a.h, part: whole ? 1 : Math.min(1, a.h / ch) * 0.99, why: a.why };
        if (!best || got.part > best.part) best = got;
        return whole;
      });
      if (!best) return;
      st.maxWidth = Math.floor(best.w) + 'px'; st.maxHeight = Math.floor(best.h) + 'px'; st.left = Math.round(best.x - zero.left) + 'px'; st.top = Math.round(best.y - zero.top) + 'px'; card.dataset.place = best.why;
    }
    window.addEventListener('resize', layout);
    ['gamepadconnected', 'gamepaddisconnected'].forEach(function (n) { window.addEventListener(n, function () { if (!card.hidden) draw(); }); });
    return { draw: draw, layout: layout };
  }

  EP.KeysCard = { create: create, usesOf: usesOf, place: place };
  if (typeof module === 'object' && module && module.exports) module.exports = EP.KeysCard;
})();
