/* EP.App: module loader with fallback, 60 Hz loop, input, persistence, hot-reload UX, LED and status,
 * trap overlay, cart menu and abort recovery (spec 4.B.2, 4.B.6 .. 4.B.10).
 * Everything that comes from the module (diagnostics, trap messages, trace lines) is inserted with textContent. */
(function () {
  'use strict';
  const EP = (window.EP = window.EP || {});
  const HASH = location.hash;                    // debug switches are read once, at boot
  const MID = '\u00b7';
  const $ = function (id) { return document.getElementById(id); };
  const TICK_MS = 1000 / 60;

  // ---- storage (always through try/catch, with an in-memory fallback) --------------------------------
  const mem = new Map();
  const memOnly = new Set();             // keys whose last localStorage write failed: memory is the newest copy
  const store = {
    ls: function () {
      if (HASH === '#nostore') return null;
      try { return window.localStorage; } catch (e) { return null; }
    },
    get: function (k) {
      // memory wins only for keys whose write failed; otherwise localStorage may hold a newer copy from another tab
      if (memOnly.has(k) && mem.has(k)) return mem.get(k);
      try { const l = store.ls(); if (l) { const v = l.getItem(k); if (v !== null) return v; } } catch (e) { memOnly.add(k); }
      return mem.has(k) ? mem.get(k) : null;
    },
    warned: false,
    set: function (k, v) {
      mem.set(k, v);
      try { const l = store.ls(); if (l) l.setItem(k, v); memOnly.delete(k); if (!l) memOnly.add(k); }
      catch (e) {
        memOnly.add(k);
        if (!store.warned) {
          store.warned = true;
          try { addLog('browser storage is full or blocked: edits are kept only until this page closes', 'warn'); } catch (e2) { /* log not ready */ }
        }
      }
    },
    del: function (k) {
      mem.delete(k); memOnly.delete(k);
      try { const l = store.ls(); if (l) l.removeItem(k); } catch (e) { /* ignore */ }
    }
  };
  const NS = HASH === '#mock' ? 'ember-pocket:v1:mock:' : 'ember-pocket:v1:';
  const K_PREFS = NS + 'prefs';
  const keyDraft = function (id) { return NS + 'draft:' + id; };
  const keySaves = function (id) { return NS + 'saves:' + id; };
  const K_COMPILING = NS + 'compiling';
  const keyStuck = function (id) { return NS + 'stuck:' + id; };
  const keyPrev = function (id) { return NS + 'prev:' + id; };

  // ---- hung-compile guard (spec 4.B.9) ----------------------------------------------------------------------
  // A marker (cart, byte length, FNV-1a of the source) exists exactly while ec_load runs. It is removed when the call
  // returns and when it throws (so an ordinary crash never quarantines a good draft); only a call that never
  // returns (a hung compile) leaves it behind for the next boot.
  function fnv1a(bytes) {
    let h = 0x811c9dc5;
    for (let i = 0; i < bytes.length; i++) { h ^= bytes[i]; h = Math.imul(h, 0x01000193) >>> 0; }
    return h >>> 0;
  }
  function markCompiling(cart, bytes) {
    store.set(K_COMPILING, JSON.stringify({ cart: cart, len: bytes.length, hash: fnv1a(bytes) }));
  }
  function clearCompiling() { store.del(K_COMPILING); }
  // pure part (unit-checkable): does this marker describe that draft text?
  function markerMatches(marker, draft) {
    if (!marker || typeof marker !== 'object' || typeof draft !== 'string') return false;
    const bytes = new TextEncoder().encode(draft);
    return bytes.length === marker.len && fnv1a(bytes) === marker.hash;
  }
  // at boot: a leftover marker that matches the saved draft moves the draft to the stuck key. Returns { cart, text, replaced } or null.
  function takeStuckDraft(validCart) {
    const raw = store.get(K_COMPILING);
    if (raw === null) return null;
    clearCompiling();                                 // removed either way
    let m = null;
    try { m = JSON.parse(raw); } catch (e) { return null; }
    if (!m || typeof m.cart !== 'string' || !validCart(m.cart)) return null;
    const draft = store.get(keyDraft(m.cart));
    if (!markerMatches(m, draft)) return null;
    const old = store.get(keyStuck(m.cart));          // an older stuck draft is never overwritten without a notice
    const replaced = typeof old === 'string' && old !== draft;
    store.set(keyStuck(m.cart), draft);               // never deleted silently
    store.del(keyDraft(m.cart));
    return { cart: m.cart, text: draft, replaced: replaced };
  }
  // status text for resets beyond the 32 records the core sends (spec 2.13)
  function resetMoreText(total, shown) {
    return total > shown ? ' and ' + (total - shown) + ' more' : '';
  }

  // ---- diagnostics parsing (spec 2.14) --------------------------------------------------------------
  function parseDiag(text) {
    const out = [];
    const rows = text.split('\n');
    for (let i = 0; i < rows.length; i++) {
      const row = rows[i];
      if (!row) continue;
      const a = row.split('\t');
      out.push({ kind: a[0], line: (+a[1]) || 0, col: (+a[2]) || 0, msg: a.slice(3).join(' ') });
    }
    return out;
  }
  const ERROR_KINDS = new Set(['lex', 'parse', 'sema', 'load', 'lower', 'internal']);

  // ---- elements ---------------------------------------------------------------------------------------
  const el = {
    shell: $('shell'), well: $('screenWell'), stack: $('stack'), screen: $('screen'), fx: $('fxOverlay'),
    led: $('led'), loading: $('ovLoading'), pause: $('ovPause'), trap: $('ovTrap'), trapMsg: $('trapMsg'),
    trapLine: $('trapLine'), trapHint: $('trapHint'), trapResume: $('trapResume'), trapReset: $('trapReset'),
    crash: $('ovCrash'), crashTitle: $('crashTitle'), crashMsg: $('crashMsg'), crashBtn: $('crashBtn'),
    nosupport: $('ovNo'), noMsg: $('noMsg'),
    dpad: $('dpad'), cart: $('cartPick'), run: $('btnRun'), reset: $('btnReset'), keep: $('chkKeep'),
    fxBtn: $('btnFx'), sound: $('btnSound'), vol: $('vol'), soundNote: $('soundNote'), copy: $('btnCopy'),
    revert: $('btnRevert'), pop: $('confirmPop'), popText: $('confirmText'), popNo: $('confirmNo'), popYes: $('confirmYes'),
    chip: $('statusChip'), status: $('statusText'), perf: $('perf'), logList: $('logList'), logCount: $('logCount'),
    logClear: $('logClear'), codeChip: $('codeChip'), editor: $('editor'), editorWrap: $('editorWrap'),
    consoleCol: $('consoleCol'), info: $('infoBtn'), keymap: $('keymap'), undo: $('btnUndo'), redo: $('btnRedo')
  };

  // ---- app state ----------------------------------------------------------------------------------------
  let M = null, factory = null, factoryName = '', usingJS = false;
  let renderer = null, audio = null, editor = null;
  let carts = [];                       // [{ id, title, orig }]
  let cartId = 'last_ember';
  let prefs = { cart: 'last_ember', keep: true, fx: true, muted: false, vol: 0.7 };
  let loaded = false;                   // some program is installed
  let paused = false, trapped = false, idle = false, crashed = false;
  let errCount = 0;
  let lastGoodSrc = null;
  let lastRebootAt = -1e9;
  let draftTimer = 0, compileTimer = 0;
  let restoredPending = false;          // a stuck draft was restored into the editor and has not been compiled yet
  const restoredStuck = new Map();      // cart id -> the stuck text last restored this session (see heldByUndo)
  let lastErrKey = '', lastWarnKey = '';
  const enc = new TextEncoder();
  const hasFnNames = function () { return []; };

  // ---- module calls -------------------------------------------------------------------------------------
  const ABORT = { aborted: true };
  function safe(fn) {
    try { return fn(); } catch (e) { onAbort(e); return ABORT; }
  }

  function ecLoad(src, flags) {
    if (flags & 1) {
      const r0 = safe(function () { M._ec_set_seed(((Math.random() * 0x7fffffff) | 0) | 1); });
      if (r0 === ABORT) return null;
    }
    const t0 = performance.now();
    const res = safe(function () {
      const bytes = enc.encode(src);
      const p = M._ec_src_buffer(bytes.length);
      if (!p) return { rc: -1, diag: parseDiag('load\t0\t0\tsource too large\n') };
      M.HEAPU8.set(bytes, p);
      markCompiling(cartId, bytes);
      const rc = M._ec_load(bytes.length, flags);
      clearCompiling();
      return { rc: rc, diag: parseDiag(M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len())) };
    });
    clearCompiling();                                // also on the throw path (safe() caught it)
    if (res === ABORT) return null;
    res.ms = performance.now() - t0;
    if (res.rc === 0 || res.rc === 1) lastGoodSrc = src;
    afterCall();
    return res;
  }
  function stat(n) { const v = safe(function () { return M._ec_stat(n); }); return v === ABORT ? 0 : v; }

  function framebuffer() {
    const p = M._ec_framebuffer();
    return M.HEAPU8.subarray(p, p + 160 * 144);
  }
  function drainAudio() {
    const p = M._ec_audio_ptr() >> 2, n = M._ec_audio_count();
    if (n > 0) audio.play(M.HEAP32.slice(p, p + n * 5));
  }
  function drainLog() {
    const len = M._ec_log_len();
    if (len > 0) {
      const text = M.UTF8ToString(M._ec_log_ptr(), len);
      M._ec_log_clear();
      addLogBatch(text.split('\n').filter(function (l) { return l; }), 'trace');
    }
  }
  function afterCall() {
    if (!M || crashed) return;
    const r = safe(function () {
      drainAudio();
      drainLog();
      if (M._ec_saves_dirty()) persistSaves();
    });
    return r;
  }

  // ---- saves (spec 2.3, RC 2.10) -------------------------------------------------------------------------
  // n = slots in the running module; an older 8-slot module has no ec_save_count.
  function saveCount() { return (typeof M._ec_save_count === 'function') ? (M._ec_save_count() | 0) : 8; }
  function storedSaves(id) {               // the parsed JSON array, or [] (never null)
    let a = null;
    try { a = JSON.parse(store.get(keySaves(id)) || 'null'); } catch (e) { a = null; }
    return Array.isArray(a) ? a : [];
  }
  function persistSaves() {                // never shrinks the stored array (a 64-entry save survives an old module)
    const n = saveCount(), p = M._ec_saves() >> 2;
    const a = storedSaves(cartId);
    for (let i = 0; i < n; i++) a[i] = M.HEAP32[p + i] | 0;
    store.set(keySaves(cartId), JSON.stringify(a));
  }
  function writeSaves(id) {                // writes exactly n slots; missing entries are 0; extra entries ignored
    const n = saveCount(), p = M._ec_saves() >> 2, a = storedSaves(id);
    for (let i = 0; i < n; i++) M.HEAP32[p + i] = (a[i] | 0);
  }

  // ---- log panel ----------------------------------------------------------------------------------------
  let logN = 0;
  function addLog(text, cls, line, col) {
    const li = document.createElement('li');
    if (cls) li.className = cls;
    const t = document.createElement('span'); t.textContent = text; li.appendChild(t);
    if (line > 0) {
      const b = document.createElement('button'); b.type = 'button'; b.className = 'link';
      b.textContent = 'line ' + line;
      b.addEventListener('click', function () { editor.jumpTo(line, col || 0); });
      li.appendChild(document.createTextNode(' ')); li.appendChild(b);
    }
    const ul = el.logList;
    const stick = ul.scrollTop + ul.clientHeight >= ul.scrollHeight - 8;
    ul.appendChild(li); logN++;
    while (ul.children.length > 200) { ul.removeChild(ul.firstChild); logN--; }
    el.logCount.textContent = '(' + ul.children.length + ')';
    if (stick) ul.scrollTop = ul.scrollHeight;
  }

  // many lines in one drain: keep only the last 200, touch the layout once
  function addLogBatch(lines, cls) {
    if (lines.length > 200) lines = lines.slice(lines.length - 200);
    if (!lines.length) return;
    const ul = el.logList;
    const stick = ul.scrollTop + ul.clientHeight >= ul.scrollHeight - 8;
    const frag = document.createDocumentFragment();
    lines.forEach(function (text) {
      const li = document.createElement('li');
      if (cls) li.className = cls;
      const t = document.createElement('span'); t.textContent = text; li.appendChild(t);
      frag.appendChild(li);
    });
    ul.appendChild(frag);
    while (ul.children.length > 200) ul.removeChild(ul.firstChild);
    el.logCount.textContent = '(' + ul.children.length + ')';
    if (stick) ul.scrollTop = ul.scrollHeight;
  }

  // a Log line with one action button
  function addLogAction(text, cls, label, fn) {
    addLog(text, cls);
    const li = el.logList.lastElementChild;
    if (!li) return;
    const b = document.createElement('button'); b.type = 'button'; b.className = 'link'; b.textContent = label;
    b.addEventListener('click', fn);
    li.appendChild(document.createTextNode(' ')); li.appendChild(b);
  }

  // ---- status line, chip and LED -------------------------------------------------------------------------
  function ledState() {
    if (!loaded || idle) return 'off';
    if (trapped) return 'trap';
    if (paused) return 'pause';
    return 'running';
  }
  function refreshChip() {
    let label, cls;
    if (crashed) { label = 'STOPPED'; cls = 'chip-idle'; }
    else if (trapped) { label = 'TRAP'; cls = 'chip-trap'; }
    else if (errCount > 0) { label = 'ERRORS'; cls = 'chip-errors'; }
    else if (paused) { label = 'PAUSED'; cls = 'chip-paused'; }
    else if (!loaded || idle) { label = 'IDLE'; cls = 'chip-idle'; }
    else { label = 'LIVE'; cls = 'chip-live'; }
    el.chip.textContent = label;
    el.chip.className = 'chip ' + cls;
    let ls = crashed ? 'off' : trapped ? 'trap' : (!loaded || idle) ? 'off' : paused ? 'pause' : 'running';
    if (trapped && !loaded && !crashed) ls = 'trap';
    el.led.className = 'led st-' + ls + (errCount > 0 && !trapped && !paused && !crashed && loaded ? ' has-errors' : '');
    el.pause.hidden = !(paused && !trapped && loaded);
    el.run.textContent = paused ? 'Run' : 'Pause';
    el.run.setAttribute('aria-label', paused ? 'Run' : 'Pause');
  }
  // parts: array of strings or { link, line, col }
  function setStatus(parts) {
    const s = el.status;
    s.textContent = '';
    if (usingJS && M && parts.length && !parts.some(function (q) { return typeof q === 'string' && q.indexOf('pure-JS') >= 0; })) {
      parts = parts.slice(); parts.push(' ' + MID + ' pure-JS console (slower)');
    }
    parts.forEach(function (p) {
      if (typeof p === 'string') { s.appendChild(document.createTextNode(p)); return; }
      const b = document.createElement('button'); b.type = 'button'; b.className = 'link';
      b.textContent = p.link;
      b.addEventListener('click', function () { if (p.fn) p.fn(); else editor.jumpTo(p.line, p.col); });
      s.appendChild(b);
    });
  }

  // ---- compile / load results (spec 4.B.9) --------------------------------------------------------------
  function logDiagnostics(diag) {
    const errs = diag.filter(function (d) { return ERROR_KINDS.has(d.kind); });
    const key = errs.map(function (d) { return d.line + ':' + d.col + ':' + d.msg; }).join('|');
    if (key && key !== lastErrKey) {
      errs.slice(0, 5).forEach(function (d) { addLog(d.kind + ' error: ' + d.msg, 'err', d.line, d.col); });
      if (errs.length > 5) addLog('(' + (errs.length - 5) + ' more errors)', 'err');
    }
    lastErrKey = key;
    const warns = diag.filter(function (d) { return d.kind === 'warn'; });
    const wkey = warns.map(function (d) { return d.line + ':' + d.msg; }).join('|');
    if (wkey && wkey !== lastWarnKey) warns.forEach(function (d) { addLog('warning: ' + d.msg, 'warn', d.line, d.col); });
    lastWarnKey = wkey;
  }

  function showTrap() {
    trapped = true;
    const phase = stat(12);
    let line = stat(11), msg = 'runtime trap';
    const raw = safe(function () { return M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()); });
    if (raw !== ABORT) {
      const recs = parseDiag(raw).filter(function (d) { return d.kind === 'trap'; });
      if (recs.length) { const r = recs[recs.length - 1]; msg = r.msg; if (r.line > 0) line = r.line; }
    }
    editor.setTrap(line, msg);
    el.trapMsg.textContent = msg;
    el.trapLine.textContent = line > 0 ? 'line ' + line : '';
    el.trapLine.hidden = !(line > 0);
    el.trapLine.onclick = function () { editor.jumpTo(line, 0); };
    const h = EP.Editor.hintFor(msg, []);
    el.trapHint.textContent = h || '';
    el.trapHint.hidden = !h;
    el.trapResume.hidden = !(phase === 2 || phase === 3);
    el.trap.hidden = false;
    addLog('TRAP: ' + msg + (line > 0 ? '' : ''), 'err', line, 0);
    setStatus(['trapped ' + MID + ' ' + msg]);
    refreshChip();
  }
  function hideTrap() {
    trapped = false;
    el.trap.hidden = true;
    editor.clearTrap();
  }

  function handleLoad(r, mode) {
    // mode: 'edit' | 'reset' | 'boot'
    const diag = r.diag;
    logDiagnostics(diag);
    const errs = diag.filter(function (d) { return ERROR_KINDS.has(d.kind); });
    const id = stat(10);
    if (r.rc === -1) {
      errCount = errs.length;
      editor.setDiagnostics(diag);
      setStatus([errs.length + (errs.length === 1 ? ' error' : ' errors') + ' ' + MID + ' ' +
        (loaded ? 'still running build #' + id : 'nothing running yet')]);
      refreshChip();
      return;
    }
    // some program is now installed
    errCount = 0;
    loaded = true;
    editor.setDiagnostics([]);
    hideTrap();
    idle = stat(4) === 2;
    const ms = Math.round(r.ms * 10) / 10;
    if (r.rc === -2) {
      if (stat(12) !== 0) { showTrap(); return; }
      idle = true;
      setStatus(['@entry declined to start']);
      refreshChip();
      return;
    }
    if (r.rc === 0) {
      setStatus(['restarted ' + MID + ' build #' + id + ' ' + MID + ' ' + ms + ' ms']);
      addLog('compiled ' + MID + ' build #' + id + ' ' + MID + ' ' + (mode === 'boot' ? 'loaded' : 'restarted') + ' ' + MID + ' ' + ms + ' ms', 'ok');
    } else {
      const k = stat(7), a = stat(8), rs = stat(9);
      addLog('hot-swapped ' + MID + ' build #' + id + ' ' + MID + ' kept ' + k + (a > 0 ? ', new ' + a : '') + (rs > 0 ? ', reset ' + rs : '') + ' ' + MID + ' ' + ms + ' ms', 'ok');
      const parts = ['hot-swapped ' + MID + ' build #' + id + ' ' + MID + ' ' + ms + ' ms ' + MID + ' kept ' + k];
      if (a > 0) parts.push(' ' + MID + ' new ' + a);
      if (rs > 0) {
        parts.push(' ' + MID + ' reset ' + rs + ': ');
        const recs = diag.filter(function (d) { return d.kind === 'reset'; });
        recs.forEach(function (d, i) {
          if (i) parts.push(', ');
          parts.push({ link: d.msg, line: d.line, col: d.col });
          addLog('reset by the hot swap: ' + d.msg, 'warn', d.line, d.col);
        });
        const more = resetMoreText(rs, recs.length);
        if (more) { parts.push(more); addLog('reset by the hot swap: ' + (rs - recs.length) + ' more (not listed)', 'warn'); }
        if (rs > (k + rs) / 2) parts.push(' ' + MID + ' most state was reset: press Reset for a clean start');
      }
      setStatus(parts);
    }
    if (idle) setStatus(['idle ' + MID + ' add an @on_tick function to run every frame']);
    refreshChip();
  }

  function compile(mode) {
    if (!M || crashed) return;
    clearTimeout(compileTimer);
    const wasRestored = restoredPending;
    if (restoredPending) { restoredPending = false; draftDirty = true; }
    persistDraft();                                  // the guard compares the marker with the saved draft: save it first
    const src = editor.getValue();
    lastCompiledSrc = src;
    const flags = (mode === 'reset' || !el.keep.checked || !loaded) ? 1 : 0;
    const r = ecLoad(src, flags);
    if (!r) return;
    if (discardedStuck.get(cartId) === src) discardedStuck.delete(cartId);   // it compiled: a discard of its old copy must not hide it from the backup
    if (wasRestored) {
      if (restoredStuck.get(cartId) === src) restoredStuck.delete(cartId);   // this very text compiled: it is no longer suspect
      store.del(keyStuck(cartId));
      addLog('the restored stuck draft finished compiling (it no longer hangs), so its stuck copy was removed', 'ok');
    }
    if (r.rc === -1 && mode === 'reset' && loaded) {
      // Reset with a source that does not compile: restart the last good build and keep the errors shown.
      handleLoad(r, mode);
      const seedOk = safe(function () { M._ec_set_seed(((Math.random() * 0x7fffffff) | 0) | 1); });
      if (seedOk === ABORT) return;
      const rr = safe(function () { return M._ec_reset(); });
      if (rr === ABORT) return;
      afterCall();
      hideTrap();
      idle = stat(4) === 2;
      if (rr === -2 && stat(12) !== 0) showTrap();
      const n = r.diag.filter(function (d) { return ERROR_KINDS.has(d.kind); }).length;
      setStatus([n + (n === 1 ? ' error' : ' errors') + ' ' + MID + ' restarted the last good build #' + stat(10)]);
      refreshChip();
      return;
    }
    handleLoad(r, mode);
  }

  // cold-load a cart: its draft, else its original; a draft that does not compile falls back to the original
  function coldLoadCart(id) {
    const c = carts.find(function (x) { return x.id === id; }) || carts[0];
    clearTimeout(compileTimer);
    cartId = c.id;
    restoredPending = false;
    cartReady = true;
    editor.setReadOnly(false);
    safe(function () { writeSaves(cartId); });
    const draft = store.get(keyDraft(cartId));
    const src = (typeof draft === 'string' && draft.length) ? draft : c.orig;
    editor.setBuffer(cartId, src);                   // switching back to a cart keeps its undo when the text matches
    lastErrKey = ''; lastWarnKey = '';
    loaded = false; idle = false; hideTrap(); errCount = 0;
    let r = ecLoad(src, 1);
    if (!r) return;
    if (r.rc === -1 && src !== c.orig) {
      const bad = r;
      r = ecLoad(c.orig, 1);
      if (!r) return;
      loaded = true;
      handleLoad(r, 'boot');
      errCount = bad.diag.filter(function (d) { return ERROR_KINDS.has(d.kind); }).length;
      editor.setDiagnostics(bad.diag);
      setStatus([errCount + (errCount === 1 ? ' error' : ' errors') + ' ' + MID + ' your saved draft did not compile; running the original, build #' + stat(10)]);
      refreshChip();
      return;
    }
    handleLoad(r, 'boot');
  }

  // the hung-compile notice (4.B.9): the draft was set aside, the original runs; Restore puts the text in the editor.
  // Invariants: nothing the user wrote is lost silently (text this replaces is kept under keyPrev(id) unless it equals the
  // original, the incoming text or the stuck copy); stuck text never enters a backup and never compiles by itself
  // (restoredPending, no draft write); every Log link is bound to the exact text it was created for.
  // the cart's stuck copy, or the stuck text restored earlier this session (its stuck copy may since have been removed by a
  // compile of an edited descendant): one predicate for backups, restores and undo
  function isStuckText(id, t) { return typeof t === 'string' && (t === store.get(keyStuck(id)) || t === restoredStuck.get(id)); }
  function keepReplaced(id, cur, incoming) {
    const c = carts.find(function (x) { return x.id === id; });
    const known = function (s) { return s === incoming || (typeof s === 'string' && (s === store.get(keyStuck(id)) || s === discardedStuck.get(id))) || (c && s === c.orig); };   // recoverable elsewhere
    if (!cur || known(cur)) return false;
    const old = store.get(keyPrev(id));
    // an older backup that is real user text is appended under the new one, so a second restore never overwrites it
    const keepOld = typeof old === 'string' && old.length && old !== cur && !known(old);
    store.set(keyPrev(id), keepOld ? cur + '\n// ---- older backup ----\n' + old : cur);
    return true;
  }
  function outOfDate() {
    const m = 'that Log line is out of date: the kept text has changed since it was written, so nothing was changed';
    addLog(m, 'warn'); setStatus([m]);
  }
  // puts stored text t in the editor for cart id (switching carts like the cart picker does); returns whether the text it
  // replaced was kept. Stuck text is never compiled or saved as the draft until the user edits it or presses Ctrl+S.
  function putInEditor(id, t) {
    clearTimeout(compileTimer);
    persistDraft();                                  // unsaved keystrokes reach storage before anything is replaced
    if (cartId !== id) {
      if (M && !crashed) safe(function () { persistSaves(); });
      el.cart.value = id; prefs.cart = id; savePrefs(); coldLoadCart(id);
    }
    const cur = editor.getValue();                   // the draft (or the original) as the editor shows it, restored-uncompiled text included
    clearTimeout(draftTimer); draftDirty = false;    // a pending save of the old text must not overwrite the incoming text
    const kept = keepReplaced(id, cur, t);
    const isStuck = isStuckText(id, t);
    if (isStuck) { restoredStuck.set(id, t); if (discardedStuck.get(id) === t) discardedStuck.delete(id); ensureStuckKey(id, t); }
    errCount = 0; refreshChip();                     // the incoming text has not compiled: no error count applies yet
    editor.replaceAll(t, { notify: false, kind: 'restore' });   // one undo step; notify: false: nothing compiles until the next edit or Ctrl+S
    restoredPending = isStuck;
    if (!restoredPending) { draftDirty = true; persistDraft(); }   // ordinary text is saved at once, not at the next timer
    editor.focus();
    return kept;
  }
  // an undo or redo landed on text (spec 11.1 item 3): stuck text (the cart's stuck copy, or the stuck text restored earlier in
  // this session, whose stuck copy a compile of an edited version may since have removed) is held exactly like a restore: it
  // never compiles by itself and is not written as the draft; any other text is ordinary and ends the restored state.
  // Returns true when held.
  function holdsStuck(text) { return isStuckText(cartId, text); }
  // held stuck text is made durable at once: a compile of an edited descendant may have removed its stuck key, and from this
  // moment nothing but the key may count as "recoverable elsewhere" (an explicit Discard of that very text is respected)
  const discardedStuck = new Map();     // cart id -> stuck text the user explicitly discarded
  function ensureStuckKey(id, text) {
    if (typeof text !== 'string' || !text.length) return;
    if (store.get(keyStuck(id)) !== null || discardedStuck.get(id) === text) return;
    if (restoredStuck.get(id) === text) { store.set(keyStuck(id), text); addLog('the stuck draft is kept in browser storage again', 'ok'); }
  }
  function holdStuck(text) {
    restoredPending = true; clearTimeout(compileTimer); clearTimeout(draftTimer); draftDirty = false;
    ensureStuckKey(cartId, text);
    editor.setDiagnostics([]); errCount = 0; refreshChip();
    setStatus(['restored text held ' + MID + ' not compiled yet: edit it or press Ctrl+S to compile (it may hang the compiler again)']);
  }
  function settleHistory(text) {
    if (holdsStuck(text)) { holdStuck(text); return true; }
    restoredPending = false;
    return false;
  }
  function offerPrev(id, text) {
    const p = store.get(keyPrev(id));
    if (typeof p !== 'string' || !p.length) return;
    addStuckLog(text, id, function () { restorePrev(id, p); }, keyPrev(id), p, 'Restore my earlier edits');
  }
  function restoreStuck(id, bound) {
    const t = store.get(keyStuck(id));
    if (typeof t !== 'string') { setStatus(['the stuck draft is no longer in browser storage']); return; }
    if (t !== bound) { outOfDate(); return; }
    const kept = putInEditor(id, t);
    if (kept) offerPrev(id, 'your edits from before the restore were kept in browser storage.');
    setStatus(['restored your stuck draft ' + MID + ' not compiled yet: edit it or press Ctrl+S to compile (it may hang the compiler again)']);
  }
  // brings the kept edits back; the text it replaces goes to the same backup key (a swap), never dropped
  function restorePrev(id, bound) {
    const t = store.get(keyPrev(id));
    if (typeof t !== 'string') { setStatus(['those earlier edits are no longer in browser storage']); return; }
    if (t !== bound) { outOfDate(); return; }
    const kept = putInEditor(id, t);                 // t is stored as the draft before the backup key is touched again
    if (!kept) store.del(keyPrev(id));
    const pending = restoredPending;
    addLog(kept ? 'your earlier edits are back in the editor; the text they replaced was kept (Restore my earlier edits swaps them back)'
                : 'your earlier edits are back in the editor', 'ok');
    if (kept) offerPrev(id, 'the text that was replaced is kept in browser storage.');
    setStatus(['restored your earlier edits ' + MID + ' not compiled yet: edit ' + (pending ? 'them (they match the stuck draft)' : 'them') + ' or press Ctrl+S to compile']);
  }
  // Log line with Restore and Discard; both act only on the exact text bound to the line (Discard asks once, in the page)
  function addStuckLog(text, id, act, key, bound, label) {
    key = key || keyStuck(id);
    addLogAction(text, 'warn', label || 'Restore stuck draft', act);
    const li = el.logList.lastElementChild;
    if (!li) return;
    const d = document.createElement('button'); d.type = 'button'; d.className = 'link'; d.textContent = 'Discard';
    let armed = 0, disarm = 0;
    d.addEventListener('click', function () {
      const now = performance.now();
      if (!armed) {
        armed = now || 1; d.textContent = 'Really discard? Click again';
        disarm = setTimeout(function () { armed = 0; d.textContent = 'Discard'; }, 4000);
        return;
      }
      if (now - armed < 500) return;                 // the confirming click must be a separate, deliberate one
      clearTimeout(disarm);
      armed = 0; d.textContent = 'Discard';
      if (store.get(key) !== bound) { outOfDate(); d.remove(); return; }
      store.del(key);
      if (key === keyStuck(id)) discardedStuck.set(id, bound);
      d.remove();
      addLog('discarded the kept draft', 'ok');
    });
    li.appendChild(document.createTextNode(' ')); li.appendChild(d);
  }
  // a kept stuck draft from an earlier boot stays reachable: offered in the Log at every boot for that cart
  function showKeptStuck(id) {
    offerPrev(id, 'edits you made before an earlier restore are kept in browser storage.');
    const t = store.get(keyStuck(id));
    if (typeof t !== 'string' || t === store.get(keyDraft(id))) return;
    addStuckLog('a draft that hung the compiler earlier is kept in browser storage.', id, function () { restoreStuck(id, t); }, keyStuck(id), t);
  }
  function showStuckNotice(id, replaced) {
    const c = carts.find(function (x) { return x.id === id; });
    const name = c ? c.title : id;
    const t = store.get(keyStuck(id));
    if (replaced) addLog('an older stuck draft for ' + name + ' was replaced by this one', 'warn');
    const act = function () { restoreStuck(id, t); };
    addStuckLog('your last ' + name + ' draft seems to have hung the compiler, so it was set aside (kept in browser storage) and the original is running.', id, act, keyStuck(id), t);
    setStatus(['your last ' + name + ' draft seems to have hung the compiler: set aside, original running ' + MID + ' ', { link: 'Restore stuck draft', fn: act }]);
  }

  // ---- abort recovery (spec 4.B.10) -----------------------------------------------------------------------
  function showCrash(msg, withButton) {
    el.crashMsg.textContent = msg;
    el.crashBtn.hidden = !withButton;
    el.crashTitle.textContent = withButton ? 'CONSOLE STOPPED' : 'CONSOLE CRASHED';
    el.crash.hidden = false;
  }
  function onAbort(e) {
    if (crashed) return;
    crashed = true;
    const now = performance.now();
    const why = String((e && e.message) || e);
    addLog('console crashed: ' + why, 'err');
    refreshChip();                                   // not loaded: chip STOPPED, LED off (4.B.4)
    if (now - lastRebootAt < 2000) {
      showCrash('it crashed again right after a reboot: ' + why, true);
      setStatus(['console stopped ' + MID + ' your code is untouched']);
      refreshChip();
      return;
    }
    showCrash('console crashed, rebooting', false);
    setStatus(['console crashed ' + MID + ' rebooting']);
    lastRebootAt = now;
    setTimeout(function () { reboot(false); }, 30);
  }
  // manual: the Reboot button may first try the editor text; an automatic reboot loads lastGoodSrc only (4.B.10).
  async function reboot(manual) {
    lastRebootAt = performance.now();
    el.crashBtn.hidden = true;
    el.crashMsg.textContent = 'console crashed, rebooting';
    let tooBig = false;
    const loadSrc = function (t) {
      const bytes = enc.encode(t);
      const p = M._ec_src_buffer(bytes.length);
      if (!p) { tooBig = true; return -1; }
      M.HEAPU8.set(bytes, p);
      markCompiling(cartId, bytes);
      try { return M._ec_load(bytes.length, 1); } finally { clearCompiling(); }
    };
    const fresh = async function () {
      M = await factory();
      renderer.setPalette(M.HEAPU8.slice(M._ec_palette_rgba(), M._ec_palette_rgba() + 64));
      writeSaves(cartId);
      M._ec_set_seed(((Math.random() * 0x7fffffff) | 0) | 1);
    };
    try {
      await fresh();
      let src = lastGoodSrc;
      if (src === null) { const c = carts.find(function (x) { return x.id === cartId; }); src = c ? c.orig : ''; }
      let rc = -1, how = 'last good build', badDiag = null;
      const cur = editor.getValue();
      if (manual && cur !== src) {
        let r2 = -1, threw = false;
        try {
          r2 = loadSrc(cur);
          if (r2 === -1) badDiag = tooBig ? parseDiag('load\t0\t0\tsource too large\n') : parseDiag(M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()));
        } catch (e) { threw = true; }
        if (threw) await fresh();                       // the aborted instance is unusable
        if (r2 === 0 || r2 === 1) { lastGoodSrc = cur; rc = r2; how = 'your code'; }
        else if (r2 === -2) { rc = r2; how = 'your code'; }
      }
      if (rc === -1) rc = loadSrc(src);
      crashed = false;
      el.crash.hidden = true;
      hideTrap();
      loaded = rc !== -1;
      idle = M._ec_stat(4) === 2;
      afterCall();
      if (rc === -2 && M._ec_stat(12) !== 0) showTrap();
      setStatus(['rebooted after a crash ' + MID + ' ' + how + ' restarted']);
      if (manual) {
        // the editor text is known now: either it compiled, or its errors are shown here
        const n = badDiag ? badDiag.filter(function (d) { return ERROR_KINDS.has(d.kind); }).length : 0;
        errCount = n;
        lastErrKey = '';
        if (badDiag) {
          logDiagnostics(badDiag);
          editor.setDiagnostics(badDiag);
          setStatus([n + (n === 1 ? ' error' : ' errors') + ' ' + MID + ' rebooted after a crash, restarted the last good build #' + M._ec_stat(10)]);
        } else editor.setDiagnostics([]);
      }
      refreshChip();
    } catch (e) {
      crashed = true;
      showCrash('could not reboot: ' + String((e && e.message) || e), true);
      refreshChip();
    }
  }
  el.crashBtn.addEventListener('click', function () { reboot(true); });

  // ---- input (spec 4.B.6) ---------------------------------------------------------------------------------
  const KEYMAP = {
    ArrowLeft: 0, KeyA: 0, ArrowRight: 1, KeyD: 1, ArrowUp: 2, KeyW: 2, ArrowDown: 3, KeyS: 3,
    KeyZ: 4, KeyJ: 4, Space: 4, KeyX: 5, KeyK: 5, Enter: 6, ShiftLeft: 7, ShiftRight: 7
  };
  const keysDown = new Set();
  let keyBits = 0, latched = 0;
  const ptrs = new Map();          // pointerId -> { el, bits }
  const padBtns = document.querySelectorAll('[data-bit]');
  function ptrBits() { let b = 0; ptrs.forEach(function (v) { b |= v.bits; }); return b; }
  function held() { return keyBits | ptrBits(); }
  function updateDown() {
    const h = held();
    padBtns.forEach(function (b) { b.classList.toggle('down', ((h >> (+b.dataset.bit)) & 1) === 1); });
    ['l', 'r', 'u', 'd'].forEach(function (d, i) { el.dpad.classList.toggle('dn-' + d, ((h >> i) & 1) === 1); });
    el.dpad.classList.toggle('down', (h & 15) !== 0);
  }
  function recomputeKeys() {
    let b = 0;
    keysDown.forEach(function (c) { b |= (1 << KEYMAP[c]); });
    keyBits = b;
  }
  function keyActive() {
    const a = document.activeElement;
    return !a || a === document.body || a === document.documentElement || (el.shell.contains(a) && !a.closest('.ov'));
  }
  document.addEventListener('keydown', function (e) {
    if (e.ctrlKey || e.metaKey || e.altKey) return;
    if (!(e.code in KEYMAP) || !keyActive()) return;
    if (e.target && e.target.id === 'kmMore') return;   // the card's "More keys" button: Enter and Space activate it, they do not play
    e.preventDefault();
    if (!keysDown.has(e.code)) {
      keysDown.add(e.code);
      latched |= (1 << KEYMAP[e.code]);
      recomputeKeys(); updateDown();
    }
  });
  document.addEventListener('keyup', function (e) {
    if (!(e.code in KEYMAP)) return;
    if (keysDown.delete(e.code)) { recomputeKeys(); updateDown(); }
  });
  window.addEventListener('blur', function () { keysDown.clear(); recomputeKeys(); ptrs.clear(); updateDown(); });

  function padBits(target, ev) {
    if (target === el.dpad) {
      const r = target.getBoundingClientRect();
      const hw = r.width / 2, hh = r.height / 2;
      const dx = (ev.clientX - (r.left + hw)) / hw, dy = (ev.clientY - (r.top + hh)) / hh;
      let b = 0;
      if (dx < -0.25) b |= 1;
      if (dx > 0.25) b |= 2;
      if (dy < -0.25) b |= 4;
      if (dy > 0.25) b |= 8;
      return b;
    }
    return 1 << (+target.dataset.bit);
  }
  function wirePointer(target) {
    target.addEventListener('pointerdown', function (ev) {
      ev.preventDefault();
      try { target.setPointerCapture(ev.pointerId); } catch (e) { /* ignore */ }
      const bits = padBits(target, ev);
      ptrs.set(ev.pointerId, { el: target, bits: bits });
      latched |= bits;
      updateDown();
      try { el.shell.focus({ preventScroll: true }); } catch (e) { /* ignore */ }
    });
    target.addEventListener('pointermove', function (ev) {
      const p = ptrs.get(ev.pointerId);
      if (!p || target !== el.dpad) return;
      const bits = padBits(target, ev);
      if (bits !== p.bits) { latched |= (bits & ~p.bits); p.bits = bits; updateDown(); }
    });
    const up = function (ev) { if (ptrs.delete(ev.pointerId)) updateDown(); };
    target.addEventListener('pointerup', up);
    target.addEventListener('pointercancel', up);
    target.addEventListener('lostpointercapture', up);
    target.addEventListener('contextmenu', function (ev) { ev.preventDefault(); });
    // Phones start text selection, the callout and double-tap zoom from the touch itself, which a cancelled
    // pointerdown does not stop: cancel the touch too (non-passive), so holding a button never selects page text.
    // Pointer events still arrive, and touchend still counts as the gesture that unlocks audio.
    target.addEventListener('touchstart', function (ev) { if (ev.cancelable) ev.preventDefault(); }, { passive: false });
  }
  wirePointer(el.dpad);
  padBtns.forEach(wirePointer);
  // click-only activation (assistive technology, button.click()): a pointer click already pressed through pointerdown
  padBtns.forEach(function (b) {
    b.addEventListener('click', function (ev) {
      if (ev.detail !== 0) return;
      latched |= 1 << (+b.dataset.bit);
      b.classList.add('down');
      setTimeout(function () { b.classList.remove('down'); }, 120);
    });
  });
  el.well.addEventListener('click', function (ev) {
    if (ev.target.closest && ev.target.closest('#trapLine')) return;   // that link hands focus to the editor
    try { el.shell.focus({ preventScroll: true }); } catch (e) { /* ignore */ }
  });

  // ---- keymap info button (spec 4.B.9) ----------------------------------------------------------------------
  // The button lives inside the shell, so focus on it keeps game keys live (keyActive) and the document keydown
  // handler above keeps preventing the default of game keys: Space and Enter never click the button, they play.
  // That is why keyboard users get the card on focus. Modes: 'hover' and 'focus' close when that cause ends;
  // 'pinned' (a click or tap) stays until a second click, Esc or a click outside.
  let kmMode = '', kmTimer = 0;
  function kmSet(mode) {
    kmMode = mode;
    const open = mode !== '';
    el.keymap.hidden = !open;
    el.info.setAttribute('aria-expanded', open ? 'true' : 'false');
  }
  function kmOpen(mode) { clearTimeout(kmTimer); if (kmMode === '') kmSet(mode); }
  function kmClose() { clearTimeout(kmTimer); kmSet(''); }
  function kmLeave() {
    if (kmMode !== 'hover') return;
    clearTimeout(kmTimer);
    kmTimer = setTimeout(function () { if (kmMode === 'hover') kmSet(''); }, 220);
  }
  el.info.addEventListener('mouseenter', function () { kmOpen('hover'); });
  el.info.addEventListener('mouseleave', kmLeave);
  el.keymap.addEventListener('mouseenter', function () { clearTimeout(kmTimer); });
  el.keymap.addEventListener('mouseleave', kmLeave);
  el.info.addEventListener('focus', function () { kmOpen('focus'); });
  el.info.addEventListener('blur', function (ev) { if (kmMode === 'focus' && !(ev.relatedTarget && el.keymap.contains(ev.relatedTarget))) kmClose(); });
  el.keymap.addEventListener('focusout', function (ev) {   // keyboard users can tab from the ? button into the card; leaving it closes a focus-opened card
    if (kmMode === 'focus' && ev.relatedTarget !== el.info && !(ev.relatedTarget && el.keymap.contains(ev.relatedTarget))) kmClose();
  });
  $('kmMore').addEventListener('click', function () { kmClose(); openDocs('#docsKeys'); const h = $('docsKeysH'); if (h) { h.tabIndex = -1; h.focus({ preventScroll: true }); } });   // keyboard users land in the Keys section, not on BODY   // 2.13.5: the Docs panel at its Keys section
  el.info.addEventListener('click', function () {
    // a tap or click first opens through the hover or focus it just caused: that click pins it, the next one closes it
    if (kmMode === 'pinned') kmClose(); else { clearTimeout(kmTimer); kmSet('pinned'); }
  });
  document.addEventListener('pointerdown', function (ev) {
    if (kmMode === '' || el.info.contains(ev.target) || el.keymap.contains(ev.target)) return;
    kmClose();
  }, true);
  document.addEventListener('keydown', function (e) { if (e.key === 'Escape' && kmMode !== '') kmClose(); });

  // ---- main loop (spec 4.B.7, pinned) --------------------------------------------------------------------
  let acc = 0, last = performance.now();
  let tickMsSum = 0, tickN = 0, perfAt = 0;
  function canTick() { return M && loaded && !paused && !trapped && !idle && !crashed && !document.hidden; }
  function onTrap() { showTrap(); }
  function frame(now) {
    if (!M) { requestAnimationFrame(frame); return; }
    acc += Math.min(now - last, 250); last = now;
    const t0 = performance.now();
    let steps = 0;
    while (acc >= TICK_MS && steps < 4) {
      if (canTick()) {
        const b = held() | latched;
        const tt = performance.now();
        const rc = safe(function () { return M._ec_tick(b); });
        latched = 0;
        if (rc !== ABORT) {
          tickMsSum += performance.now() - tt; tickN++;
          afterCall();
          if (rc === 1) onTrap();
          else if (rc === 2) { idle = true; refreshChip(); }
        }
      }
      acc -= TICK_MS; steps++;
      if (performance.now() - t0 > 8) { acc = 0; break; }
    }
    if (steps === 4) acc = 0;
    if (steps && !crashed) {
      const r = safe(function () { renderer.draw(framebuffer()); });
      if (r !== ABORT && now - perfAt > 250) updatePerf(now);
    }
    requestAnimationFrame(frame);
  }
  function updatePerf(now) {
    perfAt = now;
    if (!loaded || idle) { el.perf.textContent = ''; return; }
    const u = stat(1);
    const us = u >= 1000 ? Math.round(u / 1000) + 'k' : String(u);
    const ms = tickN ? tickMsSum / tickN : 0;
    el.perf.textContent = us + ' u ' + MID + ' ' + ms.toFixed(2) + ' ms';
    tickMsSum = 0; tickN = 0;
  }
  document.addEventListener('visibilitychange', function () {
    if (document.hidden) { persistDraft(); if (audio) audio.suspend(); }
    else { last = performance.now(); acc = 0; if (audio) audio.resume(); }
  });

  window.addEventListener('pagehide', persistDraft);

  // ---- module loading (spec 4.B.2) ---------------------------------------------------------------------------
  function loadScript(src) {
    return new Promise(function (resolve, reject) {
      const s = document.createElement('script');
      s.src = src;
      s.onload = function () { resolve(); };
      s.onerror = function () { reject(new Error('could not load ' + src)); };
      document.head.appendChild(s);
    });
  }
  async function tryModule(file, name) {
    await loadScript(file);
    const f = window[name];
    if (typeof f !== 'function') throw new Error(name + ' is not defined by ' + file);
    const m = await f();
    factory = f; factoryName = name;
    return m;
  }
  async function loadModule() {
    if (HASH === '#mock') return tryModule('dev/mock_console.js', 'createEmberConsole');
    if (HASH !== '#js') {
      try { return await tryModule('ember_console.js', 'createEmberConsole'); }
      catch (e) { addLog('primary module failed: ' + String((e && e.message) || e), 'warn'); }
    }
    usingJS = true;
    return tryModule('ember_console_js.js', 'createEmberConsoleJS');
  }

  // ---- toolbar -------------------------------------------------------------------------------------------------
  function savePrefs() {
    store.set(K_PREFS, JSON.stringify({ cart: prefs.cart, keep: el.keep.checked, fx: prefs.fx, muted: prefs.muted, vol: prefs.vol }));
  }
  function loadPrefs() {
    try {
      const o = JSON.parse(store.get(K_PREFS) || 'null');
      if (o && typeof o === 'object') {
        if (typeof o.cart === 'string') prefs.cart = o.cart;
        if (typeof o.keep === 'boolean') prefs.keep = o.keep;
        if (typeof o.fx === 'boolean') prefs.fx = o.fx;
        if (typeof o.muted === 'boolean') prefs.muted = o.muted;
        if (typeof o.vol === 'number' && o.vol >= 0 && o.vol <= 1) prefs.vol = o.vol;
      }
    } catch (e) { /* defaults */ }
  }
  let holdSeen = false, lastCompiledSrc = null;   // snippet hold bookkeeping (see onHold / onChange)
  let draftDirty = false;              // an edit not yet written: only such a tab may write or delete the draft
  let cartReady = false;               // a cart has been cold-loaded: only then does the editor text belong to cartId
  function persistDraft() {
    clearTimeout(draftTimer);
    if (!draftDirty || !cartReady || !editor || !editor.getValue) return;
    draftDirty = false;
    const c = carts.find(function (x) { return x.id === cartId; });
    const v = editor.getValue();
    if (c && v === c.orig) store.del(keyDraft(cartId)); else store.set(keyDraft(cartId), v);
  }
  function applyFxButton() {
    el.fxBtn.setAttribute('aria-pressed', prefs.fx ? 'true' : 'false');
    renderer.setFx(prefs.fx);
  }
  function applySoundButton() {
    el.sound.setAttribute('aria-pressed', prefs.muted ? 'true' : 'false');
    el.sound.textContent = prefs.muted ? 'Muted' : 'Sound';
    audio.setMuted(prefs.muted);
  }
  function powerCycle() {
    if (window.matchMedia && window.matchMedia('(prefers-reduced-motion: reduce)').matches) return;
    el.stack.classList.remove('cycle');
    void el.stack.offsetWidth;
    el.stack.classList.add('cycle');
  }

  // a pointer click hands focus back to the shell so Space (the A key) reaches the game; keyboard activation keeps focus
  function handBack(ev) { if (ev && ev.detail > 0) { try { el.shell.focus({ preventScroll: true }); } catch (e) { /* ignore */ } } }
  el.run.addEventListener('click', function (ev) { paused = !paused; refreshChip(); handBack(ev); });
  el.reset.addEventListener('click', function (ev) { compile('reset'); handBack(ev); });
  el.keep.addEventListener('change', savePrefs);
  el.fxBtn.addEventListener('click', function () { prefs.fx = !prefs.fx; applyFxButton(); savePrefs(); });
  el.sound.addEventListener('click', function () {
    gesture();
    prefs.muted = !prefs.muted; applySoundButton(); savePrefs();
  });
  el.vol.addEventListener('input', function () { prefs.vol = (+el.vol.value) / 100; audio.setVolume(prefs.vol); });
  el.vol.addEventListener('change', savePrefs);
  el.cart.addEventListener('change', function () {
    clearTimeout(compileTimer);
    persistDraft();
    if (M && !crashed) safe(function () { persistSaves(); });
    prefs.cart = el.cart.value;
    savePrefs();
    powerCycle();
    coldLoadCart(el.cart.value);
    showKeptStuck(el.cart.value);
  });
  el.copy.addEventListener('click', function () {
    const text = editor.getValue();
    const done = function () { el.copy.textContent = 'Copied'; setTimeout(function () { el.copy.textContent = 'Copy code'; }, 1200); };
    const fallback = function () {
      try { editor.selectAll(); if (document.execCommand('copy')) done(); } catch (e) { /* ignore */ }
    };
    try {
      if (navigator.clipboard && navigator.clipboard.writeText) navigator.clipboard.writeText(text).then(done, fallback);
      else fallback();
    } catch (e) { fallback(); }
  });
  el.revert.addEventListener('click', function () {
    const c = carts.find(function (x) { return x.id === cartId; });
    el.popText.textContent = 'Replace your edits to ' + (c ? c.title : cartId) + ' with the original? Undo (Ctrl+Z) brings them back while this page stays open.';
    el.pop.hidden = false;
    el.popNo.focus();
  });
  [[el.undo, 'undo'], [el.redo, 'redo']].forEach(function (p) {
    p[0].addEventListener('pointerdown', function (ev) { ev.preventDefault(); });   // the textarea keeps focus (a phone keyboard stays up)
    p[0].addEventListener('click', function () { if (editor) editor[p[1]](); });
  });
  el.popNo.addEventListener('click', function () { el.pop.hidden = true; el.revert.focus(); });
  el.popYes.addEventListener('click', function () {
    el.pop.hidden = true;
    clearTimeout(compileTimer);
    const c = carts.find(function (x) { return x.id === cartId; });
    if (!c) return;
    store.del(keyDraft(cartId));
    draftDirty = false;
    restoredPending = false;                         // the original does not descend from a restored stuck text: its stuck copy stays
    editor.replaceAll(c.orig, { notify: false, kind: 'revert' });   // one undo step
    compile('reset');
    el.revert.focus();
  });
  document.addEventListener('keydown', function (e) {
    if (e.key === 'Escape' && !el.pop.hidden) { el.pop.hidden = true; el.revert.focus(); }
  });
  el.trapResume.addEventListener('click', function () {
    const rc = safe(function () { return M._ec_resume(); });
    if (rc === ABORT) return;
    hideTrap();
    idle = stat(4) === 2;
    setStatus(['resumed ' + MID + ' build #' + stat(10)]);
    refreshChip();
    try { el.shell.focus({ preventScroll: true }); } catch (e) { /* ignore */ }
  });
  el.trapReset.addEventListener('click', function () { compile('reset'); });
  el.logClear.addEventListener('click', function () {
    el.logList.textContent = ''; el.logCount.textContent = '';
  });
  el.codeChip.addEventListener('click', function () {
    const reduce = window.matchMedia && window.matchMedia('(prefers-reduced-motion: reduce)').matches;
    el.editorWrap.scrollIntoView({ behavior: reduce ? 'auto' : 'smooth', block: 'start' });
  });

  // ---- audio unlock (spec 4.B.12) ---------------------------------------------------------------------------------
  const GESTURE_EVENTS = ['pointerdown', 'pointerup', 'touchend', 'click', 'keydown'];
  let gestured = false;
  function updateSoundNote() {
    el.soundNote.hidden = !(gestured && !audio.running() && !prefs.muted);
  }
  function gesture() {
    gestured = true;
    audio.unlock();
    onAudioState();
  }
  function onAudioState() {
    if (audio.running()) {
      GESTURE_EVENTS.forEach(function (n) { window.removeEventListener(n, gesture, { capture: true }); });
    }
    updateSoundNote();
  }

  // ---- cheat sheet (Console API panel) ------------------------------------------------------------------------------
  const PALETTE_NAMES = ['VOID', 'NIGHT', 'DUSK', 'SLATE', 'STEEL', 'FOG', 'MIST', 'FROST', 'CINDER', 'EMBER', 'FLAME',
    'BLAZE', 'AMBER', 'GLOW', 'SPARK', 'TIDE'];
  function row(table, cells, head, id) {
    const tr = document.createElement('tr');
    if (id) tr.id = id;
    cells.forEach(function (c, i) {
      const td = document.createElement(head ? 'th' : 'td');
      if (i === 0 && !head) { const code = document.createElement('code'); code.textContent = c; td.appendChild(code); }
      else td.textContent = c;
      tr.appendChild(td);
    });
    table.appendChild(tr);
  }
  // F5: go to definition opens the Docs panel (spec 4.E.10). A native scrolls to its row (#nat-<name>) and does not wait for the
  // lazy guide files; a name that starts with '#' (for example '#docsKeys') scrolls to that section; any other word is looked up
  // in EP.DOCS.topics once the lazy files have loaded and opens that guide page. Nothing here touches location.
  let docHit = null, docHitTimer = 0, guideLoad = null, guideView = null, wantTopic = null;
  function isNative(name) {
    return EP.Editor.NATIVES.concat(EP.Editor.MATH || []).some(function (n) { return n[0] === name; });
  }
  function topicTarget(name) {                       // { path, id } for a keyword the guide covers, else null
    if (!(EP.DOCS && EP.DOCS.topics) || !Object.prototype.hasOwnProperty.call(EP.DOCS.topics, name)) return null;
    const t = String(EP.DOCS.topics[name]), k = t.indexOf('#');
    return k < 0 ? { path: t, id: null } : { path: t.slice(0, k), id: t.slice(k + 1) };
  }
  function openDocs(name) {
    const p = $('apiPanel');
    if (!p) return;
    if (docHit) docHit.classList.remove('doc-hit');
    if (!name || name.charAt(0) === '#' || isNative(name)) {
      p.open = true;                                 // a closed panel fires `toggle`, which loads the guide; an open one is loaded here
      const firstLoad = !guideLoad, loading = ensureGuide();
      const r = name ? document.getElementById(name.charAt(0) === '#' ? name.slice(1) : 'nat-' + name) : null;
      if (r && name.charAt(0) !== '#') { r.classList.add('doc-hit'); docHit = r; clearTimeout(docHitTimer); docHitTimer = setTimeout(function () { r.classList.remove('doc-hit'); }, 2200); }
      const go = function () { (r || p).scrollIntoView({ block: r && name.charAt(0) !== '#' ? 'center' : 'start' }); };   // a whole section (taller than the view) starts at the top
      go();
      if (firstLoad) loading.then(go);               // the page grows when the guide renders: settle on the target again
      return;
    }
    const built = !!guideView;                       // false: the build below picks the topic up, so the home page is never rendered first
    if (!built) wantTopic = name;
    p.open = true;
    ensureGuide().then(function () {
      wantTopic = null;
      if (!guideView) { p.scrollIntoView({ block: 'start' }); return; }          // a lazy file failed: the panel shows its error
      const t = topicTarget(name);
      if (t && built) guideView.open(t.path, t.id, true);   // focus stays in the editor, as on a first open and for a native
      const content = $('docsGuide').querySelector('.doc-content');
      if (t ? (!content || getComputedStyle(content).overflowY === 'auto') : !built) $('docsGuide').scrollIntoView({ block: 'start' });   // the two-column layout scrolls its own pane
    });
  }
  // F8: the Guide section (ide_md.js and ide_docs_data.js load lazily, once; nothing here changes location.hash)
  function copyDoc(text, codeEl) {                   // runs inside the Copy button's click handler (clipboard rule, RC 4.B.1)
    const box = codeEl.closest('.doc-code'), b = box ? box.querySelector('.doc-copy') : null;
    const done = function () { if (b) { b.textContent = 'Copied'; setTimeout(function () { b.textContent = 'Copy'; }, 1200); } };
    const fallback = function () {
      try { const sel = window.getSelection(), r = document.createRange(); r.selectNodeContents(codeEl); sel.removeAllRanges(); sel.addRange(r); if (document.execCommand('copy')) done(); } catch (e) { /* the text stays selected */ }
    };
    try {
      if (navigator.clipboard && navigator.clipboard.writeText) navigator.clipboard.writeText(text).then(done, fallback);
      else fallback();
    } catch (e) { fallback(); }
  }
  function ensureGuide() {
    if (guideLoad) return guideLoad;
    const host = $('docsGuide'), status = $('docsStatus');
    if (!host) return Promise.resolve();
    guideLoad = (async function () {
      let file = 'ide_md.js';
      try {
        if (!(EP.Md && EP.Md.viewer)) await loadScript('ide_md.js');
        file = 'ide_docs_data.js';
        if (!(EP.DOCS && EP.DOCS.pages)) await loadScript('ide_docs_data.js');
        file = '';
        const t0 = performance.now();
        const body = document.createElement('div'); body.className = 'doc-guide';
        const initial = wantTopic !== null ? topicTarget(wantTopic) : null;
        wantTopic = null;
        host.appendChild(body);                      // attached first, so the first page can scroll to its topic heading
        try {
          guideView = EP.Md.viewer(body, document, EP.DOCS, { highlight: EP.Lex.lexBlock, copy: copyDoc, initial: initial || undefined,
            log: function (m) { addLog(m, 'warn'); } });
        } catch (e) { body.remove(); throw e; }
        if (status) status.remove();
        host.dataset.renderMs = (performance.now() - t0).toFixed(1);
      } catch (e) {
        guideLoad = null; guideView = null; wantTopic = null;                // a later open tries again
        if (status) status.textContent = file ? 'Guide not available: ' + file + ' did not load.' : 'This page could not be shown.';
      }
    })();
    return guideLoad;
  }
  $('apiPanel').addEventListener('toggle', function () { if ($('apiPanel').open) ensureGuide(); });
  // after a jump: jumped to <name> (line <n>) - Back to line <m>   (ASCII, like every page file); Back is a status link
  function onNavigate(fromLine, toLine, label) {
    setStatus(['jumped to ' + (label ? label + ' (line ' + toLine + ')' : 'line ' + toLine) + ' - ',
      { link: 'Back to line ' + fromLine, fn: function () { editor.jumpTo(fromLine, 0); } }]);
  }
  function buildCheatSheet() {
    const how = [
      '@entry runs once on a cold start (return 1; 0 or less declines to start). @on_tick runs 60 times a second: draw the whole frame, starting with cls().',
      '@on_reload runs after every hot swap: define your sprites in a function called from both @entry and @on_reload, so edited pixel art shows at once.',
      'Sprites: sprite(r"""...""", id) takes rows of 0-9 a-f (palette) and . (clear), up to 32 x 32; draw them with spr(id, x, y, flags).',
      'A hot swap keeps non-const globals. Function bodies, consts and sprite art change at once; a changed global initializer needs Reset; changing a global\'s type or struct layout resets just that global.',
      'Keep state you want kept in plain values and fixed arrays (T[N]), never slices. LAST EMBER keeps its best score in save slot 0.',
      'Budget: 1,000,000 steps per tick (drawing is charged too), 10,000,000 for @entry and @on_reload, call depth 256. Going over traps once; edit the code, Resume or Reset.'
    ];
    const ol = $('apiHow');
    how.forEach(function (t) { const li = document.createElement('li'); li.textContent = t; ol.appendChild(li); });
    const bt = $('apiButtons');
    ['LEFT', 'RIGHT', 'UP', 'DOWN', 'A', 'B', 'START', 'SELECT'].forEach(function (n, i) {
      const keys = ['ArrowLeft / A', 'ArrowRight / D', 'ArrowUp / W', 'ArrowDown / S', 'Z / J / Space', 'X / K', 'Enter', 'Shift'][i];
      row(bt, ['btn(' + i + ')', n + '  (key: ' + keys + ')']);
    });
    const sw = $('apiSwatches');
    PALETTE_NAMES.forEach(function (n, i) {
      const b = document.createElement('button'); b.type = 'button';
      b.className = 'sw-btn pal-' + i;
      b.setAttribute('aria-label', 'Palette ' + i + ' ' + n + ': insert ' + i.toString(16));
      const idx = document.createElement('b'); idx.textContent = i.toString(16);
      const nm = document.createElement('small'); nm.textContent = n;
      b.appendChild(idx); b.appendChild(nm);
      b.addEventListener('click', function () { editor.insertAtCaret(i.toString(16)); });
      sw.appendChild(b);
    });
    const nt = $('apiNatives');
    EP.Editor.NATIVES.concat(EP.Editor.MATH || []).forEach(function (n) { row(nt, [n[1], n[2]], false, 'nat-' + n[0]); });
  }

  // ---- layout helpers ------------------------------------------------------------------------------------------------
  function relayout() {
    const cs = getComputedStyle(el.well);
    const w = el.well.clientWidth - parseFloat(cs.paddingLeft) - parseFloat(cs.paddingRight);
    const h = el.well.clientHeight - parseFloat(cs.paddingTop) - parseFloat(cs.paddingBottom);
    if (renderer && w > 0 && h > 0) renderer.resize(w, h);
    document.documentElement.style.setProperty('--console-h', el.consoleCol.offsetHeight + 'px');
  }

  // ---- boot -----------------------------------------------------------------------------------------------------------
  async function boot() {
    const fonts = $('fonts');                       // non-blocking until every script has run (a stalled fonts host)
    if (fonts) fonts.media = 'all';
    renderer = EP.Render.create(el.screen, el.fx);
    audio = EP.Audio.create({ onState: onAudioState });
    editor = EP.Editor.create(el.editor, {
      onChange: function (text, kind, extra) {
        clearTimeout(compileTimer);
        const released = holdSeen; holdSeen = false;
        if (released && text === lastCompiledSrc && !restoredPending) { draftDirty = true; return; }   // a forced compile already ran on this exact text
        if (extra && extra.stepKind === 'restore') {
          // an undo/redo across a Restore swaps whole texts: the replaced text is kept exactly like putInEditor keeps it
          if (keepReplaced(cartId, extra.replaced, text)) offerPrev(cartId, 'the text that was replaced is kept in browser storage.');
        }
        if ((kind === 'undo' || kind === 'redo') && settleHistory(text)) return;   // stuck text is held like a restore
        if (kind === 'cmd' && holdsStuck(text)) { holdStuck(text); return; }           // so is a paste or an unknown native change onto it
        compileTimer = setTimeout(function () { compile('edit'); }, 450);
        draftDirty = true;
        clearTimeout(draftTimer);
        draftTimer = setTimeout(persistDraft, 1000);
      },
      onHold: function () { clearTimeout(compileTimer); holdSeen = true; },
      onHeldEdit: function () {                  // edits made while a snippet is held are still draft text: save them (and Ctrl+S saves them first)
        draftDirty = true; clearTimeout(draftTimer); draftTimer = setTimeout(persistDraft, 1000);
      },   // snippet mode: a compile scheduled before the hold must not run on a half-filled snippet
      onNavigate: onNavigate,
      onHistory: function (canUndo, canRedo) { el.undo.disabled = !canUndo; el.redo.disabled = !canRedo; },
      onCompileNow: function () { compile('edit'); },
      onReset: function () { compile('reset'); },
      onEscape: function () { try { el.shell.focus({ preventScroll: true }); } catch (e) { /* ignore */ } }
    });
    EP.IDE.attach(editor, { onNavigate: onNavigate, openDocs: openDocs, log: function (m) { addLog(m, 'warn'); } });   // 2.13.3: a part that throws is skipped and logged
    editor.setReadOnly(true);                       // until a cart is loaded the text belongs to no cart
    GESTURE_EVENTS.forEach(function (n) { window.addEventListener(n, gesture, { capture: true, passive: true }); });
    loadPrefs();
    el.keep.checked = prefs.keep;
    el.vol.value = String(Math.round(prefs.vol * 100));
    audio.setVolume(prefs.vol);
    applyFxButton(); applySoundButton();
    buildCheatSheet();
    refreshChip();
    if (window.ResizeObserver) new ResizeObserver(relayout).observe(el.well);
    window.addEventListener('resize', relayout);
    relayout();
    try {
      const mq = window.matchMedia('(resolution: ' + (window.devicePixelRatio || 1) + 'dppx)');
      if (mq.addEventListener) mq.addEventListener('change', relayout);
    } catch (e) { /* ignore */ }
    if ('IntersectionObserver' in window) {
      new IntersectionObserver(function (es) { el.codeChip.classList.toggle('hide', es[0].intersectionRatio >= 0.25); }, { threshold: [0, 0.25, 0.5, 1] }).observe(el.editorWrap);
    }
    requestAnimationFrame(frame);

    try {
      M = await loadModule();
    } catch (e) {
      el.loading.hidden = true;
      el.noMsg.textContent = String((e && e.message) || e);
      el.nosupport.hidden = false;
      const kept = store.get(keyDraft(prefs.cart));
      editor.setValue((typeof kept === 'string' && kept.length) ? kept :
        '// The console could not start in this browser, so there is no cart to run.\n' +
        '// You can still read code here.\n');
      setStatus(['no console ' + MID + ' ' + String((e && e.message) || e)]);
      refreshChip();
      return;
    }
    if (usingJS) addLog('running the pure-JS console (slower)', 'warn');
    const rv = safe(function () {
      renderer.setPalette(M.HEAPU8.slice(M._ec_palette_rgba(), M._ec_palette_rgba() + 64));
      carts = [];
      const n = M._ec_cart_count();
      for (let i = 0; i < n; i++) {
        const id = M.UTF8ToString(M._ec_cart_name_ptr(i), M._ec_cart_name_len(i));
        carts.push({ id: id, title: id.toUpperCase().replace(/_/g, ' '), orig: M.UTF8ToString(M._ec_cart_src_ptr(i), M._ec_cart_src_len(i)) });
      }
    });
    if (rv === ABORT) return;
    const stuck = takeStuckDraft(function (id) { return carts.some(function (c) { return c.id === id; }); });
    if (stuck) { prefs.cart = stuck.cart; savePrefs(); }
    el.cart.textContent = '';
    carts.forEach(function (c) {
      const o = document.createElement('option'); o.value = c.id; o.textContent = c.title; el.cart.appendChild(o);
    });
    if (!carts.some(function (c) { return c.id === prefs.cart; })) prefs.cart = carts.length ? carts[0].id : 'last_ember';
    el.cart.value = prefs.cart;
    coldLoadCart(prefs.cart);
    if (stuck) {
      showStuckNotice(stuck.cart, stuck.replaced);
      const pv = store.get(keyPrev(stuck.cart));
      if (typeof pv === 'string' && pv.length) offerPrev(stuck.cart, 'edits you made before an earlier restore are kept in browser storage.');
    } else showKeptStuck(prefs.cart);
    el.loading.hidden = true;
    last = performance.now(); acc = 0;
    try { el.shell.focus({ preventScroll: true }); } catch (e) { /* ignore */ }
  }

  EP.App = {
    get M() { return M; },
    get state() { return { loaded: loaded, paused: paused, trapped: trapped, idle: idle, crashed: crashed, errCount: errCount, cartId: cartId, usingJS: usingJS, isGL: renderer && renderer.isGL }; },
    compile: compile, store: store, parseDiag: parseDiag, resetMoreText: resetMoreText, markerMatches: markerMatches, fnv1a: fnv1a, editor: function () { return editor; }, renderer: function () { return renderer; }
  };

  void hasFnNames; void logN;
  boot();
})();
