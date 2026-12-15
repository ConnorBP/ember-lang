/* EP.MusicUI: the panel of the Music tool (plan_MUSIC_KIT 2.6, 2.8, 2.11, 4.2 to 4.4, v2).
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
  var TICK_MS = 1000 / 60, MAX_TICKS = 4, VOICE_LIMIT = 5, UNDO_LIMIT = 50;
  var ROMAN = ['I', 'II', 'III', 'IV', 'V', 'VI', 'VII'];
  var LANE_TITLES = ['Lead', 'Bass', 'Arpeggio', 'Drums', 'Chords'];
  var BASS_NAMES = { r: 'root', t: 'third', f: 'fifth', o: 'octave' };
  var LBL_W = 56, HDR_H = 16, LEAD_ROWS = 15, ROLL_ROWS = 20;
  // roll rows from the top: lead degrees 14..0, then bass, arpeggio, kick, snare, hat
  var ROW_NAMES = ['bass', 'arp', 'kick', 'snare', 'hat'];
  var ROW_TITLES = ['Bass', 'Arp', 'Kick', 'Snare', 'Hat'];
  // palette colour names (looked up in host.palette().names, with the index as a fallback)
  var PAL_NAMES = ['FLAME', 'TIDE', 'AMBER', 'BLAZE', 'FROST', 'MIST'];
  var PAL_FALLBACK = [10, 15, 12, 11, 7, 6];
  var uid = 0;

  function mount(root, ext, host) {
    function readOnlyWhy() { var why = ext.ta.dataset && ext.ta.dataset.readOnlyReason; return 'The editor is read-only' + (why ? ': ' + why : '.'); }
    var M = EP.Music;
    var doc = root.ownerDocument, win = doc.defaultView;
    var myId = ++uid;
    var listeners = [];           // {t, ty, fn, o}: everything to remove in destroy()
    var docListeners = [];        // the ones on the page itself, only while shown
    var chordKey = '', chordSels = [];
    var chordL = [], listL = [];  // listeners of the rebuilt parts (chord selects, tune list)
    var destroyed = false, visible = false;

    // ---- state ------------------------------------------------------------------------------------------------
    var tune = null;
    var undo = M.makeUndo(UNDO_LIMIT);
    var codeUndoAt = -1, codeRedoAt = -1;              // editor version right after the last insert, or after undoing it
    var tool = 'note';
    var mutes = [false, false, false, false];
    var locks = [false, false, false, false, false];
    var activeSection = 'main';
    var SEC_POOL = ['storm', 'bridge', 'alt', 'climax', 'verse', 'chorus', 'intro', 'outro', 'sec2', 'sec3', 'sec4'];
    var cursor = { step: 0, row: 0 };
    var blocks = [], elsewhere = [];   // the tunes of the file in the editor, then those of the other files
    var openedFrom = null, nameTouched = false, lastCart = null, seenVersion = null;
    var playing = false, P = null, frame = 0, acc = 0, lastT = null, raf = 0, rafFrames = 0, cartAtStart = null, playStep = -1;
    var cw = 14, rh = 12, dpr = 1, drawnStep = -2;
    var ctl = {};                  // controls by name
    var laneIn = [], laneMsg = [], laneBtn = [], muteBox = [], lockBox = [];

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
    // the player clamps tps to 2..30 (plan 2.1); the meter and the info line do the same, so a hand-edited
    // block with a huge tps cannot stall the page
    function effTps() { var vt = curView(); var t = Math.floor(+vt.tps); return t >= 2 && t <= 30 ? t : (t > 30 ? 30 : 2); }
    function bars() { return Math.max(1, Math.min(8, curView().chords.length)); }
    function noteName(d) {
      var vt = curView();
      if (!M.MODES[vt.mode]) return '?';
      return M.KEYS[(vt.key + M.deg(vt.mode, d)) % 12] || '?';
    }
    function roman(mode, c) {
      if (!M.MODES[mode]) return ROMAN[c] || '?';
      var r = M.deg(mode, c), third = M.deg(mode, c + 2) - r, fifth = M.deg(mode, c + 4) - r;
      var s = ROMAN[c];
      if (third === 3) s = s.toLowerCase();
      if (fifth === 6) s += 'o'; else if (fifth === 8) s += '+';
      return s;
    }
    function rowChar(row, step) { var i = step + Math.floor(step / 16); return i < row.length ? row.charAt(i) : '.'; }
    function degOf(ch) {
      if (ch >= '0' && ch <= '9') return ch.charCodeAt(0) - 48;
      if (ch >= 'a' && ch <= 'e') return ch.charCodeAt(0) - 87;
      return -1;
    }
    function tuneText(t) {
      var s = [t.lead, t.bass, t.arp, t.drums, t.chords, t.key, t.mode, t.tps, t.lw, t.lv].join('|');
      if (t.vary && t.vary.length) s += '|' + JSON.stringify(t.vary);
      if (t.sections && t.sections.length) s += '|' + JSON.stringify(t.sections);
      if (t.order && t.order.length) s += '|' + JSON.stringify(t.order);
      return s;
    }
    function setResult(msg) { ctl.result.textContent = msg || ''; }

    // ---- build the DOM ----------------------------------------------------------------------------------------
    clear(root);
    if (!/(^| )mk( |$)/.test(root.className || '')) root.className = (root.className ? root.className + ' ' : '') + 'mk';

    var row1 = h('div', 'mk-row mk-settings');
    root.appendChild(row1);
    var presetPairs = [['', 'Custom']];
    for (var pi = 0; pi < M.PRESETS.length; pi++) presetPairs.push([pi, M.PRESETS[pi].label]);
    ctl.preset = select(row1, 'Preset', presetPairs);
    ctl.name = h('input'); ctl.name.type = 'text'; ctl.name.maxLength = 24; ctl.name.value = 'town';
    ctl.name.setAttribute('autocomplete', 'off'); ctl.name.setAttribute('spellcheck', 'false');
    field(row1, 'Name', ctl.name);
    var keyPairs = [], modePairs = [], moodPairs = [], tpsPairs = [], barPairs = [], wavePairs = [], i;
    for (i = 0; i < 12; i++) keyPairs.push([i, M.KEYS[i]]);
    for (i = 0; i < M.MODES.length; i++) modePairs.push([i, M.MODES[i].label]);
    for (i = 0; i < M.MOODS.length; i++) moodPairs.push([M.MOODS[i].name, M.MOODS[i].label]);
    for (i = 5; i <= 16; i++) tpsPairs.push([i, M.bpm(i) + ' bpm (' + i + ' ticks)']);
    for (i = 0; i < 4; i++) barPairs.push([1 << i, String(1 << i)]);
    for (i = 0; i < M.WAVES.length; i++) wavePairs.push([i, M.WAVES[i]]);
    ctl.key = select(row1, 'Key', keyPairs);
    ctl.mode = select(row1, 'Mode', modePairs);
    ctl.mood = select(row1, 'Mood', moodPairs);
    ctl.tps = select(row1, 'Tempo', tpsPairs);
    ctl.bars = select(row1, 'Bars', barPairs);
    ctl.seed = h('input'); ctl.seed.type = 'number'; ctl.seed.min = '0'; ctl.seed.max = '999999'; ctl.seed.value = '1';
    field(row1, 'Seed', ctl.seed);
    ctl.newSeed = button(row1, 'New seed');
    ctl.drums = check(row1, 'Drums');
    ctl.arp = check(row1, 'Arpeggio');
    ctl.lw = select(row1, 'Lead wave', wavePairs);
    ctl.lv = h('input'); ctl.lv.type = 'range'; ctl.lv.min = '1'; ctl.lv.max = '15'; ctl.lv.value = '6';
    ctl.lvOut = h('output', 'mk-out', '6');
    var lvLabel = field(row1, 'Lead volume', ctl.lv);
    lvLabel.appendChild(ctl.lvOut);
    ctl.nameMsg = h('p', 'mk-note mk-err');
    root.appendChild(ctl.nameMsg);
    ctl.paramMsg = h('p', 'mk-note mk-err mk-param-msg');
    root.appendChild(ctl.paramMsg);

    var row2 = h('div', 'mk-row mk-transport');
    root.appendChild(row2);
    ctl.play = button(row2, 'Play');
    ctl.play.setAttribute('aria-pressed', 'false');
    ctl.gen = button(row2, 'Generate');
    ctl.insert = button(row2, 'Insert into code');
    ctl.copy = button(row2, 'Copy');
    ctl.fit = button(row2, 'Fit voices');
    ctl.callBox = check(row2, 'Start it when the game starts');
    ctl.callBox.checked = true;
    ctl.meter = h('span', 'mk-meter', '');
    row2.appendChild(ctl.meter);
    ctl.info = h('span', 'mk-info', '');
    row2.appendChild(ctl.info);
    var notes = h('div', 'mk-notes');
    root.appendChild(notes);
    ctl.sound = h('p', 'mk-note mk-sound'); ctl.sound.setAttribute('role', 'status');
    ctl.result = h('p', 'mk-note mk-result'); ctl.result.setAttribute('role', 'status');
    notes.appendChild(ctl.sound); notes.appendChild(ctl.result);

    var row2Dyn = h('div', 'mk-row mk-dyn');
    root.appendChild(row2Dyn);
    ctl.trDown = button(row2Dyn, 'Key -1');
    ctl.trUp = button(row2Dyn, 'Key +1');
    ctl.snap = button(row2Dyn, 'Snap scale');
    ctl.retarget = button(row2Dyn, 'Retarget');
    ctl.section = select(row2Dyn, 'Section', [['main', 'main']]);
    ctl.addSec = button(row2Dyn, '+ Section');
    ctl.delSec = button(row2Dyn, 'Del section');
    ctl.order = h('input', 'mk-order'); ctl.order.type = 'text';
    ctl.order.setAttribute('autocomplete', 'off'); ctl.order.setAttribute('spellcheck', 'false');
    field(row2Dyn, 'Order', ctl.order);

    var row3 = h('div', 'mk-row mk-tools');
    root.appendChild(row3);
    var toolBox = h('div', 'mk-toolbox'); toolBox.setAttribute('role', 'radiogroup'); toolBox.setAttribute('aria-label', 'Roll tool');
    row3.appendChild(h('span', 'mk-fl', 'Roll tool'));
    var toolIn = {};
    [['note', 'Note'], ['hold', 'Hold'], ['erase', 'Erase']].forEach(function (p) {
      var l = h('label', 'mk-chk'), r = h('input');
      r.type = 'radio'; r.name = 'mk-tool-' + myId; r.value = p[0]; r.checked = p[0] === 'note';
      l.appendChild(r); l.appendChild(h('span', '', p[1]));
      toolBox.appendChild(l);
      toolIn[p[0]] = r;
      on(r, 'change', function () { if (r.checked) tool = p[0]; });
    });
    row3.appendChild(toolBox);
    ctl.chords = h('div', 'mk-chords');
    row3.appendChild(ctl.chords);

    var scroller = h('div', 'mk-roll');
    root.appendChild(scroller);
    var canvas = h('canvas', 'mk-canvas');
    canvas.tabIndex = 0;
    canvas.setAttribute('role', 'application');
    canvas.setAttribute('aria-label', 'Piano roll. Arrow keys move the cursor, Enter or Space applies the roll tool, Delete erases.');
    scroller.appendChild(canvas);
    var cx = canvas.getContext ? canvas.getContext('2d') : null;
    ctl.live = h('p', 'mk-live'); ctl.live.setAttribute('aria-live', 'polite');
    root.appendChild(ctl.live);

    var lanes = h('div', 'mk-lanes');
    root.appendChild(lanes);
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
          on(mb, 'change', function () { mutes[lane] = mb.checked; });
        }
        var ll = h('label', 'mk-chk'), lb = h('input'); lb.type = 'checkbox'; lb.checked = locks[lane];
        lb.setAttribute('aria-label', 'Lock ' + LANE_TITLES[lane]);
        ll.appendChild(lb); ll.appendChild(h('span', '', 'Lock'));
        r.appendChild(ll);
        lockBox[lane] = lb;
        on(lb, 'change', function () { locks[lane] = lb.checked; });
        var msg = h('p', 'mk-note mk-err mk-lane-msg');
        r.appendChild(msg);
        lanes.appendChild(r);
        laneIn[lane] = inp; laneMsg[lane] = msg; laneBtn[lane] = rb;
        on(inp, 'input', function () { onLaneText(lane); });
        on(rb, 'click', function () { onReroll(lane); });
      })(i);
    }

    var listBox = h('div', 'mk-listbox');
    root.appendChild(listBox);
    listBox.appendChild(h('h3', 'mk-h', 'Tunes in this cart'));
    ctl.list = h('ul', 'mk-list');
    listBox.appendChild(ctl.list);

    ctl.copyArea = h('textarea', 'mk-copy');
    ctl.copyArea.readOnly = true; ctl.copyArea.hidden = true;
    ctl.copyArea.setAttribute('aria-label', 'Tune text to copy');
    root.appendChild(ctl.copyArea);

    // ---- tune state -------------------------------------------------------------------------------------------
    function tuneErrors() { return M.validate(tune); }
    function currentName() { return NAME_RE.test(ctl.name.value) ? ctl.name.value : null; }
    function named() { var t = M.revoice(tune, {}); t.name = ctl.name.value; t.id = t.name; return t; }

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
      refreshDynControls(t);
    }
    function refreshDynControls(t) {
      var names = M.sectionNames ? M.sectionNames(t) : ['main'];
      if (names.indexOf(activeSection) < 0) activeSection = 'main';
      clear(ctl.section);
      for (var k = 0; k < names.length; k++) addOption(ctl.section, names[k], names[k]);
      ctl.section.value = activeSection;
      ctl.delSec.disabled = (activeSection === 'main');
      ctl.addSec.disabled = !!(t.sections && t.sections.length >= 4);
      ctl.order.value = M.formatOrder ? M.formatOrder(t) : '';
      ctl.order.setAttribute('aria-invalid', 'false');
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
      setTune(M.generate(p));
      setControlsFromTune(tune);
    }
    function randomSeed() { return Math.floor(Math.random() * 1000000) % 1000000; }

    // ---- refresh the pieces -----------------------------------------------------------------------------------
    function refreshLanes(skip) {
      var errs = tuneErrors(), pm = [], vt = curView();
      for (var q = 0; q < errs.length; q++) if (typeof errs[q].lane === 'string') pm.push(errs[q].msg);
      ctl.paramMsg.textContent = pm.join('. ');
      for (var l = 0; l < 5; l++) {
        if (l !== skip) laneIn[l].value = l === 3 ? vt.drums.replace(/0/g, '.') : vt[['lead', 'bass', 'arp', 'drums', 'chords'][l]];
        var e = null;
        if (activeSection === 'main') {
          for (var k = 0; k < errs.length; k++) if (errs[k].lane === l) { e = errs[k]; break; }
        }
        showLaneError(l, e);
        laneBtn[l].disabled = !M.canReroll(vt);
      }
      refreshDynControls(tune);
    }
    function showLaneError(l, e) {
      laneIn[l].setAttribute('aria-invalid', e ? 'true' : 'false');
      laneMsg[l].textContent = e ? e.msg : '';
    }
    function refreshChords() {
      var vt = curView(), nb = bars(), key = activeSection + ':' + nb + ':' + vt.mode, b;
      if (key === chordKey) {                            // same shape: only set the values, so a focused select keeps focus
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
    function tuneElsewhere(name) {
      for (var k = 0; k < elsewhere.length; k++) if (elsewhere[k].name === name && elsewhere[k].ok) return elsewhere[k];
      return null;
    }
    function tuneHere(name) {
      for (var k = 0; k < blocks.length; k++) if (blocks[k].name === name && blocks[k].ok) return true;
      return false;
    }
    function updateButtons() {
      var ro = !!host.readOnly();
      var exists = tuneHere(ctl.name.value);
      var away = exists ? null : tuneElsewhere(ctl.name.value);
      ctl.insert.textContent = exists ? 'Update in code' : away ? 'Open ' + away.name + ' (' + away.path + ')' : 'Insert into code';
      ctl.insert.disabled = ro && !away;
      ctl.callBox.disabled = exists;
      ctl.insert.title = ro ? readOnlyWhy() : '';
    }
    function refreshAll(skipLane) {
      refreshLanes(skipLane);
      refreshChords();
      layout();
      updateMeter();
      updateButtons();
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
    // the list line of a tune: its name, then the bars and the tempo
    function describeBlock(b, src) {
      var text = b.name, warn = '';
      if (!b.ok) warn = 'cannot be read: line ' + (b.error ? b.error.line : '?') + ': ' + (b.error ? b.error.msg : 'unknown');
      else {
        var p = M.parse(src.slice(b.start, b.end));
        if (p.tune) {
          var nb = p.tune.chords.length;
          text += ' - ' + nb + (nb === 1 ? ' bar, ' : ' bars, ') + M.bpm(p.tune.tps) + ' bpm' + ((p.tune.vary && p.tune.vary.length) ? ', vary' : '');
          var errs = M.validate(p.tune);
          if (errs.length) warn = 'warning: ' + errs[0].msg;
        }
      }
      return { text: text, warn: warn };
    }
    function refreshBlocks() {
      var src = ext.ta.value;
      seenVersion = ext.version !== undefined ? ext.version : src;
      blocks = M.findBlocks(src);
      elsewhere = [];
      otherFiles().forEach(function (f) {
        M.findBlocks(f.text).forEach(function (b) { b.path = f.path; b.src = f.text; elsewhere.push(b); });
      });
      if (!nameTouched && openedFrom === null) ctl.name.value = nextFreeName();
      offAll(listL);
      clear(ctl.list);
      function addRow(b, text, path) {
        var d = describeBlock(b, text), li = h('li', 'mk-item');
        li.appendChild(h('span', 'mk-item-t', d.text));
        if (path) li.appendChild(h('span', 'mk-item-file', path));
        if (d.warn) li.appendChild(h('span', 'mk-badge', d.warn));
        var ob = button(li, 'Open', 'mk-btn mk-open');
        ob.setAttribute('aria-label', 'Open ' + b.name + (path ? ' in ' + path : ''));
        ob.disabled = !b.ok;
        onList(listL, ob, 'click', function () { if (path) openElsewhere(path, b.name); else openBlock(b.name); });
        ctl.list.appendChild(li);
      }
      blocks.forEach(function (b) { addRow(b, src, ''); });
      elsewhere.forEach(function (b) { addRow(b, b.src, b.path); });
      if (!blocks.length && !elsewhere.length) ctl.list.appendChild(h('li', 'mk-item mk-none', 'No tunes in this cart yet.'));
      updateButtons();
    }
    // a tune of another file: that file comes into the editor first, so Update in code writes where the tune lives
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
        if (blocks[k].name !== name) continue;
        var p = M.parse(src.slice(blocks[k].start, blocks[k].end));
        if (!p.tune) { setResult('Line ' + p.error.line + ': ' + p.error.msg); return; }
        stop();
        var undoAt = codeUndoAt, redoAt = codeRedoAt;     // Open changes neither the code nor its tune text: the code-undo window stays
        undo = M.makeUndo(UNDO_LIMIT);                 // the tool's undo history starts again with the opened tune
        openedFrom = name; nameTouched = true; activeSection = 'main';
        ctl.name.value = name;
        ctl.name.setAttribute('aria-invalid', 'false'); ctl.nameMsg.textContent = '';
        ctl.preset.value = '';
        setControlsFromTune(p.tune);
        setTune(p.tune);
        codeUndoAt = undoAt; codeRedoAt = redoAt;
        setResult('Opened tune_' + name + '.');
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
    // only the control that changed is written, so an out-of-range value in another field is never rewritten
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
      if (r < LEAD_ROWS) return { name: 'lead', deg: LEAD_ROWS - 1 - r };
      return { name: ROW_NAMES[r - LEAD_ROWS], deg: 0 };
    }
    function rollEdit(step, r, tl) {
      var info = rowInfo(r), vt = curView();
      var nextSec = M.editCell(vt, { row: info.name, step: step, deg: info.deg }, tl);
      if (tuneText(nextSec) !== tuneText(vt)) commitSec(nextSec);
    }
    function onUndo(redo) {
      if (typeof ext.version === 'number' && (redo ? codeRedoAt : codeUndoAt) === ext.version) {
        if (redo ? ext.redo() : ext.undo()) {
          codeUndoAt = redo ? ext.version : -1; codeRedoAt = redo ? -1 : ext.version;
          refreshBlocks();
          if (!root.contains(doc.activeElement)) ctl.insert.focus();   // the clicked Open button went with its block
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

    // ---- the roll ---------------------------------------------------------------------------------------------
    function layout() {
      var coarse = !!(win.matchMedia && win.matchMedia('(pointer: coarse)').matches);
      cw = coarse ? 24 : 14; rh = coarse ? 22 : 12;
      dpr = Math.min(2, win.devicePixelRatio || 1);
      var n = bars() * 16, w = LBL_W + n * cw, hh = HDR_H + ROLL_ROWS * rh;
      var pw = Math.round(w * dpr), ph = Math.round(hh * dpr);
      if (canvas.width !== pw) canvas.width = pw;            // assigning resets the backing store: only when it changes
      if (canvas.height !== ph) canvas.height = ph;
      canvas.style.width = w + 'px'; canvas.style.height = hh + 'px';
      if (cursor.step >= n) cursor.step = n - 1;
    }
    function tok(cs, name, fallback) { var v = cs && cs.getPropertyValue ? String(cs.getPropertyValue(name)).trim() : ''; return v || fallback; }
    // per step: {deg, onset} for the lead, {ch, onset} for bass; a hold lasts at most 16 steps (the player's run cap)
    function sustain(rowText, isNote, n) {
      var out = [], cur = null, run = 0;
      for (var s = 0; s < n; s++) {
        var ch = rowChar(rowText, s), v = isNote(ch);
        if (v !== null) { cur = v; run = 1; out.push({ v: v, onset: true }); }
        else if (ch === '.' && cur !== null && run < 16) { run++; out.push({ v: cur, onset: false }); }
        else { cur = null; run = 0; out.push(null); }
      }
      return out;
    }
    function leadCells() { return sustain(curView().lead, function (c) { var d = degOf(c); return d >= 0 ? d : null; }, bars() * 16); }
    function bassCells() { return sustain(curView().bass, function (c) { return BASS_NAMES[c] ? c : null; }, bars() * 16); }
    function arpCells() {
      var vt = curView(), n = bars() * 16, out = [], ar = 0;
      for (var s = 0; s < n; s++) {
        var ch = rowChar(vt.arp, s);
        if (ch === '-') ar = 0;
        var onset = ch >= '2' && ch <= '4';
        if (onset) ar = +ch;
        out.push(ar > 0 ? { v: ar, onset: onset } : null);
      }
      return out;
    }
    function drawBits(s) { var c = rowChar(curView().drums, s); return c >= '1' && c <= '7' ? +c : 0; }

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
      // the glyph on a cell is black or white, whichever reads better on that lane colour (WCAG relative luminance)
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
      var mask = M.MODES[vt.mode] ? M.MODES[vt.mode].mask : 127, r, s;
      // row backgrounds, labels
      for (r = 0; r < ROLL_ROWS; r++) {
        var y = HDR_H + r * rh;
        cx.globalAlpha = 1;
        if (r < LEAD_ROWS) {
          var d = LEAD_ROWS - 1 - r, inScale = ((mask >> (d % 7)) & 1) !== 0;
          if (d % 7 === 0) { cx.globalAlpha = 0.14; cx.fillStyle = TX; cx.fillRect(LBL_W, y, n * cw, rh); }
          cx.globalAlpha = inScale ? 0.9 : 0.4; cx.fillStyle = TX;
          cx.fillText(d + ' ' + noteName(d), 3, y + rh / 2);
        } else {
          cx.globalAlpha = 0.9; cx.fillStyle = TX;
          cx.fillText(ROW_TITLES[r - LEAD_ROWS], 3, y + rh / 2);
        }
      }
      // grid lines
      cx.fillStyle = TX;
      for (s = 0; s <= n; s++) {
        cx.globalAlpha = s % 16 === 0 ? 0.6 : (s % 4 === 0 ? 0.25 : 0.1);
        cx.fillRect(LBL_W + s * cw, HDR_H, 1, ROLL_ROWS * rh);
      }
      cx.globalAlpha = 0.25;
      for (r = 0; r <= ROLL_ROWS; r++) if (r === LEAD_ROWS || r === 0 || r === ROLL_ROWS) cx.fillRect(LBL_W, HDR_H + r * rh, n * cw, 1);
      // chord numerals
      cx.globalAlpha = 1; cx.fillStyle = TX; cx.font = '10px ' + MONO;
      for (var b = 0; b < nb; b++) {
        var c = vt.chords.charCodeAt(b) - 48;
        cx.fillText(c >= 0 && c <= 6 ? roman(vt.mode, c) : '?', LBL_W + b * 16 * cw + 3, HDR_H / 2);
      }
      cx.font = '9px ' + MONO;
      // notes
      function cell(step, r2, k, glyph, onset) {
        var x = LBL_W + step * cw, y2 = HDR_H + r2 * rh;
        cx.globalAlpha = onset ? 1 : 0.6;
        cx.fillStyle = laneColor(k);
        cx.fillRect(x + 1, y2 + 1, cw - 1, rh - 2);
        // an outline in the text colour keeps every cell visible on either theme, whatever the lane colour
        cx.globalAlpha = onset ? 0.85 : 0.5; cx.strokeStyle = TX; cx.lineWidth = 1;
        cx.strokeRect(x + 1.5, y2 + 1.5, cw - 2, rh - 3);
        if (onset && glyph) { cx.globalAlpha = 1; cx.fillStyle = glyphColor(k); cx.fillText(glyph, x + 3, y2 + rh / 2); }
      }
      var lc = leadCells(), bc = bassCells(), ac = arpCells();
      for (s = 0; s < n; s++) {
        if (lc[s]) cell(s, LEAD_ROWS - 1 - lc[s].v, 0, '', lc[s].onset);
        if (bc[s]) cell(s, LEAD_ROWS, 1, bc[s].v, bc[s].onset);
        if (ac[s]) cell(s, LEAD_ROWS + 1, 2, String(ac[s].v), ac[s].onset);
        var bits = drawBits(s);
        if (bits & 1) cell(s, LEAD_ROWS + 2, 3, 'K', true);
        if (bits & 2) cell(s, LEAD_ROWS + 3, 4, 'S', true);
        if (bits & 4) cell(s, LEAD_ROWS + 4, 5, 'H', true);
      }
      // play cursor and cell cursor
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
        what = 'lead degree ' + info.deg + ' (' + noteName(info.deg) + '), ' + (cc && cc.v === info.deg ? (cc.onset ? 'note' : 'hold') : 'empty');
      } else if (info.name === 'bass') {
        var bb = bassCells()[step];
        what = 'bass, ' + (bb ? (bb.onset ? BASS_NAMES[bb.v] + ' note' : 'hold') : 'empty');
      } else if (info.name === 'arp') {
        var aa = arpCells()[step];
        what = 'arpeggio, ' + (aa ? (aa.onset ? 'rate ' + aa.v : 'running at rate ' + aa.v) : 'off');
      } else {
        var bit = info.name === 'kick' ? 1 : info.name === 'snare' ? 2 : 4;
        what = info.name + ', ' + ((drawBits(step) & bit) ? 'on' : 'off');
      }
      return nb ? where + what : what;
    }
    function moveCursor(ds, dr) {
      var n = bars() * 16;
      cursor.step = Math.max(0, Math.min(n - 1, cursor.step + ds));
      cursor.row = Math.max(0, Math.min(ROLL_ROWS - 1, cursor.row + dr));
      ctl.live.textContent = describeCell(cursor.step, cursor.row);
      scrollToStep(cursor.step);
      draw();
    }
    function cellAt(ev) {
      var rect = canvas.getBoundingClientRect(), x = ev.clientX - rect.left - LBL_W, y = ev.clientY - rect.top - HDR_H;
      var step = Math.floor(x / cw), r = Math.floor(y / rh);
      if (x < 0 || y < 0 || step >= bars() * 16 || r >= ROLL_ROWS) return null;
      return { step: step, row: r };
    }
    var down = null;
    on(canvas, 'pointerdown', function (ev) {
      if (ev.button > 0) { down = null; return; }                // only the primary button (or a touch) edits
      var c = cellAt(ev);
      down = c ? { c: c, x: ev.clientX, y: ev.clientY } : null;
    });
    on(canvas, 'pointerup', function (ev) {
      var d = down; down = null;
      if (ev.button > 0) return;
      if (!d || Math.abs(ev.clientX - d.x) > 6 || Math.abs(ev.clientY - d.y) > 6) return;   // a drag scrolls, a tap edits
      cursor.step = d.c.step; cursor.row = d.c.row;
      if (canvas.focus) canvas.focus();
      rollEdit(d.c.step, d.c.row, tool);
      ctl.live.textContent = describeCell(cursor.step, cursor.row);
    });
    on(canvas, 'pointercancel', function () { down = null; });
    on(canvas, 'keydown', function (ev) {
      var k = ev.key, handled = true;
      if (ev.ctrlKey || ev.metaKey || ev.altKey) return;
      if (k === 'ArrowLeft') moveCursor(-1, 0);
      else if (k === 'ArrowRight') moveCursor(1, 0);
      else if (k === 'ArrowUp') moveCursor(0, -1);
      else if (k === 'ArrowDown') moveCursor(0, 1);
      else if (k === 'Enter' || k === ' ') { rollEdit(cursor.step, cursor.row, tool); ctl.live.textContent = describeCell(cursor.step, cursor.row); }
      else if (k === 'Delete' || k === 'Backspace') { rollEdit(cursor.step, cursor.row, 'erase'); ctl.live.textContent = describeCell(cursor.step, cursor.row); }
      else handled = false;
      if (handled) ev.preventDefault();
    });

    // ---- audition ---------------------------------------------------------------------------------------------
    function updatePlayButton() {
      ctl.play.textContent = playing ? 'Stop' : 'Play';
      ctl.play.setAttribute('aria-pressed', playing ? 'true' : 'false');
    }
    var MUSIC_OFF_NOTE = 'Music is off in the toolbar; the audition still plays.';
    function joinNotes(a, b) { return a ? a + (/\.$/.test(a) ? ' ' : '. ') + b : b; }
    function soundNote() {
      var s = host.audio.muted() ? 'Sound is off. Turn on Sound in the toolbar to hear the tune.' : !host.audio.running() ? 'Tap to enable sound' : '';
      if (host.audio.musicOff && host.audio.musicOff()) s = joinNotes(s, MUSIC_OFF_NOTE);   // option B's switch (plan_MUSIC_KIT 2.7)
      return s;
    }
    function checkSound() { ctl.sound.textContent = soundNote(); }
    function tickOnce() {
      frame++;
      var ev = P.call(frame, tune), out = [];
      for (var k = 0; k < ev.length; k++) {
        var e = ev[k];
        if (e[5] >= 0 && e[5] < 4 && mutes[e[5]]) continue;
        out.push(e[0], e[1], e[2], e[3], e[4]);
      }
      if (out.length) host.audio.play(new Int32Array(out));
      var playingSec = (P.dyn && P.dyn.curSec > 0 && tune.sections && tune.sections[P.dyn.curSec - 1]) ? tune.sections[P.dyn.curSec - 1].name : 'main';
      var n = bars() * 16;
      playStep = playingSec === activeSection ? (P.state.s + n - 1) % n : -1;
    }
    function loop(now) {
      raf = 0;
      if (!playing || destroyed) return;
      if (host.cartId() !== cartAtStart || doc.hidden) { stop(); return; }
      rafFrames++;
      if (lastT === null) { lastT = now; acc = 0; }
      else {
        acc += now - lastT; lastT = now;
        var n = 0;
        while (acc >= TICK_MS && n < MAX_TICKS) { acc -= TICK_MS; tickOnce(); n++; }
        if (acc >= TICK_MS) acc = 0;                     // the extra time is dropped (RC 4.B.7)
      }
      if (rafFrames === 1) { tickOnce(); }             // the first tick plays at once
      if (rafFrames >= 2) checkSound();                 // from the second frame on, so the note clears when sound unlocks
      if (playStep !== drawnStep) { drawnStep = playStep; scrollToPlay(); draw(); }
      raf = win.requestAnimationFrame(loop);
    }
    function scrollToStep(step) {
      var x = LBL_W + step * cw, l = scroller.scrollLeft, w = scroller.clientWidth;
      if (w > 0 && (x < l + LBL_W || x + cw > l + w)) scroller.scrollLeft = Math.max(0, x - LBL_W);
    }
    function scrollToPlay() { scrollToStep(playStep); }
    function play() {
      if (playing) return;
      var errs = tuneErrors();
      if (errs.length) { setResult('Fix the highlighted rows first: ' + errs[0].msg + '.'); return; }
      drawnStep = -2;
      P = M.createVaryPlayer ? M.createVaryPlayer() : M.createPlayer(); frame = 0; acc = 0; lastT = null; rafFrames = 0; playStep = -1;
      cartAtStart = host.cartId();
      playing = true;
      host.hold(true);
      var note = host.audio.muted() ? 'Sound is off. Turn on Sound in the toolbar to hear the tune.' : '';
      if (host.audio.musicOff && host.audio.musicOff()) note = joinNotes(note, MUSIC_OFF_NOTE);
      ctl.sound.textContent = note;
      updatePlayButton();
      raf = win.requestAnimationFrame(loop);
    }
    function stop() {
      if (!playing) return;
      playing = false;
      if (raf && win.cancelAnimationFrame) win.cancelAnimationFrame(raf);
      raf = 0; playStep = -1;
      ctl.sound.textContent = '';
      host.hold(false);
      updatePlayButton();
      draw();
    }

    // ---- insert, copy, fit ---------------------------------------------------------------------------
    function applyPlan(r) {
      ext.apply(r.at, r.at + r.del.length, r.ins, r.caret, r.caret, 'music');
    }
    function doInsert() {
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
      openedFrom = ctl.name.value; nameTouched = true;
      refreshBlocks();
      setResult(r.msg + (/[.]$/.test(r.msg) ? ' ' : '. ') + 'Ctrl+Z undoes it.');
    }
    function doCopy() {
      syncSource();
      var text;
      try { text = M.print(named()); }
      catch (e) { setResult('Nothing to copy yet: ' + ((e && e.message) || e)); return; }
      var okMsg = 'Copied the tune.';
      function fallback() {
        ctl.copyArea.value = text;
        ctl.copyArea.hidden = false;                    // shown, with the text selected, so it can be copied by hand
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
      for (var l = 0; l < 5; l++) if (lock[M.LANES ? M.LANES[l] : ['lead', 'bass', 'arp', 'drums', 'chords'][l]]) kept.push(['lead', 'bass', 'arp', 'drums', 'chords'][l]);
      setResult('Retargeted unlocked lanes (kept ' + kept.join(', ') + ').');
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
    function doDelSection() {
      if (activeSection === 'main') return;
      var rem = activeSection;
      var nt = M.removeSection(tune, rem);
      activeSection = 'main';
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

    // ---- wire the controls ------------------------------------------------------------------------------------
    on(ctl.preset, 'change', function () {
      if (ctl.preset.value === '') return;
      var pr = M.PRESETS[+ctl.preset.value], mood = null;
      for (var k = 0; k < M.MOODS.length; k++) if (M.MOODS[k].name === pr.mood) mood = M.MOODS[k];
      ctl.seed.value = String(pr.seed); ctl.seed.setAttribute('aria-invalid', 'false');   // a preset is its seed too (2.10)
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
    ['mood', 'bars', 'drums', 'arp'].forEach(function (n) { on(ctl[n], 'change', function () { customPreset(); generate(); }); });
    on(ctl.trDown, 'click', function () { transposeBy(-1); });
    on(ctl.trUp, 'click', function () { transposeBy(1); });
    on(ctl.snap, 'click', doSnapScale);
    on(ctl.retarget, 'click', doRetarget);
    on(ctl.section, 'change', function () {
      activeSection = ctl.section.value || 'main';
      setControlsFromTune(tune);
      refreshAll(-1);
    });
    on(ctl.addSec, 'click', doAddSection);
    on(ctl.delSec, 'click', doDelSection);
    on(ctl.order, 'change', onOrderChange);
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
    on(root, 'focusin', function (ev) {
      // a focus change inside the tune list must not rebuild the list (it would remove the button being pressed)
      if (ev && ev.target && ev.target !== root && ctl.list.contains && ctl.list.contains(ev.target)) return;
      if (!visible && !destroyed) show();            // an interaction after a cart switch that only called hide()
      else syncSource();
    });
    on(root, 'keydown', function (ev) {
      if (ev.key === 'Escape') {                       // stop an audition; the page's own Escape listeners must not also run (2.11)
        if (playing) stop();
        ev.preventDefault(); ev.stopPropagation();       // Esc anywhere in the panel, playing or not (2.11)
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
    setControlsFromTune(tune);
    refreshLanes(-1);
    refreshChords();
    layout();
    updateMeter();
    updatePlayButton();

    // ---- the returned object ----------------------------------------------------------------------------------
    function show() {
      if (destroyed) return;
      visible = true;
      if (!docListeners.length) onDoc('visibilitychange', function () { if (doc.hidden) stop(); });
      var cart = host.cartId();
      if (cart !== lastCart) { lastCart = cart; openedFrom = null; nameTouched = false; }
      refreshBlocks();
      var cb = caretBlock();
      if (cb && cb.name !== openedFrom) openBlock(cb.name);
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
      offAll(listeners); offAll(chordL); offAll(listL);
    }
    return { show: show, hide: hide, stop: stop, destroy: destroy };
  }

  EP.MusicUI = { mount: mount };
})();
