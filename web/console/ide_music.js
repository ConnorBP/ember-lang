/* EP.MusicUI: the panel of the Music tool (plan_MUSIC_KIT 2.6, 2.8, 2.11, 4.2 to 4.4, v2 workstation).
 * mount(root, ext, host) builds the DOM once and returns {show, hide, stop, destroy}.
 *   root  the panel body element
 *   ext   the editor's ext object (ta, apply, version, undo, redo)
 *   host  the app.js host object of plan 2.7 {audio, hold, readOnly, cartId, log, palette}, and for a cart of several files
 *         otherFiles() -> [{ path, text }] (the files besides the one in the editor) and openFile(path, then) (shows that file, then calls then)
 * This file holds DOM, drawing, event wiring and the audition loop only. Every change to the tune goes through
 * the pure EP.Music functions. All cart-derived text (tune names, parse errors) is set with textContent; no
 * markup string is ever parsed. Nothing here touches the DOM at load time. */
(function () {
  'use strict';
  var EP = (window.EP = window.EP || {});

  var NAME_RE = /^[a-z][a-z0-9_]{0,23}$/;
  var SEC_NAME_RE = /^[a-z][a-z0-9_]{0,15}$/;
  var TICK_MS = 1000 / 60, MAX_TICKS = 4, VOICE_LIMIT = 5, UNDO_LIMIT = 50;
  var ROMAN = ['I', 'II', 'III', 'IV', 'V', 'VI', 'VII'];
  var LANE_KEYS = ['lead', 'bass', 'arp', 'drums', 'chords'];
  var LANE_TITLES = ['Lead', 'Bass', 'Arpeggio', 'Drums', 'Chords'];
  var LANE_SHORT = ['Lead', 'Bass', 'Arp', 'Drums', 'Chords'];
  var BASS_NAMES = { r: 'root', t: 'third', f: 'fifth', o: 'octave' };
  var BASS_ROWS_VAL = ['o', 'f', 't', 'r'];
  var BASS_ROW_LABELS = ['o Oct', 'f 5th', 't 3rd', 'r Root'];
  var ARP_ROWS_VAL = ['2', '3', '4'];
  var ARP_ROW_LABELS = ['2 Fast', '3 Med', '4 Slow'];
  var DRUM_ROWS_NAME = ['kick', 'snare', 'hat'];
  var DRUM_ROW_LABELS = ['K Kick', 'S Snr', 'H Hat'];
  var LBL_W = 56, HDR_H = 22, LEAD_ROWS = 15, BASS_ROWS = 4, ARP_ROWS = 3, DRUM_ROWS = 3, ROLL_ROWS = 25;
  var PAL_NAMES = ['FLAME', 'TIDE', 'AMBER', 'BLAZE', 'FROST', 'MIST'];
  var PAL_FALLBACK = [10, 15, 12, 11, 7, 6];
  var uid = 0;

  function mount(root, ext, host) {
    function readOnlyWhy() { var why = ext.ta.dataset && ext.ta.dataset.readOnlyReason; return 'The editor is read-only' + (why ? ': ' + why : '.'); }
    var M = EP.Music;
    var doc = root.ownerDocument, win = doc.defaultView;
    var myId = ++uid;
    var listeners = [];
    var docListeners = [];
    var chordKey = '', chordSels = [];
    var chordL = [], listL = [], secL = [], ordL = [], sbSecL = [];
    var destroyed = false, visible = false;

    // ---- state ------------------------------------------------------------------------------------------------
    var tune = null;
    var undo = M.makeUndo(UNDO_LIMIT);
    var codeUndoAt = -1, codeRedoAt = -1;
    var tool = 'note';
    var mutes = [false, false, false, false];
    var solos = [false, false, false, false];
    var locks = [false, false, false, false, false];
    var showChordTones = true;
    var followPlay = true;
    var auditionMode = 'song';        // 'song' | 'loop'
    var activeTab = 'compose';        // 'compose' | 'vary' | 'sandbox' | 'text'
    var activeSection = 'main';
    var renamingSec = false;
    var SEC_POOL = ['storm', 'bridge', 'alt', 'climax', 'verse', 'chorus', 'intro', 'outro', 'sec2', 'sec3', 'sec4'];
    var cursor = { step: 0, row: 0 };
    var blocks = [], elsewhere = [];
    var openedFrom = null, nameTouched = false, lastCart = null, seenVersion = null;
    var opened = null;                // the tune on the desk when it is a text in a function of the author's own: { name, text, path }; openedFrom is the name of a block of this tool
    var desk = false;                 // the desk is shown, not the list of the game's tunes
    var deskText = '', parked = [];   // what the desk held when it was opened; what was changed and not written into the code before another tune was opened
    var ear = null, earAsked = false, earDone = false, earTune = null, wantPlay = false;      // the console that plays the tune (music_ear.js), and the text it has
    var hearBtns = [], hearing = '', mineBack = null;   // a tune played from the list: its key, and what the desk gets back afterwards
    var playing = false, P = null, frame = 0, acc = 0, lastT = null, raf = 0, rafFrames = 0, waking = 0, cartAtStart = null, playStep = -1;
    var cw = 14, rh = 12, dpr = 1, drawnStep = -2, drawnVaryKey = '';
    var liveState = {
      keyShift: 0, modeOvr: -1, tpsOvr: 0, laneVol: [15, 15, 15, 15],
      quantized: true, manualSec: false, secName: ''
    };
    var ctl = {};
    var laneIn = [], laneMsg = [], laneBtn = [], muteBox = [], lockBox = [];
    var mixBand = [], mixSoloBtn = [], mixMuteBtn = [], mixLockBtn = [], mixRollBtn = [], mixVaryBadge = [], mixVolIn = [], mixVolOut = [];
    var lockPillBtn = [];
    var varyCards = [];
    var sbVolIn = [], sbVolOut = [];
    var tabBtns = {}, tabPanels = {};
    var gutterRows = [];

    // ---- small helpers ----------------------------------------------------------------------------------------
    function on(t, ty, fn, o) { t.addEventListener(ty, fn, o); listeners.push({ t: t, ty: ty, fn: fn, o: o }); }
    function onDoc(ty, fn) { doc.addEventListener(ty, fn); docListeners.push({ t: doc, ty: ty, fn: fn }); }
    function onList(list, t, ty, fn) { t.addEventListener(ty, fn); list.push({ t: t, ty: ty, fn: fn }); }
    function offAll(list) { while (list.length) { var l = list.pop(); l.t.removeEventListener(l.ty, l.fn, l.o); } }
    function h(tag, cls, text) {
      var e = doc.createElement(tag);
      if (cls) e.className = cls;
      if (text !== undefined) e.textContent = text;
      return e;
    }
    function clear(e) { while (e.firstChild) e.removeChild(e.firstChild); }
    function field(parent, label, control, cls) {
      var l = h('label', 'mk-f' + (cls ? ' ' + cls : ''));
      l.appendChild(h('span', 'mk-fl', label));
      l.appendChild(control);
      parent.appendChild(l);
      return l;
    }
    function check(parent, label) {
      var l = h('label', 'mk-chk'), c = h('input');
      c.type = 'checkbox';
      l.appendChild(c); l.appendChild(h('span', '', label));
      parent.appendChild(l);
      return c;
    }
    function button(parent, text, cls) {
      var b = h('button', cls || 'mk-btn', text);
      b.type = 'button';
      parent.appendChild(b);
      return b;
    }
    function addOption(sel, value, text) {
      var o = h('option', '', text);
      o.value = String(value);
      sel.appendChild(o);
      return o;
    }
    function select(parent, label, pairs, cls) {
      var s = h('select');
      for (var i = 0; i < pairs.length; i++) addOption(s, pairs[i][0], pairs[i][1]);
      field(parent, label, s, cls);
      return s;
    }
    function ensureOption(sel, value, text) {
      for (var i = 0; i < sel.children.length; i++) if (sel.children[i].value === String(value)) return;
      addOption(sel, value, text);
    }
    function isTextInput(t) {
      return !!t && (t.tagName === 'TEXTAREA' || (t.tagName === 'INPUT' && (t.type === 'text' || t.type === 'number')));
    }
    function curView() { return M.getSectionTune(tune, activeSection); }
    function effTps() { var vt = curView(); var t = Math.floor(+vt.tps); return t >= 2 && t <= 30 ? t : (t > 30 ? 30 : 2); }
    function bars() { return Math.max(1, Math.min(8, curView().chords.length)); }
    function noteName(d) {
      var vt = curView();
      if (!M.MODES[vt.mode]) return '?';
      return M.KEYS[(vt.key + M.deg(vt.mode, d)) % 12] || '?';
    }
    function noteWithOct(d) {
      var vt = curView();
      if (!M.MODES[vt.mode]) return '?';
      var k = vt.key >= 0 && vt.key <= 11 ? vt.key : 0;
      var tm = k >= 6 ? 48 + k : 60 + k;
      var m = tm + M.deg(vt.mode, d);
      var oct = Math.floor(m / 12) - 1;
      return (M.KEYS[m % 12] || '?') + oct;
    }
    function degCharOf(d) { return d < 10 ? String(d) : String.fromCharCode(87 + d); }
    function roman(mode, c) {
      if (!M.MODES[mode]) return ROMAN[c] || '?';
      var r = M.deg(mode, c), third = M.deg(mode, c + 2) - r, fifth = M.deg(mode, c + 4) - r;
      var s = ROMAN[c];
      if (third === 3) s = s.toLowerCase();
      if (fifth === 6) s += 'o'; else if (fifth === 8) s += '+';
      return s;
    }
    function triadLabel(key, mode, c) {
      if (!M.MODES[mode] || c < 0 || c > 6) return '?';
      var r = M.deg(mode, c), third = M.deg(mode, c + 2) - r, fifth = M.deg(mode, c + 4) - r;
      var rootName = M.KEYS[(key + r) % 12] || '?';
      if (third === 3 && fifth === 6) return rootName + 'dim';
      if (third === 3) return rootName + 'm';
      if (fifth === 8) return rootName + 'aug';
      return rootName;
    }
    function rowChar(row, step) { var i = step + Math.floor(step / 16); return i < row.length ? row.charAt(i) : '.'; }
    function degOf(ch) {
      if (ch >= '0' && ch <= '9') return ch.charCodeAt(0) - 48;
      if (ch >= 'a' && ch <= 'e') return ch.charCodeAt(0) - 87;
      return -1;
    }
    function tuneText(t) {
      var s = [t.lead, t.bass, t.arp, t.drums, t.chords, t.key, t.mode, t.tps, t.lw, t.lv, t.glide === undefined ? '' : t.glide].join('|');
      if (t.vary && t.vary.length) s += '|' + JSON.stringify(t.vary);
      if (t.bw !== undefined) s += '|bass' + t.bw + ':' + t.bv;
      if (t.flt) s += '|' + JSON.stringify(t.flt);
      if (t.sections && t.sections.length) s += '|' + JSON.stringify(t.sections);
      if (t.order && t.order.length) s += '|' + JSON.stringify(t.order);
      return s;
    }
    function setResult(msg) { ctl.result.textContent = msg || ''; ctl.homeNote.textContent = msg || ''; }
    function varyRuleOf(vt, lane) {
      if (!vt || !vt.vary) return null;
      for (var k = 0; k < vt.vary.length; k++) if (vt.vary[k].lane === lane) return vt.vary[k];
      return null;
    }
    function hasLiveOverrides() {
      if (liveState.keyShift !== 0 || liveState.modeOvr >= 0 || liveState.tpsOvr > 0 || liveState.manualSec) return true;
      for (var l = 0; l < 4; l++) if (liveState.laneVol[l] !== 15) return true;
      return false;
    }
    function playingSecName() {
      if (!P || !P.dyn) return 'main';
      return (P.dyn.curSec > 0 && tune.sections && tune.sections[P.dyn.curSec - 1]) ? tune.sections[P.dyn.curSec - 1].name : 'main';
    }
    function copyText(text, okMsg) {
      function fallback() {
        ctl.copyArea.value = text;
        ctl.copyArea.hidden = false;
        ctl.copyArea.select();
        var done = false;
        try { done = !!doc.execCommand('copy'); } catch (e2) { done = false; }
        ctl.copyArea.hidden = done;
        setResult(done ? okMsg : 'Press Ctrl+C (Cmd+C on a Mac) to copy the selected text.');
      }
      var nav = win.navigator;
      if (nav && nav.clipboard && nav.clipboard.writeText) {
        nav.clipboard.writeText(text).then(function () { setResult(okMsg); }, fallback);
      } else fallback();
    }

    // ---- build the 4-Zone DOM ---------------------------------------------------------------------------------
    clear(root);
    if (!/(^| )mk( |$)/.test(root.className || '')) root.className = (root.className ? root.className + ' ' : '') + 'mk';

    var presetPairs = [['', 'Custom']];
    var keyPairs = [], modePairs = [], moodPairs = [], tpsPairs = [], barPairs = [], wavePairs = [], varyModePairs = [], i;
    for (i = 0; i < M.PRESETS.length; i++) presetPairs.push([i, M.PRESETS[i].label]);
    for (i = 0; i < 12; i++) keyPairs.push([i, M.KEYS[i]]);
    for (i = 0; i < M.MODES.length; i++) modePairs.push([i, M.MODES[i].label]);
    for (i = 0; i < M.MOODS.length; i++) moodPairs.push([M.MOODS[i].name, M.MOODS[i].label]);
    for (i = 5; i <= 16; i++) tpsPairs.push([i, M.bpm(i) + ' bpm (' + i + ' ticks)']);
    for (i = 0; i < 4; i++) barPairs.push([1 << i, String(1 << i)]);
    for (i = 0; i < M.WAVES.length; i++) wavePairs.push([i, M.WAVES[i]]);
    for (i = 0; i < M.VARY_MODES.length; i++) varyModePairs.push([i, M.VARY_MODES[i]]);

    // === ZONE 1: TOP COMMAND & TRANSPORT BAR ===
    // the tunes of the game come first: each can be heard, changed and found in the code. A game without one says what a tune is
    var home = h('div', 'mk-home'), none = h('div', 'empty mk-empty');
    root.appendChild(home);
    none.appendChild(h('h3', '', 'No music yet'));
    none.appendChild(h('p', '', 'A tune has chords, a melody, a bass and drums. You write it here and hear it at once; the game then plays it.'));
    home.appendChild(none);
    ctl.start = button(none, 'Write a tune', 'tb-btn tb-main');
    var some = h('div', 'mk-some');
    home.appendChild(some);
    ctl.list = h('ul', 'mk-list');
    some.appendChild(ctl.list);
    ctl.another = button(some, 'New tune', 'tb-btn mk-new');
    ctl.homeNote = h('p', 'mk-note mk-home-note'); ctl.homeNote.setAttribute('role', 'status');
    home.appendChild(ctl.homeNote);
    on(ctl.start, 'click', newTune);
    on(ctl.another, 'click', newTune);
    function showNone() {
      var empty = blocks.length + elsewhere.length + parked.length === 0 && !changed();
      none.hidden = !empty; some.hidden = empty;
      root.className = root.className.replace(/ ?mk-at-home/g, '') + (desk ? '' : ' mk-at-home');
    }
    var topbar = h('div', 'mk-topbar');
    root.appendChild(topbar);
    var topRowA = h('div', 'mk-row mk-transport');
    topbar.appendChild(topRowA);
    ctl.back = button(topRowA, 'All tunes', 'mk-btn mk-back');
    on(ctl.back, 'click', goHome);
    ctl.play = button(topRowA, 'Play', 'mk-btn mk-play');
    ctl.play.setAttribute('aria-pressed', 'false');
    var audSeg = h('div', 'mk-seg');
    audSeg.setAttribute('role', 'group'); audSeg.setAttribute('aria-label', 'Audition mode');
    ctl.modeLoop = button(audSeg, 'Loop Sec', 'mk-btn mk-seg-btn');
    ctl.modeSong = button(audSeg, 'Play Song', 'mk-btn mk-seg-btn');
    ctl.modeLoop.setAttribute('aria-pressed', 'false');
    ctl.modeSong.setAttribute('aria-pressed', 'true');
    topRowA.appendChild(audSeg);

    ctl.name = h('input', 'mk-name-in'); ctl.name.type = 'text'; ctl.name.maxLength = 24; ctl.name.value = 'town';
    ctl.name.setAttribute('autocomplete', 'off'); ctl.name.setAttribute('spellcheck', 'false');
    field(topRowA, 'Name', ctl.name, 'mk-f-inline');
    ctl.tunesPick = h('select', 'mk-tunes-pick');
    ctl.tunesPick.setAttribute('aria-label', 'Tunes in game');
    addOption(ctl.tunesPick, '', 'Tunes (0)');
    topRowA.appendChild(ctl.tunesPick);

    ctl.meter = h('span', 'mk-meter', '');
    topRowA.appendChild(ctl.meter);
    ctl.fit = button(topRowA, 'Fit voices');
    ctl.info = h('span', 'mk-info', '');
    topRowA.appendChild(ctl.info);

    var topRowB = h('div', 'mk-row mk-export-row');
    topbar.appendChild(topRowB);
    ctl.callBox = check(topRowB, 'Start it when the game starts');
    ctl.callBox.checked = true;
    ctl.insert = button(topRowB, 'Insert into code', 'mk-btn mk-primary');
    ctl.copy = button(topRowB, 'Copy');

    ctl.also = h('p', 'mk-note mk-also'); ctl.also.hidden = true;
    topbar.appendChild(ctl.also);
    ctl.nameMsg = h('p', 'mk-note mk-err');
    topbar.appendChild(ctl.nameMsg);
    ctl.paramMsg = h('p', 'mk-note mk-err mk-param-msg');
    topbar.appendChild(ctl.paramMsg);
    var notes = h('div', 'mk-notes');
    topbar.appendChild(notes);
    ctl.sound = h('p', 'mk-note mk-sound'); ctl.sound.setAttribute('role', 'status');
    ctl.result = h('p', 'mk-note mk-result'); ctl.result.setAttribute('role', 'status');
    notes.appendChild(ctl.sound); notes.appendChild(ctl.result);

    // === ZONE 2: TONAL CONTEXT & SONG STRUCTURE BAR ===
    var structbar = h('div', 'mk-structbar');
    root.appendChild(structbar);
    var tonalRow = h('div', 'mk-row mk-tonal');
    structbar.appendChild(tonalRow);
    var keyGrp = h('div', 'mk-ctrl-grp');
    ctl.trDown = button(keyGrp, 'Key -1', 'mk-btn mk-sm');
    ctl.key = select(keyGrp, 'Key', keyPairs);
    ctl.trUp = button(keyGrp, 'Key +1', 'mk-btn mk-sm');
    tonalRow.appendChild(keyGrp);
    var modeGrp = h('div', 'mk-ctrl-grp');
    ctl.mode = select(modeGrp, 'Mode', modePairs);
    ctl.snap = button(modeGrp, 'Snap scale', 'mk-btn mk-sm');
    tonalRow.appendChild(modeGrp);
    ctl.tps = select(tonalRow, 'Tempo', tpsPairs);
    ctl.bars = select(tonalRow, 'Bars', barPairs);
    ctl.glide = h('input'); ctl.glide.type = 'number'; ctl.glide.min = '0'; ctl.glide.max = '1000'; ctl.glide.step = '10'; ctl.glide.value = '60';
    ctl.glide.setAttribute('aria-label', 'Glide, milliseconds a slide takes');
    field(tonalRow, 'Glide ms', ctl.glide);

    // the bass wave and a filter row per lane (plan_FILTER_LAB 6.1): a filter is one of the lab's eight sounds with its cutoff,
    // resonance, an envelope that opens it on every note, drive and key tracking. The bass is a triangle unless a wave is picked,
    // and a triangle leaves a low-pass nothing to remove: the bass presets pick a saw.
    var FLT_LANES = ['Lead', 'Bass', 'Arp'];
    var FLT_FIELDS = [['cut', 'Cut Hz', 20, 20000, 50, 1000], ['res', 'Res', 0, 15, 1, 0], ['env', 'Env', 0, 15, 1, 0],
      ['dec', 'Dec ms', 1, 5000, 10, 200], ['drive', 'Drive', 0, 15, 1, 0], ['key', 'Key', 0, 15, 1, 0]];
    var filtRow = h('div', 'mk-row mk-filters');
    structbar.appendChild(filtRow);
    filtRow.appendChild(h('span', 'mk-fl', 'Bass'));
    ctl.bw = select(filtRow, 'Bass wave', wavePairs, 'mk-f-compact');
    ctl.bv = h('input'); ctl.bv.type = 'number'; ctl.bv.min = '1'; ctl.bv.max = '15'; ctl.bv.step = '1'; ctl.bv.value = '10';
    ctl.bv.setAttribute('aria-label', 'Bass volume');
    field(filtRow, 'Bass vol', ctl.bv);
    ctl.flt = [];
    FLT_LANES.forEach(function (ln, l) {
      var grp = h('div', 'mk-row mk-filter-lane');
      structbar.appendChild(grp);
      grp.appendChild(h('span', 'mk-fl', ln + ' filter'));
      var f = { num: {} };
      var typePairs = [['0', 'Off']];
      for (var ti = 0; ti < M.FILTER_TYPES.length; ti++) typePairs.push([String(ti + 1), M.FILTER_TYPES[ti]]);
      f.type = select(grp, ln + ' filter type', typePairs, 'mk-f-compact');
      FLT_FIELDS.forEach(function (d) {
        var inp = h('input'); inp.type = 'number'; inp.min = String(d[2]); inp.max = String(d[3]); inp.step = String(d[4]); inp.value = String(d[5]);
        inp.setAttribute('aria-label', ln + ' filter ' + d[1]);
        field(grp, d[1], inp, 'mk-f-compact');
        f.num[d[0]] = inp;
      });
      var pp = [['', 'Preset...']];
      for (var pi = 0; pi < M.FILTER_PRESETS.length; pi++) if (M.FILTER_PRESETS[pi].lane === l) pp.push([String(pi), M.FILTER_PRESETS[pi].label]);
      f.preset = select(grp, ln + ' filter preset', pp, 'mk-f-compact');
      ctl.flt.push(f);
    });

    var secRow = h('div', 'mk-row mk-sec-bar');
    structbar.appendChild(secRow);
    secRow.appendChild(h('span', 'mk-fl', 'Sections'));
    ctl.secTabs = h('div', 'mk-sec-tabs');
    secRow.appendChild(ctl.secTabs);
    ctl.addSec = button(secRow, '+ Section', 'mk-btn mk-sm');
    ctl.dupSec = button(secRow, 'Dup', 'mk-btn mk-sm');
    ctl.renSec = button(secRow, 'Rename', 'mk-btn mk-sm');
    ctl.delSec = button(secRow, 'Del section', 'mk-btn mk-sm');
    ctl.renBox = h('div', 'mk-ren-box');
    ctl.renBox.hidden = true;
    ctl.renIn = h('input', 'mk-ren-in'); ctl.renIn.type = 'text'; ctl.renIn.maxLength = 16;
    ctl.renIn.setAttribute('aria-label', 'New section name');
    ctl.renIn.setAttribute('autocomplete', 'off'); ctl.renIn.setAttribute('spellcheck', 'false');
    ctl.renBox.appendChild(ctl.renIn);
    ctl.renOk = button(ctl.renBox, 'OK', 'mk-btn mk-sm');
    ctl.renCancel = button(ctl.renBox, 'Cancel', 'mk-btn mk-sm');
    secRow.appendChild(ctl.renBox);
    ctl.section = select(secRow, 'Section', [['main', 'main']], 'mk-sec-select');
    ctl.secDiff = h('div', 'mk-sec-diff');
    ctl.secDiff.hidden = true;
    structbar.appendChild(ctl.secDiff);

    var ordRow = h('div', 'mk-row mk-order-bar');
    structbar.appendChild(ordRow);
    ordRow.appendChild(h('span', 'mk-fl', 'Arrangement'));
    ctl.orderStrip = h('div', 'mk-order-strip');
    ordRow.appendChild(ctl.orderStrip);
    ctl.order = h('input', 'mk-order'); ctl.order.type = 'text';
    ctl.order.setAttribute('autocomplete', 'off'); ctl.order.setAttribute('spellcheck', 'false');
    field(ordRow, 'Order', ctl.order, 'mk-f-order');

    // === ZONE 3: INTERACTIVE STAGE (TOOLS + ALIGNED MIXER + 25-ROW ROLL) ===
    var stage = h('div', 'mk-stage');
    root.appendChild(stage);
    var toolRow = h('div', 'mk-row mk-tools');
    stage.appendChild(toolRow);
    var toolBox = h('div', 'mk-toolbox'); toolBox.setAttribute('role', 'radiogroup'); toolBox.setAttribute('aria-label', 'Roll tool');
    toolRow.appendChild(h('span', 'mk-fl', 'Roll tool'));
    var toolIn = {};
    [['note', 'Note'], ['hold', 'Hold'], ['erase', 'Erase'], ['slide', 'Slide']].forEach(function (p) {
      var l = h('label', 'mk-chk'), r = h('input');
      r.type = 'radio'; r.name = 'mk-tool-' + myId; r.value = p[0]; r.checked = p[0] === 'note';
      l.appendChild(r); l.appendChild(h('span', '', p[1]));
      toolBox.appendChild(l);
      toolIn[p[0]] = r;
      on(r, 'change', function () { if (r.checked) tool = p[0]; });
    });
    toolRow.appendChild(toolBox);
    ctl.chordTonesChk = check(toolRow, 'Chord tones');
    ctl.chordTonesChk.checked = true;
    ctl.followChk = check(toolRow, 'Follow');
    ctl.followChk.checked = true;
    ctl.undoBtn = button(toolRow, 'Undo', 'mk-btn mk-sm');
    ctl.redoBtn = button(toolRow, 'Redo', 'mk-btn mk-sm');
    ctl.cellInfo = h('span', 'mk-cell-info', '');
    toolRow.appendChild(ctl.cellInfo);

    var chordsWrap = h('div', 'mk-chords-wrap');
    stage.appendChild(chordsWrap);
    ctl.chords = h('div', 'mk-chords');
    chordsWrap.appendChild(ctl.chords);

    var stageBody = h('div', 'mk-stage-body');
    stage.appendChild(stageBody);

    // Left aligned mixer (5 bands: Chords header + Lead 15r + Bass 4r + Arp 3r + Drums 3r)
    var mixer = h('div', 'mk-mixer');
    stageBody.appendChild(mixer);

    var mixHdr = h('div', 'mk-mix-row mk-mix-hdr');
    mixHdr.appendChild(h('span', 'mk-mix-name', 'Chords'));
    var mixHdrBtns = h('div', 'mk-mix-btns');
    mixLockBtn[4] = button(mixHdrBtns, 'L', 'mk-btn mk-xs');
    mixLockBtn[4].setAttribute('aria-label', 'Toggle Lock Chords');
    mixLockBtn[4].setAttribute('aria-pressed', 'false');
    mixRollBtn[4] = button(mixHdrBtns, 'Roll', 'mk-btn mk-xs mk-mix-roll');
    mixRollBtn[4].setAttribute('aria-label', 'Roll Chords');
    mixHdr.appendChild(mixHdrBtns);
    mixer.appendChild(mixHdr);
    mixBand[4] = mixHdr;

    function syncLockUI(lane) {
      if (lockBox[lane]) lockBox[lane].checked = locks[lane];
      if (mixLockBtn[lane]) mixLockBtn[lane].setAttribute('aria-pressed', locks[lane] ? 'true' : 'false');
      if (lockPillBtn[lane]) lockPillBtn[lane].setAttribute('aria-pressed', locks[lane] ? 'true' : 'false');
      updateGenHint();
    }
    function syncMuteUI(lane) {
      if (muteBox[lane]) muteBox[lane].checked = mutes[lane];
      if (mixMuteBtn[lane]) mixMuteBtn[lane].setAttribute('aria-pressed', mutes[lane] ? 'true' : 'false');
      if (mixSoloBtn[lane]) mixSoloBtn[lane].setAttribute('aria-pressed', solos[lane] ? 'true' : 'false');
    }

    for (i = 0; i < 4; i++) {
      (function (lane) {
        var band = h('div', 'mk-mix-row mk-mix-lane-' + lane);
        var top = h('div', 'mk-mix-top');
        top.appendChild(h('span', 'mk-mix-name', LANE_SHORT[lane]));
        var vb = h('span', 'mk-vary-badge', '');
        vb.hidden = true;
        top.appendChild(vb);
        mixVaryBadge[lane] = vb;
        band.appendChild(top);

        var btns = h('div', 'mk-mix-btns');
        var sb = button(btns, 'S', 'mk-btn mk-xs mk-solo');
        sb.setAttribute('aria-label', 'Solo ' + LANE_TITLES[lane]);
        sb.setAttribute('aria-pressed', 'false');
        var mb = button(btns, 'M', 'mk-btn mk-xs mk-mute');
        mb.setAttribute('aria-label', 'Mute ' + LANE_TITLES[lane] + ' strip');
        mb.setAttribute('aria-pressed', 'false');
        var lb = button(btns, 'L', 'mk-btn mk-xs mk-lock');
        lb.setAttribute('aria-label', 'Toggle Lock ' + LANE_TITLES[lane]);
        lb.setAttribute('aria-pressed', 'false');
        var rb = button(btns, 'Roll', 'mk-btn mk-xs mk-mix-roll');
        rb.setAttribute('aria-label', 'Roll ' + LANE_TITLES[lane]);
        band.appendChild(btns);
        mixSoloBtn[lane] = sb; mixMuteBtn[lane] = mb; mixLockBtn[lane] = lb; mixRollBtn[lane] = rb;

        on(sb, 'click', function () { solos[lane] = !solos[lane]; syncMuteUI(lane); });
        on(mb, 'click', function () { mutes[lane] = !mutes[lane]; syncMuteUI(lane); });
        on(lb, 'click', function () { locks[lane] = !locks[lane]; syncLockUI(lane); });
        on(rb, 'click', function () { onReroll(lane); });

        if (lane === 0) {
          var leadExtra = h('div', 'mk-mix-lead-ctl');
          ctl.lw = select(leadExtra, 'Lead wave', wavePairs, 'mk-f-compact');
          ctl.lv = h('input'); ctl.lv.type = 'range'; ctl.lv.min = '1'; ctl.lv.max = '15'; ctl.lv.value = '6';
          ctl.lvOut = h('output', 'mk-out', '6');
          var lvLab = field(leadExtra, 'Lead volume', ctl.lv, 'mk-f-compact');
          lvLab.appendChild(ctl.lvOut);
          band.appendChild(leadExtra);
        } else {
          var vrow = h('div', 'mk-mix-vol');
          var vi = h('input', 'mk-mix-vol-in'); vi.type = 'range'; vi.min = '0'; vi.max = '15'; vi.value = '15';
          vi.setAttribute('aria-label', LANE_TITLES[lane] + ' live volume');
          var vo = h('span', 'mk-mix-vol-out', '15');
          vrow.appendChild(vi); vrow.appendChild(vo);
          band.appendChild(vrow);
          mixVolIn[lane] = vi; mixVolOut[lane] = vo;
          on(vi, 'input', function () { setLiveLaneVol(lane, +vi.value); });
        }
        mixer.appendChild(band);
        mixBand[lane] = band;
      })(i);
    }
    on(mixLockBtn[4], 'click', function () { locks[4] = !locks[4]; syncLockUI(4); });
    on(mixRollBtn[4], 'click', function () { onReroll(4); });

    // Right scrollable roll with sticky pitch gutter
    var rollCol = h('div', 'mk-roll-col');
    stageBody.appendChild(rollCol);
    var scroller = h('div', 'mk-roll');
    rollCol.appendChild(scroller);
    var rollInner = h('div', 'mk-roll-inner');
    scroller.appendChild(rollInner);
    var gutter = h('div', 'mk-gutter');
    gutter.setAttribute('aria-hidden', 'true');
    var gutterHdr = h('div', 'mk-gutter-hdr', 'Pitch');
    gutter.appendChild(gutterHdr);
    for (i = 0; i < ROLL_ROWS; i++) {
      var gr = h('div', 'mk-gutter-r', '');
      gutter.appendChild(gr);
      gutterRows.push(gr);
    }
    rollInner.appendChild(gutter);

    var canvas = h('canvas', 'mk-canvas');
    canvas.tabIndex = 0;
    canvas.setAttribute('role', 'application');
    canvas.setAttribute('aria-label', 'Piano roll. Arrow keys move the cursor, Enter or Space applies the roll tool, Delete erases.');
    rollInner.appendChild(canvas);
    var cx = canvas.getContext ? canvas.getContext('2d') : null;
    ctl.live = h('p', 'mk-live'); ctl.live.setAttribute('aria-live', 'polite');
    stage.appendChild(ctl.live);

    // === ZONE 4: CONTEXT WORKSPACE TABS ===
    var drawer = h('div', 'mk-drawer');
    root.appendChild(drawer);
    var tablist = h('div', 'mk-tabs');
    tablist.setAttribute('role', 'tablist');
    tablist.setAttribute('aria-label', 'Music workspace tabs');
    drawer.appendChild(tablist);
    var tabDefs = [
      ['compose', 'Compose & Generate'],
      ['vary', 'Vary Rules (0)'],
      ['sandbox', 'Live Sandbox'],
      ['text', 'Text']
    ];
    tabDefs.forEach(function (td) {
      var tb = button(tablist, td[1], 'mk-tab');
      tb.setAttribute('role', 'tab');
      tb.setAttribute('aria-selected', td[0] === activeTab ? 'true' : 'false');
      tabBtns[td[0]] = tb;
      on(tb, 'click', function () { setActiveTab(td[0]); });
    });

    function setActiveTab(id) {
      activeTab = id;
      for (var k in tabBtns) if (Object.prototype.hasOwnProperty.call(tabBtns, k)) {
        tabBtns[k].setAttribute('aria-selected', k === id ? 'true' : 'false');
        tabPanels[k].hidden = (k !== id);
      }
    }

    // Tab 1: Compose & Generate
    var pCompose = h('div', 'mk-tab-panel mk-tab-compose');
    pCompose.setAttribute('role', 'tabpanel');
    drawer.appendChild(pCompose);
    tabPanels.compose = pCompose;
    var composeGrid = h('div', 'mk-card-grid');
    pCompose.appendChild(composeGrid);

    var cardGen = h('div', 'mk-card');
    cardGen.appendChild(h('h3', 'mk-card-h', 'Generate Fresh Tune'));
    var genRow1 = h('div', 'mk-row');
    ctl.preset = select(genRow1, 'Preset', presetPairs);
    ctl.mood = select(genRow1, 'Mood', moodPairs);
    cardGen.appendChild(genRow1);
    var genRow2 = h('div', 'mk-row');
    ctl.seed = h('input'); ctl.seed.type = 'number'; ctl.seed.min = '0'; ctl.seed.max = '999999'; ctl.seed.value = '1';
    field(genRow2, 'Seed', ctl.seed);
    ctl.newSeed = button(genRow2, 'New seed');
    ctl.drums = check(genRow2, 'Drums');
    ctl.arp = check(genRow2, 'Arpeggio');
    cardGen.appendChild(genRow2);
    ctl.genHint = h('p', 'mk-hint', 'Generates all 5 lanes fresh.');
    cardGen.appendChild(ctl.genHint);
    var genAct = h('div', 'mk-row');
    ctl.gen = button(genAct, 'Generate', 'mk-btn mk-primary');
    cardGen.appendChild(genAct);
    composeGrid.appendChild(cardGen);

    var cardAdapt = h('div', 'mk-card');
    cardAdapt.appendChild(h('h3', 'mk-card-h', 'Re-Target & Adapt Current Roll'));
    cardAdapt.appendChild(h('p', 'mk-hint', 'Preserves locked melodies while adapting unlocked lanes to current Mood, Seed, Key, and Mode.'));
    var pillRow = h('div', 'mk-lock-pills');
    pillRow.appendChild(h('span', 'mk-fl', 'Lock lanes:'));
    for (i = 0; i < 5; i++) {
      (function (lane) {
        var pb = button(pillRow, LANE_SHORT[lane], 'mk-btn mk-sm mk-lock-pill');
        pb.setAttribute('aria-pressed', 'false');
        lockPillBtn[lane] = pb;
        on(pb, 'click', function () { locks[lane] = !locks[lane]; syncLockUI(lane); });
      })(i);
    }
    cardAdapt.appendChild(pillRow);
    var adaptAct = h('div', 'mk-row');
    ctl.retarget = button(adaptAct, 'Retarget');
    ctl.doubleBars = button(adaptAct, 'Double bars');
    ctl.halveBars = button(adaptAct, 'Halve bars');
    cardAdapt.appendChild(adaptAct);
    composeGrid.appendChild(cardAdapt);

    // Tab 2: Vary Rules
    var pVary = h('div', 'mk-tab-panel mk-tab-vary');
    pVary.setAttribute('role', 'tabpanel');
    pVary.hidden = true;
    drawer.appendChild(pVary);
    tabPanels.vary = pVary;
    var varyGrid = h('div', 'mk-vary-grid');
    pVary.appendChild(varyGrid);
    for (i = 0; i < 4; i++) {
      (function (lane) {
        var vc = h('div', 'mk-card mk-vary-card');
        var vhead = h('div', 'mk-vary-head');
        var ven = check(vhead, LANE_TITLES[lane]);
        ven.setAttribute('aria-label', 'Enable vary ' + LANE_TITLES[lane]);
        var vst = h('span', 'mk-vary-st', 'Off');
        vhead.appendChild(vst);
        vc.appendChild(vhead);

        var vctl = h('div', 'mk-row mk-vary-ctl');
        var vEvery = h('input', 'mk-num-sm'); vEvery.type = 'number'; vEvery.min = '1'; vEvery.max = '64'; vEvery.value = '4';
        vEvery.setAttribute('aria-label', 'Vary ' + LANE_TITLES[lane] + ' every bars');
        field(vctl, 'Every', vEvery, 'mk-f-sm');
        var vFor = h('input', 'mk-num-sm'); vFor.type = 'number'; vFor.min = '0'; vFor.max = '64'; vFor.value = '1';
        vFor.setAttribute('aria-label', 'Vary ' + LANE_TITLES[lane] + ' for bars');
        field(vctl, 'For', vFor, 'mk-f-sm');
        var vMode = h('select');
        for (var m2 = 0; m2 < varyModePairs.length; m2++) addOption(vMode, varyModePairs[m2][0], varyModePairs[m2][1]);
        vMode.setAttribute('aria-label', 'Vary ' + LANE_TITLES[lane] + ' mode');
        field(vctl, 'Rule', vMode, 'mk-f-sm');
        vc.appendChild(vctl);

        var vStrip = h('div', 'mk-vary-strip');
        var cells = [];
        for (var b2 = 0; b2 < 8; b2++) {
          var sc = h('span', 'mk-vbar', String(b2 + 1));
          vStrip.appendChild(sc);
          cells.push(sc);
        }
        vc.appendChild(vStrip);
        var vSum = h('p', 'mk-hint mk-vary-sum', 'Off (plays written roll only).');
        vc.appendChild(vSum);
        var vDoc = h('p', 'mk-hint mk-vary-doc', M.VARY_DOCS[0][lane]);
        vc.appendChild(vDoc);

        var vSeedRow = h('div', 'mk-row mk-vary-seed');
        var vHasSeed = check(vSeedRow, 'Custom seed');
        vHasSeed.setAttribute('aria-label', 'Vary ' + LANE_TITLES[lane] + ' custom seed');
        var vSeed = h('input', 'mk-num-sm'); vSeed.type = 'number'; vSeed.min = '0'; vSeed.max = '9999'; vSeed.value = '1';
        vSeed.setAttribute('aria-label', 'Vary ' + LANE_TITLES[lane] + ' seed');
        vSeedRow.appendChild(vSeed);
        var vRoll = button(vSeedRow, 'Roll seed', 'mk-btn mk-sm');
        vc.appendChild(vSeedRow);

        varyGrid.appendChild(vc);
        varyCards[lane] = {
          card: vc, en: ven, st: vst, every: vEvery, forBars: vFor, mode: vMode,
          strip: cells, sum: vSum, doc: vDoc, hasSeed: vHasSeed, seed: vSeed, roll: vRoll
        };

        function commitVaryCard() {
          if (!ven.checked) {
            commitSec(M.setVaryRule(curView(), lane, null));
            return;
          }
          var evN = Math.max(1, Math.min(64, Math.floor(+vEvery.value) || 1));
          var foN = Math.max(0, Math.min(64, Math.floor(+vFor.value) || 0));
          var mdN = Math.max(0, Math.min(4, Math.floor(+vMode.value) || 0));
          var sdN = Math.max(0, Math.min(9999, Math.floor(+vSeed.value) || 0));
          commitSec(M.setVaryRule(curView(), lane, { every: evN, forBars: foN, mode: mdN, seed: sdN, hasSeed: vHasSeed.checked }));
        }
        on(ven, 'change', commitVaryCard);
        on(vEvery, 'change', function () { if (ven.checked) commitVaryCard(); });
        on(vFor, 'change', function () { if (ven.checked) commitVaryCard(); });
        on(vMode, 'change', function () {
          vDoc.textContent = (M.VARY_DOCS[+vMode.value] && M.VARY_DOCS[+vMode.value][lane]) || '';
          if (ven.checked) commitVaryCard();
        });
        on(vHasSeed, 'change', function () {
          vSeed.disabled = !vHasSeed.checked;
          if (ven.checked) commitVaryCard();
        });
        on(vSeed, 'change', function () { if (ven.checked && vHasSeed.checked) commitVaryCard(); });
        on(vRoll, 'click', function () {
          vHasSeed.checked = true;
          vSeed.disabled = false;
          vSeed.value = String(Math.floor(Math.random() * 10000) % 10000);
          if (!ven.checked) ven.checked = true;
          commitVaryCard();
        });
      })(i);
    }

    // Tab 3: Live Sandbox
    var pSandbox = h('div', 'mk-tab-panel mk-tab-sandbox');
    pSandbox.setAttribute('role', 'tabpanel');
    pSandbox.hidden = true;
    drawer.appendChild(pSandbox);
    tabPanels.sandbox = pSandbox;
    var sbHead = h('div', 'mk-row mk-sb-head');
    sbHead.appendChild(h('span', 'mk-badge', 'Runtime Gameplay Preview (does not alter written tune)'));
    ctl.sbReset = button(sbHead, 'Reset Live State', 'mk-btn mk-sm');
    pSandbox.appendChild(sbHead);

    var sbGrid = h('div', 'mk-sandbox');
    pSandbox.appendChild(sbGrid);

    // Sandbox Card 1: Pitch & Scale
    var sbPitch = h('div', 'mk-card');
    sbPitch.appendChild(h('h3', 'mk-card-h', 'Live Pitch & Scale'));
    var sbPitchRow = h('div', 'mk-row');
    ctl.sbSemiDown = button(sbPitchRow, '-1', 'mk-btn mk-sm');
    ctl.sbSemi = h('input'); ctl.sbSemi.type = 'range'; ctl.sbSemi.min = '-12'; ctl.sbSemi.max = '12'; ctl.sbSemi.value = '0';
    ctl.sbSemi.setAttribute('aria-label', 'Live transpose semitones');
    sbPitchRow.appendChild(ctl.sbSemi);
    ctl.sbSemiUp = button(sbPitchRow, '+1', 'mk-btn mk-sm');
    ctl.sbSemiOut = h('span', 'mk-out', '0 st');
    sbPitchRow.appendChild(ctl.sbSemiOut);
    sbPitch.appendChild(sbPitchRow);
    var sbModeRow = h('div', 'mk-row');
    var sbModePairs = [['-1', 'Tune default (-1)']].concat(modePairs);
    ctl.sbMode = h('select');
    for (i = 0; i < sbModePairs.length; i++) addOption(ctl.sbMode, sbModePairs[i][0], sbModePairs[i][1]);
    ctl.sbMode.setAttribute('aria-label', 'Live mode override');
    field(sbModeRow, 'Live mode', ctl.sbMode, 'mk-f-sm');
    ctl.sbBake = button(sbModeRow, 'Bake into Roll', 'mk-btn mk-sm');
    sbPitch.appendChild(sbModeRow);
    sbGrid.appendChild(sbPitch);

    // Sandbox Card 2: Tempo & Duck
    var sbTime = h('div', 'mk-card');
    sbTime.appendChild(h('h3', 'mk-card-h', 'Live Tempo & Duck'));
    var sbTpsRow = h('div', 'mk-row');
    ctl.sbTps = h('input'); ctl.sbTps.type = 'range'; ctl.sbTps.min = '2'; ctl.sbTps.max = '30'; ctl.sbTps.value = '10';
    ctl.sbTps.setAttribute('aria-label', 'Live tempo ticks per step');
    sbTpsRow.appendChild(ctl.sbTps);
    ctl.sbTpsOut = h('span', 'mk-out', 'Default');
    sbTpsRow.appendChild(ctl.sbTpsOut);
    ctl.sbTpsDef = button(sbTpsRow, 'Default (0)', 'mk-btn mk-sm');
    sbTime.appendChild(sbTpsRow);
    var sbDuckRow = h('div', 'mk-row');
    ctl.sbDuck = button(sbDuckRow, 'Duck 400ms', 'mk-btn mk-sm');
    sbTime.appendChild(sbDuckRow);
    sbGrid.appendChild(sbTime);

    // Sandbox Card 3: Runtime Lane Gains
    var sbGains = h('div', 'mk-card');
    sbGains.appendChild(h('h3', 'mk-card-h', 'Runtime Lane Gains'));
    var sbPresetRow = h('div', 'mk-row');
    ctl.sbMixFull = button(sbPresetRow, 'Full', 'mk-btn mk-sm');
    ctl.sbMixCalm = button(sbPresetRow, 'Calm/Explore', 'mk-btn mk-sm');
    ctl.sbMixCombat = button(sbPresetRow, 'Combat/Tension', 'mk-btn mk-sm');
    sbGains.appendChild(sbPresetRow);
    for (i = 0; i < 4; i++) {
      (function (lane) {
        var gr = h('div', 'mk-sb-vol');
        gr.appendChild(h('span', 'mk-sb-vl', LANE_SHORT[lane]));
        var vi = h('input'); vi.type = 'range'; vi.min = '0'; vi.max = '15'; vi.value = '15';
        vi.setAttribute('aria-label', 'Sandbox ' + LANE_TITLES[lane] + ' volume');
        var vo = h('span', 'mk-out', '15');
        gr.appendChild(vi); gr.appendChild(vo);
        sbGains.appendChild(gr);
        sbVolIn[lane] = vi; sbVolOut[lane] = vo;
        on(vi, 'input', function () { setLiveLaneVol(lane, +vi.value); });
      })(i);
    }
    sbGrid.appendChild(sbGains);

    // Sandbox Card 4: Section Jump & Cart Stinger Cue
    var sbNav = h('div', 'mk-card');
    sbNav.appendChild(h('h3', 'mk-card-h', 'Section Jump & Stinger Cue'));
    var sbQRow = h('div', 'mk-row');
    ctl.sbQuant = check(sbQRow, 'Quantized (next bar)');
    ctl.sbQuant.checked = true;
    ctl.sbQueued = h('span', 'mk-badge mk-queued', 'QUEUED');
    ctl.sbQueued.hidden = true;
    sbQRow.appendChild(ctl.sbQueued);
    sbNav.appendChild(sbQRow);
    ctl.sbSecBtns = h('div', 'mk-row mk-sb-secs');
    sbNav.appendChild(ctl.sbSecBtns);
    var sbCueRow = h('div', 'mk-row');
    ctl.sbCueSel = h('select');
    ctl.sbCueSel.setAttribute('aria-label', 'Game stinger tune');
    addOption(ctl.sbCueSel, '', 'No game stingers');
    sbCueRow.appendChild(ctl.sbCueSel);
    ctl.sbCueBtn = button(sbCueRow, 'Trigger Cue', 'mk-btn mk-sm');
    sbNav.appendChild(sbCueRow);
    sbGrid.appendChild(sbNav);

    // Sandbox Snippet Readout
    var sbSnipBox = h('div', 'mk-card mk-snippet-box');
    var sbSnipHead = h('div', 'mk-row mk-sb-head');
    sbSnipHead.appendChild(h('h3', 'mk-card-h', 'Live Ember Snippet'));
    ctl.sbCopy = button(sbSnipHead, 'Copy Snippet', 'mk-btn mk-sm');
    sbSnipBox.appendChild(sbSnipHead);
    ctl.sbSnippet = h('pre', 'mk-snippet', '// Live state matches written tune');
    sbSnipBox.appendChild(ctl.sbSnippet);
    pSandbox.appendChild(sbSnipBox);

    // Tab 4: Text
    var pText = h('div', 'mk-tab-panel mk-tab-text');
    pText.setAttribute('role', 'tabpanel');
    pText.hidden = true;
    drawer.appendChild(pText);
    tabPanels.text = pText;

    var lanes = h('div', 'mk-lanes');
    pText.appendChild(lanes);
    for (i = 0; i < 5; i++) {
      (function (lane) {
        var r = h('div', 'mk-lane');
        r.appendChild(h('span', 'mk-lane-t', LANE_TITLES[lane]));
        var inp = h('input', 'mk-lane-in'); inp.type = 'text';
        inp.setAttribute('autocomplete', 'off'); inp.setAttribute('spellcheck', 'false'); inp.setAttribute('aria-label', LANE_TITLES[lane] + ' row');
        r.appendChild(inp);
        var rb = button(r, 'Re-roll', 'mk-btn mk-reroll'); rb.setAttribute('aria-label', 'Re-roll ' + LANE_TITLES[lane]);
        if (lane < 4) {
          var ml = h('label', 'mk-chk'), mb = h('input'); mb.type = 'checkbox';
          mb.setAttribute('aria-label', 'Mute ' + LANE_TITLES[lane]);
          ml.appendChild(mb); ml.appendChild(h('span', '', 'Mute'));
          r.appendChild(ml);
          muteBox[lane] = mb;
          on(mb, 'change', function () { mutes[lane] = mb.checked; syncMuteUI(lane); });
        }
        var ll = h('label', 'mk-chk'), lb = h('input'); lb.type = 'checkbox'; lb.checked = locks[lane];
        lb.setAttribute('aria-label', 'Lock ' + LANE_TITLES[lane]);
        ll.appendChild(lb); ll.appendChild(h('span', '', 'Lock'));
        r.appendChild(ll);
        lockBox[lane] = lb;
        on(lb, 'change', function () { locks[lane] = lb.checked; syncLockUI(lane); });
        var msg = h('p', 'mk-note mk-err mk-lane-msg');
        r.appendChild(msg);
        lanes.appendChild(r);
        laneIn[lane] = inp; laneMsg[lane] = msg; laneBtn[lane] = rb;
        on(inp, 'input', function () { onLaneText(lane); });
        on(rb, 'click', function () { onReroll(lane); });
      })(i);
    }

    ctl.copyArea = h('textarea', 'mk-copy');
    ctl.copyArea.readOnly = true; ctl.copyArea.hidden = true;
    ctl.copyArea.setAttribute('aria-label', 'Tune text to copy');
    root.appendChild(ctl.copyArea);

    // ---- tune state & live sandbox sync -----------------------------------------------------------------------
    function tuneErrors() { return M.validate(tune); }
    function currentName() { return NAME_RE.test(ctl.name.value) ? ctl.name.value : null; }
    function named() { var t = M.revoice(tune, {}); t.name = ctl.name.value; t.id = t.name; return t; }

    function updateGenHint() {
      var lockedNames = [];
      for (var l = 0; l < 5; l++) if (locks[l]) lockedNames.push(LANE_SHORT[l]);
      ctl.genHint.textContent = lockedNames.length
        ? 'Regenerates unlocked lanes (keeping locked ' + lockedNames.join(', ') + ').'
        : 'Generates all 5 lanes fresh.';
    }
    function updateTabBadges() {
      var vt = curView();
      var vc = (vt && vt.vary) ? vt.vary.length : 0;
      tabBtns.vary.textContent = 'Vary Rules (' + vc + ')';
      tabBtns.sandbox.textContent = hasLiveOverrides() ? 'Live Sandbox *' : 'Live Sandbox';
    }
    function updateLiveSnippet() {
      ctl.sbSnippet.textContent = M.formatLiveSnippet(liveState, tune);
      updateTabBadges();
    }
    function setLiveLaneVol(lane, v) {
      var vv = Math.max(0, Math.min(15, Math.floor(v)));
      liveState.laneVol[lane] = vv;
      if (sbVolIn[lane]) { sbVolIn[lane].value = String(vv); sbVolOut[lane].textContent = String(vv); }
      if (mixVolIn[lane]) { mixVolIn[lane].value = String(vv); mixVolOut[lane].textContent = String(vv); }
      if (P && P.laneVol) P.laneVol(lane, vv);
      updateLiveSnippet();
    }
    function setLivePitch(semi, mode) {
      liveState.keyShift = Math.max(-24, Math.min(24, Math.floor(semi)));
      liveState.modeOvr = (mode >= 0 && mode <= 7) ? Math.floor(mode) : -1;
      ctl.sbSemi.value = String(Math.max(-12, Math.min(12, liveState.keyShift)));
      ctl.sbSemiOut.textContent = (liveState.keyShift > 0 ? '+' : '') + liveState.keyShift + ' st';
      ctl.sbMode.value = String(liveState.modeOvr);
      if (P && P.transpose) P.transpose(liveState.keyShift, liveState.modeOvr);
      updateLiveSnippet();
    }
    function setLiveTempo(tps) {
      liveState.tpsOvr = tps <= 0 ? 0 : Math.max(2, Math.min(30, Math.floor(tps)));
      ctl.sbTps.value = String(liveState.tpsOvr > 0 ? liveState.tpsOvr : effTps());
      ctl.sbTpsOut.textContent = liveState.tpsOvr > 0 ? (M.bpm(liveState.tpsOvr) + ' bpm (' + liveState.tpsOvr + ' tps)') : 'Default';
      if (P && P.tempo) P.tempo(liveState.tpsOvr);
      updateLiveSnippet();
    }
    function resetLiveState() {
      liveState.keyShift = 0; liveState.modeOvr = -1; liveState.tpsOvr = 0;
      liveState.laneVol = [15, 15, 15, 15];
      liveState.manualSec = false; liveState.secName = '';
      if (P && P.resetDyn) {
        P.resetDyn();
        if (auditionMode === 'loop') P.section(tune, activeSection, 0);
      }
      setLivePitch(0, -1);
      setLiveTempo(0);
      for (var l = 0; l < 4; l++) setLiveLaneVol(l, 15);
      ctl.sbQueued.hidden = true;
      refreshSandboxSections();
    }
    function applyLiveStateToPlayer() {
      if (!P) return;
      if (auditionMode === 'loop' && !liveState.manualSec) {
        if (P.section) P.section(tune, activeSection, 0);
      }
      if (!hasLiveOverrides()) return;
      if (liveState.keyShift !== 0 || liveState.modeOvr >= 0) P.transpose(liveState.keyShift, liveState.modeOvr);
      if (liveState.tpsOvr > 0) P.tempo(liveState.tpsOvr);
      for (var l = 0; l < 4; l++) if (liveState.laneVol[l] !== 15) P.laneVol(l, liveState.laneVol[l]);
      if (liveState.manualSec && liveState.secName) P.section(tune, liveState.secName, 0);
    }

    function setControlsFromTune(t) {
      var names = M.sectionNames ? M.sectionNames(t) : ['main'];
      if (names.indexOf(activeSection) < 0) activeSection = 'main';
      var vt = M.getSectionTune ? M.getSectionTune(t, activeSection) : t;
      ensureOption(ctl.key, vt.key, 'key ' + vt.key + ' (invalid)');
      ensureOption(ctl.mode, vt.mode, 'mode ' + vt.mode + ' (invalid)');
      ensureOption(ctl.lw, vt.lw, 'wave ' + vt.lw + ' (invalid)');
      ctl.key.value = String(vt.key);
      ctl.mode.value = String(vt.mode);
      ctl.mood.value = t.mood;
      ensureOption(ctl.tps, vt.tps, M.bpm(vt.tps) + ' bpm (' + vt.tps + ' ticks)');
      ctl.tps.value = String(vt.tps);
      ctl.glide.value = String(vt.glide !== undefined ? vt.glide : (t.glide !== undefined ? t.glide : 60));
      ctl.bw.value = String(vt.bw !== undefined ? vt.bw : 2);
      ctl.bv.value = String(vt.bw !== undefined ? vt.bv : 10);
      for (var fl = 0; fl < 3; fl++) {
        var fs = vt.flt && vt.flt[fl] ? vt.flt[fl] : null;
        ctl.flt[fl].type.value = String(fs ? fs.type : 0);
        if (fs) FLT_FIELDS.forEach(function (d) { ctl.flt[fl].num[d[0]].value = String(fs[d[0]]); });   // an off lane keeps what was typed
      }
      var nb = vt.chords.length;
      ensureOption(ctl.bars, nb, String(nb));
      ctl.bars.value = String(nb);
      ctl.seed.value = String(t.seed);
      ctl.seed.setAttribute('aria-invalid', 'false');
      ctl.drums.checked = /[1-7]/.test(vt.drums);
      ctl.arp.checked = /[234]/.test(vt.arp);
      ctl.lw.value = String(vt.lw);
      ctl.lv.value = String(vt.lv);
      ctl.lvOut.textContent = String(vt.lv);
      if (liveState.tpsOvr === 0) ctl.sbTps.value = String(effTps());
      refreshDynControls(t);
    }

    function refreshSectionTabs(t) {
      var names = M.sectionNames ? M.sectionNames(t) : ['main'];
      if (names.indexOf(activeSection) < 0) activeSection = 'main';
      offAll(secL);
      clear(ctl.secTabs);
      names.forEach(function (nm) {
        var diff = nm === 'main' ? { any: false } : M.sectionDiff(t, nm);
        var label = nm + (diff.any ? ' *' : '');
        var pb = button(ctl.secTabs, label, 'mk-btn mk-sm mk-sec-pill');
        pb.setAttribute('aria-pressed', nm === activeSection ? 'true' : 'false');
        onList(secL, pb, 'click', function () {
          renamingSec = false; ctl.renBox.hidden = true;
          activeSection = nm;
          if (playing && auditionMode === 'loop') toSection(activeSection, 0);
          setControlsFromTune(tune);
          refreshAll(-1);
        });
      });
      ctl.dupSec.disabled = !!(t.sections && t.sections.length >= 4);
      ctl.renSec.disabled = (activeSection === 'main');
      ctl.delSec.disabled = (activeSection === 'main');
      ctl.addSec.disabled = !!(t.sections && t.sections.length >= 4);
      if (activeSection === 'main') { renamingSec = false; ctl.renBox.hidden = true; }

      clear(ctl.secDiff);
      if (activeSection !== 'main') {
        var df = M.sectionDiff(t, activeSection);
        var fields = [
          ['key', 'Key'], ['mode', 'Mode'], ['tps', 'Tempo'], ['lw', 'Wave'], ['lv', 'Vol'],
          ['lead', 'Lead'], ['bass', 'Bass'], ['arp', 'Arp'], ['drums', 'Drums'], ['chords', 'Chords'], ['vary', 'Vary']
        ];
        var over = [];
        for (var k = 0; k < fields.length; k++) if (df[fields[k][0]]) over.push(fields[k]);
        ctl.secDiff.hidden = false;
        if (!over.length) {
          ctl.secDiff.appendChild(h('span', 'mk-hint', 'Section "' + activeSection + '" matches main on every field.'));
        } else {
          ctl.secDiff.appendChild(h('span', 'mk-fl', 'Overrides vs main:'));
          over.forEach(function (pair) {
            var rb = button(ctl.secDiff, pair[1] + ' [= main]', 'mk-btn mk-xs mk-reset-btn');
            rb.setAttribute('aria-label', 'Reset ' + pair[1] + ' to main');
            onList(secL, rb, 'click', function () {
              var nt = M.resetSectionField(tune, activeSection, pair[0]);
              setTune(nt);
              setControlsFromTune(tune);
              setResult('Reset ' + pair[1] + ' in ' + activeSection + ' to match main.');
            });
          });
          var ra = button(ctl.secDiff, 'All [= main]', 'mk-btn mk-xs mk-reset-btn');
          onList(secL, ra, 'click', function () {
            var nt = M.resetSectionField(tune, activeSection, 'all');
            setTune(nt);
            setControlsFromTune(tune);
            setResult('Reset ' + activeSection + ' to match main.');
          });
        }
      } else {
        ctl.secDiff.hidden = true;
      }
    }

    function refreshOrderStrip(t) {
      offAll(ordL);
      clear(ctl.orderStrip);
      var list = (t.order && t.order.length) ? t.order : [];
      function commitOrder(nextList) {
        var nt = M.revoice(tune, {});
        if (nextList.length) nt.order = nextList; else delete nt.order;
        setTune(nt);
      }
      if (!list.length) {
        ctl.orderStrip.appendChild(h('span', 'mk-hint', 'No song order (loops current section)'));
      }
      list.forEach(function (entry, idx) {
        if (idx > 0) ctl.orderStrip.appendChild(h('span', 'mk-ord-arr', '->'));
        var pill = h('span', 'mk-ord-pill');
        var isCur = playing && auditionMode === 'song' && P && P.dyn && !P.dyn.manualSec && P.dyn.orderIdx === idx;
        if (isCur) pill.className += ' mk-ord-active';
        var bText = entry.bars > 0 ? ('x' + entry.bars) : 'auto';
        if (isCur) {
          var tgt = entry.bars > 0 ? entry.bars : M.getSectionTune(t, entry.sec).chords.length;
          bText += ' (' + Math.min(tgt, (P.dyn.secBarsDone || 0) + 1) + '/' + tgt + ')';
        }
        var sb = button(pill, entry.sec + ' ' + bText, 'mk-btn mk-xs mk-ord-sec');
        onList(ordL, sb, 'click', function () {
          activeSection = entry.sec;
          setControlsFromTune(tune);
          refreshAll(-1);
        });
        var minus = button(pill, '-', 'mk-btn mk-xs');
        minus.setAttribute('aria-label', 'Decrease bars of step ' + (idx + 1));
        onList(ordL, minus, 'click', function () {
          var next = list.map(function (e) { return { sec: e.sec, bars: e.bars }; });
          var curB = next[idx].bars;
          next[idx].bars = curB <= 1 ? 0 : curB - 1;
          commitOrder(next);
        });
        var plus = button(pill, '+', 'mk-btn mk-xs');
        plus.setAttribute('aria-label', 'Increase bars of step ' + (idx + 1));
        onList(ordL, plus, 'click', function () {
          var next = list.map(function (e) { return { sec: e.sec, bars: e.bars }; });
          var curB = next[idx].bars;
          next[idx].bars = curB === 0 ? 1 : Math.min(64, curB + 1);
          commitOrder(next);
        });
        var left = button(pill, '<', 'mk-btn mk-xs');
        left.disabled = idx === 0;
        left.setAttribute('aria-label', 'Move step ' + (idx + 1) + ' left');
        onList(ordL, left, 'click', function () {
          if (idx === 0) return;
          var next = list.map(function (e) { return { sec: e.sec, bars: e.bars }; });
          var tmp = next[idx - 1]; next[idx - 1] = next[idx]; next[idx] = tmp;
          commitOrder(next);
        });
        var right = button(pill, '>', 'mk-btn mk-xs');
        right.disabled = idx === list.length - 1;
        right.setAttribute('aria-label', 'Move step ' + (idx + 1) + ' right');
        onList(ordL, right, 'click', function () {
          if (idx >= list.length - 1) return;
          var next = list.map(function (e) { return { sec: e.sec, bars: e.bars }; });
          var tmp = next[idx + 1]; next[idx + 1] = next[idx]; next[idx] = tmp;
          commitOrder(next);
        });
        var del = button(pill, 'x', 'mk-btn mk-xs');
        del.setAttribute('aria-label', 'Remove step ' + (idx + 1));
        onList(ordL, del, 'click', function () {
          var next = list.filter(function (_, j) { return j !== idx; }).map(function (e) { return { sec: e.sec, bars: e.bars }; });
          commitOrder(next);
        });
        ctl.orderStrip.appendChild(pill);
      });
      var addStep = button(ctl.orderStrip, '+ Step', 'mk-btn mk-xs');
      addStep.disabled = list.length >= 15;
      onList(ordL, addStep, 'click', function () {
        if (list.length >= 15) return;
        var next = list.map(function (e) { return { sec: e.sec, bars: e.bars }; });
        var vt = curView();
        next.push({ sec: activeSection, bars: vt.chords.length });
        commitOrder(next);
      });
    }

    function refreshSandboxSections() {
      offAll(sbSecL);
      clear(ctl.sbSecBtns);
      var names = M.sectionNames ? M.sectionNames(tune) : ['main'];
      var autoB = button(ctl.sbSecBtns, 'Auto order', 'mk-btn mk-sm');
      autoB.setAttribute('aria-pressed', !liveState.manualSec ? 'true' : 'false');
      onList(sbSecL, autoB, 'click', function () {
        liveState.manualSec = false; liveState.secName = '';
        toSection('', liveState.quantized ? 1 : 0);
        ctl.sbQueued.hidden = true;
        refreshSandboxSections();
        updateLiveSnippet();
      });
      names.forEach(function (nm) {
        var sb = button(ctl.sbSecBtns, nm, 'mk-btn mk-sm');
        sb.setAttribute('aria-pressed', (liveState.manualSec && liveState.secName === nm) ? 'true' : 'false');
        onList(sbSecL, sb, 'click', function () {
          liveState.manualSec = true; liveState.secName = nm;
          if (P && P.section) {
            toSection(nm, liveState.quantized ? 1 : 0);
            ctl.sbQueued.hidden = !(P.dyn && P.dyn.pendingSec >= 0);
          }
          refreshSandboxSections();
          updateLiveSnippet();
        });
      });
    }

    function refreshVaryCards() {
      var vt = curView();
      var vs = (playing && P && P.varyState) ? P.varyState() : null;
      var curPlayBar8 = (vs && playingSecName() === activeSection) ? (vs.barCount % 8) : -1;
      for (var l = 0; l < 4; l++) {
        var c = varyCards[l], vr = varyRuleOf(vt, l);
        c.en.checked = !!vr;
        if (vr) {
          c.every.value = String(vr.every);
          c.forBars.value = String(vr.forBars || 0);
          c.mode.value = String(vr.mode || 0);
          c.hasSeed.checked = !!vr.hasSeed;
          c.seed.value = String(vr.seed || 0);
          c.seed.disabled = !vr.hasSeed;
          c.every.disabled = false; c.forBars.disabled = false; c.mode.disabled = false;
          c.st.textContent = (vs && vs.active[l] && playingSecName() === activeSection) ? 'VARY *' : 'On';
          c.st.className = 'mk-vary-st' + ((vs && vs.active[l] && playingSecName() === activeSection) ? ' mk-vary-live' : ' mk-vary-on');
          if (vr.forBars > 0) {
            c.sum.textContent = 'Plays ' + vr.every + (vr.every === 1 ? ' bar' : ' bars') + ' written, varies ' + vr.forBars + (vr.forBars === 1 ? ' bar' : ' bars') + ', returns to written.';
          } else {
            c.sum.textContent = 'Mutates continuously every ' + vr.every + (vr.every === 1 ? ' bar.' : ' bars.');
          }
          c.doc.textContent = (M.VARY_DOCS[vr.mode || 0] && M.VARY_DOCS[vr.mode || 0][l]) || '';
        } else {
          c.every.disabled = true; c.forBars.disabled = true; c.mode.disabled = true;
          c.seed.disabled = true;
          c.st.textContent = 'Off';
          c.st.className = 'mk-vary-st';
          c.sum.textContent = 'Off (plays written roll only).';
          c.doc.textContent = (M.VARY_DOCS[+c.mode.value || 0] && M.VARY_DOCS[+c.mode.value || 0][l]) || '';
        }
        for (var b = 0; b < 8; b++) {
          var g = vr ? M.varyGen(vr, b) : 0;
          var cell = c.strip[b];
          cell.textContent = g > 0 ? ((b + 1) + ':v' + g) : String(b + 1);
          cell.className = 'mk-vbar' + (g > 0 ? ' mk-vbar-mut' : '') + (b === curPlayBar8 ? ' mk-vbar-now' : '');
        }
      }
      updateVaryBadges();
      updateTabBadges();
    }

    function updateVaryBadges() {
      var vt = curView();
      var vs = (playing && P && P.varyState) ? P.varyState() : null;
      var sameSec = playing && playingSecName() === activeSection;
      for (var l = 0; l < 4; l++) {
        var vr = varyRuleOf(vt, l);
        var live = !!(sameSec && vs && vs.active[l]);
        var vb = mixVaryBadge[l];
        if (live) {
          vb.hidden = false;
          vb.textContent = 'VARY *';
          vb.className = 'mk-vary-badge mk-vary-live';
        } else if (vr) {
          vb.hidden = false;
          vb.textContent = 'vary';
          vb.className = 'mk-vary-badge';
        } else {
          vb.hidden = true;
          vb.textContent = '';
          vb.className = 'mk-vary-badge';
        }
      }
    }

    function refreshDynControls(t) {
      var names = M.sectionNames ? M.sectionNames(t) : ['main'];
      if (names.indexOf(activeSection) < 0) activeSection = 'main';
      clear(ctl.section);
      for (var k = 0; k < names.length; k++) addOption(ctl.section, names[k], names[k]);
      ctl.section.value = activeSection;
      ctl.order.value = M.formatOrder ? M.formatOrder(t) : '';
      ctl.order.setAttribute('aria-invalid', 'false');
      var nb = curView().chords.length;
      ctl.doubleBars.disabled = nb > 4;
      ctl.halveBars.disabled = nb < 2;
      refreshSectionTabs(t);
      refreshOrderStrip(t);
      refreshSandboxSections();
      refreshVaryCards();
    }

    function readParams(extra) {
      var seed = +ctl.seed.value;
      if (!(seed >= 0 && seed <= 999999 && Math.floor(seed) === seed)) seed = tune ? tune.seed : 1;
      var p = {
        name: currentName() || 'town', key: +ctl.key.value, mode: +ctl.mode.value, mood: ctl.mood.value,
        tps: +ctl.tps.value, bars: +ctl.bars.value, seed: seed, drums: ctl.drums.checked, arp: ctl.arp.checked,
        lw: +ctl.lw.value, lv: +ctl.lv.value
      };
      if (extra) for (var k in extra) p[k] = extra[k];
      return p;
    }
    function setTune(t, skipLane) {
      codeUndoAt = codeRedoAt = -1;
      tune = t;
      undo.push(t);
      refreshAll(skipLane === undefined ? -1 : skipLane);
    }
    function commitSec(nextSec, skipLane) {
      var full = M.setSectionTune ? M.setSectionTune(tune, activeSection, nextSec) : nextSec;
      setTune(full, skipLane);
    }
    function generate(extra) {
      var p = readParams(extra);
      if (p.bars !== 1 && p.bars !== 2 && p.bars !== 4 && p.bars !== 8) { setResult('Generate needs 1, 2, 4 or 8 bars.'); return; }
      var anyLock = locks[0] || locks[1] || locks[2] || locks[3] || locks[4];
      var vt = curView();
      if (anyLock && M.canReroll(vt) && p.bars === vt.chords.length && !(extra && extra.ignoreLocks)) {
        var lock = { lead: locks[0], bass: locks[1], arp: locks[2], drums: locks[3], chords: locks[4] };
        var nextSec = M.retargetTune(vt, Object.assign({}, p, { lock: lock }));
        var full = M.setSectionTune(tune, activeSection, nextSec);
        full.mood = p.mood; full.seed = p.seed;
        setTune(full);
        setControlsFromTune(tune);
        return;
      }
      activeSection = 'main';
      var made = M.generate(p), kept = activeSection === 'main' && tune.x ? M.resizeBars(Object.assign(M.getSectionTune(tune, 'main')), made.chords.length, 'main').x : null;
      if (kept) made.x = kept;                         // what this tool has no knob for stays
      setTune(made);
      setControlsFromTune(tune);
    }
    function randomSeed() { return Math.floor(Math.random() * 1000000) % 1000000; }

    // ---- refresh the pieces -----------------------------------------------------------------------------------
    function refreshLanes(skip) {
      var errs = tuneErrors(), pm = [], vt = curView();
      for (var q = 0; q < errs.length; q++) if (typeof errs[q].lane === 'string') pm.push(errs[q].msg);
      ctl.paramMsg.textContent = pm.join('. ');
      var canRR = M.canReroll(vt);
      for (var l = 0; l < 5; l++) {
        if (l !== skip) laneIn[l].value = l === 3 ? vt.drums.replace(/0/g, '.') : vt[LANE_KEYS[l]];
        var e = null;
        if (activeSection === 'main') {
          for (var k = 0; k < errs.length; k++) if (errs[k].lane === l) { e = errs[k]; break; }
        }
        showLaneError(l, e);
        laneBtn[l].disabled = !canRR;
        if (mixRollBtn[l]) mixRollBtn[l].disabled = !canRR;
      }
      refreshDynControls(tune);
    }
    function showLaneError(l, e) {
      laneIn[l].setAttribute('aria-invalid', e ? 'true' : 'false');
      laneMsg[l].textContent = e ? e.msg : '';
    }
    function refreshChords() {
      var vt = curView(), nb = bars(), key = activeSection + ':' + nb + ':' + vt.mode, b;
      if (key === chordKey) {
        for (b = 0; b < nb; b++) { var cv = vt.chords.charCodeAt(b) - 48; chordSels[b].value = String(cv >= 0 && cv <= 6 ? cv : 0); }
        return;
      }
      chordKey = key; chordSels = [];
      offAll(chordL);
      clear(ctl.chords);
      for (b = 0; b < nb; b++) {
        (function (bar) {
          var s = h('select'), c = vt.chords.charCodeAt(bar) - 48;
          for (var d = 0; d < 7; d++) addOption(s, d, roman(vt.mode, d));
          s.value = String(c >= 0 && c <= 6 ? c : 0);
          s.setAttribute('aria-label', 'Chord of bar ' + (bar + 1));
          var lab = h('label', 'mk-f mk-chord');
          lab.appendChild(h('span', 'mk-fl', 'Bar ' + (bar + 1)));
          lab.appendChild(s);
          ctl.chords.appendChild(lab);
          chordSels.push(s);
          onList(chordL, s, 'change', function () { commitSec(M.setChord(curView(), bar, +s.value)); });
        })(b);
      }
    }
    function refreshGutter() {
      var vt = curView(), mask = M.MODES[vt.mode] ? M.MODES[vt.mode].mask : 127;
      for (var r = 0; r < ROLL_ROWS; r++) {
        var gr = gutterRows[r];
        gr.style.height = rh + 'px';
        gr.style.lineHeight = rh + 'px';
        if (r < LEAD_ROWS) {
          var d = LEAD_ROWS - 1 - r, inScale = ((mask >> (d % 7)) & 1) !== 0;
          gr.textContent = degCharOf(d) + ' ' + noteWithOct(d);
          gr.className = 'mk-gutter-r' + (inScale ? '' : ' mk-gutter-dim');
        } else if (r < LEAD_ROWS + BASS_ROWS) {
          gr.textContent = BASS_ROW_LABELS[r - LEAD_ROWS];
          gr.className = 'mk-gutter-r';
        } else if (r < LEAD_ROWS + BASS_ROWS + ARP_ROWS) {
          gr.textContent = ARP_ROW_LABELS[r - LEAD_ROWS - BASS_ROWS];
          gr.className = 'mk-gutter-r';
        } else {
          gr.textContent = DRUM_ROW_LABELS[r - LEAD_ROWS - BASS_ROWS - ARP_ROWS];
          gr.className = 'mk-gutter-r';
        }
      }
      gutterHdr.style.height = HDR_H + 'px';
      gutterHdr.style.lineHeight = HDR_H + 'px';
    }
    function updateMeter() {
      var vt = curView(), nb = bars(), et = effTps(), ticks = nb * 16 * et;
      var sim = et === vt.tps ? vt : Object.assign({}, vt, { tps: et });
      var v = M.voices(M.simulate(sim, ticks)).max;
      var warn = v > VOICE_LIMIT;
      ctl.meter.textContent = 'Voices: ' + v + ' of ' + VOICE_LIMIT + (warn ? ' (too many)' : '');
      ctl.meter.className = 'mk-meter' + (warn ? ' mk-meter-warn' : '');
      var varyTag = (vt.vary && vt.vary.length) ? ', vary ' + vt.vary.length : '';
      var secTag = (tune.sections && tune.sections.length) ? ', ' + (tune.sections.length + 1) + ' sec' : '';
      ctl.info.textContent = M.bpm(et) + ' bpm, loop ' + (ticks / 60).toFixed(1) + ' s' + varyTag + secTag;
      ctl.fit.disabled = !warn;
    }
    // a block this tool wrote, by its name: the name decides which one "Update in code" means
    function tuneElsewhere(name) {
      for (var k = 0; k < elsewhere.length; k++) if (!elsewhere[k].free && elsewhere[k].name === name && elsewhere[k].ok) return elsewhere[k];
      return null;
    }
    function tuneHere(name) {
      for (var k = 0; k < blocks.length; k++) if (!blocks[k].free && blocks[k].name === name && blocks[k].ok) return true;
      return false;
    }
    function updateButtons() {
      var ro = !!host.readOnly();
      var exists = !!opened || tuneHere(ctl.name.value);
      var away = exists ? null : tuneElsewhere(ctl.name.value);
      ctl.insert.textContent = exists ? 'Update in code' : away ? 'Open ' + away.name + ' (' + away.path + ')' : 'Insert into code';
      ctl.insert.disabled = ro && !away;
      ctl.callBox.disabled = exists;
      ctl.insert.title = ro ? readOnlyWhy() : '';
    }
    function refreshAlso() {
      var also = M.alsoIn(tune);
      ctl.also.hidden = !also.length;
      ctl.also.textContent = also.length ? 'Also in this tune: ' + also.join(', ') + '. It is played and stays in the code; there is no knob for it here.' + (earFailed() ? ' This browser plays the tune without it here, the game plays it.' : '') : '';
    }
    function earFailed() { return earAsked && earDone && !ear; }
    function refreshAll(skipLane) {
      refreshAlso();
      refreshLanes(skipLane);
      refreshChords();
      layout();
      refreshGutter();
      updateMeter();
      updateButtons();
      updateLiveSnippet();
      draw();
    }

    // ---- the tunes in this cart -------------------------------------------------------------------------------
    function otherFiles() { return host.otherFiles ? host.otherFiles() : []; }
    function nextFreeName() {
      var used = {};
      for (var k = 0; k < blocks.length; k++) used[blocks[k].name] = true;
      for (var f = 0; f < elsewhere.length; f++) used[elsewhere[f].name] = true;
      if (!used.town) return 'town';
      for (var n = 2; n < 1000; n++) if (!used['song' + n]) return 'song' + n;
      return 'town';
    }
    // every tune of a file: the blocks this tool wrote (start..end is the whole block), and every text r"""tune NAME ...""" that stands in a function of the author's own
    // (free: start..end is the text between the quotes)
    function tunesIn(src, path) {
      var out = M.findBlocks(src);
      out.forEach(function (b) { b.path = path; b.src = src; });
      (EP.MusicFind ? EP.MusicFind.find(src) : []).forEach(function (t) {
        // a block that was changed by hand until this tool no longer knows its form still holds a tune: that text is taken like any other
        var blk = t.inBlock ? out.filter(function (b) { return !b.free && b.start < t.start && b.end > t.end; })[0] : null;
        if (t.inBlock && (!blk || blk.ok || !M.parseText(t.text).tune)) return;
        if (blk) out.splice(out.indexOf(blk), 1);
        var p = M.parseText(t.text);
        out.push({ name: t.name, path: path, src: src, line: t.line, start: t.start, end: t.end, ok: !!p.tune, error: p.tune ? null : { line: p.errLine || 1, msg: String(p.error).replace(/^line \d+: /, '') }, free: true, fn: t.fn, text: t.text });
      });
      return out.sort(function (a, b) { return a.start - b.start; });
    }
    function tuneOf(b) { var t = b.free ? M.parseText(b.text).tune : M.parse(b.src.slice(b.start, b.end)).tune; return t ? M.whole(t) : null; }
    function keyOf(b) { return (b.free ? 'f|' : 'b|') + b.path + '|' + b.name + '|' + b.line; }
    function describeBlock(b) {
      var text = b.name, warn = '';
      if (!b.ok) warn = 'cannot be read: line ' + (b.error ? b.error.line : '?') + ': ' + (b.error ? b.error.msg : 'unknown');
      else {
        var t = tuneOf(b);
        if (t) {
          var nb = t.chords.length;
          text += ' - ' + nb + (nb === 1 ? ' bar, ' : ' bars, ') + M.bpm(t.tps) + ' bpm' + ((t.vary && t.vary.length) ? ', vary' : '');
          var errs = M.validate(t);
          if (errs.length) warn = 'warning: ' + errs[0].msg;
        }
      }
      return { text: text, warn: warn };
    }
    // where the game plays it: the functions that call the block, or the one the text stands in
    function playedIn(b) {
      if (b.free) return b.fn ? 'in ' + b.fn + '()' : '';
      var fns = [], re = new RegExp('\\btune_' + b.name + '\\s*\\(', 'g');
      [{ text: ext.ta.value }].concat(otherFiles()).forEach(function (f) {
        var idx = null, m;
        re.lastIndex = 0;
        while ((m = re.exec(f.text))) {
          idx = idx || (EP.Sym && EP.Sym.index ? EP.Sym.index(f.text) : null);
          var fn = idx && EP.Sym.fnAt ? EP.Sym.fnAt(idx, m.index) : null;
          if (fn && fn.name !== 'tune_' + b.name && fns.indexOf(fn.name) < 0) fns.push(fn.name);
        }
      });
      return fns.length ? 'played in ' + fns.slice(0, 3).join('(), ') + '()' + (fns.length > 3 ? ' and more' : '') : 'not played yet: call tune_' + b.name + '()';
    }
    function refreshBlocks() {
      var src = ext.ta.value;
      seenVersion = ext.version !== undefined ? ext.version : src;
      blocks = tunesIn(src, '');
      elsewhere = [];
      otherFiles().forEach(function (f) { elsewhere = elsewhere.concat(tunesIn(f.text, f.path)); });
      if (!nameTouched && openedFrom === null && !opened) ctl.name.value = nextFreeName();
      var all = blocks.concat(elsewhere);
      offAll(listL); hearBtns = [];
      clear(ctl.list);
      clear(ctl.tunesPick);
      showNone();
      addOption(ctl.tunesPick, '', 'Tunes (' + all.length + ')');
      clear(ctl.sbCueSel);
      var cueCount = 0;
      if (changed() && !desk) parkedRow({ name: ctl.name.value }, function () { goDesk(); });
      parked.forEach(function (p, i) { parkedRow(p, function () { takeBack(i); }); });
      all.forEach(function (b, i) {
        var d = describeBlock(b), li = h('li', 'mk-item');
        var hb = button(li, '', 'mk-btn mk-hear');
        hb.setAttribute('data-key', keyOf(b)); hb.disabled = !b.ok;
        hearBtns.push(hb);
        onList(listL, hb, 'click', function () { hear(b); });
        var body = h('div', 'mk-item-b'), more = h('div', 'mk-item-m'), where = [b.ok ? playedIn(b) : '', b.path].filter(Boolean).join(', ');
        li.appendChild(body); body.appendChild(h('span', 'mk-item-t', d.text)); body.appendChild(more);
        if (b.ok) more.appendChild(h('span', 'mk-item-in', playedIn(b)));
        if (b.path) more.appendChild(h('span', 'mk-item-file', b.path));
        if (d.warn) more.appendChild(h('span', 'mk-badge', d.warn));
        var ob = button(li, 'Change', 'mk-btn mk-open');
        ob.setAttribute('aria-label', 'Change ' + b.name + (where ? ', ' + where : ''));
        ob.disabled = !b.ok;
        onList(listL, ob, 'click', function () { openIt(b); });
        if (host.goTo) { var gb = button(li, '', 'mk-btn mk-goto'); gb.title = 'Show it in the code'; gb.setAttribute('aria-label', 'Show ' + b.name + ' in the code'); if (EP.Ui && EP.Ui.icon) gb.appendChild(EP.Ui.icon('code')); onList(listL, gb, 'click', function () { host.goTo(b.path, b.line); }); }
        ctl.list.appendChild(li);
        if (b.ok) {
          var label = b.name + (b.path ? ' (' + b.path + ')' : '');
          addOption(ctl.tunesPick, String(i), label);
          addOption(ctl.sbCueSel, String(i), label);
          cueCount++;
        }
      });
      refreshHear();
      if (!cueCount) addOption(ctl.sbCueSel, '', 'No game stingers');
      ctl.sbCueBtn.disabled = cueCount === 0;
      ctl.tunesPick.value = '';
      updateButtons();
      updateTabBadges();
    }
    function parkedRow(p, go) {
      var li = h('li', 'mk-item mk-parked');
      var body = h('div', 'mk-item-b'), more = h('div', 'mk-item-m');
      li.appendChild(body); body.appendChild(h('span', 'mk-item-t', p.name)); body.appendChild(more); more.appendChild(h('span', 'mk-item-in', 'changed, not in the code yet'));
      onList(listL, button(li, 'Go on', 'mk-btn mk-open'), 'click', go);
      ctl.list.appendChild(li);
    }
    function refreshHear() {
      var l = hearBtns;
      for (var k = 0; k < l.length; k++) {
        var now = playing && l[k].getAttribute('data-key') === hearing, nm = l[k].getAttribute('data-key').split('|')[2];
        clear(l[k]);
        if (EP.Ui && EP.Ui.icon) l[k].appendChild(EP.Ui.icon(now ? 'stop' : 'play'));
        l[k].setAttribute('aria-label', (now ? 'Stop ' : 'Hear ') + nm); l[k].setAttribute('aria-pressed', now ? 'true' : 'false');
      }
    }
    // a tune of the list, played without putting it on the desk
    function hear(b) {
      var was = hearing;
      stop();
      if (was === keyOf(b)) return;
      var t = tuneOf(b);
      if (!t) return;
      mineBack = { tune: tune, section: activeSection, mode: auditionMode };
      tune = t; activeSection = 'main'; auditionMode = 'song'; hearing = keyOf(b);
      play();
      if (!playing) endHearing();
      refreshHear();
    }
    function endHearing() {
      if (!mineBack) return;
      tune = mineBack.tune; activeSection = mineBack.section; auditionMode = mineBack.mode; mineBack = null; hearing = '';
      refreshHear();
    }

    // ---- the desk and the list ---------------------------------------------------------------------------------
    function changed() { return deskText !== '' && tuneText(tune) !== deskText; }
    function goHome() { stop(); desk = false; refreshBlocks(); if (ctl.another.focus && !some.hidden) ctl.another.focus(); }
    function goDesk() {
      var was = home.contains && home.contains(doc.activeElement);
      desk = true; showNone(); refreshAll(-1);
      if (was && ctl.play.focus) ctl.play.focus();                     // the button that was pressed is gone: its keys (Ctrl+Z, Esc) go on here
    }
    // what is on the desk and not in the code is set aside, never thrown away
    function setAside() {
      if (!changed()) return;
      parked.unshift({ name: ctl.name.value, tune: tune, openedFrom: openedFrom, opened: opened, text: deskText });
      parked.length = Math.min(parked.length, 6);
    }
    function takeBack(i) {
      var p = parked.splice(i, 1)[0];
      stop(); setAside();
      putOnDesk(p.tune, p.name, p.openedFrom, p.opened); deskText = p.text;
      goDesk();
    }
    function putOnDesk(t, name, from, free) {
      undo = M.makeUndo(UNDO_LIMIT);
      openedFrom = from; opened = free; nameTouched = !!(from || free); activeSection = 'main';
      ctl.name.value = name;
      ctl.name.setAttribute('aria-invalid', 'false'); ctl.nameMsg.textContent = '';
      ctl.preset.value = '';
      setControlsFromTune(t);
      setTune(t);
      deskText = tuneText(tune);
    }
    function newTune() {
      stop();
      if (desk || openedFrom !== null || opened || changed()) {
        setAside();
        var nm = nextFreeName();
        putOnDesk(M.generate(M.presetParams(0, { name: nm })), nm, null, null);
        ctl.preset.value = '0';
      }
      goDesk();
      if (ctl.preset.focus) ctl.preset.focus();
    }
    function openIt(b) {
      if (b.free) openFree(b); else if (b.path) openElsewhere(b.path, b.name); else openBlock(b.name);
    }
    function openFree(b) {
      var t = tuneOf(b);
      if (!t) return;
      stop(); setAside();
      putOnDesk(t, b.name, null, { name: b.name, text: b.text, fn: b.fn });
      setResult('Opened ' + b.name + (b.fn ? ', which ' + b.fn + '() plays.' : '.'));
      goDesk();
    }
    // what was written is what the desk holds from now on: a section that takes a lane or a filter from the tune has changed with it
    function takeWritten(t) {
      if (t) { t = M.whole(t); t.gen = tune.gen; t.mood = tune.mood; t.seed = tune.seed; t.rolls = tune.rolls; if (tuneText(t) !== tuneText(tune)) { tune = t; refreshAll(-1); } }
      deskText = tuneText(tune);
    }
    // the text of a tune in the author's own function, written over in place: what stands round it, and how far its lines go in, stay
    function writeFree() {
      syncSource();
      var all = blocks.concat(elsewhere), at = null;
      for (var k = 0; k < all.length && !at; k++) if (all[k].free && all[k].name === opened.name && all[k].text === opened.text) at = all[k];
      if (!at) { setResult('This tune was changed in the code in the meantime. Open it from All tunes again; what you have here is kept there.'); return; }
      if (at.path) { if (host.openFile) host.openFile(at.path, writeFree); return; }
      if (host.readOnly()) { setResult(readOnlyWhy() + ' The tune cannot be changed.'); return; }
      if (!currentName()) { setResult('The tune name must be a lowercase letter followed by up to 23 lowercase letters, digits or _.'); return; }
      var old = at.text, next = M.rewrite(old, named());
      if (next === old) { setResult(opened.name + ' is already like this in the code.'); return; }
      var r = EP.MusicFind.replace(at.src, at, next);
      if (r.error) { setResult(r.error); return; }
      ext.apply(at.start, at.end, next, at.start, at.start, 'music');
      codeUndoAt = ext.version; codeRedoAt = -1;
      opened = { name: ctl.name.value, text: next, fn: at.fn };
      takeWritten(M.parseText(next).tune);
      refreshBlocks();
      setResult('Changed ' + opened.name + (at.fn ? ' in ' + at.fn + '()' : '') + '. Ctrl+Z undoes it.');
    }
    function openElsewhere(path, name) {
      if (!host.openFile) return;
      host.openFile(path, function () { openBlock(name); });
    }
    function syncSource() {
      var v = ext.version !== undefined ? ext.version : ext.ta.value;
      if (v !== seenVersion) refreshBlocks();
    }
    function openBlock(name) {
      syncSource();
      var src = ext.ta.value;
      for (var k = 0; k < blocks.length; k++) {
        if (blocks[k].free || blocks[k].name !== name) continue;
        var p = M.parse(src.slice(blocks[k].start, blocks[k].end));
        if (!p.tune) { setResult('Line ' + p.error.line + ': ' + p.error.msg); return; }
        stop(); setAside();
        var undoAt = codeUndoAt, redoAt = codeRedoAt;
        putOnDesk(M.whole(p.tune), name, name, null);
        codeUndoAt = undoAt; codeRedoAt = redoAt;
        setResult('Opened tune_' + name + '.');
        goDesk();
        return;
      }
      setResult('That tune is no longer in the code.');
    }
    function caretBlock() {
      var c = ext.ta.selectionStart | 0;
      for (var k = 0; k < blocks.length; k++) if (blocks[k].ok && c >= blocks[k].start && c < blocks[k].end) return blocks[k];
      return null;
    }

    // ---- edits --------------------------------------------------------------------------------------------------
    function customPreset() { ctl.preset.value = ''; }
    function onRevoice(which) {
      customPreset();
      var ch = {};
      ch[which] = +ctl[which].value;
      commitSec(M.revoice(curView(), ch));
    }
    function onLaneText(lane) {
      var cand = M.setRow(curView(), lane, laneIn[lane].value);
      var full = M.setSectionTune ? M.setSectionTune(tune, activeSection, cand) : cand;
      var ce = M.validate(full), mine = null, k;
      if (activeSection === 'main') for (k = 0; k < ce.length; k++) if (ce[k].lane === lane) { mine = ce[k]; break; }
      var curBad = tuneErrors().length > 0;
      if (!ce.length || (curBad && !mine && activeSection === 'main')) {
        setTune(full, lane);
        return;
      }
      showLaneError(lane, mine || ce[0]);
    }
    function onReroll(lane) {
      var vt = curView();
      if (!M.canReroll(vt)) { setResult('Re-roll works on tunes of 1, 2, 4 or 8 bars.'); return; }
      commitSec(M.reroll(vt, lane));
    }
    function rowInfo(r) {
      if (r < LEAD_ROWS) return { name: 'lead', deg: LEAD_ROWS - 1 - r, val: undefined, lane: 0 };
      if (r < LEAD_ROWS + BASS_ROWS) return { name: 'bass', deg: 0, val: BASS_ROWS_VAL[r - LEAD_ROWS], lane: 1 };
      if (r < LEAD_ROWS + BASS_ROWS + ARP_ROWS) return { name: 'arp', deg: 0, val: ARP_ROWS_VAL[r - LEAD_ROWS - BASS_ROWS], lane: 2 };
      return { name: DRUM_ROWS_NAME[r - LEAD_ROWS - BASS_ROWS - ARP_ROWS], deg: 0, val: undefined, lane: 3 };
    }
    function rollEdit(step, r, tl) {
      var info = rowInfo(r), vt = curView();
      var nextSec = M.editCell(vt, { row: info.name, step: step, deg: info.deg, val: info.val }, tl);
      if (tuneText(nextSec) !== tuneText(vt)) commitSec(nextSec);
    }
    function onUndo(redo) {
      if (typeof ext.version === 'number' && (redo ? codeRedoAt : codeUndoAt) === ext.version) {
        if (redo ? ext.redo() : ext.undo()) {
          codeUndoAt = redo ? ext.version : -1; codeRedoAt = redo ? -1 : ext.version;
          refreshBlocks();
          if (!root.contains(doc.activeElement)) ctl.insert.focus();
          return;
        }
      }
      var t = redo ? undo.redo() : undo.undo();
      if (!t) return;
      codeUndoAt = codeRedoAt = -1;
      tune = t;
      setControlsFromTune(t);
      refreshAll(-1);
    }

    // ---- the 25-row piano roll --------------------------------------------------------------------------------
    function layout() {
      var coarse = !!(win.matchMedia && win.matchMedia('(pointer: coarse)').matches);
      cw = coarse ? 24 : 14; rh = coarse ? 22 : 12;
      dpr = Math.min(2, win.devicePixelRatio || 1);
      var n = bars() * 16, w = LBL_W + n * cw, hh = HDR_H + ROLL_ROWS * rh;
      var pw = Math.round(w * dpr), ph = Math.round(hh * dpr);
      if (canvas.width !== pw) canvas.width = pw;
      if (canvas.height !== ph) canvas.height = ph;
      canvas.style.width = w + 'px'; canvas.style.height = hh + 'px';
      if (mixBand[4]) mixBand[4].style.height = HDR_H + 'px';
      if (mixBand[0]) mixBand[0].style.height = (LEAD_ROWS * rh) + 'px';
      if (mixBand[1]) mixBand[1].style.height = (BASS_ROWS * rh) + 'px';
      if (mixBand[2]) mixBand[2].style.height = (ARP_ROWS * rh) + 'px';
      if (mixBand[3]) mixBand[3].style.height = (DRUM_ROWS * rh) + 'px';
      if (cursor.step >= n) cursor.step = n - 1;
    }
    function tok(cs, name, fallback) { var v = cs && cs.getPropertyValue ? String(cs.getPropertyValue(name)).trim() : ''; return v || fallback; }
    function sustain(rowText, isNote, n) {
      var out = [], cur = null, run = 0;
      for (var s = 0; s < n; s++) {
        var ch = rowChar(rowText, s), v = isNote(ch);
        if (v !== null) { cur = v; run = 1; out.push({ v: v, onset: true }); }
        else if ((ch === '.' || ch === '~') && cur !== null && run < 16) { run++; out.push({ v: cur, onset: false, slur: ch === '~' }); }
        else { cur = null; run = 0; out.push(null); }
      }
      return out;
    }
    function sustainBar16(row16, isNote) {
      var out = [], cur = null, run = 0;
      for (var s = 0; s < 16; s++) {
        var ch = s < row16.length ? row16.charAt(s) : '.', v = isNote(ch);
        if (v !== null) { cur = v; run = 1; out.push({ v: v, onset: true }); }
        else if ((ch === '.' || ch === '~') && cur !== null && run < 16) { run++; out.push({ v: cur, onset: false, slur: ch === '~' }); }
        else { cur = null; run = 0; out.push(null); }
      }
      return out;
    }
    function arpBar16(row16) {
      var out = [], ar = 0;
      for (var s = 0; s < 16; s++) {
        var ch = s < row16.length ? row16.charAt(s) : '.';
        if (ch === '-') ar = 0;
        var onset = ch >= '2' && ch <= '4';
        if (onset) ar = +ch;
        out.push(ar > 0 ? { v: ar, onset: onset } : null);
      }
      return out;
    }
    function leadCells() { return sustain(curView().lead, function (c) { var d = degOf(c); return d >= 0 ? d : null; }, bars() * 16); }
    function bassCells() { return sustain(curView().bass, function (c) { return BASS_NAMES[c] ? c : null; }, bars() * 16); }
    function arpCells() {
      var vt = curView(), n = bars() * 16, out = [], ar = 0;
      for (var s = 0; s < n; s++) {
        var ch = rowChar(vt.arp, s);
        var prevAr = ar;
        if (ch === '-') ar = 0;
        var onset = ch >= '2' && ch <= '4';
        if (onset) ar = +ch;
        out.push(ar > 0 ? { v: ar, onset: onset, stop: false } : (ch === '-' && prevAr > 0 ? { v: prevAr, onset: false, stop: true } : null));
      }
      return out;
    }
    function drawBits(s) { var c = rowChar(curView().drums, s); return c >= '1' && c <= '7' ? +c : 0; }
    function bassRowOf(ch) {
      var idx = BASS_ROWS_VAL.indexOf(ch);
      return idx >= 0 ? LEAD_ROWS + idx : LEAD_ROWS + 3;
    }
    function arpRowOf(rate) {
      var idx = rate - 2;
      return LEAD_ROWS + BASS_ROWS + (idx >= 0 && idx < ARP_ROWS ? idx : 1);
    }

    function draw() {
      if (!visible || !cx || destroyed) return;
      var vt = curView(), nb = bars(), n = nb * 16, W = LBL_W + n * cw, H = HDR_H + ROLL_ROWS * rh;
      var cs = win.getComputedStyle ? win.getComputedStyle(canvas) : null;
      var TX = tok(cs, '--text', 'gray'), AC = tok(cs, '--accent', 'orangered'), BG = tok(cs, '--ed-bg', 'black');
      var MONO = tok(cs, '--mono', 'monospace');
      var pal = host.palette ? host.palette() : null, rgba = pal && pal.rgba ? pal.rgba : null, pn = pal && pal.names ? pal.names : null;
      function laneIdx(k) {
        var idx = pn ? pn.indexOf(PAL_NAMES[k]) : -1;
        return idx < 0 ? PAL_FALLBACK[k] : idx;
      }
      function laneColor(k) {
        if (!rgba) return AC;
        var idx = laneIdx(k);
        return 'rgb(' + rgba[idx * 4] + ',' + rgba[idx * 4 + 1] + ',' + rgba[idx * 4 + 2] + ')';
      }
      function glyphColor(k) {
        if (!rgba) return TX;
        var idx = laneIdx(k), lin = [];
        for (var q = 0; q < 3; q++) { var c8 = rgba[idx * 4 + q] / 255; lin.push(c8 <= 0.04045 ? c8 / 12.92 : Math.pow((c8 + 0.055) / 1.055, 2.4)); }
        var L = 0.2126 * lin[0] + 0.7152 * lin[1] + 0.0722 * lin[2];
        return (L + 0.05) / 0.05 > 1.05 / (L + 0.05) ? 'black' : 'white';
      }

      cx.setTransform(dpr, 0, 0, dpr, 0, 0);
      cx.globalAlpha = 1;
      cx.fillStyle = BG; cx.fillRect(0, 0, W, H);
      cx.font = '9px ' + MONO; cx.textBaseline = 'middle';
      var mask = M.MODES[vt.mode] ? M.MODES[vt.mode].mask : 127, r, s, b;

      // Row backgrounds, per-bar chord-tone tinting, labels
      for (r = 0; r < ROLL_ROWS; r++) {
        var y = HDR_H + r * rh;
        cx.globalAlpha = 1;
        if (r < LEAD_ROWS) {
          var d = LEAD_ROWS - 1 - r, inScale = ((mask >> (d % 7)) & 1) !== 0;
          if (!inScale) {
            cx.globalAlpha = 0.05; cx.fillStyle = TX; cx.fillRect(LBL_W, y, n * cw, rh);
          } else if (showChordTones) {
            for (b = 0; b < nb; b++) {
              var chd = vt.chords.charCodeAt(b) - 48;
              if (chd >= 0 && chd <= 6) {
                var rem = d % 7;
                if (rem === chd % 7) { cx.globalAlpha = 0.14; cx.fillStyle = TX; cx.fillRect(LBL_W + b * 16 * cw, y, 16 * cw, rh); }
                else if (rem === (chd + 2) % 7 || rem === (chd + 4) % 7) { cx.globalAlpha = 0.08; cx.fillStyle = TX; cx.fillRect(LBL_W + b * 16 * cw, y, 16 * cw, rh); }
              }
            }
          } else if (d % 7 === 0) {
            cx.globalAlpha = 0.14; cx.fillStyle = TX; cx.fillRect(LBL_W, y, n * cw, rh);
          }
          cx.globalAlpha = inScale ? 0.9 : 0.32; cx.fillStyle = TX;
          cx.fillText(degCharOf(d) + ' ' + noteWithOct(d), 3, y + rh / 2);
        } else if (r < LEAD_ROWS + BASS_ROWS) {
          cx.globalAlpha = 0.9; cx.fillStyle = TX;
          cx.fillText(BASS_ROW_LABELS[r - LEAD_ROWS], 3, y + rh / 2);
        } else if (r < LEAD_ROWS + BASS_ROWS + ARP_ROWS) {
          cx.globalAlpha = 0.9; cx.fillStyle = TX;
          cx.fillText(ARP_ROW_LABELS[r - LEAD_ROWS - BASS_ROWS], 3, y + rh / 2);
        } else {
          cx.globalAlpha = 0.9; cx.fillStyle = TX;
          cx.fillText(DRUM_ROW_LABELS[r - LEAD_ROWS - BASS_ROWS - ARP_ROWS], 3, y + rh / 2);
        }
      }

      // Vertical grid lines
      cx.fillStyle = TX;
      for (s = 0; s <= n; s++) {
        cx.globalAlpha = s % 16 === 0 ? 0.6 : (s % 4 === 0 ? 0.25 : 0.1);
        cx.fillRect(LBL_W + s * cw, HDR_H, 1, ROLL_ROWS * rh);
      }
      // Horizontal lane dividers
      for (r = 0; r <= ROLL_ROWS; r++) {
        var isMajor = (r === 0 || r === LEAD_ROWS || r === LEAD_ROWS + BASS_ROWS || r === LEAD_ROWS + BASS_ROWS + ARP_ROWS || r === ROLL_ROWS);
        cx.globalAlpha = isMajor ? 0.35 : 0.07;
        cx.fillRect(LBL_W, HDR_H + r * rh, n * cw, 1);
      }

      // Header row: Bar N + Roman numeral + resolved triad
      cx.globalAlpha = 1; cx.fillStyle = TX; cx.font = '10px ' + MONO;
      for (b = 0; b < nb; b++) {
        var c = vt.chords.charCodeAt(b) - 48;
        var hdrTxt = 'Bar ' + (b + 1) + ': ' + (c >= 0 && c <= 6 ? (roman(vt.mode, c) + ' (' + triadLabel(vt.key, vt.mode, c) + ')') : '?');
        cx.fillText(hdrTxt, LBL_W + b * 16 * cw + 4, HDR_H / 2);
      }
      cx.font = '9px ' + MONO;

      // Check live vary overlay state
      var vs = (playing && P && P.varyState && playingSecName() === activeSection) ? P.varyState() : null;
      var vBar = (vs && vs.bar >= 0 && vs.bar < nb) ? vs.bar : -1;
      function isVaried(lane, step) { return vBar >= 0 && Math.floor(step / 16) === vBar && !!(vs && vs.active[lane]); }

      function drawCell(step, r2, k, glyph, onset, varied) {
        var x = LBL_W + step * cw, y2 = HDR_H + r2 * rh;
        cx.globalAlpha = onset ? 1 : 0.6;
        cx.fillStyle = laneColor(k);
        if (onset) {
          cx.fillRect(x + 1, y2 + 1, cw - 1, rh - 2);
          cx.globalAlpha = 0.85; cx.strokeStyle = TX; cx.lineWidth = 1;
          cx.strokeRect(x + 1.5, y2 + 1.5, cw - 2, rh - 3);
          if (varied) { cx.globalAlpha = 1; cx.fillStyle = AC; cx.fillRect(x + 1, y2 + 1, cw - 1, 2); }
          if (glyph) { cx.globalAlpha = 1; cx.fillStyle = glyphColor(k); cx.fillText(glyph, x + 3, y2 + rh / 2); }
        } else {
          cx.fillRect(x, y2 + 2, cw, rh - 4);
          cx.globalAlpha = 0.45; cx.strokeStyle = TX; cx.lineWidth = 1;
          cx.strokeRect(x + 0.5, y2 + 2.5, cw - 1, rh - 5);
          if (varied) { cx.globalAlpha = 1; cx.fillStyle = AC; cx.fillRect(x, y2 + 1, cw, 2); }
        }
      }
      function drawGhost(step, r2) {
        var x = LBL_W + step * cw, y2 = HDR_H + r2 * rh;
        cx.globalAlpha = 0.25; cx.strokeStyle = TX; cx.lineWidth = 1;
        cx.strokeRect(x + 1.5, y2 + 1.5, cw - 2, rh - 3);
      }

      // Draw written notes (ghosted if varied on active bar)
      var lc = leadCells(), bc = bassCells(), ac = arpCells();
      for (s = 0; s < n; s++) {
        if (lc[s]) {
          if (isVaried(0, s)) drawGhost(s, LEAD_ROWS - 1 - lc[s].v);
          else drawCell(s, LEAD_ROWS - 1 - lc[s].v, 0, '', lc[s].onset, false);
          if (lc[s].slur) {
            // the slide connector (plan_MUSIC_SLIDE 6.2): from this '~' step to the centre of the next note, in the lead colour
            var nx = lc[(s + 1) % n], nxStep = (s + 1) % n;
            if (nx && nx.onset) {
              // drawn as short rectangles along the line, the same calls every other cell uses
              var x0 = LBL_W + s * cw + cw / 2, y0 = HDR_H + (LEAD_ROWS - 1 - lc[s].v) * rh + rh / 2;
              var x1 = LBL_W + (nxStep * cw) + cw / 2 + (nxStep < s ? n * cw : 0), y1 = HDR_H + (LEAD_ROWS - 1 - nx.v) * rh + rh / 2;
              var segs = Math.max(2, Math.ceil(Math.abs(x1 - x0) / 2));
              cx.globalAlpha = 0.9; cx.fillStyle = laneColor(0);
              for (var q = 0; q <= segs; q++) cx.fillRect(x0 + (x1 - x0) * q / segs - 1, y0 + (y1 - y0) * q / segs - 1, 2, 2);
            }
          }
        }
        if (bc[s]) {
          var br = bassRowOf(bc[s].v);
          if (isVaried(1, s)) drawGhost(s, br);
          else drawCell(s, br, 1, bc[s].v, bc[s].onset, false);
        }
        if (ac[s]) {
          var ar2 = arpRowOf(ac[s].v);
          if (ac[s].stop) {
            if (!isVaried(2, s)) {
              cx.globalAlpha = 0.75; cx.fillStyle = laneColor(2);
              cx.fillRect(LBL_W + s * cw + 1, HDR_H + ar2 * rh + 2, 3, rh - 4);
            }
          } else if (isVaried(2, s)) drawGhost(s, ar2);
          else drawCell(s, ar2, 2, String(ac[s].v), ac[s].onset, false);
        }
        var bits = drawBits(s);
        if (bits & 1) { if (isVaried(3, s)) drawGhost(s, LEAD_ROWS + BASS_ROWS + ARP_ROWS); else drawCell(s, LEAD_ROWS + BASS_ROWS + ARP_ROWS, 3, 'K', true, false); }
        if (bits & 2) { if (isVaried(3, s)) drawGhost(s, LEAD_ROWS + BASS_ROWS + ARP_ROWS + 1); else drawCell(s, LEAD_ROWS + BASS_ROWS + ARP_ROWS + 1, 4, 'S', true, false); }
        if (bits & 4) { if (isVaried(3, s)) drawGhost(s, LEAD_ROWS + BASS_ROWS + ARP_ROWS + 2); else drawCell(s, LEAD_ROWS + BASS_ROWS + ARP_ROWS + 2, 5, 'H', true, false); }
      }

      // Draw live varied notes on active mutated bar
      if (vBar >= 0 && vs) {
        var bOff = vBar * 16;
        if (vs.active[0] && vs.rows[0]) {
          var vlc = sustainBar16(vs.rows[0], function (ch) { var d0 = degOf(ch); return d0 >= 0 ? d0 : null; });
          for (s = 0; s < 16; s++) if (vlc[s]) drawCell(bOff + s, LEAD_ROWS - 1 - vlc[s].v, 0, '', vlc[s].onset, true);
        }
        if (vs.active[1] && vs.rows[1]) {
          var vbc = sustainBar16(vs.rows[1], function (ch) { return BASS_NAMES[ch] ? ch : null; });
          for (s = 0; s < 16; s++) if (vbc[s]) drawCell(bOff + s, bassRowOf(vbc[s].v), 1, vbc[s].v, vbc[s].onset, true);
        }
        if (vs.active[2] && vs.rows[2]) {
          var vac = arpBar16(vs.rows[2]);
          for (s = 0; s < 16; s++) if (vac[s]) drawCell(bOff + s, arpRowOf(vac[s].v), 2, String(vac[s].v), vac[s].onset, true);
        }
        if (vs.active[3] && vs.rows[3]) {
          for (s = 0; s < 16; s++) {
            var dc = vs.rows[3].charAt(s), vb2 = (dc >= '1' && dc <= '7') ? +dc : 0;
            if (vb2 & 1) drawCell(bOff + s, LEAD_ROWS + BASS_ROWS + ARP_ROWS, 3, 'K', true, true);
            if (vb2 & 2) drawCell(bOff + s, LEAD_ROWS + BASS_ROWS + ARP_ROWS + 1, 4, 'S', true, true);
            if (vb2 & 4) drawCell(bOff + s, LEAD_ROWS + BASS_ROWS + ARP_ROWS + 2, 5, 'H', true, true);
          }
        }
      }

      // Play cursor and cell cursor
      if (playing && playStep >= 0 && playStep < n) {
        cx.globalAlpha = 0.25; cx.fillStyle = AC; cx.fillRect(LBL_W + playStep * cw, HDR_H, cw, ROLL_ROWS * rh);
      }
      cx.globalAlpha = 1; cx.strokeStyle = AC; cx.lineWidth = 2;
      cx.strokeRect(LBL_W + cursor.step * cw + 1, HDR_H + cursor.row * rh + 1, cw - 2, rh - 2);
      cx.globalAlpha = 1;
    }

    function describeCell(step, r) {
      var nb = bars(), where = 'bar ' + (Math.floor(step / 16) + 1) + ' step ' + (step % 16 + 1) + ', ', info = rowInfo(r), what;
      if (r < LEAD_ROWS) {
        var cc = leadCells()[step];
        what = 'lead degree ' + info.deg + ' (' + noteName(info.deg) + '), ' + (cc && cc.v === info.deg ? (cc.onset ? 'note' : (cc.slur ? 'slide into the next note' : 'hold')) : 'empty');
      } else if (info.name === 'bass') {
        var bb = bassCells()[step];
        what = 'bass ' + BASS_NAMES[info.val] + ', ' + (bb && bb.v === info.val ? (bb.onset ? BASS_NAMES[bb.v] + ' note' : 'hold') : 'empty');
      } else if (info.name === 'arp') {
        var aa = arpCells()[step];
        what = 'arpeggio rate ' + info.val + ', ' + (aa && !aa.stop && String(aa.v) === info.val ? (aa.onset ? 'rate ' + aa.v : 'running at rate ' + aa.v) : 'off');
      } else {
        var bit = info.name === 'kick' ? 1 : info.name === 'snare' ? 2 : 4;
        what = info.name + ', ' + ((drawBits(step) & bit) ? 'on' : 'off');
      }
      return nb ? where + what : what;
    }
    function setCellReadout(txt) {
      ctl.live.textContent = txt;
      ctl.cellInfo.textContent = txt;
    }
    function moveCursor(ds, dr) {
      var n = bars() * 16;
      cursor.step = Math.max(0, Math.min(n - 1, cursor.step + ds));
      cursor.row = Math.max(0, Math.min(ROLL_ROWS - 1, cursor.row + dr));
      setCellReadout(describeCell(cursor.step, cursor.row));
      scrollToStep(cursor.step);
      draw();
    }
    function cellAt(ev) {
      var rect = canvas.getBoundingClientRect(), x = ev.clientX - rect.left - LBL_W, y = ev.clientY - rect.top - HDR_H;
      var step = Math.floor(x / cw), r = Math.floor(y / rh);
      if (x < 0 || y < 0 || step >= bars() * 16 || r >= ROLL_ROWS) return null;
      return { step: step, row: r };
    }

    // ---- pointer gestures (drag-sustains, drum latch-paint, right-click erase, 1-step undo coalescing) --------
    var drag = null;
    function previewSpan(c2, shiftKey) {
      if (!drag) return;
      var info = rowInfo(drag.startCell.row);
      var baseSec = M.getSectionTune(drag.baseTune, activeSection);
      var mode = drag.rightErase ? 'erase' : (tool === 'erase' ? 'erase' : (tool === 'hold' ? 'hold' : (info.lane === 3 ? 'latch' : (shiftKey ? 'repeat' : 'sustain'))));
      var span = {
        row: info.name, startStep: drag.startCell.step, endStep: c2.step,
        deg: info.deg, val: info.val, latchVal: drag.latchVal
      };
      var nextSec = M.paintSpan(baseSec, span, mode);
      tune = M.setSectionTune(drag.baseTune, activeSection, nextSec);
      drag.dirty = tuneText(tune) !== tuneText(drag.baseTune);
      cursor.step = c2.step; cursor.row = drag.startCell.row;
      draw();
      setCellReadout(describeCell(cursor.step, cursor.row));
    }
    on(canvas, 'contextmenu', function (ev) { ev.preventDefault(); });
    on(canvas, 'pointerdown', function (ev) {
      var c = cellAt(ev);
      if (!c) { drag = null; return; }
      var rightErase = ev.button === 2;
      if (ev.button > 0 && !rightErase) { drag = null; return; }
      var info = rowInfo(c.row), latchVal = true;
      if (info.lane === 3) {
        var bit = info.name === 'kick' ? 1 : info.name === 'snare' ? 2 : 4;
        latchVal = (drawBits(c.step) & bit) === 0;
      }
      drag = {
        startCell: c, lastCell: c, startX: ev.clientX, startY: ev.clientY,
        isTouch: ev.pointerType === 'touch', rightErase: rightErase,
        painting: false, dirty: false, baseTune: tune, latchVal: latchVal
      };
      if (rightErase) ev.preventDefault();
    });
    on(canvas, 'pointermove', function (ev) {
      if (!drag) return;
      if (drag.isTouch && !drag.rightErase) return;
      var c = cellAt(ev);
      if (!c) return;
      if (!drag.painting) {
        if (c.step === drag.startCell.step && Math.abs(ev.clientX - drag.startX) <= 6) return;
        drag.painting = true;
      }
      drag.lastCell = c;
      previewSpan(c, !!ev.shiftKey);
    });
    on(canvas, 'pointerup', function (ev) {
      var d = drag; drag = null;
      if (!d) return;
      if (ev.button > 0 && !d.rightErase) return;
      if (d.painting) {
        if (d.dirty) {
          var finalTune = tune;
          tune = d.baseTune;
          setTune(finalTune);
        }
        if (canvas.focus) canvas.focus();
        setCellReadout(describeCell(cursor.step, cursor.row));
        return;
      }
      if (!d.rightErase && (Math.abs(ev.clientX - d.startX) > 6 || Math.abs(ev.clientY - d.startY) > 6)) return;
      cursor.step = d.startCell.step; cursor.row = d.startCell.row;
      if (canvas.focus) canvas.focus();
      rollEdit(d.startCell.step, d.startCell.row, d.rightErase ? 'erase' : tool);
      setCellReadout(describeCell(cursor.step, cursor.row));
    });
    on(canvas, 'pointercancel', function () {
      if (drag && drag.dirty) { tune = drag.baseTune; refreshAll(-1); }
      drag = null;
    });
    on(canvas, 'keydown', function (ev) {
      var k = ev.key, handled = true;
      if (ev.ctrlKey || ev.metaKey || ev.altKey) return;
      if (k === 'ArrowLeft') moveCursor(-1, 0);
      else if (k === 'ArrowRight') moveCursor(1, 0);
      else if (k === 'ArrowUp') moveCursor(0, -1);
      else if (k === 'ArrowDown') moveCursor(0, 1);
      else if (k === 'Enter' || k === ' ') { rollEdit(cursor.step, cursor.row, tool); setCellReadout(describeCell(cursor.step, cursor.row)); }
      else if (k === 'Delete' || k === 'Backspace') { rollEdit(cursor.step, cursor.row, 'erase'); setCellReadout(describeCell(cursor.step, cursor.row)); }
      else if (k === '1') { tool = 'note'; toolIn.note.checked = true; }
      else if (k === '2') { tool = 'hold'; toolIn.hold.checked = true; }
      else if (k === '3') { tool = 'erase'; toolIn.erase.checked = true; }
      else if (k === '4') { tool = 'slide'; toolIn.slide.checked = true; }
      else handled = false;
      if (handled) ev.preventDefault();
    });

    // ---- audition ---------------------------------------------------------------------------------------------
    function updatePlayButton() {
      ctl.play.textContent = playing ? 'Stop' : 'Play';
      ctl.play.setAttribute('aria-pressed', playing ? 'true' : 'false');
    }
    var MUSIC_OFF_NOTE = 'Music is off; the tune still plays here.';
    function joinNotes(a, b) { return a ? a + (/\.$/.test(a) ? ' ' : '. ') + b : b; }
    function soundNote() {
      var s = host.audio.muted() ? 'Sound is off. Press the speaker on the handheld to hear the tune.' : !host.audio.running() ? 'Tap to enable sound' : '';
      if (host.audio.musicOff && host.audio.musicOff()) s = joinNotes(s, MUSIC_OFF_NOTE);
      return s;
    }
    function checkSound() { ctl.sound.textContent = soundNote(); if (hearing) ctl.homeNote.textContent = ctl.sound.textContent; }
    function laneAudible(lane) {
      var anySolo = solos[0] || solos[1] || solos[2] || solos[3];
      if (anySolo) return !!solos[lane];
      return !mutes[lane];
    }
    // the tune is played by a console of its own; until it is there, and where there is none, by the roll's player, which knows neither pad nor reverb
    function askEar() {
      if (earAsked || !EP.MusicEar || !host.audio.console) return;
      earAsked = true;
      host.audio.console().then(function (M2) {
        earDone = true;
        if (destroyed) return;
        if (M2) ear = EP.MusicEar.create(M2);
        if (wantPlay) { wantPlay = false; play(); }
        refreshAlso();
      }, function () { earDone = true; if (wantPlay) { wantPlay = false; play(); } });
    }
    function earText() { return M.printText(M.whole(tune)); }
    function earLive() {
      var solo = solos[0] || solos[1] || solos[2] || solos[3], v = [];
      for (var l = 0; l < 4; l++) v.push(laneAudible(l) ? liveState.laneVol[l] : 0);
      v.push(solo ? 0 : 15);
      return { lanes: v, semi: liveState.keyShift, mode: liveState.modeOvr, tps: liveState.tpsOvr };
    }
    // a section for both: the one that is heard and the one that is shown
    function toSection(name, q) {
      if (P && P.section) P.section(tune, name, q);
      if (ear && playing) ear.section(name, !!q);
    }
    function earTick() {
      if (tune !== earTune && !tuneErrors().length) {             // a change is heard from the next step on; a row that is not finished yet waits
        earTune = tune;
        var r = ear.change(earText());
        if (!r.ok) setResult('The console does not take this tune: ' + r.error + '.');
      }
      ear.tick(earLive());
      host.audio.drain(ear.M);
    }
    function tickOnce() {
      frame++;
      var ev = P.call(frame, tune), out = [];
      if (ear) { earTick(); ev = []; }
      for (var k = 0; k < ev.length; k++) {
        var e = ev[k];
        if (e[5] >= 0 && e[5] < 4 && !laneAudible(e[5])) continue;
        out.push(e[0], e[1], e[2], e[3], e[4]);
      }
      if (out.length) host.audio.play(new Int32Array(out), undefined, undefined, P.filters ? P.filters(true) : undefined);      // (no second console: an old browser, or no room for one)
      var pSec = playingSecName();
      if (followPlay && auditionMode === 'song' && pSec !== activeSection) {
        activeSection = pSec;
        setControlsFromTune(tune);
        refreshLanes(-1);
        refreshChords();
        layout();
        refreshGutter();
        updateMeter();
      }
      var n = bars() * 16;
      playStep = pSec === activeSection ? (P.state.s + n - 1) % n : -1;
    }
    function loop(now) {
      raf = 0;
      if (!playing || destroyed) return;
      if (host.cartId() !== cartAtStart || doc.hidden) { stop(); return; }
      // the press woke the sound of a page that slept, and that takes a moment: the first note waits for it (three quarters of a second at most; then the line under the button says why)
      if (rafFrames === 0 && waking < 45 && host.audio.running && !host.audio.running()) { if (++waking >= 2) checkSound(); raf = win.requestAnimationFrame(loop); return; }
      rafFrames++;
      if (lastT === null) { lastT = now; acc = 0; }
      else {
        acc += now - lastT; lastT = now;
        var n = 0;
        while (acc >= TICK_MS && n < MAX_TICKS) { acc -= TICK_MS; tickOnce(); n++; }
        if (acc >= TICK_MS) acc = 0;
      }
      if (rafFrames === 1) { tickOnce(); }
      if (rafFrames >= 2 || waking) checkSound();
      var vs = (P && P.varyState) ? P.varyState() : null;
      var vKey = vs ? (vs.barCount + ':' + vs.bar + ':' + vs.active.join(',') + ':' + (P.dyn ? P.dyn.orderIdx + ':' + P.dyn.secBarsDone + ':' + P.dyn.pendingSec : '')) : '';
      if (vKey !== drawnVaryKey) {
        drawnVaryKey = vKey;
        ctl.sbQueued.hidden = !(P && P.dyn && P.dyn.pendingSec >= 0);
        updateVaryBadges();
        if (activeTab === 'vary') refreshVaryCards();
        if (tune.order && tune.order.length) refreshOrderStrip(tune);
      }
      if (playStep !== drawnStep) { drawnStep = playStep; if (followPlay) scrollToPlay(); draw(); }
      raf = win.requestAnimationFrame(loop);
    }
    function scrollToStep(step) {
      var x = LBL_W + step * cw, l = scroller.scrollLeft, w = scroller.clientWidth;
      if (w > 0 && (x < l + LBL_W || x + cw > l + w)) scroller.scrollLeft = Math.max(0, x - LBL_W);
    }
    function scrollToPlay() { if (playStep >= 0) scrollToStep(playStep); }
    function play() {
      if (playing || wantPlay) return;
      var errs = tuneErrors();
      if (errs.length) { setResult('Fix the highlighted rows first: ' + errs[0].msg + '.'); return; }
      if (!ear && EP.MusicEar && host.audio.console && !earFailed()) { wantPlay = true; askEar(); return; }      // pressed before the second console is there: it begins as soon as it is
      wantPlay = false;
      drawnStep = -2; drawnVaryKey = '';
      P = M.createVaryPlayer ? M.createVaryPlayer() : M.createPlayer(); frame = 0; acc = 0; lastT = null; rafFrames = 0; waking = 0; playStep = -1;
      applyLiveStateToPlayer();
      if (ear) {
        earTune = tune;
        var r = ear.start(earText(), earLive(), auditionMode === 'loop' ? activeSection : liveState.manualSec && liveState.secName ? liveState.secName : '');
        if (!r.ok) { P = null; setResult('The console does not take this tune: ' + r.error + '.'); return; }
      }
      cartAtStart = host.cartId();
      playing = true;
      host.hold(true);
      var note = host.audio.muted() ? 'Sound is off. Press the speaker on the handheld to hear the tune.' : '';
      if (host.audio.musicOff && host.audio.musicOff()) note = joinNotes(note, MUSIC_OFF_NOTE);
      ctl.sound.textContent = note;
      updatePlayButton();
      raf = win.requestAnimationFrame(loop);
    }
    function stop() {
      wantPlay = false;
      if (!playing) return;
      playing = false;
      if (raf && win.cancelAnimationFrame) win.cancelAnimationFrame(raf);
      raf = 0; playStep = -1; drawnVaryKey = '';
      ctl.sound.textContent = '';
      ctl.sbQueued.hidden = true;
      host.hold(false);
      updatePlayButton();
      endHearing();
      updateVaryBadges();
      if (tune.order && tune.order.length) refreshOrderStrip(tune);
      draw();
    }

    // ---- insert, copy, fit, structural actions ---------------------------------------------------------------
    function applyPlan(r) {
      ext.apply(r.at, r.at + r.del.length, r.ins, r.caret, r.caret, 'music');
    }
    function doInsert() {
      if (opened) { writeFree(); return; }
      syncSource();
      var away = tuneHere(ctl.name.value) ? null : tuneElsewhere(ctl.name.value);
      if (away) { openElsewhere(away.path, away.name); return; }
      if (host.readOnly()) { setResult(readOnlyWhy() + ' The tune cannot be inserted.'); return; }
      if (!currentName()) { setResult('The tune name must be a lowercase letter followed by up to 23 lowercase letters, digits or _.'); return; }
      var src = ext.ta.value, caret = ext.ta.selectionStart | 0;
      var r = M.planInsert(src, caret, named(), { start: ctl.callBox.checked, sym: EP.Sym.indexFor(src) });
      if (!r.ok) { setResult(r.msg); return; }
      if (r.del === r.ins) { setResult('tune_' + currentName() + ' is already up to date.'); return; }
      applyPlan(r);
      codeUndoAt = ext.version; codeRedoAt = -1;
      openedFrom = ctl.name.value; nameTouched = true; takeWritten(M.parse(r.ins).tune);
      refreshBlocks();
      setResult(r.msg + (/[.]$/.test(r.msg) ? ' ' : '. ') + 'Ctrl+Z undoes it.');
    }
    function doCopy() {
      syncSource();
      var text;
      try { text = M.print(named()); }
      catch (e) { setResult('Nothing to copy yet: ' + ((e && e.message) || e)); return; }
      copyText(text, 'Copied the tune.');
    }
    function doFit() {
      var vt = curView();
      var r = M.fitVoices(vt);
      if (r.removed > 0) commitSec(r.tune);
      setResult(r.ok ? (r.removed ? 'Fit voices removed ' + r.removed + (r.removed === 1 ? ' event.' : ' events.') : 'Already within ' + VOICE_LIMIT + ' voices.') : r.msg);
    }
    function transposeBy(delta) {
      customPreset();
      var nt = M.transposeTune(tune, delta);
      setTune(nt);
      setControlsFromTune(tune);
      setResult('Transposed to key ' + M.KEYS[curView().key] + '.');
    }
    function doSnapScale() {
      customPreset();
      var secArg = activeSection === 'main' ? null : activeSection;
      var nt = M.remapMode(tune, +ctl.mode.value, { snap: true, section: secArg });
      setTune(nt);
      setControlsFromTune(tune);
      setResult('Snapped lead notes to ' + M.MODES[curView().mode].label + '.');
    }
    function doRetarget() {
      customPreset();
      var vt = curView();
      if (!M.canReroll(vt)) { setResult('Retarget works on tunes of 1, 2, 4 or 8 bars.'); return; }
      var lock = { lead: locks[0], bass: locks[1], arp: locks[2], drums: locks[3], chords: locks[4] };
      if (!locks[0] && !locks[1] && !locks[2] && !locks[3] && !locks[4]) lock.lead = true;
      var params = readParams({ lock: lock });
      var nextSec = M.retargetTune(vt, params);
      var full = M.setSectionTune(tune, activeSection, nextSec);
      full.mood = params.mood; full.seed = params.seed;
      setTune(full);
      setControlsFromTune(tune);
      var kept = [];
      for (var l = 0; l < 5; l++) if (lock[LANE_KEYS[l]]) kept.push(LANE_KEYS[l]);
      setResult('Retargeted unlocked lanes (kept ' + kept.join(', ') + ').');
    }
    function doResizeBars(targetBars) {
      customPreset();
      var nt = M.resizeBars(tune, targetBars, activeSection);
      setTune(nt);
      setControlsFromTune(tune);
      setResult('Resized ' + activeSection + ' to ' + targetBars + (targetBars === 1 ? ' bar.' : ' bars.'));
    }
    function doAddSection() {
      if (tune.sections && tune.sections.length >= 4) { setResult('At most 4 alternate sections are supported.'); return; }
      var used = {};
      M.sectionNames(tune).forEach(function (nm) { used[nm] = true; });
      var pick = null;
      for (var i2 = 0; i2 < SEC_POOL.length; i2++) if (!used[SEC_POOL[i2]]) { pick = SEC_POOL[i2]; break; }
      if (!pick) { setResult('No free section name left.'); return; }
      var nt = M.addSection(tune, pick, { from: activeSection });
      activeSection = pick;
      setTune(nt);
      setControlsFromTune(tune);
      setResult('Added section ' + pick + '.');
    }
    function doRenameSection() {
      if (activeSection === 'main') return;
      var nextName = String(ctl.renIn.value || '').trim();
      if (!SEC_NAME_RE.test(nextName) || nextName === 'main') {
        setResult('Section name must be 1..16 lowercase letters, digits or _, and not main.');
        return;
      }
      try {
        var oldName = activeSection;
        var nt = M.renameSection(tune, oldName, nextName);
        activeSection = nextName;
        if (liveState.secName === oldName) liveState.secName = nextName;
        renamingSec = false; ctl.renBox.hidden = true;
        setTune(nt);
        setControlsFromTune(tune);
        setResult('Renamed section ' + oldName + ' to ' + nextName + '.');
      } catch (e) {
        setResult((e && e.message) || 'Could not rename section.');
      }
    }
    function doDelSection() {
      if (activeSection === 'main') return;
      var rem = activeSection;
      var nt = M.removeSection(tune, rem);
      activeSection = 'main';
      if (liveState.secName === rem) { liveState.manualSec = false; liveState.secName = ''; }
      setTune(nt);
      setControlsFromTune(tune);
      setResult('Removed section ' + rem + '.');
    }
    function onOrderChange() {
      var r = M.parseOrderSpec(ctl.order.value, tune);
      if (r.error) {
        ctl.order.setAttribute('aria-invalid', 'true');
        setResult(r.error);
        return;
      }
      var nt = M.revoice(tune, {});
      if (r.order && r.order.length) nt.order = r.order; else delete nt.order;
      setTune(nt);
      setResult(r.order ? 'Updated section order.' : 'Cleared section order.');
    }

    // ---- wire controls ----------------------------------------------------------------------------------------
    on(ctl.modeLoop, 'click', function () {
      auditionMode = 'loop';
      ctl.modeLoop.setAttribute('aria-pressed', 'true');
      ctl.modeSong.setAttribute('aria-pressed', 'false');
      if (playing) toSection(activeSection, 0);
    });
    on(ctl.modeSong, 'click', function () {
      auditionMode = 'song';
      ctl.modeLoop.setAttribute('aria-pressed', 'false');
      ctl.modeSong.setAttribute('aria-pressed', 'true');
      if (playing && !liveState.manualSec) toSection('', 0);
    });
    on(ctl.tunesPick, 'change', function () {
      var v = ctl.tunesPick.value;
      ctl.tunesPick.value = '';
      if (!v) return;
      openIt(blocks.concat(elsewhere)[+v]);
    });
    on(ctl.preset, 'change', function () {
      if (ctl.preset.value === '') return;
      var pr = M.PRESETS[+ctl.preset.value], mood = null;
      for (var k = 0; k < M.MOODS.length; k++) if (M.MOODS[k].name === pr.mood) mood = M.MOODS[k];
      ctl.seed.value = String(pr.seed); ctl.seed.setAttribute('aria-invalid', 'false');
      ctl.key.value = String(pr.key); ctl.mode.value = String(pr.mode); ctl.mood.value = pr.mood;
      ensureOption(ctl.tps, pr.tps, M.bpm(pr.tps) + ' bpm (' + pr.tps + ' ticks)');
      ctl.tps.value = String(pr.tps); ctl.bars.value = String(pr.bars);
      ctl.drums.checked = pr.drums; ctl.arp.checked = pr.arp;
      ctl.lw.value = String(mood.wave); ctl.lv.value = String(mood.vol); ctl.lvOut.textContent = String(mood.vol);
      generate({ ignoreLocks: true });
    });
    ['key', 'mode', 'tps', 'lw'].forEach(function (n) { on(ctl[n], 'change', function () { onRevoice(n); }); });
    on(ctl.lv, 'input', function () { ctl.lvOut.textContent = ctl.lv.value; });
    on(ctl.lv, 'change', function () { onRevoice('lv'); });
    on(ctl.bw, 'change', function () { commitSec(M.revoice(curView(), { bw: +ctl.bw.value, bv: +ctl.bv.value || 10 })); setControlsFromTune(tune); });
    on(ctl.bv, 'change', function () {
      var v = Math.max(1, Math.min(15, Math.round(+ctl.bv.value || 10)));
      ctl.bv.value = String(v);
      commitSec(M.revoice(curView(), { bw: +ctl.bw.value, bv: v }));
      setControlsFromTune(tune);
    });
    function readFilterRow(l) {
      var f = ctl.flt[l], ty = +f.type.value;
      if (!ty) return null;
      var o = { type: ty };
      FLT_FIELDS.forEach(function (d) {
        var v = Math.round(+f.num[d[0]].value);
        o[d[0]] = isFinite(v) ? Math.max(d[2], Math.min(d[3], v)) : d[5];
      });
      return o;
    }
    ctl.flt.forEach(function (f, l) {
      var apply = function () {
        var spec = readFilterRow(l), vw = curView();
        if (!spec && !(vw.flt && vw.flt[l])) return;   // an off lane has no state in the tune: typing its numbers changes nothing
        commitSec(M.setFilter(vw, l, spec));
        setControlsFromTune(tune);
      };
      on(f.type, 'change', apply);
      FLT_FIELDS.forEach(function (d) { on(f.num[d[0]], 'change', apply); });
      on(f.preset, 'change', function () {
        if (f.preset.value === '') return;
        var pr = M.FILTER_PRESETS[+f.preset.value], view = M.setFilter(curView(), l, pr);
        if (pr.bass !== undefined && (view.bw === undefined || view.bw === 2)) view = M.revoice(view, { bw: pr.bass, bv: 10 });
        f.preset.value = '';
        commitSec(view);
        setControlsFromTune(tune);
      });
    });
    on(ctl.glide, 'change', function () {
      var g = Math.max(0, Math.min(1000, Math.round(+ctl.glide.value || 0)));
      ctl.glide.value = String(g);
      customPreset();
      commitSec(M.revoice(curView(), { glide: g }));
    });
    ['mood', 'bars', 'drums', 'arp'].forEach(function (n) { on(ctl[n], 'change', function () { customPreset(); generate(); }); });
    on(ctl.trDown, 'click', function () { transposeBy(-1); });
    on(ctl.trUp, 'click', function () { transposeBy(1); });
    on(ctl.snap, 'click', doSnapScale);
    on(ctl.retarget, 'click', doRetarget);
    on(ctl.doubleBars, 'click', function () { var nb = curView().chords.length; if (nb <= 4) doResizeBars(nb * 2); });
    on(ctl.halveBars, 'click', function () { var nb = curView().chords.length; if (nb >= 2) doResizeBars(Math.max(1, Math.floor(nb / 2))); });
    on(ctl.section, 'change', function () {
      activeSection = ctl.section.value || 'main';
      if (playing && auditionMode === 'loop') toSection(activeSection, 0);
      setControlsFromTune(tune);
      refreshAll(-1);
    });
    on(ctl.addSec, 'click', doAddSection);
    on(ctl.dupSec, 'click', doAddSection);
    on(ctl.renSec, 'click', function () {
      if (activeSection === 'main') return;
      renamingSec = !renamingSec;
      ctl.renBox.hidden = !renamingSec;
      if (renamingSec) { ctl.renIn.value = activeSection; if (ctl.renIn.focus) ctl.renIn.focus(); }
    });
    on(ctl.renOk, 'click', doRenameSection);
    on(ctl.renCancel, 'click', function () { renamingSec = false; ctl.renBox.hidden = true; });
    on(ctl.renIn, 'keydown', function (ev) {
      if (ev.key === 'Enter') { ev.preventDefault(); doRenameSection(); }
    });
    on(ctl.delSec, 'click', doDelSection);
    on(ctl.order, 'change', onOrderChange);
    on(ctl.chordTonesChk, 'change', function () { showChordTones = ctl.chordTonesChk.checked; draw(); });
    on(ctl.followChk, 'change', function () { followPlay = ctl.followChk.checked; });
    on(ctl.undoBtn, 'click', function () { onUndo(false); });
    on(ctl.redoBtn, 'click', function () { onUndo(true); });
    on(ctl.seed, 'change', function () {
      var v = +ctl.seed.value, okv = ctl.seed.value !== '' && v >= 0 && v <= 999999 && Math.floor(v) === v;
      ctl.seed.setAttribute('aria-invalid', okv ? 'false' : 'true');
      if (okv) { customPreset(); generate(); } else setResult('The seed is a whole number from 0 to 999999.');
    });
    function newSeedGenerate() { ctl.seed.value = String(randomSeed()); customPreset(); generate(); }
    on(ctl.newSeed, 'click', newSeedGenerate);
    on(ctl.gen, 'click', newSeedGenerate);
    on(ctl.name, 'input', function () {
      nameTouched = true;
      var okn = NAME_RE.test(ctl.name.value);
      ctl.name.setAttribute('aria-invalid', okn ? 'false' : 'true');
      ctl.nameMsg.textContent = okn ? '' : 'The tune name is a lowercase letter followed by up to 23 lowercase letters, digits or _.';
      updateButtons();
    });
    on(ctl.play, 'click', function () { if (playing) stop(); else play(); });
    on(ctl.insert, 'click', doInsert);
    on(ctl.copy, 'click', doCopy);
    on(ctl.fit, 'click', doFit);

    // Live Sandbox wiring
    on(ctl.sbReset, 'click', function () { resetLiveState(); setResult('Reset live runtime state.'); });
    on(ctl.sbSemi, 'input', function () { setLivePitch(+ctl.sbSemi.value, liveState.modeOvr); });
    on(ctl.sbSemiDown, 'click', function () { setLivePitch(liveState.keyShift - 1, liveState.modeOvr); });
    on(ctl.sbSemiUp, 'click', function () { setLivePitch(liveState.keyShift + 1, liveState.modeOvr); });
    on(ctl.sbMode, 'change', function () { setLivePitch(liveState.keyShift, +ctl.sbMode.value); });
    on(ctl.sbBake, 'click', function () {
      if (liveState.keyShift === 0 && liveState.modeOvr < 0) { setResult('No live pitch or mode shift to bake.'); return; }
      customPreset();
      var nt = tune;
      if (liveState.keyShift !== 0) nt = M.transposeTune(nt, liveState.keyShift);
      if (liveState.modeOvr >= 0) nt = M.remapMode(nt, liveState.modeOvr, { snap: true, allSections: true });
      setTune(nt);
      setControlsFromTune(tune);
      setLivePitch(0, -1);
      setResult('Baked live pitch and scale into the written roll.');
    });
    on(ctl.sbTps, 'input', function () { setLiveTempo(+ctl.sbTps.value); });
    on(ctl.sbTpsDef, 'click', function () { setLiveTempo(0); });
    on(ctl.sbMixFull, 'click', function () { [15, 15, 15, 15].forEach(function (v, l) { setLiveLaneVol(l, v); }); });
    on(ctl.sbMixCalm, 'click', function () { [12, 15, 6, 0].forEach(function (v, l) { setLiveLaneVol(l, v); }); });
    on(ctl.sbMixCombat, 'click', function () { [15, 15, 14, 15].forEach(function (v, l) { setLiveLaneVol(l, v); }); });
    on(ctl.sbQuant, 'change', function () { liveState.quantized = ctl.sbQuant.checked; updateLiveSnippet(); });
    on(ctl.sbDuck, 'click', function () {
      if (P && P.duck) { P.duck(400); if (ear && playing) ear.duck(400); setResult('Ducked arpeggio and drums for 400 ms.'); }
      else setResult('Start Play first to preview ducking.');
    });
    on(ctl.sbCueBtn, 'click', function () {
      var v = ctl.sbCueSel.value;
      if (!v) return;
      var b = blocks.concat(elsewhere)[+v], cue = b ? tuneOf(b) : null;
      if (!cue) { setResult('That tune cannot be read.'); return; }
      if (!playing) play();
      if (P && P.cue) {
        P.cue(cue, playing, liveState.quantized ? 1 : 0);
        if (ear) ear.cue(M.printText(cue), liveState.quantized);
        setResult('Triggered cue ' + b.name + (liveState.quantized ? ' (next bar).' : ' (immediate).'));
      }
    });
    on(ctl.sbCopy, 'click', function () {
      copyText(M.formatLiveSnippet(liveState, tune), 'Copied live snippet.');
    });

    on(root, 'focusin', function (ev) {
      if (ev && ev.target && ev.target !== root && ctl.list.contains && ctl.list.contains(ev.target)) return;
      if (!visible && !destroyed) show();
      else syncSource();
    });
    on(root, 'keydown', function (ev) {
      if (ev.key === 'Escape') {
        if (playing) stop();
        ev.preventDefault(); ev.stopPropagation();
        return;
      }
      if ((ev.ctrlKey || ev.metaKey) && (ev.key === 'z' || ev.key === 'Z') && !isTextInput(ev.target)) {
        onUndo(!!ev.shiftKey);
        ev.preventDefault();
      }
    });

    // ---- initial tune -----------------------------------------------------------------------------------------
    ctl.preset.value = '0';
    var pr0 = M.PRESETS[0];
    ctl.key.value = String(pr0.key); ctl.mode.value = String(pr0.mode); ctl.mood.value = pr0.mood; ctl.tps.value = String(pr0.tps);
    ctl.bars.value = String(pr0.bars); ctl.drums.checked = pr0.drums; ctl.arp.checked = pr0.arp;
    tune = M.generate(M.presetParams(0, { name: 'town' }));
    undo.push(tune);
    deskText = tuneText(tune);
    setControlsFromTune(tune);
    refreshLanes(-1);
    refreshChords();
    layout();
    refreshGutter();
    updateMeter();
    updatePlayButton();
    updateGenHint();
    updateLiveSnippet();

    // ---- the returned object ----------------------------------------------------------------------------------
    function show() {
      if (destroyed) return;
      visible = true;
      askEar();                                         // so that the first press of Play finds it ready
      if (!docListeners.length) onDoc('visibilitychange', function () { if (doc.hidden) stop(); });
      var cart = host.cartId();
      if (cart !== lastCart) { if (lastCart !== null) { desk = false; deskText = ''; parked = []; } lastCart = cart; openedFrom = null; opened = null; nameTouched = false; }
      refreshBlocks();
      var cb = caretBlock();
      if (cb && (cb.free ? !opened || opened.text !== cb.text : cb.name !== openedFrom)) openIt(cb);
      else refreshAll(-1);
    }
    function hide() {
      stop();
      visible = false;
      offAll(docListeners);
    }
    function destroy() {
      if (destroyed) return;
      stop();
      destroyed = true; visible = false;
      offAll(docListeners);
      offAll(listeners); offAll(chordL); offAll(listL); offAll(secL); offAll(ordL); offAll(sbSecL);
    }
    return { show: show, hide: hide, stop: stop, destroy: destroy };
  }

  EP.MusicUI = { mount: mount };
})();
