/* page_sign.js: the sign on the console's own screen while a game is on its way. It stands in the head of index.html and draws before anything else is there: the game's
 * picture, its title, who made it, LOADING and one bar for everything that has to come (the program, the Market's list, the game). In the console's letters and colours, on a
 * picture of 160 x 144 that lies exactly where the game's will be, so the game begins in its place.
 *
 * A link to a game (?market_cart=, ?cart=) is taken up here at once: the list, the picture and the game are asked for while the program is still coming, and app.js gets the
 * answers from take(). The Market checks them as ever (cart_market.js); nothing is trusted here but the words and the picture on the sign.
 *
 *   EP.Sign.show({ title, by, slug, size, picture })   a game that is asked for later (Play in the Market): its own sign, its own bar
 *   EP.Sign.part(name, got, all)    what has come: 'program', 'list', 'game'; the bar only goes up
 *   EP.Sign.fail(words, [[id, label], ...]) -> Promise<id>    what went wrong, and what can be done, on the same screen (A and B press the first and the second)
 *   EP.Sign.take(url)               the early answer to this address, once, as a promise of a Response; null when there is none
 *   EP.Sign.blind()                 nothing tells how far it is from here on: the bar goes on by time
 *   EP.Sign.end()                   the game is there (or another one was opened: a question that is still open answers '')
 * ASCII only. */
