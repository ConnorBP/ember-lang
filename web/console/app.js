/* EP.App: module loader with fallback, 60 Hz loop, input, persistence, hot-reload UX, LED and status,
 * trap overlay, cart menu and abort recovery (spec 4.B.2, 4.B.6 .. 4.B.10).
 * Everything that comes from the module (diagnostics, trap messages, trace lines) is inserted with textContent. */
(function () {
  'use strict';
  const EP = (window.EP = window.EP || {});
  const HASH = location.hash;                    // debug switches are read once, at boot
  const QS = new URLSearchParams(location.search);   // the query switches too: ?even=1 (even tick timing), ?mfirst=1 (music gives up voices first)
  const EVEN = QS.get('even') === '1', MFIRST = QS.get('mfirst') === '1';
  const EMBED = EP.Embed ? EP.Embed.parse(location.search) : null;   // ?embed=1: framed in another site (embed.js); nothing is read or kept in browser storage
  // `node ember-kit.mjs live` (agent/live_page.js, which only that server hands out): the page plays the game of a project folder that a coding agent
  // is writing, swaps to each version that compiles, and records what the player pressed so that a fault can be repeated. Its own address only:
  // no Market, no sign-in, no shared games, no cart list, no launcher.
  const LIVE = EP.Live && EP.Live.on && !EMBED ? EP.Live : null;
  const CONSOLE_PARAM = (function () {
    const raw = (QS.get('console') || (EMBED && EMBED.console) || '').trim().toLowerCase();
    return raw === 'plus' || raw === 'pocket' ? raw : '';
  })();
  const MID = '\u00b7';
  const $ = function (id) { return document.getElementById(id); };
  const TICK_MS = 1000 / 60;

  // ---- storage (always through try/catch, with an in-memory fallback) --------------------------------
  const mem = new Map();
  const PREVIEW_ID = '#link';            // the id of an open shared cart: its keys never reach localStorage
  const previewMem = new Map();
  // The live page of the agent kit (agent/live_page.js) plays one game of the person's own project at an address of this computer: the small saves of that game are kept in the browser like
  // those of any cart (they survive a reload and a restart of the kit at the same address); a shared link's are never kept
  const isPreviewKey = function (k) { const at = k.indexOf(':' + PREVIEW_ID); return at > 0 && /^:#link(:.*|\.[0-9]+)?$/.test(k.slice(at)) && !(LIVE && /(?:^|:)saves(?:-stamp)?:#link$/.test(k)); };
  const memOnly = new Set();             // keys whose last localStorage write failed: memory is the newest copy
  // A write to localStorage that does not fit: the saves of the last moment (blob_leave.js), a second copy that is only there for a browser that drops a write, give their room to it
  function setWithRoom(l, k, v) {
    try { l.setItem(k, v); } catch (e) {
      if (!window.EmberBlobLeave || !window.EmberBlobLeave.dropAll(l, NS + 'blob:')) throw e;
      l.setItem(k, v);
    }
  }
  const store = {
    ls: function () {
      if (HASH === '#nostore' || EMBED) return null;
      try { return window.localStorage; } catch (e) { return null; }
    },
    get: function (k) {
      if (isPreviewKey(k)) return previewMem.has(k) ? previewMem.get(k) : null;
      // memory wins only for keys whose write failed; otherwise localStorage may hold a newer copy from another tab
      if (memOnly.has(k) && mem.has(k)) return mem.get(k);
      try { const l = store.ls(); if (l) { const v = l.getItem(k); if (v !== null) return v; } } catch (e) { memOnly.add(k); }
      return mem.has(k) ? mem.get(k) : null;
    },
    warned: false,
    set: function (k, v) {
      if (isPreviewKey(k)) { previewMem.set(k, v); return; }
      mem.set(k, v);
      try { const l = store.ls(); if (l) setWithRoom(l, k, v); memOnly.delete(k); if (!l) memOnly.add(k); }
      catch (e) {
        memOnly.add(k);
        if (!store.warned) {
          store.warned = true;
          try { addLog('browser storage is full or blocked: edits are kept only until this page closes', 'warn'); } catch (e2) { /* log not ready */ }
        }
      }
    },
    durable: function (k) { return !store.ls() || !memOnly.has(k); },
    hold: function (k, v) { mem.set(k, v); memOnly.add(k); },   // kept in this window only: the browser's storage is left as it is
    held: function (k) { return memOnly.has(k) && mem.has(k); },
    peek: function (k) {                            // what the browser's storage holds, whatever this window remembers
      try { const l = store.ls(); return l ? l.getItem(k) : null; } catch (e) { return null; }
    },
    note: function (k, v) {                         // a small record nobody typed: no warning when it does not fit
      try { const l = store.ls(); if (!l) return; if (v === null) l.removeItem(k); else l.setItem(k, v); } catch (e) { /* the record is missing: more care is taken, nothing else */ }
    },
    del: function (k) {
      if (isPreviewKey(k)) { previewMem.delete(k); return; }
      mem.delete(k); memOnly.delete(k);
      try { const l = store.ls(); if (l) l.removeItem(k); } catch (e) { /* ignore */ }
    },
    keys: function (prefix) {
      const out = new Set();
      mem.forEach(function (v, k) { if (k.indexOf(prefix) === 0) out.add(k); });
      previewMem.forEach(function (v, k) { if (k.indexOf(prefix) === 0) out.add(k); });
      try {
        const l = store.ls();
        if (l) for (let i = 0; i < l.length; i++) { const k = l.key(i); if (k && k.indexOf(prefix) === 0) out.add(k); }
      } catch (e) { /* the in-memory keys stand */ }
      return Array.from(out);
    }
  };
  const MOCK = HASH === '#mock' || HASH === '#mock-bl';   // #mock-bl: the mock also sweeps the backlight 100 -> 30 -> 100
  const NS = MOCK ? 'ember-pocket:v1:mock:' : 'ember-pocket:v1:';
  const K_PREFS = NS + 'prefs';
  const keyDraft = function (id) { return NS + 'draft:' + id; };
  const saveRef = function (idOrCart) { return typeof idOrCart === 'string' ? (cartById(idOrCart) || idOrCart) : idOrCart; };
  const keySaves = function (idOrCart) {
    const ref = saveRef(idOrCart);
    return EP.Saves ? EP.Saves.saveKey(NS, ref) : (NS + 'saves:' + (typeof ref === 'string' ? ref : ref.id));
  };
  const K_COMPILING = NS + 'compiling';
  const keyStuck = function (id) { return NS + 'stuck:' + id; };
  const keyPrev = function (id) { return NS + 'prev:' + id; };
  // Two windows with the same cart (two_windows.js): every text goes through twins.kv, and twins.settle() looks before each write at what another window stored
  const twins = EP.TwoWindows.create({ kv: store, ns: NS, peek: store.peek, note: store.note, on: function () { return !!store.ls(); }, hooks: {
    mine: function (whole) { return mineNow(whole); }, listed: function (id) { return !!myCarts && myCarts.has(id); }, stuck: function (id) { return store.get(keyStuck(id)); },
    show: function (plan) { showFromOther(plan); }, again: function () { storeWhole(); }, tell: function (what, x) { tellOther(what, x); }
  } });
  const cartStore = EP.CartStore.create(twins.kv, NS);
  twins.attach(cartStore);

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
  let heldLinkMarker = null;            // the marker of a shared link that hung the compiler, kept until the visitor chooses
  function clearCompiling() { if (heldLinkMarker) store.set(K_COMPILING, heldLinkMarker); else store.del(K_COMPILING); }
  // pure part (unit-checkable): does this marker describe that draft text?
  function markerMatches(marker, draft) {
    if (!marker || typeof marker !== 'object' || typeof draft !== 'string') return false;
    const bytes = new TextEncoder().encode(draft);
    return bytes.length === marker.len && fnv1a(bytes) === marker.hash;
  }
  // at boot: a leftover marker that matches the project saved in storage (bundled as a cold load bundles it) moves the whole
  // draft set to the stuck keys. cartOf(id) -> the cart or null. Returns { cart, moved, notDurable, text, replaced, badKey, marker } or
  // null; notDurable: storage did not take the stuck copy, so nothing was moved.
  function takeStuckDraft(cartOf) {
    const raw = store.get(K_COMPILING);
    if (raw === null) return null;
    let m = null;
    try { m = JSON.parse(raw); } catch (e) { m = null; }
    if (m && m.cart === PREVIEW_ID) return { link: true, marker: raw, mark: m };   // a shared link: boot decides, the marker stays
    store.del(K_COMPILING);                           // removed either way
    if (!m) return null;
    const c = m && typeof m.cart === 'string' ? cartOf(m.cart) : null;
    if (!c) return null;
    const moved = cartStore.moveToStuck(c.id, origOf(c), function (text) { return markerMatches(m, text); });   // an older stuck draft is never overwritten without a notice
    return moved ? { cart: c.id, moved: moved.moved, notDurable: !!moved.notDurable, text: moved.text, replaced: moved.replaced, badKey: moved.badKey, marker: raw } : null;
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
  const ERROR_KINDS = new Set(['lex', 'parse', 'sema', 'load', 'lower', 'internal', 'import']);

  // ---- elements ---------------------------------------------------------------------------------------
  const el = {
    shell: $('shell'), well: $('screenWell'), stack: $('stack'), screen: $('screen'), fx: $('fxOverlay'),
    led: $('led'), loading: $('ovLoading'), pause: $('ovPause'), trap: $('ovTrap'), trapMsg: $('trapMsg'),
    trapLine: $('trapLine'), trapHint: $('trapHint'), trapResume: $('trapResume'), trapReset: $('trapReset'),
    crash: $('ovCrash'), crashTitle: $('crashTitle'), crashMsg: $('crashMsg'), crashBtn: $('crashBtn'),
    nosupport: $('ovNo'), noMsg: $('noMsg'),
    dpad: $('dpad'), game: $('btnGame'), gameTitle: $('gameTitle'), run: $('btnRun'), reset: $('btnReset'), keep: $('chkKeep'), interp: $('chkInterp'),
    fxBtn: $('btnFx'), screenPop: $('screenPop'), calmChk: $('chkCalm'), sound: $('btnSound'), mute: $('btnMute'), vol: $('vol'), soundNote: $('soundNote'), musicBtn: $('btnMusic'),
    revert: $('btnRevert'),
    chip: $('statusChip'), blChip: $('blChip'), status: $('statusText'), perf: $('perf'), logList: $('logList'), logCount: $('logCount'),
    logClear: $('logClear'), logPanel: $('logPanel'), editor: $('editor'), editorWrap: $('editorWrap'),
    consoleCol: $('consoleCol'), info: $('infoBtn'), keymap: $('keymap'), undo: $('btnUndo'), redo: $('btnRedo'),
    musicPanel: $('musicPanel'), musicBody: $('musicBody'), tilemapPanel: $('tilemapPanel'), tilemapBody: $('tilemapBody'), btnMap: $('btnMap'), palettePanel: $('palettePanel'), paletteBody: $('paletteBody'), btnPalette: $('btnPalette'), embedNote: $('embedNote'), embedOpen: document.createElement('a'), statusbar: $('statusbar')
  };

  // ---- app state ----------------------------------------------------------------------------------------
  let M = null, factory = null, factoryName = '', usingJS = false;
  let renderer = null, audio = null, editor = null, audioWake = null;
  let musicHook = null;                 // the Music panel hook (plan_MUSIC_KIT 2.7), installed once the editor exists
  let workspace = null;                 // EP.Workspace: the tabs over the tools
  let paletteHook = null;               // the Palette panel hook (ide_palette.js), lazy-loaded on first use
  let tilemapHook = null;               // the Tilemap panel hook, lazy-loaded on first use
  let phone = null;
  let plusShell = null;                 // EP.PlusShell instance (Ember Pocket Plus / EP-16+ shell controller)
  let activeShell = 'pocket';           // resolved active shell: 'pocket' | 'plus'
  let shellOverride = 'auto';           // 'auto' | 'pocket' | 'plus' (URL ?console= or Screen popover radio)
  let cartMarket = null;
  let authUi = null;                    // EP.AuthPublishUi instance (Market Browser, login, publish)
  let marketBootRefresh = null;         // the first catalog refresh, so a deep link can wait for it
  let bootWatchdogArmed = false;
  const inApp = function () { return !!phone && phone.active(); };
  let carts = [];                       // [{ id, title, orig, origFiles?, user? }]: the module's carts, then the visitor's own (user: true, orig '')
  // orig is the text of the entry file; origFiles ({ path: text }, entry first) is set only when the shipped cart has several files.
  // delivered: the text as it came when that is a slim one (without the spaces its lines begin with, cart_bundle.js); orig and origFiles are indented as the author wrote them
  let marketGame = null;                // { id, title, author, more() }: the game a link to the Market brought, while it is open
  let previewCart = null;               // { id: PREVIEW_ID, title, orig: '', preview: true } while a shared cart is open; never in carts
  const cartById = function (id) { return previewCart && previewCart.id === id ? previewCart : carts.find(function (x) { return x.id === id; }) || null; };
  const hasOriginal = function (c) { return !!c && !c.user && !c.preview; };
  const origOf = function (c) { return c ? c.origFiles || c.orig : null; };   // what cartStore takes as a cart's original
  const origProject = function (c) { return c.origFiles ? { id: c.id, entry: EP.CartFiles.ENTRY, files: Object.assign({}, c.origFiles) } : EP.CartFiles.project(c.id, c.orig); };
  // a shipped cart is built from the text the module embeds: a bundle of several files comes apart into them, one file stays as it is
  // how a game's name is written: from its file's name, where nothing better is known
  const NAMES = { romis_castle: "Romi's Castle", launcher: 'Start menu' };
  function nameOf(id) { return NAMES[id] || id.split('_').map(function (w) { return w.charAt(0).toUpperCase() + w.slice(1); }).join(' '); }
  function shippedCart(id, text) {
    const full = EP.CartBundle.unslim(text), c = { id: id, title: nameOf(id), orig: full };
    if (full !== text) c.delivered = text;
    const sp = EP.CartBundle.split(full, EP.CartFiles.ENTRY);
    if (!sp.split) return c;
    const b = EP.CartBundle.bundle({ files: sp.files, entry: sp.entry });
    if (!b.ok || (b.text !== full && b.text !== text)) return c;   // (a text over the limit with its indentation is joined slim again: that is the one that came)
    c.origFiles = {};
    b.included.forEach(function (p) { c.origFiles[p] = sp.files[p]; });
    c.orig = c.origFiles[EP.CartFiles.ENTRY];
    return c;
  }
  // The web module holds the text of the launcher only; the other games are files the page fetches (cart_fetch.js: carts/index.json lists them with
  // length and SHA-256, and a text is used only when both match). Such a cart is { lazy: true, orig: '' } until its text is in; nothing reads orig
  // of a lazy cart (coldLoadCart waits for the text), and a module that still holds every text (an older one) needs no fetch at all.
  let cartFetch = null;
  let madeGames = null;           // the compiled form of games, kept from one visit to the next (page_load.js); null where nothing is kept
  const isKept = function (c) { return !!c && (!!c.shipped || c.id === 'launcher'); };
  const gameBoards = new Map();   // id -> { board: { best, show } } of the games whose boards are not plain numbers (the list of games): for the practice scoreboard
  function lazyCart(id) { return { id: id, title: nameOf(id), orig: '', lazy: true, shipped: true }; }
  function fillShipped(c, text) {                       // only while the cart is lazy: a Market update that came first keeps its own text
    if (!c.lazy) return;
    const f = shippedCart(c.id, text);
    c.orig = f.orig;
    if (f.origFiles) c.origFiles = f.origFiles;
    if (f.delivered) c.delivered = f.delivered;
    c.lazy = false;
  }
  // a text the Market delivered: a slim one is shown as the files it was made of, any other as the one text it is. Its stored record keeps the bytes that are signed.
  function takeMarketText(c, text) {
    delete c.delivered;
    if (!EP.CartBundle.isSlim(text)) return;
    const f = shippedCart(c.id, text);
    c.orig = f.orig; c.delivered = f.delivered;
    if (f.origFiles) c.origFiles = f.origFiles;
  }
  // the text of a game that leaves the page for a console: as it was delivered (a Market game's signature is over those bytes) while nobody has changed it
  function sourceOut(c, bundle) {
    return c && c.delivered && EP.CartBundle.unslim(bundle.text) === EP.CartBundle.unslim(c.delivered) ? c.delivered : bundle.text;
  }
  // The module holds no text of a fetched game to hash, so the page gives it the SHA-256 of each one's baseline text (from the list that the fetched texts are
  // checked against): the Market's unsigned official entries of the shipped games read official by the console's own check as before. The Market's catalog
  // is not refreshed before this has been done (a failed list leaves the module without them: those entries then read as community, nothing worse).
  let baselinesP = null;
  function giveBaselines() {
    if (!cartFetch || !M || typeof M._ec_catalog_baseline_sha !== 'function' || typeof M._ec_market_buffer !== 'function') return Promise.resolve();
    return cartFetch.list().then(function (m) {
      m.forEach(function (e) {
        const a = enc.encode(e.id), b = enc.encode(e.sha256);
        safe(function () {
          const base = M._ec_market_buffer(a.length + b.length + 2);
          if (!base) return;
          M.HEAPU8.set(a, base); M.HEAPU8[base + a.length] = 0;
          M.HEAPU8.set(b, base + a.length + 1); M.HEAPU8[base + a.length + 1 + b.length] = 0;
          M._ec_catalog_baseline_sha(base, base + a.length + 1);
        });
      });
    }).catch(function (e) { addLog('the list of games could not be fetched: ' + String((e && e.message) || e), 'warn'); });
  }
  function cartTextReady(c) {                           // a Promise that settles when the text of c is in (rejects with a reason when it cannot be had)
    if (!c || !c.lazy) return Promise.resolve(c);
    if (!cartFetch) return Promise.reject(new Error('the games cannot be fetched here'));
    return Promise.all([cartFetch.text(c.id), madeGames && madeGames.ready(c.id)]).then(function (r) { fillShipped(c, r[0]); return c; });
  }
  function allCartTexts() {                             // every shipped game's text, for what walks all of them (export, a new cart from Hello)
    return Promise.all(carts.filter(function (c) { return c.lazy; }).map(function (c) { return cartTextReady(c).catch(function (e) { addLog('the text of ' + c.id + ' could not be fetched: ' + ((e && e.message) || e), 'warn'); }); }));
  }
  const PREVIEW_READ_ONLY = LIVE ? 'the game is edited in the project\'s files by your agent, not here.' : 'a shared preview. Save as my game to edit it.';
  const lockedCart = function () { return !!previewCart && cartId === PREVIEW_ID && !EMBED; };   // a shared cart in the full page is read-only
  let cartId = 'launcher';
  const SCREENS = ['off', 'crisp', 'soft', 'glow'], FLOORS = [0, 40, 55, 70];
  const SCREEN_LABEL = { off: 'Off', crisp: 'Crisp', soft: 'Soft LCD', glow: 'Warm glow' };
  // screen replaces the old fx toggle (fx:false -> off, fx:true -> the default); floor lifts the darkest level; calm: spec 7.2
  let calmTouched = false;               // persist calm only once the user (or a saved pref) set it: the reduced-motion default stays live
  let prefs = { cart: 'launcher', keep: true, interp: false, screen: 'soft', floor: 0, calm: false, muted: false, vol: 0.7, music: true, shellModel: 'auto' };
  try { prefs.calm = !!(window.matchMedia && window.matchMedia('(prefers-reduced-motion: reduce)').matches); } catch (e) { /* off */ }
  let loaded = false;                   // some program is installed
  let paused = false, trapped = false, idle = false, crashed = false;
  let errCount = 0;
  const seam = EP.CartFiles.seam();
  // the files of the open cart; the active file's live text is the editor's, texts[active] is only as fresh as the last switch or save
  const session = { entry: EP.CartFiles.ENTRY, texts: {}, order: [], tabs: [], active: EP.CartFiles.ENTRY, view: {}, recovered: new Set() };
  let lastRebootAt = -1e9;
  let draftTimer = 0, compileTimer = 0;
  let restoredPending = false;          // a stuck draft was restored into the editor and has not been compiled yet
  let heldKeptProject = false;          // restoredPending holds a kept project that hung, not the cart's stuck copy
  const restoredStuck = new Map();      // cart id -> the stuck text last restored this session
  const holdsHungProject = function () { return restoredPending && heldKeptProject; };
  let lastErrKey = '', lastWarnKey = '';
  const enc = new TextEncoder();
  const hasFnNames = function () { return []; };

  // ---- module calls -------------------------------------------------------------------------------------
  const ABORT = { aborted: true };
  function safe(fn) {
    try { return fn(); } catch (e) { onAbort(e); return ABORT; }
  }

  function sendSource(text, flags) {
    const bytes = enc.encode(text);
    const p = M._ec_src_buffer(bytes.length);
    if (!p) return { rc: -1, diag: parseDiag('load\t0\t0\tsource too large\n') };
    M.HEAPU8.set(bytes, p);
    markCompiling(cartId, bytes);
    applyBackend();
    if (flags & 1) handOver();   // a cold load ends the cart that ran: what it saved and built is handed to the store first
    holdStart(text);
    try {
      if (typeof M._ec_set_pad_caps === 'function') M._ec_set_pad_caps(webPadCaps());   // the cart's start-up already sees what the player holds
      if (madeGames && (flags & 1)) madeGames.offer(M, isKept(cartById(cartId)) ? cartId : null);
      const rc = M._ec_load(bytes.length, flags);
      // A game that starts afresh (rc 0, also by a swap when the @entry before had stopped; or its @entry stopped just now) has empty big-save slots: they are handed over again
      if (rc === 0 || (rc === -2 && M._ec_stat(12) !== 2)) { blobBind(cartId, text); regionBind(cartId); }
      else if (rc === 1) blobSaves = BLOB_SAVES.test(text);
      if (rc !== -1) readBoardWords(text);
      return { rc: rc, diag: parseDiag(M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len())) };
    } finally { clearCompiling(); }
  }

  // the scoreboards the running text names (board_words.js), for the practice board; a line that cannot be read is said where the made-up scores are
  let namedBoards = [];
  function readBoardWords(text) {
    const r = EP.BoardWords.boardsOf(text);
    namedBoards = r.boards;
    if ((r.error || r.hint) && cartMarket && cartMarket.isDevSandbox && cartMarket.isDevSandbox()) addLog(r.error ? r.error + '. The Market would not take the game so.' : 'A hint: ' + r.hint + '.', 'warn');
  }

  function ecLoad(proj, flags) {
    if (flags & 1) {
      const r0 = safe(function () { M._ec_set_seed(((Math.random() * 0x7fffffff) | 0) | 1); });
      if (r0 === ABORT) return null;
    }
    const t0 = performance.now();
    const res = safe(function () {
      return seam.load(proj, function (text) { return sendSource(text, flags); });
    });
    if (res === ABORT) return null;
    res.ms = performance.now() - t0;
    afterCall();
    return res;
  }
  function goToLine(line, col) { openAt(null, line, col); }
  function stat(n) { const v = safe(function () { return M._ec_stat(n); }); return v === ABORT ? 0 : v; }

  // ---- the back end (docs/planning/plan_WASM_BACKEND.md 12) ------------------------------------------------------------
  // A cart starts on the interpreter. Once it has run for a moment the module builds it as WebAssembly in the background (the
  // browser compiles it off the main thread) and switches at a tick boundary; ec_wasm_step does one slice of that work per frame.
  // Only code we trust is compiled: bundled and official Market carts, and the visitor's own (a new cart or a copy). A shared
  // link, an imported file, a remix and a community Market cart stay on the interpreter until the differential fuzzer has run
  // clean (J1f); an origin that cannot be read counts as community. The pure-JavaScript module has nothing to compile with, and
  // ?backend=interp or the Interpreter box turns the compiled back end off.
  const FORCE_INTERP = QS.get('backend') === 'interp';
  function compiledOrigin(c) {
    if (!c || c.preview || c.id === PREVIEW_ID) return false;
    if (c.user) {
      const m = myCarts ? myCarts.list().carts.filter(function (x) { return x.id === c.id; })[0] : null;
      return !!m && (m.from === 'new' || m.from === 'copy');
    }
    return !!SF && SF.cartOrigin(c) === 'official';
  }
  function wantCompiled() { return !usingJS && !FORCE_INTERP && !prefs.interp && compiledOrigin(cartById(cartId)); }
  function applyBackend() {                           // before every load; the setting also takes effect at the next tick
    if (M && typeof M._ec_set_backend === 'function') safe(function () { M._ec_set_backend(wantCompiled() ? 0 : 1); });
  }
  let backendLogged = '';
  // one slice of the background build, after the frame is on screen: what is left of the picture's 16.7 ms when the browser has had its part, but never less than
  // 4 ms, or a slow phone would play a large game on the interpreter for a quarter of a minute
  function compileStep(spent) {
    if (!M || crashed || !loaded || typeof M._ec_wasm_step !== 'function') return;
    const room = Math.floor(13 - spent), ms = Math.max(4, Math.min(10, room));
    const st = safe(function () { return M._ec_wasm_step(ms); });
    if (st !== 1 && st !== ABORT && madeGames) safe(function () { madeGames.step(M, ms, room >= 4); });
    if (st !== 2 && st !== 3) return;
    const key = cartId + ':' + st;
    if (key === backendLogged) return;
    backendLogged = key;
    if (st === 2) addLog('backend: compiled to WebAssembly ' + MID + ' ' + (M._ec_wasm_stat(1) >> 10) + ' KB ' + MID + ' emitted in ' + (M._ec_wasm_stat(2) / 1000).toFixed(1) + ' ms, browser compile ' + (M._ec_wasm_stat(3) / 1000).toFixed(1) + ' ms', 'ok');
    else addLog('backend: staying on the interpreter ' + MID + ' ' + M.UTF8ToString(M._ec_backend_reason()), 'warn');
  }
  function backendName() {                            // for the meter: what runs the cart now
    if (!M || typeof M._ec_stat !== 'function') return 'interpreter';
    if (stat(16) === 3) return 'WebAssembly';
    const w = typeof M._ec_wasm_stat === 'function' ? M._ec_wasm_stat(0) : 0;
    return w === 1 || w === 2 ? 'interpreter, compiling' : 'interpreter';
  }

  // The display block (docs/planning/plan_DISPLAY.md 2). null on an older cached module or a mock without it:
  // backlight 100, no plane. HEAPU8 is re-read every call: memory growth can replace the buffer.
  function display() {
    if (!M || typeof M._ec_display !== 'function') return null;
    const p = M._ec_display();
    const b = M.HEAPU8.subarray(p, p + 16);
    let plane = null;                                    // the light plane, only while the cart has opted in (disp[2])
    if (b[2] && typeof M._ec_light_plane === 'function') { const q = M._ec_light_plane(); plane = M.HEAPU8.subarray(q, q + 23040); }
    return { level: b[1], plane: plane };
  }
  // The "backlight N%" chip (spec 7.3): shown once the cart's level has stayed under 15 for a second; Reset restores 100.
  let blLowSince = 0, blChipOn = false;
  function updateBlChip(d, now) {
    const lv = renderer && renderer.shown != null ? renderer.shown : (d ? d.level : 100);   // the shown level (Calm slews it)
    const low = !!d && lv < 15;
    if (!low) blLowSince = 0; else if (!blLowSince) blLowSince = now;
    const on = low && now - blLowSince > 1000;
    if (on) el.blChip.textContent = 'backlight ' + lv + '%' + (d.plane ? ' + light' : '');
    if (on !== blChipOn) { blChipOn = on; el.blChip.hidden = !on; }
  }
  function gameConsole() { return M; }
  function framebuffer() {
    const p = M._ec_framebuffer();
    return M.HEAPU8.subarray(p, p + 160 * 144);
  }
  // tick: true when the call was a tick (option A passes the frame counter; a load or reset window passes none).
  // Option B reads the first music record and, with the toolbar's Music switch off, drops the music records.
  // Field 0 of a record is the wave in bits 0-2 and, on the music lead, slide flags above it (plan_MUSIC_SLIDE 5.1); the records pass through raw.
  // other: the second console, which plays a tune in the Music tab (music_ear.js); the switch for the music is about the game's.
  function drainAudio(tick, other) {
    const M = other || gameConsole();
    const p = M._ec_audio_ptr() >> 2;
    let n = M._ec_audio_count();
    if (n <= 0) return;
    const frame = EVEN && tick ? M._ec_stat(0) : undefined;
    let mf;
    if (MFIRST && typeof M._ec_audio_music === 'function') {
      mf = Math.min(M._ec_audio_music(), n);
      if (!prefs.music && !other) n = mf;
    }
    if (n <= 0) return;
    const recs = M.HEAP32.slice(p, p + n * 5);
    // the music's filter settings of this tick (3 lanes of 8), only when a record of the window carries lane bits (bits 22-23)
    let flt, mix;
    if (typeof M._ec_audio_filters === 'function') {
      for (let i = 0; i < n; i++) if ((recs[i * 5] >> 22) & 3) { const fp = M._ec_audio_filters() >> 2; flt = M.HEAP32.slice(fp, fp + 24); break; }
    }
    if (typeof M._ec_audio_mix === 'function') {
      const mp = M._ec_audio_mix() >> 2;
      if ((M.HEAP32[mp] >= 0 && M.HEAP32[mp + 2] > 0) || M.HEAP32[mp + 8] > 0 || M.HEAP32[mp + 11] > 0) {
        mix = M.HEAP32.slice(mp, mp + 16);
      }
    }
    if (mix) audio.play(recs, frame, mf, flt, mix);
    else if (flt) audio.play(recs, frame, mf, flt);
    else if (mf !== undefined) audio.play(recs, frame, mf);
    else if (frame !== undefined) audio.play(recs, frame);
    else audio.play(recs);
  }
  function drainLog() {
    const len = M._ec_log_len();
    if (len > 0) {
      const text = M.UTF8ToString(M._ec_log_ptr(), len);
      M._ec_log_clear();
      addLogBatch(text.split('\n').filter(function (l) { return l; }), 'trace');
    }
  }
  function afterCall(tick) {
    if (!M || crashed) return;
    const r = safe(function () {
      drainAudio(tick);
      drainLog();
      if (tick) { blobPoll(); regionPoll(); }
      if (M._ec_saves_dirty()) { if (savesFresh()) { persistSaves(); savesTouched = true; } else queueAdopt(); }
    });
    if (savesTouched) { savesTouched = false; refreshSavesUi(); }
    return r;
  }
  function consumePendingLaunch() {
    if (!M || crashed || typeof M._ec_take_pending_launch !== 'function') return false;
    const idx = safe(function () { return M._ec_take_pending_launch(0, 0); });
    if (idx === ABORT || idx < 0) return false;
    const target = safe(function () { return M.UTF8ToString(M._ec_pending_launch_ptr(), M._ec_pending_launch_len()); });
    if (target === ABORT || !target) return false;
    const hit = cartById(target) ||
      (EP.CartMarket && cartById(EP.CartMarket.sanitizeCartId(target))) ||
      carts.find(function (x) { return x.slug && x.slug === target; });
    if (!hit) return false;
    coldLoadCart(hit.id);
    rebuildPicker();
    return true;
  }

  // ---- saves (spec 2.3, RC 2.10) -------------------------------------------------------------------------
  // n = slots in the running module; an older 8-slot module has no ec_save_count.
  function saveCount() { return (typeof M._ec_save_count === 'function') ? (M._ec_save_count() | 0) : 8; }
  function storedSaves(id) {               // the parsed JSON array, or [] (never null)
    if (EP.Saves) return EP.Saves.readSlots(store, NS, saveRef(id));
    let a = null;
    try { a = JSON.parse(store.get(keySaves(id)) || 'null'); } catch (e) { a = null; }
    return Array.isArray(a) ? a : [];
  }
  function persistSaves() {                // never shrinks the stored array (a 64-entry save survives an old module)
    const mine = cartById(cartId);
    if (mine && mine.listed && !myCarts.has(cartId) && !myCarts.keysOf(cartId).length) return;   // deleted in another window: saves alone would bring it back as a cart without a text
    const n = saveCount(), p = M._ec_saves() >> 2;
    const a = storedSaves(cartId);
    for (let i = 0; i < n; i++) a[i] = M.HEAP32[p + i] | 0;
    store.set(keySaves(cartId), JSON.stringify(a));
    if (EP.Saves && EP.Saves.linkCheckOf(mine)) EP.Saves.touchLink(store, NS, mine.linkCheck);   // a link's game: the oldest of many is thrown out
  }
  function writeSaves(id) {                // writes exactly n slots; missing entries are 0; extra entries ignored
    const n = saveCount(), p = M._ec_saves() >> 2, a = storedSaves(id);
    for (let i = 0; i < n; i++) M.HEAP32[p + i] = (a[i] | 0);
  }

  // ---- big saves (plan_BLOCK_GAME_FULL 2.2, 4.5): the block game's worlds in IndexedDB --------------------------------
  // One record per slot and copy ("a" and "b") under the cart's id: { counter, crc, bytes }. A write goes to the copy with the
  // lower counter, and done() is reported only when the transaction has completed. Both copies bad = damaged (state 4): nothing is
  // written over it (a save of length 0, the cart's delete, is let through). The cart is not ticked until its slots are in.
  const BLOB_DB = 'ember-pocket-blobs';
  const BLOB_SLOTS = 16;                          // the big-save slots of a cart (console_blob.hpp kSlots)
  function blobSlotsOf(v) { const a = []; for (let s = 0; s < BLOB_SLOTS; s++) a.push(v); return a; }
  let blobDb = null, blobWait = false, blobGen = 0, blobBusy = 0, blobDamaged = blobSlotsOf(false);
  let worldsHold = false;   // an import is replacing this cart's worlds: nothing of the cart that runs is stored any more (importWorlds)
  function crc32(u8) {
    let t = crc32.t;
    if (!t) { t = crc32.t = new Uint32Array(256); for (let n = 0; n < 256; n++) { let c = n; for (let k = 0; k < 8; k++) c = (c & 1) ? (0xEDB88320 ^ (c >>> 1)) : (c >>> 1); t[n] = c >>> 0; } }
    let c = 0xFFFFFFFF;
    for (let i = 0; i < u8.length; i++) c = t[(c ^ u8[i]) & 255] ^ (c >>> 8);
    return (c ^ 0xFFFFFFFF) >>> 0;
  }
  // Every question to the store has a limit: a store that never answers (another tab holds it, a browser fault) must not hold the game. The time is counted in pieces of a tenth of a
  // second, because a page that is busy (a big game being compiled) holds the answers back as well as the clock.
  const STORE_LIMIT = 3000;
  let storeAnswers = 0;                           // counts what the store has answered
  // fn after ms in which the page could have heard an answer; the result stops it. alive: every answer begins the time anew, up to three times ms in all: a slow store is not a silent one.
  function storeTimer(ms, fn, alive) {
    let left = ms, all = 3 * ms, seen = storeAnswers, t = 0;
    const step = function () {
      left -= 100; all -= 100;
      if (alive && seen !== storeAnswers) { seen = storeAnswers; left = ms; }
      if (left <= 0 || all <= 0) fn(); else t = setTimeout(step, 100);
    };
    t = setTimeout(step, 100);
    return function () { clearTimeout(t); };
  }
  let storeSilent = false;                        // the last question was not answered in time, and nothing was answered since
  // ask(answer) puts the question; the promise gets the answer, or `none` when the limit passes (and onLimit is called). An answer after that still says: the store is back.
  function storeAsk(ask, none, onLimit) {
    return new Promise(function (resolve) {
      let over = false;
      const stop = storeTimer(STORE_LIMIT, function () { over = true; storeSilent = true; resolve(none); if (onLimit) onLimit(); });
      ask(function (v) {
        storeSilent = false; storeAnswers++;
        if (over) { storeBack(); return; }
        over = true; stop(); resolve(v);
      });
    });
  }
  let openAsked = null;                           // those who wait for the open that is on its way
  function openNow() {
    if (blobDb) return Promise.resolve(blobDb);
    if (EMBED || typeof indexedDB === 'undefined') return Promise.resolve(null);   // a framed copy keeps nothing in browser storage: a big save is answered NOT KEPT, as in a browser that has no store
    return storeAsk(function (answer) {
      if (openAsked && !storeSilent) { openAsked.push(answer); return; }   // (after a silence a new one is tried beside it)
      const all = openAsked = [answer];
      const end = function (db) { if (openAsked === all) openAsked = null; all.forEach(function (f) { f(db); }); };
      let r;
      try { r = indexedDB.open(BLOB_DB, 1); } catch (e) { end(null); return; }
      r.onupgradeneeded = function () { r.result.createObjectStore('b'); };
      r.onsuccess = function () {
        const db = r.result;
        if (blobDb) { try { db.close(); } catch (e) { /* ignore */ } end(blobDb); return; }   // (a second open that was tried after a silence)
        // The browser may close the connection (another tab upgrades the store, the storage is cleared or evicted): every later transaction on it throws. Forget it, so that the next use opens a new one.
        db.onversionchange = function () { try { db.close(); } catch (e) { /* ignore */ } if (blobDb === db) blobDb = null; };
        db.onclose = function () { if (blobDb === db) blobDb = null; };
        blobDb = db; end(db);
      };
      r.onerror = function () { end(null); };
      // (blocked by another tab: the answer comes when that tab lets go, or the limit passes)
    }, null);
  }
  // The connection, or null. After a silence one small question goes first, the same one for all who ask, so that no big writes pile up in a store that does not answer.
  let storeTry = null;
  async function blobOpen() {
    const db = await openNow();
    if (!db || !storeSilent) return db;
    if (!storeTry) {
      storeTry = storeAsk(function (answer) {
        try { const r = db.transaction('b', 'readonly').objectStore('b').get('?'); r.onsuccess = r.onerror = function () { answer(true); }; } catch (e) { blobLost(db, e); answer(false); }
      }, false).then(function (ok) { storeTry = null; return ok; });
    }
    return (await storeTry) ? blobDb : null;
  }
  function blobKeyBase(id) { const ref = saveRef(id); return NS + 'blob:' + (typeof ref === 'string' ? ref : ref.id) + ':'; }
  // ---- the save of the last moment (blob_leave.js): what waits, or has not been answered, when the page is left is also put into localStorage, which is written in that very call ----
  // One entry for each game and slot under blobKeyBase(id). The next start of the game takes an entry that checks out and follows what the store holds (lsPlan, blobBind), and writes it to
  // the store; an entry goes when a write of its number or a newer one has been answered, or when the store holds anything else. All of it is best effort: no localStorage, a full one, the
  // shared-link preview and a framed copy have nothing of this and work as before.
  const BL = window.EmberBlobLeave || null;
  function lsOf(id) {
    if (!BL || id === PREVIEW_ID) return null;
    try { return store.ls(); } catch (e) { return null; }
  }
  function lsTake(id, slot) { const ls = lsOf(id); if (!ls) return null; try { return BL.take(ls, blobKeyBase(id), slot); } catch (e) { return null; } }
  function lsDrop(id, slot, counter) { const ls = lsOf(id); if (ls) { try { BL.drop(ls, blobKeyBase(id), slot, counter); } catch (e) { /* ignore */ } } }
  function lsDropGame(id, slots) {   // slots: the ones to clear; none given: all of the game
    const ls = lsOf(id);
    if (!ls) return;
    try { if (slots) slots.forEach(function (s) { BL.drop(ls, blobKeyBase(id), s); }); else BL.dropGame(ls, blobKeyBase(id)); } catch (e) { /* ignore */ }
  }
  // What a start does with the entries, got: the slots as they were read, every one of them. [[slot, entry], ...]: the ones the game gets. Entries the store has go. One slot where the
  // store holds something its entry does not know (another tab, an older page or an import has saved since): every entry of the game goes, its slots belong to one moment.
  // A slot that did not read whole beside its entry: none is used and none goes, there is no verdict. A damaged slot is left alone, entry and all: nothing goes over a damaged world.
  function lsPlan(id, got) {
    const use = [], had = [];
    let other = false;
    if (!BL) return use;
    got.forEach(function (r, s) { const e = r.damaged ? null : lsTake(id, s); if (e) had.push([s, e]); });
    if (had.some(function (x) { return !got[x[0]].asked || got[x[0]].failed; })) return use;
    had.forEach(function (x) {
      const d = BL.decide(x[1], got[x[0]].best);
      if (d === 'use') use.push(x); else if (d === 'drop') lsDrop(id, x[0]); else other = true;
    });
    if (other) { lsDropGame(id); return []; }
    return use;
  }
  // The line of each slot of the running game: what the store may hold for it, as far as this page knows (blob_leave.js). null: not known (not read, not whole, damaged); then a save may
  // not go over what is there, and it gets no entry either.
  let blobLine = blobSlotsOf(null);
  const blobSums = new WeakMap();   // the checksum of a save's bytes, worked out once for the record and the entry
  function blobSum(bytes) { let c = blobSums.get(bytes); if (c === undefined) { c = crc32(bytes); blobSums.set(bytes, c); } return c; }
  function blobBegun(r) { return BL && !r.failed && !r.damaged ? BL.lineAdd([], r.best) : null; }   // r: blobReadSlot's result
  // a write that has been taken from the core and not been answered yet: { id, counter, crc, bytes, line, regions } for each slot; line null: it gets no entry
  const blobFlight = blobSlotsOf(0).map(function () { return []; });
  // The page is being left: the newest of what waits goes to localStorage, for every slot and game, in this very call. The regions of an endless world that were handed over before it are
  // in their journal by now (region_store.js). A save speaks of the blocks of its moment, so when one of those regions is neither in the journal nor in the store (no room, another window
  // has the world, the lock is not known yet) there is no entry: the save and the blocks would come from two moments.
  function lsLeave() {
    if (!BL) return;
    const games = new Map();
    blobFlight.forEach(function (list, s) {
      list.forEach(function (w) {
        if (!w.line) return;
        const g = games.get(w.id) || { slots: [], regions: new Set() }, was = g.slots[s];
        if (!was || w.counter > was.counter) g.slots[s] = w;
        if (w.regions) g.regions.add(w.regions);
        games.set(w.id, g);
      });
    });
    games.forEach(function (g, id) {
      const ls = lsOf(id);
      if (!ls) return;
      try {
        if (Array.from(g.regions).some(function (d) { return d.loose(); })) { lsDropGame(id); return; }
        const parts = [];
        g.slots.forEach(function (w, s) { parts.push({ slot: s, counter: w.counter, crc: w.crc, bytes: w.bytes, line: w.line, from: w.from }); });
        BL.putAll(ls, NS + 'blob:', blobKeyBase(id), parts);
      } catch (e) { /* never into the page that leaves */ }
    });
  }
  // A transaction that throws because the connection is gone (InvalidStateError): forget the connection; the caller opens a new one and tries once more.
  function blobLost(db, e) {
    if (!e || e.name !== 'InvalidStateError') return false;
    if (blobDb === db) blobDb = null;
    return true;
  }
  function blobGet(db, key, again) {
    if (storeSilent) return Promise.resolve({ ok: false });   // the question before this one was not answered: no second wait
    return storeAsk(function (answer) {
      try {
        const r = db.transaction('b', 'readonly').objectStore('b').get(key);
        r.onsuccess = function () { answer({ ok: true, v: r.result }); };
        r.onerror = function () { answer({ ok: false }); };
      } catch (e) {
        if (!again && blobLost(db, e)) { blobOpen().then(function (d) { return d ? blobGet(d, key, true) : { ok: false }; }).then(answer); return; }
        answer({ ok: false });
      }
    }, { ok: false });
  }
  function blobGood(rec) {   // a record that checks out: counter, crc and bytes agree
    if (!rec || !(rec.bytes instanceof Uint8Array || rec.bytes instanceof ArrayBuffer)) return null;
    const u = rec.bytes instanceof Uint8Array ? rec.bytes : new Uint8Array(rec.bytes);
    if (u.length > 131072 || (rec.counter >>> 0) !== rec.counter || crc32(u) !== rec.crc) return null;
    return { counter: rec.counter, crc: rec.crc, bytes: u };
  }
  async function blobReadSlot(db, id, slot) {
    const base = blobKeyBase(id) + slot;
    const ra = await blobGet(db, base + 'a'), rb = await blobGet(db, base + 'b');
    const a = ra.ok ? blobGood(ra.v) : null, b = rb.ok ? blobGood(rb.v) : null;
    // damaged: a record is there and none checks out. failed: a read did not work (the store may be fine): that is no verdict on the save.
    const any = (ra.ok && ra.v != null) || (rb.ok && rb.v != null);
    const failed = !ra.ok || !rb.ok;
    const best = a && (!b || a.counter >= b.counter) ? a : b;
    return { best: best, a: a, b: b, damaged: !best && any && !failed, failed: failed };
  }
  // A new console instance (after a crash) knows nothing of the writes the old one had on their way: their answers must not reach it.
  function blobInvalidate() { blobGen++; blobWait = false; storeLine(null); }

  // ---- a store that does not answer at the start of a game --------------------------------------------------------------------------------------------------------
  // The game starts after STORE_LIMIT without its saves and the player is told so in one line. While they are not read (storeState 'late'), and after that until the player has decided
  // ('offer'), nothing is written: a save is answered NOT KEPT at once, a region of an endless world is neither written nor erased (region_store.js asks unread()). The store is looked at
  // again every few seconds, and when a question that was given up is answered after all. Nothing there for this game: saving goes on as if nothing had been. Something there: the running
  // game is not changed under the player's hands; the line offers to load it (the game starts again) or to keep the game that runs (its saves go over the old ones).
  let storeState = 'ok', storeSeen = null, storeUsed = true, storeToldWrite = false, storeToldNone = false, storeToldNewer = false, storeNextLook = 0, storeLookMs = 0, storeLooking = false;
  let blobLift = blobSlotsOf(0);                    // what is added to the core's save numbers: the game that was kept counts from 1 again, and the store keeps the higher number
  const STORE_WORDS = /\b(?:blob_(?:save|load|info)|vox_endless)\b/;   // a game without these words has nothing in this store: it does not wait for it, and its player hears nothing of it
  const STORE_TEXT = {
    late: 'Your saves cannot be read right now. The game runs without them and leaves them as they are.',
    offer: 'Your saves can be read again. Load them (the game starts again), or keep this game and save over them?',
    write: 'This save did not get through. The next one tries again.',
    none: 'This browser keeps no saves for this page (a private window?).',
    newer: 'A newer save is in the store. Reload this page to load it; saving stays off to keep it safe.'
  };
  // one line over the page, never in it (nothing moves when it comes): what: a key of STORE_TEXT, or null to take it away
  let storeLineOff = 0;
  function storeLine(what) {
    clearTimeout(storeLineOff); storeLineOff = 0;
    if (typeof document === 'undefined') return;
    let b = document.getElementById('storeLine');
    if (!what) { if (b) b.hidden = true; return; }
    if (!b) { b = document.createElement('div'); b.id = 'storeLine'; b.className = 'newer-build store-line'; b.setAttribute('role', 'status'); document.body.appendChild(b); }
    b.textContent = ''; b.dataset.what = what;
    const t = document.createElement('span'); t.textContent = STORE_TEXT[what]; b.appendChild(t);
    (what === 'offer' ? [['Load my saves', storeLoad], ['Replace my old saves', storeKeep]] : [['OK', function () { storeLine(null); }]]).forEach(function (x) {
      const k = document.createElement('button'); k.type = 'button'; k.textContent = x[0]; k.addEventListener('click', x[1]); b.appendChild(k);
    });
    b.hidden = false;
    if (what === 'write' || what === 'none') storeLineOff = setTimeout(function () { storeLine(null); }, 10000);
    addLog(STORE_TEXT[what], 'warn');
  }
  function storeWriteLimit() { if (!storeToldWrite && storeState === 'ok') { storeToldWrite = true; storeLine('write'); } }
  // the game runs without what could not be read
  function storeWithout(gen) {
    if (gen !== blobGen || storeState !== 'ok') return;
    if (EMBED) return;
    if (typeof indexedDB === 'undefined') {        // there is no store at all: nothing can be lost, nothing will come
      if (storeUsed && !storeToldNone) { storeToldNone = true; storeLine('none'); }
      return;
    }
    storeState = 'late'; storeLookMs = 5000;
    if (storeUsed) storeLine('late');
    storeLater(gen, storeLookMs);
  }
  function storeLater(gen, ms) { clearTimeout(storeNextLook); storeNextLook = setTimeout(function () { storeLook(gen); }, ms); }
  function storeBack() { if (storeState === 'late' && !storeLooking) storeLater(blobGen, 0); }
  async function storeLook(gen) {
    if (gen !== blobGen || storeState !== 'late' || storeLooking) return;
    storeLooking = true;
    let got = null, land = null;
    try {
      got = await blobReadAll(blobId, gen, false);
      if (got && regionDriver) land = await regionAny(blobKeyBase(blobId) + 'reg:'); else land = false;
    } catch (e) { got = null; }
    storeLooking = false;
    if (gen !== blobGen || storeState !== 'late') return;
    if (!got || land === null || got.some(slotUnread)) {
      if (blobDb && !storeSilent) { try { blobDb.close(); } catch (e) { /* ignore */ } blobDb = null; }   // (it answers and fails: the next look takes a fresh connection)
      storeLookMs = Math.min(storeLookMs * 1.5, 30000); storeLater(gen, storeLookMs);
      return;
    }
    const held = function (r) { return r.best && r.best.bytes.length > 0 ? r.best.counter : -1; };
    storeSeen = got;
    if (land || got.some(function (r, s) { return r.damaged || (held(r) >= 0 && held(r) !== blobGiven[s]); }) || lsPlan(blobId, got).length) {
      storeState = 'offer'; storeUsed = true;
      storeLine('offer');
    } else storeTake();
  }
  // from now on the running game is saved: the numbers of its saves go on above what the store holds
  function storeTake() {
    for (let s = 0; s < BLOB_SLOTS; s++) {
      const r = storeSeen[s];
      blobKnown[s] = blobCopies(r); blobUnread[s] = false;
      blobLift[s] = r.best && r.best.counter !== blobGiven[s] ? r.best.counter : 0;
      blobLine[s] = blobBegun(r);
    }
    storeSeen = null; storeState = 'ok';
    storeLine(null);
    if (regionDriver && regionDriver.taken) regionDriver.taken();
  }
  function storeKeep() { if (storeState === 'offer') { storeTake(); say2('This game is kept. Its next save goes over the old one.'); } }
  function storeLoad() {                           // the build that runs, started again with what the store holds
    const built = seam.lastGood;
    if (storeState !== 'offer' || !built || !M || crashed) return;
    storeLine(null);
    if (M._ec_saves_dirty() && savesFresh()) safe(function () { persistSaves(); });
    if (safe(function () { M._ec_set_seed(((Math.random() * 0x7fffffff) | 0) | 1); }) === ABORT) return;
    const r = safe(function () { return seam.loadBuilt(built, EP.CartFiles.ENTRY, function (text) { return sendSource(text, 1); }); });
    if (r === ABORT || !r) return;
    afterCall();
    hideTrap();
    idle = stat(4) === 2;
    if (r.rc === -2 && stat(12) !== 0) showTrap();
    powerCycle();
    setStatus(['Started again with your saves.']);
    refreshChip();
  }
  function slotUnread(r) { return !r.asked || (r.failed && !r.best); }
  // The slots of a cart: an array of blobReadSlot's results (asked: false when there was no connection), or null when another cart was loaded meanwhile.
  // All slots are asked at once: a slow store takes as long for sixteen as for one, and the limit of a start is counted in what it takes. Only what failed is asked again, one after the other.
  async function blobReadAll(id, gen, again) {
    let db = await blobOpen(), gaveUp = false;
    if (gen !== blobGen) return null;
    const none = function () { return { best: null, a: null, b: null, damaged: false, failed: true, asked: false }; };
    const first = db, got = await Promise.all(blobSlotsOf(0).map(function (x, s) { return first ? blobReadSlot(first, id, s) : none(); }));
    for (let s = 0; db && s < BLOB_SLOTS; s++) {
      if (gen !== blobGen) return null;
      let r = got[s];
      // a read that failed is tried again on a fresh connection: a save is never taken for damaged because of a read that did not work
      for (let t = 0; again && t < BLOB_RETRY.length && r.failed && !gaveUp && gen === blobGen; t++) {   // (also when one copy was read: the other may be the newer world)
        if (BLOB_RETRY[t]) await new Promise(function (ok) { setTimeout(ok, BLOB_RETRY[t]); });
        if (blobDb === db) { try { db.close(); } catch (e) { /* ignore */ } blobDb = null; }
        db = await blobOpen();
        if (!db) break;
        r = await blobReadSlot(db, id, s);
      }
      if (r.failed) gaveUp = true;   // the store does not answer: the other slots are not asked again and again
      r.asked = true;
      got[s] = r;
    }
    return gen === blobGen ? got : null;
  }
  // A game that uses the store starts when its saves are in: the core compiles it and stands before its @entry (holdStart), the slots are handed over (blobBind), and startHeld runs @entry,
  // so blob_load works there. Nobody sees the wait: no tick ran in that time before, either, and a store that does not answer is waited for no longer than STORE_LIMIT.
  function holdStart(text) { if (typeof M._ec_hold_start === 'function') M._ec_hold_start(typeof text === 'string' && STORE_WORDS.test(text) ? 1 : 0); }
  function startHeld() {
    blobWait = false;
    if (typeof M._ec_begin !== 'function') return;
    const rc = safe(function () { return M._ec_begin(); });
    if (rc === ABORT) return;
    afterCall();
    if (rc !== -2) return;
    for (let s = 0; s < BLOB_SLOTS; s++) if (M._ec_blob_pending(s)) { const c = M._ec_blob_counter(s) >>> 0; M._ec_blob_taken(s); M._ec_blob_done(s, c, 0); }   // what it saved before it stopped is not stored
    if (stat(12) !== 0) { newerBuildCheck(); showTrap(); return; }
    idle = true;
    setStatus(['@entry declined to start']);
    refreshChip();
  }
  // At a cart load: hold the ticks until the cart's stored worlds are in the core.
  function blobBind(id, text) {
    const gen = ++blobGen;
    clearTimeout(storeNextLook);
    storeLine(null);
    storeState = 'ok'; storeSeen = null; storeToldWrite = false; storeToldNewer = false; storeLooking = false;
    storeUsed = typeof text !== 'string' || STORE_WORDS.test(text);
    blobSaves = typeof text !== 'string' || BLOB_SAVES.test(text);
    blobWait = storeUsed;
    blobDamaged = blobSlotsOf(false);
    blobFirst = blobSlotsOf(false);
    blobLeaveFrom = null;
    blobUnread = blobSlotsOf(true);   // until a slot was read from the store, nothing is written to it (the cart was told "none", which may be wrong)
    blobGiven = blobSlotsOf(-1);
    blobLift = blobSlotsOf(0);
    blobLine = blobSlotsOf(null);
    blobId = id;
    blobKnown = blobSlotsOf(null);
    const before = blobTail.slice();   // writes of this page that are still on their way: read what they leave, not what was there before them
    const go = typeof M._ec_blob_provide === 'function';
    if (!go) { startHeld(); return; }
    let over = false;
    const without = function () {            // the limit has passed: the cart is told "none" and starts
      over = true;
      if (gen !== blobGen) return;
      for (let s = 0; s < BLOB_SLOTS; s++) M._ec_blob_provide(s, 0, 0, 0);
      storeWithout(gen);
      startHeld();
    };
    const stop = storeTimer(STORE_LIMIT, without, true);
    Promise.all(before).then(function () {
      if (gen === blobGen) blobAtOnce = blobSlotsOf(null);   // every older write has ended; the counters start again from what the store holds
      return blobReadAll(id, gen, true);
    }).then(function (got) {
      stop();
      if (over) { storeBack(); return; }      // an answer after the limit: the store is looked at afresh
      if (!got || gen !== blobGen) return;
      // The entries of the last moment that follow the store: the game gets them, and they are written to the store. With a slot that did not read the store is "late" (nothing is written,
      // the player is asked later), and the entries wait for that.
      const lastMoment = got.some(slotUnread) ? [] : lsPlan(id, got);
      for (let s = 0; s < BLOB_SLOTS; s++) blobLine[s] = got[s].asked ? blobBegun(got[s]) : null;
      lastMoment.forEach(function (x) { const e = x[1]; got[x[0]].best = { counter: e.counter, crc: e.crc, bytes: e.bytes }; BL.lineAdd(blobLine[x[0]], e); });
      for (let s = 0; s < BLOB_SLOTS; s++) {
        const r = got[s];
        let len = 0, state = 0, counter = 0;
        if (r.asked) { blobKnown[s] = blobCopies(r); blobUnread[s] = !!r.failed; blobGiven[s] = r.best ? r.best.counter : -1; }
        if (r.best) {
          const p = M._ec_blob_buffer(s);
          if (p) { M.HEAPU8.set(r.best.bytes, p); len = r.best.bytes.length; state = 2; counter = r.best.counter; }
        } else if (r.damaged) { state = 4; blobDamaged[s] = true; }
        M._ec_blob_provide(s, len, state, counter);
      }
      lastMoment.forEach(function (x) { blobStoreEntry(id, x[0], x[1]); });
      if (got.some(slotUnread)) storeWithout(gen);
      startHeld();
    }).catch(function () { stop(); if (!over) without(); });
  }
  // After each tick: take what the cart saved and store it.
  // One waiting write per slot (a newer save replaces the bytes the core still holds), a gap between starts of one slot, and the writes of a slot in order.
  // The page leaving (force) takes at once.
  const blobPace = window.EmberBlobPacer ? window.EmberBlobPacer.create() : null, blobTail = blobSlotsOf(null);
  let blobTimer = 0;
  const BLOB_SAVES = /\bblob_save\b/;
  let blobSaves = false;                         // the cart knows blob_save (blobLeave asks it to save)
  // While the game is asked to save (blobLeave) it may save in each of its last ticks. Those saves follow one another in one copy of the slot, and the copy from before stays: blobLeaveFrom
  // has the number of the first of them for each slot, and holds as long as no other tick has run since (a page is often left twice: hidden, then closed).
  let blobLeaveFrom = null, blobLeaveTick = -1;
  function leaveFrom(s) { return blobLeaveFrom && blobLeaveTick === stat(0) ? blobLeaveFrom[s] + blobLift[s] : 0; }   // 0: no game is being closed
  let blobId = null;                             // the cart whose slots the core holds (cartId is already the next cart while one is being loaded)
  let blobKnown = blobSlotsOf(null);      // what the store holds for them: the counter of each copy (-1: none or bad) and whether the slot is damaged
  let blobAtOnce = blobSlotsOf(null);     // the newest save that went to the store at once, {id, counter}: a slower write with an older one must not follow it
  function blobCopies(r) { return { a: r.a ? r.a.counter : -1, b: r.b ? r.b.counter : -1, damaged: r.damaged, failed: !!r.failed }; }
  let blobUnread = blobSlotsOf(true);     // slots of the loaded cart with a copy that was never read from the store: a write is let through only when the store holds what the cart was given
  let blobGiven = blobSlotsOf(-1);              // the counter of the world each slot gave the cart at its load (-1: none)
  const BLOB_RETRY = [0, 300];              // after a failed read at the cart load: again at once on a fresh connection, then after these waits (ms)
  function blobLater() {   // a paused cart runs no ticks: look again when the gap is over
    if (blobTimer) return;
    blobTimer = setTimeout(function () { blobTimer = 0; safe(function () { blobPoll(false); }); }, 1100);
  }
  function blobPoll(force) {
    if (!M || worldsHold || typeof M._ec_blob_pending !== 'function') return;
    const now = Date.now();
    for (let s = 0; s < BLOB_SLOTS; s++) {
      if (!M._ec_blob_pending(s)) continue;
      if (storeState !== 'ok') {                    // nothing goes over saves that were not read, or that the player has not decided about: NOT KEPT, at once
        const c = M._ec_blob_counter(s) >>> 0;
        M._ec_blob_taken(s); M._ec_blob_done(s, c, 0);
        if (!storeUsed) { storeUsed = true; storeLine(storeState); }   // (a word that came in with a hot swap)
        continue;
      }
      if (blobPace && !blobPace.mayStart(s, now, force)) { blobLater(); continue; }   // stays pending in the core; a newer save of the cart replaces it
      const n = M._ec_blob_len(s), counter = M._ec_blob_counter(s) >>> 0, p = M._ec_blob_data(s);
      const bytes = n > 0 ? M.HEAPU8.slice(p, p + n) : new Uint8Array(0);
      M._ec_blob_taken(s);
      const id = blobId === null ? cartId : blobId, gen = blobGen;
      blobBusy++;
      if (blobPace) blobPace.started(s, now);
      const kept = counter + blobLift[s], sum = blobSum(bytes), leave = leaveFrom(s), from = leave && kept >= leave ? leave : 0;
      const flight = { id: id, counter: kept, crc: sum, bytes: bytes, from: from, line: blobLine[s] ? blobLine[s].slice() : null, regions: regionDriver };
      blobFlight[s].push(flight);
      if (flight.line) BL.lineAdd(blobLine[s], flight);
      const fin = function (ok) {
        blobBusy--;
        const at = blobFlight[s].indexOf(flight);
        if (at >= 0) blobFlight[s].splice(at, 1);
        if (blobPace) blobPace.finished(s);
        if (gen === blobGen && M) M._ec_blob_done(s, counter, ok ? 1 : 0);
      };
      const run = function () { return blobStore(id, s, kept, bytes, from); };
      // A page that goes away has no time to read first or to wait for the write before: its last save goes to the store in this very call.
      const w = (force && blobStoreNow(id, s, kept, bytes, from)) || (blobTail[s] || Promise.resolve()).then(run, run);
      blobTail[s] = Promise.all([blobTail[s], w.then(function () {}, function () {})]);
      w.then(fin, function () { fin(false); });
    }
    if (force) lsLeave();   // (the page is going away: whatever is not answered yet also goes to localStorage)
  }
  // The entry of the last moment, written to the store: in the order of the slot's other writes, and only when the store still holds what the entry follows (another tab may have saved
  // meanwhile: then the entry goes without a write, and the running game's next save goes its usual way). A slot that cannot be read now or is damaged is left alone, entry and all.
  function blobStoreEntry(id, slot, e) {
    blobBusy++;
    const run = function () { return blobApplyEntry(id, slot, e); };
    const w = (blobTail[slot] || Promise.resolve()).then(run, run);
    blobTail[slot] = Promise.all([blobTail[slot], w.then(function () {}, function () {})]);
    w.then(function () { blobBusy--; }, function () { blobBusy--; });
    return w;
  }
  async function blobApplyEntry(id, slot, e) {
    const db = await blobOpen();
    if (!db || storeState !== 'ok') return false;
    const r = await blobReadSlot(db, id, slot);
    if (r.failed || r.damaged || storeState !== 'ok') return false;
    if (BL.decide(e, r.best) !== 'use') { lsDrop(id, slot, e.counter); return true; }
    const later = blobAtOnce[slot];
    if (later && later.id === id && later.counter > e.counter) return true;   // a newer save of this slot has gone past it (its answer takes the entry out)
    return blobPut(db, id, slot, e.counter, e.bytes, blobCopies(r), e.from);
  }
  function lineFrom(r, counter, bytes) { return BL ? BL.lineAdd(BL.lineAdd([], r.best), { counter: counter, crc: blobSum(bytes) }) : null; }   // the line that begins with a late look at the slot and this save
  async function blobStore(id, slot, counter, bytes, from) {
    const db = await blobOpen();
    if (!db) return false;
    const r = await blobReadSlot(db, id, slot);
    const known = blobCopies(r);
    if (id === blobId && blobUnread[slot]) {
      // a copy of this slot could not be read at the cart load: this is the next look. When the store holds just what the cart was given (nothing, or the world it loaded),
      // the write goes on. A save the cart never saw (it was told "none", or it got the older copy because the newer one did not read) is never written over,
      // and a store that does not answer takes no write: NOT SAVED.
      const held = r.best ? r.best.counter : -1;
      if (r.damaged || (r.failed && !r.best) || held !== blobGiven[slot]) {
        if (!r.damaged && !(r.failed && !r.best) && held > blobGiven[slot] && !storeToldNewer) {
          storeToldNewer = true;
          storeLine('newer');
        }
        return false;
      }
      // One copy is the world the cart loaded and the other one still does not read, after every try at the load and now: that copy is lost. It is the one written
      // over, so the slot can be saved again (and erased) instead of staying NOT SAVED for good.
      if (r.failed) {
        known.failed = false;
        const done = await blobPut(db, id, slot, counter, bytes, known, from);
        if (done && id === blobId) { blobUnread[slot] = false; blobLine[slot] = lineFrom(r, counter, bytes); }   // (a write that failed leaves the slot as it was: the next save looks again)
        return done;
      }
      blobUnread[slot] = false;
      blobLine[slot] = lineFrom(r, counter, bytes);
    }
    const later = blobAtOnce[slot];
    if (later && later.id === id && later.counter > counter) return true;   // a newer save of this slot has gone past this one
    return blobPut(db, id, slot, counter, bytes, known, from);
  }
  // The save of a page that goes away: with the copies known from the start of the cart and the writes since. null when that is not known (then the slower way).
  function blobStoreNow(id, slot, counter, bytes, from) {
    const known = blobKnown[slot];
    if (!blobDb || !known || id !== blobId || known.failed || blobUnread[slot] || blobFirst[slot]) return null;
    blobAtOnce[slot] = { id: id, counter: counter };
    return blobPut(blobDb, id, slot, counter, bytes, known, from);
  }
  // from: the first number of the saves of this closing (leaveFrom; 0: this is no such save). When the newest copy is one of them, this save takes its place.
  // A slot that held nothing when it was read is written with add, which fails when a save is there after all: another tab has made one since, and this game has never seen it.
  let blobFirst = blobSlotsOf(false);     // such a write is on its way: the next save of the slot waits for its answer
  function blobPut(db, id, slot, counter, bytes, known, from, again) {
    if (known.damaged && bytes.length > 0) return Promise.resolve(false);   // never over a damaged world
    if (known.failed) return Promise.resolve(false);                          // a copy could not be read: which of the two is the older is not known
    const base = blobKeyBase(id) + slot;
    let put;
    if (known.damaged) put = ['a', 'b'];               // an explicit delete of a damaged slot
    else {
      const top = Math.max(known.a, known.b), over = from > 0 && top >= from && top < counter;
      put = [known.a < 0 ? 'a' : (known.b < 0 ? 'b' : ((known.a < known.b) !== over ? 'a' : 'b'))];
    }
    const first = !known.damaged && known.a < 0 && known.b < 0, mine = id === blobId;
    if (first && mine) blobFirst[slot] = true;
    return storeAsk(function (reply) {
      const answer = function (ok) { if (first && mine && id === blobId) blobFirst[slot] = false; reply(ok); };
      try {
        const tx = db.transaction('b', 'readwrite');
        const os = tx.objectStore('b');
        put.forEach(function (c) { const rec = { counter: counter, crc: blobSum(bytes), bytes: bytes }; if (first) os.add(rec, base + c); else os.put(rec, base + c); });
        if (typeof tx.commit === 'function') tx.commit();   // do not wait for the answers: a page that is being closed never gets them, and the browser would drop the write
        tx.oncomplete = function () {
          const k = { a: known.a, b: known.b, damaged: false };
          put.forEach(function (c) { k[c] = counter; });
          if (id === blobId) { blobKnown[slot] = k; blobGiven[slot] = counter; }   // (what is there now is the running game's own)
          lsDrop(id, slot, known.damaged ? undefined : counter);   // the store has it: the entry of the last moment (this number or an older one) is no longer needed
          if (slot === 4 && id === cartId) refreshWorldSeed();
          answer(true);
        };
        tx.onerror = tx.onabort = function (ev) {
          const err = tx.error || (ev && ev.target && ev.target.error);
          if (first && id === blobId && err && err.name === 'ConstraintError') blobUnread[slot] = true;   // (a save of another tab: the next write looks, and leaves it alone)
          answer(false);
        };
      } catch (e) {
        if (!again && blobLost(db, e)) { blobOpen().then(function (d) { return d ? blobPut(d, id, slot, counter, bytes, known, from, true) : false; }).then(answer); return; }
        answer(false);
      }
    }, false, storeWriteLimit);
  }
  // ---- the regions of an endless block world (console/core/console_vox_region.hpp; region_store.js has the records and the conversation with the core) -----------------
  // The same IndexedDB as the big saves, keys "reg:<world>:<rx>:<rz>:a|b" under the cart's own prefix. A region is loaded before the window needs it (the core waits), written when
  // it changed (at most every 30 seconds) and when the page is hidden or closing. A module built before the regions (no _ec_reg_pull) simply has no store: the changes stay in memory.
  let regionDriver = null, regionToldNoDb = false;
  let regionKeysAgain = null, regionDelAgain = null;   // (one retry on a new connection when the old one was closed by the browser)
  function regionBackend() {
    const be = {
      get: async function (key) { const db = await blobOpen(); if (!db) return { ok: typeof indexedDB === 'undefined', v: undefined }; return blobGet(db, key); },   // (no connection is no answer; a browser without a store has nothing)
      put: async function (key, value) {
        const db = await blobOpen();
        if (!db) return 1;
        return storeAsk(function (answer) {
          try {
            const tx = db.transaction('b', 'readwrite');
            tx.objectStore('b').put(value, key);
            tx.oncomplete = function () { answer(0); };
            tx.onerror = tx.onabort = function () { const n = tx.error && tx.error.name; answer(n === 'QuotaExceededError' ? 2 : 1); };
          } catch (e) { blobLost(db, e); answer(e && e.name === 'QuotaExceededError' ? 2 : 1); }
        }, 1, storeWriteLimit);
      },
      keys: async function (prefix, again) {
        const db = await blobOpen();
        if (!db) return [];
        return storeAsk(function (answer) {
          try {
            const r = db.transaction('b', 'readonly').objectStore('b').getAllKeys(IDBKeyRange.bound(prefix, prefix + '\uffff'));
            r.onsuccess = function () { answer(r.result || []); };
            r.onerror = function () { answer([]); };
          } catch (e) { if (!again && blobLost(db, e)) regionKeysAgain(prefix).then(answer); else answer([]); }
        }, []);
      },
      del: async function (key, again) {
        const db = await blobOpen();
        if (!db) return false;
        return storeAsk(function (answer) {
          try {
            const tx = db.transaction('b', 'readwrite');
            tx.objectStore('b').delete(key);
            tx.oncomplete = function () { answer(true); };
            tx.onerror = tx.onabort = function () { answer(false); };
          } catch (e) { if (!again && blobLost(db, e)) regionDelAgain(key).then(answer); else answer(false); }
        }, false);
      }
    };
    regionKeysAgain = function (prefix) { return be.keys(prefix, true); };
    regionDelAgain = function (key) { return be.del(key, true); };
    return be;
  }
  // is there a region of this cart in the store: true, false, or null when it does not answer
  async function regionAny(prefix) {
    const db = await blobOpen();
    if (!db) return null;
    return storeAsk(function (answer) {
      try {
        const r = db.transaction('b', 'readonly').objectStore('b').getAllKeys(IDBKeyRange.bound(prefix, prefix + '\uffff'), 1);
        r.onsuccess = function () { answer((r.result || []).length > 0); };
        r.onerror = function () { answer(null); };
      } catch (e) { blobLost(db, e); answer(null); }
    }, null);
  }
  // localStorage as the journal of the regions: a region that does not fit beside the saves of the last moment gets their room
  function regionJournal() {
    let l = null;
    try { l = window.localStorage; } catch (e) { l = null; }
    if (!l) return null;
    return { get length() { return l.length; }, key: function (i) { return l.key(i); }, getItem: function (k) { return l.getItem(k); }, removeItem: function (k) { l.removeItem(k); }, setItem: function (k, v) { setWithRoom(l, k, v); } };
  }
  function regionBind(id) {
    if (EMBED || !M || typeof M._ec_reg_pull !== 'function' || !window.EmberRegionStore) { regionDriver = null; return; }   // (a framed copy keeps nothing in browser storage)
    const RS = window.EmberRegionStore;
    regionToldNoDb = false;
    const gen = blobGen;
    if (regionDriver) regionDriver.release();
    regionDriver = new RS.RegionDriver(M, new RS.RegionStore(regionBackend(), blobKeyBase(id), regionJournal()), {
      locks: (typeof navigator !== 'undefined' && navigator.locks && typeof navigator.locks.request === 'function') ? navigator.locks : null,
      lockPrefix: blobKeyBase(id) + 'lock:',
      unavailable: function () { return typeof indexedDB === 'undefined'; },
      unread: function () { return storeState !== 'ok'; },
      onUnread: function () { storeWithout(gen); },
      onNoStore: function () { if (!regionToldNoDb) { regionToldNoDb = true; say2('This browser keeps no data for this page (a private window?): what you build in the world will not be stored.', 'warn'); } }
    });
    regionDriver.bind();
  }
  function regionPoll() { if (regionDriver && !worldsHold) regionDriver.poll(); }
  function regionFlush() { if (regionDriver && M && !crashed && !worldsHold) safe(function () { regionDriver.flush(); }); }
  // The cart that runs is about to be unloaded, and no tick of it comes any more: the changes of its world and its saves go to the store now. leaving() is up while the saves are taken:
  // a save that still waits for the regions of its moment (console_vox_region.cpp) is given out then.
  function handOver() {
    regionFlush();
    if (!M || crashed) return;
    safe(function () {
      const flag = typeof M._ec_set_leaving === 'function';
      if (flag) M._ec_set_leaving(1);
      blobPoll(true);
      if (flag) M._ec_set_leaving(0);
    });
  }
  // The build that runs, started again in the core. The core forgets the big saves and the regions with it, as at a cold load: they are handed over before and given again after.
  function coreReset() {
    handOver();
    const good = seam.lastGood;
    holdStart(good ? good.text : '');
    const rr = M._ec_reset();
    blobBind(cartId, good ? good.text : undefined); regionBind(cartId);
    return rr;
  }
  // The tab is going away or hidden: set leaving() and let the cart run up to 30 ticks to save (the tab may be closed before they run,
  // so a few run at once, synchronously; the transaction itself is started and the browser finishes it if it can).
  function blobAsks() { return typeof M._ec_blob_asks === 'function' ? !!M._ec_blob_asks() : blobGiven.every(function (c) { return c < 0; }); }   // (a module built before the rule: only a game with nothing stored)
  function blobLeave() {
    // A cart that knows blob_save and has not saved yet in this run is asked, too: what it changed in the land is written below, and its own side of that (the blocks it took out or put
    // down) has to go with it. Never before its saves are in and it has run for a second: a cart that is told "none" too early begins a new game. And not when a save is stored for it and
    // it has loaded none of them (_ec_blob_asks): a game that is closed in its menu has nothing in its hands, and would save that over the stored one.
    const asks = M && typeof M._ec_blob_used === 'function' && (M._ec_blob_used() || (blobSaves && !blobWait && storeState === 'ok' && stat(0) >= 60 && blobAsks()));
    if (!M || crashed || worldsHold || !asks) { regionFlush(); return; }   // (the changes of an endless block world, whatever the cart does with blobs)
    safe(function () {
      if (!leaveFrom(0)) blobLeaveFrom = blobSlotsOf(0).map(function (x, s) { return (M._ec_blob_counter(s) >>> 0) + 1; });
      M._ec_set_leaving(1);
      for (let i = 0; i < 30; i++) {
        tickCore(0, [0, 0, 0, 0]);
        blobLeaveTick = stat(0);
        let saved = false;
        for (let s = 0; s < BLOB_SLOTS; s++) saved = !!M._ec_blob_pending(s) || saved;
        // The world first, then the save that speaks of it, with nothing between them: a busy browser may end a page that is being closed after any of these ticks. What the cart changed up
        // to its last tick of leaving is in both then, or in neither.
        if (i === 0 || saved) regionFlush();
        blobPoll(true);
        let writing = false;
        for (let s = 0; s < BLOB_SLOTS; s++) writing = writing || !!M._ec_blob_pending(s);
        if (i >= 1 && !writing) break;
      }
      M._ec_set_leaving(0);
    });
  }
  // The game on screen ends for another one, or starts again from its first tick: it is asked to save as when the tab is closed, while it is still the page's game (its saves go by cartId).
  // Without this an endless world kept the blocks of the last moments (handOver) and the save of up to a minute before. Not for a game that has stopped: no tick of it can answer.
  function endOfGame() {
    if (!M || crashed || !loaded || trapped || idle) return;
    blobLeave();
    if (!crashed && typeof M._ec_saves_dirty === 'function' && M._ec_saves_dirty() && savesFresh()) safe(function () { persistSaves(); });
  }
  // What the player has in hand (pad_caps): bits 0 left stick, 1 right stick, 2 X and Y, 3 shoulders, 4 triggers, 5 D-pad,
  // 6 stick clicks, 7 keyboard, 8 mouse, 9 touch. Worked out afresh for every tick (a controller may come or go at any time) and once before a
  // cart is loaded, so the cart's first frame already knows. A pad counts only when it has the standard mapping (the one the sticks are read
  // from, makeStickInput); a keyboard, a mouse or a touch screen counts when the page is built for one or one was seen at work.
  const seenIn = { key: false, mouse: false, touch: false };
  (function watchInput() {
    const on = function (t, f) { try { document.addEventListener(t, f, { capture: true, passive: true }); } catch (e) { /* no document */ } };
    on('keydown', function (e) {                                   // a key typed into the editor or the soft keyboard (keyCode 229) is no sign of a keyboard at the game
      const t = e.target, tag = t && t.tagName ? String(t.tagName).toLowerCase() : '';
      if (e.isTrusted === false || e.keyCode === 229 || tag === 'textarea' || tag === 'input' || tag === 'select' || (t && t.isContentEditable)) return;
      seenIn.key = true;
    });
    on('pointerdown', function (e) { if (e.pointerType === 'mouse') seenIn.mouse = true; else if (e.pointerType === 'touch') seenIn.touch = true; });
    on('pointermove', function (e) { if (e.pointerType === 'mouse') seenIn.mouse = true; });
    on('touchstart', function () { seenIn.touch = true; });
  })();
  function mq(q) { return !!(window.matchMedia && window.matchMedia(q).matches); }
  let plusUsed = false;                 // a stick or an extra button of the Plus shell was really used since the page opened (the keymap hint only for a player who has them)
  // What the Plus shell's own controls add (plus_shell.js plusPadCaps): only for a player who can only touch (a coarse pointer, no key yet) or who has used them.
  function plusCaps() { return EP.PlusShell ? EP.PlusShell.plusPadCaps({ shell: activeShell, coarse: mq('(pointer: coarse)'), keySeen: seenIn.key, used: plusUsed }) : 0; }
  function webPadCaps() {
    let c = 0;
    const pads = navigator.getGamepads ? navigator.getGamepads() : [];
    for (let i = 0; i < pads.length; i++) {
      const g = pads[i];
      if (!g || !g.connected || g.mapping !== 'standard') continue;
      const nb = g.buttons ? g.buttons.length : 0, na = g.axes ? g.axes.length : 0;
      c |= 1 | (na >= 4 ? 2 : 0) | (nb >= 4 ? 4 : 0) | (nb >= 8 ? 24 : 0) | (nb >= 16 ? 32 : 0) | (nb >= 12 ? 64 : 0);
      break;
    }
    const coarse = mq('(pointer: coarse)'), fine = mq('(any-pointer: fine)'), noMq = !window.matchMedia;
    if (seenIn.key || !coarse) c |= 128;                           // a phone or tablet has none until a key is pressed
    if (seenIn.mouse || (fine && !coarse) || noMq) c |= 256;   // a fine pointer beside a coarse main one (a pen, a mouse on a tablet) is no mouse until one is used: the touch shell has no sticks
    if (seenIn.touch || coarse || mq('(any-pointer: coarse)') || (navigator.maxTouchPoints || 0) > 0) c |= 512;
    c |= plusCaps();   // the Plus shell's sticks, X/Y, shoulders, triggers and stick clicks, when the player has them (only for a player who can only touch, or who used them)
    return c;
  }

  // ---- save files and persistent storage (spec RC 4.B.14) ---------------------------------------------------------
  // Pure parts live in saves.js (EP.Saves). Storage only through store; the heap is never written back to storage here.
  const SF = EP.Saves || null;
  const K_SAVES_PREV = NS + 'saves-prev';            // a save file of what the last import, clear or put-back replaced
  const keyStamp = function (idOrCart) {
    const ref = saveRef(idOrCart);
    return SF ? SF.stampKey(NS, ref) : (NS + 'saves-stamp:' + (typeof ref === 'string' ? ref : ref.id));
  };   // a new token whenever the panel replaces a cart's saves
  let savesStamp = null;          // keyStamp(cartId) as it was when storage last went into the module
  let staleQueued = false;
  function noteSavesLoaded() { savesStamp = store.get(keyStamp(cartId)); }
  function savesFresh() { return store.get(keyStamp(cartId)) === savesStamp; }
  function newStamp() { return Date.now().toString(36) + '.' + Math.floor(Math.random() * 2147483647).toString(36); }

  const sv = {
    btn: $('btnSaves'), panel: $('savesPanel'), count: $('savesCount'), where: $('savesWhere'),
    exp: $('btnSavesExport'), imp: $('btnSavesImport'), clear: $('btnSavesClear'), file: $('savesFile'),
    prevRow: $('savesPrevRow'), prev: $('btnSavesPrev'), prevNote: $('savesPrevNote'),
    ask: $('savesAsk'), askText: $('savesAskText'), askList: $('savesAskList'), askNo: $('savesAskNo'), askYes: $('savesAskYes'),
    msg: $('savesMsg'), text: $('savesText'), textArea: $('savesTextArea'), copyText: $('btnSavesCopyText'),
    pasteText: $('btnSavesPasteText'), keep: $('savesKeep'), keepText: $('savesKeepText'), keepBtn: $('btnSavesKeep')
  };
  // the panel works only with saves.js and every element present (a cached old index.html, an old artifact copy)
  const SAVES_UI = !!SF && Object.keys(sv).every(function (k) { return !!sv[k]; });
  if (!SAVES_UI) { if (sv.btn) sv.btn.hidden = true; if (sv.panel) sv.panel.hidden = true; }
  let savesReady = false, savesDead = false, savesTouched = false, savesAsk = null;   // savesAsk: { yes, back } while asking

  function titleOf(id) { const c = cartById(id); return c ? c.title : id; }
  function slotsOf(id) { return SF.clean(storedSaves(id)); }
  function say(t) { sv.msg.textContent = t; }
  function shown(b) { return !!b && !b.disabled && b.getClientRects().length > 0; }
  // saves are durable when localStorage works and no saves key fell back to memory (a failed draft write does not count)
  function savesDurable() { return !!store.ls() && carts.every(function (c) { return !memOnly.has(keySaves(c.id)); }); }
  function blockedNote() { return savesDurable() ? '' : ' Browser storage is blocked here, so they last only until this page closes.'; }
  function changeWords(c) { return c === 'import' ? 'the import' : c === 'clear' ? 'clearing' : c === 'put-back' ? 'putting back' : c === 'replace' ? 'the replacement' : 'the last change'; }
  function prevFile() { const r = SF.read(store.get(K_SAVES_PREV) || ''); return r.ok && r.file.carts.length ? r.file : null; }

  function saveDescriptor(c) {
    const d = { id: c.id, title: c.title, origin: SF ? SF.cartOrigin(c) : 'official' };
    if (c.slug) d.slug = c.slug;
    return d;
  }
  function saveCatalog() { return carts.map(saveDescriptor); }
  function refreshSavesUi() {
    if (!SAVES_UI || savesDead) return;            // savesDead: boot() wrote the did-not-start line; keep it
    try {
      const durable = savesDurable();
      const have = carts.filter(function (c) { return slotsOf(c.id).length > 0; }).map(function (c) { return c.title; });
      sv.count.textContent = !savesReady ? '' : !durable ? 'Saves are kept only until this page closes.' :
        have.length ? 'Saved here: ' + have.join(', ') + '.' : 'Nothing is saved here yet.';
      sv.where.textContent = !durable
        ? 'Browser storage is blocked here, so saves last only until this page closes. Export a save file or copy the save text to keep them.'
        : 'Saves live in this browser, at this address only' + (location.host ? ' (' + location.host + ')' : '') +
          '. To move them, save them to a file here and bring that file in at the other place.' +
          (savesReady && !have.length ? ' Did you play at another address before? Those saves are still there: open that address, save them to a file, and bring it in here.' : '');
      sv.clear.textContent = savesReady ? 'Delete the saves of ' + titleOf(cartId) : "Clear this game's saves";
      sv.exp.disabled = sv.imp.disabled = sv.copyText.disabled = sv.pasteText.disabled = !savesReady;
      if (WORLDS_UI) { wf.row.hidden = !savesReady || cartId === PREVIEW_ID || typeof indexedDB === 'undefined'; wf.exp.textContent = 'Save the worlds of ' + titleOf(cartId) + ' to a file'; refreshWorldSeed(); }
      sv.clear.disabled = !savesReady || !slotsOf(cartId).length;
      const pf = savesReady ? prevFile() : null;
      const cat = pf ? saveCatalog() : [];
      const names = pf ? pf.carts.map(function (fc) {
        const sc = cat.find(function (x) { return SF.matchCart(fc, x); });
        return sc ? sc.title : '';
      }).filter(function (t) { return !!t; }) : [];
      sv.prevRow.hidden = !names.length;
      if (names.length) {
        const when = SF.stamp(pf.saved);
        sv.prevNote.textContent = 'Previous saves of ' + SF.joinAnd(names) + ', from before ' + changeWords(pf.change) + (when ? ' on ' + when : '') + '.';
      }
      if (!durable) sv.keep.hidden = true;
    } catch (e) { /* informational only */ }
  }
  // coldLoadCart: the slots now in the module came from storage
  function savesOnCartLoad() {
    noteSavesLoaded();
    if (SAVES_UI && savesAsk) { savesAsk = null; sv.ask.hidden = true; resetAskOne(); say('Nothing changed: the game changed while the question was open.'); }
    refreshSavesUi();
  }

  // The running build restarts cold so its @entry reads the slots now in storage: no recompile, the editor is not touched
  // (held stuck text stays held). Mirrors compile()'s reset-with-errors block. Returns { ok, said }: said holds up to two
  // trace lines @entry printed (HOMEFIRE prints "save: not readable, starting a new home" for a save it rejects).
  function restartWithSaves() {
    const no = { ok: false, said: [] };
    if (!M || crashed) return no;                    // crashed: reboot()'s fresh() writes the stored slots
    if (safe(function () { writeSaves(cartId); }) === ABORT) return no;
    noteSavesLoaded();                               // before any call that runs afterCall (its guard reads the stamp)
    if (!loaded) return no;                          // nothing installed: the next cold load reads them
    if (safe(function () { M._ec_set_seed(((Math.random() * 0x7fffffff) | 0) | 1); }) === ABORT) return no;
    const rr = safe(coreReset);
    if (rr === ABORT) return no;
    const log = safe(function () { const n = M._ec_log_len(); return n > 0 ? M.UTF8ToString(M._ec_log_ptr(), n) : ''; });
    afterCall();                                     // logs and clears those lines as usual
    hideTrap();
    idle = stat(4) === 2;
    const id = stat(10);
    addLog('restarted with the new saves ' + MID + ' build #' + id, 'ok');
    setStatus([errCount > 0 ? 'The last version without errors started again with the new saves.' : 'Started again with the new saves.']);
    if (rr === -2 && stat(12) !== 0) showTrap();
    else if (rr === -2) { idle = true; setStatus(['The game did not want to start: its @entry function gave back something other than 1.']); }
    powerCycle();
    refreshChip();
    const said = typeof log === 'string' ? log.split('\n').filter(function (l) { return l; }).slice(0, 2)
      .map(function (l) { return l.slice(0, 120); }) : [];
    return { ok: true, said: said };
  }
  function saidNote(said) { return said.length ? ' ' + titleOf(cartId) + ' said: ' + said.join(' / ') + '.' : ''; }

  // A tab whose running cart's saves were replaced elsewhere restarts it from storage instead of writing its old slots back.
  function adoptOtherTabSaves() {
    if (!M || crashed || !cartReady || savesFresh()) return;
    const res = restartWithSaves();
    if (res.ok) addLog('saves: the saves of ' + titleOf(cartId) + ' were replaced in another tab, so it restarted with them' +
      (res.said.length ? ' (' + titleOf(cartId) + ' said: ' + res.said.join(' / ') + ')' : ''), 'ok');
  }
  function queueAdopt() {                            // from afterCall: never restart inside another call's result handling
    if (staleQueued) return;
    staleQueued = true;
    setTimeout(function () { staleQueued = false; adoptOtherTabSaves(); }, 0);
  }
  window.addEventListener('storage', function (e) {  // other tabs only; e.key is null when another tab clears all storage
    if (!e.key || e.key.indexOf(NS + 'saves') !== 0) return;
    refreshSavesUi();
    if (e.key === keyStamp(cartId)) adoptOtherTabSaves();
  });

  // list: [{ id, slots }] of shipped carts; change: 'import' | 'clear' | 'put-back'. Order: the previous-saves copy, then
  // each cart's whole array and a new stamp, then the running cart restarts if it is listed. The heap is never written
  // back first: the module's slots are older than the new ones.
  function applySaves(list, change) {
    const before = list.filter(function (r) { return r.id !== PREVIEW_ID; }).map(function (r) {
      const c = cartById(r.id);
      const row = { id: r.id, title: titleOf(r.id), slots: slotsOf(r.id), origin: SF ? SF.cartOrigin(c || r.id) : 'official' };
      if (c && c.slug) row.slug = c.slug;
      return row;
    });
    if (before.length) store.set(K_SAVES_PREV, SF.build(before, { saved: new Date().toISOString(), change: change }, { keepBlank: true }).text);
    list.forEach(function (r) {
      store.set(keySaves(r.id), JSON.stringify(SF.clean(r.slots)));
      store.set(keyStamp(r.id), newStamp());
    });
    const mine = list.some(function (r) { return r.id === cartId; });
    const res = mine ? restartWithSaves() : { ok: false, said: [] };
    refreshSavesUi();
    return { mine: mine, restarted: res.ok, said: res.said };
  }
  function restartNote(res) {
    const t = titleOf(cartId);
    if (res.restarted) return ' ' + t + ' restarted to load them.' + saidNote(res.said);
    if (!res.mine) return '';
    return crashed ? ' ' + t + ' loads them when the console reboots.' : ' ' + t + ' loads them at its next start.';
  }

  // The in-panel question (never alert/confirm/prompt). rows: plan rows or null (a plain question). ticks: each row gets a
  // checkbox (all ticked) and onYes receives the ticked rows; otherwise onYes receives every row.
  function rowNote(r) {
    return (r.clears ? 'clears the saves here' : r.replaces ? 'replaces the saves here' : 'nothing saved here yet') +
      (r.id !== cartId ? '' : crashed ? '; loads them when the console reboots' :
        '; restarts it now (play since its last save is lost)');
  }
  function resetAskOne() {
    if (svAskOne) { svAskOne.hidden = true; svAskOne.disabled = false; }
    sv.askList.classList.remove('saves-worlds');
  }
  function openAsk(text, rows, ticks, yesLabel, onYes, back) {
    closeAsk(false);
    resetAskOne();
    sv.askText.textContent = text;
    sv.askList.textContent = '';
    sv.askList.hidden = !rows;
    const boxes = [];
    (rows || []).forEach(function (r) {
      const li = document.createElement('li'), sm = document.createElement('small');
      sm.textContent = ' - ' + rowNote(r);
      if (ticks) {
        const lab = document.createElement('label'), cb = document.createElement('input');
        cb.type = 'checkbox'; cb.checked = true;
        cb.addEventListener('change', function () { sv.askYes.disabled = !boxes.some(function (b) { return b.checked; }); });
        lab.appendChild(cb); lab.appendChild(document.createTextNode(r.title)); lab.appendChild(sm);
        li.appendChild(lab); boxes.push(cb);
      } else { li.appendChild(document.createTextNode(r.title)); li.appendChild(sm); }
      sv.askList.appendChild(li);
    });
    sv.askYes.textContent = yesLabel; sv.askYes.disabled = false;
    savesAsk = { yes: function () { onYes(ticks ? rows.filter(function (r, i) { return boxes[i].checked; }) : (rows || [])); }, back: back };
    sv.panel.open = true;
    sv.ask.hidden = false;
    sv.askNo.focus();
  }
  function closeAsk(cancelled) {
    if (!savesAsk) return;
    const back = savesAsk.back; savesAsk = null; sv.ask.hidden = true; resetAskOne();
    if (cancelled) say('Nothing changed.');
    if (sv.panel.open && shown(back)) { try { back.focus(); } catch (e) { /* ignore */ } }
  }

  // ---- export, import, text (storage only; the heap is never written back here) ----
  function savesText() {
    return SF.build(carts.map(function (c) {
      const row = { id: c.id, title: c.title, slots: slotsOf(c.id), origin: SF.cartOrigin(c) };
      if (c.slug) row.slug = c.slug;
      return row;
    }), { saved: new Date().toISOString() });
  }
  function importSaves(text, name, back) {
    const r = SF.read(text);
    if (!r.ok) { say('Could not import ' + name + ': ' + r.error + '.'); return; }
    const p = SF.plan(r.file, saveCatalog(), slotsOf);
    const extra = (p.same.length ? ' Already the same here: ' + SF.joinAnd(p.same.map(titleOf)) + '.' : '') +
      (p.unknown.length ? ' Skipped games this page does not have: ' + p.unknown.join(', ') + '.' : '');
    if (!p.rows.length) {
      say(r.file.carts.length ? 'Nothing imported from ' + name + '.' + extra : 'Nothing imported: ' + name + ' lists no games.');
      return;
    }
    const go = function (rows) {
      if (!rows.length) { say('Nothing changed.'); return; }
      const res = applySaves(rows, 'import');
      const titles = rows.map(function (x) { return x.title; });
      say('Imported ' + SF.joinAnd(titles) + ' from ' + name + '.' + restartNote(res) + extra + blockedNote());
      addLog('saves: imported ' + titles.join(', ') + ' from ' + name, 'ok');
    };
    if (!p.rows.some(function (x) { return x.replaces || x.id === cartId; })) { go(p.rows); return; }
    const when = SF.stamp(r.file.saved);
    openAsk((when ? 'This file was saved on ' + when + '. ' : '') +
      'Replace the saves in this browser for the ticked games? Put back previous saves undoes this. ' +
      'Close or reload any other tab of this page first, or it may write its old saves back.', p.rows, true, 'Replace', go, back);
  }

  // ---- the worlds of the open cart as a file (world_file.js): its big saves, the regions of its endless block worlds and its small slots, which belong to one moment ----
  const WF = EP.WorldFile, RS0 = window.EmberRegionStore;
  const wf = { row: $('worldsRow'), note: $('worldsNote'), exp: $('btnWorldsExport'), imp: $('btnWorldsImport'), file: $('worldsFile') };
  const wfSeed = $('btnWorldsSeed'), svAskOne = $('savesAskOne');
  let worldSeed = null, worldSeedGen = 0;
  const WORLDS_UI = SAVES_UI && !!WF && !!RS0 && !EMBED && Object.keys(wf).every(function (k) { return !!wf[k]; });
  function applyWorldSeed(info) {
    worldSeed = info || null;
    if (!wfSeed) return;
    wfSeed.hidden = !worldSeed;
    if (worldSeed) {
      const label = 'Copy seed ' + worldSeed.text + (worldSeed.name ? ' (' + worldSeed.name + ')' : '');
      wfSeed.title = label;
      wfSeed.setAttribute('aria-label', label);
    } else {
      wfSeed.title = '';
      wfSeed.removeAttribute('aria-label');
    }
  }
  function refreshWorldSeed() {
    if (!WORLDS_UI || !wfSeed) return;
    const id = cartId, gen = ++worldSeedGen;
    if (!savesReady || id === PREVIEW_ID || typeof WF.readSeed !== 'function') { applyWorldSeed(null); return; }
    const slots = slotsOf(id), fallback = WF.readSeed(null, slots, id);
    if (typeof indexedDB === 'undefined') { applyWorldSeed(fallback); return; }
    blobOpen().then(function (db) {
      if (!db || gen !== worldSeedGen || cartId !== id) return null;
      return blobReadSlot(db, id, 4);
    }).then(function (r) {
      if (gen !== worldSeedGen || cartId !== id) return;
      applyWorldSeed(WF.readSeed(r && r.best ? r.best.bytes : null, slots, id));
    }, function () {
      if (gen === worldSeedGen && cartId === id) applyWorldSeed(fallback);
    });
  }
  const later = function (ms) { return new Promise(function (ok) { setTimeout(ok, ms); }); };
  const worldsIdle = function () { return blobBusy === 0 && (!regionDriver || regionDriver.idle()); };
  // what the cart holds for the store goes there now. Ten seconds at the most: a cart that never rests is no reason to wait, the store holds one moment of it at any time
  async function worldsSettle() {
    for (let i = 0; i < 100; i++) {
      regionFlush();
      if (M && !crashed) safe(function () { blobPoll(true); });
      if (worldsIdle() && !(regionDriver && regionDriver.busy())) return;
      await later(100);
    }
  }
  async function worldsOf(id) {
    const db = await blobOpen();
    if (!db) throw new Error('this browser keeps no data for this page');
    const base = blobKeyBase(id), range = IDBKeyRange.bound(base, base + '\uffff');
    const what = await WF.collect(db, base, range);
    // a region whose last write the browser dropped with the page lies in the journal (region_store.js) until its land is seen again
    const st = new RS0.RegionStore(null, base, store.ls());
    worldsJournal(base).forEach(function (k) {
      const m = /^(-?\d+):(-?\d+):(-?\d+)$/.exec(k.slice(st.jns.length)), j = m && st.jget(m[1], +m[2], +m[3]);
      if (!j) return;
      const r = what.regions.find(function (x) { return x.world === m[1] && x.rx === +m[2] && x.rz === +m[3]; });
      if (!r) what.regions.push({ world: m[1], rx: +m[2], rz: +m[3], counter: j.counter, bytes: j.bytes });
      else if (j.counter > r.counter) r.bytes = j.bytes;
    });
    return { db: db, base: base, range: range, what: what, any: what.blobs.length + what.regions.length > 0 };
  }
  function worldsJournal(base) {
    const ls = store.ls(), out = [];
    try { for (let i = 0; ls && i < ls.length; i++) { const k = ls.key(i); if (k && k.indexOf(base + 'regj:') === 0) out.push(k); } } catch (e) { /* no storage */ }
    return out;
  }
  function worldsDownload(id, w) {
    const c = cartById(id), row = saveDescriptor(c);
    row.slots = slotsOf(id);
    const name = WF.fileName(id, new Date()), url = URL.createObjectURL(new Blob(WF.build(row, w.what, new Date().toISOString()), { type: 'text/plain' }));
    const a = document.createElement('a');
    a.href = url; a.download = name; a.hidden = true;
    document.body.appendChild(a); a.click(); a.remove();
    setTimeout(function () { URL.revokeObjectURL(url); }, 60000);
    return name;
  }
  async function exportWorlds() {
    const id = cartId, t = titleOf(id);
    wf.exp.disabled = wf.imp.disabled = true;
    try {
      await worldsSettle();
      const w = await worldsOf(id);
      if (!w.any) { say('Nothing to export: ' + t + ' keeps no worlds in this browser at this address.'); return; }
      const name = worldsDownload(id, w);
      say('Exporting the worlds of ' + t + ' as ' + name + '; check your downloads.' + (w.what.bad ? ' ' + w.what.bad + ' damaged ' + (w.what.bad === 1 ? 'piece is' : 'pieces are') + ' not in it.' : ''));
      addLog('saves: exported the worlds of ' + t + ' as ' + name, 'ok');
    } catch (e) { say('Could not export the worlds of ' + t + ': ' + String((e && e.message) || e) + '.'); }
    finally { wf.exp.disabled = wf.imp.disabled = false; }
  }
  function fileLwdStatus(f) {
    const rec = f && Array.isArray(f.blobs) ? f.blobs.find(function (b) { return b.slot === 4; }) : null;
    if (!rec || !rec.bytes || rec.bytes.length < 8) return 'none';
    const dv = new DataView(rec.bytes.buffer, rec.bytes.byteOffset, rec.bytes.byteLength);
    if (dv.getInt32(0, true) !== 0x3144574C) return 'other';
    return dv.getInt32(4, true) > 1 ? 'newer' : 'v1';
  }
  function worldMeta(w) {
    const bits = [];
    if (w.isHome) bits.push('home');
    if (w.seed < 0) bits.push('not started');
    else {
      const seedLabel = w.text && w.text !== String(w.seed) ? w.text + ' (' + w.seed + ')' : String(w.seed);
      bits.push('seed ' + seedLabel);
    }
    bits.push('land ' + (w.ver > 100 ? w.ver % 100 : w.ver));          // (100 more: the game's stores lie in the land, which older versions of it must not write)
    if (w.day > 0) bits.push('day ' + w.day);
    return bits.join(', ');
  }
  // worlds that do not fit are refused before anything is asked, downloaded or changed
  function tooLarge(f, name) {
    const why = WF.replaceProblem(f);
    if (why) { closeAsk(false); say('Could not import ' + name + ': ' + why + '. Nothing changed.'); }
    return !!why;
  }
  function openWorldReplaceAsk(id, f, name, any, when) {
    const t = titleOf(id);
    if (tooLarge(f, name)) return;
    openAsk('Import the worlds of ' + t + (when ? ' saved on ' + when : '') + '? ' + (any ? 'They take the place of every world ' + t + ' keeps in this browser; the ones here go to a file first (check your downloads). ' : '') +
      t + ' restarts with them. Close any other tab of this page first, or it may write its old worlds back.', null, false, any ? 'Replace' : 'Import', function () { takeWorlds(id, f, name); }, wf.imp);
  }
  function openWorldPick(id, f, worlds, name, any, when) {
    closeAsk(false);
    resetAskOne();
    const t = titleOf(id);
    sv.askText.textContent = 'Import from ' + name + ' for ' + t + (when ? ' (saved on ' + when + ')' : '') + '. ' +
      'Pick one world to add without replacing existing worlds, or ' + (any ? 'replace all worlds here.' : 'import all worlds in the file.');
    sv.askList.textContent = '';
    sv.askList.hidden = false;
    sv.askList.classList.add('saves-worlds');
    let chosen = null;
    const radios = [];
    worlds.forEach(function (w) {
      const li = document.createElement('li'), lab = document.createElement('label'), rb = document.createElement('input'), sm = document.createElement('small');
      const canMerge = w.seed >= 0;
      rb.type = 'radio';
      rb.name = 'worldImportPick';
      rb.value = String(w.id);
      rb.disabled = !canMerge;
      if (!canMerge) li.className = 'is-disabled';
      if (canMerge && chosen === null) { rb.checked = true; chosen = w.id; }
      rb.addEventListener('change', function () {
        if (rb.checked) { chosen = w.id; svAskOne.disabled = false; }
      });
      sm.textContent = ' - ' + worldMeta(w);
      lab.appendChild(rb);
      lab.appendChild(document.createTextNode(w.name));
      lab.appendChild(sm);
      li.appendChild(lab);
      sv.askList.appendChild(li);
      radios.push(rb);
    });
    svAskOne.textContent = 'Import one world';
    svAskOne.hidden = false;
    svAskOne.disabled = chosen === null;
    sv.askYes.textContent = any ? 'Replace all worlds' : 'Import all worlds';
    sv.askYes.disabled = false;
    savesAsk = {
      one: function () {
        if (chosen === null) { say('Nothing changed: pick a started world to import.'); return; }
        mergeOneWorld(id, f, chosen, name, worlds);
      },
      yes: function () {
        if (any) openWorldReplaceAsk(id, f, name, any, when);
        else takeWorlds(id, f, name);
      },
      back: wf.imp
    };
    sv.panel.open = true;
    sv.ask.hidden = false;
    const focusTarget = radios.find(function (rb) { return rb.checked; }) || sv.askNo;
    try { focusTarget.focus(); } catch (e) { /* ignore */ }
  }
  async function mergeOneWorld(id, f, worldId, name, worlds) {
    const t = titleOf(id);
    const picked = worlds.find(function (w) { return w.id === worldId; });
    const wName = picked ? picked.name : 'world';
    let done = false;
    wf.exp.disabled = wf.imp.disabled = true;
    say('Importing ' + wName + ' into ' + t + '.');
    try {
      await worldsSettle();
      if (cartId !== id) { say('Nothing changed: the game changed while the worlds were being stored.'); return; }
      worldsHold = true;
      for (let i = 0; i < 100 && !worldsIdle(); i++) await later(100);
      if (!worldsIdle()) throw new Error('the store does not answer');
      const db = await blobOpen();
      if (!db) throw new Error('this browser keeps no data for this page');
      const base = blobKeyBase(id), range = IDBKeyRange.bound(base, base + '\uffff');
      const plan = await WF.merge(db, base, range, f, worldId);
      done = true;
      lsDropGame(id, plan && plan.blob ? [4, plan.blob.slot] : [4]);           // (the world list and the new world's slot were written above every number the store held)
      if (regionDriver) { regionDriver.release(); regionDriver = null; }
      crashed = true; worldsHold = false;
      await reboot(false, 'imported a world');
      const note = plan && plan.replacedHome ? ' as HOME' : '';
      say('Imported ' + wName + ' from ' + name + note + '. Existing worlds were kept. ' + t + ' restarted with it.');
      addLog('saves: imported world ' + wName + ' from ' + name + (plan ? ' (id ' + plan.worldId + ', slot ' + plan.newSlot + ')' : ''), 'ok');
    } catch (e) {
      worldsHold = false;
      say(done ? 'Imported ' + wName + ' into ' + t + '; reload the page to play it.' : 'Could not import ' + name + ': ' + String((e && e.message) || e) + '. Nothing changed.');
    } finally {
      wf.exp.disabled = wf.imp.disabled = false;
    }
    refreshSavesUi();
  }
  async function importWorlds(text, name) {
    const id = cartId, r = WF.read(text);
    if (!r.ok) { say('Could not import ' + name + ': ' + r.error + '.'); return; }
    const f = r.file;
    if (!SF.matchCart({ id: f.id, origin: f.origin, slug: f.slug }, saveDescriptor(cartById(id)))) { say(name + ' holds the worlds of ' + f.title + '. Open that game, then import the file there.'); return; }
    let any = false;
    try { any = (await worldsOf(id)).any; } catch (e) { say('Could not import ' + name + ': ' + String((e && e.message) || e) + '.'); return; }
    if (cartId !== id) return;
    const when = SF.stamp(f.saved);
    const worlds = typeof WF.listWorlds === 'function' ? WF.listWorlds(f) : [];
    if (worlds.length === 0 && fileLwdStatus(f) === 'newer') {
      say('Could not import ' + name + ': its world list was made by a newer version.');
      return;
    }
    if (worlds.length >= 1 && typeof WF.merge === 'function' && svAskOne) {
      openWorldPick(id, f, worlds, name, any, when);
      return;
    }
    openWorldReplaceAsk(id, f, name, any, when);
  }
  async function takeWorlds(id, f, name) {
    const t = titleOf(id);
    let kept = '', done = false;
    if (tooLarge(f, name)) return;
    say('Importing the worlds of ' + t + '.');
    try {
      await worldsSettle();
      if (cartId !== id) { say('Nothing changed: the game changed while the worlds were being stored.'); return; }
      worldsHold = true;
      for (let i = 0; i < 100 && !worldsIdle(); i++) await later(100);      // (writes that are on their way end first: none may land on the new worlds)
      if (!worldsIdle()) throw new Error('the store does not answer');
      const w = await worldsOf(id);
      if (w.any) kept = worldsDownload(id, w);
      await WF.replace(w.db, w.base, w.range, f);
      done = true;
      lsDropGame(id);                                                          // (the worlds of the file count from 1: no entry of the old worlds may come over them)
      worldsJournal(w.base).forEach(function (k) { store.del(k); });
      store.set(keySaves(id), JSON.stringify(SF.clean(f.slots)));
      store.set(keyStamp(id), newStamp());
      if (regionDriver) { regionDriver.release(); regionDriver = null; }
      crashed = true; worldsHold = false;                                     // (the console that ran the old worlds is thrown away whole, as after a crash: nothing of it is stored)
      await reboot(false, 'imported the worlds');
      say('Imported the worlds of ' + t + ' from ' + name + '. ' + t + ' restarted with them.' + (kept ? ' The ones from before are in ' + kept + '.' : ''));
      addLog('saves: imported the worlds of ' + t + ' from ' + name, 'ok');
    } catch (e) {
      worldsHold = false;
      say(done ? 'The worlds of ' + t + ' are in this browser; reload the page to play them.' : 'Could not import ' + name + ': ' + String((e && e.message) || e) + '. Nothing changed.');
    }
    refreshSavesUi();
  }
  if (WORLDS_UI) {
    wf.exp.addEventListener('click', exportWorlds);
    wf.imp.addEventListener('click', function () { wf.file.value = ''; wf.file.click(); });
    if (wfSeed) {
      wfSeed.addEventListener('click', function () {
        if (!worldSeed) return;
        const text = worldSeed.text, name = worldSeed.name;
        copyOut(wfSeed, 'Copy seed', text, textCopyFallback(text), 'Copy seed');
        say('Seed of ' + name + ': ' + text + '.');
      });
      sv.panel.addEventListener('toggle', function () { if (sv.panel.open) refreshWorldSeed(); });
    }
    wf.file.addEventListener('change', function () {
      const f = wf.file.files && wf.file.files[0];
      if (!f) return;
      const name = String(f.name || 'the file').slice(0, 80);
      if (f.size > WF.MAX_CHARS) { say('Could not import ' + name + ': ' + WF.TOO_BIG + '.'); return; }
      f.text().then(function (text) { return importWorlds(text, name); }, function () { say('Could not import ' + name + ': the browser could not read it.'); });
    });
  }

  // ---- persistent storage (feature-detected; persist() only from the button's click) ----
  function initKeep() {
    if (!SAVES_UI) return;
    sv.keep.hidden = true;
    const st = navigator.storage;
    if (savesDead || !savesDurable() || !st || typeof st.persist !== 'function' || typeof st.persisted !== 'function') return;
    try {
      st.persisted().then(function (p) {
        sv.keepText.textContent = p ? "This browser has agreed not to clear this page's data when space runs low."
          : "Browsers may clear a page's data when space runs low.";
        sv.keepBtn.hidden = !!p; sv.keep.hidden = false;
      }, function () { /* stays hidden */ });
    } catch (e) { /* stays hidden */ }
  }

  // Test hook for the browser checks (RC 5.5): a background tab is hidden, so the frame loop never ticks it. Runs up to n
  // ticks with these buttons through the frame loop's own path (safe, afterCall, trap and idle handling), ignoring pause
  // and page visibility. Returns the ticks run.
  // The cart's 16 colours (plan_CART_PALETTES 3.1). ec_palette_glow is feature-tested: an old cached module has none and gets the
  // console palette's glow. A new build id or a frame counter that went back means a cold start (launch, Reset, reboot, return to
  // the launcher): the colours then snap instead of fading in with Calm on.
  let palBuild = -1, palReset = -1, palFrame = 0;
  function glowBytes() { return M && typeof M._ec_palette_glow === 'function' ? M.HEAPU8.slice(M._ec_palette_glow(), M._ec_palette_glow() + 32) : null; }
  // The console's 16 colours (RGB), and what the page does while a game shows others: the swatches of the sprite and tilemap editors, the
  // docs' palette widget and the colour chips use .pal-N / .sw-N, which read --pal-N (and --palfg-N, the text on it) from the page root.
  const CONSOLE_RGB = [0x0b0e14, 0x151b27, 0x212a3a, 0x323e53, 0x4b5a70, 0x71819a, 0xa5b2c4, 0xdde5ee, 0x3e1316, 0x8e1d19, 0xd4401c, 0xf47b1b,
    0xffb53d, 0xffe38b, 0xfff8e7, 0x4b9bc9];
  let palShownKey = '', palIsConsole = true;
  function shownRgb() {
    if (!M || typeof M._ec_palette_rgba !== 'function') return null;
    const p = M._ec_palette_rgba(), o = [];
    for (let i = 0; i < 16; i++) o.push((M.HEAPU8[p + i * 4] << 16) | (M.HEAPU8[p + i * 4 + 1] << 8) | M.HEAPU8[p + i * 4 + 2]);
    return o;
  }
  function paletteIsConsole() { const c = shownRgb(); return !c || c.every(function (v, i) { return v === CONSOLE_RGB[i]; }); }
  function applyPaletteVars() {
    const c = shownRgb();
    if (!c) return;
    const key = c.join(',');
    if (key === palShownKey) return;
    palShownKey = key; palIsConsole = c.every(function (v, i) { return v === CONSOLE_RGB[i]; });
    const st = document.documentElement.style;
    for (let i = 0; i < 16; i++) {
      if (palIsConsole) { st.removeProperty('--pal-' + i); st.removeProperty('--palfg-' + i); continue; }
      const r = c[i] >> 16, g = (c[i] >> 8) & 255, b = c[i] & 255;
      st.setProperty('--pal-' + i, 'rgb(' + r + ',' + g + ',' + b + ')');
      st.setProperty('--palfg-' + i, (r * 299 + g * 587 + b * 114) / 1000 > 140 ? 'rgba(0,0,0,.8)' : 'rgba(255,255,255,.85)');
    }
    try { if (window.EP && EP.SpriteUI && EP.SpriteUI.refreshPalette) EP.SpriteUI.refreshPalette(); } catch (e) { /* the panel is not built */ }
    try { const tm = tilemapHook && tilemapHook.ui(); if (tm && tm.refreshPalette) tm.refreshPalette(); } catch (e) { /* the panel is not built */ }
    try { if (docsUi && docsUi.refreshPalette) docsUi.refreshPalette(); } catch (e) { /* the panel is not built */ }
  }
  function syncPalette() {
    if (!M || !renderer || typeof M._ec_palette_rgba !== 'function') return;
    applyPaletteVars();
    const p = M._ec_palette_rgba();
    const bid = M._ec_stat(10), rn = M._ec_stat(9), fr = M._ec_stat(0);
    const snap = bid !== palBuild || rn !== palReset || fr < palFrame;
    palBuild = bid; palReset = rn; palFrame = fr;
    renderer.syncPalette(M.HEAPU8.subarray(p, p + 64), glowBytes(), snap);
  }
  function hasTickEx() { return !!M && typeof M._ec_tick_ex === 'function'; }
  function tickCore(bits, axes) {   // _ec_tick_ex when the loaded module has it (an old cached module keeps _ec_tick)
    const ax = axes || [0, 0, 0, 0];
    if (typeof M._ec_set_pad_caps === 'function') M._ec_set_pad_caps(webPadCaps());
    return hasTickEx() ? M._ec_tick_ex(bits & 0xFFFFF, ax[0] | 0, ax[1] | 0, ax[2] | 0, ax[3] | 0) : M._ec_tick(bits & 255);
  }
  function stepTicks(bits, n, axes) {
    const want = Math.max(1, Math.min(100000, (n | 0) || 1));
    let k = 0;
    while (k < want && M && loaded && !trapped && !idle && !crashed) {
      const rc = safe(function () { return tickCore(bits, axes); });
      if (rc === ABORT) break;
      k++;
      afterCall(true);
      if (consumePendingLaunch()) break;
      if (rc === 1) { onTrap(); break; }
      if (rc === 2) { idle = true; refreshChip(); break; }
    }
    return k;
  }

  if (SAVES_UI) {
    sv.askNo.addEventListener('click', function () { closeAsk(true); });
    if (svAskOne) {
      svAskOne.addEventListener('click', function () {
        const a = savesAsk; if (!a || typeof a.one !== 'function') return;
        savesAsk = null; sv.ask.hidden = true; resetAskOne();
        a.one();
        const f = shown(a.back) ? a.back : sv.exp;
        try { f.focus(); } catch (e) { /* ignore */ }
      });
    }
    sv.askYes.addEventListener('click', function () {
      const a = savesAsk; if (!a) return;
      savesAsk = null; sv.ask.hidden = true; resetAskOne();
      a.yes();
      const f = shown(a.back) ? a.back : sv.exp;
      try { f.focus(); } catch (e) { /* ignore */ }
    });
    document.addEventListener('keydown', function (e) {
      if (e.key === 'Escape' && savesAsk && sv.panel.contains(document.activeElement)) closeAsk(true);
    });
    sv.panel.addEventListener('toggle', function () { if (sv.panel.open) refreshSavesUi(); else closeAsk(true); });

    sv.exp.addEventListener('click', function () {
      const out = savesText();
      if (!out.ids.length) { say('Nothing to export: no game has saved anything in this browser at this address.'); return; }
      const name = SF.fileName(new Date());
      try {
        const url = URL.createObjectURL(new Blob([out.text], { type: 'application/json' }));
        const a = document.createElement('a');
        a.href = url; a.download = name; a.hidden = true;
        document.body.appendChild(a); a.click(); a.remove();
        setTimeout(function () { URL.revokeObjectURL(url); }, 60000);   // phones may ask before saving: keep the URL a while
      } catch (e) { say('Could not export here: ' + String((e && e.message) || e) + '. Use Copy save text below instead.'); return; }
      let framed = false;
      try { framed = window.top !== window.self; } catch (e) { framed = true; }
      say('Exporting ' + SF.joinAnd(out.titles) + ' as ' + name + '; check your downloads.' +
        (framed ? ' If nothing downloads, this framed copy of the page may block downloads: use Copy save text below.' : ''));
      addLog('saves: exported ' + out.titles.join(', ') + ' as ' + name, 'ok');
    });

    sv.imp.addEventListener('click', function () { sv.file.value = ''; sv.file.click(); });
    sv.file.addEventListener('change', function () {
      const f = sv.file.files && sv.file.files[0];
      if (!f) return;
      const name = String(f.name || 'the file').slice(0, 80);
      if (f.size > SF.MAX_CHARS) { say('Could not import ' + name + ': ' + SF.TOO_BIG + '.'); return; }   // checked before reading
      const reading = typeof f.text === 'function' ? f.text() : new Promise(function (ok, no) {
        const r = new FileReader();
        r.onload = function () { ok(String(r.result)); }; r.onerror = function () { no(r.error); };
        r.readAsText(f);
      });
      reading.then(function (text) { importSaves(text, name, sv.imp); },
        function () { say('Could not import ' + name + ': the browser could not read it.'); });
    });

    sv.copyText.addEventListener('click', function () {
      const out = savesText();
      if (!out.ids.length) { say('Nothing to copy: no game has saved anything in this browser at this address.'); return; }
      sv.text.open = true;
      sv.textArea.value = out.text;
      const done = function () {
        say('Copied the save text for ' + SF.joinAnd(out.titles) + '. Paste it into Import pasted text at the other address.');
        addLog('saves: copied the save text for ' + out.titles.join(', '), 'ok');
      };
      const fallback = function () {
        try { sv.textArea.focus(); sv.textArea.select(); if (document.execCommand('copy')) { done(); return; } } catch (e) { /* below */ }
        say('The save text is selected in the box: copy it yourself (Ctrl+C or Cmd+C, or long-press on a phone).');
      };
      try {
        if (navigator.clipboard && navigator.clipboard.writeText) navigator.clipboard.writeText(out.text).then(done, fallback);
        else fallback();
      } catch (e) { fallback(); }
    });
    sv.pasteText.addEventListener('click', function () {
      const t = sv.textArea.value;
      if (!t.trim()) { say('Paste save text into the box first.'); try { sv.textArea.focus(); } catch (e) { /* ignore */ } return; }
      importSaves(t, 'the pasted text', sv.pasteText);
    });

    sv.clear.addEventListener('click', function () {
      const id = cartId, t = titleOf(id);
      if (!slotsOf(id).length) { say('Nothing to clear: ' + t + ' has no saves here.'); return; }
      openAsk('Clear the saves for ' + t + ' in this browser? ' + t + ' restarts with nothing saved, and play since its last save is lost. ' +
        (id === PREVIEW_ID ? '' : 'Put back previous saves undoes this. ') + 'Close or reload any other tab of this page first.', null, false, 'Clear', function () {
        const res = applySaves([{ id: id, slots: [] }], 'clear');
        say('Cleared the saves for ' + t + '.' + (res.restarted ? ' ' + t + ' restarted with nothing saved.' : restartNote(res)));
        addLog('saves: cleared ' + t, 'ok');
      }, sv.clear);
    });

    sv.prev.addEventListener('click', function () {
      const pf = prevFile();
      if (!pf) { refreshSavesUi(); return; }
      const p = SF.plan(pf, saveCatalog(), slotsOf);
      if (!p.rows.length) { say('Nothing to put back: the saves here already match the previous saves.'); return; }
      const when = SF.stamp(pf.saved);
      openAsk('Put back the saves from before ' + changeWords(pf.change) + (when ? ' on ' + when : '') + '? ' +
        'What they replace becomes the previous saves, so you can swap back.', p.rows, false, 'Put back', function (rows) {
        const res = applySaves(rows, 'put-back');
        const titles = rows.map(function (x) { return x.title; });
        say('Put back the previous saves of ' + SF.joinAnd(titles) + '.' + restartNote(res));
        addLog('saves: put back ' + titles.join(', '), 'ok');
      }, sv.prev);
    });

    sv.keepBtn.addEventListener('click', function () {
      const no = function () { sv.keepBtn.disabled = false; sv.keepText.textContent = 'This browser cannot be asked here.'; sv.keepBtn.hidden = true; };
      sv.keepBtn.disabled = true;
      sv.keepText.textContent = 'Asking the browser...';
      try {
        navigator.storage.persist().then(function (ok) {
          sv.keepBtn.disabled = false;
          sv.keepText.textContent = ok ? "Done: this browser agreed not to clear this page's data when space runs low. Clearing site data still removes it."
            : 'Not granted. Export a save file now and then.';
          sv.keepBtn.hidden = true;
        }, no);
      } catch (e) { no(); }
    });
  }

  // ---- log panel ----------------------------------------------------------------------------------------
  let logN = 0;
  // ---- log hold: begin ----
  function makeLogHold(ul, doc, win, maxRows, holdMax, onTrim) {
    var down = false, hover = false, focused = false;
    var downRow = null, hoverRow = null, focusRow = null, pendingRow = null, pendingTimer = 0;
    function isLink(t) { return !!(t && t.closest && t.closest('button.link')); }
    function rowOf(t) { return (t && t.closest && t.closest('li')) || null; }
    function held() { return down || hover || focused; }
    function isProtected(row) {
      if (!row) return false;
      return row === downRow || row === hoverRow || row === focusRow || row === pendingRow;
    }
    function atBottom() { return ul.scrollTop + ul.clientHeight >= ul.scrollHeight - 8; }
    function trimTo(limit, preserve) {
      var prevTop = ul.scrollTop, dropped = 0, before = ul.children.length;
      var idx = 0, seenHeld = false;
      while (ul.children.length > limit && idx < ul.children.length) {
        var cur = ul.children[idx];
        if (!cur) break;
        if (isProtected(cur)) {
          seenHeld = true;
          idx++;
          continue;
        }
        if (preserve && !seenHeld) dropped += cur.offsetHeight || 0;
        ul.removeChild(cur);
      }
      if (preserve && dropped > 0) ul.scrollTop = Math.max(0, prevTop - dropped);
      if (onTrim && ul.children.length !== before) onTrim(ul.children.length);
    }
    function cancelPendingTimer() {
      var ct = (win && win.clearTimeout) || (typeof clearTimeout === 'function' ? clearTimeout : null);
      if (pendingTimer && ct) ct(pendingTimer);
      pendingTimer = 0;
    }
    function clearPending() {
      cancelPendingTimer();
      if (!pendingRow) return;
      pendingRow = null;
      release();
    }
    function inTrimPrefix(row) {
      var dropCount = ul.children.length - maxRows;
      if (dropCount <= 0 || !row) return false;
      for (var i = 0; i < dropCount && i < ul.children.length; i++) {
        if (ul.children[i] === row) return true;
      }
      return false;
    }
    function trim(wasBottom) {
      var isHeld = held() || !!pendingRow;
      var limit = isHeld ? holdMax : maxRows;
      var stick = !isHeld && wasBottom;
      trimTo(limit, !stick);
      return stick;
    }
    function release() {
      if (held() || pendingRow) return;
      trimTo(maxRows, !atBottom());
    }
    function endDown(keepForClick) {
      if (!down) return;
      down = false;
      var row = downRow;
      downRow = null;
      if (keepForClick && inTrimPrefix(row)) {
        // Keep a just-released row connected until its click event dispatches (e.g. touch).
        cancelPendingTimer();
        pendingRow = row;
        var st = (win && win.setTimeout) || (typeof setTimeout === 'function' ? setTimeout : null);
        if (st) pendingTimer = st(clearPending, 120);
      }
      release();
    }
    ul.addEventListener('pointerdown', function (e) {
      if (isLink(e.target) || (ul.querySelector && ul.querySelector('button.link'))) {
        down = true;
        downRow = isLink(e.target) ? rowOf(e.target) : null;
      }
    });
    ul.addEventListener('pointerover', function (e) {
      if (isLink(e.target)) { hover = true; hoverRow = rowOf(e.target); }
    });
    ul.addEventListener('pointerout', function (e) {
      if (!isLink(e.target)) return;
      if (isLink(e.relatedTarget)) { hoverRow = rowOf(e.relatedTarget); return; }
      hover = false;
      hoverRow = null;
      release();
    });
    ul.addEventListener('focusin', function (e) {
      if (isLink(e.target)) { focused = true; focusRow = rowOf(e.target); }
    });
    ul.addEventListener('focusout', function (e) {
      if (!isLink(e.target)) return;
      if (isLink(e.relatedTarget)) { focusRow = rowOf(e.relatedTarget); return; }
      focused = false;
      focusRow = null;
      release();
    });
    ul.addEventListener('click', function () {
      if (pendingRow) clearPending();
    });
    function onUp() { endDown(true); }
    function onCancel() { endDown(false); }
    function onBlur() {
      down = false; hover = false; focused = false;
      downRow = null; hoverRow = null; focusRow = null;
      cancelPendingTimer();
      pendingRow = null;
      release();
    }
    if (win) {
      win.addEventListener('pointerup', onUp);
      win.addEventListener('pointercancel', onCancel);
      win.addEventListener('blur', onBlur);
    } else if (doc) {
      doc.addEventListener('pointerup', onUp);
      doc.addEventListener('pointercancel', onCancel);
    }
    return {
      held: held,
      atBottom: atBottom,
      trim: trim,
      reset: function () {
        down = false; hover = false; focused = false;
        downRow = null; hoverRow = null; focusRow = null;
        cancelPendingTimer();
        pendingRow = null;
      }
    };
  }
  // ---- log hold: end ----
  const logHold = makeLogHold(el.logList, document, window, 200, 600, function (n) {
    logN = n;
    logCounted();
  });
  function logCounted() { el.logCount.textContent = logN === 1 ? '1 line' : logN + ' lines'; }
  // the mark on the Log tab: how many errors the code has, or that the Log got an error nobody has looked at
  let logUnread = false;                 // true, or 'code': nothing but mistakes in the code, and these go when they are put right
  function logShown() { return !!el.logPanel && !!el.logPanel.open; }
  function markLog() {
    if (!workspace) return;
    const t = errCount > 0 ? (errCount > 99 ? '99+' : String(errCount)) : logUnread ? '!' : '';
    workspace.mark('log', t, errCount > 0 ? 'Log, ' + (errCount === 1 ? '1 error' : errCount + ' errors') : logUnread ? 'Log, something went wrong' : '');
  }
  function addLog(text, cls, line, col, path, msg) {
    const li = document.createElement('li');
    if (cls) li.className = cls;
    const t = document.createElement('span'); t.textContent = text; li.appendChild(t);
    if (line > 0) {
      const b = document.createElement('button'); b.type = 'button'; b.className = 'link';
      b.textContent = placeText(path, line);
      b.addEventListener('click', function () { openAt(path, line, col, msg); });
      li.appendChild(document.createTextNode(' ')); li.appendChild(b);
    }
    const ul = el.logList;
    const wasBottom = logHold.atBottom();
    ul.appendChild(li); logN++;
    const stick = logHold.trim(wasBottom);
    logN = ul.children.length;
    logCounted();
    if (cls === 'err' && !logShown()) { logUnread = true; markLog(); }
    if (stick) ul.scrollTop = ul.scrollHeight;
  }

  // many lines in one drain: keep only the last 200, touch the layout once
  function addLogBatch(lines, cls) {
    if (lines.length > 200) lines = lines.slice(lines.length - 200);
    if (!lines.length) return;
    const ul = el.logList;
    const wasBottom = logHold.atBottom();
    const frag = document.createDocumentFragment();
    lines.forEach(function (text) {
      const li = document.createElement('li');
      if (cls) li.className = cls;
      const t = document.createElement('span'); t.textContent = text; li.appendChild(t);
      frag.appendChild(li);
    });
    ul.appendChild(frag);
    const stick = logHold.trim(wasBottom);
    logN = ul.children.length;
    logCounted();
    if (stick) ul.scrollTop = ul.scrollHeight;
  }

  // a Log line with one action button
  function addLogAction(text, cls, label, fn) {
    addLog(text, cls);
    const li = el.logList.lastElementChild;
    if (!li) return null;
    const b = document.createElement('button'); b.type = 'button'; b.className = 'link'; b.textContent = label;
    b.addEventListener('click', fn);
    li.appendChild(document.createTextNode(' ')); li.appendChild(b);
    return b;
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
    const word = { STOPPED: 'The console stopped', TRAP: 'Stopped', ERRORS: errCount === 1 ? '1 error' : errCount + ' errors', PAUSED: 'Paused', IDLE: loaded ? 'Standing still' : 'Starting', LIVE: 'Running' }[label];
    el.chip.dataset.state = label;
    el.chip.textContent = word;
    el.chip.className = 'chip ' + cls;
    if (phone) phone.status(errCount, word);
    let ls = crashed ? 'off' : trapped ? 'trap' : (!loaded || idle) ? 'off' : paused ? 'pause' : 'running';
    if (trapped && !loaded && !crashed) ls = 'trap';
    el.led.className = 'led st-' + ls + (errCount > 0 && !trapped && !paused && !crashed && loaded ? ' has-errors' : '');
    el.pause.hidden = !(paused && !trapped && loaded);
    if (el.run.getAttribute('aria-label') !== (paused ? 'Play' : 'Pause')) {
      el.run.setAttribute('aria-label', paused ? 'Play' : 'Pause'); el.run.title = paused ? 'Play' : 'Pause';
      el.run.querySelector('.lbl').textContent = paused ? 'Play' : 'Pause';
      EP.Ui.setIcon(el.run, paused ? 'play' : 'pause');
    }
    markLog();
  }
  let insertNote = null;                   // { text, value }: what an Insert says about its check, kept in the status line until the text is edited
  // the game runs and there is nothing to say: the line says only what the chip says (the numbers are in the Log)
  function setQuiet() { setStatus([]); }
  // parts: array of strings or { link, line, col }
  function setStatus(parts) {
    const s = el.status;
    s.textContent = '';
    if (insertNote && editor.textarea.value !== insertNote.value) insertNote = null;
    const noted = !!insertNote;
    s.classList.toggle('with-note', noted);
    if (noted) { parts = parts.slice(); parts.push(insertNote.text); }
    if (usingJS && M && parts.length && !parts.some(function (q) { return typeof q === 'string' && q.indexOf('pure-JS') >= 0; })) {
      parts = parts.slice(); parts.push(' (the slow console of this browser)');
    }
    parts.forEach(function (p) {
      if (typeof p === 'string') { s.appendChild(document.createTextNode(p)); return; }
      if (p.help) { const t = document.createElement('span'); t.className = 'st-help'; t.textContent = p.help; s.appendChild(document.createTextNode(' ')); s.appendChild(t); return; }
      const b = document.createElement('button'); b.type = 'button'; b.className = 'link';
      b.textContent = p.link;
      b.addEventListener('click', function () { if (p.fn) p.fn(); else openAt(p.path, p.line, p.col); });
      s.appendChild(b);
    });
  }

  // ---- the files of the open cart ------------------------------------------------------------------------
  const bufKey = function (path) { return cartId + '\n' + path; };
  function cartOrig() { return origOf(cartById(cartId)); }
  // the files of the open cart's original as { path: text }, or null for a cart that has none
  function origFilesNow() {
    const c = cartById(cartId);
    if (!hasOriginal(c)) return null;
    if (c.origFiles) return c.origFiles;
    const o = {}; o[EP.CartFiles.ENTRY] = c.orig;
    return o;
  }
  // the original text of the file on screen, undefined for a file the original does not have
  function originalOfActive() {
    const o = origFilesNow();
    return o !== null && Object.prototype.hasOwnProperty.call(o, session.active) ? o[session.active] : undefined;
  }
  // whether the project on screen is the original, file for file
  function isOriginalNow() {
    const o = origFilesNow();
    return o !== null && session.order.length === Object.keys(o).length && session.order.every(function (p) { return Object.prototype.hasOwnProperty.call(o, p) && textOf(p) === o[p]; });
  }
  function multi() { return session.order.length > 1; }
  function textOf(path) { return path === session.active && editor ? editor.getValue() : session.texts[path]; }
  function currentProject() {
    const files = {};
    session.order.forEach(function (p) { files[p] = textOf(p); });
    return { id: cartId, entry: session.entry, files: files };
  }
  function saveView() {
    const v = editor.getView();
    session.view[session.active] = { sel: [v.start, v.end], scroll: [v.scrollLeft, v.scrollTop] };
  }
  function viewOf(path) {
    const v = session.view[path];
    return v ? { start: v.sel[0], end: v.sel[1], scrollLeft: v.scroll[0], scrollTop: v.scroll[1] } : undefined;
  }
  function manifestNow() {
    saveView();
    return { entry: session.entry, files: session.order.slice(), tabs: session.tabs.slice(), active: session.active, view: session.view };
  }
  // tabs, the active tab, caret and scroll: only a project of several files keeps them
  function persistView() {
    clearTimeout(viewTimer);
    if (!cartReady || !editor || !multi()) return;
    if (!persistDraft() || twins.gone() || !multi()) return;   // the list names what another window added and not what it removed
    cartStore.writeManifest(cartId, manifestNow(), cartOrig());
  }
  let viewTimer = 0;
  function scheduleView() {
    if (!multi()) return;
    clearTimeout(viewTimer);
    viewTimer = setTimeout(persistView, 800);
  }
  let fileUi = null, fileHost = null;
  function refreshFiles() {
    if (!fileUi) return;
    fileHost.hidden = false;
    fileHost.classList.toggle('ft-single', session.tabs.length < 2);     // the phone editor sheet spends no row on one file: its name stands in the head
    if (phone) phone.headTitle(session.active, session.tabs.length < 2 ? '' : el.gameTitle.textContent);
    const reach = multi() ? EP.CartBundle.bundle(currentProject()).included : [session.entry];
    const orig = hasOriginal(cartById(cartId)) ? origFilesNow() : null;
    fileUi.render({
      files: session.order.map(function (p) {
        return { path: p, entry: p === session.entry, imported: reach.indexOf(p) >= 0, errors: errorRows(rowsFor(p)).length, trap: !!trapAt && trapAt.path === p,
          changed: orig !== null && Object.prototype.hasOwnProperty.call(orig, p) && textOf(p) !== orig[p], recovered: session.recovered.has(p) };
      }),
      tabs: session.tabs, active: session.active
    });
    if (phone) {
      const others = session.order.filter(function (p) { return p !== session.active; });
      phone.otherFiles(others.reduce(function (n, p) { return n + errorRows(rowsFor(p)).length; }, 0), !!trapAt && others.indexOf(trapAt.path) >= 0);
    }
  }
  // diagnostics are kept for the whole project; the editor shows the rows of the file on screen
  let lastDiag = [], trapAt = null;
  function rowsFor(path) { return lastDiag.filter(function (d) { return (d.path || session.entry) === path; }); }
  function applyMarks() {
    editor.setDiagnostics(rowsFor(session.active));
    if (trapAt && trapAt.path === session.active) editor.setTrap(trapAt.line, trapAt.msg); else editor.clearTrap();
  }
  function setDiag(rows) { lastDiag = rows; applyMarks(); refreshFiles(); }
  function errorRows(rows) { return rows.filter(function (d) { return ERROR_KINDS.has(d.kind); }); }
  // the first error in words, its place as a link
  function firstError(rows) {
    const errs = errorRows(rows), d = errs.filter(function (x) { return x.line > 0; })[0] || errs[0];
    if (!d) return [errorsText(rows) + '.'];
    const at = multi() && d.path ? d.path + ', line ' + d.line : 'Line ' + d.line, full = (t) => t + (/[.?!]$/.test(t) ? '' : '.');
    const more = errs.length > 1 && !inApp() ? ' (' + errorsText(rows) + ')' : '';
    // "unknown function 'clss'; did you mean 'cls'?": what is wrong, and the help, which has a line of its own on a phone
    const cut = d.msg.search(/; (?=did you mean|use |write |declare |add |call |give )/i), said = cut > 0 ? d.msg.slice(0, cut) : d.msg, help = cut > 0 ? d.msg.charAt(cut + 2).toUpperCase() + d.msg.slice(cut + 3) : '';
    const parts = d.line > 0 ? [{ link: at, line: d.line, col: d.col, path: d.path }, ': ' + full(said)] : [full(said)];
    if (help) parts.push({ help: full(help) });
    return more ? parts.concat([more]) : parts;
  }
  function errorsText(rows) {
    const errs = errorRows(rows), where = {};
    errs.forEach(function (d) { where[d.path || session.entry] = true; });
    const files = Object.keys(where);
    return errs.length + (errs.length === 1 ? ' error' : ' errors') + (!multi() ? '' : files.length === 1 ? ' in ' + files[0] : ' in ' + files.length + ' files');
  }
  function openAt(path, line, col, msg) {
    const go = function () {
      if (path && path !== session.active) {
        if (session.order.indexOf(path) < 0) { setStatus([path + ' is not a file of this game any more']); return; }
        switchTo(path);
      }
      const k = inApp() ? editor.errorOn(line) : -1;       // the phone bubble must show the message of the line it lands on
      const stillCurrent = !!msg && errorRows(rowsFor(session.active)).some(function (d) { return d.line === line && d.msg === msg; });   // an older Log row may name an error that is gone
      if (k >= 0) editor.jumpToError(k, stillCurrent ? { msg: msg, col: col } : null); else editor.jumpTo(line, col || 0);
    };
    inCode(go);
  }
  // the code has to be showing before it can take the caret: its tab, on a phone its sheet
  function inCode(go) { if (inApp()) { phone.showCode(go); return; } workspace.show('code'); go(); }
  // the file with the first error is the one on screen if it has any, else the first in the cart's order
  function goToFirstError() {
    const path = [session.active].concat(session.order).find(function (p) { return errorRows(rowsFor(p)).length > 0; });
    if (!path) return;
    inCode(function () {
      if (path !== session.active) switchTo(path);
      if (editor.firstError()) editor.jumpToError(0);
    });
  }
  function placeText(path, line) { return multi() && path ? path + ':' + line : 'line ' + line; }
  // after a jump: jumped to <name> (<file>:<n>) - Back to <file>:<m>; Back is a status link (the editor's callback; onNavigate above is the one-file original)
  function onNavigateFiles(fromLine, toLine, label, fromPath, toPath) {
    const there = placeText(toPath, toLine);
    setStatus(['jumped to ' + (label ? label + ' (' + there + ')' : there) + ' - ',
      { link: 'Back to ' + placeText(fromPath, fromLine), fn: function () { openAt(fromPath || null, fromLine, 0); } }]);
  }

  // what the editor's tools know of the other files of the cart (EP.Sym) and how they open one
  function openFile(path, line, col) {
    if (session.order.indexOf(path) < 0) { setStatus([path + ' is not a file of this game']); return false; }
    openAt(path, line, col);
    return true;
  }
  EP.Sym.setCartSource(function () {
    if (!multi()) return null;
    return { active: session.active, entry: session.entry, files: session.order.map(function (p) { return { path: p, text: p === session.active ? '' : session.texts[p] }; }) };
  });
  function cartFnNames() { return EP.Sym.namesOf(EP.Sym.indexFor(editor.getValue()).all, 'fn'); }
  function showFile(path) {
    session.active = path;
    editor.setBuffer(bufKey(path), session.texts[path], viewOf(path));
    lastCompiledSrc = null;
    applyMarks();
  }
  function switchTo(path) {
    if (path === session.active || session.order.indexOf(path) < 0) return;
    persistDraft();
    if (path === session.active || session.order.indexOf(path) < 0) { refreshFiles(); return; }   // it was removed in another window a moment ago
    session.texts[session.active] = editor.getValue();
    saveView();
    if (session.tabs.indexOf(path) < 0) session.tabs.push(path);
    EP.Ui.closeAsk();                                // a question about the file that was on screen
    showFile(path);
    persistView();
    refreshFiles();
    if (!inApp() || document.activeElement === editor.textarea) editor.focus();   // a phone's keyboard comes up only when the caret already had it
  }
  function openStoredProject(c) {
    const stored = cartStore.read(c.id, origOf(c));
    twins.open(c.id, origOf(c));
    session.entry = stored.entry;
    session.order = stored.order.slice();
    session.texts = Object.assign({}, stored.files);
    session.tabs = stored.tabs.slice();
    session.view = stored.view;
    session.recovered = new Set(stored.recovered);
    lastDiag = []; trapAt = null;
    showFile(stored.active);
    refreshFiles();
    return stored;
  }
  function logBadManifest() { addLog('the saved list of files could not be read: it was kept in browser storage and the files were found again', 'warn'); }
  function reportStored(stored) {
    if (stored.badKey) logBadManifest();
    if (stored.badHeld) addLog('the saved list of files could not be read and browser storage has no room to set it aside, so it was left where it is: the files are shown as found, and the list is not rewritten until a reload finds room', 'err');
    if (stored.recovered.length) addLog('recovered ' + stored.recovered.join(', ') + ': saved text that the list of files did not name, now files of this game', 'warn');
    if (stored.missing.length) addLog('the list of files named ' + stored.missing.join(', ') + ', whose text is no longer in browser storage', 'warn');
    if (stored.skipped.length) addLog('browser storage holds text under a file name this page cannot show (' + stored.skipped.join(', ') + '); it was left alone', 'warn');
    if (stored.badKey || stored.recovered.length) persistView();
  }

  // ---- file operations: what the tab strip and the file list ask for --------------------------------------
  function checkName(name, from) {
    if (!EP.CartBundle.validName(name)) return 'A file name is lowercase letters, digits, _ and - followed by .ember (no folders).';
    if (name.length > EP.CartBundle.MAX_NAME_CHARS) return 'A file name is at most ' + EP.CartBundle.MAX_NAME_CHARS + ' characters.';
    if (name !== from && session.order.indexOf(name) >= 0) return name + ' already exists.';
    return '';
  }
  const NAME_ROOM = EP.CartBundle.MAX_NAME_CHARS - '.ember'.length;
  function freeName(base) {
    let name = base.slice(0, NAME_ROOM) + '.ember', n = 2;
    while (session.order.indexOf(name) >= 0) { const num = String(n++); name = base.slice(0, NAME_ROOM - num.length) + num + '.ember'; }
    return name;
  }
  function addFileTo(path, text) {
    session.texts[path] = text;
    session.order.push(path);
    session.tabs.push(path);
    cartStore.addFile(cartId, path, text, manifestNow(), cartOrig());
  }
  // what is typed is stored and what another window stored is taken over, before files are added, renamed or removed; false when that cannot be done now
  function settled() {
    if (persistDraft()) return true;
    tellOther('full');
    return false;
  }
  function createFile(name) {
    if (lockedCart() || !settled()) return;
    if (session.order.indexOf(name) >= 0) { setStatus([name + ' was made in another window a moment ago']); return; }
    addFileTo(name, '// ' + name + '\n');
    switchTo(name);
    if (inApp()) phone.showCode();
  }
  function duplicateFile(path) {
    if (lockedCart() || !settled() || session.order.indexOf(path) < 0) return;
    const text = textOf(path);
    const copy = '-copy';
    addFileTo(freeName(path.replace(/\.ember$/, '').slice(0, NAME_ROOM - copy.length - 2) + copy), text);
    switchTo(session.order[session.order.length - 1]);
    if (inApp()) phone.showCode();
  }
  function selectFile(path) { if (inApp()) phone.showCode(function () { switchTo(path); }); else switchTo(path); }
  function closeTab(path) {
    const i = session.tabs.indexOf(path);
    if (i < 0 || session.tabs.length < 2) return;
    session.tabs.splice(i, 1);
    if (path === session.active) switchTo(session.tabs[Math.min(i, session.tabs.length - 1)]);
    else { persistView(); refreshFiles(); }
  }
  function removeFile(path) {
    if (lockedCart() || path === session.entry || session.order.indexOf(path) < 0) return;
    const asked = textOf(path);
    if (!settled()) return;
    if (session.order.indexOf(path) < 0) { refreshFiles(); return; }
    if (textOf(path) !== asked) cartStore.keepOther(cartId, currentProject().files, cartOrig());   // another window changed it since it was asked for
    if (session.active === path) {
      const i = session.tabs.indexOf(path);
      switchTo(session.tabs[i + 1] || session.tabs[i - 1] || session.entry);
    }
    session.order = session.order.filter(function (p) { return p !== path; });
    session.tabs = session.tabs.filter(function (p) { return p !== path; });
    delete session.texts[path]; delete session.view[path]; session.recovered.delete(path);
    cartStore.removeFile(cartId, path, manifestNow(), cartOrig());
    refreshFiles();
    addLog('deleted ' + path, 'ok');
    compile('edit');
  }
  function importersOf(path) {
    return session.order.filter(function (p) { return p !== path; }).map(function (p) {
      return { path: p, count: EP.CartBundle.importRefs(textOf(p)).filter(function (r) { return r.name === path; }).length };
    }).filter(function (i) { return i.count > 0; });
  }
  // Each importer changed is one undo step in its own file; the renamed file keeps its history.
  function renameFile(from, to, updateImports) {
    if (lockedCart() || !settled()) return;
    if (session.order.indexOf(from) < 0 || session.order.indexOf(to) >= 0) { refreshFiles(); setStatus(['the files of this game were changed in another window a moment ago, so ' + from + ' was not renamed']); return; }
    session.texts[session.active] = editor.getValue();
    if (!cartStore.stageFile(cartId, to, textOf(from))) {
      const m = 'browser storage did not take the renamed file, so ' + from + ' was not renamed: free some browser storage and try again';
      addLog(m, 'err'); setStatus([m]);
      return;
    }
    const back = session.active;
    if (updateImports) {
      importersOf(from).forEach(function (im) {
        const changed = EP.CartBundle.retarget(textOf(im.path), from, to).text;
        switchTo(im.path);
        editor.replaceAll(changed, { notify: false, kind: 'rename', keepView: true });
        draftDirty = true; persistDraft();
      });
      switchTo(back);
    }
    const text = textOf(from);
    const move = function (p) { return p === from ? to : p; };
    session.order = session.order.map(move);
    session.tabs = session.tabs.map(move);
    session.texts[to] = text; delete session.texts[from];
    if (session.view[from]) { session.view[to] = session.view[from]; delete session.view[from]; }
    if (session.recovered.delete(from)) session.recovered.add(to);
    if (session.active === from) { session.active = to; }
    editor.renameBuffer(bufKey(from), bufKey(to));
    cartStore.renameFile(cartId, from, to, manifestNow(), cartOrig());
    refreshFiles();
    compile('edit');
  }
  function installFilesUi() {
    const host = $('fileTabs');
    if (!host || !EP.FilesUi) return;
    fileHost = host;
    fileUi = EP.FilesUi.create(host, { select: selectFile, close: closeTab, check: checkName, create: createFile, importers: importersOf,
      rename: renameFile, remove: removeFile, duplicate: duplicateFile });
    ['keyup', 'click', 'scroll'].forEach(function (n) { el.editor.addEventListener(n, scheduleView, true); });
    ['pointerdown', 'mousedown'].forEach(function (t) {                  // a tap on a tab keeps the soft keyboard up, as on the status line
      host.addEventListener(t, function (e) { if (inApp() && e.target.closest('.ft-name, .ft-close')) e.preventDefault(); });
    });
    dockFiles();
  }
  let filesHost = null;
  function dockFiles() { if (fileUi && filesHost) fileUi.dock(filesHost); }

  // ---- Revert file, Revert cart and the kept project -----------------------------------------------------
  // The cart's files become exactly `files` (path -> text, the entry among them). Text is written before the list names it,
  // and removed files go last, so an interruption leaves a file too many, never one too few.
  function applyFiles(files, kind, tabs) {
    const entry = session.entry;
    const names = Object.keys(files).filter(function (p) { return p !== entry; });
    const gone = session.order.filter(function (p) { return p !== entry && names.indexOf(p) < 0; });
    if (session.active !== entry) switchTo(entry);
    names.forEach(function (p) { session.texts[p] = files[p]; cartStore.writeFile(cartId, p, files[p], cartOrig()); });
    gone.forEach(function (p) { delete session.texts[p]; });
    session.order = [entry].concat(names);
    session.tabs = tabs || openTabsOf(entry, names);
    session.view = {};
    session.recovered.clear();
    gone.forEach(function (p) { twins.kv.del(cartStore.keys.fdraft(cartId, p)); });
    editor.replaceAll(files[entry], { notify: false, kind: kind });   // one undo step
    session.texts[entry] = files[entry];
    draftDirty = true; persistDraft();
    cartStore.writeManifest(cartId, manifestNow(), cartOrig());   // last: the original's manifest is dropped only when no draft is left
    refreshFiles();
  }
  function revertCart() {
    const c = cartById(cartId);
    if (!hasOriginal(c)) return;
    clearTimeout(compileTimer);
    if (!settled()) return;
    const kept = cartStore.keepProject(cartId, currentProject().files, origOf(c), holdsHungProject());
    if (kept === 'failed') {
      const m = 'browser storage did not take the project, so it was left as it is: free some browser storage and try again';
      addLog(m, 'err'); setStatus([m]);
      return;
    }
    restoredPending = false;                         // the original does not descend from a restored stuck text: its stuck copy stays
    applyFiles(origProject(c).files, 'revert', [session.entry]);
    compile('reset');
    if (kept === 'kept') offerKeptProjects(cartId, 'the project the revert replaced is kept in browser storage');
  }
  // a restore into a game that is not open and whose text is not here yet waits for the text and then goes on
  function afterText(id, again) {
    const lc = cartById(id);
    if (!lc || !lc.lazy) return false;
    cartTextReady(lc).then(again, function (e) { setStatus(['that game could not be loaded: ' + String((e && e.message) || e)]); });
    return true;
  }
  function restoreProject(id, key, bound) {
    if (afterText(id, function () { restoreProject(id, key, bound); })) return;
    const entry = cartStore.keptProjects(id).find(function (e) { return e.key === key; });
    if (!entry) { setStatus(['that project is no longer in browser storage']); return; }
    if (entry.raw !== bound) { outOfDate(); return; }
    clearTimeout(compileTimer);
    if (!settled()) return;
    enterCart(id);
    const c = carts.find(function (x) { return x.id === id; });
    const tx = cartStore.journal();
    const restoredEntry = entry.files[session.entry];
    const stored = cartStore.swapKept(id, key, currentProject().files, c ? origOf(c) : '', tx, holdsHungProject()) &&
      Object.keys(entry.files).every(function (p) { return p === session.entry || tx.set(cartStore.keys.fdraft(id, p), entry.files[p]); }) &&
      tx.entry(id, restoredEntry, cartOrig());
    if (!stored) {
      tx.rollback();
      const m = 'browser storage did not take the restored project and the one it replaces, so nothing was restored: free some browser storage and try again';
      addLog(m, 'err'); setStatus([m]);
      return;
    }
    restoredPending = false;
    applyFiles(entry.files, 'restore');
    if (entry.hung) holdKeptHung();
    else compile('edit');
    addLog('the kept project is back (a project it replaced is kept in its place; the plain original is not)', 'ok');
    offerKeptProjects(id, 'a project is kept in browser storage');
  }
  // a restored project that hung the compiler is held only until the first edit, Ctrl+S, cart switch or reload; it is saved
  // as the draft, so those compile it under the hung-compile guard
  function holdKeptHung() {
    restoredPending = true; heldKeptProject = true;
    clearTimeout(compileTimer); clearTimeout(draftTimer); draftDirty = false;
    setDiag([]); errCount = 0; refreshChip();
    setStatus(['restored project held ' + MID + ' not compiled yet: edit it or press Ctrl+S to compile (it hung the compiler earlier)']);
  }
  // every kept project of the cart, the newest first, each with Restore and Discard bound to its exact stored text
  function offerKeptProjects(id, text) {
    cartStore.keptProjects(id).forEach(function (e, i) {
      const names = Object.keys(e.files).join(', ');
      addStuckLog((e.hung ? 'a draft that hung the compiler earlier is kept in browser storage' : e.other ? 'text from two windows that were open at once is kept in browser storage' : text) + (i && !e.other ? ' (an older one: ' : ' (') + names + ').', id, function () { restoreProject(id, e.key, e.raw); }, e.key, e.raw, 'Restore the project', 'project');
    });
  }

  // ---- compile / load results (spec 4.B.9) --------------------------------------------------------------
  function logDiagnostics(diag) {
    const errs = diag.filter(function (d) { return ERROR_KINDS.has(d.kind); });
    const key = errs.map(function (d) { return d.path + ':' + d.line + ':' + d.col + ':' + d.msg; }).join('|');
    if (key && key !== lastErrKey) {
      const other = logUnread === true;                // something else went wrong before: that stays marked
      errs.slice(0, 5).forEach(function (d) { addLog(d.kind + ' error: ' + d.msg, 'err', d.line, d.col, d.path, d.msg); });
      if (errs.length > 5) addLog('(' + (errs.length - 5) + ' more errors)', 'err');
      if (logUnread && !other) { logUnread = 'code'; markLog(); }
    }
    lastErrKey = key;
    if (!key && logUnread === 'code') { logUnread = false; markLog(); }          // the mistake in the code is put right: nothing is wrong any more
    const warns = diag.filter(function (d) { return d.kind === 'warn'; });
    const wkey = warns.map(function (d) { return d.path + ':' + d.line + ':' + d.msg; }).join('|');
    if (wkey && wkey !== lastWarnKey) {
      warns.slice(0, 5).forEach(function (d) { addLog('warning: ' + d.msg, 'warn', d.line, d.col, d.path); });
      if (warns.length > 5) addLog('(' + (warns.length - 5) + ' more warnings)', 'warn');
    }
    lastWarnKey = wkey;
  }

  function showTrap() {
    trapped = true;
    if (plusShell && typeof plusShell.clear === 'function') plusShell.clear();
    const phase = stat(12);
    let at = seam.whereLive(stat(11)), msg = 'runtime trap';
    const raw = safe(function () { return M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()); });
    if (raw !== ABORT) {
      const recs = parseDiag(raw).filter(function (d) { return d.kind === 'trap'; });
      if (recs.length) { const r = recs[recs.length - 1]; msg = r.msg; if (r.line > 0) at = seam.whereLive(r.line); }
    }
    const line = at.line;
    trapAt = { path: at.path, line: line, msg: msg };
    applyMarks(); refreshFiles();                    // the trap shows only in its own file; the active tab never changes by itself
    el.trapMsg.textContent = msg;
    el.trapLine.textContent = line > 0 ? placeText(at.path, line) : '';
    el.trapLine.hidden = !(line > 0);
    el.trapLine.onclick = function () { openAt(at.path, line, 0); };
    const h = EP.Editor.hintFor(msg, cartFnNames());
    el.trapHint.textContent = h || '';
    el.trapHint.hidden = !h;
    el.trapResume.hidden = !(phase === 2 || phase === 3);
    el.trap.hidden = false;
    if (LIVE) LIVE.trap();
    addLog('TRAP: ' + msg, 'err', line, 0, at.path);
    setStatus([msg]);
    refreshChip();
  }
  function hideTrap() {
    trapped = false;
    el.trap.hidden = true;
    if (trapAt) { trapAt = null; editor.clearTrap(); refreshFiles(); }
  }

  function shortCount(n) { return n < 1000 ? String(n) : (Math.round(n / 100) / 10) + 'k'; }
  function byThousands(n) { return String(n).replace(/\B(?=(\d{3})+$)/g, ','); }   // (toLocaleString sets up the browser's languages first: 50 ms on a slow phone)
  function compiledSizeLogSuffix() {
    const ops = stat(14);
    return ops > 0 ? ' ' + MID + ' ' + byThousands(ops) + ' ops, ' + byThousands(stat(15)) + ' literal bytes' : '';
  }
  function compiledOpsSuffix() {
    const ops = stat(14);
    return ops > 0 ? ' ' + MID + ' ' + shortCount(ops) + '\u00a0ops' : '';
  }

  // ---- a page older than the game it fetched (one_version.js) ----------------------------------------------------------------
  // A shipped game that does not compile, unchanged by the visitor, may use a word that this (older) program does not know: the site is asked once
  // for its own page, and when that is another build the page is reloaded, to the same game, once everything unsaved is safe.
  let oneVersion = null, wantedCart = '';
  function reloadToGame() {                         // the same page, to the game that did not load; the rest of the address (query, hash) stays
    try {
      const u = new URL(location.href);
      if (wantedCart && u.searchParams.get('cart') !== wantedCart) { u.searchParams.set('cart', wantedCart); location.replace(u.href); return; }
    } catch (e) { /* reload as it is */ }
    location.reload();
  }
  function newerBuildBanner(a) {
    let b = document.getElementById('newerBuild');
    if (!b) {
      b = document.createElement('div'); b.id = 'newerBuild'; b.className = 'newer-build'; b.setAttribute('role', 'status');
      b.appendChild(document.createElement('span')); b.appendChild(document.createElement('button'));
      b.lastChild.type = 'button';
      document.body.appendChild(b);
    }
    b.firstChild.textContent = a.text; b.lastChild.textContent = a.button; b.lastChild.onclick = a.click; b.hidden = false;
  }
  // what the page does before it goes away, and a check that nothing is left that a reload would lose
  function leaveSafe() {
    persistDraft(); persistView();
    if (M && !crashed && typeof M._ec_saves_dirty === 'function' && M._ec_saves_dirty()) { if (savesFresh()) safe(function () { persistSaves(); }); else return false; }
    blobLeave();
    if (M && !crashed && typeof M._ec_blob_pending === 'function' && M._ec_blob_used && M._ec_blob_used()) { for (let s = 0; s < BLOB_SLOTS; s++) if (M._ec_blob_pending(s)) return false; }
    if (draftDirty || twins.owes()) return false;
    if (EMBED) return true;                           // a framed copy keeps nothing in browser storage
    return store.ls() ? memOnly.size === 0 : mem.size === 0;   // text that only memory holds would be lost
  }
  function newerBuildCheck(forId) {
    const c = cartById(forId || cartId), OV = window.EmberOneVersion;
    if (!OV || !c || !OV.eligible({ listed: !!c.shipped, user: !!c.user, market: !!c.market, preview: !!c.preview, changed: forId ? false : !isOriginalNow() })) return;
    const meta = document.querySelector('meta[name="ember-build"]');
    if (!meta) return;
    wantedCart = c.id;
    if (!oneVersion) oneVersion = OV.create({
      build: meta.content, fetch: window.fetch.bind(window), pageUrl: location.origin + location.pathname,
      storage: function () { return window.sessionStorage; }, reload: reloadToGame, prepare: leaveSafe,
      announce: newerBuildBanner, nonce: function () { return Date.now() + '-' + Math.floor(Math.random() * 1e9); },
      AbortController: window.AbortController, setTimeout: window.setTimeout.bind(window), clearTimeout: window.clearTimeout.bind(window)
    });
    oneVersion.check().then(function (r) { if (r && r.action !== 'none') addLog('a newer version of this page is out (' + r.action + ', ' + r.why + ')', 'warn'); });
  }
  function handleLoad(r, mode) {
    // mode: 'edit' | 'reset' | 'boot'
    const diag = r.diag;
    logDiagnostics(diag);
    const errs = diag.filter(function (d) { return ERROR_KINDS.has(d.kind); });
    const id = stat(10);
    if (r.rc === -1) {
      errCount = errs.length;
      setDiag(diag);
      setStatus(firstError(diag).concat([loaded && !inApp() ? ' The version before it runs on.' : '']));
      refreshChip();
      if (mode === 'boot') newerBuildCheck();
      return;
    }
    // some program is now installed
    errCount = 0;
    loaded = true;
    setDiag([]);
    hideTrap();
    idle = stat(4) === 2;
    const ms = Math.round(r.ms * 10) / 10;
    if (r.rc === -2) {
      if (stat(12) !== 0) { if (mode === 'boot') newerBuildCheck(); showTrap(); return; }
      idle = true;
      setStatus(['The game did not want to start: its @entry function gave back something other than 1.']);
      refreshChip();
      return;
    }
    if (r.rc === 0) {
      setQuiet();
      addLog('compiled ' + MID + ' build #' + id + ' ' + MID + ' ' + (mode === 'boot' ? 'loaded' : 'restarted') + ' ' + MID + ' ' + ms + ' ms' + compiledSizeLogSuffix(), 'ok');
    } else {
      const k = stat(7), a = stat(8), rs = stat(9);
      addLog('hot-swapped ' + MID + ' build #' + id + ' ' + MID + ' kept ' + k + (a > 0 ? ', new ' + a : '') + (rs > 0 ? ', reset ' + rs : '') + ' ' + MID + ' ' + ms + ' ms' + compiledSizeLogSuffix(), 'ok');
      if (rs > 0) {
        const recs = diag.filter(function (d) { return d.kind === 'reset'; });
        recs.forEach(function (d) { addLog('reset by the hot swap: ' + d.msg, 'warn', d.line, d.col, d.path); });
        const more = resetMoreText(rs, recs.length);
        if (more) addLog('reset by the hot swap: ' + (rs - recs.length) + ' more (not listed)', 'warn');
      }
      if (rs > (k + rs) / 2) setStatus(['Most of the game began anew with this change. Restart gives it a clean start.']); else setQuiet();
    }
    if (idle) setStatus(['Nothing moves yet: a game needs an @on_tick function, which runs 60 times a second.']);
    refreshChip();
  }

  function syncLeaderboardCart(c, forceOriginal) {
    if (!cartMarket) return;
    if (cartMarket.isDevSandbox && cartMarket.isDevSandbox()) {
      if (c && c.id !== 'launcher') {
        cartMarket.setDevSandbox(true, (c.marketSlug || c.id || 'local_sandbox'));
      } else {
        cartMarket.clearActiveCart();
      }
      return;
    }
    if (!c || c.id === 'launcher' || c.user || c.preview) {
      cartMarket.clearActiveCart();
      return;
    }
    const unmodified = !!forceOriginal || isOriginalNow();
    if (!unmodified) {
      cartMarket.clearActiveCart();
      return;
    }
    if (c.market && c.marketSlug) {
      cartMarket.setActiveCart(c.marketSlug, c.marketSha256 || '', c.marketVersionCode || 0);
      return;
    }
    if (hasOriginal(c) && cartMarket.hasMarketSlug(c.id)) {
      cartMarket.setActiveCart(c.id, '', 0);
      return;
    }
    cartMarket.clearActiveCart();
  }

  // the names the cart gives its colours are drawn in those colours in the code (ide_lex.js); the lines are lexed again only when the names change
  function refreshCodeColours(text) {
    try {
      if (!editor || !EP.Lex || !EP.Lex.setPaletteSlots) return;
      if (EP.Lex.setPaletteSlots(EP.Lex.paletteSlots(text))) editor.ext.relex();
    } catch (e) { /* the code stays as it was */ }
  }
  function compile(mode) {
    if (!M || crashed) return;
    clearTimeout(compileTimer);
    const wasRestored = restoredPending && !heldKeptProject;
    if (restoredPending) { restoredPending = false; heldKeptProject = false; draftDirty = true; }
    persistDraft();                                  // the guard rebuilds the project from storage and compares the marker with it: save it first
    clearTimeout(compileTimer);                      // (text of another window that came in with it is compiled now)
    if (wasRestored && session.active !== session.entry) cartStore.writeEntry(cartId, session.texts[session.entry], cartOrig());
    const held = wasRestored ? restoredStuck.get(cartId) : undefined;
    const proj = currentProject();
    refreshCodeColours(Object.keys(proj.files).map(function (k) { return proj.files[k]; }).join('\n'));
    const src = proj.files[session.entry];
    lastCompiledSrc = editor.getValue();
    applyShell(cartById(cartId), src);
    syncLeaderboardCart(cartById(cartId), false);
    const flags = (mode === 'reset' || !el.keep.checked || !loaded) ? 1 : 0;
    if (flags & 1) endOfGame();
    const r = ecLoad(proj, flags);
    if (!r) return;
    if (discardedStuck.get(cartId) === src) discardedStuck.delete(cartId);   // it compiled: a discard of its old copy must not hide it from the backup
    if (wasRestored) {
      if (restoredStuck.get(cartId) === src) restoredStuck.delete(cartId);   // this very text compiled: it is no longer suspect
      if (held !== undefined && store.get(keyStuck(cartId)) !== null && store.get(keyStuck(cartId)) !== held) {
        addLog('the restored stuck draft finished compiling; another stuck draft was set aside meanwhile and is kept', 'ok');
      } else if (cartStore.draftsDurable(cartId, session.order)) {
        cartStore.dropStuck(cartId);
        addLog('the restored stuck draft finished compiling (it no longer hangs), so its stuck copy was removed', 'ok');
      } else addLog('the restored stuck draft finished compiling, but browser storage did not take all of its files, so the stuck copy is kept', 'warn');
    }
    if (r.rc === -1 && mode === 'reset' && loaded) {
      // Reset with a source that does not compile: restart the last good build and keep the errors shown.
      handleLoad(r, mode);
      const seedOk = safe(function () { M._ec_set_seed(((Math.random() * 0x7fffffff) | 0) | 1); });
      if (seedOk === ABORT) return;
      const rr = safe(coreReset);
      if (rr === ABORT) return;
      afterCall();
      hideTrap();
      idle = stat(4) === 2;
      if (rr === -2 && stat(12) !== 0) showTrap();
      setStatus(firstError(r.diag).concat([' The last version without errors started again.']));
      refreshChip();
      return;
    }
    handleLoad(r, mode);
  }

  const heldBack = new Set();           // carts whose stored project hung the compiler but could not be set aside: the original runs once
  // cold-load a cart: its draft, else its original; a draft that does not compile falls back to the original
  // Opens a cart. A game whose text is not here yet is fetched first (a newer request, or a failure that sends the player to the launcher, ends the wait).
  let coldSeq = 0, coldSign = 0, coldShown = false;
  // coldWaitId: the game whose text is awaited, else null. While it is, the cart on screen (the launcher, under the LOADING sign) is given no buttons, so that
  // a second press cannot ask for another game unseen; coldMask: the buttons still held when the wait ended, kept from the cart until they are let go.
  let coldWaitId = null, coldMask = 0;
  // ---- the sign on the console's screen (page_sign.js) ----
  // It goes when the game's own first picture is drawn, never before: no flash of what was there. signHold: what is under it stands still meanwhile.
  let signHold = false, signEnds = 0;
  function signOff() { signEnds = 0; signHold = false; coldShown = false; el.loading.hidden = true; if (EP.Sign) EP.Sign.end(); }
  function signDone() {
    signHold = false;
    if (el.loading.hidden) return;
    if (EP.Sign) EP.Sign.come();
    if (!M || !loaded || trapped || idle || crashed) signOff(); else signEnds = performance.now();
  }
  function signTurn(now, drew) {                    // once a picture (frame()); a game that waits for its worlds or its saves keeps the sign
    if (blobWait || worldsHold) { signEnds = now; return; }
    if ((stat(0) > 0 && (drew || stat(0) > 12)) || now - signEnds > 1500 || trapped || idle || crashed) signOff();
  }
  // While a game's text is on its way the screen says LOADING, so that a press of A in the launcher is seen to have been taken (the status line is
  // not on screen in a phone or a frame). Only after a moment: a text that comes at once shows nothing. The page's own start keeps its sign.
  function coldWaiting(c, failed) {
    clearTimeout(coldSign); coldSign = 0;
    if (c) coldSign = setTimeout(function () { coldSign = 0; if (el.loading.hidden) { coldShown = true; el.loading.hidden = false; if (EP.Sign) EP.Sign.show({ title: c.title, slug: c.id, by: c.author || '' }); } }, 250);
    else if (coldShown) { if (failed) signOff(); else { coldShown = false; signDone(); } }
  }
  function coldLoadCart(id) {
    if (LIVE && id !== PREVIEW_ID) return;           // the live page plays one game: no launcher, no list of games
    if (coldWaitId !== null && coldWaitId === id) return;   // already on its way: the sign stays as it is
    const seq = ++coldSeq, c = cartById(id);
    coldWaiting(null); coldWaitId = null;
    if (!c || !c.lazy) { coldLoadCartNow(id); return; }
    say2('Loading ' + c.title + ' ...');
    coldWaiting(c); coldWaitId = id; coldMask = -1;   // set here too: an answer can come before the next tick
    cartTextReady(c).then(function () {
      if (seq !== coldSeq) return;
      coldWaiting(null); coldWaitId = null;
      if (cartReady) { persistDraft(); persistView(); }   // the cart on screen stayed open during the wait: what was typed meanwhile is its own
      coldLoadCartNow(id); rebuildPicker();
    }, function (e) {
      if (seq !== coldSeq) return;
      coldWaiting(null, true); coldWaitId = null;
      const why = String((e && e.message) || e), hasLauncher = carts.some(function (x) { return x.id === 'launcher'; });
      const runs = cartReady && loaded && !crashed && cartId === 'launcher';   // asked for from the launcher, which still runs: it stays as it is
      addLog('could not load ' + id + ': ' + why, 'err');
      say2('Could not load ' + c.title + ': ' + why + (hasLauncher ? ' Back at the launcher.' : ''), 'err');
      newerBuildCheck(id);
      if (id !== 'launcher' && hasLauncher) { prefs.cart = 'launcher'; if (!runs) coldLoadCartNow('launcher'); rebuildPicker(); }
      // the Log and the status line are below the fold, and not there at all in a phone: the player is told on the page
      if (shareUi && !EMBED) EP.Ui.ask({ title: 'Could not load ' + c.title, text: c.title + ' could not be fetched (' + why + '). Check your connection and open it again.', notice: true });
    });
  }
  function coldLoadCartNow(id) {
    if (shareUi) { shareUi.close('quiet'); openUi.close('quiet'); }
    if (cartId === PREVIEW_ID && id !== PREVIEW_ID) dropPreview();
    if (marketGame && marketGame.id !== id) leaveMarketGame();
    if (EP.Sign && EP.Sign.on() && (EP.Sign.state() || {}).failed) signOff();      // another game was opened while the sign asked what to do
    const c = cartById(id) || carts[0];
    clearTimeout(compileTimer);
    endOfGame();
    cartId = c.id;
    restoredPending = false;
    cartReady = true;
    editor.setReadOnly(!!c.preview && !EMBED, PREVIEW_READ_ONLY);
    document.documentElement.classList.toggle('previewing', lockedCart());
    document.documentElement.classList.toggle('no-original', !hasOriginal(c));
    showGameName(cartId);
    refreshPreviewBar();
    setTimeout(syncMyCarts, 0);                      // a cart that was deleted in another window leaves the list when it is left
    if (renderer) renderer.forgive('cart');        // a new cart may change the CPU profile: the ladder may try again
    gpuNoteKind = '';
    if (plusShell && typeof plusShell.clear === 'function') plusShell.clear();
    safe(function () { writeSaves(cartId); });
    savesOnCartLoad();
    const stored = openStoredProject(c);             // switching back to a cart keeps each file's undo when its text matches
    applyShell(c);
    if (musicHook) musicHook.onCartSwitch();
    if (tilemapHook) tilemapHook.onCartSwitch();
    if (paletteHook) paletteHook.onCartSwitch();
    lastErrKey = ''; lastWarnKey = '';
    loaded = false; idle = false; hideTrap(); errCount = 0;
    bootWatchdogArmed = false;
    if (M && typeof M._ec_set_bootloader_mode === 'function') {
      safe(function () { M._ec_set_bootloader_mode(c.id === 'launcher' ? 1 : 0); });
    }
    syncLeaderboardCart(c, heldBack.has(c.id));
    reportStored(stored);
    if (c.id === 'launcher' && cartMarket && isOriginalNow()) {
      const ovr = cartMarket.getBootloaderOverride();
      if (ovr && ovr.src) {
        cartMarket.armBootloaderWatchdog();
        const ovrRes = ecLoad(origProject(shippedCart('launcher', ovr.src)), 1);
        if (ovrRes && ovrRes.rc === 0) {
          bootWatchdogArmed = true;
          handleLoad(ovrRes, 'boot');
          return;
        }
        cartMarket.quarantineBootloaderOverride('override failed to boot');
      }
    }
    let r = ecLoad(heldBack.delete(c.id) ? origProject(c) : cartStore.projectOf(c.id, stored), 1);   // the text as stored, not as the editor normalised it
    if (!r) return;
    if (r.rc === -1 && hasOriginal(c) && !isOriginalNow()) {
      const bad = r;
      syncLeaderboardCart(c, true);
      r = ecLoad(origProject(c), 1);
      if (!r) return;
      loaded = true;
      applyShell(c, c.orig);
      handleLoad(r, 'boot');
      errCount = bad.diag.filter(function (d) { return ERROR_KINDS.has(d.kind); }).length;
      setDiag(bad.diag);
      setStatus(firstError(bad.diag).concat([' The original runs until that is put right.']));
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
  // true when the text was kept, false when nothing needed keeping, null when storage did not take the copy (nothing was changed)
  function keepReplaced(id, cur, incoming) {
    const c = cartById(id);
    const known = function (s) { return s === incoming || (typeof s === 'string' && (s === store.get(keyStuck(id)) || s === discardedStuck.get(id))) || (hasOriginal(c) && s === c.orig); };   // recoverable elsewhere
    if (!cur || known(cur)) return false;
    const old = store.get(keyPrev(id));
    // an older backup that is real user text is appended under the new one, so a second restore never overwrites it
    const keepOld = typeof old === 'string' && old.length && old !== cur && !known(old);
    store.set(keyPrev(id), keepOld ? cur + '\n// ---- older backup ----\n' + old : cur);
    if (store.durable(keyPrev(id))) return true;
    if (typeof old === 'string') store.set(keyPrev(id), old); else store.del(keyPrev(id));
    return null;
  }
  function outOfDate() {
    const m = 'that Log line is out of date: the kept text has changed since it was written, so nothing was changed';
    addLog(m, 'warn'); setStatus([m]);
  }
  // After the first picture the other games are fetched one by one, so that a page that stays open still plays without a network. Not on a
  // connection that asked to save data (then a game is fetched when it is opened); a game that fails now is tried again when it is opened.
  function fetchRestQuietly() {
    if (!cartFetch || EMBED) return;                 // (a frame shows one game: another is fetched when somebody opens it)
    try { if (navigator.connection && navigator.connection.saveData) return; } catch (e) { /* unknown */ }
    const todo = carts.filter(function (c) { return c.lazy; });
    const next = function () {
      const c = todo.shift();
      if (!c) return;
      (c.lazy ? cartFetch.ahead(c.id) : Promise.resolve()).catch(function () { /* tried again when opened */ }).then(function () { setTimeout(next, 150); });
    };
    setTimeout(next, 1200);
  }
  function enterCart(id) {
    if (cartId === id) return;
    if (M && !crashed && savesFresh()) safe(function () { persistSaves(); });
    persistView();
    showGameName(id);
    if (id !== PREVIEW_ID) { prefs.cart = id; savePrefs(); }
    coldLoadCart(id);
  }
  // puts stored text t in the editor for cart id (switching carts like the cart picker does); returns whether the text it
  // replaced was kept, or null when storage did not take that copy and nothing was restored. Stuck text is never compiled or
  // saved as the draft until the user edits it or presses Ctrl+S.
  function putInEditor(id, t) {
    clearTimeout(compileTimer);
    persistDraft();                                  // unsaved keystrokes reach storage before anything is replaced
    enterCart(id);
    if (session.active !== session.entry) switchTo(session.entry);
    const cur = editor.getValue();                   // the draft (or the original) as the editor shows it, restored-uncompiled text included
    clearTimeout(draftTimer); draftDirty = false;    // a pending save of the old text must not overwrite the incoming text
    const kept = keepReplaced(id, cur, t);
    if (kept === null) {
      const m = 'browser storage did not take your edits, so nothing was restored: free some browser storage and try again';
      addLog(m, 'err'); setStatus([m]);
      return null;
    }
    const isStuck = isStuckText(id, t);
    if (isStuck) { restoredStuck.set(id, t); if (discardedStuck.get(id) === t) discardedStuck.delete(id); ensureStuckKey(id, t); }
    errCount = 0; refreshChip();                     // the incoming text has not compiled: no error count applies yet
    editor.replaceAll(t, { notify: false, kind: 'restore' });   // one undo step; notify: false: nothing compiles until the next edit or Ctrl+S
    restoredPending = isStuck; heldKeptProject = false;
    if (!restoredPending) { draftDirty = true; persistDraft(); }   // ordinary text is saved at once, not at the next timer
    if (!inApp()) workspace.show('code');
    editor.focus();
    return kept;
  }
  // an undo or redo landed on text (spec 11.1 item 3): stuck text (the cart's stuck copy, or the stuck text restored earlier in
  // this session, whose stuck copy a compile of an edited version may since have removed) is held exactly like a restore: it
  // never compiles by itself and is not written as the draft; any other text is ordinary and ends the restored state.
  // Returns true when held.
  function holdsStuck(text) { return session.active === session.entry && isStuckText(cartId, text); }
  // held stuck text is made durable at once: a compile of an edited descendant may have removed its stuck key, and from this
  // moment nothing but the key may count as "recoverable elsewhere" (an explicit Discard of that very text is respected)
  const discardedStuck = new Map();     // cart id -> stuck text the user explicitly discarded
  function ensureStuckKey(id, text) {
    if (typeof text !== 'string' || !text.length) return;
    if (store.get(keyStuck(id)) !== null || discardedStuck.get(id) === text) return;
    if (restoredStuck.get(id) === text) { store.set(keyStuck(id), text); addLog('the stuck draft is kept in browser storage again', 'ok'); }
  }
  function holdStuck(text) {
    restoredPending = true; heldKeptProject = false; clearTimeout(compileTimer); clearTimeout(draftTimer); draftDirty = false;
    ensureStuckKey(cartId, text);
    setDiag([]); errCount = 0; refreshChip();
    setStatus(['restored text held ' + MID + ' not compiled yet: edit it or press Ctrl+S to compile (it may hang the compiler again)']);
  }
  function settleHistory(text) {
    if (holdsStuck(text)) { holdStuck(text); return true; }
    if (session.active === session.entry) restoredPending = false;
    return false;
  }
  function offerPrev(id, text) {
    const p = store.get(keyPrev(id));
    if (typeof p !== 'string' || !p.length) return;
    addStuckLog(text, id, function () { restorePrev(id, p); }, keyPrev(id), p, 'Restore my earlier edits');
  }
  // the other files of the stuck project come back as files; one that clashes with a different file of the same name gets a -stuck name
  function restoreStuckFiles(id) {
    const stuck = cartStore.stuckFiles(id);
    if (!stuck) return;
    const added = [];
    Object.keys(stuck.files).forEach(function (p) {
      let name = p;
      if (session.order.indexOf(name) >= 0) {
        if (textOf(name) === stuck.files[p]) return;
        name = freeName(p.replace(/\.ember$/, '') + '-stuck');
      }
      addFileTo(name, stuck.files[p]);
      added.push(name);
    });
    if (!added.length) return;
    refreshFiles();
    addLog('restored ' + added.join(', ') + ' from the stuck project', 'ok');
  }
  function restoreStuck(id, bound) {
    if (afterText(id, function () { restoreStuck(id, bound); })) return;
    const t = store.get(keyStuck(id));
    if (typeof t !== 'string') { setStatus(['the stuck draft is no longer in browser storage']); return; }
    if (t !== bound) { outOfDate(); return; }
    const kept = putInEditor(id, t);
    if (kept === null) return;
    restoreStuckFiles(id);
    if (kept) offerPrev(id, 'your edits from before the restore were kept in browser storage.');
    setStatus(['restored your stuck draft ' + MID + ' not compiled yet: edit it or press Ctrl+S to compile (it may hang the compiler again)']);
  }
  // brings the kept edits back; the text it replaces goes to the same backup key (a swap), never dropped
  function restorePrev(id, bound) {
    if (afterText(id, function () { restorePrev(id, bound); })) return;
    const t = store.get(keyPrev(id));
    if (typeof t !== 'string') { setStatus(['those earlier edits are no longer in browser storage']); return; }
    if (t !== bound) { outOfDate(); return; }
    const kept = putInEditor(id, t);                 // t is stored as the draft before the backup key is touched again
    if (kept === null) return;
    if (!kept) store.del(keyPrev(id));
    const pending = restoredPending;
    addLog(kept ? 'your earlier edits are back in the editor; the text they replaced was kept (Restore my earlier edits swaps them back)'
                : 'your earlier edits are back in the editor', 'ok');
    if (kept) offerPrev(id, 'the text that was replaced is kept in browser storage.');
    setStatus(['restored your earlier edits ' + MID + ' not compiled yet: edit ' + (pending ? 'them (they match the stuck draft)' : 'them') + ' or press Ctrl+S to compile']);
  }
  // Log line with Restore and Discard; both act only on the exact text bound to the line (Discard asks once, in the page)
  function addStuckLog(text, id, act, key, bound, label, what) {
    key = key || keyStuck(id);
    const restore = addLogAction(text, 'warn', label || 'Restore stuck draft', function () {
      act();
      if (store.get(key) !== bound) { restore.remove(); d.remove(); li.textContent = text.trim() + ' (restored)'; }   // used: the kept text is no longer what this line offers
    });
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
      const withFiles = key === keyStuck(id) ? stuckWith(id) : '';
      store.del(key);
      if (key === keyStuck(id)) { store.del(cartStore.keys.fstuck(id)); discardedStuck.set(id, bound); }
      d.remove();
      addLog('discarded the kept ' + (what || 'draft') + withFiles, 'ok');
    });
    li.appendChild(document.createTextNode(' ')); li.appendChild(d);
  }
  function stuckWith(id) {
    const s = cartStore.stuckFiles(id);
    return s ? ' (with ' + Object.keys(s.files).join(', ') + ')' : '';
  }
  // a kept stuck draft from an earlier boot stays reachable: offered in the Log at every boot for that cart
  function showKeptStuck(id) {
    offerPrev(id, 'edits you made before an earlier restore are kept in browser storage.');
    offerKeptProjects(id, 'a project is kept in browser storage');
    const t = store.get(keyStuck(id));
    if (typeof t !== 'string' || t === store.get(keyDraft(id))) return;
    addStuckLog('a draft that hung the compiler earlier is kept in browser storage' + stuckWith(id) + '.', id, function () { restoreStuck(id, t); }, keyStuck(id), t);
  }
  function showStuckNotice(id, replaced) {
    const c = carts.find(function (x) { return x.id === id; });
    const name = c ? c.title : id;
    const t = store.get(keyStuck(id));
    if (replaced) addLog('an older stuck draft for ' + name + ' was replaced by this one', 'warn');
    const act = function () { restoreStuck(id, t); };
    addStuckLog('your last ' + name + ' draft seems to have hung the compiler, so it was set aside (kept in browser storage' + stuckWith(id) + ') and the original is running.', id, act, keyStuck(id), t);
    setStatus(['your last ' + name + ' draft seems to have hung the compiler: set aside, original running ' + MID + ' ', { link: 'Restore stuck draft', fn: act }]);
  }

  // the stored project hung the compiler but storage had no room for a stuck copy: nothing was moved, the original runs this
  // time, and the marker is put back: a reload that finds it still there tries again, and any load of that project in this
  // session marks it afresh
  function showStuckHeld(id, marker) {
    const c = carts.find(function (x) { return x.id === id; });
    const name = c ? c.title : id;
    store.set(K_COMPILING, marker);
    const advice = store.durable(K_COMPILING) ? '; free some browser storage and reload' : '. The next load may hang again: free some browser storage, then reload';
    const m = 'your last ' + name + ' draft seems to have hung the compiler, but browser storage has no room to set it aside: it is still stored and the original is running' + advice;
    addLog(m, 'err'); setStatus([m]);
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
      setStatus(['Your code is untouched. Reload the page to go on.']);
      refreshChip();
      newerBuildCheck();
      return;
    }
    showCrash('console crashed, rebooting', false);
    setStatus(['The console fell over and starts again. Your code is untouched.']);
    lastRebootAt = now;
    setTimeout(function () { reboot(false); }, 30);
  }
  // manual: the Reboot button may first try the editor text; an automatic reboot loads the last good build only (4.B.10).
  async function reboot(manual, why) {
    lastRebootAt = performance.now();
    el.crashBtn.hidden = true;
    el.crashMsg.textContent = 'console crashed, rebooting';
    const loadBuilt = function (built) {
      return seam.loadBuilt(built, EP.CartFiles.ENTRY, function (text) { return sendSource(text, 1); });
    };
    const fresh = async function () {
      M = await factory();
      if (LIVE) LIVE.attach(M);
      blobInvalidate();
      palBuild = -1; palReset = -1;
      renderer.setPalette(M.HEAPU8.slice(M._ec_palette_rgba(), M._ec_palette_rgba() + 64), glowBytes());
      writeSaves(cartId);
      noteSavesLoaded();
      M._ec_set_seed(((Math.random() * 0x7fffffff) | 0) | 1);
    };
    try {
      await fresh();
      let src = seam.lastGood;
      if (src === null) { const c = cartById(cartId); src = EP.CartFiles.bundleOf(c ? origProject(c) : EP.CartFiles.project(cartId, '')); }
      let rc = -1, how = 'last good build', badDiag = null;
      const cur = EP.CartFiles.bundleOf(currentProject());
      if (manual && cur.text !== src.text) {
        let r2 = null, threw = false;
        try {
          r2 = loadBuilt(cur);
          if (r2.rc === -1) badDiag = r2.diag;
        } catch (e) { threw = true; }
        if (threw) await fresh();                       // the aborted instance is unusable
        if (r2 && r2.rc !== -1) { rc = r2.rc; how = 'your code'; }
      }
      if (rc === -1) rc = loadBuilt(src).rc;
      crashed = false;
      el.crash.hidden = true;
      hideTrap();
      loaded = rc !== -1;
      idle = M._ec_stat(4) === 2;
      afterCall();
      if (rc === -2 && M._ec_stat(12) !== 0) showTrap();
      setStatus([(why || 'rebooted after a crash') + ' ' + MID + ' ' + how + ' restarted' + (rc >= 0 ? compiledOpsSuffix() : '')]);
      if (manual) {
        // the editor text is known now: either it compiled, or its errors are shown here
        const n = badDiag ? badDiag.filter(function (d) { return ERROR_KINDS.has(d.kind); }).length : 0;
        errCount = n;
        lastErrKey = '';
        if (badDiag) {
          logDiagnostics(badDiag);
          setDiag(badDiag);
          setStatus(firstError(badDiag).concat([' The console started anew with the last version without errors.']));
        } else setDiag([]);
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
    KeyZ: 4, KeyJ: 4, Space: 4, KeyX: 5, KeyK: 5, Enter: 6, ShiftLeft: 7, ShiftRight: 7,
    KeyC: 8, KeyV: 9, KeyQ: 10, KeyE: 11, KeyR: 12, KeyF: 13,
    KeyG: 18, KeyH: 19,  // G sprints (the left stick's click) and H centres the view (the right stick's)
    KeyU: 8, KeyI: 9     // two whole hands: W A S D with J K and U I above them, the arrows with Z X C V
  };
  const keysDown = new Set();
  let keyBits = 0, latched = 0;
  let latchedKeys = [];   // key codes pressed since the last tick (a tap shorter than a tick still moves a key stick once)
  const padBtns = document.querySelectorAll('[data-bit]');
  let padInput = null;
  function held() {
    const plusBits = plusShell && typeof plusShell.poll === 'function' ? (plusShell.poll().bits | 0) : 0;
    return keyBits | (padInput ? padInput.ptrBits() : 0) | plusBits;
  }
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
    if (e.target && (e.target.id === 'kmMore' || (e.target.id === 'btnFx' && (e.code === 'Enter' || e.code === 'Space')))) return;   // "More keys" and the settings button: Enter and Space press them, they do not play
    e.preventDefault();
    if (!keysDown.has(e.code)) {
      keysDown.add(e.code);
      latched |= (1 << KEYMAP[e.code]);
      latchedKeys.push(e.code);
      recomputeKeys(); updateDown();
    }
  });
  document.addEventListener('keyup', function (e) {
    if (!(e.code in KEYMAP)) return;
    if (keysDown.delete(e.code)) { recomputeKeys(); updateDown(); }
  });

  // ---- stick input: begin ----
  // The analog sticks, the six extra buttons and the optional mouse look (docs/planning/plan_CONSOLE_STICKS.md 4, 6).
  // Pure: it reads the world through `env` ({ getGamepads(), keysHeld(), takeLatchedKeys(), pointerLocked(), log(msg) }),
  // which the stick_input test fakes. poll() returns { bits, axes: [lx, ly, rx, ry] } and consumes the mouse accumulator.
  const STICK_DEADZONE = 4096;       // raw units of 32767, as the native default
  const STICK_FOLD = 12000;          // the left stick sets a D-pad bit past this raw value (37 % of the travel) ...
  const STICK_FOLD_OFF = 8800;       // ... and holds it down to this one (27 %): the noise of a stick at the edge is one press, not several
  const TRIGGER_RAW = 16384;         // an analog trigger is down above this (value > 0.5 also counts)
  const MOUSE_LOOK_GAIN = 4;         // stick units per CSS pixel of mouse movement
  function stickAxisValue(r, dz) {   // the pinned integer formula (4.1): -127..127, 127 exactly at full travel
    let a = Math.abs(r);
    if (a > 32767) a = 32767;
    if (a <= dz) return 0;
    const v = Math.floor(((a - dz) * 127 + Math.floor((32767 - dz) / 2)) / (32767 - dz));
    return r < 0 ? -v : v;
  }
  // A stick as the four directions (left 1, right 2, up 4, down 8), as console/native/pad_map.hpp fold_dirs does it; both read
  // console/tests/stick_vectors.json. `was` is what this function gave on the tick before (0 at first). An axis is pressed past `on` and stays
  // down to `off`; the weaker axis counts only past three fifths of the stronger one (31 degrees off the straight push) and stays down to two
  // fifths (22 degrees): a push a little askew is one direction, one within 14 degrees of the diagonal is the diagonal.
  function foldDirs(x, y, was, on, off) {
    const ax = Math.abs(x), ay = Math.abs(y);
    function pressed(a, other, held) {
      if (a <= (held ? off : on)) return false;
      return a >= other || a * 5 > other * (held ? 2 : 3);
    }
    const bx = x < 0 ? 1 : 2, by = y < 0 ? 4 : 8;
    return (pressed(ax, ay, (was & bx) !== 0) ? bx : 0) | (pressed(ay, ax, (was & by) !== 0) ? by : 0);
  }
  const STICK_FOLD_V = stickAxisValue(STICK_FOLD, STICK_DEADZONE), STICK_FOLD_OFF_V = stickAxisValue(STICK_FOLD_OFF, STICK_DEADZONE);   // the same two for values of -127..127
  function makeStickInput(env) {
    const warned = Object.create(null);
    let mouseX = 0, mouseY = 0, mouseBits = 0;
    let stickDirs = 0;                   // the directions the stick held on the tick before
    function clamp127(v) { return v < -127 ? -127 : (v > 127 ? 127 : v); }
    function rawOf(f) { return Math.round(Math.max(-1, Math.min(1, +f || 0)) * 32767); }
    function pickPad() {
      const list = env.getGamepads ? env.getGamepads() : null;
      if (!list) return null;
      for (let i = 0; i < list.length; i++) {
        const g = list[i];
        if (!g || !g.connected) continue;
        if (g.mapping === 'standard') return g;
        if (!warned[g.id]) { warned[g.id] = true; env.log('gamepad ignored (not a standard mapping): ' + g.id); }
      }
      return null;
    }
    function down(g, i) { const b = g.buttons[i]; return !!b && (b.pressed || b.value > 0.5); }
    function padFrame() {
      const f = { bits: 0, axes: [0, 0, 0, 0] };
      const g = pickPad();
      if (!g) { stickDirs = 0; return f; }
      // bits 14..17 are the physical D-pad alone (the stick folds into 0..3 too), 18 and 19 the stick clicks (standard buttons 10 and 11)
      const map = [[0, 16], [1, 32], [2, 256], [3, 512], [4, 1024], [5, 2048], [6, 4096], [7, 8192], [8, 128], [9, 64], [10, 262144], [11, 524288], [12, 4 | 16384], [13, 8 | 32768], [14, 1 | 65536], [15, 2 | 131072]];
      for (let i = 0; i < map.length; i++) if (down(g, map[i][0])) f.bits |= map[i][1];
      const ax = g.axes || [];
      const raw = [rawOf(ax[0]), rawOf(ax[1]), rawOf(ax[2]), rawOf(ax[3])];
      stickDirs = foldDirs(raw[0], raw[1], stickDirs, STICK_FOLD, STICK_FOLD_OFF);
      f.bits |= stickDirs;
      for (let i = 0; i < 4; i++) f.axes[i] = stickAxisValue(raw[i], STICK_DEADZONE);
      return f;
    }
    function keyAxes(codes) {   // WASD is the left stick, the arrows the right (4.4); opposite keys cancel
      const has = function (c) { return codes.indexOf(c) >= 0 ? 127 : 0; };
      return [has('KeyD') - has('KeyA'), has('KeyS') - has('KeyW'), has('ArrowRight') - has('ArrowLeft'), has('ArrowDown') - has('ArrowUp')];
    }
    return {
      poll: function () {
        const f = padFrame();
        const held = Array.from(env.keysHeld ? env.keysHeld() : []);
        const latched = env.takeLatchedKeys ? env.takeLatchedKeys() : [];
        const ka = keyAxes(held.concat(latched));   // a tap shorter than a tick still reaches one tick
        const locked = !!(env.pointerLocked && env.pointerLocked());
        let mx = 0, my = 0;
        if (locked) { mx = Math.round(mouseX * MOUSE_LOOK_GAIN); my = Math.round(mouseY * MOUSE_LOOK_GAIN); }
        mouseX = 0; mouseY = 0;
        const ex = [0, 0, mx, my];
        for (let i = 0; i < 4; i++) f.axes[i] = clamp127(f.axes[i] + ka[i] + ex[i]);
        if (locked) f.bits |= mouseBits;
        return f;
      },
      mouseMove: function (dx, dy) { if (env.pointerLocked && env.pointerLocked()) { mouseX += dx; mouseY += dy; } },
      mouseButton: function (button, isDown) {   // left is R2, right is L2 (6.4), only while locked
        const bit = button === 0 ? 8192 : (button === 2 ? 4096 : 0);
        if (!bit) return;
        if (isDown && env.pointerLocked && env.pointerLocked()) mouseBits |= bit; else mouseBits &= ~bit;
      },
      clear: function () { mouseX = 0; mouseY = 0; mouseBits = 0; }
    };
  }
  // ---- stick input: end ----

  // ---- virtual pad input: begin ----
  function makePadInput(env) {
    const win = env.win, doc = env.doc, shell = env.shell, dpad = env.dpad, btns = env.padBtns;
    const onLatch = env.onLatch, onUpdate = env.onUpdate;
    const ptrs = new Map();          // pointerId -> { el, bits, type }

    function ptrBits() { let b = 0; ptrs.forEach(function (v) { b |= v.bits; }); return b; }
    function clearPtrs() { if (ptrs.size) { ptrs.clear(); onUpdate(); } }
    function elContains(parent, node) {
      return !!(parent && node && (parent === node || (typeof parent.contains === 'function' && parent.contains(node))));
    }
    function padBits(target, ev, was) {   // `was`: what this finger held on the D-pad before it moved
      if (target === dpad) {
        const r = target.getBoundingClientRect();
        const hw = r.width / 2, hh = r.height / 2;
        if (!(hw > 0 && hh > 0)) return 0;
        const dx = (ev.clientX - (r.left + hw)) / hw, dy = (ev.clientY - (r.top + hh)) / hh;
        return env.fold(dx, dy, was, 0.25, 0.2);      // a finger a little beside the arm means the arm, as on a stick
      }
      return 1 << (+target.dataset.bit);
    }
    function releaseId(id) {
      if (ptrs.delete(id)) onUpdate();
    }
    function reconcileTouches(touches) {
      if (!ptrs.size) return;
      let changed = false;
      const list = touches && touches.length ? touches : null;
      if (!list) {
        ptrs.forEach(function (v, id) {
          if (v.type === 'touch') { ptrs.delete(id); changed = true; }
        });
        if (changed) onUpdate();
        return;
      }
      const byEl = new Map();
      ptrs.forEach(function (v, id) {
        if (v.type !== 'touch') return;
        let ids = byEl.get(v.el);
        if (!ids) { ids = []; byEl.set(v.el, ids); }
        ids.push(id);
      });
      byEl.forEach(function (ids, targetEl) {
        let live = 0;
        for (let i = 0; i < list.length; i++) {
          if (elContains(targetEl, list[i].target)) live++;
        }
        while (ids.length > live) {
          ptrs.delete(ids.shift());
          changed = true;
        }
      });
      if (changed) onUpdate();
    }
    function onMove(ev) {
      const p = ptrs.get(ev.pointerId);
      if (!p) return;
      if (p.type !== 'touch' && ev.buttons === 0) { releaseId(ev.pointerId); return; }
      if (p.el !== dpad) return;
      const bits = padBits(dpad, ev, p.bits);
      if (bits !== p.bits) { onLatch(bits & ~p.bits); p.bits = bits; onUpdate(); }
    }
    function onUp(ev) { releaseId(ev.pointerId); }
    function onTouchSync(ev) { reconcileTouches(ev && ev.touches); }

    function wirePointer(target) {
      target.addEventListener('pointerdown', function (ev) {
        ev.preventDefault();
        if (doc.activeElement !== shell) {
          try { shell.focus({ preventScroll: true }); } catch (e) { /* ignore */ }
        }
        try { target.setPointerCapture(ev.pointerId); } catch (e) { /* ignore */ }
        const bits = padBits(target, ev, 0);
        ptrs.set(ev.pointerId, { el: target, bits: bits, type: ev.pointerType || '' });
        onLatch(bits);
        onUpdate();
      });
      target.addEventListener('pointerup', onUp);
      target.addEventListener('pointercancel', onUp);
      target.addEventListener('lostpointercapture', onUp);
      target.addEventListener('contextmenu', function (ev) { ev.preventDefault(); });
      // Phones start text selection, the callout, double-tap zoom and edge swipes from the touch itself, which a
      // cancelled pointerdown does not stop: cancel touchstart and touchmove too (non-passive) on pad controls.
      // Pointer events still arrive, and touchend still counts as the gesture that unlocks audio.
      target.addEventListener('touchstart', function (ev) { if (ev.cancelable) ev.preventDefault(); }, { passive: false });
      target.addEventListener('touchmove', function (ev) { if (ev.cancelable) ev.preventDefault(); }, { passive: false });
    }
    wirePointer(dpad);
    btns.forEach(function (b) {
      if (b.classList && b.classList.contains('plus-only')) return;   // EP.PlusShell binds multi-touch pointer capture on Plus buttons
      wirePointer(b);
    });
    // Listen on window (capture) so releases and drags outside a control still settle even when mobile pointer
    // capture fails or drops near screen edges (left back-swipe / bottom home-indicator zones).
    win.addEventListener('pointermove', onMove, true);
    win.addEventListener('pointerup', onUp, true);
    win.addEventListener('pointercancel', onUp, true);
    // Reconcile touch pointers against the authoritative TouchList so a dropped pointerup/pointercancel on mobile
    // Safari/Chrome cannot leave a stale pointerId stuck down.
    win.addEventListener('touchstart', onTouchSync, { capture: true, passive: true });
    win.addEventListener('touchmove', onTouchSync, { capture: true, passive: true });
    win.addEventListener('touchend', onTouchSync, { capture: true, passive: true });
    win.addEventListener('touchcancel', onTouchSync, { capture: true, passive: true });

    return { ptrBits: ptrBits, clear: clearPtrs, reconcileTouches: reconcileTouches, size: function () { return ptrs.size; } };
  }
  // ---- virtual pad input: end ----

  padInput = makePadInput({
    win: window, doc: document, shell: el.shell, dpad: el.dpad, padBtns: padBtns,
    fold: foldDirs,
    onLatch: function (bits) { latched |= bits; },
    onUpdate: updateDown
  });
  const stickInput = makeStickInput({
    getGamepads: function () { return navigator.getGamepads ? navigator.getGamepads() : []; },
    keysHeld: function () { return keysDown; },
    takeLatchedKeys: function () { const a = latchedKeys; latchedKeys = []; return a; },
    pointerLocked: function () { return mouseLookOn() && document.pointerLockElement === el.screen; },
    log: function (m) { try { console.log('[pad] ' + m); } catch (e) { /* no console */ } }
  });
  // ---- mouse look (an option, off by default; 6.4): pointer lock on the screen, movement is the right stick ----
  const K_MOUSELOOK = NS + 'mouseLook';
  const mouseCapable = !EMBED && !!(window.matchMedia && window.matchMedia('(any-pointer: fine)').matches) && !!el.screen.requestPointerLock;
  let mouseLookPref = store.get(K_MOUSELOOK) === '1';
  function mouseLookOn() { return mouseCapable && mouseLookPref; }
  const mlBox = $('chkMouseLook');
  if (mlBox) {
    mlBox.checked = mouseLookPref;
    mlBox.closest('.km-mouse').dataset.can = mouseCapable ? '1' : '';
    mlBox.addEventListener('change', function () {
      mouseLookPref = mlBox.checked;
      store.set(K_MOUSELOOK, mouseLookPref ? '1' : '0');
      if (!mouseLookPref && document.exitPointerLock && document.pointerLockElement === el.screen) document.exitPointerLock();
    });
  }
  el.screen.addEventListener('click', function () {
    if (mouseLookOn() && loaded && document.pointerLockElement !== el.screen) { try { el.screen.requestPointerLock(); } catch (e) { /* refused */ } }
  });
  document.addEventListener('mousemove', function (e) { stickInput.mouseMove(e.movementX || 0, e.movementY || 0); });
  document.addEventListener('mousedown', function (e) { if (document.pointerLockElement === el.screen) { e.preventDefault(); stickInput.mouseButton(e.button, true); } });
  document.addEventListener('mouseup', function (e) { stickInput.mouseButton(e.button, false); });
  document.addEventListener('contextmenu', function (e) { if (document.pointerLockElement === el.screen) e.preventDefault(); });
  document.addEventListener('pointerlockchange', function () { if (document.pointerLockElement !== el.screen) stickInput.clear(); });

  function clearAllInput() {
    stickInput.clear();
    if (plusShell && typeof plusShell.clear === 'function') plusShell.clear();
    latchedKeys = [];
    keysDown.clear();
    recomputeKeys();
    padInput.clear();
    latched = 0;
    updateDown();
  }
  window.addEventListener('blur', clearAllInput);
  window.addEventListener('pagehide', clearAllInput);
  document.addEventListener('visibilitychange', function () { if (document.hidden) clearAllInput(); });
  window.addEventListener('pagehide', blobLeave);
  document.addEventListener('visibilitychange', function () { if (document.hidden) blobLeave(); });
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
  const keysCard = EP.KeysCard && EP.KeysCard.create({ card: el.keymap, keys: KEYMAP,
    code: function () { try { const p = lockedCart() && previewCart ? previewCart.project : currentProject(); return Object.keys(p.files).map(function (n) { return p.files[n]; }).join('\n'); } catch (e) { return ''; } },
    pad: function () { try { return Array.prototype.filter.call(navigator.getGamepads ? navigator.getGamepads() : [], function (g) { return g && g.connected && g.mapping === 'standard'; })[0] || null; } catch (e) { return null; } },
    touch: function () { return window.matchMedia('(pointer: coarse)').matches && !window.matchMedia('(any-pointer: fine)').matches; },      // (a tablet with a mouse or a keyboard case has the keys)
    screen: function () { return el.well; }, shell: function () { return el.shell; }, button: function () { return el.info; },
    safe: function () { return (inApp() && phoneView && phoneView.ins) || null; },
    floor: function () { const bar = document.querySelector('.ph-bar-el'), r = bar && bar.getClientRects().length ? bar.getBoundingClientRect() : null; return r && r.top > window.innerHeight / 2 ? r.top : window.innerHeight; } });
  function kmSet(mode) {
    kmMode = mode;
    const open = mode !== '';
    el.keymap.hidden = !open;
    document.documentElement.classList.toggle('km-open', open);      // (the handheld's column comes before the code then: the card lies over both)
    if (open && keysCard) keysCard.draw();
    el.info.setAttribute('aria-expanded', open ? 'true' : 'false');
  }
  function kmOpen(mode) { clearTimeout(kmTimer); if (kmMode === '') kmSet(mode); }
  function kmClose() { clearTimeout(kmTimer); kmSet(''); }
  function kmLeave() {
    if (kmMode !== 'hover') return;
    clearTimeout(kmTimer);
    kmTimer = setTimeout(function () { if (kmMode === 'hover') kmSet(''); }, 400);      // (the way to the card beside the handheld)
  }
  // A finger does not hover and does not open the card by focus: the card may come up over the button (a phone held sideways), the rest of the tap
  // would land on the card, and it would close again at once. A tap opens it by its click alone.
  let kmTouch = false;
  el.info.addEventListener('pointerdown', function (ev) { kmTouch = ev.pointerType !== 'mouse'; });
  el.info.addEventListener('pointerenter', function (ev) { if (ev.pointerType === 'mouse') kmOpen('hover'); });
  el.info.addEventListener('mouseleave', kmLeave);
  el.keymap.addEventListener('mouseenter', function () { clearTimeout(kmTimer); });
  el.keymap.addEventListener('mouseleave', kmLeave);
  el.info.addEventListener('focus', function () { if (!kmTouch) kmOpen('focus'); });
  el.info.addEventListener('blur', function (ev) { if (kmMode === 'focus' && !(ev.relatedTarget && el.keymap.contains(ev.relatedTarget))) kmClose(); });
  el.keymap.addEventListener('focusout', function (ev) {   // keyboard users can tab from the ? button into the card; leaving it closes a focus-opened card
    if (kmMode === 'focus' && ev.relatedTarget !== el.info && !(ev.relatedTarget && el.keymap.contains(ev.relatedTarget))) kmClose();
  });
  $('kmMore').addEventListener('click', function () {   // 2.13.5: the Docs panel at its Keys tab; keyboard users land on that tab, not on BODY
    kmClose();
    openDocs('#docsKeys').then(function () { const t = $('dxTab-keys'); if (t) t.focus({ preventScroll: true }); });   // openDocs brings the panel into view
  });
  el.info.addEventListener('click', function () {
    kmTouch = false;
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
  const unitRing = [];                  // the units of the last 300 ticks, for the p99 estimate in the meter
  const UNIT_RING_MAX = 300, UNIT_RING_MIN = 30;
  let unitRingBuild = -1;               // the build the ring belongs to: a new build (load, hot swap) starts it again
  let chordTicks = 0, waitChordRelease = false;
  let plusDirs = 0;                     // the directions the Plus shell's left stick held on the tick before
  const MENU_CHORD = 64 | 128;          // START + SELECT held ~0.4s returns to bootloader (matches Linux handheld)
  const CHORD_HOLD_TICKS = 24;
  function canTick() { return M && !signHold && !blobWait && !worldsHold && loaded && !paused && !trapped && !idle && !crashed && !document.hidden; }
  function onTrap() { showTrap(); }
  // The first picture of a game is on the screen: what the player did not have to wait for begins now, after the browser has shown it ('ember-shown' is also what the
  // staged page's worker waits for, tools/pwa/pwa_register.js).
  let gameShown = false;
  function firstShown() {
    gameShown = true;
    requestAnimationFrame(function () { setTimeout(function () { document.dispatchEvent(new Event('ember-shown')); fetchRestQuietly(); if (madeGames) madeGames.ready('launcher'); }, 0); });
  }
  function frame(now) {
    if (!M) { requestAnimationFrame(frame); return; }
    if (now > last) { acc += Math.min(now - last, 250); last = now; }   // (the first picture after a compile may carry a time from before it: that is no time to wait off)
    const t0 = performance.now();
    if (renderer.hostTurn) renderer.hostTurn();
    let steps = 0;
    while (acc >= TICK_MS && steps < 4) {
      if (canTick()) {
        const sf = stickInput.poll();
        const ps = plusShell && typeof plusShell.poll === 'function' ? plusShell.poll() : null;
        if (ps) {
          sf.bits |= (ps.bits | 0);
          if (ps.axes) {
            for (let ai = 0; ai < 4; ai++) {
              const pv = ps.axes[ai] | 0;
              const sv = sf.axes[ai] | 0;
              sf.axes[ai] = Math.abs(pv) >= Math.abs(sv) ? pv : sv;
            }
          }
          plusDirs = ps.axes ? foldDirs(ps.axes[0] | 0, ps.axes[1] | 0, plusDirs, STICK_FOLD_V, STICK_FOLD_OFF_V) : 0;
          sf.bits |= plusDirs;                 // the left stick on the glass gives the directions too, as a gamepad's does
        }
        const rawB = held() | latched | sf.bits;
        const chordHeld = (rawB & MENU_CHORD) === MENU_CHORD;
        if (waitChordRelease) {
          if ((rawB & MENU_CHORD) === 0) waitChordRelease = false;
          chordTicks = 0;
        } else if (chordHeld && !LIVE && cartId !== 'launcher' && cartById('launcher')) {
          chordTicks++;
          if (chordTicks >= CHORD_HOLD_TICKS) {
            chordTicks = 0;
            waitChordRelease = true;
            latched = 0;
            if (M && !crashed && savesFresh()) safe(function () { persistSaves(); });
            blobLeave();
            coldLoadCart('launcher');
            rebuildPicker();
            acc = 0;
            break;
          }
        } else {
          chordTicks = 0;
        }
        let b = (waitChordRelease || chordHeld) ? (rawB & ~MENU_CHORD) : rawB;
        if (coldWaitId !== null) { coldMask = -1; b = 0; }                 // a game is on its way: no buttons for the cart on screen
        else if (coldMask) { coldMask &= rawB; b &= ~coldMask; }           // and afterwards none of those still held, until they are let go
        const tt = performance.now();
        if (renderer.hostBeforeTick) safe(function () { renderer.hostBeforeTick(M); });   // before(): the picture before lives on the chip, the core must not work it out
        const rc = safe(function () { return tickCore(b, sf.axes); });
        if (renderer.hostBusy) renderer.hostBusy(performance.now() - tt);   // a slow tick is not a slow picture
        // a cart that reads before() needs the picture of EVERY tick on the chip: a tick that another follows before the frame is drawn is drawn now
        if (rc === 0 && steps < 3 && acc >= 2 * TICK_MS && renderer.shadeTick && !crashed) safe(function () { renderer.shadeTick(M, display()); });
        safe(function () { blobPoll(false); });
        safe(regionPoll);
        latched = 0;
        if (rc !== ABORT) {
          tickMsSum += performance.now() - tt; tickN++;
          const bid = stat(10); if (bid !== unitRingBuild) { unitRing.length = 0; unitRingBuild = bid; }
          unitRing.push(stat(1)); if (unitRing.length > UNIT_RING_MAX) unitRing.shift();
          if (bootWatchdogArmed) {
            bootWatchdogArmed = false;
            if (rc !== 0 && cartId === 'launcher' && cartMarket) {
              cartMarket.quarantineBootloaderOverride('override trapped on tick 1');
              coldLoadCart('launcher');
              acc = 0;
              break;
            }
            if (cartMarket) cartMarket.clearBootloaderWatchdog();
          }
          afterCall(true);
          if (cartMarket) cartMarket.poll();
          if (consumePendingLaunch()) { acc = 0; break; }
          if (rc === 1) onTrap();
          else if (rc === 2) { idle = true; refreshChip(); }
        }
      }
      acc -= TICK_MS; steps++;
      if (performance.now() - t0 > 8) { acc = 0; break; }
    }
    if (steps === 4) acc = 0;
    let drew = false;
    if (!crashed) {                                  // draws only when something changed (spec 7.4): the bytes, the level, the prefs
      safe(syncPalette);                             // the cart's own 16 colours: marks the frame, the draw below shows them
      renderer.clock(steps);                         // the cart frames run: the clock of Calm's colour guard
      const d0 = safe(display), d = d0 === ABORT ? null : d0;
      const r = d0 === ABORT ? ABORT : safe(function () { return renderer.draw(framebuffer(), d || { level: 100, plane: null }, M); });
      if (d0 !== ABORT) updateBlChip(d, now);
      if (signEnds) signTurn(now, r === true);
      if (r === true) { drew = true; if (!gameShown && loaded && el.loading.hidden) firstShown(); }
      if (steps && r !== ABORT && now - perfAt > 250) updatePerf(now);
    }
    renderer.frame(now, drew);
    if (now - gpuNoteAt > 400) updateGpuNote(now);
    compileStep(performance.now() - t0);
    requestAnimationFrame(frame);
  }
  // The shader guard's news for the player (shader.js: stopped the device last time, too slow, refused to build): plain words over the screen, with TRY AGAIN.
  // CARRY ON closes the note for good for this game and this cause (the game plays on under it; a note that came back would hide the screen of a slow device for ever).
  let gpuNoteAt = 0, gpuNoteKind = '', gpuGate = null;
  function updateGpuNote(now) {
    gpuNoteAt = now;
    const note = $('gpuNote');
    if (!note || !renderer || !renderer.shadeNotice) return;
    let kind = '';
    try { kind = renderer.shadeNotice() || ''; } catch (e) { kind = ''; }
    if (kind === gpuNoteKind) return;
    gpuNoteKind = kind;
    if (!kind || !window.EPS || !EPS.notices || !EPS.notices[kind] || !EPS.NoticeGate) { note.hidden = true; return; }
    if (!gpuGate) gpuGate = EPS.NoticeGate();
    const g = gpuGate.look(cartId, kind);
    if (g.log) {
      let why = '';      // for the author: what the browser's shader compiler, or our own renderer, said
      try { why = kind === 'refused' && renderer.shadeInfo ? String(renderer.shadeInfo().error || '').split('\n')[0].slice(0, 200) : ''; } catch (e) { why = ''; }
      addLog(EPS.notices[kind] + (why ? ' The reason: ' + why : ''), 'warn');
    }
    if (!g.show) { note.hidden = true; return; }
    $('gpuMsg').textContent = EPS.notices[kind];
    note.dataset.kind = kind;
    note.hidden = false;
  }
  function gpuCarryOn() {
    const note = $('gpuNote');
    if (!note) return;
    if (gpuGate && !note.hidden) gpuGate.carryOn(cartId, note.dataset.kind || '');
    note.hidden = true;
  }
  function gpuTryAgain() {
    const note = $('gpuNote');
    if (note) note.hidden = true;
    gpuNoteKind = '';
    if (renderer && renderer.shadeRetry) renderer.shadeRetry();
    gpuNoteAt = performance.now() + 1500;    // a moment before the next look: the first pictures of the new run are not yet timed
  }
  function updatePerf(now) {
    perfAt = now;
    keepPicture(now);
    if (!loaded || idle) { el.perf.textContent = ''; return; }
    const u = stat(1);
    const us = u >= 1000 ? Math.round(u / 1000) + 'k' : String(u);
    const ms = tickN ? tickMsSum / tickN : 0;
    let txt = us + ' u ' + MID + ' ' + ms.toFixed(2) + ' ms ' + MID + ' ' + backendName(), over = '';
    if (unitRing.length >= UNIT_RING_MIN && EP.Editor && EP.Editor.tickCost) {   // the p99 tick on the handheld and in the browser
      const pt = EP.Editor.tickCost.perfText(unitRing, stat(16) === 3);
      txt += ' ' + MID + ' ' + pt.text; over = pt.over;
    }
    el.perf.textContent = txt;
    el.perf.classList.toggle('perf-warn', over !== '');
    el.perf.title = over ? 'This game\'s p99 tick is over one frame (16.7 ms) on the ' + (over === 'both' ? 'handheld and in the browser' : over) +
      ' (estimated from its units: about 5.4 ns a unit on the ANS13, about ' + (stat(16) === 3 ? '1.3 ns in the browser, compiled to WebAssembly' : '22 ns in the browser, on the interpreter') + ').'
      : 'units of the last tick, the mean ms per tick here, and the p99 tick estimated on the handheld (about 5.4 ns a unit) and in the browser (about 22 ns a unit)';
    tickMsSum = 0; tickN = 0;
  }
  document.addEventListener('visibilitychange', function () {
    if (document.hidden) { persistDraft(); if (audioWake) audioWake.sleep(); }
    else { last = performance.now(); acc = 0; if (audioWake) audioWake.wake(); if (renderer) renderer.invalidate(); }
  });

  window.addEventListener('pagehide', persistDraft);
  window.addEventListener('pagehide', persistView);
  document.addEventListener('visibilitychange', function () { if (document.hidden) persistView(); });

  // ---- module loading (spec 4.B.2) ---------------------------------------------------------------------------
  function loadScript(src) {
    return new Promise(function (resolve, reject) {
      const s = document.createElement('script');
      const stamp = document.querySelector('meta[name="ember-build"]');   // set by the staging script; absent in the repo page
      s.src = stamp && src.indexOf('?') < 0 ? src + '?v=' + encodeURIComponent(stamp.content) : src;
      s.onload = function () { resolve(); };
      s.onerror = function () { reject(new Error('could not load ' + src)); };
      document.head.appendChild(s);
    });
  }
  function loadStyle(src) {                          // a stylesheet loaded on first use, stamped like the lazy scripts
    return new Promise(function (resolve, reject) {
      const l = document.createElement('link');
      const stamp = document.querySelector('meta[name="ember-build"]');
      l.rel = 'stylesheet';
      l.href = stamp ? src + '?v=' + encodeURIComponent(stamp.content) : src;
      l.onload = function () { resolve(); };
      l.onerror = function () { reject(new Error('could not load ' + src)); };
      document.head.appendChild(l);
    });
  }
  // ---- sprite editor hooks (docs/planning/plan_SPRITE_EDITOR.md 2.8); the pixel panel itself loads on first use ----
  let spriteUIp = null;
  function loadSpriteUI() {                          // loadScript is not memoised: keep the promise, and forget it when the load fails
    if (window.EP && EP.SpriteUI) return Promise.resolve();
    if (!spriteUIp) spriteUIp = loadScript('ide_sprite_ui.js').catch(function (e) { spriteUIp = null; throw e; });
    return spriteUIp;
  }
  function palette() {                               // the raw 16 colours (RGBA bytes) once a module is loaded, else rgba is null
    let rgba = null;
    try { if (M && M._ec_palette_rgba) { const p = M._ec_palette_rgba(); rgba = M.HEAPU8.slice(p, p + 64); } } catch (e) { rgba = null; }
    let names = PALETTE_NAMES.slice();
    const own = !!rgba && !paletteIsConsole();
    if (own) {               // the game shows colours of its own: its names for them (from its palette text), else the hex
      const text = Object.keys(session.texts).map(function (k) { return k === session.active && editor ? editor.getValue() : session.texts[k]; }).join('\n');
      const given = EP.Lex && EP.Lex.paletteNames ? EP.Lex.paletteNames(text) : {};
      names = [];
      for (let i = 0; i < 16; i++) {
        const hex = [rgba[i * 4], rgba[i * 4 + 1], rgba[i * 4 + 2]].map(function (v) { return (v < 16 ? '0' : '') + v.toString(16); }).join('');
        names.push(given[hex] || hex);
      }
    }
    return { rgba: rgba, names: names, own: own };
  }
  // ---- Music panel hook (plan_MUSIC_KIT 2.7): begin ----
  function installMusicHook(env) {
    // Everything the hook touches comes through env (music_ui_test runs this very text in a vm that holds only Promise and String).
    // env = { EP, el: {musicPanel, musicBody}, loadScript(src) -> Promise, getAudio(), getPrefs(), getPaused(), setPaused(v),
    //         refreshChip(), editor, getCartId(), addLog(m, cls), palette(), otherFiles() -> [{ path, text }], openFile(path, then) }
    var EP = env.EP, el = env.el;
    var musicUI = null, musicLoading = false, musicHeld = false, musicWasPaused = false;
    var musicHost = {
      audio: {
        play: function (ev) { var audio = env.getAudio(); if (audio) audio.play(ev); },
        console: function () { return env.secondConsole ? env.secondConsole() : Promise.resolve(null); },      // a console of its own for the tune: what one hears is the engine
        drain: function (M2) { if (env.drain) env.drain(M2); },
        running: function () { var audio = env.getAudio(); return !!audio && audio.running(); },
        muted: function () { return !!env.getPrefs().muted; },
        musicOff: function () { return !!env.getMusicOff && !!env.getMusicOff(); }       // option B's toolbar switch is off (the audition plays anyway)
      },
      hold: function (on) {
        if (on && !musicHeld) { musicHeld = true; musicWasPaused = env.getPaused(); env.setPaused(true); env.refreshChip(); }
        else if (!on && musicHeld) { musicHeld = false; env.setPaused(musicWasPaused); env.refreshChip(); }
      },
      readOnly: function () { return env.editor.ext.ta.readOnly; },
      cartId: function () { return env.getCartId(); },
      log: function (m) { env.addLog(m, 'warn'); },
      palette: env.palette,
      otherFiles: function () { return env.otherFiles ? env.otherFiles() : []; },
      openFile: function (path, then) { if (env.openFile) env.openFile(path, then); },
      goTo: function (path, line) { if (env.goTo) env.goTo(path, line); }
    };
    el.musicPanel.addEventListener('toggle', function () {
      if (!el.musicPanel.open) { if (musicUI) musicUI.hide(); return; }
      if (musicUI) { musicUI.show(); return; }
      if (musicLoading) return;
      musicLoading = true;
      env.loadScript('music_kit.js').then(function () { return env.loadScript('music_find.js'); }).then(function () { return env.loadScript('music_ear.js'); }).then(function () { return env.loadScript('ide_music.js'); }).then(function () {
        musicUI = EP.MusicUI.mount(el.musicBody, env.editor.ext, musicHost);
        if (el.musicPanel.open) musicUI.show();                      // the panel may have closed while loading
      }).catch(function (e) {
        musicLoading = false;
        el.musicBody.textContent = 'The Music tool could not load: ' + String((e && e.message) || e);
      });
    });
    // Esc on the panel's own summary line stops an audition (the body handles its own Esc, 2.11); with no audition it passes on
    el.musicPanel.addEventListener('keydown', function (ev) {
      if (ev.key !== 'Escape' || !musicHeld || !musicUI) return;
      musicUI.stop();
      ev.preventDefault(); ev.stopPropagation();
    });
    // the Run/Pause click rule: a click during an audition ends it and leaves the console running
    function onRunPause() {
      if (musicHeld) { musicHeld = false; if (musicUI) musicUI.stop(); env.setPaused(false); env.refreshChip(); return true; }
      return false;
    }
    // a cart switch: call it after the new cart is loaded into the editor. Hide stops any audition; show() runs again at
    // once if the panel is still open, so the panel follows the new cart (its tune list, roll and visibility listener)
    function onCartSwitch() {
      if (!musicUI) return;
      musicUI.hide();
      if (el.musicPanel.open) musicUI.show();
    }
    return { musicHost: musicHost, onCartSwitch: onCartSwitch, onRunPause: onRunPause, ui: function () { return musicUI; }, held: function () { return musicHeld; } };
  }
  // ---- Music panel hook: end ----
  // ---- Tilemap panel hook: begin ----
  function installTilemapHook(env) {
    // Everything the hook touches comes through env so tests can run this block in an isolated vm context.
    // env = { EP, el: {tilemapPanel, tilemapBody, btnMap}, doc, isEmbed, loadScript(src) -> Promise, editor,
    //         getCartId(), getActivePath(), addLog(m, cls), palette(), otherFiles(), openFile(path, then),
    //         jumpTo(line), compileNow(), show() }
    var EP = env.EP, el = env.el;
    var tilemapUI = null, loading = false, pendingCaret = false;
    var tilemapHost = {
      readOnly: function () { return env.editor.ext.ta.readOnly; },
      cartId: function () { return env.getCartId(); },
      activePath: function () { return env.getActivePath ? env.getActivePath() : 'main.ember'; },
      log: function (m) { env.addLog(m, 'warn'); },
      palette: env.palette,
      otherFiles: function () { return env.otherFiles ? env.otherFiles() : []; },
      openFile: function (path, then) { if (env.openFile) env.openFile(path, then); },
      jumpTo: function (line) { if (env.jumpTo) env.jumpTo(line); },
      compileNow: function () { if (env.compileNow) env.compileNow(); }
    };
    function ensureLoaded() {
      if (tilemapUI) {
        tilemapUI.show();
        if (pendingCaret) { pendingCaret = false; tilemapUI.selectAtCaret(); }
        return;
      }
      if (loading) return;
      loading = true;
      env.loadScript('ide_tilemap.js').then(function () { return env.loadScript('ide_tilemap_ui.js'); }).then(function () {
        tilemapUI = EP.TilemapUI.mount(el.tilemapBody, env.editor.ext, tilemapHost);
        if (el.tilemapPanel.open) {
          tilemapUI.show();
          if (pendingCaret) { pendingCaret = false; tilemapUI.selectAtCaret(); }
        }
      }).catch(function (e) {
        loading = false;
        el.tilemapBody.textContent = 'The Map editor could not load: ' + String((e && e.message) || e);
      });
    }
    function openFromTrigger() {
      if (env.isEmbed) return;
      pendingCaret = true;
      env.show();
      ensureLoaded();
    }
    el.tilemapPanel.addEventListener('toggle', function () {
      if (!el.tilemapPanel.open) { if (tilemapUI) tilemapUI.hide(); return; }
      ensureLoaded();
    });
    if (el.btnMap) el.btnMap.addEventListener('click', function () { pendingCaret = true; ensureLoaded(); });   // (the tab itself shows the panel)
    if (env.doc) {
      env.doc.addEventListener('keydown', function (ev) {
        if (!ev.altKey || ev.ctrlKey || ev.metaKey || env.isEmbed) return;
        var k = String(ev.key || '').toLowerCase();
        if (ev.code === 'KeyM' || k === 'm') {
          ev.preventDefault();
          openFromTrigger();
        }
      });
    }
    function onCartSwitch() {
      if (!tilemapUI) return;
      tilemapUI.onCartSwitch();
    }
    return { tilemapHost: tilemapHost, onCartSwitch: onCartSwitch, open: openFromTrigger, ui: function () { return tilemapUI; } };
  }
  // ---- Tilemap panel hook: end ----
  // ---- Palette panel hook: begin ----
  // The cart's own 16 colours (ide_palette.js, loaded on first use like the sprite panel). The panel writes one ext.apply per change: the hot swap shows it.
  function installPaletteHook(env) {
    var EP = env.EP, el = env.el, ui = null, loading = false;
    var host = {
      text: function () { return env.editor.textarea.value; },
      readOnly: function () { return env.editor.ext.ta.readOnly; },
      palette: env.palette,
      consoleColours: env.consoleColours,
      otherFiles: env.otherFiles,
      openFile: env.openFile,
      reset: env.reset,
      log: function (m) { env.addLog(m, 'warn'); }
    };
    function ensureLoaded() {
      if (ui) { ui.render(); return; }
      if (loading) return;
      loading = true;
      env.loadScript('ide_palette.js').then(function () {
        ui = EP.Palette.mount(el.paletteBody, env.editor.ext, host);
        loading = false;
      }).catch(function (e) {
        loading = false;
        el.paletteBody.textContent = 'The Palette panel could not load: ' + String((e && e.message) || e);
      });
    }
    el.palettePanel.addEventListener('toggle', function () { if (el.palettePanel.open) ensureLoaded(); });
    return { ui: function () { return ui; }, onCartSwitch: function () { if (ui) ui.render(); } };
  }
  // ---- Palette panel hook: end ----
  // the wall of sprites (ui_sprites.js), and the pixel editor over it. Opened from the code (the chip, Alt+P) the editor goes back to the code when it closes.
  let spriteWall = null;
  function installSprites() {
    spriteWall = EP.SpriteWall.create({ body: $('spritesBody'), ext: editor.ext, readOnly: function () { return editor.ext.ta.readOnly; }, colours: function () { return palette().rgba; },
      visible: function () { return !!$('spritesPanel').open; }, openFile: switchTo, edit: function (off) { EP.Sprite.openAt(off); },
      files: function () { return { texts: currentProject().files, entry: session.entry, active: session.active }; } });
    $('spritesPanel').addEventListener('toggle', function () { if ($('spritesPanel').open) spriteWall.show(); });
  }
  function onSprites(on, how, reason) {
    if (on) { if (!$('spritesPanel').open) workspace.show('sprites'); return; }
    if (reason === 'tab') { if ($('spritesPanel').open) spriteWall.show(); return; }
    if (how === 'button') spriteWall.show();
    else if (inApp()) phone.showCode(); else workspace.show('code');
  }
  function status() { return { chip: el.chip.textContent, text: el.status.textContent }; }
  function compileNow() { compile('edit'); }
  async function tryModule(file, name) {
    await loadScript(file);
    const f = window[name];
    if (typeof f !== 'function') throw new Error(name + ' is not defined by ' + file);
    const m = await f();
    factory = f; factoryName = name;
    return m;
  }
  async function loadModule() {
    if (MOCK) return tryModule('dev/mock_console.js', 'createEmberConsole');
    if (HASH !== '#js' && QS.get('js') !== '1') {
      if (window.EmberStart && EmberStart.program) {
        try { const p = await EP.Load.program(loadScript); factory = p.make; factoryName = 'createEmberConsole'; if (!EMBED && !LIVE && store.ls()) madeGames = EP.Load.made(p.build); return p.M; }
        catch (e) { addLog('the program in two halves: ' + String((e && e.message) || e) + '; taking the single file', 'warn'); }
      }
      try { return await tryModule('ember_console.js', 'createEmberConsole'); }
      catch (e) { addLog('primary module failed: ' + String((e && e.message) || e), 'warn'); }
    }
    usingJS = true;
    return tryModule('ember_console_js.js', 'createEmberConsoleJS');
  }

  // ---- toolbar -------------------------------------------------------------------------------------------------
  function savePrefs() {
    store.set(K_PREFS, JSON.stringify({ cart: prefs.cart, keep: el.keep.checked, interp: prefs.interp, screen: prefs.screen, floor: prefs.floor, calm: calmTouched ? prefs.calm : undefined, fx: prefs.screen !== 'off', muted: prefs.muted, vol: prefs.vol, music: prefs.music, shellModel: prefs.shellModel }));
  }
  function loadPrefs() {
    try {
      const o = JSON.parse(store.get(K_PREFS) || 'null');
      if (o && typeof o === 'object') {
        if (typeof o.cart === 'string') prefs.cart = o.cart;
        if (typeof o.keep === 'boolean') prefs.keep = o.keep;
        if (typeof o.interp === 'boolean') prefs.interp = o.interp;
        if (typeof o.screen === 'string' && SCREENS.indexOf(o.screen) >= 0) prefs.screen = o.screen;
        else if (o.fx === false) prefs.screen = 'off';               // the old fx toggle: off stays off, on becomes the default look
        if (typeof o.floor === 'number' && FLOORS.indexOf(o.floor) >= 0) prefs.floor = o.floor;
        if (typeof o.calm === 'boolean') { prefs.calm = o.calm; calmTouched = true; }
        if (typeof o.muted === 'boolean') prefs.muted = o.muted;
        if (typeof o.music === 'boolean') prefs.music = o.music;
        if (typeof o.vol === 'number' && o.vol >= 0 && o.vol <= 1) prefs.vol = o.vol;
        if (o.shellModel === 'auto' || o.shellModel === 'pocket' || o.shellModel === 'plus') prefs.shellModel = o.shellModel;
      }
    } catch (e) { /* defaults */ }
  }
  function hasPlusShell() { return !!(window.EP && EP.PlusShell); }
  function currentShellSource(c) {
    if (cartReady && session && session.entry && session.order && session.order.length) {
      return textOf(session.entry) || '';
    }
    if (c && typeof c.orig === 'string') return c.orig;
    return '';
  }
  function computeShell(c, srcOverride) {
    const cart = c || (cartReady ? cartById(cartId) : null);
    const src = typeof srcOverride === 'string' ? srcOverride : currentShellSource(cart);
    const unmodified = !cart || !cartReady || isOriginalNow();
    const rawMarket = unmodified && cart && typeof cart.shell === 'string' ? cart.shell.trim().toLowerCase() : '';
    const marketShell = rawMarket === 'plus' || rawMarket === 'pocket' ? rawMarket : '';
    const override = shellOverride === 'plus' || shellOverride === 'pocket' ? shellOverride : '';
    if (hasPlusShell() && typeof EP.PlusShell.resolveShell === 'function') {
      return EP.PlusShell.resolveShell({
        override: override,
        marketShell: marketShell,
        sourceText: src,
        cartId: cart ? cart.id : cartId
      });
    }
    return override || marketShell || 'pocket';
  }
  function syncShellRadios() {
    if (!el.screenPop) return;
    Array.prototype.forEach.call(el.screenPop.querySelectorAll('input[name="shellModel"]'), function (r) {
      r.checked = r.value === shellOverride;
    });
  }
  function applyShell(c, srcOverride) {
    const prev = activeShell;
    const next = computeShell(c, srcOverride);
    activeShell = next === 'plus' ? 'plus' : 'pocket';
    if (plusShell && typeof plusShell.setShell === 'function') {
      plusShell.setShell(activeShell, true);
    }
    syncShellRadios();
    if (prev !== activeShell && phone) phone.resize();
    if (prev !== activeShell && renderer) relayout();
    return activeShell;
  }
  let holdSeen = false, lastCompiledSrc = null;   // snippet hold bookkeeping (see onHold / onChange)
  let draftDirty = false;              // an edit not yet written: only such a tab may write or delete the draft
  let cartReady = false;               // a cart has been cold-loaded: only then does the editor text belong to cartId
  // Stores what was typed; before that, what another window stored meanwhile is taken over or put aside. False when that other text stands in the store and
  // there is no room to put it aside: it is not written over, and what was typed here stays in this window (tried again the next time).
  function persistDraft() {
    clearTimeout(draftTimer);
    if (!cartReady || !editor || !editor.getValue) return true;
    if (!draftDirty && (restoredPending || editor.composing())) return true;   // what is on screen is not the draft yet: nothing is changed under it
    const may = twins.settle();
    const typed = draftDirty;
    draftDirty = false;
    if (typed) { session.texts[session.active] = editor.getValue(); if (cartId.indexOf('my_') === 0) store.set(keyChanged(cartId), String(Date.now())); }
    if (twins.gone()) return !typed || storeAgain();
    session.order.forEach(function (p) {
      if (!(typed && p === session.active) && !store.held(keyOfFile(p))) return;
      if (may) writeText(p, session.texts[p]); else store.hold(keyOfFile(p), session.texts[p]);
    });
    return may;
  }
  function keyOfFile(p) { return p === session.entry ? keyDraft(cartId) : cartStore.keys.fdraft(cartId, p); }
  function writeText(p, text) { if (p === session.entry) cartStore.writeEntry(cartId, text, cartOrig()); else cartStore.writeFile(cartId, p, text, cartOrig()); }

  // ---- the same cart open in another window (two_windows.js; docs/planning/plan_RETRO_CONSOLE.md, "Two windows") ------------------------------------
  // What is typed in one window is stored within a second and when the window is left; the others hear of it at once, and a window in which nothing was
  // typed shows it. What was typed in both is never written over: one text stays, the other is a kept project (Restore in the Log and in the line over the page).
  function mineNow(whole) {                        // the files as this window shows them, and which hold something typed here that is in no store
    const unsaved = {};
    session.order.forEach(function (p) { if (whole || (p === session.active && draftDirty) || store.held(keyOfFile(p))) unsaved[p] = true; });
    return { files: currentProject().files, order: session.order.slice(), unsaved: unsaved };
  }
  function showFromOther(plan) {
    const was = session.active, text = textOf(was);
    Object.keys(plan.texts).forEach(function (p) { if (p !== was) session.texts[p] = plan.texts[p]; });
    session.order = plan.order.slice();
    plan.gone.forEach(function (p) { if (p !== was) { delete session.texts[p]; delete session.view[p]; session.recovered.delete(p); } });
    plan.recovered.forEach(function (p) { session.recovered.add(p); });
    if (session.order.indexOf(was) < 0) {          // removed there, or renamed: then the file that has its text now is the one
      const to = session.order.find(function (p) { return p !== session.entry && session.texts[p] === text; });
      session.tabs = session.tabs.map(function (p) { return p === was && to ? to : p; });
      delete session.texts[was]; delete session.view[was]; session.recovered.delete(was);
      EP.Ui.closeAsk();
      if (to) { editor.renameBuffer(bufKey(was), bufKey(to)); session.active = to; } else showFile(session.entry);
    } else if (Object.prototype.hasOwnProperty.call(plan.texts, was)) {
      session.texts[was] = plan.texts[was];
      editor.replaceAll(plan.texts[was], { notify: false, kind: 'other', follow: true });   // one undo step, the caret stays at its words
    }
    session.tabs = session.tabs.filter(function (p, i, all) { return session.order.indexOf(p) >= 0 && all.indexOf(p) === i; });
    if (session.tabs.indexOf(session.active) < 0) session.tabs.push(session.active);
    refreshFiles();
    if (plan.recovered.length) cartStore.writeManifest(cartId, manifestNow(), cartOrig());
    compileOther(450);
  }
  // another window is compiling this cart now, or hangs in it: its text is not taken over before that is through
  function otherCompiles() {
    let m = null;
    try { m = JSON.parse(store.get(K_COMPILING) || 'null'); } catch (e) { m = null; }
    return !!m && m.cart === cartId;
  }
  function compileOther(ms, tries) {
    clearTimeout(compileTimer);
    compileTimer = setTimeout(function () { if (!otherCompiles()) compile('edit'); else if (!(tries > 40)) compileOther(500, (tries || 0) + 1); }, ms);
  }
  let otherTimer = 0, otherTries = 0;
  function lookSoon(ms) { if (!otherTimer) otherTimer = setTimeout(lookNow, ms); }
  function lookNow() {
    otherTimer = 0;
    if (!cartReady || !editor || document.hidden) return;   // a hidden window looks when it is shown again
    if (!draftDirty && otherCompiles()) { if (otherTries++ < 40) lookSoon(300); return; }
    otherTries = 0;
    if (!draftDirty && editor.composing()) { lookSoon(300); return; }
    persistDraft();
  }
  // everything of the cart on screen is stored, as it is shown here
  function storeWhole() { return writeProjectTo(cartId, cartOrig(), currentProject().files, session.tabs.slice(), session.active); }
  // the store holds nothing of the cart any more (it was deleted in another window, or everything was cleared): typing here brings it back whole
  function storeAgain() {
    const c = cartById(cartId);
    if (!c || !twins.settle(true)) { session.order.forEach(function (p) { store.hold(keyOfFile(p), session.texts[p]); }); return false; }
    if (c.user && !myCarts.has(c.id)) {
      c.title = freeTitle(c.title, c.id);
      if (!myCarts.add({ id: c.id, title: c.title, from: c.from || 'import', at: Date.now() })) say2('Browser storage did not take ' + c.title + ' into My games again: free some browser storage or delete a game.', 'err');
    }
    storeWhole();
    if (c.user) c.listed = myCarts.has(c.id);
    twins.open(cartId, cartOrig());
    windowLine(null);
    rebuildPicker();
    return true;
  }
  // one line over the page, as for a store that does not answer (storeLine): nothing moves when it comes, and nothing waits for an answer
  function windowLine(text, buttons) {
    let b = document.getElementById('windowLine');
    if (!text) { if (b) b.hidden = true; return; }
    if (!b) { b = document.createElement('div'); b.id = 'windowLine'; b.className = 'newer-build store-line window-line'; b.setAttribute('role', 'status'); }
    b.textContent = '';
    const t = document.createElement('span'); t.textContent = text; b.appendChild(t);
    (buttons || []).concat([['OK', function () { windowLine(null); }]]).forEach(function (x) {
      const k = document.createElement('button'); k.type = 'button'; k.textContent = x[0]; k.addEventListener('click', x[1]); b.appendChild(k);
    });
    document.body.appendChild(b);                    // the last one in the page: it stands clear of another line that is shown (console.css)
    b.hidden = false;
  }
  function tellOther(what, x) {
    if (what === 'badlist') { logBadManifest(); return; }
    const id = cartId, name = titleOf(id);
    const text = what === 'there' ? name + ' was also changed in another window. What was typed there is kept.'
      : what === 'here' ? name + ' now shows what was typed in another window. What stood here is kept.'
      : what === 'back' ? x.join(', ') + (x.length > 1 ? ' were' : ' was') + ' removed in another window. You typed here, so ' + (x.length > 1 ? 'they stay.' : 'it stays.')
      : what === 'spare' ? 'a part of what was typed in another window was replaced here. A copy of it as it was is kept.'
      : what === 'deleted' ? name + ' was deleted in another window. Type on, or press Keep it, to have it back.'
      : 'Browser storage is full, and another window stored other text of ' + name + '. What you type here stays only in this window until there is room.';
    if (what === 'there' || what === 'here' || what === 'spare') {
      const back = function () { windowLine(null); restoreProject(id, x.key, x.raw); };
      if (what !== 'spare') windowLine(text, [['Bring it back', back]]);
      addStuckLog(text, id, back, x.key, x.raw, 'Restore the project', 'project');
      return;
    }
    windowLine(text, what === 'deleted' ? [['Keep it', function () { windowLine(null); if (cartId === id && twins.gone()) storeAgain(); }]] : []);
    addLog(text, 'warn');
  }
  // the list of My carts as the other windows left it: new ones, new names, and the deleted ones gone (the one on screen stays until it is left)
  function syncMyCarts() {
    if (!myCarts || EMBED || LIVE || !cartReady) return;
    const list = myCarts.list(), found = list.carts, text = function () { return carts.map(function (c) { return c.id + ' ' + c.title; }).join('\n'); }, was = text();
    logBadCarts(list);
    found.forEach(function (m) {
      const c = cartById(m.id);
      if (!c) carts.push({ id: m.id, title: m.title, orig: '', user: true, from: m.from, listed: !m.recovered });
      else if (c.user) { c.title = m.recovered ? c.title : m.title; c.from = m.from; c.listed = c.listed || !m.recovered; }
    });
    carts = carts.filter(function (c) { return !c.user || c.id === cartId || found.some(function (m) { return m.id === c.id; }); });
    if (text() !== was) { rebuildPicker(); refreshSavesUi(); }
  }
  if (!EMBED && !LIVE) {
    window.addEventListener('storage', function (e) {
      if (e.key === null || e.key === NS + 'mycarts') setTimeout(syncMyCarts, 100);
      if (twins.event(e.key, e.newValue) || e.key === NS + 'mycarts') lookSoon(60);   // a moment later: one step there writes several keys
    });
    const shown = function () { if (!document.hidden && cartReady) { syncMyCarts(); lookSoon(0); } };   // the browser tells a page it had set aside (Back, a long sleep) nothing, or late
    document.addEventListener('visibilitychange', shown);
    window.addEventListener('pageshow', shown);
    window.addEventListener('focus', shown);
    window.addEventListener('blur', function () { persistDraft(); });   // what was typed here is stored before the first key in the next window
  }
  let shownScreen = null;
  function applyScreen() {
    Array.prototype.forEach.call(el.screenPop.querySelectorAll('input[name=scr]'), function (r) { r.checked = r.value === prefs.screen; });
    Array.prototype.forEach.call(el.screenPop.querySelectorAll('input[name=flr]'), function (r) { r.checked = +r.value === prefs.floor; });
    el.calmChk.checked = prefs.calm;
    syncShellRadios();
    renderer.setCalm(prefs.calm);
    renderer.setFloor(prefs.floor);
    if (prefs.screen !== shownScreen) { shownScreen = prefs.screen; renderer.setScreen(prefs.screen); }   // a preset change resets the quality ladder; Calm and floor do not
  }
  function applySoundButton() {
    el.sound.setAttribute('aria-pressed', prefs.muted ? 'true' : 'false');
    el.sound.textContent = EMBED ? (prefs.muted ? 'Muted' : 'Sound') : prefs.muted ? 'Sound is off' : 'Sound is on';
    el.mute.setAttribute('aria-pressed', prefs.muted ? 'true' : 'false');
    el.mute.title = prefs.muted ? 'Sound on (M)' : 'Mute (M)';
    audio.setMuted(prefs.muted);
  }
  function applyMusicButton() {                     // shown only with ?mfirst=1, until the user rules (plan_PHASE2 U2)
    el.musicBtn.hidden = !MFIRST;
    el.musicBtn.setAttribute('aria-pressed', prefs.music ? 'false' : 'true');
    el.musicBtn.textContent = prefs.music ? 'Music' : 'Music off';
  }
  function powerCycle() {
    if (window.matchMedia && window.matchMedia('(prefers-reduced-motion: reduce)').matches) return;
    el.stack.classList.remove('cycle');
    void el.stack.offsetWidth;
    el.stack.classList.add('cycle');
  }

  // a pointer click hands focus back to the shell so Space (the A key) reaches the game; keyboard activation keeps focus
  function handBack(ev) { if (ev && ev.detail > 0) { try { el.shell.focus({ preventScroll: true }); } catch (e) { /* ignore */ } } }
  el.run.addEventListener('click', function (ev) { if (musicHook && musicHook.onRunPause(ev)) { handBack(ev); return; } paused = !paused; if (paused && plusShell && typeof plusShell.clear === 'function') plusShell.clear(); refreshChip(); handBack(ev); });
  el.reset.addEventListener('click', function (ev) { compile('reset'); handBack(ev); });
  el.keep.addEventListener('change', savePrefs);
  el.interp.addEventListener('change', function () { prefs.interp = el.interp.checked; applyBackend(); savePrefs(); });
  // the handheld's own settings, beside the handheld: what is changed is seen at once
  let screenDlg = null;
  function openScreen(back) { if (!screenDlg) screenDlg = EP.Ui.open({ title: 'Screen and sound', cls: 'dlg-screen', node: el.screenPop, back: back || el.fxBtn, focus: 'input[name=scr]:checked', onClose: function () { screenDlg = null; } }); }
  el.fxBtn.addEventListener('click', function () { if (screenDlg) screenDlg.close(); else openScreen(); });
  el.screenPop.addEventListener('change', function (ev) {
    const t = ev.target;
    if (t.name === 'scr') prefs.screen = t.value;
    else if (t.name === 'flr') prefs.floor = +t.value;
    else if (t === el.calmChk) { prefs.calm = t.checked; calmTouched = true; }
    else if (t.name === 'shellModel') {
      const v = t.value === 'plus' || t.value === 'pocket' ? t.value : 'auto';
      shellOverride = v;
      prefs.shellModel = v;
      applyShell();
      savePrefs();
      return;
    }
    applyScreen(); savePrefs();
  });
  function toggleMute() {
    if (audioWake.soundClick()) { prefs.muted = !prefs.muted; applySoundButton(); savePrefs(); }
    audioWake.note();
  }
  // Sound in the settings and the speaker button on the handheld are one setting; M does the same while the game has the keys
  el.sound.addEventListener('click', function (ev) { toggleMute(); if (EMBED) handBack(ev); });
  el.mute.addEventListener('click', function (ev) { toggleMute(); handBack(ev); });
  document.addEventListener('keydown', function (e) {
    if (e.code !== 'KeyM' || e.repeat || e.ctrlKey || e.metaKey || e.altKey || e.shiftKey || !keyActive()) return;
    e.preventDefault(); toggleMute();
  });
  el.musicBtn.addEventListener('click', function () {
    prefs.music = !prefs.music; applyMusicButton(); savePrefs();
  });
  el.vol.addEventListener('input', function () { prefs.vol = (+el.vol.value) / 100; audio.setVolume(prefs.vol); });
  el.vol.addEventListener('change', savePrefs);
  // leaves the cart on screen for the cart with this id, which is not the shared preview
  function pickCart(id) {
    clearTimeout(compileTimer);
    persistDraft();
    persistView();
    if (M && !crashed && savesFresh()) safe(function () { persistSaves(); });
    prefs.cart = id;
    savePrefs();
    powerCycle();
    coldLoadCart(id);
    showKeptStuck(id);
  }
  { const gt = $('gpuTry'); if (gt) gt.addEventListener('click', gpuTryAgain); const gc = $('gpuCarry'); if (gc) gc.addEventListener('click', gpuCarryOn); }
  // runs inside a click handler (clipboard rule, RC 4.B.1); `fallback` is what a browser without the clipboard API gets
  // `manualTitle`: when the browser refuses the clipboard, a dialog shows the text selected under this title
  function copyOut(button, label, text, fallback, manualTitle) {
    const show = function (word, ms) {
      button.style.minWidth = button.getBoundingClientRect().width + 'px';
      button.textContent = word;
      setTimeout(function () { button.textContent = label; button.style.minWidth = ''; }, ms);
    };
    const done = function () { show('Copied', 1200); };
    const failed = function () {
      show('Not copied', 1400);
      addLog('Copy: this browser refused the clipboard; select the text and press Ctrl+C', 'warn');
      if (manualTitle && shareUi) EP.Ui.ask({ title: manualTitle, text: 'Select the text and press Ctrl+C.', input: { label: 'Text', multiline: true, value: text }, notice: true });
    };
    try {
      if (navigator.clipboard && navigator.clipboard.writeText) navigator.clipboard.writeText(text).then(done, function () { fallback(done, failed); });
      else fallback(done, failed);
    } catch (e) { fallback(done, failed); }
  }
  function copyCode(button, label) {
    const text = editor.getValue();
    copyOut(button, label, text, textCopyFallback(text));
  }
  // the whole cart as one source: what the compiler is sent, with the begin and end markers a later import can split again
  function copyWholeCart(button, label) {
    const bundle = EP.CartFiles.bundleOf(currentProject());
    copyOut(button, label, bundle.text, textCopyFallback(bundle.text), 'Copy the code');
    if (bundle.ok === false) addLog('Copy: an import in the game is broken, so the copy holds the files joined as far as they go', 'warn');
  }
  // Put the original back: the file on screen, or the whole game. What is replaced can be had back (Undo, and the Log for a whole game).
  el.revert.addEventListener('click', function () {
    const c = cartById(cartId), name = c ? c.title : cartId, file = session.active, hasOrig = originalOfActive() !== undefined, shown = editor.getValue();
    const whole = Object.keys(origFilesNow() || {}).length > 1 || multi(), one = hasOrig && !(whole && !multi());
    const back = inApp() ? "Undo in the editor's menu" : 'Undo (Ctrl+Z)', buttons = [];
    if (one) buttons.push({ label: whole ? 'Only ' + file : 'Put it back', value: 'file', kind: 'danger' });
    if (whole) buttons.push({ label: 'The whole game', value: 'game', kind: 'danger' });
    EP.Ui.ask({ title: 'Put the original of ' + name + ' back?', buttons: buttons, dismiss: 'Keep mine',
      text: (one ? 'Your changes' + (whole ? ' to ' + file : '') + ' are replaced. ' + back + ' brings them back for as long as this page is open.' : whole && !multi() ? name + ' has several files, so it goes back whole.' : file + ' is yours, it has no original.') +
        (whole ? ' If the whole game goes back, your version of it is kept: the Log offers it again.' : '') }).then(function (a) {
      if (cartById(cartId) !== c) return;
      if (a.value === 'game') revertCart(); else if (a.value === 'file' && session.active === file) revertFile(shown);
    });
  });
  function revertFile(shown) {
    if (!settled()) return;
    const origText = originalOfActive(), c = cartById(cartId);
    if (origText === undefined || !hasOriginal(c)) return;
    if (editor.getValue() !== shown) cartStore.keepOther(cartId, currentProject().files, cartOrig());   // another window changed it since it was asked for
    clearTimeout(compileTimer);
    const onEntry = session.active === session.entry;
    twins.kv.del(keyOfFile(session.active));
    draftDirty = false;
    if (onEntry) restoredPending = false;            // the original does not descend from a restored stuck text: its stuck copy stays
    editor.replaceAll(origText, { notify: false, kind: 'revert' });   // one undo step
    compile('reset');
  }
  [[el.undo, 'undo'], [el.redo, 'redo'], [$('wsUndo'), 'undo'], [$('wsRedo'), 'redo']].forEach(function (p) {
    p[0].addEventListener('pointerdown', function (ev) { ev.preventDefault(); });   // the textarea keeps focus (a phone keyboard stays up)
    p[0].addEventListener('click', function () { if (editor) editor[p[1]](); });
  });
  // the last change of the game can be taken back from every tab; a field, a question and a tool with steps of its own (pixels, a map, a tune) take the keys first
  document.addEventListener('keydown', function (e) {
    const k = String(e.key).toLowerCase();
    if (e.defaultPrevented || !(e.ctrlKey || e.metaKey) || e.altKey || (k !== 'z' && k !== 'y') || !editor || lockedCart() || EP.Ui.depth()) return;
    if (!e.ofTheGame && e.target && e.target.closest && e.target.closest('textarea, select, input:not([type=checkbox]):not([type=radio]):not([type=range]):not([type=color])')) return;
    e.preventDefault(); editor[k === 'y' || e.shiftKey ? 'redo' : 'undo']();
  });
  el.trapResume.addEventListener('click', function () {
    const rc = safe(function () { return M._ec_resume(); });
    if (rc === ABORT) return;
    hideTrap();
    idle = stat(4) === 2;
    setQuiet();
    refreshChip();
    try { el.shell.focus({ preventScroll: true }); } catch (e) { /* ignore */ }
  });
  el.trapReset.addEventListener('click', function () { compile('reset'); });
  el.logClear.addEventListener('click', function () {
    el.logList.textContent = ''; logN = 0; logCounted(); logHold.reset(); logUnread = false; markLog();
  });
  // ---- audio wake (spec 4.B.12): begin ----
  function installAudioWake(env) {
    // audio_wake_test runs this text in a vm. Gesture handlers stay on while the context is not running and after a
    // return; one gesture per return builds a fresh context when the clock stood still (WebKit 263627, 276016) or,
    // with renewOnReturn, always (iOS WebKit 283419: running but silent).
    var GESTURES = ['pointerdown', 'pointerup', 'touchend', 'click', 'keydown'];
    var audio = env.audio, armed = false, gestured = false, last = 'none';
    var back = false, renewed = false, mark = null, pressLocked = false;
    function arm() {
      if (armed) return;
      armed = true;
      GESTURES.forEach(function (n) { env.win.addEventListener(n, gesture, { capture: true, passive: true }); });
    }
    function disarm() {
      if (!armed) return;
      armed = false;
      GESTURES.forEach(function (n) { env.win.removeEventListener(n, gesture, { capture: true }); });
    }
    function locked() { return gestured && !audio.running() && !env.muted(); }
    function note() { env.note.hidden = !locked(); }
    function returned() { if (audio.state() !== 'none') { back = true; renewed = false; mark = null; } }
    function onState() {
      var s = audio.state();
      if (last === 'interrupted' && s !== 'interrupted') {        // an interruption ending counts as a return
        returned();
        if (s === 'suspended' && !env.doc.hidden) audio.resume();
      }
      last = s;
      if (s !== 'running') mark = null;                            // a mark covers one unbroken running stretch
      if (s === 'running' && back && !mark) mark = { t: env.now(), c: audio.clock() };
      if (audio.running() && !back) disarm(); else arm();
      note();
    }
    function shouldRenewContext() {
      if (back && env.renewOnReturn) { renewed = true; back = false; mark = null; return true; }
      if (!mark || audio.state() !== 'running') return false;
      var dt = env.now() - mark.t;
      if (dt < 1000) return false;
      if (dt > 10000) { mark = { t: env.now(), c: audio.clock() }; return false; }   // the device may have slept: re-sample
      var stood = (audio.clock() - mark.c) * 1000 < dt / 4;
      back = false; mark = null;
      if (stood && !renewed) { renewed = true; return true; }
      return false;
    }
    function gesture() {
      gestured = true;
      var fresh = shouldRenewContext();
      if (fresh) last = 'none';                                    // the dropped context's state is not the new one's
      audio.unlock(fresh);
      onState();
    }
    // read before gesture() on every press: a Sound tap that only restores sound must not also mute
    function press() { pressLocked = locked() || (back && !!env.renewOnReturn); }
    function soundClick() { var enable = pressLocked; pressLocked = false; gesture(); return !enable; }   // true: also flip mute
    function wake() { returned(); audio.resume(); onState(); }
    function sleep() { audio.suspend(); }
    function start() {
      ['pointerdown', 'keydown'].forEach(function (n) { env.win.addEventListener(n, press, { capture: true, passive: true }); });
      arm();
      env.win.addEventListener('pageshow', function (e) { if (e.persisted) wake(); });
      env.win.addEventListener('focus', function () { if (!env.doc.hidden) wake(); });
    }
    return { start: start, onState: onState, wake: wake, sleep: sleep, soundClick: soundClick, note: note };
  }
  // ---- audio wake: end ----

  // ---- Docs panel ------------------------------------------------------------------------------------------------
  // The panel's interface lives in ide_docs_ui.js with its styles, the guide's data and the markdown renderer: lazy files, loaded the first time the
  // panel opens. Go to definition on a native or keyword opens it at that entry (F5, spec 4.E.10); nothing here touches location.
  const PALETTE_NAMES = ['VOID', 'NIGHT', 'DUSK', 'SLATE', 'STEEL', 'FOG', 'MIST', 'FROST', 'CINDER', 'EMBER', 'FLAME',
    'BLAZE', 'AMBER', 'GLOW', 'SPARK', 'TIDE'];
  const K_DOCS = NS + 'docs';
  let docsLoad = null, docsUi = null, docsStyled = false, docsInsertedText = null;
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
  function editorCaretVisible() {
    const r = editor.textarea.getBoundingClientRect();
    return r.bottom > 40 && r.top < window.innerHeight - 40;
  }
  // The compile check of an Insert runs in a second instance of the module, so the running game is never replaced or disturbed. It is made on the
  // first Insert (or a little after the Docs open); if it cannot be made the Insert goes ahead on the placement rules alone.
  let checkerLoad = null, checker = null;
  function loadChecker() {
    if (!checkerLoad) checkerLoad = Promise.resolve().then(function () { return factory(); }).then(function (m) { checker = { M: m, seam: EP.CartFiles.seam() }; return checker; }, function () { return null; });
    return checkerLoad;
  }
  function checkerErrors(proj) {                       // the errors of a project in the checker as { kind, msg }, or null when the checker failed
    try {
      const r = checker.seam.load(proj, function (text) {
        const bytes = enc.encode(text), p = checker.M._ec_src_buffer(bytes.length);
        if (!p) return { rc: -1, diag: parseDiag('load\t0\t0\tsource too large\n') };
        checker.M.HEAPU8.set(bytes, p);
        return { rc: checker.M._ec_load(bytes.length, 1), diag: parseDiag(checker.M.UTF8ToString(checker.M._ec_diag_ptr(), checker.M._ec_diag_len())) };
      });
      return r.diag.filter(function (d) { return ERROR_KINDS.has(d.kind); });
    } catch (e) { checker = null; checkerLoad = null; return null; }
  }
  // { bad, blind }: the first error the candidate text has that the cart as it is does not have (or null), and whether the cart as it is stops at a
  // lex or parse error, where the compiler never gets far enough to see a new one. known: { errors } holds the cart's own errors once they are
  // compiled, so one Insert compiles the cart at most once.
  function newErrorOf(file, candidate, known) {
    const proj = currentProject(), trial = { id: proj.id, entry: proj.entry, files: Object.assign({}, proj.files) };
    trial.files[file] = candidate;
    const now = checkerErrors(trial);
    if (!now || !now.length) return { bad: null, blind: false };
    if (!known.errors) known.errors = checkerErrors(proj) || [];
    const left = known.errors.slice();
    const fresh = now.filter(function (d) { const at = left.findIndex(function (h) { return h.msg === d.msg; }); if (at < 0) return true; left.splice(at, 1); return false; })[0];
    return { bad: fresh ? fresh.msg : null, blind: known.errors.some(function (d) { return d.kind === 'lex' || d.kind === 'parse'; }) };
  }
  // Puts an insert from the Docs into the code and answers { ok, message, caretVisible } for the Docs to show, or a promise of it while the check
  // is made ready. Where it goes is decided before anything moves, and the text is compiled there (probe: the same with placeholders filled in),
  // so a refusal leaves the code, and on a phone the Docs, as they were.
  function insertFromDocs(text, what, probe) {
    const ta = editor.textarea, value = ta.value, plan = EP.DocsUI.pure.planInsert(value, ta.selectionStart, ta.selectionEnd, text, what);
    if (plan.error) return { ok: false, message: plan.error };
    const apply = function (note) {
      const inserted = value.slice(0, plan.from) + plan.text + value.slice(plan.to);   // while the text is still this, Undo takes back the insert and nothing else
      docsInsertedText = inserted;
      const go = function () {
        ta.setSelectionRange(plan.from, plan.to);
        editor.insertAtCaret(plan.text);
        if (plan.select) ta.setSelectionRange(plan.select[0], plan.select[1]);
        editor.revealCaret();
        insertNote = note ? { text: note, value: inserted } : null;
        setStatus([what === 'colour' ? 'inserted ' + text : 'inserted at line ' + plan.line + ' - Undo takes it back']);
      };
      if (!(inApp() && phone.showCode(go))) go();
      return { ok: true, message: what === 'colour' ? 'Inserted ' + text : 'Inserted at line ' + plan.line + (note || ''), caretVisible: inApp() || editorCaretVisible(),
        undo: function () { if (ta.value !== inserted) return false; editor.undo(); return true; } };
    };
    if (what === 'colour' || !factory) return apply();
    const trialOf = function (p) { return value.slice(0, p.from) + (probe && probe !== text ? p.text.replace(text, function () { return probe; }) : p.text) + value.slice(p.to); };
    const checked = function () {
      if (ta.value !== value) return { ok: false, message: 'The code changed while the Insert was being checked; press Insert again.' };
      if (!checker) return apply();
      const known = { errors: null }, found = newErrorOf(session.active, trialOf(plan), known), bad = found.bad;
      if (!bad) return apply(found.blind ? ' - not compiled: the game has a syntax error' : '');
      const said = bad.length > 90 ? bad.slice(0, 87) + '...' : bad, taken = Object.values(currentProject().files).join('\n');
      const alone = EP.DocsUI.pure.planProbe(value, text, what, taken);
      if (newErrorOf(session.active, trialOf(alone), known).bad) return { ok: false, message: 'This does not compile in this game (' + said + ').' };
      return { ok: false, message: 'This does not fit at the caret (' + said + '). ' + (alone.declaration ? 'It does compile at the end of the game.' : 'It does compile in a function of its own.') };
    };
    return checker ? checked() : loadChecker().then(checked);
  }
  function showCodeFromDocs() {
    if (inApp() && phone.showCode()) return;
    workspace.show('code');
    editor.focus();
  }
  function rememberDocsPlace(place) { store.set(K_DOCS, JSON.stringify(place)); }
  function savedDocsPlace() {
    try { const o = JSON.parse(store.get(K_DOCS) || 'null'); return o && typeof o === 'object' ? o : {}; } catch (e) { return {}; }
  }
  function ensureDocs() {
    if (docsLoad) return docsLoad;
    const host = $('docsRoot'), status = $('docsStatus');
    if (!host) return Promise.resolve();
    docsLoad = (async function () {
      let file = '';
      try {
        const loads = [EP.Md && EP.Md.render ? null : loadScript('ide_md.js'), EP.DOCS && EP.DOCS.pages ? null : loadScript('ide_docs_data.js'),
          docsStyled ? null : loadStyle('ide_docs.css'), EP.DocsUI && EP.DocsUI.create ? null : loadScript('ide_docs_ui.js')];
        const got = await Promise.allSettled(loads.map(function (p) { return p || Promise.resolve(); }));   // all four start together; none needs another to load
        if (got[2].status === 'fulfilled') docsStyled = true;
        const bad = got.findIndex(function (r) { return r.status === 'rejected'; });
        if (bad >= 0) { file = ['ide_md.js', 'ide_docs_data.js', 'ide_docs.css', 'ide_docs_ui.js'][bad]; throw got[bad].reason; }
        const t0 = performance.now();
        docsUi = EP.DocsUI.create(host, { doc: document, md: EP.Md, lex: EP.Lex, data: EP.DOCS, natives: EP.Editor.NATIVES, math: EP.Editor.MATH || [],
          palette: palette, keysSource: $('docsKeysTable'), keysNote: $('docsKeysNote').textContent, insert: insertFromDocs, openExample: myCarts ? openExampleAsGame : null, errors: function () { return errCount; }, showCode: showCodeFromDocs, copy: copyDoc,
          place: savedDocsPlace(), remember: rememberDocsPlace, log: function (m) { addLog(m, 'warn'); } });
        if (status) status.remove();
        $('docsKeys').hidden = true;
        host.dataset.renderMs = (performance.now() - t0).toFixed(1);
        setTimeout(function () {                                          // the Insert check's module instance and the first two scans happen while the reader looks around
          if (factory) loadChecker();
          try { EP.DocsUI.pure.warmScan(editor.textarea.value); } catch (e) { /* the first Insert scans instead */ }
        }, 1500);
      } catch (e) {
        docsLoad = null; docsUi = null;                                   // a later open tries again
        const why = String((e && e.message) || e);
        if (status) status.textContent = file ? 'The docs are not available: ' + file + ' did not load.' : 'The docs could not be shown. ' + why;
        if (!file) addLog('docs: ' + why, 'warn');
        $('docsKeys').hidden = false;                                     // the keys table still reads without the interface
      }
    })();
    return docsLoad;
  }
  function docsTarget(name) {                        // what a word asks for: a native, '#docsKeys', or a keyword or annotation of the guide
    if (name === '#docsKeys') return { tab: 'keys' };
    if (!name || name.charAt(0) === '#') return null;
    return docsUi.model.byName[name] ? { native: name } : { topic: name };
  }
  function openDocs(name) {
    const p = $('apiPanel');
    if (!p || EMBED) return Promise.resolve();       // a frame never loads the Docs
    workspace.show('docs');
    return ensureDocs().then(function () {
      const t = docsUi && name ? docsTarget(name) : null;
      if (t) docsUi.open(t);
    });
  }
  $('apiPanel').addEventListener('toggle', function () { if ($('apiPanel').open) ensureDocs(); });
  // after a jump: jumped to <name> (line <n>) - Back to line <m>   (ASCII, like every page file); Back is a status link
  function onNavigate(fromLine, toLine, label) {
    setStatus(['jumped to ' + (label ? label + ' (line ' + toLine + ')' : 'line ' + toLine) + ' - ',
      { link: 'Back to line ' + fromLine, fn: function () { goToLine(fromLine, 0); } }]);
  }

  // ---- layout helpers ------------------------------------------------------------------------------------------------
  function embedFrame() {
    let framed = true;
    try { framed = window.top !== window; } catch (e) { /* a cross-origin parent: framed */ }
    return !framed && EMBED.frame ? EMBED.frame : { w: window.innerWidth, h: window.innerHeight };
  }
  function layoutEmbed() {
    const f = embedFrame(), p = EP.Embed.plan(EMBED.view, f.w, f.h, window.devicePixelRatio || 1, EMBED.shell), root = document.documentElement;
    root.classList.remove('embed-game', 'embed-side', 'embed-stack');
    root.classList.add('embed-' + p.layout);
    root.classList.toggle('embed-shell', p.shell);
    root.classList.toggle('embed-tiny', p.tiny);
    root.classList.toggle('embed-compact', p.compact);
    root.style.setProperty('--ew', f.w + 'px');
    root.style.setProperty('--eh', f.h + 'px');
    el.shell.style.setProperty('--sw', (p.shell ? p.shellW : p.screenW) + 'px');
    placeEmbedButtons(p);
    return p;
  }
  // the sound button and the link to the full page: over the screen in the bare game view, in the handheld's controls when it is
  // shown with no editor, otherwise in the editor's toolbar and status bar
  function placeEmbedButtons(p) {
    const soundHome = p.layout !== 'game' ? el.soundHome : p.shell ? $('controls') : el.well;
    const linkHome = p.layout !== 'game' ? el.statusbar : p.shell ? $('controls') : el.well;
    if (el.sound.parentNode !== soundHome) { if (soundHome === el.soundHome) soundHome.insertBefore(el.sound, el.reset.nextSibling); else soundHome.appendChild(el.sound); }
    if (el.embedOpen.parentNode !== linkHome) linkHome.appendChild(el.embedOpen);
    el.embedOpen.textContent = linkHome === el.statusbar || !p.shell ? 'Open in Ember Pocket' : 'Full page';
  }
  function startEmbed() {
    document.documentElement.classList.add('embed');
    prefs.muted = EMBED.muted;
    el.soundHome = $('toolbar');
    el.well.addEventListener('pointerdown', function () { try { el.shell.focus({ preventScroll: true }); } catch (e) { /* ignore */ } });
    el.embedNote.addEventListener('click', function () { el.embedNote.hidden = true; });
    document.documentElement.classList.toggle('embed-nolink', !EMBED.link);
    el.embedOpen.className = 'embed-open'; el.embedOpen.target = '_blank'; el.embedOpen.rel = 'noopener';
    layoutEmbed();
  }
  let listBack = false;                              // somebody signed in to see their games: the list opens again
  function takePublishBack() {                       // the game whose publish page was left for signing in, if that is not long ago
    if (EMBED || LIVE) return '';
    let b = null;
    try { b = JSON.parse(store.get(K_PUBLISH_BACK) || 'null'); } catch (e) { b = null; }
    store.del(K_PUBLISH_BACK);
    const fresh = b && Date.now() - b.at < 30 * 60000;
    if (fresh && b.list) listBack = true;
    return fresh && cartById(b.cart) ? b.cart : '';
  }
  function pickCartFromQuery() {
    const asked = QS.get('cart');
    if (!asked || !EP.Embed) return;
    const r = EP.Embed.resolveCart(asked, carts.map(function (c) { return c.id; }));
    if (r.found) prefs.cart = r.id;
  }
  function pickEmbedCart() {
    const r = EP.Embed.resolveCart(EMBED.cart, carts.map(function (c) { return c.id; }));
    prefs.cart = r.id;
    el.embedOpen.href = location.origin + location.pathname + '?cart=' + encodeURIComponent(r.id);
    if (r.found) return;
    const known = carts.map(function (c) { return c.id; }).join(', ');
    el.embedNote.textContent = 'No game named ' + EMBED.cart + ' here, showing ' + r.id + '.';
    el.embedNote.hidden = false;
    addLog('embed: no game named ' + EMBED.cart + ' (games: ' + known + '), showing ' + r.id, 'warn');
  }
  // The sideways layout (plus_shell.js wideLayout): a phone held wider than high (app mode) has the picture in the middle and the buttons beside it, on the Plus and on the classic
  // handheld; so has a wide embed frame that shows the Plus alone.
  // Switching between it and the upright shell releases what the thumbs held (the buttons moved under them).
  let phoneView = null;                 // { w, h, ins }: the phone shell's layout viewport, while in app mode
  let plusWideOn = false;
  function applyPlusWide(embedPlan) {
    let L = null, tops = null;
    const plain = activeShell !== 'plus';
    if (plusShell && typeof plusShell.setWide === 'function' && EP.PlusShell.wideLayout && !(plain && EMBED)) {
      const dpr = window.devicePixelRatio || 1;
      if (EMBED) {
        const f = embedFrame();
        if (embedPlan && embedPlan.shell && embedPlan.layout === 'game') L = EP.PlusShell.wideLayout({ w: f.w, h: f.h, dpr: dpr, fab: false });
        tops = { l: 0, t: 0 };
      } else if (inApp() && phoneView) {
        const i = phoneView.ins;
        L = EP.PlusShell.wideLayout({ w: phoneView.w, h: phoneView.h, t: i.t, r: i.r, b: i.b, l: i.l, dpr: dpr, fab: true, plain: plain });
        tops = { l: i.l, t: i.t };
      }
    }
    const on = !!L;
    if (on !== plusWideOn) { plusWideOn = on; clearAllInput(); }
    if (plusShell && typeof plusShell.setWide === 'function') plusShell.setWide(L, tops);
    const root = document.documentElement;
    root.classList.toggle('plus-wide', on); root.classList.toggle('pw-noline', on && !L.line);
    [['fab', L && L.fab], ['line', L && L.line], ['pic', L && L.bezel]].forEach(function (x) {       // for what stands outside the shell: the Code button, the line of a link's game, the line about saves over the picture
      ['x', 'y', 'w', 'h'].forEach(function (k) { const n = '--pw-' + x[0] + '-' + k; if (x[1]) root.style.setProperty(n, (x[1][k] + (k === 'x' ? tops.l : k === 'y' ? tops.t : 0)) + 'px'); else root.style.removeProperty(n); });
    });
    if (plusShell && typeof plusShell.setWing === 'function') {                // upright: the wings give the screen the classic shell's size
      if (activeShell === 'plus' && !on && EP.PlusShell.uprightWing) plusShell.setWing(EP.PlusShell.uprightWing(el.shell.getBoundingClientRect().width, window.devicePixelRatio || 1).wing);
      else plusShell.setWing(null);
    }
  }
  // the handheld takes the width whose screen the picture fills exactly (ui_kit.js deviceWidth); on a phone the phone shell sizes it
  function fitDevice() {
    const st = el.shell.style;
    if (inApp()) { st.removeProperty('--sw'); return; }
    const w = window.innerWidth, h = window.innerHeight, beside = w >= 980, top = beside ? Math.round(el.consoleCol.getBoundingClientRect().top + window.scrollY) : 0;
    let px = EP.Ui.deviceWidth({ w: beside ? w * 0.44 : Math.min(w - 24, 560), h: beside ? h - Math.min(top, 90) - 20 : h * 0.8, dpr: window.devicePixelRatio || 1, share: 0.792, ratio: 1.585 });
    // the Plus is never narrower than console.css makes it: its shoulder buttons need the width
    if (activeShell === 'plus') px = Math.max(px, beside ? Math.max(360, Math.min(w * 0.44, (h - 120) / 1.585, 560)) : Math.min(w - 12, 460, h * (h >= 700 ? 0.5 : 0.48)));
    if (px) st.setProperty('--sw', (Math.round(px * 100) / 100 + 0.05) + 'px'); else st.removeProperty('--sw');
  }
  function relayout() {
    let plan = null;
    if (EMBED) plan = layoutEmbed(); else fitDevice();
    applyPlusWide(plan);
    const cs = getComputedStyle(el.well);
    const w = el.well.clientWidth - parseFloat(cs.paddingLeft) - parseFloat(cs.paddingRight);
    const h = el.well.clientHeight - parseFloat(cs.paddingTop) - parseFloat(cs.paddingBottom);
    if (renderer && w > 0 && h > 0) renderer.resize(w, h);
  }

  // ---- sharing, import and export, My carts and the shared preview (plan 4.B.17) ---------------------------------------------
  // A shared link or imported file is untrusted: it is decoded and checked by EP.CartShare, opens as a read-only preview whose keys
  // live in memory only (isPreviewKey), and reaches the visitor's own carts only through Save as my cart or Import. Its small saves are the exception: they are kept
  // under the check value of the link (saves.js linkCheckOf), and Clear in the Saves panel takes them away.
  const Share = EP.CartShare;
  const myCarts = EP.MyCarts && !EMBED ? EP.MyCarts.create(store, NS) : null;
  let shareUi = null;
  let lastPutBack = null;               // the Log button that puts the last deleted cart back
  let previewLink = null;               // { check } of the link the preview came from
  const consumedLinks = new Set();      // checks of links saved or closed this session: going back to them opens nothing
  const framedPage = (function () { try { return window.top !== window.self; } catch (e) { return true; } })();

  function logBadCarts(found) { if (found.movedBad) addLog('the list of your games could not be read: it was kept in browser storage (' + found.movedBad.slice(NS.length) + ') and the games were found again', 'warn'); }
  function loadMyCarts() {
    const found = myCarts.list();
    found.carts.forEach(function (m) { carts.push({ id: m.id, title: m.title, orig: '', user: true, from: m.from, at: m.at, listed: !m.recovered }); });
    logBadCarts(found);
    found.carts.filter(function (m) { return m.recovered; }).forEach(function (m) { addLog('found ' + m.id + ' in browser storage with no entry in the list of your games: it is listed as ' + m.title, 'warn'); });
  }
  function showGameName(id) {
    const c = cartById(id);
    el.gameTitle.textContent = c ? c.title : id;
    if (phone) phone.refreshTitle();
  }
  function rebuildPicker() { const showing = cartReady ? cartId : prefs.cart; showGameName(cartById(showing) ? showing : prefs.cart); }
  function refusePreviewEdit() {
    if (LIVE) { setStatus(['The game is edited in the project\'s files by your agent, not here.']); return; }
    setStatus(['This is a read-only shared preview. ', { link: 'Save as my game', fn: function () { actions.saveAs(); } }, ' to edit it.']);
    [$('previewBar'), $('previewBarMore')].forEach(function (bar) {
      bar.classList.remove('pv-pulse'); void bar.offsetWidth; bar.classList.add('pv-pulse');
    });
  }
  function refreshPreviewBar() {
    if (LIVE) return;                                // the live line (agent/live_page.js) says what there is to say
    const fromMarket = !lockedCart() && marketGame && !marketGame.quiet && marketGame.id === cartId ? marketGame : null;
    if (shareUi) shareUi.setPreview(lockedCart() ? { title: previewCart.title } : fromMarket ? { title: fromMarket.title, author: fromMarket.author, more: fromMarket.more } : null);
    const whose = fromMarket ? fromMarket.title + (fromMarket.author ? ' by ' + fromMarket.author : '') : '';
    if (phone) phone.setPreviewChip(lockedCart() ? previewCart.title : whose, fromMarket ? { before: '', after: 'Market', label: whose + '. More in the Market', tap: fromMarket.more } : null);
  }
  // another game than the one a link to the Market brought: its line goes, and its address with it, so that a reload opens what was open
  function leaveMarketGame() {
    marketGame = null;
    try { const u = new URL(location.href); u.searchParams.delete('market_cart'); EP.Ui.address(u.pathname + u.search + u.hash); } catch (e) { /* the address stays */ }
  }

  const MAX_OPEN_TABS = 8;
  // a cart that says nothing of its tabs opens its entry and the first files after it, so a visitor sees there is more than main.ember
  function openTabsOf(entry, rest) { return [entry].concat(rest).slice(0, MAX_OPEN_TABS); }
  function bundleTextOf(project) { return EP.CartFiles.bundleOf({ id: PREVIEW_ID, entry: project.entry, files: project.files }).text; }
  function startPreview(r) {
    previewMem.clear();
    const p = r.project, rest = Object.keys(p.files).filter(function (n) { return n !== p.entry; });
    previewCart = { id: PREVIEW_ID, title: p.title, orig: '', preview: true };
    if (!LIVE && r.check) previewCart.linkCheck = String(r.check);   // its small saves are kept in the browser under the link's check value (saves.js)
    previewLink = { check: r.check };
    cartStore.writeEntry(PREVIEW_ID, p.files[p.entry], '');
    rest.forEach(function (n) { cartStore.writeFile(PREVIEW_ID, n, p.files[n]); });
    if (rest.length) cartStore.writeManifest(PREVIEW_ID, { entry: p.entry, files: [p.entry].concat(rest), tabs: p.tabs.length ? p.tabs : openTabsOf(p.entry, rest), active: p.active, view: {} });
    rebuildPicker();
    showGameName(PREVIEW_ID);
    coldLoadCart(PREVIEW_ID);
  }
  // ---- the live page (agent/live_page.js; `node ember-kit.mjs live`): the game of a project folder, swapped to every version that compiles ----
  // The game is the shared-link cart (#link): its files and saves live in memory only (a page reload starts again with no saves), and the visitor's own carts are never touched.
  function liveRecord(p) { return { check: 'live', project: { title: p.title, entry: EP.CartFiles.ENTRY, files: p.files, tabs: [], active: EP.CartFiles.ENTRY } }; }
  function liveWrite(p) {                            // the project's files as the stored files of the cart; what was kept for files that are gone goes
    const k = cartStore.keys, entry = EP.CartFiles.ENTRY, rest = Object.keys(p.files).filter(function (n) { return n !== entry; });
    store.keys(k.fdraftPrefix(PREVIEW_ID)).forEach(function (key) { store.del(key); });
    store.del(k.draft(PREVIEW_ID)); store.del(k.manifest(PREVIEW_ID));
    previewCart.title = p.title;
    cartStore.writeEntry(PREVIEW_ID, p.files[entry], '');
    rest.forEach(function (n) { cartStore.writeFile(PREVIEW_ID, n, p.files[n], ''); });
    if (rest.length) cartStore.writeManifest(PREVIEW_ID, { entry: entry, files: [entry].concat(rest), tabs: openTabsOf(entry, rest), active: entry, view: {} }, '');
  }
  // how: 'hot' keeps the running game's state (the engine moves every global that is still there, by name and type, into the new build:
  // the same swap as an edit in the editor with Keep on), 'restart' starts the game again from its first tick; its saves stay in both
  function liveShow(p, how) {
    if (!LIVE || !M || crashed) return false;
    if (!previewCart) { startPreview(liveRecord(p)); return true; }   // the first version did not compile: this is the first one that does
    if (cartId !== PREVIEW_ID) return false;
    clearTimeout(compileTimer); clearTimeout(draftTimer); draftDirty = false;
    liveWrite(p);
    if (how === 'hot' && loaded) {
      const stored = openStoredProject(previewCart);
      applyShell(previewCart, p.files[EP.CartFiles.ENTRY]);
      const r = ecLoad(cartStore.projectOf(PREVIEW_ID, stored), 0);
      if (!r) return false;
      handleLoad(r, 'edit');
      return r.rc !== -1;
    }
    if (savesFresh()) safe(function () { persistSaves(); });
    coldLoadCart(PREVIEW_ID);
    return true;
  }
  // opens a decoded link after the cart on screen is saved, as a cart switch does
  function openPreview(r) {
    if (cartReady) {
      clearTimeout(compileTimer); persistDraft(); persistView();
      if (M && !crashed && savesFresh()) safe(function () { persistSaves(); });
      if (previewLink) consumedLinks.add(previewLink.check);
    }
    powerCycle();
    startPreview(r);
  }
  // a link that cannot be read must be seen: the status line is below the fold on a desktop and inside the closed sheet on a phone
  function refuseLink(reason) {
    if (EMBED || !shareUi) { addLog(reason, 'err'); setStatus([reason]); return; }
    refuse('Cannot open this link', reason);
    clearFragment();
  }
  // the fragment goes once the link is consumed; the phone shell unwinds its own history entries first
  function clearFragment() {
    if (location.hash.indexOf('#share=') !== 0) return;
    const go = function () { EP.Ui.address(location.pathname + location.search); };
    const wait = function (n) { if (phone && phone.stack().length && n < 40) setTimeout(function () { wait(n + 1); }, 50); else go(); };
    wait(0);
  }
  // the shared cart is no longer on screen (called as another cart loads): its memory goes and its link is spent
  function dropPreview() {
    if (previewLink) consumedLinks.add(previewLink.check);
    previewCart = null; previewLink = null;
    previewMem.clear();
    rebuildPicker();
    clearFragment();
  }

  function screenProject() {
    const c = cartById(cartId), p = currentProject();
    return { title: c ? c.title : cartId, files: p.files, tabs: session.tabs.slice(), active: session.active };
  }
  function shareState() {
    const c = cartById(cartId), p = screenProject();
    const stock = hasOriginal(c) && isOriginalNow();
    return { cartId: cartId, title: p.title, user: !!(c && c.user), preview: !!(c && c.preview), stock: stock, stockId: stock ? cartId : '', errors: errCount, slug: Share.slug(p.title), multi: multi(),
      project: function () { return screenProject(); } };
  }
  function say2(text, cls, more) { addLog(text, cls || 'ok'); setStatus([text].concat(more || [])); }
  // a refusal the visitor must see: the Log and status line sit below the fold on a desktop
  function refuse(title, text) { say2(text, 'err'); return EP.Ui.ask({ title: title, text: text, notice: true }); }
  function download(name, text, mime) {
    try {
      const url = URL.createObjectURL(new Blob([text], { type: mime }));
      const a = document.createElement('a');
      a.href = url; a.download = name; a.hidden = true;
      document.body.appendChild(a); a.click(); a.remove();
      setTimeout(function () { URL.revokeObjectURL(url); }, 60000);
    } catch (e) { say2('Could not download here: ' + String((e && e.message) || e) + '. Share has Copy the code instead.', 'warn'); return; }
    say2('Downloading ' + name + (framedPage ? '. If nothing downloads, this framed copy of the page may block downloads: use Copy the code in Share.' : '; check your downloads.'));
  }
  function emberFile() {
    const p = screenProject(), b = EP.CartFiles.bundleOf(currentProject());
    if (b.ok === false) addLog('Download .ember: an import in the game is broken, so the file holds the files joined as far as they go', 'warn');
    return { name: Share.slug(p.title) + '.ember', text: b.text };
  }
  function textCopyFallback(text) {
    return function (done, failed) {
      const back = document.activeElement;
      const box = document.createElement('textarea');
      box.value = text; box.setAttribute('aria-hidden', 'true'); box.style.cssText = 'position:fixed;left:-9999px;top:0';
      document.body.appendChild(box);
      let copied = false;
      try { box.select(); copied = document.execCommand('copy'); } catch (e) { /* refused */ }
      box.remove();
      if (back && back.isConnected) back.focus({ preventScroll: true });
      if (copied) done(); else if (failed) failed();
    };
  }

  // writes a project as the stored files of cart id (the entry as its draft against orig); false when storage did not take it
  function writeProjectTo(id, orig, files, tabs, active) {
    const names = Object.keys(files), entry = EP.CartFiles.ENTRY, rest = names.filter(function (n) { return n !== entry; });
    rest.forEach(function (n) { cartStore.writeFile(id, n, files[n], orig); });
    cartStore.writeEntry(id, files[entry], orig);
    cartStore.writeManifest(id, { entry: entry, files: [entry].concat(rest), tabs: tabs && tabs.length ? tabs : openTabsOf(entry, rest), active: active || entry, view: {} }, orig);
    return cartStore.draftsDurable(id, names) && (!rest.length || store.durable(cartStore.keys.manifest(id)));
  }
  function forgetKeys(id) { myCarts.keysOf(id).forEach(function (k) { store.del(k); }); }
  function openCart(id) {
    if (cartId === id) { clearTimeout(draftTimer); draftDirty = false; powerCycle(); coldLoadCart(id); showKeptStuck(id); return; }
    pickCart(id);
  }
  const TOO_MANY = 'You already keep ' + (EP.MyCarts ? EP.MyCarts.MAX_CARTS : 48) + ' games of your own here; delete one first.';
  // A game was opened on purpose: from the Market, the Open panel, a file, a link that was pasted. Everything that lies over the handheld goes (windows, lists, the sheets of a phone),
  // and the person stands before what comes next: the game in sight, or its code ('code': a new game, a copy to change).
  function arrive(where) {
    EP.Ui.closeAll('quiet');
    if (!inApp()) { if (where !== 'code') el.shell.focus({ preventScroll: true }); return; }
    if (where === 'code') phone.showCode(); else phone.closeAll();
  }
  // a new My cart; returns its id, or null (nothing registered) when storage or the list had no room
  function createUserCart(spec) {
    const id = myCarts.freeId(spec.title, carts.map(function (c) { return c.id; }));
    if (carts.filter(function (c) { return c.user; }).length >= EP.MyCarts.MAX_CARTS) { say2(TOO_MANY, 'err'); return null; }
    const localSaveKey = keySaves({ id: id, user: true });
    const ok = writeProjectTo(id, '', spec.files, spec.tabs, spec.active) && (spec.saves === undefined || spec.saves === null || (store.set(localSaveKey, spec.saves), store.durable(localSaveKey)));
    if (!ok || !myCarts.add({ id: id, title: spec.title, from: spec.from, at: Date.now() })) {
      forgetKeys(id);
      say2('Browser storage did not take the game, so nothing was saved: free some browser storage and try again.', 'err');
      return null;
    }
    carts.push({ id: id, title: Share.cleanTitle(spec.title), orig: '', user: true, from: spec.from, at: Date.now(), listed: true });
    rebuildPicker();
    return id;
  }
  function projectOfGame(id) { return id === cartId ? currentProject() : cartStore.projectOf(id, cartStore.read(id, origOf(cartById(id)))); }
  function copyOf(c, title) {
    const here = c.id === cartId, held = here ? null : cartStore.read(c.id, origOf(c)), p = projectOfGame(c.id);
    return createUserCart({ title: title, files: p.files, tabs: here ? session.tabs.slice() : held.tabs || [], active: here ? session.active : held.active || '', from: c.from || 'new' });
  }
  // The examples of the guide (console/examples/, web/console/examples/): files the page fetches, checked against examples/index.json like the games. They open
  // as a My cart that belongs to the user: a copy of the text, a name that is free, nothing shared with the example.
  let exampleFetch = null;
  function examples() {
    if (!exampleFetch && window.EmberCartFetch && EP.CartMarket && EP.CartMarket.sha256Hex) exampleFetch = window.EmberCartFetch.create({ stamp: EP.Load.stamp(), fetch: window.fetch.bind(window), sha256Hex: EP.CartMarket.sha256Hex, dir: 'examples' });
    return exampleFetch;
  }
  // -> Promise<{ ok, id?, error? }>; asks nothing: the text is a copy and the name is the example's own, made free
  function openExampleAsGame(exId) {
    const f = examples();
    if (!f || !myCarts) return Promise.resolve({ ok: false, error: 'Examples cannot be opened as a game here.' });
    return f.list().then(function (m) {
      const e = m.get(exId);
      if (!e) throw new Error('there is no example ' + exId);
      return f.text(exId).then(function (text) { return { e: e, text: text }; });
    }).then(function (r) {
      const title = freeTitle(r.e.title);
      const id = createUserCart({ title: title, files: EP.CartBundle.split(r.text, EP.CartFiles.ENTRY).files, tabs: [], active: '', from: 'new' });   // (an example of several files is them)
      if (!id) return { ok: false, error: 'No room for another game of your own.' };
      openCart(id);
      const made = 'Made ' + title + ' from the example. It is yours to edit; the example itself is not changed.';
      say2(made);
      return { ok: true, id: id, title: title, message: made };
    }).catch(function (err) {
      const m = 'The example could not be opened: ' + String((err && err.message) || err);
      if (shareUi) refuse('Cannot open the example', m); else say2(m, 'err');   // the Log is below the fold: the reader is told where they are looking
      return { ok: false, error: m };
    });
  }
  // a copy of a cart's saves goes to Put back previous saves: code that replaces the cart can write to them at once
  function setAsideSaves(id) {
    if (id === cartId && M && !crashed && savesFresh()) safe(function () { persistSaves(); });
    const slots = slotsOf(id);
    if (!SAVES_UI || !slots.length) return;
    const c = cartById(id);
    const row = { id: id, title: titleOf(id), slots: slots, origin: SF ? SF.cartOrigin(c || id) : 'official' };
    if (c && c.slug) row.slug = c.slug;
    store.set(K_SAVES_PREV, SF.build([row], { saved: new Date().toISOString(), change: 'replace' }, { keepBlank: true }).text);
    refreshSavesUi();
  }
  // the status line's way back to the project a Replace kept
  function restoreLink(id) {
    const newest = cartStore.keptProjects(id)[0];
    return newest ? [' ', { link: 'Restore the project', fn: function () { restoreProject(id, newest.key, newest.raw); } }] : [];
  }
  // an existing cart's files become project's, after the project it held is kept and its saves are set aside; false when that could not be done
  function replaceCartWith(c, project, from) {
    clearTimeout(compileTimer);
    if (!settled()) return false;
    const held = cartStore.read(c.id, origOf(c)), kept = cartStore.keepProject(c.id, cartStore.projectOf(c.id, held).files, origOf(c), false);
    if (kept === 'failed') { say2('Browser storage did not take the project that would be replaced, so nothing was changed: free some browser storage and try again.', 'err'); return false; }
    setAsideSaves(c.id);
    const entry = EP.CartFiles.ENTRY, names = Object.keys(project.files);
    const ok = writeProjectTo(c.id, origOf(c), project.files, project.tabs, project.active);
    if (myCarts && myCarts.setFrom(c.id, from || 'import')) c.from = from || 'import';    // foreign code now: it stays on the interpreter (compiledOrigin)
    held.order.forEach(function (p) { if (p !== entry && names.indexOf(p) < 0) twins.kv.del(cartStore.keys.fdraft(c.id, p)); });
    if (!ok) addLog('browser storage did not take every file of the new project', 'err');
    openCart(c.id);
    return true;
  }

  const unit = function (n, one, many) { return n + ' ' + (n === 1 ? one : many); };
  // a title that is a shipped cart's gets ' copy', so the picker never lists two carts of one name
  function ownTitle(text) {
    const t = Share.cleanTitle(text), same = t.toLowerCase();
    return carts.some(function (c) { return !c.user && !c.preview && c.title.toLowerCase() === same; }) ? Share.cleanTitle(t + ' copy') : t;
  }
  // the cart, shipped or mine, that already has this title (compared without case); a cart does not clash with itself
  function titleClash(title, exceptId) {
    const same = title.toLowerCase();
    return carts.filter(function (c) { return !c.preview && c.id !== exceptId && c.title.toLowerCase() === same; })[0] || null;
  }
  // a title no other cart has: " 2", " 3" ... follow it until it is free (a number of up to 6 digits is counted on from; the tries cannot outnumber the carts)
  function freeTitle(text, exceptId) {
    const base = ownTitle(text), numbered = /^(.*\S) (\d{1,6})$/.exec(base), stem = numbered ? numbered[1] : base;
    let t = base, n = numbered ? +numbered[2] + 1 : 2;
    for (let tries = 0; titleClash(t, exceptId) && tries <= carts.length + 1; tries++) {
      const tail = ' ' + n++;
      t = Share.cleanTitle(stem.slice(0, 48 - tail.length).trim() + tail);
    }
    return t;
  }
  const REPLACE_NOTE = 'Replacing keeps its project in browser storage (the Log and the status line offer it back) and keeps a copy of its saves for Put back previous saves, because the new code can write to them at once.';
  function importProject(project, name, kind) {
    const stem = String(name || '').replace(/\.[^.]*$/, '').replace(/[._-]+/g, ' ').trim();
    const untitled = !project.title && !stem;
    const title = untitled ? freeTitle('Imported game') : ownTitle(project.title || stem);
    const byId = kind !== 'link' && project.id ? carts.filter(function (c) { return c.user && c.id === project.id; })[0] : null;
    const byTitle = titleClash(title, '');
    const clash = byId || (byTitle && byTitle.user ? byTitle : null), from = kind === 'link' ? 'link' : 'import';
    const doNew = function (t) {
      const id = createUserCart({ title: t, files: project.files, tabs: project.tabs, active: project.active, from: from });
      if (!id) return;
      openCart(id); arrive('play');
      say2((project.title || stem ? 'Imported ' + t : 'Imported a new game') + ' as one of your games (' + unit(Object.keys(project.files).length, 'file', 'files') + ').');
    };
    if (!clash) { doNew(title); return; }
    EP.Ui.ask({ title: 'Import ' + title, text: 'You already have a game named ' + clash.title + '. Import this as a copy, or replace it? ' + REPLACE_NOTE,
      buttons: [{ label: 'Import as a copy', value: 'copy', kind: 'primary' }, { label: 'Replace ' + clash.title, value: 'replace', kind: 'danger' }] }).then(function (res) {
      if (res.value === 'replace') { if (replaceCartWith(clash, project)) arrive('play'), say2('Replaced ' + clash.title + ' with the imported game.', 'ok', restoreLink(clash.id)); }
      else if (res.value === 'copy') doNew(freeTitle(title));
    });
  }
  function importText(text, name) {
    const r = Share.readImport(text, Share.shareBase(location, framedPage));
    if (r.kind === 'none') {
      const shipped = r.shipped ? cartById(r.shipped) : null;
      if (shipped && !shipped.user && !shipped.preview) {
        if (shipped.id === cartId) { say2('That is the link to ' + shipped.title + ', which is open now.'); return; }
        openCart(shipped.id); arrive('play'); say2('That is the link to ' + shipped.title + ': opened it.'); return;
      }
      refuse('Cannot import this', r.reason);
      return;
    }
    if (r.unlikely) {
      EP.Ui.ask({ title: 'Import this text?', text: 'This does not look like ember code: it has no fn, struct or global. Import it anyway?', buttons: [{ label: 'Import anyway', value: 'import', kind: 'primary' }] })
        .then(function (res) { if (res.value === 'import') importProject(r.project, name, r.kind); });
      return;
    }
    importProject(r.project, name, r.kind);
  }

  // ---- Export for handheld (web/console/handheld_export.js): a zip for the SD card of an ArkOS or EmuELEC handheld ----
  function handheldGames() {
    return carts.filter(function (c) { return c.id !== 'launcher' && !c.preview && !c.lazy; }).map(function (c) {   // a game whose text could not be fetched is left out
      const project = c.id === cartId ? currentProject() : cartStore.projectOf(c.id, cartStore.read(c.id, origOf(c)));
      const slug = !c.user && c.market ? (c.marketSlug || c.slug || c.id) : '';
      return { id: c.id, title: c.title, user: !!c.user, project: project, current: c.id === cartId, market: !!slug, slug: slug,
               record: slug && cartMarket && typeof cartMarket.exportRecord === 'function' ? cartMarket.exportRecord(slug) : null };
    }).sort(function (a, b) { return (b.current ? 2 : 0) + (b.user ? 1 : 0) - ((a.current ? 2 : 0) + (a.user ? 1 : 0)); });
  }
  // the picture of the game on screen as a 24 x 24 BMP, or null (nothing running, a blank frame)
  function handheldPicture() {
    try {
      if (!M || crashed || cartId === 'launcher') return null;
      return EP.HandheldExport.bmpFromIndexed(framebuffer(), 160, 144, shownRgb() || CONSOLE_RGB);
    } catch (e) { return null; }
  }
  // One screen a second of the last dozen is kept, so that the publish page can propose the brightest and most colourful one (a title that fades in, a dark room).
  const kept = [];
  let keptAt = 0;
  function keepPicture(now) {
    if (now - keptAt < 1000 || crashed || cartId === 'launcher') return;
    keptAt = now;
    const rgb = shownRgb() || CONSOLE_RGB;
    kept.push({ cart: cartId, fb: framebuffer().slice(), rgb: rgb.slice() });
    if (kept.length > 12) kept.shift();
  }
  function screenNow() { try { return !M || crashed || cartId === 'launcher' ? null : EP.Publish.screenPicture(framebuffer(), shownRgb() || CONSOLE_RGB); } catch (e) { return null; } }
  function bestPicture() {
    let best = null, top = -1;
    try {
      kept.filter(function (k) { return k.cart === cartId; }).forEach(function (k) {
        const n = new Uint32Array(16);
        for (let i = 0; i < k.fb.length; i++) n[k.fb[i] & 15]++;
        let light = 0, colour = 0, used = 0;
        for (let c = 0; c < 16; c++) {
          const v = k.rgb[c], r = v >> 16 & 255, g = v >> 8 & 255, b = v & 255, share = n[c] / k.fb.length;
          light += share * (0.3 * r + 0.59 * g + 0.11 * b); colour += share * (Math.max(r, g, b) - Math.min(r, g, b)); if (share > 0.01) used++;
        }
        const score = light + colour + 6 * used;       // (a screen of one bright colour says less than one with many)
        if (score > top) { top = score; best = k; }
      });
      if (best) return EP.Publish.screenPicture(best.fb, best.rgb);
    } catch (e) { /* the screen as it is */ }
    return screenNow();
  }
  function exportForHandheld() {
    const H = EP.HandheldExport;
    if (!H) { refuse('Put on a handheld', 'This part of the page did not load. Reload the page and try again.'); return; }
    const io = H.browserIo(new URL('handheld/', document.baseURI).href);
    say2('Handheld export: checking the player program...');
    Promise.all([H.loadManifest(io), H.loadKit(io), allCartTexts()]).then(function (r) {
      if (!r[1].ok) { refuse('Put on a handheld', r[1].reason); return null; }
      const games = handheldGames();
      if (!games.length) { refuse('Put on a handheld', 'There is no game to put on it.'); return null; }
      const have = r[0].ok, mb = have ? Math.round(r[0].manifest.size / 1e6) : 0;
      const choices = [];
      if (have) choices.push({ value: 'full', label: 'The player program and the games. Use this the first time (the page downloads about ' + mb + ' MB; the zip is about ' + Math.max(1, Math.round(mb * 0.35)) + ' MB).' });
      choices.push({ value: 'games', label: 'Only the games. Use this when Ember Pocket is on the card already.' });
      return EP.Ui.ask({
        title: 'Put on a handheld',
        text: 'Makes one zip for the SD card of an ArkOS or EmuELEC handheld (R36S, RG36, ANS13 and the like). Tick the games to put on it; they show up in the Ember Pocket menu on the handheld. Games from the Market come with their record, and the handheld checks its signature again each time a game starts: a game that changed is run as a community game.' +
          (have ? '' : '\n\nThe player program is not on this site yet, so this export holds only the games: the card needs Ember Pocket on it already.'),
        checks: games.map(function (g) { return { value: g.id, label: g.title + (g.user ? '' : g.market ? (g.record && g.record.official ? ' (from the Market, official)' : ' (from the Market, community)') : ' (ready-made)'), checked: g.current }; }),
        requireCheck: true,
        choices: choices,
        buttons: [{ label: 'Make the zip', value: 'make', kind: 'primary' }]
      }).then(function (res) {
        if (res.value !== 'make') return null;
        const chosen = games.filter(function (g) { return res.checked.indexOf(g.id) >= 0; });
        const gamesOnly = res.choice === 'games';
        const broken = [];
        const list = chosen.map(function (g) {
          const b = EP.CartFiles.bundleOf(g.project);
          if (b.ok === false) broken.push(g.title);
          const icon = g.current ? handheldPicture() : null;
          return { title: g.title, source: sourceOut(cartById(g.id), b), icon: icon, name: g.user ? undefined : (g.market ? g.slug : g.id), market: g.market, marketRecord: g.record };
        });
        if (broken.length) { refuse('Put on a handheld', 'An import is broken in ' + broken.join(', ') + '. Fix it first.'); return null; }
        say2('Handheld export: ' + (gamesOnly ? 'packing the games...' : 'downloading the player program (about ' + mb + ' MB) and checking it...'));
        return (gamesOnly ? Promise.resolve({ ok: true, bytes: null }) : H.loadRuntime(io)).then(function (rt) {
          if (!rt.ok) { refuse('Put on a handheld', rt.reason); return null; }
          const chosenSlugs = chosen.filter(function (g) { return g.market; }).map(function (g) { return g.slug; });
          const others = cartMarket && typeof cartMarket.installedSlugs === 'function' ? cartMarket.installedSlugs().filter(function (sl) { return chosenSlugs.indexOf(sl) < 0; }).map(function (sl) { return { name: sl, record: cartMarket.exportRecord(sl) }; }) : [];
          return H.build({ games: list, marketOthers: others, sha256Hex: EP.CartMarket && EP.CartMarket.sha256Hex, kit: r[1], runtime: rt.bytes, gamesOnly: gamesOnly, deflate: H.browserDeflate() }).then(function (out) {
            download('ember-pocket-handheld.zip', out.bytes, 'application/zip');
            return EP.Ui.ask({
              title: 'Your handheld zip is ready',
              text: 'ember-pocket-handheld.zip holds ' + chosen.length + (chosen.length === 1 ? ' game' : ' games') + (gamesOnly ? '' : ' and the player program') + '.\n\n' +
                '1. Switch the handheld off and put its SD card in your computer (the one with folders such as gba, snes and ports).\n' +
                '2. Unzip the file into the TOP folder of that card. If the computer asks about files that exist already, choose "Yes to all".\n' +
                '3. Put the card back, switch on, open Ports and pick Ember Pocket. If it is not listed, use Update gamelists in the menu.\n\n' +
                'Another export onto the same card adds games and keeps every save.',
              notice: true
            });
          });
        });
      });
    }).catch(function (e) { refuse('Put on a handheld', 'That did not work: ' + String((e && e.message) || e)); });
  }

  const actions = {
    copyCode: function (b, label) { copyCode(b, label); },
    copyCart: function (b, label) { copyWholeCart(b, label); },
    firstError: goToFirstError,
    downloadEmber: function () { const f = emberFile(); download(f.name, f.text, 'text/plain'); },
    downloadProject: function () {
      const p = screenProject(), c = cartById(cartId), problem = Share.nameProblem(p);
      if (problem) { return refuse('Cannot download the project', problem + ': rename it to download the project.'); }
      download(Share.slug(p.title) + '.cart.json', Share.projectFileText(p, { id: c && !c.preview ? c.id : '', tabs: p.tabs, active: p.active }), 'application/json');
    },
    exportHandheld: function () { exportForHandheld(); },
    sendFile: function () {
      const f = emberFile();
      try { navigator.share({ files: [new File([f.text], f.name, { type: 'text/plain' })], title: screenProject().title }).catch(function () { /* cancelled */ }); }
      catch (e) { say2('This browser could not open the share sheet.', 'warn'); }
    },
    newCart: function () {
      const hello = carts.filter(function (c) { return c.id === 'hello'; })[0] || carts[0];
      const make = function (res) {
        const title = freeTitle(res.text), p = screenProject();
        const files = res.choice === 'screen' ? p.files : { 'main.ember': hello.orig };
        const id = createUserCart({ title: title, files: files, tabs: res.choice === 'screen' ? p.tabs : [], active: res.choice === 'screen' ? p.active : '', from: res.choice === 'screen' ? (compiledOrigin(cartById(cartId)) ? 'copy' : 'remix') : 'new' });
        if (id) { openCart(id); arrive('code'); say2('Made ' + title + '. It is yours to edit.'); }
      };
      EP.Ui.ask({ title: 'New game', input: { label: 'Name', value: 'My game', max: 48 },
        choices: cartId === 'launcher' ? undefined : [{ value: 'hello', label: "Start from " + hello.title + ", the small first game" }, { value: 'screen', label: 'Start from a copy of ' + titleOf(cartId) }],      // (nobody wants a copy of the start menu)
        buttons: [{ label: 'Create', value: 'create', kind: 'primary' }] }).then(function (res) {
        if (res.value !== 'create') return;
        if (res.choice !== 'screen' && hello.lazy) {      // Hello's text is fetched first
          cartTextReady(hello).then(function () { make(res); }, function (e) { say2('Hello could not be loaded: ' + String((e && e.message) || e), 'err'); });
          return;
        }
        make(res);
      });
    },
    pasteImport: function () {
      EP.Ui.ask({ title: 'Paste a link or text', text: 'A share link, a project file (.cart.json) or ember source.', input: { label: 'Text', multiline: true, value: '' },
        buttons: [{ label: 'Import', value: 'import', kind: 'primary' }] }).then(function (res) { if (res.value === 'import') importText(res.text, ''); });
    },
    importText: importText,
    importRefused: function (m) { refuse('Cannot import this', m); },
    // a copy of one of the visitor's games, next to it; its saves stay with the first
    copyGame: function (id) {
      const c = cartById(id);
      if (!c || !c.user) return;
      const title = freeTitle(c.title), made = copyOf(c, title);
      if (made) { openCart(made); say2('Made ' + title + ', a copy of ' + c.title + '.'); }
    },
    renameCart: function (id) {
      const c = cartById(id || cartId);
      if (!c || !c.user) return;
      EP.Ui.ask({ title: 'Rename ' + c.title, input: { label: 'Name', value: c.title, max: 48 }, buttons: [{ label: 'Rename', value: 'rename', kind: 'primary' }] }).then(function (res) {
        if (res.value !== 'rename') return;
        const asked = Share.cleanTitle(res.text), t = freeTitle(asked, c.id);
        if (!myCarts.rename(c.id, t)) { say2('Browser storage did not take the new name.', 'err'); return; }
        c.title = t; rebuildPicker(); refreshSavesUi();
        say2(t === asked ? 'Renamed to ' + t + '.' : 'Renamed to ' + t + ' (' + asked + ' was taken).');
      });
    },
    deleteCart: function (id) {
      const c = cartById(id || cartId);
      if (!c || !c.user) return;
      const here = c.id === cartId, nameProblem = here ? Share.nameProblem(screenProject()) : 'x';
      const keepCopy = !here ? '' : nameProblem ? ' (' + nameProblem + '. Rename that file if you want to download the game first.)' : ' Download it first if you want a copy.';
      EP.Ui.ask({ title: 'Delete ' + c.title + '?', text: 'The game and its saves go from this browser.' + keepCopy + ' You can put it back until you delete another one.',
        buttons: (nameProblem ? [] : [{ label: 'Download it', value: 'download' }]).concat([{ label: 'Delete', value: 'delete', kind: 'danger' }]) }).then(function (res) {
        if (res.value === 'download') { actions.downloadProject(); actions.deleteCart(c.id); return; }
        if (res.value !== 'delete') return;
        if (here) pickCart(carts.filter(function (x) { return !x.user; })[0].id);
        if (!myCarts.remove(c.id)) { say2('Browser storage did not take a copy of the game for the trash, so it was not deleted.', 'err'); openCart(c.id); return; }
        carts = carts.filter(function (x) { return x.id !== c.id; });
        rebuildPicker(); refreshSavesUi();
        const putBack = function () {
          EP.Ui.closeAsk();
          const kept = myCarts.trashed();
          if (!kept || kept.id !== c.id) { say2(c.title + ' is no longer kept: only the last game you delete can be put back.', 'warn'); return; }
          if (!myCarts.putBack(c.id)) { say2('Could not put ' + c.title + ' back: its name is taken or storage is full.', 'err'); return; }
          const again = myCarts.list().carts.filter(function (m) { return m.id === c.id; })[0];
          if (!again) return;
          if (!carts.some(function (x) { return x.id === again.id; })) carts.push({ id: again.id, title: again.title, orig: '', user: true, from: again.from, listed: true });
          const title = freeTitle(again.title, again.id);
          if (title !== again.title && myCarts.rename(again.id, title)) {
            carts.filter(function (x) { return x.id === again.id; })[0].title = title;
            again.title = title;
          }
          rebuildPicker(); refreshSavesUi();
          openCart(again.id);
          say2(again.title === c.title ? 'Put ' + again.title + ' back.' : 'Put ' + c.title + ' back as ' + again.title + ' (another game has the name).');
          if (logButton) { logButton.disabled = true; logButton.textContent = 'put back'; }
        };
        let logButton = null;
        if (lastPutBack) { lastPutBack.disabled = true; lastPutBack.textContent = 'no longer kept'; }
        lastPutBack = logButton = addLogAction('deleted ' + c.title + ' and its saves.', 'ok', 'Put back ' + c.title, putBack);
        setStatus(['Deleted ' + c.title + ' and its saves. ', { link: 'Put back ' + c.title, fn: putBack }]);
        EP.Ui.ask({ title: c.title + ' is deleted', text: 'You can still put it back, now or later from the Log, until you delete another one.',
          dismiss: 'Done', buttons: [{ label: 'Put back ' + c.title, value: 'back', kind: 'primary' }] }).then(function (r) { if (r.value === 'back') putBack(); });
      });
    },
    closePreview: function () { if (previewCart) pickCart(prefs.cart); },
    saveAs: function () {
      if (!previewCart || !myCarts) return;
      const shown = previewCart;
      EP.Ui.ask({ title: 'Save as my game', text: 'A copy of this game goes into My games, with the saves you made here. It is yours to edit.', input: { label: 'Name', value: ownTitle(shown.title), max: 48 },
        buttons: [{ label: 'Save', value: 'save', kind: 'primary' }] }).then(function (res) {
        if (res.value !== 'save' || previewCart !== shown) return;
        const title = ownTitle(res.text), same = titleClash(title, ''), clash = same && same.user ? same : null;
        const finish = function (mode) {
          if (previewCart !== shown) return;
          clearTimeout(compileTimer);
          if (M && !crashed && savesFresh()) safe(function () { persistSaves(); });
          const p = screenProject(), saves = store.get(keySaves(PREVIEW_ID));
          if (mode === 'replace') { if (replaceCartWith(clash, p)) say2('Replaced ' + clash.title + ' with the shared game.', 'ok', restoreLink(clash.id)); return; }
          const saved = mode === 'copy' ? freeTitle(title) : title;
          const id = createUserCart({ title: saved, files: p.files, tabs: p.tabs, active: p.active, from: 'link', saves: saves });
          if (id) { openCart(id); say2('Saved ' + saved + ' as one of your games.'); }
        };
        if (!clash) { finish('new'); return; }
        EP.Ui.ask({ title: 'Replace ' + clash.title + '?', text: 'You already have a game named ' + clash.title + '. Save this as a copy, or replace it? ' + REPLACE_NOTE,
          buttons: [{ label: 'Save as a copy', value: 'copy', kind: 'primary' }, { label: 'Replace ' + clash.title, value: 'replace', kind: 'danger' }] }).then(function (r2) { if (r2.value === 'replace' || r2.value === 'copy') finish(r2.value); });
      });
    }
  };
  let openUi = null, publishUi = null, published = null;
  // The games one has in the Market (my_published.js): under My games, and opened from there as one's own.
  function installMyPublished() {
    if (!authUi || !myCarts || !EP.MyPublished || !EP.Publish || !Share) return;
    const sha256 = function (text) { if (text === null) return Promise.resolve(null); return EP.AuthPublishUi.sha256Hex(new TextEncoder().encode(text)); };
    published = EP.MyPublished.create({
      mine: function () { return authUi.askMine(); }, addressOf: EP.Publish.addressOf, sha256: sha256, split: function (text) { return EP.CartBundle.split(text, EP.CartFiles.ENTRY).files; },
      games: function () { return carts.filter(function (c) { return c.user; }).map(function (c) { return { id: c.id, title: c.title, at: changedAt(c) }; }); },
      textOf: function (id) { const p = projectOfGame(id), b = EP.CartBundle.bundle({ files: p.files, entry: p.entry }); return b.ok ? b.text : null; },
      kept: function (id) { return store.get(keyPublish(id)); }, keep: function (id, text) { store.set(keyPublish(id), text); },
      text: function (c, onBytes) { return authUi.ownText(c, onBytes); },
      picture: function (c) { return c.has_icon || c.icon_url ? Promise.race([authUi.pictureBytes(c).then(EP.AuthPublishUi.bytesToBase64), new Promise(function (ok) { setTimeout(ok, 4000); })]).catch(function () { return null; }) : Promise.resolve(null); },
      ask: function (title, text, market, here) { return EP.Ui.ask({ title: title, text: text, buttons: [{ label: here, value: 'here' }, { label: market, value: 'market', kind: 'primary' }] }).then(function (a) { return a.value; }); },
      tell: function (title, text) { return EP.Ui.ask({ title: title, text: text, notice: true }); },
      copyName: function (id) { return freeTitle(titleOf(id)); }, copy: function (id) { return copyOf(cartById(id), freeTitle(titleOf(id))); },
      replace: function (id, files, m) { return replaceCartWith(cartById(id), { files: files, tabs: [], active: '' }, ownOrigin(m)); },
      // (who played it from the Market here keeps what was saved)
      make: function (files, m) { const was = carts.find(function (c) { return c.market && c.marketSlug === m.slug; }); return createUserCart({ title: m.title || m.slug, files: files, tabs: [], active: '', from: ownOrigin(m), saves: was ? store.get(keySaves(was)) : null }); },
      open: function (id) { if (id !== cartId) openCart(id); arrive('play'); },
      opened: function (id, m) { signHold = false; if (id !== cartId) openCart(id); arrive('play'); signDone(); say2('Opened ' + titleOf(id) + ', version ' + EP.Publish.sayVersion(m.version) + ', from the Market. It is yours to change: Publish sends an update.'); },
      underSign: underSign, signOff: signOff
    });
  }
  // One's own game from the Market runs as it does for everybody there: compiled when the console has checked that it is the team's (compiledOrigin), else not.
  function ownOrigin(m) { return !foreignMarket() && cartMarket && cartMarket.verifiedOfficial && cartMarket.verifiedOfficial(m) ? 'new' : 'market'; }
  // Something of the Market is fetched while the console's screen shows its sign: what get() brings when it is ok, or null when the person went back.
  async function underSign(c, get) {
    arrive('play');
    if (!EP.Sign) return get(function () { /* no bar */ });
    signHold = true; EP.Sign.show({ title: c.title || c.slug, by: c.author || '', slug: c.slug, size: c.size_bytes || 0, picture: c.has_icon ? marketBase() + '/carts/' + encodeURIComponent(c.slug) + '/icon.bmp?v=' + (c.version_code || 0) : '' });
    EP.Sign.part('list', 1e9);
    for (;;) {
      let r = null;
      try { r = await get(function (got, all) { EP.Sign.part('game', got, all); }); } catch (e) { r = { ok: false, error: 'The game did not arrive. Are you online?' }; }
      if (r.ok) return r;
      if (await EP.Sign.fail(r.error, [['again', 'Try again'], ['back', 'Go back']]) !== 'again') { signOff(); return null; }
    }
  }
  const changedAt = function (c) { return +store.get(keyChanged(c.id)) || c.at || 0; };
  function installOpenUi() {
    openUi = EP.OpenUi.create({ button: el.game, colours: CONSOLE_RGB, fileInput: $('cartFile'), maxBytes: Share ? Share.MAX_IMPORT_BYTES : 0, embed: !!EMBED,
      games: function () { return carts.map(function (c) { return { id: c.id, title: c.title, mine: !!c.user, now: cartReady && c.id === cartId, at: c.user ? changedAt(c) : 0, slug: c.market ? c.marketSlug || c.slug || '' : '' }; }).filter(function (g) { return EMBED || g.id !== 'launcher'; }); },
      startMenu: function () { return cartById('launcher') && cartId !== 'launcher' ? function () { openCart('launcher'); arrive('play'); } : null; },
      faces: function () { return EP.GameFaces ? Promise.resolve(EP.GameFaces) : loadScript('game_faces.js').then(function () { return EP.GameFaces; }); }, face: gameFace,
      preview: function () { return previewCart ? previewCart.title : ''; },
      market: published && { look: function () { return published.look(); }, open: function (slug) { published.open(slug); }, picture: function (c) { return authUi.pictureBytes(c); }, signIn: function () { authUi.openLoginModal('To show your games, the Market has to know who you are.'); } },
      examples: function () { const f = myCarts && examples(); return f ? f.list().then(function (m) { return Array.from(m.values()).map(function (e) { return { id: e.id, title: e.title }; }); }) : null; },
      act: { openGame: function (id) { if (id !== cartId) openCart(id); arrive('play'); }, newGame: actions.newCart, example: function (id) { openExampleAsGame(id).then(function (r) { if (r && r.ok) arrive('play'); }); }, importText: importText, importRefused: actions.importRefused, paste: actions.pasteImport,
        rename: actions.renameCart, copy: actions.copyGame, remove: actions.deleteCart } });
  }
  // the picture of an own game: the one it has on its publish page, else its newest screen
  function gameFace(id) {
    try { const d = JSON.parse(store.get(keyPublish(id)) || 'null'); if (d && d.picture) return EP.AuthPublishUi.base64ToBytes(d.picture); } catch (e) { /* none */ }
    return id === cartId ? bestPicture() : null;
  }
  function installMenu() {
    EP.Ui.menu($('btnMore'), $('morePop'));
    Array.prototype.forEach.call($('morePop').querySelectorAll('[data-for]'), function (b) { b.addEventListener('click', function () { const t = $(b.dataset.for); if (!t.disabled) t.click(); }); });      // what the code's own row has, with its keys
    $('btnDownload').addEventListener('click', function () { actions.downloadEmber(); });
    $('btnAbout').addEventListener('click', function () {
      EP.Ui.ask({ title: 'Ember Pocket', notice: true, text: 'A small handheld with a 160 x 144 screen and 16 colours that you program yourself, in the language ember. The games run right here in the browser, and on real handhelds too.\n\nYour games and saves stay in this browser until you share or publish them.\n\nThis is build ' + BUILD_NAME + '.' });
    });
  }
  const BUILD_NAME = (function () { const m = document.querySelector('meta[name="ember-build"]'); return m ? m.content : 'from the repository'; })();
  // what was typed on the publish page of a game, and the way back to it after signing in (the page is left for that)
  const keyChanged = function (id) { return NS + 'changed:' + id; };
  const keyPublish = function (id) { return NS + 'publish:' + id; };
  const K_PUBLISH_BACK = NS + 'publish-back';
  function installPublish() {
    const button = EP.Ui.btn('Publish', '', function () { shareUi.close('quiet'); publishUi.open(); });
    button.id = 'btnPublish';
    const acc = function () { const st = authUi.getState(); return { online: st.online, providers: st.providers, user: st.authenticated ? st.user : null, mine: st.myCarts }; };
    publishUi = EP.Publish.create({
      game: function () { const c = cartById(cartId); return { id: cartId, title: c ? c.title : cartId }; },
      bundle: function () { const p = currentProject(); return EP.CartBundle.bundle({ files: p.files, entry: p.entry }); },
      account: acc, refreshAccount: function () { return authUi.refreshAuth(); }, refreshMine: function () { return authUi.fetchMyCarts(); },
      signIn: function () { authUi.openLoginModal('To publish, the Market has to know whose game it is. What you typed is kept.', true); },
      send: function (p) { return authUi.send(p); },
      picture: screenNow, bestPicture: bestPicture, playsBeside: function () { return !inApp() && window.innerWidth >= 980; }, errors: function () { return errCount; },
      kept: function () { return carts.filter(function (c) { return !c.user && !c.market; }).map(function (c) { return c.id; }); },
      keep: { get: function (id) { return store.get(keyPublish(id)); }, set: function (id, t) { store.set(keyPublish(id), t); } },
      oldPicture: function (c) { return authUi.pictureBytes(c); }, oldText: function (c) { return authUi.ownText(c); }, marketHost: foreignMarket,
      pretendScores: cartMarketSandbox(), saveFile: function (name, text) { download(name, text, 'application/json'); },
      goTo: function (path, line) { openAt(path, line, 0); }, backTo: function () { return $('btnShare'); },
      cartLink: function (slug) { return authUi.cartLinkFor(slug, 'market'); }, openMarket: function (slug) { authUi.openMarketModal({ focus: slug }); }, openMine: function () { authUi.openMyCartsModal(); },
      copyOut: function (b, label, text) { copyOut(b, label, text, textCopyFallback(text), label); },
      published: function (cart) { addLog('Published ' + cart.title + ' (version ' + EP.Publish.sayVersion(cart.version) + ')' + (cart.status === 'pending' ? ': it is being looked at.' : '.'), 'ok'); if (cartMarket && cartMarket.refresh) cartMarket.refresh(); }
    });
    return button;
  }
  // a draft's scoreboard calls against made-up scores (the switch is under Details of the publish page)
  function cartMarketSandbox() {
    return {
      get: function () { return !!(cartMarket && cartMarket.isDevSandbox && cartMarket.isDevSandbox()); },
      set: function (on) {
        if (!cartMarket || !cartMarket.setDevSandbox) return false;
        const c = cartById(cartId);
        cartMarket.setDevSandbox(!!on, (c && (c.marketSlug || c.id)) || 'local_sandbox');
        if (!on) syncLeaderboardCart(c, false);
        return cartMarket.isDevSandbox();
      }
    };
  }
  // "Update" in My games in the Market: the game that was published under this address, here or fetched from there, or the one that is open, said out loud
  function updatePublished(c) {
    const fetched = function () { published.open(c.slug).then(function (id) { if (id) setTimeout(function () { if (id === cartId) publishUi.open(); }, 600); }); };
    const mine = carts.filter(function (x) { try { return (JSON.parse(store.get(keyPublish(x.id)) || 'null') || {}).live === c.slug; } catch (e) { return false; } })[0];
    if (mine && !(published && mine.user)) { if (mine.id !== cartId) openCart(mine.id); setTimeout(function () { publishUi.open(); }, mine.id === cartId ? 0 : 600); return; }
    const now = titleOf(cartId), open = cartById(cartId);
    if (published && (mine || !open || !open.user)) { fetched(); return; }
    EP.Ui.ask({ title: 'Update ' + c.title, text: 'Go on from ' + c.title + ' as it is in the Market? Or is ' + now + ', which is open now, the next version of it?',
      buttons: [{ label: 'Use ' + now, value: 'yes' }].concat(published ? [{ label: 'Open ' + c.title, value: 'open', kind: 'primary' }] : []) }).then(function (a) {
      if (a.value === 'open') { fetched(); return; }
      if (a.value !== 'yes') return;
      let d = {}; try { d = JSON.parse(store.get(keyPublish(cartId)) || 'null') || {}; } catch (e) { d = {}; }
      d.live = c.slug; d.title = c.title; if (d.line === undefined) d.line = c.summary || ''; if (!d.kind) d.kind = c.tag;
      store.set(keyPublish(cartId), JSON.stringify(d));
      publishUi.open();
    });
  }
  function installShareUi() {
    const button = $('btnShare');
    if (!button || !EP.ShareUi || !Share) return;
    shareUi = EP.ShareUi.create({ button: button, publish: authUi ? installPublish() : null, bar: $('previewBar'), moreBars: [$('previewBarMore')], state: shareState, framed: framedPage,
      copyOut: copyOut, textFallback: textCopyFallback, act: actions });
    window.addEventListener('hashchange', function (ev) {
      if (EMBED || LIVE || !cartReady) return;       // (the live page plays the project's game and nothing else)
      const r = Share.decodeHash(location.hash);
      if (r.none) {
        if (previewLink && cartId === PREVIEW_ID && ev && String(ev.oldURL).indexOf('#share=') >= 0) actions.closePreview();   // Back from the link
        return;
      }
      if (!r.ok) { refuseLink(r.reason); return; }
      if (previewLink && previewLink.check === r.check) return;
      if (consumedLinks.has(r.check)) {
        clearFragment();
        setStatus(['That shared game was closed. Reload the page to open it again.']);
        return;
      }
      openPreview(r);
    });
  }

  // a shared link whose bundle hung the compiler last time: nothing compiles until the visitor chooses; the marker stays meanwhile
  function showHungLink(r) {
    const run = function () { heldLinkMarker = null; store.del(K_COMPILING); openPreview(r); };
    const close = function () { heldLinkMarker = null; store.del(K_COMPILING); consumedLinks.add(r.check); clearFragment(); setStatus(['shared game closed']); };
    addLogAction('this shared game hung the console the last time it was opened, so it was not run.', 'warn', 'Run it anyway', run);
    const li = el.logList.lastElementChild;
    if (li) { const b = document.createElement('button'); b.type = 'button'; b.className = 'link'; b.textContent = 'Close preview'; b.addEventListener('click', close); li.appendChild(document.createTextNode(' ')); li.appendChild(b); }
    setStatus(['this shared game hung the console the last time it was opened, so it was not run: ', { link: 'Run it anyway', fn: run }, ' or ', { link: 'Close preview', fn: close }]);
  }

  // ---- boot -----------------------------------------------------------------------------------------------------------
  // The Market's list for whoever waits for a game: its pictures come later (cart_market.js). askAgain: after a failure.
  let marketListed = null;
  function askMarket() {
    marketBootRefresh = (marketListed ? Promise.resolve() : baselinesP || Promise.resolve()).then(function () { return cartMarket.refresh(); });
    marketListed = (marketListed ? Promise.resolve() : baselinesP || Promise.resolve()).then(function () { return cartMarket.listed(); });
    return marketListed;
  }
  function gameHere(slug) {
    return cartById(slug) || (EP.CartMarket && cartById(EP.CartMarket.sanitizeCartId(slug))) || carts.find(function (x) { return x.slug === slug || x.marketSlug === slug; }) || null;
  }
  // A game of the Market by its address, here and ready to be opened: { ok, id } or { ok: false, gone, error }. One that is here already is not held up by a Market that
  // takes more than three seconds to answer.
  async function marketCart(slug) {
    if (cartMarket && cartMarket.enabled()) {
      let entries = cartMarket.entries ? cartMarket.entries() : [];
      if (!entries.length) {
        const wait = [marketListed || askMarket()];
        if (gameHere(slug)) wait.push(new Promise(function (ok) { setTimeout(ok, 3000); }));
        await Promise.race(wait);
        entries = cartMarket.entries();
      }
      if (entries.length && EP.Sign) EP.Sign.part('list', 1e9);
      const match = entries.find(function (e) { return e && e.slug === slug && e.kind !== 'bootloader'; }), existing = gameHere(slug);
      if (match && (!existing || (existing.marketVersionCode || 0) < (match.version_code || 0))) {
        if (EP.Sign) { EP.Sign.name(match.title, match.author); EP.Sign.part('game', 0, match.size_bytes || 0); }
        const ok = await cartMarket.install(match._idx);
        if (!ok && !existing) return { ok: false, error: cameToNothing(cartMarket.why ? cartMarket.why() : 1) };
      }
    }
    const hit = gameHere(slug);
    if (!hit) return { ok: false, gone: !!(cartMarket && cartMarket.entries && cartMarket.entries().length), error: 'The Market cannot be reached. Are you online?' };
    if (hit.lazy) try { if (EP.Sign) EP.Sign.blind(); await cartTextReady(hit); } catch (e) { return { ok: false, error: 'The game did not arrive. Are you online?' }; }      // the page's own copy: its text is fetched here, under the sign
    return { ok: true, id: hit.id };
  }
  // the numbers of cart_market.js (and of the start menu, console/carts/launcher/market.ember) in words
  function cameToNothing(code) {
    return code === 3 ? 'The game arrived damaged. Try it once more.' : code === 4 ? 'It is not what it says it is, so it was refused.' : code === 5 ? 'It needs a newer Ember Pocket.' :
      code === 7 ? 'The game does not run here.' : code === 8 ? 'This browser has no room for it.' : 'The game did not arrive. Are you online?';
  }
  // Play in the page's Market: its window goes at once, and the console's screen shows what is coming, what went wrong and what can be done.
  async function playFromMarket(slug, meta) {
    const c = (meta && meta.cart) || {}, have = gameHere(slug), held = have && (have.marketVersionCode || 0) >= (c.version_code || 0) && !have.lazy;
    arrive('play');
    if (!held && EP.Sign) { signHold = true; EP.Sign.show({ title: c.title || slug, by: c.author || '', slug: slug, size: c.size_bytes || 0, picture: c.has_icon ? marketBase() + '/carts/' + encodeURIComponent(slug) + '/icon.bmp?v=' + (c.version_code || 0) : '' }); }
    for (;;) {
      let res = null;
      try { res = await marketCart(slug); } catch (e) { res = null; }
      if (res && res.ok) {
        if (meta && (meta.shell === 'plus' || meta.shell === 'pocket')) cartById(res.id).shell = meta.shell;
        signHold = false; coldLoadCart(res.id); rebuildPicker(); nameMarketGame(slug, res.id, true); signDone();
        return res;
      }
      const what = await signFailed(res);
      if (what !== 'again') { signOff(); if (what === 'market' && authUi) authUi.openMarketModal({ focus: slug }); return { ok: false, said: true }; }
      askMarket();
    }
  }
  function marketBase() { return (EP.CartMarket && EP.CartMarket.resolveBaseUrl(null, location, askForeignMarket)) || '/api/v1'; }
  function signFailed(res) {
    const words = res && res.gone ? 'This game is not in the Market any more.' : (res && res.error) || 'The Market cannot be reached. Are you online?';
    if (!EP.Sign) return Promise.resolve('market');
    return EP.Sign.fail(words, [['again', 'Try again'], ['market', 'Look in the Market']]);
  }

  // Remix / Fork: a published cart's source becomes a new editable My cart (fresh my_<slug> id, so no save or draft is shared with the original).
  // spec.source already starts with the "// remix of <slug>@<version> by <author>" header (EP.CartMarket.buildRemixSource).
  function remixMarketCart(spec) {
    if (!myCarts || !Share || !EP.CartFiles) return { ok: false, error: 'Remix needs your My games list, which is not available here.' };
    if (!spec || typeof spec.source !== 'string' || !spec.source.length) return { ok: false, error: 'There is no source to remix.' };
    const files = EP.CartBundle.split(spec.source, EP.CartFiles.ENTRY).files;   // a game of several files comes apart into them, indented as it was written
    const title = freeTitle(String(spec.title || spec.slug || 'Cart') + ' remix');
    const id = createUserCart({ title: title, files: files, tabs: [], active: '', from: 'remix' });
    if (!id) return { ok: false, error: 'The remix could not be saved: free some browser storage or delete one of your games.' };
    openCart(id);
    say2('Remixed ' + spec.slug + ' as ' + title + '. This is your own editable copy; the original is unchanged.', 'ok');
    return { ok: true, id: id };
  }

  // ?market_cart=<slug> plays that game of the Market and says whose it is; ?cart=<slug> plays a cart that is not already one of the page's own (an installed cart is picked at
  // boot by pickCartFromQuery). The game is fetched before anything is on the screen, under its sign: nobody sees the start menu first.
  //   { id, slug, linked } it is here; { gone, slug, linked } there is no such game; { market, slug } the person rather looks in the Market; null: no such link
  async function linkedGame() {
    if (EMBED || LIVE || !cartMarket || !EP.CartMarket || typeof EP.CartMarket.parseDeepLink !== 'function' || strayAddress()) return null;
    const link = EP.CartMarket.parseDeepLink(location.search), slug = link.marketCart || (link.cart && !gameHere(link.cart) ? link.cart : ''), linked = !!link.marketCart;
    if (!slug) return null;
    for (;;) {
      let res = null;
      try { res = await marketCart(slug); } catch (e) { res = null; }
      if (res && res.ok) return { id: res.id, slug: slug, linked: linked };
      if (res && res.gone) return { gone: true, slug: slug, linked: linked };
      addLog((linked ? '?market_cart=' : '?cart=') + slug + ' could not be loaded from the Market' + (res && res.error ? ': ' + res.error : '.'), 'warn');
      const what = await signFailed(res);
      if (what !== 'again') return { market: what === 'market', slug: slug, linked: linked };
      askMarket();
    }
  }
  // what there is to say about the link once the game, or the start menu, is on the screen
  function handleMarketDeepLinks(coming) {
    if (EMBED || !EP.CartMarket || typeof EP.CartMarket.parseDeepLink !== 'function') return;
    const link = EP.CartMarket.parseDeepLink(location.search), stray = strayAddress(), odd = QS.get('cart'), known = Promise.resolve(authUi && authUi.ready).catch(function () { return null; });
    if (stray) { known.then(function () { sayMissing('There is nothing at ' + stray.slice(0, 60), 'nothing'); }); return; }
    if (!link.marketCart && !link.cart) { if (odd && !cartById(odd.toLowerCase()) && !EP.Embed.resolveCart(odd, carts.map(function (c) { return c.id; })).found) known.then(function () { sayMissing('There is no game called ' + odd.slice(0, 40) + ' here', 'cart'); }); return; }
    if (!coming) {
      const local = link.cart && gameHere(link.cart);
      if (local && cartId !== local.id && !previewCart && cartReady) { coldLoadCart(local.id); rebuildPicker(); }
      return;
    }
    if (coming.id) { if (coming.linked && cartId === coming.id) nameMarketGame(coming.slug, coming.id); return; }
    known.then(function () {
      if (!coming.gone) { leaveMarketGame(); if (coming.market && authUi) authUi.openMarketModal({ focus: coming.slug }); return; }
      if (coming.linked) goneFromMarket(); else sayMissing('There is no game called ' + coming.slug + ' here', 'cart');
    });
  }
  async function goneFromMarket() {
    say2('There is no game at this link any more.', 'err'); leaveMarketGame();
    const a = await EP.Ui.ask({ title: 'This game is not there any more', text: 'Its author may have taken it off the Market, or it is still being looked at.', buttons: [{ label: 'See the Market', value: 'market', kind: 'primary' }], dismiss: 'Close' });
    if (a.value === 'market' && authUi) authUi.openMarketModal();
  }
  // An address that leads nowhere says so, over the start menu, with the way to the Market. The address goes: a reload opens what was open.
  function sayMissing(title, param, text) {
    say2(title + '.', 'err');
    try { const u = new URL(location.href); u.searchParams.delete(param); EP.Ui.address(pageBase() + u.search); } catch (e) { /* the address stays */ }
    const market = !!(authUi && authUi.getState().marketOnline) && !text;
    EP.Ui.ask({ title: title, text: text || (market ? 'Look in the Market?' : 'Perhaps the name is written differently: the list of games is behind the name over the code.'), dismiss: market ? 'Stay here' : 'OK', notice: !market,
      buttons: market ? [{ label: 'Look in the Market', value: 'market', kind: 'primary' }] : undefined }).then(function (a) { if (a && a.value === 'market' && authUi) authUi.openMarketModal(); });
  }
  // the folder this page is served from: where its own script comes from. A site that answers every address with this page is asked for things that are not there.
  function pageBase() { const s = document.querySelector('script[src*="app.js"]'); return s ? new URL('.', s.src).pathname : location.pathname; }
  // ?nothing=/a/b: 404.html of the site led here (tools/pages_404.html). Only what looks like an address is repeated to the person.
  function strayAddress() {
    const p = location.pathname, b = pageBase(), led = QS.get('nothing');
    if (EMBED || LIVE) return '';
    if (led !== null) return /^\/[\w.~%\/-]{1,60}$/.test(led) ? led : 'that address';
    return p !== b && p !== b + 'index.html' ? p : '';
  }

  // A game of the Market is on the screen: its address stands in the address bar, so that one can hand it on from there (written over the one before: Back leaves as it did).
  // quiet: it was chosen in the Market, not brought by a link, and no line has to say whose it is.
  function nameMarketGame(slug, id, quiet) {
    const e = ((cartMarket && cartMarket.entries && cartMarket.entries()) || []).filter(function (x) { return x && x.slug === slug; })[0] || {}, c = cartById(id);
    marketGame = { id: id, quiet: !!quiet, title: e.title || (c && c.title) || slug, author: e.author || '', more: function () { if (authUi) authUi.openMarketModal({ focus: slug }); } };
    refreshPreviewBar();
    if (foreignMarket()) return;                       // an address never hands on another Market
    try { const u = new URL(location.href); u.searchParams.delete('cart'); u.searchParams.set('market_cart', slug); EP.Ui.address(u.pathname + u.search); } catch (e2) { /* the address stays */ }
  }

  // A link (?market=) that points the Market at another host: ask once with an in-page question that names the host, before
  // anything is fetched; the answer is kept for this visit only and never stored. Embedded pages never use such a host.
  let foreignMarketOk = false;
  function askForeignMarket(host) { return foreignMarketOk && !!host; }
  function settleForeignMarket() {
    const host = (!EMBED && EP.CartMarket && EP.CartMarket.foreignMarketHost) ? EP.CartMarket.foreignMarketHost(location) : '';
    if (!host) return Promise.resolve();
    return EP.Ui.ask({ title: 'This link leads to another Market', text: 'It points the Market at ' + host + '. The games there are not from the Ember Market and nobody here has looked at them. Use that Market, for this visit only?',
      dismiss: 'No, use the Ember Market', buttons: [{ label: 'Yes, use ' + host, value: 'yes', kind: 'danger' }] }).then(function (a) {
      foreignMarketOk = a.value === 'yes';
      if (foreignMarketOk) addLog('Market: using ' + host + ' (from the link) for this visit. It is not the Ember Market.', 'warn');
    });
  }
  function foreignMarket() { return foreignMarketOk && EP.CartMarket && EP.CartMarket.foreignMarketHost ? EP.CartMarket.foreignMarketHost(location) : ''; }
  function leaveForeignMarket() { const u = new URL(location.href); u.searchParams.delete('market'); u.searchParams.delete('market_cart'); location.assign(u.pathname + u.search); }

  async function boot() {
    if (!EMBED && !LIVE && EP.CartMarket && EP.CartMarket.foreignMarketHost && EP.CartMarket.foreignMarketHost(location)) {
      await settleForeignMarket();                  // a ?market= link to another host is asked about before any request goes out
    }
    workspace = EP.Workspace.create({
      tabs: { code: $('tabCode'), sprites: $('btnSprite'), map: $('btnMap'), palette: $('btnPalette'), music: $('tabMusic'), saves: $('btnSaves'), docs: $('tabDocs'), log: $('tabLog') },
      panels: { code: $('codePanel'), sprites: $('spritesPanel'), map: $('tilemapPanel'), palette: $('palettePanel'), music: $('musicPanel'), saves: $('savesPanel'), docs: $('apiPanel'), log: $('logPanel') },
      phone: function () { return inApp() ? phone : null; }, leave: function (was) { if (was === 'sprites' && EP.SpriteUI && EP.SpriteUI.isOpen()) EP.SpriteUI.close('tab'); } });
    $('btnSprite').addEventListener('click', function () { if (EP.SpriteUI && EP.SpriteUI.isOpen()) EP.SpriteUI.close('tab'); });   // a press on its own tab goes back to the wall
    el.logPanel.addEventListener('toggle', function () { if (el.logPanel.open) { logUnread = false; markLog(); el.logList.scrollTop = el.logList.scrollHeight; } });
    if (!EMBED && EP.Phone && EP.Phone.create) phone = EP.Phone.create({
      openScreen: openScreen, tall: function () { return activeShell === 'pocket' && !LIVE; },
      jumpToFirstError: goToFirstError,
      onPreviewChip: function () { actions.saveAs(); },
      onMode: function (on, host) {
        filesHost = on ? host : null;
        if (on) dockFiles(); else { if (fileUi) fileUi.undock(); phoneView = null; if (renderer) relayout(); }
        if (workspace) workspace.sync();
      },
      onLayout: function (v) { phoneView = v; if (renderer) relayout(); },
      revealCaret: function () { editor.revealCaret(); }
    });
    const own = new Map();                         // (a page without browser storage, as every framed copy: the shaders' run time limit keeps its record here)
    renderer = EP.Render.create(el.screen, el.fx, store.ls() ? {} : { storage: { getItem: function (k) { return own.has(k) ? own.get(k) : null; }, setItem: function (k, v) { own.set(k, v); }, removeItem: function (k) { own.delete(k); } } });
    audio = EP.Audio.create({ onState: function () { if (audioWake) audioWake.onState(); }, evenTicks: EVEN, musicFirst: MFIRST,
                             loadScript: loadScript, onLog: function (line) { addLogBatch([line], 'trace'); } });
    // iPadOS reports MacIntel; GestureEvent keeps desktop Chromium's touch emulation out
    const iosWebKit = /iP(hone|ad|od)/.test(navigator.userAgent) ||
      (navigator.platform === 'MacIntel' && navigator.maxTouchPoints > 1 && 'ongesturestart' in window);
    audioWake = installAudioWake({ audio: audio, win: window, doc: document, note: el.soundNote,
      muted: function () { return prefs.muted; }, now: function () { return performance.now(); },
      renewOnReturn: iosWebKit });
    editor = EP.Editor.create(el.editor, {
      onChange: function (text, kind, extra) {
        if (docsUi && text !== docsInsertedText) docsUi.codeChanged();
        clearTimeout(compileTimer);
        const released = holdSeen; holdSeen = false;
        if (released && text === lastCompiledSrc && !restoredPending) { draftDirty = true; return; }   // a forced compile already ran on this exact text
        if (extra && extra.stepKind === 'restore') {
          // an undo/redo across a Restore swaps whole texts: the replaced text is kept exactly like putInEditor keeps it
          const kept = keepReplaced(cartId, extra.replaced, text);
          if (kept) offerPrev(cartId, 'the text that was replaced is kept in browser storage.');
          else if (kept === null) addLog('browser storage did not take the text that was replaced, so it could not be kept', 'err');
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
      onNavigate: onNavigateFiles,
      otherFnNames: function () { return EP.Sym.otherNames('fn'); },
      onHistory: function (canUndo, canRedo) { el.undo.disabled = $('wsUndo').disabled = !canUndo; el.redo.disabled = $('wsRedo').disabled = !canRedo; if (phone) phone.history(canUndo); },
      onCompileNow: function () { compile('edit'); },
      onReset: function () { compile('reset'); },
      onEscape: function () { if (inApp()) phone.closeAll(); else try { el.shell.focus({ preventScroll: true }); } catch (e) { /* ignore */ } }
    });
    musicHook = installMusicHook({ EP: EP, el: el, loadScript: loadScript,
      getAudio: function () { return audio; }, getPrefs: function () { return prefs; }, getMusicOff: function () { return MFIRST && !prefs.music; },
      getPaused: function () { return paused; }, setPaused: function (v) { paused = v; }, refreshChip: refreshChip,
      editor: editor, getCartId: function () { return cartId; }, addLog: addLog, palette: palette,
      otherFiles: function () { return session.order.filter(function (p) { return p !== session.active; }).map(function (p) { return { path: p, text: session.texts[p] }; }); },
      openFile: function (path, then) { switchTo(path); then(); }, goTo: function (path, line) { openAt(path, line, 0); },
      secondConsole: function () { return loadChecker().then(function (c) { return c ? c.M : null; }); }, drain: function (M2) { drainAudio(true, M2); } });
    paletteHook = installPaletteHook({ EP: EP, el: el, isEmbed: !!EMBED, loadScript: loadScript, editor: editor, addLog: addLog, palette: palette,
      consoleColours: function () { return { rgb: CONSOLE_RGB.slice(), names: PALETTE_NAMES.slice() }; },
      otherFiles: function () { return session.order.filter(function (p) { return p !== session.active; }).map(function (p) { return { path: p, text: session.texts[p] }; }); },
      openFile: function (path, then) { switchTo(path); then(); },
      reset: function () { compile('reset'); } });
    tilemapHook = installTilemapHook({ EP: EP, el: el, doc: document, isEmbed: !!EMBED, loadScript: loadScript,
      editor: editor, getCartId: function () { return cartId; }, getActivePath: function () { return session.active; },
      addLog: addLog, palette: palette, compileNow: compileNow,
      otherFiles: function () { return session.order.filter(function (p) { return p !== session.active; }).map(function (p) { return { path: p, text: session.texts[p] }; }); },
      openFile: function (path, then) { switchTo(path); then(); },
      jumpTo: function (line) { openAt(session.active, line, 0); },
      show: function () { workspace.show('map'); } });
    editor.ext.ta.addEventListener('keydown', function (ev) {
      if (!lockedCart() || ev.ctrlKey || ev.metaKey || ev.altKey) return;
      if (ev.key.length === 1 || ev.key === 'Backspace' || ev.key === 'Delete' || ev.key === 'Enter') refusePreviewEdit();
    });
    EP.IDE.attach(editor, { onNavigate: onNavigateFiles, openFile: openFile, openDocs: openDocs, log: function (m) { addLog(m, 'warn'); },
      palette: palette, status: status, compileNow: compileNow, loadSpriteUI: loadSpriteUI,
      showSprites: function () { workspace.show('sprites'); }, newSprite: function () { workspace.show('sprites'); spriteWall.show(); spriteWall.choose(); }, spriteHost: function () { return $('spritesPanel'); }, onSprites: onSprites });   // 2.13.3: a part that throws is skipped and logged
    installSprites();
    editor.setReadOnly(true);                       // until a cart is loaded the text belongs to no cart
    audioWake.start();
    installFilesUi();
    if (!EMBED && !LIVE && EP.AuthPublishUi && EP.AuthPublishUi.create) {
      authUi = EP.AuthPublishUi.create({
        authBar: $('authBar'),
        apiBase: (EP.CartMarket && EP.CartMarket.resolveBaseUrl(null, location, askForeignMarket)) || '/api/v1',
        verifyOfficial: function (c) { return !!(cartMarket && cartMarket.verifiedOfficial && cartMarket.verifiedOfficial(c)); },
        whenMarketReady: function () { return marketBootRefresh; },
        marketHost: foreignMarket(), leaveMarketHost: leaveForeignMarket,
        onPlayMarketCart: playFromMarket,
        onRemixCart: function (spec) { const r = remixMarketCart(spec); if (r.ok) arrive('code'); return r; },
        onUpdate: updatePublished, onOwn: function (slug) { if (published) published.open(slug); },
        beforeSignIn: function () { persistDraft(); if (publishUi && publishUi.isOpen()) store.set(K_PUBLISH_BACK, JSON.stringify({ cart: cartId, at: Date.now() })); else if (openUi && openUi.asked()) store.set(K_PUBLISH_BACK, JSON.stringify({ list: 1, at: Date.now() })); },
        onPublished: function () { if (cartMarket && cartMarket.refresh) cartMarket.refresh(); },
        onLog: addLog,
      });
    }
    installMyPublished();
    installOpenUi();
    if (!EMBED) { installMenu(); installShareUi(); }
    loadPrefs();
    shellOverride = CONSOLE_PARAM || prefs.shellModel || 'auto';
    activeShell = computeShell(null, '');
    if (hasPlusShell() && typeof EP.PlusShell.create === 'function') {
      plusShell = EP.PlusShell.create({
        shellEl: el.shell,
        initialShell: activeShell,
        onButtonChange: function (_bits, bit, pressed) {
          if (pressed && typeof bit === 'number' && bit >= 0) { latched |= (1 << bit); plusUsed = true; }
          updateDown();
        },
        onStickChange: function (_idx, v) { if (v && (v.x || v.y)) plusUsed = true; },
        onShellChange: function (mode) {
          const next = mode === 'plus' ? 'plus' : 'pocket';
          const changed = next !== activeShell;
          activeShell = next;
          if (changed && renderer) relayout();
        }
      });
    }
    if (EMBED) startEmbed();
    el.keep.checked = prefs.keep;
    el.interp.checked = prefs.interp;
    el.vol.value = String(Math.round(prefs.vol * 100));
    audio.setVolume(prefs.vol);
    applyShell(null, '');
    applyScreen(); applySoundButton(); applyMusicButton();
    refreshChip();
    if (window.ResizeObserver) new ResizeObserver(relayout).observe(el.well);
    window.addEventListener('resize', relayout);
    relayout();
    try {
      const mq = window.matchMedia('(resolution: ' + (window.devicePixelRatio || 1) + 'dppx)');
      if (mq.addEventListener) mq.addEventListener('change', relayout);
    } catch (e) { /* ignore */ }
    requestAnimationFrame(frame);

    try {
      M = await loadModule();
    } catch (e) {
      savesDead = true; if (SAVES_UI) sv.where.textContent = 'The console did not start, so saves cannot be moved from this page.';
      signOff();
      el.noMsg.textContent = String((e && e.message) || e);
      el.nosupport.hidden = false;
      const kept = store.get(keyDraft(prefs.cart));
      editor.setValue((typeof kept === 'string' && kept.length) ? kept :
        '// The console could not start in this browser, so there is no game to run.\n' +
        '// You can still read code here.\n');
      setStatus(['no console ' + MID + ' ' + String((e && e.message) || e)]);
      refreshChip();
      return;
    }
    if (EP.Sign) EP.Sign.part('program', 1e9);
    if (usingJS) addLog('running the pure-JS console (slower)', 'warn');
    if (LIVE) LIVE.attach(M);                        // the live page records what goes into the module (seed, loads, ticks)
    const rv = safe(function () {
      palBuild = -1; palReset = -1;
      renderer.setPalette(M.HEAPU8.slice(M._ec_palette_rgba(), M._ec_palette_rgba() + 64), glowBytes());
      carts = [];
      const n = M._ec_cart_count();
      for (let i = 0; i < n; i++) {
        const id = M.UTF8ToString(M._ec_cart_name_ptr(i), M._ec_cart_name_len(i));
        const text = M._ec_cart_src_len(i) > 0 ? M.UTF8ToString(M._ec_cart_src_ptr(i), M._ec_cart_src_len(i)) : '';
        carts.push(text ? shippedCart(id, text) : lazyCart(id));
      }
      if (!LIVE && carts.some(function (c) { return c.lazy; }) && window.EmberCartFetch && EP.CartMarket && EP.CartMarket.sha256Hex) {
        cartFetch = window.EmberCartFetch.create({ stamp: EP.Load.stamp(), fetch: EP.Load.fetch, sha256Hex: function (u8) { return EP.Load.sha256(u8, EP.CartMarket.sha256Hex); } });
        baselinesP = giveBaselines();
        cartFetch.list().then(function (m) { m.forEach(function (e) { if (e.boards) gameBoards.set(e.id, e.boards); }); }).catch(function () { /* giveBaselines says it */ });
      }
      // Keep the bootloader first so it sits at the top of the cart picker and acts as the default embed cart.
      const li = carts.findIndex(function (c) { return c.id === 'launcher'; });
      if (li > 0) carts.unshift(carts.splice(li, 1)[0]);
    });
    if (rv === ABORT) return;
    if (myCarts) loadMyCarts();
    if (!EMBED && !LIVE && EP.CartMarket && typeof M._ec_market_reset === 'function') {
      const upsertMarketCart = function (rec, silent) {
        let targetCart = null;
        if (EP.Saves && typeof EP.Saves.resolveMarketUpsert === 'function') {
          const res = EP.Saves.resolveMarketUpsert(carts, rec);
          targetCart = res && res.cart ? res.cart : null;
        } else {
          const hit = carts.find(function (x) { return x.id === rec.id && !x.user; });
          if (hit && rec.official) {
            hit.title = rec.title || hit.title;
            hit.orig = rec.src;
            hit.official = true;
            hit.slug = rec.slug || hit.id;
            delete hit.origFiles;
            targetCart = hit;
          } else if (!hit) {
            targetCart = { id: rec.id, slug: rec.slug || rec.id, title: rec.title || rec.id.toUpperCase(), orig: rec.src, market: true, official: !!rec.official };
            carts.push(targetCart);
          }
        }
        if (targetCart) {
          if (targetCart.orig === rec.src) {
            targetCart.lazy = false;                     // the Market's text came first: the shipped one must not replace it
            takeMarketText(targetCart, rec.src);
          }
          targetCart.market = true;
          targetCart.marketSlug = rec.slug || targetCart.slug || targetCart.id;
          targetCart.marketSha256 = rec.sha256 || '';
          targetCart.marketVersionCode = rec.version_code || 0;
          const rawShell = typeof rec.shell === 'string' ? rec.shell.trim().toLowerCase() : '';
          if (rawShell === 'plus' || rawShell === 'pocket') targetCart.shell = rawShell;
          else delete targetCart.shell;
          if (cartReady && targetCart.id === cartId) applyShell(targetCart);
        }
        if (!silent) rebuildPicker();
      };
      cartMarket = EP.CartMarket.create({
        M: M,
        boardFacts: function (slug, board) {
          const g = gameBoards.get(slug);
          if (g) return Object.prototype.hasOwnProperty.call(g, board) ? g[board] : null;
          return namedBoards.length ? EP.BoardWords.ruleFor(namedBoards, board) || { closed: true } : null;      // what the running text says of its boards
        },
        store: store,
        ns: NS,
        confirmForeignMarket: askForeignMarket,
        onInstallCart: upsertMarketCart,
        onInstallBootloader: function () {
          if (cartId === 'launcher') coldLoadCart('launcher');
        },
        // what page_sign.js asked for while the program was still coming is taken from there, once
        fetchFn: function (url, init) { const first = EP.Sign && EP.Sign.take(String(url)), again = function () { return window.fetch(url, init); }; return first ? first.catch(again) : again(); },
        onBytes: function (slug, bytes) { if (EP.Sign) EP.Sign.part('game', bytes); },
        onCatalogReady: function () {
          syncLeaderboardCart(cartById(cartId), false);
        },
        onLog: addLog,
      });
      cartMarket.restoreInstalled();
      if (!EMBED && cartMarket.enabled()) askMarket();
    }
    // Always boot into the Ember Pocket bootloader by default (even for returning visitors with an older
    // localStorage prefs.cart), unless a specific cart is requested via ?cart=, a shared link, or stuck recovery.
    if (carts.some(function (c) { return c.id === 'launcher'; })) prefs.cart = 'launcher';
    // the games the first screen may need are fetched before anything reads their text: the cart a hung compile left a marker for (its stuck
    // draft is set aside against the original), the cart asked for in the address, and the embedded one
    let bootFetchFailed = null;
    if (cartFetch) {
      const ids = [];
      try { const mk = JSON.parse(store.get(K_COMPILING) || 'null'); if (mk && typeof mk.cart === 'string') ids.push(mk.cart); } catch (e) { /* no marker */ }
      const ask = EMBED ? EMBED.cart : QS.get('cart');
      if (ask && EP.Embed) ids.push(EP.Embed.resolveCart(ask, carts.map(function (c) { return c.id; })).id);
      for (const id of ids) {
        const bc = cartById(id);
        if (!bc || !bc.lazy) continue;
        try { await cartTextReady(bc); } catch (e) { bootFetchFailed = id; addLog('could not load ' + id + ': ' + String((e && e.message) || e), 'err'); }
      }
    }
    let stuck = bootFetchFailed && cartById(bootFetchFailed) && cartById(bootFetchFailed).lazy ? null : takeStuckDraft(cartById);
    let linkStuck = null;
    if (stuck && stuck.link) { linkStuck = stuck; stuck = null; }
    const shared = Share && !LIVE ? Share.decodeHash(location.hash) : { none: true };
    const bootLink = shared.ok ? shared : null;
    if (linkStuck) {                                  // a shared link that hung the compiler is not compiled again unless the visitor says so
      if (bootLink && !EMBED && markerMatches(linkStuck.mark, bundleTextOf(bootLink.project))) heldLinkMarker = linkStuck.marker;
      else store.del(K_COMPILING);
    }
    if (stuck && (stuck.moved || stuck.notDurable)) { prefs.cart = stuck.cart; savePrefs(); }
    if (stuck && stuck.notDurable) heldBack.add(stuck.cart);
    if (EMBED) pickEmbedCart(); else pickCartFromQuery();
    const publishBack = takePublishBack();
    if (publishBack) prefs.cart = publishBack;
    const coming = publishBack || bootLink || heldLinkMarker ? null : await linkedGame();
    if (coming && coming.id) prefs.cart = coming.id;
    if (!carts.some(function (c) { return c.id === prefs.cart; })) {
      prefs.cart = carts.some(function (c) { return c.id === 'launcher'; }) ? 'launcher' : (carts.length ? carts[0].id : 'last_ember');
    }
    rebuildPicker();
    const liveFirst = LIVE ? await LIVE.first() : null;   // the game of the project, or null (the page then says why it waits)
    if (liveFirst) startPreview(liveRecord(liveFirst));
    else if (bootLink && !heldLinkMarker && !LIVE) {
      startPreview(bootLink);
      if (EMBED) el.embedOpen.href = Share.shareBase(location, false) + location.hash;
    } else if (!cartReady) { if (madeGames) await madeGames.ready(prefs.cart); coldLoadCart(prefs.cart); }      // (who did not wait for a slow link has opened something else)
    if (heldLinkMarker) showHungLink(bootLink);
    else if (!shared.ok && !shared.none) {
      if (EMBED) { el.embedNote.textContent = 'This shared game could not be opened: ' + shared.reason; el.embedNote.hidden = false; }
      refuseLink(shared.reason);
    }
    if (stuck && stuck.notDurable) showStuckHeld(stuck.cart, stuck.marker);
    else if (stuck && stuck.moved) {
      showStuckNotice(stuck.cart, stuck.replaced);
      offerKeptProjects(stuck.cart, 'a project is kept in browser storage');
      const pv = store.get(keyPrev(stuck.cart));
      if (typeof pv === 'string' && pv.length) offerPrev(stuck.cart, 'edits you made before an earlier restore are kept in browser storage.');
    } else if (!bootLink || heldLinkMarker) showKeptStuck(prefs.cart);
    if (stuck && stuck.badKey) logBadManifest();
    savesReady = true; refreshSavesUi(); initKeep();
    signDone();
    if (!LIVE) handleMarketDeepLinks(coming);
    if (publishBack && publishUi) Promise.resolve(authUi.ready).then(function () { if (cartId === publishBack) setTimeout(function () { publishUi.open(); }, 700); });   // (a moment for the first picture)
    if (listBack && openUi) Promise.resolve(authUi && authUi.ready).then(function () { setTimeout(function () { if (!EP.Ui.depth()) openUi.open(); }, 300); });
    last = performance.now(); acc = 0;
    if (!EMBED && !EP.Ui.depth()) try { el.shell.focus({ preventScroll: true }); } catch (e) { /* ignore */ }   // a frame must not take the focus from the page around it
  }

  EP.App = {
    get M() { return M; },
    get shown() { return gameShown; },
    get phone() { return phone; },
    get state() { return { audio: audio ? audio.state() : 'none', muted: prefs.muted, buttons: held(), loaded: loaded, paused: paused, trapped: trapped, idle: idle, crashed: crashed, waitsForSaves: blobWait, errCount: errCount, cartId: cartId, usingJS: usingJS, isGL: renderer && renderer.isGL, shell: activeShell }; },
    get plusShell() { return plusShell; },
    savesText: function () { return SF ? savesText().text : ''; }, step: stepTicks,
    session: function () {
      const texts = Object.assign({}, session.texts);
      if (editor) texts[session.active] = editor.getValue();
      return { entry: session.entry, order: session.order.slice(), tabs: session.tabs.slice(), active: session.active, texts: texts };
    },
    liveShow: liveShow,
    compile: compile, store: store, parseDiag: parseDiag, resetMoreText: resetMoreText, markerMatches: markerMatches, fnv1a: fnv1a, editor: function () { return editor; }, renderer: function () { return renderer; }
  };

  void hasFnNames; void logN;
  if (QS.get('worker') !== '1' || document.querySelector('meta[name="ember-build"]')) boot(); else loadScript('dev/worker_try.js');   // (a trial, not on the published site)
})();
