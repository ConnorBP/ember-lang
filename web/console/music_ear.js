/* EP.MusicEar: what one hears in the Music tab is played by the console itself. A second console (the one that checks the examples of the Docs) gets a small
 * game that plays the tune, and its sounds go the way of the game's sounds (drainAudio in app.js). So a pad, reverb, glue, sends and ducking, and whatever the
 * engine learns later, sound in the tab as they do in the game: there is no second player to keep up with it. The roll's player in music_kit.js only says
 * where the tune is.
 *   create(M)  M: a console module -> {
 *     start(text, live)   the tune from its beginning; { ok } or { ok: false, error }
 *     change(text)        another text, played on from where the tune is when its name is the same (a hot swap)
 *     tick(live)          one 60th of a second. live: { lanes: [lead, bass, arp, drums, pad] 0..15, semi, mode (-1: the tune's), tps (0: the tune's) }
 *     section(name, q)    '' gives the order back; q: at the next bar.   duck(ms)   cue(text, q)
 *     pos()               the step played last, -1: none }
 * The settings travel in the save slots of that console, which are nobody's saves. */
(function (root) {
  'use strict';
  var EP = (root.EP = root.EP || {});
  var LANES = 0, SEMI = 5, MODE = 6, TPS = 7, SEC = 8, DUCK = 11, CUE = 13, POS = 20;      // the slots; SEC, DUCK and CUE begin with a number that counts up with each command

  // the small game. names: the sections of the tune, in the order of the text
  function source(text, names, cue) {
    var go = names.map(function (n, i) { return '        if (load(' + (SEC + 1) + ') == ' + (i + 1) + ') { music_section("' + n + '", load(' + (SEC + 2) + ')); }\n'; }).join('');
    return 'global vol: i64[5];\nglobal semi: i64 = 0;\nglobal scale: i64 = 0 - 1;\nglobal tempo: i64 = 0;\nglobal sec: i64 = 0;\nglobal duck: i64 = 0;\nglobal cue: i64 = 0;\n' +
      'fn live() {\n' +
      '    for (let mut i: i64 = 0; i < 5; i += 1) { if (load(i) != vol[i]) { vol[i] = load(i); music_lane(i, vol[i]); } }\n' +
      '    if (load(' + SEMI + ') != semi || load(' + MODE + ') != scale) { semi = load(' + SEMI + '); scale = load(' + MODE + '); music_transpose(semi, scale); }\n' +
      '    if (load(' + TPS + ') != tempo) { tempo = load(' + TPS + '); music_tempo(tempo); }\n' +
      '    if (load(' + SEC + ') != sec) {\n        sec = load(' + SEC + ');\n' +
      '        if (load(' + (SEC + 1) + ') < 0) { music_section("", load(' + (SEC + 2) + ')); }\n        if (load(' + (SEC + 1) + ') == 0) { music_section("main", load(' + (SEC + 2) + ')); }\n' + go + '    }\n' +
      '    if (load(' + DUCK + ') != duck) { duck = load(' + DUCK + '); music_duck(load(' + (DUCK + 1) + ')); }\n' +
      (cue ? '    if (load(' + CUE + ') != cue) { cue = load(' + CUE + '); music_cue(r"""' + cue + '""", load(' + (CUE + 1) + ')); }\n' : '') +
      '}\n' +
      'fn tune() { music(r"""' + text + '"""); }\n' +
      '@entry\nfn begin() -> i64 {\n    for (let mut i: i64 = 0; i < 5; i += 1) { vol[i] = 15; }\n    tune();\n    live();\n    return 1;\n}\n' +
      '@on_reload\nfn again() { tune(); }\n' +
      '@on_tick\nfn tick() { live(); save(' + POS + ', music_pos()); }\n';
  }
  function sectionsOf(text) { var out = [], re = /^[ \t]*section[ \t]+([a-z][a-z0-9_]*)/gm, m; while ((m = re.exec(text))) out.push(m[1]); return out; }

  function create(M) {
    var names = [], now = '', enc = new TextEncoder();
    function slot(i, v) { M.HEAP32[(M._ec_saves() >> 2) + i] = v | 0; }
    function get(i) { return M.HEAP32[(M._ec_saves() >> 2) + i]; }
    function load(text, cue, cold) {
      names = sectionsOf(text); now = text;
      var bytes = enc.encode(source(text, names, cue)), p = M._ec_src_buffer(bytes.length);
      if (!p) return { ok: false, error: 'there is no room for the tune' };
      M.HEAPU8.set(bytes, p);
      var rc = M._ec_load(bytes.length, cold ? 1 : 0);
      if (rc < 0) return { ok: false, error: M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()) };
      var n = M._ec_log_len(), log = n > 0 ? M.UTF8ToString(M._ec_log_ptr(), n) : '';          // a text the engine refuses says so in the log
      if (n > 0) M._ec_log_clear();
      return /^music: /m.test(log) ? { ok: false, error: /^music: (.*)$/m.exec(log)[1] } : { ok: true };
    }
    function put(live) {
      var l = live || {}, v = l.lanes || [15, 15, 15, 15, 15];
      for (var i = 0; i < 5; i++) slot(LANES + i, v[i] === undefined ? 15 : v[i]);
      slot(SEMI, l.semi || 0); slot(MODE, l.mode === undefined ? -1 : l.mode); slot(TPS, l.tps || 0);
    }
    function command(at, a, b) { slot(at + 1, a); slot(at + 2, b); slot(at, get(at) + 1); }
    return {
      M: M,
      start: function (text, live, sec) {
        put(live);
        [SEC, DUCK, CUE].forEach(function (s) { slot(s, 0); });
        names = sectionsOf(text);
        if (sec) command(SEC, sec === 'main' ? 0 : names.indexOf(sec) + 1, 0);
        return load(text, '', true);
      },
      change: function (text) { return text === now ? { ok: true } : load(text, '', false); },
      tick: function (live) { put(live); return M._ec_tick_ex ? M._ec_tick_ex(0, 0, 0, 0, 0) : M._ec_tick(0); },
      section: function (name, q) { command(SEC, name === '' ? -1 : name === 'main' ? 0 : names.indexOf(name) + 1, q ? 1 : 0); },
      duck: function (ms) { command(DUCK, ms, 0); },
      cue: function (text, q) { var r = load(now, text, false); if (r.ok) command(CUE, q ? 1 : 0, 0); return r; },
      pos: function () { return get(POS); }
    };
  }

  EP.MusicEar = { create: create, source: source };
})(typeof window !== 'undefined' ? window : globalThis);