(function () {
  'use strict';
  var EP = window.EP = window.EP || {};
  var RGB = ['#0b0e14', '#151b27', '#212a3a', '#323e53', '#4b5a70', '#71819a', '#a5b2c4', '#dde5ee', '#3e1316', '#8e1d19', '#d4401c', '#f47b1b', '#ffb53d', '#ffe38b', '#fff8e7', '#4b9bc9'];
  // the console's font (console/core/console_font.inc, 95 letters of 3 x 5, four digits each; page_sign_test.cjs compares them)
  var FONT = '000024825a005f7d3c9e52a52aab2400149144940aa805d0001401c0000212a47b6f2c9762a7628e5bc9798e39ef72927bef7bce0410041415110e38445462822be32bed6bae39236b6e79a779a4396b5bed7497126a5bad49275fed6b6d2b6a6ba42b736bad388e74925b6f5b6a5bfd5aad5a9272a769264889324b2a00000744002bed6bae39236b6e79a779a4396b5bed7497126a5bad49275fed6b6d2b6a6ba42b736bad388e74925b6f5b6a5bfd5aad5a9272a73593249264d609c8';
  var SPARK = ['..dd..', '.dccd.', 'dceecd', 'dceecd', '.dccd.', '..dd..'];      // the picture of a game that has none yet
  var PROGRAM = 1600000, LIST = 8000, PACKED = 0.28, SLOW = 8000, GUESS = 200000, ASKED = 250000;      // bytes on the way: the console and its page, the list; a game's text comes packed to about a quarter
  var q = new URLSearchParams(location.search), framed = /[?&]embed(=(1|true|yes|on))?(&|$)/i.test(location.search), SLUG = /^[a-z][a-z0-9_-]{0,31}$/;
  var asked = { market: q.get('market_cart') || '', cart: (q.get('cart') || '').toLowerCase() };
  var slug = SLUG.test(asked.market) ? asked.market : SLUG.test(asked.cart) && asked.cart !== 'launcher' ? asked.cart : '';
  var early = {}, s = null, canvas = null, at = null, timer = 0, named = null;

  function plain(text) { return String(text || '').replace(/[^\x20-\x7e]/g, '?').toUpperCase(); }
  function fromSlug(x) { return x.replace(/[_-]+/g, ' ').replace(/\b[a-z]/g, function (l) { return l.toUpperCase(); }); }

  // ---- drawing ----
  function text(c, str, x, y, colour, big) {
    c.fillStyle = RGB[colour];
    for (var i = 0; i < str.length; i++) {
      var g = parseInt(FONT.substr((str.charCodeAt(i) - 32) * 4, 4), 16) || 0;
      for (var b = 0; b < 15; b++) if (g >> (14 - b) & 1) c.fillRect(x + (i * 4 + b % 3) * big, y + (b / 3 | 0) * big, big, big);
    }
  }
  function middle(c, str, y, colour, big) { text(c, str, Math.round(80 - (str.length * 4 - 1) * big / 2), y, colour, big); }
  function sentences(str) {                                    // each on a line of its own, when they are short
    var out = [];
    (str.match(/[^.?!]+[.?!]*/g) || []).forEach(function (one) { out = out.concat(lines(one.trim(), 38)); });
    return out;
  }
  function lines(str, most) {
    var out = [''];
    str.split(' ').forEach(function (w) { var l = out[out.length - 1]; if (!l) out[out.length - 1] = w.slice(0, most); else if ((l + ' ' + w).length <= most) out[out.length - 1] = l + ' ' + w; else out.push(w.slice(0, most)); });
    return out;
  }
  function draw(now) {
    var c = canvas.getContext('2d'), failed = !!s.failed, top = failed ? 8 : 20, i, j;
    c.fillStyle = RGB[1]; c.fillRect(0, 0, 160, 144);
    c.fillStyle = RGB[3]; c.fillRect(54, top - 2, 52, 52); c.fillStyle = RGB[0]; c.fillRect(56, top, 48, 48);
    c.imageSmoothingEnabled = false;
    if (s.face) c.drawImage(s.face, 56, top, 48, 48);
    else for (i = 0; i < 6; i++) for (j = 0; j < 6; j++) if (SPARK[i][j] !== '.') { c.fillStyle = RGB[parseInt(SPARK[i][j], 16)]; c.fillRect(62 + j * 6, top + 6 + i * 6, 6, 6); }
    var t = plain(s.title), y = top + 56;
    if (t.length <= 19) { middle(c, t, y, 13, 2); y += 15; } else lines(t, 38).slice(0, 2).forEach(function (l) { middle(c, l, y, 13, 1); y += 8; });
    if (s.by && !failed) { middle(c, plain('by ' + s.by).slice(0, 38), y, 6, 1); }
    if (failed) {
      y += 1; sentences(plain(s.failed.words)).slice(0, 2).forEach(function (l) { middle(c, l, y, 7, 1); y += 8; });
      s.failed.buttons.forEach(function (b, k) { var by = 102 + k * 21; c.fillStyle = RGB[k ? 3 : 10]; c.fillRect(22, by, 116, 17); c.fillStyle = RGB[k ? 5 : 12]; c.fillRect(22, by, 116, 1); middle(c, (k ? 'B  ' : 'A  ') + plain(b[1]), by + 6, 14, 1); });
      return;
    }
    middle(c, 'LOADING', 108, 12, 1);
    c.fillStyle = RGB[3]; c.fillRect(23, 117, 114, 9); c.fillStyle = RGB[0]; c.fillRect(24, 118, 112, 7);
    var w = Math.round(112 * s.shown); c.fillStyle = RGB[11]; c.fillRect(24, 118, w, 7); c.fillStyle = RGB[12]; c.fillRect(24, 118, w, 2);
    if (w > 6 && !s.still) { var run = (now / 9 | 0) % (w + 30) - 8; c.fillStyle = RGB[13]; c.fillRect(24 + Math.max(0, run), 118, Math.max(0, Math.min(8, w - run, 8 + run)), 7); }      // a light runs along: it is at work, also when nothing new has come
    if (now - s.since > SLOW) middle(c, s.all ? 'STARTING THE GAME' : 'SLOW CONNECTION, STILL COMING', 132, 6, 1);
  }

  // ---- how far ----
  function part(name, got, all) { if (s && s.parts[name]) { if (all > 0) s.parts[name].all = all; s.parts[name].got = Math.max(s.parts[name].got, got); } }
  // The program's own files tell only when they are whole. Between, what comes is taken at the best speed seen so far, over the whole time: a small file that is done meanwhile
  // must not set it back. It may take longer than PROGRAM says: then slower and slower, and never at a stand.
  function program(now) {
    var got = 0, last = 0, x;
    performance.getEntriesByType('resource').forEach(function (e) { if (e.responseEnd > 0 && e.name.indexOf('/api/') < 0) { got += e.encodedBodySize || 0; last = Math.max(last, e.responseEnd); } });
    if (last > 800) s.speed = Math.max(s.speed || 0, got / last);
    x = Math.max(got, (s.speed || 0) * now) / PROGRAM;
    part('program', PROGRAM * (x < 0.7 ? x : 0.7 + 0.29 * (1 - Math.exp((0.7 - x) / 0.5))));
  }
  // Each part has its share of the bar: its bytes, and for what is asked of the Market also the time an answer takes (ASKED, as if it were bytes), for a small game is waited for
  // as long as a large one. A program that was here already (a second visit) took no time and gets a small share, or the bar would stand at the end while the Market is awaited.
  // A part nobody has heard of yet moves on by time, up to half of its share.
  function share(k, p, now) {
    if (k === 'program') { if (p.got >= p.all && !p.came) p.came = now - s.since; return PROGRAM * Math.min(1, (p.came || now - s.since) / 2500) + 20000; }
    return p.weight(p) + ASKED;
  }
  function far(now) {
    var got = 0, all = 0, whole = true;
    Object.keys(s.parts).forEach(function (k) {
      var p = s.parts[k], w = share(k, p, now), f = Math.min(p.got / p.all, 1);
      if (k !== 'program' && !p.got && (k !== 'game' || !s.parts.list || s.parts.list.got >= s.parts.list.all)) { p.from = p.from || now; f = 0.5 * (1 - Math.exp((p.from - now) / 4000)); }
      p.far = f = Math.max(f, p.far || 0);
      got += f * w; all += w; if (p.got < p.all) whole = false;
    });
    s.all = whole;
    return all ? got / all * 0.94 : 0;
  }
  function box() { return document.getElementById('ovLoading'); }
  // Where the game's picture will be: whole pixels of the device to a pixel of the console (render.js). It is asked when the browser has laid out the page by itself (ResizeObserver),
  // and not at every turn: the question makes the browser lay out everything at once, and while the page's scripts are still being read that stopped the whole page for good now and
  // then (Chromium 135 on Linux: the layout waited for a font, the font for a thread, and every thread for the page).
  function place(o) {
    var r = o.getBoundingClientRect(), d = window.devicePixelRatio || 1, n = Math.max(1, Math.floor(Math.min(r.width * d / 160, r.height * d / 144) + 0.01)), w = 160 * n / d + 'px';
    if (o.hidden || !r.width) return;
    if (canvas.style.width !== w) { canvas.style.width = w; canvas.style.height = 144 * n / d + 'px'; }
  }
  function turn() {
    var o = box(), now = performance.now();
    if (!o || !s) return;
    if (!canvas) {
      canvas = document.createElement('canvas'); canvas.width = 160; canvas.height = 144; canvas.className = 'ov-sign'; canvas.setAttribute('aria-hidden', 'true');
      var frame = document.createElement('div'); frame.className = 'ov-frame'; frame.appendChild(canvas);
      o.textContent = 'LOADING'; o.classList.add('has-sign'); at = document.createElement('span'); o.appendChild(at); o.appendChild(frame);
      if (window.ResizeObserver) new window.ResizeObserver(function () { place(o); }).observe(o);
    }
    if (o.hidden) return;
    if (s.parts.program) program(now);
    s.to = Math.max(s.to, far(now));
    if (s.blind) s.to = Math.max(s.to, s.blind.from + (0.9 - s.blind.from) * (1 - Math.exp((s.blind.at - now) / 6000)));      // nobody can say how far it is: it moves on by time, and never to the end
    if (s.all && !s.failed) s.to = Math.min(0.99, Math.max(s.to, 0.94) + 0.0008);      // all is here and the game is being made ready: it creeps on
    s.shown += (s.to - s.shown) * (s.still ? 1 : 0.18);
    if (!window.ResizeObserver) place(o);
    draw(now);
    var over = document.getElementById('gameTitle'); if (over && (over.textContent === 'Loading' || over.textContent === named) && s.slug) over.textContent = named = s.title;      // (the button over the code)
    var said = now - s.since >= 2000 && !s.failed ? Math.min(95, Math.floor(s.shown * 20) * 5) + '%' : '';
    if (at.textContent !== said) at.textContent = said;
  }
  function begin(o, parts) {
    s = { title: o.title || 'Ember Pocket', by: o.by || '', slug: o.slug || '', parts: {}, to: 0, shown: 0, since: performance.now(), face: null, failed: null, all: false, blind: null, still: !!(window.matchMedia && matchMedia('(prefers-reduced-motion: reduce)').matches) };
    Object.keys(parts).forEach(function (k) { s.parts[k] = parts[k]; });
    clearInterval(timer); timer = setInterval(turn, 50);
  }
  function gamePart(size) { return { got: 0, all: size > 0 ? size : GUESS, weight: function (p) { return p.all * PACKED; } }; }
  function fixed(n) { return { got: 0, all: n, weight: function () { return n; } }; }

  // the picture of a game in the Market, 24 x 24; magenta is see-through
  function face(url) {
    var mine = s;
    return fetch(url).then(function (r) { if (!r.ok) throw new Error('no picture'); return r.blob(); }).then(function (b) { return createImageBitmap(b); }).then(function (bmp) {
      var c = document.createElement('canvas'), x = c.getContext('2d'); c.width = c.height = 24; x.drawImage(bmp, 0, 0, 24, 24);
      var d = x.getImageData(0, 0, 24, 24); for (var i = 0; i < d.data.length; i += 4) if (d.data[i] === 255 && d.data[i + 1] === 0 && d.data[i + 2] === 255) d.data[i + 3] = 0;
      x.putImageData(d, 0, 0); mine.face = c;
    }).catch(function () { /* the spark stays */ });
  }

  // ---- a link: everything at once ----
  function read(r, on) {
    if (!r.ok || !r.body || !r.body.getReader) return r.ok ? r.arrayBuffer().then(function (b) { on(b.byteLength); return new Uint8Array(b); }) : Promise.reject(new Error('the server answered ' + r.status));
    var rd = r.body.getReader(), all = [], n = 0;
    return (function next() { return rd.read().then(function (x) { if (x.done) { var u = new Uint8Array(n), k = 0; all.forEach(function (p) { u.set(p, k); k += p.length; }); return u; } all.push(x.value); n += x.value.length; on(n); return next(); }); })();
  }
  function keep(url, bytes) { early[url] = bytes.then(function (u) { return new Response(u, { status: 200 }); }); early[url].catch(function () { /* whoever takes it sees it */ }); }
  function installed(slug, version) {                       // this browser has the game in this version: nothing of it has to come
    try { var m = JSON.parse(localStorage.getItem('ember-pocket:v1:mcarts') || '{}'), r = m[slug]; return !!r && (r.version_code || 0) >= (version || 0); } catch (e) { return false; }
  }
  function link() {
    var api = '/api/v1', mine = s, url = api + '/index.json';
    var list = fetch(url, { cache: 'no-store' }).then(function (r) { return read(r, function (n) { part('list', Math.min(n, LIST * 0.9)); }); });
    keep(url, list);
    list.then(function (u) {
      part('list', LIST, LIST);
      var e = ((JSON.parse(new TextDecoder().decode(u)) || {}).carts || []).filter(function (c) { return c && c.slug === slug && c.kind !== 'bootloader'; })[0];
      if (!e || s !== mine) { if (mine.parts.game) mine.parts.game.got = mine.parts.game.all; return; }
      mine.title = e.title || mine.title; mine.by = e.author || '';
      if (e.has_icon) face(api + '/carts/' + slug + '/icon.bmp?v=' + (e.version_code || 0));
      if (installed(slug, e.version_code)) { part('game', 1, 1); return; }
      part('game', 0, e.size_bytes || GUESS);
      if (!asked.market) return;                            // (?cart= may be a game the page has itself: app.js knows, and fetches what is missing)
      var g = api + '/carts/' + slug + '/cart.ember';
      keep(g, fetch(g, { cache: 'no-store' }).then(function (r) { return read(r, function (n) { part('game', n); }); }));
    }).catch(function () { /* app.js meets the same and says so */ });
  }

  // ---- something went wrong ----
  function fail(words, buttons) {
    if (!s) begin({}, {});
    var mine = s, o = box();
    return new Promise(function (done) {
      var made = [], onKey, a = document.getElementById('btnA'), b = document.getElementById('btnB');
      function pick(k) {
        if (s !== mine || !mine.failed || (k >= 0 && !buttons[k])) return;
        mine.failed = null; mine.since = performance.now(); mine.to = mine.shown = 0; mine.blind = null; Object.keys(mine.parts).forEach(function (n) { if (n !== 'program') { mine.parts[n].got = mine.parts[n].far = 0; mine.parts[n].from = 0; } });
        made.forEach(function (x) { x.remove(); }); window.removeEventListener('keydown', onKey, true); if (a) a.removeEventListener('pointerdown', onA); if (b) b.removeEventListener('pointerdown', onB);
        done(k < 0 ? '' : buttons[k][0]);
      }
      mine.leave = function () { pick(-1); };
      function onA() { pick(0); } function onB() { pick(1); }
      onKey = function (e) { if (e.repeat || e.ctrlKey || e.metaKey || e.altKey || /^(INPUT|TEXTAREA|SELECT)$/.test((e.target && e.target.tagName) || '')) return; var k = /^(z|j)$/i.test(e.key) || e.key === ' ' ? 0 : /^(x|k)$/i.test(e.key) ? 1 : -1; if (k >= 0 && !(e.target && e.target.classList && e.target.classList.contains('ov-press'))) { e.preventDefault(); e.stopPropagation(); pick(k); } };
      mine.failed = { words: words, buttons: buttons };
      o.hidden = false; turn();
      buttons.forEach(function (x, k) {                     // what is drawn can be pressed: real buttons lie over it
        var p = document.createElement('button'); p.type = 'button'; p.className = 'ov-press'; p.setAttribute('aria-label', x[1]); p.style.top = (100 + k * 21) / 1.44 + '%';
        p.addEventListener('click', function () { pick(k); }); canvas.parentNode.appendChild(p); made.push(p);
      });
      at.textContent = ' ' + words;
      window.addEventListener('keydown', onKey, true); if (a) a.addEventListener('pointerdown', onA); if (b) b.addEventListener('pointerdown', onB);
    });
  }

  EP.Sign = {
    slug: slug, part: part, fail: fail,
    take: function (url) { var p = early[url]; delete early[url]; return p || null; },
    blind: function () { if (s && !s.blind) s.blind = { from: s.to, at: performance.now() }; },      // what comes now tells nothing of its bytes
    show: function (o) { begin(o, { game: gamePart(o.size) }); if (!(o.size > 0)) EP.Sign.blind(); if (o.picture) face(o.picture); var b = box(); if (b) { b.hidden = false; turn(); } },
    name: function (title, by) { if (s) { s.title = title || s.title; if (by) s.by = by; } },
    come: function () { if (s) Object.keys(s.parts).forEach(function (k) { s.parts[k].got = s.parts[k].all; }); },      // everything is here
    end: function () { if (s && s.failed && s.leave) s.leave(); clearInterval(timer); timer = 0; s = null; if (at) at.textContent = ''; },
    on: function () { return !!s; }, state: function () { return s && { title: s.title, by: s.by, shown: s.shown, face: !!s.face, failed: s.failed && s.failed.words, all: s.all }; }, FONT: FONT
  };
  if (slug && !framed && !q.get('market')) { begin({ title: fromSlug(slug), slug: slug }, { program: fixed(PROGRAM), list: fixed(LIST), game: gamePart(0) }); link(); }
  else begin({ title: /^#share=/.test(location.hash) ? 'A shared game' : slug ? fromSlug(slug) : '' }, { program: fixed(PROGRAM) });
})();
