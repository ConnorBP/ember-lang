/* EP.TilemapUI: interactive canvas tilemap editor panel for #tilemapBody.
 * mount(root, ext, host) builds the panel DOM once and returns:
 *   { show, hide, selectAtCaret, onCartSwitch, destroy }
 *
 * Rules:
 *  - Cart text stays the single source of truth; every finished stroke/action writes once via
 *    ext.apply(start, end, text, sel, sel, 'tilemap') (or 'tilemap-new' for new maps).
 *  - Zero HTML-parsing sinks or modal dialogs; all dynamic text is written via textContent.
 *  - Zero global document or navigator references (uses root.ownerDocument and doc.defaultView).
 *  - Every listener, observer, timer and animation frame is tracked and cleaned up on destroy().
 * Classic script, 7-bit ASCII only. */
(function () {
  'use strict';
  var EP = (window.EP = window.EP || {});

  var TOOLS = [
    ['pen', 'Pen', 'P'],
    ['erase', 'Erase', 'X'],
    ['line', 'Line', 'L'],
    ['rect', 'Rect', 'R'],
    ['fill', 'Fill', 'G'],
    ['pick', 'Pick', 'I']
  ];
  var DEF_PAL_CSS = [
    '#0d0f18', '#1b2030', '#2d3347', '#4a536b', '#6d778f', '#9ba4b8', '#c6cedc', '#eef3fa',
    '#66221a', '#a8331e', '#d4401c', '#f06e24', '#f7a629', '#ffd766', '#fff2b2', '#39b8c9'
  ];
  var DEF_NAMES = [
    'VOID', 'NIGHT', 'DUSK', 'SLATE', 'STEEL', 'FOG', 'MIST', 'FROST',
    'CINDER', 'EMBER', 'FLAME', 'BLAZE', 'AMBER', 'GLOW', 'SPARK', 'TIDE'
  ];
  var UNDO_LIMIT = 50;

  function clamp(v, lo, hi) { return v < lo ? lo : (v > hi ? hi : v); }

  function mount(root, ext, host) {
    var TM = EP.Tilemap;
    var doc = root.ownerDocument;
    var win = doc.defaultView || window;
    host = host || {};

    var listeners = [];
    var docListeners = [];
    var winListeners = [];
    var chipListeners = [];
    var extUnsubs = [];
    var roObs = null;
    var destroyed = false;
    var visible = false;
    var raf = 0;

    // ---- state -----------------------------------------------------------------------------------------------
    var cartScan = { active: [], others: [], all: [] };
    var activeIndex = -1;              // index into cartScan.all
    var curBlock = null;               // block in the active file
    var grid = null;                   // working EP.Tilemap grid
    var legend = [];                   // working legend entries
    var tilePx = TM.DEFAULT_TILE_PX;
    var snap = null;                   // grid snapshot while dragging / previewing
    var op = null;                     // { tool, start, last, shift, kbd }
    var undo = TM.makeUndo(UNDO_LIMIT);
    var tool = 'pen';
    var prevTool = 'pen';
    var selectedCh = '#';
    var eraseCh = '.';
    var filled = false;
    var gridOn = true;
    var guideOn = true;
    var spritesOn = true;
    var zoom = 4;                      // 1..24, cellPx = zoom * 4
    var ox = 0, oy = 0, sw = 400, sh = 280, dpr = 1;
    var centre = true;
    var hover = null;
    var cur = { on: false, x: 0, y: 0 };
    var pointers = new Map();
    var gest = null;
    var pan = null;
    var palCss = DEF_PAL_CSS.slice();
    var palNames = DEF_NAMES.slice();
    var spriteCache = new Map();
    var spriteCacheKey = '';
    var formOpen = false;
    var writing = false;
    var seenVersion = -1;
    var seenCart = '';
    var note = '';
    var hoverText = '';
    var E = {};
    var toolBtns = {};
    var editBtns = [];

    // ---- listener tracking helpers ---------------------------------------------------------------------------
    function on(t, ty, fn, o) { t.addEventListener(ty, fn, o); listeners.push({ t: t, ty: ty, fn: fn, o: o }); }
    function onDoc(ty, fn, o) { doc.addEventListener(ty, fn, o); docListeners.push({ t: doc, ty: ty, fn: fn, o: o }); }
    function onWin(ty, fn, o) {
      if (!win || !win.addEventListener) return;
      win.addEventListener(ty, fn, o);
      winListeners.push({ t: win, ty: ty, fn: fn, o: o });
    }
    function onList(list, t, ty, fn, o) { t.addEventListener(ty, fn, o); list.push({ t: t, ty: ty, fn: fn, o: o }); }
    function offAll(list) {
      while (list.length) {
        var l = list.pop();
        l.t.removeEventListener(l.ty, l.fn, l.o);
      }
    }

    function h(tag, cls, text) {
      var e = doc.createElement(tag);
      if (cls) e.className = cls;
      if (text !== undefined && text !== null) e.textContent = String(text);
      return e;
    }
    function clear(node) { while (node.firstChild) node.removeChild(node.firstChild); }
    function btn(parent, cls, text, label, fn, edits) {
      var b = h('button', cls || 'tm-btn', text);
      b.type = 'button';
      if (label) b.setAttribute('aria-label', label);
      if (fn) on(b, 'click', fn);
      if (edits) editBtns.push(b);
      if (parent) parent.appendChild(b);
      return b;
    }
    function isReadOnly() { return !!(host.readOnly ? host.readOnly() : (ext && ext.ta && ext.ta.readOnly)); }
    function activePath() { return host.activePath ? host.activePath() : 'main.ember'; }
    function otherFiles() { return host.otherFiles ? host.otherFiles() : []; }
    function cellPx() { return zoom * 4; }
    function isInputEl(t) { return !!t && (t.tagName === 'INPUT' || t.tagName === 'SELECT' || t.tagName === 'TEXTAREA'); }

    // ---- palette & sprites -----------------------------------------------------------------------------------
    function loadPalette() {
      var p = host.palette ? host.palette() : null, i;
      if (p && p.names && p.names.length >= 16) palNames = p.names.slice(0, 16);
      else palNames = DEF_NAMES.slice();
      if (p && p.rgba && p.rgba.length >= 64) {
        palCss = [];
        for (i = 0; i < 16; i++) palCss.push('rgb(' + p.rgba[i * 4] + ',' + p.rgba[i * 4 + 1] + ',' + p.rgba[i * 4 + 2] + ')');
      } else {
        palCss = DEF_PAL_CSS.slice();
      }
      if (E.tileCol) {
        clear(E.tileCol);
        for (i = 0; i < 16; i++) {
          var o = h('option', '', i + ' ' + palNames[i]);
          o.value = String(i);
          E.tileCol.appendChild(o);
        }
      }
    }
    function refreshSprites() {
      if (!EP.Sprite || !EP.Sprite.scanAll || !EP.Sprite.parse) { spriteCache.clear(); return; }
      var files = [{ path: activePath(), text: ext.ta.value }].concat(otherFiles());
      var key = String(host.cartId ? host.cartId() : '') + '|' + ext.version + '|' + files.length;
      if (key === spriteCacheKey) return;
      spriteCacheKey = key;
      spriteCache.clear();
      var idx = EP.Sym ? EP.Sym.indexFor(ext.ta.value) : null;
      for (var fi = 0; fi < files.length; fi++) {
        var f = files[fi];
        if (!f || typeof f.text !== 'string' || f.text.indexOf('sprite(') < 0) continue;
        var fIdx = fi === 0 ? idx : (EP.Sym ? EP.Sym.index(f.text) : null);
        var sbs = EP.Sprite.scanAll(f.text, fIdx ? fIdx.toks : null);
        for (var bi = 0; bi < sbs.length; bi++) {
          var sb = sbs[bi];
          var rid = EP.Sprite.resolveId ? EP.Sprite.resolveId(sb, fIdx || idx) : { id: Number(sb.idText) };
          if (rid.id >= 0 && rid.id < 64 && !spriteCache.has(rid.id)) {
            var p = EP.Sprite.parse(f.text.slice(sb.body[0], sb.body[1]));
            if (p && p.ok) spriteCache.set(rid.id, p);
          }
        }
      }
    }

    // ---- status & legend lookup ------------------------------------------------------------------------------
    function legendEntry(ch) {
      for (var i = 0; i < legend.length; i++) if (legend[i].ch === ch) return legend[i];
      return null;
    }
    function legendColor(ch) {
      var e = legendEntry(ch);
      if (e && e.col >= 0 && e.col < 16) return palCss[e.col] || DEF_PAL_CSS[e.col];
      return '#667788';
    }
    function say(msg) {
      note = msg || '';
      hoverText = '';
      refreshStatus();
    }
    function refreshStatus() {
      if (!E.status) return;
      var msg = hoverText || note;
      if (E.status.textContent !== msg) E.status.textContent = msg;
    }

    // ---- DOM construction ------------------------------------------------------------------------------------
    function build() {
      clear(root);
      var wrap = h('div', 'tm-wrap');
      E.wrap = wrap;

      // 1. Top bar
      var top = h('div', 'tm-topbar');
      var pickLbl = h('label', 'tm-field');
      pickLbl.appendChild(h('span', 'tm-fl', 'Map'));
      E.mapSel = h('select', 'tm-sel');
      E.mapSel.setAttribute('aria-label', 'Map');
      on(E.mapSel, 'change', onMapSelect);
      pickLbl.appendChild(E.mapSel);
      top.appendChild(pickLbl);

      E.newBtn = btn(top, 'tm-btn tm-primary', '+ New Map', 'Create a new tilemap', function () { toggleNewForm(!formOpen); }, true);
      E.jumpBtn = btn(top, 'tm-btn', 'Jump to code', 'Jump to map in code editor', doJump, false);
      E.badge = h('span', 'tm-badge', 'No map');
      top.appendChild(E.badge);
      E.undoBtn = btn(top, 'tm-btn', 'Undo', 'Undo tilemap edit', function () { doUndoRedo(false); }, false);
      E.redoBtn = btn(top, 'tm-btn', 'Redo', 'Redo tilemap edit', function () { doUndoRedo(true); }, false);
      wrap.appendChild(top);

      // a game without a map: what one is, and one button
      E.empty = h('div', 'empty');
      E.empty.appendChild(h('h3', '', 'No map yet'));
      E.empty.appendChild(h('p', '', 'A map is a level laid out in tiles: floor, walls, doors. You paint it here, and the game draws it.'));
      E.firstBtn = btn(E.empty, 'tb-btn tb-main', 'New map', 'Create a new tilemap', function () { toggleNewForm(true); }, true);
      wrap.appendChild(E.empty);

      // Inline + New Map form
      var form = h('form', 'tm-new');
      form.setAttribute('novalidate', '');
      form.hidden = true;
      E.newForm = form;
      function addField(parent, text, input) {
        var l = h('label', 'tm-field');
        l.appendChild(h('span', 'tm-fl', text));
        l.appendChild(input);
        parent.appendChild(l);
        return input;
      }
      E.newName = addField(form, 'Name', h('input', 'tm-in-name'));
      E.newName.type = 'text';
      E.newName.value = 'level1';
      E.newName.setAttribute('aria-label', 'New map name');
      E.newW = addField(form, 'Tiles across', h('input', 'tm-in-num'));
      E.newW.type = 'number'; E.newW.value = '20'; E.newW.setAttribute('aria-label', 'New map width');
      E.newH = addField(form, 'Tiles down', h('input', 'tm-in-num'));
      E.newH.type = 'number'; E.newH.value = '18'; E.newH.setAttribute('aria-label', 'New map height');
      E.newTile = addField(form, 'Pixels a tile', h('input', 'tm-in-num'));
      E.newTile.type = 'number'; E.newTile.value = '8'; E.newTile.setAttribute('aria-label', 'New map tile size');
      var fActions = h('div', 'tm-new-acts');
      E.createBtn = h('button', 'tm-btn tm-primary', 'Create');
      E.createBtn.type = 'submit';
      fActions.appendChild(E.createBtn);
      E.cancelNewBtn = btn(fActions, 'tm-btn', 'Cancel', 'Cancel new map', function () { toggleNewForm(false); }, false);
      form.appendChild(fActions);
      E.newErr = h('p', 'tm-err', '');
      E.newErr.setAttribute('aria-live', 'polite');
      form.appendChild(E.newErr);
      on(form, 'submit', function (ev) { ev.preventDefault(); doCreateMap(); });
      wrap.appendChild(form);

      // 2. Tools bar
      var tools = h('div', 'tm-tools');
      tools.setAttribute('role', 'toolbar');
      tools.setAttribute('aria-label', 'Tilemap tools');
      function addTool(key, text, label, fn, edits) {
        var b = btn(tools, 'tm-btn tm-sm', text, label, fn, edits);
        toolBtns[key] = b;
        return b;
      }
      function sep() { var s = h('span', 'tm-sep'); s.setAttribute('aria-hidden', 'true'); tools.appendChild(s); }
      for (var ti = 0; ti < TOOLS.length; ti++) {
        (function (t) {
          var b = addTool('tool-' + t[0], t[1], t[1] + ' (' + t[2] + ')', function () { setTool(t[0]); }, true);
          b.setAttribute('aria-pressed', 'false');
        })(TOOLS[ti]);
      }
      addTool('filled', 'Filled', 'Filled rectangle toggle', function () { filled = !filled; refreshButtons(); say('Filled rect ' + (filled ? 'on' : 'off')); }, false).setAttribute('aria-pressed', 'false');
      sep();
      addTool('fliph', 'Flip H', 'Flip horizontally (H)', function () { doImmediate(function (g) { return TM.flipH(g); }); }, true);
      addTool('flipv', 'Flip V', 'Flip vertically (V)', function () { doImmediate(function (g) { return TM.flipV(g); }); }, true);
      addTool('shl', '<', 'Shift left', function () { doImmediate(function (g) { return TM.shift(g, -1, 0); }); }, true);
      addTool('shr', '>', 'Shift right', function () { doImmediate(function (g) { return TM.shift(g, 1, 0); }); }, true);
      addTool('shu', '^', 'Shift up', function () { doImmediate(function (g) { return TM.shift(g, 0, -1); }); }, true);
      addTool('shd', 'v', 'Shift down', function () { doImmediate(function (g) { return TM.shift(g, 0, 1); }); }, true);
      sep();
      addTool('grid', 'Grid', 'Toggle tile grid (#)', function () { gridOn = !gridOn; refreshButtons(); schedule(); }, false).setAttribute('aria-pressed', 'true');
      addTool('guide', '160x144', 'Toggle 160x144 screen viewport guide', function () { guideOn = !guideOn; refreshButtons(); schedule(); }, false).setAttribute('aria-pressed', 'true');
      addTool('sprites', 'Sprites', 'Toggle live sprite tile rendering', function () { spritesOn = !spritesOn; if (spritesOn) refreshSprites(); refreshButtons(); schedule(); }, false).setAttribute('aria-pressed', 'true');
      sep();
      addTool('zout', '-', 'Zoom out', function () { zoomBy(-1); }, false);
      E.zoomText = h('span', 'tm-zoom', '4x');
      tools.appendChild(E.zoomText);
      addTool('zin', '+', 'Zoom in', function () { zoomBy(1); }, false);
      addTool('zfit', 'Fit', 'Fit map to view', function () { fitZoom(); refreshButtons(); schedule(); }, false);
      wrap.appendChild(tools);

      // 3. Stage & canvas
      var stage = h('div', 'tm-stage');
      var cv = h('canvas', 'tm-canvas');
      cv.tabIndex = 0;
      cv.setAttribute('role', 'application');
      cv.setAttribute('aria-roledescription', 'tilemap canvas');
      cv.setAttribute('aria-label', 'Tilemap canvas');
      stage.appendChild(cv);
      wrap.appendChild(stage);
      E.stage = stage;
      E.cv = cv;

      // 4. Legend palette + inline tile editor
      var legBox = h('div', 'tm-legend');
      var legHead = h('div', 'tm-leg-head');
      legHead.appendChild(h('span', 'tm-fl', 'Tiles'));
      E.addTileBtn = btn(legHead, 'tm-btn tm-sm', '+ Add Tile', 'Add a new tile to the legend', doAddTile, true);
      legBox.appendChild(legHead);
      E.chips = h('div', 'tm-chips');
      E.chips.setAttribute('role', 'toolbar');
      E.chips.setAttribute('aria-label', 'Tile legend');
      legBox.appendChild(E.chips);

      var ted = h('div', 'tm-tile-ed');
      E.tileGlyph = addField(ted, 'Glyph', h('input', 'tm-in-glyph'));
      E.tileGlyph.type = 'text'; E.tileGlyph.maxLength = 1; E.tileGlyph.setAttribute('aria-label', 'Tile glyph');
      E.tileCol = addField(ted, 'Color', h('select', 'tm-sel'));
      E.tileCol.setAttribute('aria-label', 'Tile color');
      E.tileSpr = addField(ted, 'Sprite', h('input', 'tm-in-num'));
      E.tileSpr.type = 'number'; E.tileSpr.value = '-1'; E.tileSpr.setAttribute('aria-label', 'Tile sprite id');
      E.tileLabel = addField(ted, 'Label', h('input', 'tm-in-lbl'));
      E.tileLabel.type = 'text'; E.tileLabel.setAttribute('aria-label', 'Tile label');
      E.applyTileBtn = btn(ted, 'tm-btn tm-sm', 'Apply tile', 'Apply tile legend edits', doApplyTileEdit, true);
      legBox.appendChild(ted);
      wrap.appendChild(legBox);

      // 5. Resize & status footer
      var foot = h('div', 'tm-foot');
      var rsz = h('div', 'tm-resize');
      E.wIn = addField(rsz, 'W', h('input', 'tm-in-num'));
      E.wIn.type = 'number'; E.wIn.setAttribute('aria-label', 'Map width');
      E.hIn = addField(rsz, 'H', h('input', 'tm-in-num'));
      E.hIn.type = 'number'; E.hIn.setAttribute('aria-label', 'Map height');
      E.tileIn = addField(rsz, 'Tile px', h('input', 'tm-in-num'));
      E.tileIn.type = 'number'; E.tileIn.setAttribute('aria-label', 'Tile pixel size');
      E.resizeBtn = btn(rsz, 'tm-btn tm-sm', 'Resize', 'Resize tilemap', doResize, true);
      foot.appendChild(rsz);
      E.status = h('p', 'tm-status', '');
      E.status.setAttribute('aria-live', 'polite');
      foot.appendChild(E.status);
      wrap.appendChild(foot);

      root.appendChild(wrap);
      wire();
    }

    function wire() {
      var cv = E.cv;
      on(cv, 'pointerdown', onPointerDown);
      on(cv, 'pointermove', onPointerMove);
      on(cv, 'pointerup', onPointerUp);
      on(cv, 'pointercancel', onPointerCancel);
      on(cv, 'pointerleave', function () { hover = null; hoverText = ''; refreshStatus(); schedule(); });
      on(cv, 'contextmenu', function (ev) { ev.preventDefault(); });
      on(cv, 'wheel', onWheel, { passive: false });
      on(E.wrap, 'keydown', onKey);
      if (win && win.ResizeObserver) {
        try {
          roObs = new win.ResizeObserver(function () { if (visible) { fitCanvas(); schedule(); } });
          roObs.observe(E.stage);
        } catch (e) { roObs = null; }
      }
      if (ext && typeof ext.on === 'function') {
        var u1 = ext.on('edit', onExternalEdit);
        var u2 = ext.on('buffer', onExternalBuffer);
        if (typeof u1 === 'function') extUnsubs.push(u1);
        if (typeof u2 === 'function') extUnsubs.push(u2);
      }
    }

    // ---- view fitting, zoom & pan ----------------------------------------------------------------------------
    function fitCanvas() {
      var cw = (E.stage && E.stage.clientWidth) || 400;
      var ch = (E.stage && E.stage.clientHeight) || 280;
      sw = Math.max(160, cw);
      sh = Math.max(140, ch);
      dpr = Math.min((win && win.devicePixelRatio) || 1, 2);
      E.cv.width = Math.max(1, Math.round(sw * dpr));
      E.cv.height = Math.max(1, Math.round(sh * dpr));
      E.cv.style.width = sw + 'px';
      E.cv.style.height = sh + 'px';
      clampView();
    }
    function fitZoom() {
      if (!grid) return;
      var z = Math.floor(Math.min((sw - 16) / (grid.w * 4), (sh - 16) / (grid.h * 4)));
      zoom = clamp(z, 1, 24);
      centre = true;
      clampView();
    }
    function clampView() {
      if (!grid) { ox = 0; oy = 0; return; }
      var cp = cellPx(), mw = grid.w * cp, mh = grid.h * cp;
      if (centre || mw <= sw) ox = Math.round((sw - mw) / 2);
      else ox = clamp(ox, -(mw - cp), sw - cp);
      if (centre || mh <= sh) oy = Math.round((sh - mh) / 2);
      else oy = clamp(oy, -(mh - cp), sh - cp);
      if (mw > sw || mh > sh) centre = false;
    }
    function zoomAt(nz, px, py) {
      nz = clamp(nz, 1, 24);
      if (nz === zoom) return;
      var oldCp = cellPx();
      var u = (px - ox) / oldCp, v = (py - oy) / oldCp;
      zoom = nz;
      var newCp = cellPx();
      centre = false;
      ox = px - u * newCp;
      oy = py - v * newCp;
      clampView();
      refreshButtons();
      schedule();
    }
    function zoomBy(d) {
      zoomAt(zoom + d, sw / 2, sh / 2);
    }

    // ---- rendering -------------------------------------------------------------------------------------------
    function schedule() {
      if (destroyed || !visible || raf) return;
      raf = win.requestAnimationFrame(function () { raf = 0; draw(); });
    }
    function drawSpriteTile(ctx, spr, x, y, size) {
      var pw = size / spr.w, ph = size / spr.h, sy, sx;
      for (sy = 0; sy < spr.h; sy++) {
        for (sx = 0; sx < spr.w; sx++) {
          var v = spr.px[sy * spr.w + sx];
          if (v === 255) continue;
          ctx.fillStyle = palCss[v] || DEF_PAL_CSS[v] || '#808080';
          ctx.fillRect(x + sx * pw, y + sy * ph, Math.ceil(pw), Math.ceil(ph));
        }
      }
    }
    function draw() {
      if (destroyed || !visible) return;
      var cv = E.cv, ctx = cv.getContext('2d');
      if (!ctx) return;
      ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
      ctx.fillStyle = '#121620';
      ctx.fillRect(0, 0, sw, sh);
      if (!grid) {
        ctx.fillStyle = '#9ba4b8';
        ctx.font = '12px monospace';
        ctx.fillText('No map is chosen.', 12, 24);
        return;
      }
      var cp = cellPx(), w = grid.w, h = grid.h, x, y;
      var x0 = Math.max(0, Math.floor(-ox / cp)), x1 = Math.min(w, Math.ceil((sw - ox) / cp));
      var y0 = Math.max(0, Math.floor(-oy / cp)), y1 = Math.min(h, Math.ceil((sh - oy) / cp));
      var showGlyph = cp >= 12;
      if (showGlyph) ctx.font = Math.max(9, Math.min(14, Math.floor(cp * 0.6))) + 'px monospace';

      for (y = y0; y < y1; y++) {
        for (x = x0; x < x1; x++) {
          var ch = grid.cells[y * w + x];
          var rx = ox + x * cp, ry = oy + y * cp;
          var ent = legendEntry(ch);
          ctx.fillStyle = legendColor(ch);
          ctx.fillRect(rx, ry, cp, cp);
          var drewSpr = false;
          if (spritesOn && ent && ent.spr >= 0 && spriteCache.has(ent.spr)) {
            drawSpriteTile(ctx, spriteCache.get(ent.spr), rx, ry, cp);
            drewSpr = true;
          }
          if (!drewSpr && showGlyph && ch !== ' ') {
            ctx.fillStyle = (ent && ent.col >= 12) ? '#0d0f18' : '#eef3fa';
            ctx.fillText(ch, rx + Math.floor(cp * 0.28), ry + Math.floor(cp * 0.76));
          }
        }
      }
      if (gridOn && cp >= 8 && ctx.beginPath) {
        ctx.strokeStyle = 'rgba(255,255,255,0.22)';
        ctx.lineWidth = 1;
        for (x = x0; x <= x1; x++) {
          var gx = ox + x * cp + 0.5;
          ctx.beginPath(); ctx.moveTo(gx, oy); ctx.lineTo(gx, oy + h * cp); ctx.stroke();
        }
        for (y = y0; y <= y1; y++) {
          var gy = oy + y * cp + 0.5;
          ctx.beginPath(); ctx.moveTo(ox, gy); ctx.lineTo(ox + w * cp, gy); ctx.stroke();
        }
      }
      // Map outer border
      ctx.strokeStyle = '#d4401c';
      ctx.lineWidth = 1;
      ctx.strokeRect(ox - 0.5, oy - 0.5, w * cp + 1, h * cp + 1);

      // 160x144 Ember Pocket screen viewport guide
      if (guideOn && tilePx > 0) {
        var vw = (160 / tilePx) * cp, vh = (144 / tilePx) * cp;
        ctx.strokeStyle = '#39b8c9';
        ctx.lineWidth = 2;
        if (ctx.setLineDash) ctx.setLineDash([5, 3]);
        ctx.strokeRect(ox + 1, oy + 1, vw, vh);
        if (ctx.setLineDash) ctx.setLineDash([]);
      }
      // Hover highlight
      if (hover && hover.x >= 0 && hover.y >= 0 && hover.x < w && hover.y < h) {
        ctx.strokeStyle = '#eef3fa';
        ctx.lineWidth = 1;
        ctx.strokeRect(ox + hover.x * cp + 0.5, oy + hover.y * cp + 0.5, cp - 1, cp - 1);
      }
      // Keyboard cursor
      if (cur.on && cur.x >= 0 && cur.y >= 0 && cur.x < w && cur.y < h) {
        ctx.strokeStyle = '#ffd766';
        ctx.lineWidth = 2;
        ctx.strokeRect(ox + cur.x * cp + 1, oy + cur.y * cp + 1, cp - 2, cp - 2);
      }
    }

    // ---- scanning, selection & UI refresh --------------------------------------------------------------------
    function rescan(preferName, preferPath) {
      var prevPath = preferPath || (activeIndex >= 0 && cartScan.all[activeIndex] ? cartScan.all[activeIndex].path : activePath());
      var prevName = preferName || (curBlock ? curBlock.name : '');
      cartScan = TM.scanCart(activePath(), ext.ta.value, otherFiles());
      seenVersion = ext.version;
      seenCart = host.cartId ? host.cartId() : '';
      rebuildMapSelect();

      var pick = -1, i;
      if (prevName) {
        for (i = 0; i < cartScan.all.length; i++) {
          if (cartScan.all[i].block.name === prevName && cartScan.all[i].path === prevPath) { pick = i; break; }
        }
        if (pick < 0) {
          for (i = 0; i < cartScan.all.length; i++) {
            if (cartScan.all[i].block.name === prevName) { pick = i; break; }
          }
        }
      }
      if (pick < 0 && cartScan.active.length) {
        pick = 0;
      } else if (pick < 0 && cartScan.all.length) {
        pick = 0;
      }
      if (pick >= 0) {
        var rec = cartScan.all[pick];
        activeIndex = pick;
        E.mapSel.value = String(pick);
        if (rec.active) {
          loadBlock(rec.block, false);
        } else {
          // Display preview from other file until edited or switched
          loadBlock(rec.block, true);
        }
      } else {
        activeIndex = -1;
        curBlock = null;
        grid = null;
        legend = [];
        undo.clear();
        refreshAll();
      }
    }
    function showEmpty() {
      var none = !cartScan.all.length;
      E.wrap.className = 'tm-wrap' + (none ? ' tm-none' : '');
      E.empty.hidden = !none || formOpen;
      E.firstBtn.hidden = isReadOnly();
    }
    function rebuildMapSelect() {
      showEmpty();
      clear(E.mapSel);
      if (!cartScan.all.length) {
        var o0 = h('option', '', 'No maps in game');
        o0.value = '-1';
        E.mapSel.appendChild(o0);
        return;
      }
      for (var i = 0; i < cartScan.all.length; i++) {
        var rec = cartScan.all[i], b = rec.block;
        var label = b.name + ' (' + b.grid.w + 'x' + b.grid.h + ')' + (rec.active ? '' : ' - ' + rec.path);
        var o = h('option', '', label);
        o.value = String(i);
        E.mapSel.appendChild(o);
      }
    }
    function loadBlock(b, isOtherFile) {
      var changed = !curBlock || curBlock.name !== b.name || curBlock.kind !== b.kind;
      curBlock = b;
      grid = TM.clone(b.grid);
      legend = TM.cloneLegend(b.legend);
      tilePx = b.tilePx || TM.DEFAULT_TILE_PX;
      if (changed) {
        undo.clear();
        cur = { on: false, x: 0, y: 0 };
        eraseCh = legend.length ? legend[0].ch : '.';
        selectedCh = legend.length > 1 ? legend[1].ch : eraseCh;
        fitZoom();
      } else if (!legendEntry(selectedCh) && legend.length) {
        selectedCh = legend[0].ch;
      }
      if (isOtherFile) say('Map is in ' + cartScan.all[activeIndex].path + '; select it to open that file.');
      refreshAll();
    }
    function onMapSelect() {
      var idx = Number(E.mapSel.value);
      if (!(idx >= 0 && idx < cartScan.all.length)) return;
      var rec = cartScan.all[idx];
      if (!rec.active && host.openFile) {
        var targetName = rec.block.name, targetPath = rec.path;
        host.openFile(targetPath, function () {
          rescan(targetName, targetPath);
          say('Opened ' + targetName + ' in ' + targetPath);
        });
        return;
      }
      activeIndex = idx;
      loadBlock(rec.block, false);
      say('Selected ' + rec.block.name);
    }
    function selectAtCaret() {
      if (!visible) return;
      rescan();
      var off = ext.ta.selectionStart || 0;
      var hit = TM.findAt(ext.ta.value, off);
      if (hit) {
        for (var i = 0; i < cartScan.all.length; i++) {
          if (cartScan.all[i].active && cartScan.all[i].block.range[0] === hit.range[0]) {
            activeIndex = i;
            E.mapSel.value = String(i);
            loadBlock(cartScan.all[i].block, false);
            toggleNewForm(false);
            say('Editing ' + hit.name + ' (line ' + hit.line + ')');
            return;
          }
        }
      }
    }

    function rebuildChips() {
      offAll(chipListeners);
      clear(E.chips);
      for (var i = 0; i < legend.length; i++) {
        (function (entry) {
          var b = h('button', 'tm-chip');
          b.type = 'button';
          b.setAttribute('aria-pressed', entry.ch === selectedCh ? 'true' : 'false');
          var swEl = h('span', 'tm-sw');
          swEl.className = 'tm-sw pal-' + clamp(entry.col | 0, 0, 15);
          swEl.textContent = entry.ch === ' ' ? 'SP' : entry.ch;
          b.appendChild(swEl);
          b.appendChild(h('span', 'tm-chip-lbl', entry.label || ('#' + entry.id)));
          b.setAttribute('aria-label', 'Tile ' + (entry.ch === ' ' ? 'space' : entry.ch) + (entry.label ? ' ' + entry.label : ''));
          onList(chipListeners, b, 'click', function () {
            selectedCh = entry.ch;
            syncTileEditor();
            refreshButtons();
            say('Tile ' + (entry.ch === ' ' ? 'SP' : entry.ch) + (entry.label ? ' (' + entry.label + ')' : ''));
          });
          E.chips.appendChild(b);
        })(legend[i]);
      }
    }
    function syncTileEditor() {
      var ent = legendEntry(selectedCh);
      if (!ent) {
        E.tileGlyph.value = '';
        E.tileCol.value = '0';
        E.tileSpr.value = '-1';
        E.tileLabel.value = '';
        return;
      }
      E.tileGlyph.value = ent.ch;
      E.tileCol.value = String(clamp(ent.col | 0, 0, 15));
      E.tileSpr.value = String(ent.spr >= 0 ? ent.spr : -1);
      E.tileLabel.value = ent.label || '';
    }
    function refreshButtons() {
      var ro = isReadOnly(), hasMap = !!curBlock && !!grid && activeIndex >= 0 && cartScan.all[activeIndex] && cartScan.all[activeIndex].active;
      var i;
      for (i = 0; i < TOOLS.length; i++) {
        toolBtns['tool-' + TOOLS[i][0]].setAttribute('aria-pressed', tool === TOOLS[i][0] ? 'true' : 'false');
      }
      toolBtns.filled.setAttribute('aria-pressed', filled ? 'true' : 'false');
      toolBtns.grid.setAttribute('aria-pressed', gridOn ? 'true' : 'false');
      toolBtns.guide.setAttribute('aria-pressed', guideOn ? 'true' : 'false');
      toolBtns.sprites.setAttribute('aria-pressed', spritesOn ? 'true' : 'false');
      E.zoomText.textContent = zoom + 'x';
      E.jumpBtn.disabled = !curBlock;
      E.undoBtn.disabled = ro || !hasMap || !undo.canUndo();
      E.redoBtn.disabled = ro || !hasMap || !undo.canRedo();
      for (i = 0; i < editBtns.length; i++) {
        if (editBtns[i] === E.newBtn || editBtns[i] === E.firstBtn) editBtns[i].disabled = ro;
        else editBtns[i].disabled = ro || !hasMap;
      }
      E.wIn.disabled = ro || !hasMap;
      E.hIn.disabled = ro || !hasMap;
      E.tileIn.disabled = ro || !hasMap;
      E.tileGlyph.disabled = ro || !hasMap;
      E.tileCol.disabled = ro || !hasMap;
      E.tileSpr.disabled = ro || !hasMap;
      E.tileLabel.disabled = ro || !hasMap;
      for (i = 0; i < E.chips.children.length; i++) {
        var ent = legend[i];
        if (ent) E.chips.children[i].setAttribute('aria-pressed', ent.ch === selectedCh ? 'true' : 'false');
      }
      if (grid && curBlock) {
        E.badge.textContent = grid.w + 'x' + grid.h + ' (' + tilePx + 'px)';
        E.wIn.value = String(grid.w);
        E.hIn.value = String(grid.h);
        E.tileIn.value = String(tilePx);
        E.cv.setAttribute('aria-label', 'Tilemap ' + curBlock.name + ', ' + grid.w + ' by ' + grid.h + ' tiles. Arrows move cursor, Space paints.');
      } else {
        E.badge.textContent = 'No map';
        E.wIn.value = '';
        E.hIn.value = '';
        E.tileIn.value = '';
      }
    }
    function refreshAll() {
      rebuildChips();
      syncTileEditor();
      refreshButtons();
      schedule();
    }

    // ---- editing, commit & undo/redo -------------------------------------------------------------------------
    function ensureActiveFileForEdit() {
      if (!curBlock || activeIndex < 0 || !cartScan.all[activeIndex]) return false;
      return !!cartScan.all[activeIndex].active;
    }
    function commitChange(nextGrid, nextLegend, nextTilePx, recordUndo, statusMsg) {
      if (isReadOnly() || !curBlock || !ensureActiveFileForEdit()) {
        if (isReadOnly()) say('This game cannot be changed here: save it as your own first.');
        return false;
      }
      var oldState = { grid: TM.clone(grid), legend: TM.cloneLegend(legend), tilePx: tilePx };
      var wb = TM.writeBack(ext.ta.value, curBlock, nextGrid, { legend: nextLegend, tilePx: nextTilePx });
      if (wb === null) {
        grid = nextGrid; legend = nextLegend; tilePx = nextTilePx;
        refreshAll();
        return false;
      }
      if (wb.error) {
        say(wb.error);
        return false;
      }
      if (recordUndo) undo.push(oldState);
      var targetName = curBlock.name;
      var before = ext.ta.value;
      writing = true;
      try {
        ext.apply(wb.start, wb.end, wb.text, wb.start, wb.start, 'tilemap');
      } finally {
        writing = false;
      }
      if (ext.ta.value === before) {
        say('The editor did not apply the change.');
        return false;
      }
      seenVersion = ext.version;
      // Re-scan active file to refresh curBlock offsets/ranges cleanly
      var updated = TM.scanAll(ext.ta.value);
      var found = null, i;
      for (i = 0; i < updated.length; i++) if (updated[i].name === targetName) { found = updated[i]; break; }
      if (found) {
        curBlock = found;
        grid = TM.clone(found.grid);
        legend = TM.cloneLegend(found.legend);
        tilePx = found.tilePx;
        if (cartScan.all[activeIndex] && cartScan.all[activeIndex].active) {
          cartScan.all[activeIndex].block = found;
        }
      } else {
        grid = TM.clone(nextGrid);
        legend = TM.cloneLegend(nextLegend);
        tilePx = nextTilePx;
      }
      refreshAll();
      say(statusMsg || 'written');
      return true;
    }

    function doUndoRedo(isRedo) {
      if (isReadOnly() || !curBlock || !grid) return;
      if (op) cancelOp();
      var curState = { grid: TM.clone(grid), legend: TM.cloneLegend(legend), tilePx: tilePx };
      var target = isRedo ? undo.redo(curState) : undo.undo(curState);
      if (!target) return;
      commitChange(target.grid, target.legend, target.tilePx, false, isRedo ? 'Redone' : 'Undone');
    }

    // ---- drawing operations ----------------------------------------------------------------------------------
    function inGrid(p) { return !!p && !!grid && p.x >= 0 && p.y >= 0 && p.x < grid.w && p.y < grid.h; }
    function setTool(t) {
      if (op) cancelOp();
      if (t !== 'pick') prevTool = t;
      tool = t;
      refreshButtons();
      say('Tool: ' + t);
    }
    function activeChFor(t) { return t === 'erase' ? eraseCh : selectedCh; }
    function pickAt(p) {
      var ch = TM.get(grid, p.x, p.y);
      if (!ch) return;
      selectedCh = ch;
      if (tool === 'pick') tool = prevTool || 'pen';
      syncTileEditor();
      refreshButtons();
      var ent = legendEntry(ch);
      say('Picked ' + (ch === ' ' ? 'SP' : ch) + (ent && ent.label ? ' (' + ent.label + ')' : ''));
    }
    function cancelOp() {
      if (snap) grid = snap;
      snap = null;
      op = null;
      schedule();
    }
    function previewShape(p) {
      var pts = op.tool === 'line'
        ? TM.line(op.start.x, op.start.y, p.x, p.y)
        : TM.rect(op.start.x, op.start.y, p.x, p.y, filled || op.shift);
      grid = TM.paint(snap, pts, selectedCh);
    }
    function beginOp(t, p, shift, kbd) {
      if (isReadOnly() || !grid || !ensureActiveFileForEdit()) return;
      snap = TM.clone(grid);
      op = { tool: t, start: p, last: p, shift: !!shift, kbd: !!kbd };
      if (t === 'pen' || t === 'erase') {
        grid = TM.paint(grid, [[p.x, p.y]], activeChFor(t));
      } else if (t === 'line' || t === 'rect') {
        previewShape(p);
      }
      schedule();
    }
    function moveOp(p) {
      if (!op) return;
      if (op.tool === 'pen' || op.tool === 'erase') {
        if (p.x === op.last.x && p.y === op.last.y) return;
        grid = TM.paint(grid, TM.line(op.last.x, op.last.y, p.x, p.y), activeChFor(op.tool));
      } else if (op.tool === 'line' || op.tool === 'rect') {
        previewShape(p);
      }
      op.last = p;
      schedule();
    }
    function endOp(p, shift) {
      if (!op) return;
      var t = op.tool;
      if (t === 'pen' || t === 'erase') {
        if (p) moveOp(p);
      } else if (t === 'line' || t === 'rect') {
        if (p) { op.last = p; if (shift) op.shift = true; previewShape(p); }
      } else if (t === 'fill') {
        if (inGrid(p)) {
          grid = TM.flood(snap, p.x, p.y, selectedCh, !!(shift || op.shift));
        } else {
          grid = snap;
        }
      } else if (t === 'pick') {
        grid = snap;
        if (inGrid(p)) pickAt(p);
        snap = null; op = null;
        schedule();
        return;
      }
      var resultGrid = grid;
      grid = snap; // restore pre-op grid so commitChange records oldState accurately
      snap = null; op = null;
      commitChange(resultGrid, legend, tilePx, true, 'written');
    }
    function doImmediate(fn) {
      if (isReadOnly() || !grid || !ensureActiveFileForEdit()) return;
      if (op) cancelOp();
      var next = fn(grid);
      if (next) commitChange(next, legend, tilePx, true, 'written');
    }

    // ---- legend & resize actions -----------------------------------------------------------------------------
    function doAddTile() {
      if (isReadOnly() || !grid) return;
      var ch = TM.nextFreeGlyph(legend);
      if (!ch) { say('No unused ASCII glyphs left.'); return; }
      var maxId = -1;
      for (var i = 0; i < legend.length; i++) if (legend[i].id > maxId) maxId = legend[i].id;
      var nextLeg = TM.cloneLegend(legend);
      var newId = clamp(maxId + 1, 0, 255);
      nextLeg.push({ ch: ch, id: newId, col: (newId % 14) + 2, spr: -1, label: 'tile_' + newId });
      selectedCh = ch;
      commitChange(grid, nextLeg, tilePx, true, 'Added tile ' + ch);
    }
    function doApplyTileEdit() {
      if (isReadOnly() || !grid) return;
      var ent = legendEntry(selectedCh);
      if (!ent) return;
      var rawG = E.tileGlyph.value;
      var newCh = rawG.length === 1 ? rawG : ent.ch;
      if (newCh.charCodeAt(0) < 32 || newCh.charCodeAt(0) > 126) { say('Glyph must be printable ASCII.'); return; }
      var newCol = clamp(Number(E.tileCol.value) | 0, 0, 15);
      var rawSpr = E.tileSpr.value.trim();
      var newSpr = rawSpr === '' || rawSpr === '-1' ? -1 : clamp(Number(rawSpr) | 0, -1, 63);
      var newLbl = E.tileLabel.value.trim().replace(/[^A-Za-z0-9_-]/g, '_').slice(0, 20);
      var nextLeg = TM.cloneLegend(legend);
      var nextGrid = grid;
      for (var i = 0; i < nextLeg.length; i++) {
        if (nextLeg[i].ch === ent.ch) {
          if (newCh !== ent.ch) {
            // Check no duplicate glyph
            for (var j = 0; j < nextLeg.length; j++) {
              if (j !== i && nextLeg[j].ch === newCh) { say('Glyph "' + newCh + '" is already in the legend.'); return; }
            }
            nextGrid = TM.replaceGlyph(grid, ent.ch, newCh);
            nextLeg[i].ch = newCh;
            selectedCh = newCh;
          }
          nextLeg[i].col = newCol;
          nextLeg[i].spr = newSpr;
          nextLeg[i].label = newLbl;
          break;
        }
      }
      if (newSpr >= 0) refreshSprites();
      commitChange(nextGrid, nextLeg, tilePx, true, 'Updated tile legend');
    }
    function doResize() {
      if (isReadOnly() || !grid) return;
      var w = Number(E.wIn.value), h = Number(E.hIn.value), tp = Number(E.tileIn.value);
      if (!isFinite(w) || !isFinite(h) || Math.floor(w) !== w || Math.floor(h) !== h || w < TM.MIN_DIM || w > TM.MAX_DIM || h < TM.MIN_DIM || h > TM.MAX_DIM || w * h > TM.MAX_CELLS) {
        say('W and H must be 2..64 with W * H <= 2048.');
        return;
      }
      if (!isFinite(tp) || Math.floor(tp) !== tp || tp < TM.MIN_TILE_PX || tp > TM.MAX_TILE_PX) {
        say('Tile px must be 4..32.');
        return;
      }
      var nextGrid = (w === grid.w && h === grid.h) ? grid : TM.resize(grid, w, h, eraseCh);
      commitChange(nextGrid, legend, tp, true, 'Resized to ' + w + 'x' + h + ' (' + tp + 'px)');
    }
    function doJump() {
      if (!curBlock) return;
      var rec = activeIndex >= 0 ? cartScan.all[activeIndex] : null;
      if (rec && !rec.active && host.openFile) {
        var line = curBlock.line;
        host.openFile(rec.path, function () { if (host.jumpTo) host.jumpTo(line); });
        return;
      }
      if (host.jumpTo) host.jumpTo(curBlock.line);
      else if (ext && ext.ta) {
        ext.ta.selectionStart = curBlock.range[0];
        ext.ta.selectionEnd = curBlock.range[0];
        if (ext.ta.focus) ext.ta.focus();
      }
    }

    // ---- + New Map form --------------------------------------------------------------------------------------
    function toggleNewForm(on) {
      formOpen = !!on;
      E.newForm.hidden = !formOpen;
      showEmpty();
      E.newErr.textContent = '';
      if (formOpen) {
        var base = 'level', n = 1;
        var taken = Object.create(null);
        for (var i = 0; i < cartScan.all.length; i++) taken[cartScan.all[i].block.name] = true;
        while (taken[base + n]) n++;
        E.newName.value = base + n;
        try { E.newName.focus(); } catch (e) { /* ignore */ }
      }
    }
    function doCreateMap() {
      if (isReadOnly()) { E.newErr.textContent = 'The editor is read-only.'; return; }
      var name = E.newName.value.trim();
      var w = Number(E.newW.value), h = Number(E.newH.value), tp = Number(E.newTile.value);
      if (!TM.NAME_RE.test(name)) { E.newErr.textContent = 'Name must be lowercase letters, digits or _ (starting with a letter).'; return; }
      if (!isFinite(w) || !isFinite(h) || Math.floor(w) !== w || Math.floor(h) !== h || w < TM.MIN_DIM || w > TM.MAX_DIM || h < TM.MIN_DIM || h > TM.MAX_DIM || w * h > TM.MAX_CELLS) {
        E.newErr.textContent = 'W and H must be 2..64 with W * H <= 2048.';
        return;
      }
      if (!isFinite(tp) || Math.floor(tp) !== tp || tp < TM.MIN_TILE_PX || tp > TM.MAX_TILE_PX) {
        E.newErr.textContent = 'Tile px must be 4..32.';
        return;
      }
      var g = TM.paint(TM.make(w, h, '.'), TM.rect(0, 0, w - 1, h - 1, false), '#');
      var plan = TM.planInsert(ext.ta.value, ext.ta.selectionStart || 0, {
        name: name, grid: g, tilePx: tp, legend: TM.defaultLegend()
      });
      if (!plan.ok) { E.newErr.textContent = plan.msg; return; }
      writing = true;
      try {
        ext.apply(plan.at, plan.at, plan.ins, plan.caret, plan.caret, 'tilemap-new');
      } finally {
        writing = false;
      }
      toggleNewForm(false);
      rescan(name, activePath());
      say(plan.msg);
    }

    // ---- pointer & wheel input -------------------------------------------------------------------------------
    function cellOf(ev) {
      var r = E.cv.getBoundingClientRect ? E.cv.getBoundingClientRect() : { left: 0, top: 0 };
      var cp = cellPx();
      return {
        x: Math.floor((ev.clientX - r.left - ox) / cp),
        y: Math.floor((ev.clientY - r.top - oy) / cp),
        px: ev.clientX - r.left,
        py: ev.clientY - r.top
      };
    }
    function updateHover(p) {
      if (inGrid(p)) {
        hover = { x: p.x, y: p.y };
        var ch = TM.get(grid, p.x, p.y);
        var ent = legendEntry(ch);
        hoverText = '(' + p.x + ', ' + p.y + ') ' + (ch === ' ' ? 'SP' : ch) + (ent && ent.label ? ' ' + ent.label : '');
      } else {
        hover = null;
        hoverText = '';
      }
      refreshStatus();
    }
    function gestureState() {
      var a = [], it = pointers.values(), n = it.next();
      while (!n.done && a.length < 2) { a.push(n.value); n = it.next(); }
      var mx = (a[0].x + (a[1] ? a[1].x : a[0].x)) / 2;
      var my = (a[0].y + (a[1] ? a[1].y : a[0].y)) / 2;
      var d = a[1] ? Math.hypot(a[1].x - a[0].x, a[1].y - a[0].y) : 0;
      return { n: pointers.size, mx: mx, my: my, dist: d, z: zoom };
    }
    function onPointerDown(ev) {
      if (!grid) return;
      try { E.cv.focus({ preventScroll: true }); } catch (e) { if (E.cv.focus) E.cv.focus(); }
      var pid = ev.pointerId !== undefined ? ev.pointerId : 1;
      try { if (E.cv.setPointerCapture) E.cv.setPointerCapture(pid); } catch (e2) { /* synthetic */ }
      pointers.set(pid, { x: ev.clientX || 0, y: ev.clientY || 0 });
      if (pointers.size >= 2) {
        cancelOp();
        gest = gestureState();
        ev.preventDefault();
        return;
      }
      if (gest) return;
      ev.preventDefault();
      var p = cellOf(ev);
      if (ev.button === 1) {
        pan = { id: pid, x: ev.clientX || 0, y: ev.clientY || 0, ox: ox, oy: oy };
        return;
      }
      if (ev.button === 2 || ev.altKey) {
        if (inGrid(p)) pickAt(p);
        return;
      }
      if (ev.button > 2) return;
      cur.on = false;
      updateHover(p);
      if (op && op.kbd) cancelOp();
      beginOp(tool, p, ev.shiftKey, false);
    }
    function onPointerMove(ev) {
      if (!grid) return;
      var pid = ev.pointerId !== undefined ? ev.pointerId : 1;
      var ptr = pointers.get(pid);
      if (ptr) { ptr.x = ev.clientX || 0; ptr.y = ev.clientY || 0; }
      if (gest && pointers.size >= 1) {
        var g = gestureState();
        if (g.n !== gest.n) { gest = g; return; }
        if (g.n >= 2 && gest.dist > 0) {
          var r = E.cv.getBoundingClientRect ? E.cv.getBoundingClientRect() : { left: 0, top: 0 };
          var nz = clamp(Math.round(gest.z * g.dist / gest.dist), 1, 24);
          zoomAt(nz, g.mx - r.left, g.my - r.top);
        }
        ox += g.mx - gest.mx; oy += g.my - gest.my;
        centre = false; clampView();
        gest.mx = g.mx; gest.my = g.my;
        schedule();
        return;
      }
      if (pan && pan.id === pid) {
        ox = pan.ox + ((ev.clientX || 0) - pan.x);
        oy = pan.oy + ((ev.clientY || 0) - pan.y);
        centre = false; clampView(); schedule();
        return;
      }
      var p = cellOf(ev);
      var h0 = hover ? hover.x + ',' + hover.y : '';
      updateHover(p);
      if (op && ptr) moveOp(p);
      var h1 = hover ? hover.x + ',' + hover.y : '';
      if (h0 !== h1) schedule();
    }
    function onPointerUp(ev) {
      var pid = ev.pointerId !== undefined ? ev.pointerId : 1;
      if (!pointers.delete(pid)) return;
      if (pan && pan.id === pid) { pan = null; return; }
      if (gest) { gest = pointers.size === 0 ? null : gestureState(); return; }
      try { if (E.cv.releasePointerCapture) E.cv.releasePointerCapture(pid); } catch (e) { /* ignore */ }
      if (op && !op.kbd) endOp(cellOf(ev), ev.shiftKey);
    }
    function onPointerCancel(ev) {
      var pid = ev.pointerId !== undefined ? ev.pointerId : 1;
      if (!pointers.delete(pid)) return;
      if (pan && pan.id === pid) pan = null;
      if (gest) { if (pointers.size === 0) gest = null; return; }
      if (op && !op.kbd) cancelOp();
    }
    function onWheel(ev) {
      if (!grid) return;
      ev.preventDefault();
      var r = E.cv.getBoundingClientRect ? E.cv.getBoundingClientRect() : { left: 0, top: 0 };
      if (ev.ctrlKey) {
        zoomAt(zoom + (ev.deltaY < 0 ? 1 : -1), (ev.clientX || 0) - r.left, (ev.clientY || 0) - r.top);
        return;
      }
      ox -= ev.deltaX || 0;
      oy -= ev.deltaY || 0;
      centre = false;
      clampView();
      schedule();
    }

    // ---- keyboard controls -----------------------------------------------------------------------------------
    function onKey(ev) {
      var k = ev.key, t = ev.target;
      if (k === 'Escape') {
        if (op) { ev.preventDefault(); ev.stopPropagation(); cancelOp(); say('Cancelled'); return; }
        if (formOpen) { ev.preventDefault(); ev.stopPropagation(); toggleNewForm(false); return; }
        return;
      }
      if (isInputEl(t)) return;
      var mod = ev.ctrlKey || ev.metaKey;
      if (mod && !ev.altKey) {
        var lk = String(k).toLowerCase();
        if (lk === 'z') { ev.preventDefault(); ev.stopPropagation(); doUndoRedo(!!ev.shiftKey); return; }
        if (lk === 'y' && ev.ctrlKey) { ev.preventDefault(); ev.stopPropagation(); doUndoRedo(true); return; }
        if (lk === 's') { ev.preventDefault(); ev.stopPropagation(); if (host.compileNow) host.compileNow(); return; }
        return;
      }
      if (ev.altKey || mod || t !== E.cv || !grid) return;
      cur.on = true;
      var lower = String(k).toLowerCase(), used = true;
      if (lower === 'p') setTool('pen');
      else if (lower === 'x') setTool('erase');
      else if (lower === 'l') setTool('line');
      else if (lower === 'r') setTool('rect');
      else if (lower === 'g') setTool('fill');
      else if (lower === 'i') setTool('pick');
      else if (lower === 'h') doImmediate(function (g) { return TM.flipH(g); });
      else if (lower === 'v') doImmediate(function (g) { return TM.flipV(g); });
      else if (k === '#') { gridOn = !gridOn; refreshButtons(); schedule(); }
      else if (k === '+' || k === '=') zoomBy(1);
      else if (k === '-') zoomBy(-1);
      else if ((k === '[' || k === ']') && legend.length) {
        var idx = 0;
        for (var i = 0; i < legend.length; i++) if (legend[i].ch === selectedCh) { idx = i; break; }
        idx = (idx + (k === ']' ? 1 : legend.length - 1)) % legend.length;
        selectedCh = legend[idx].ch;
        syncTileEditor();
        refreshButtons();
      } else if (k.indexOf('Arrow') === 0) {
        var dx = k === 'ArrowLeft' ? -1 : k === 'ArrowRight' ? 1 : 0;
        var dy = k === 'ArrowUp' ? -1 : k === 'ArrowDown' ? 1 : 0;
        if (ev.shiftKey) {
          doImmediate(function (g) { return TM.shift(g, dx, dy); });
        } else {
          cur.x = clamp(cur.x + dx, 0, grid.w - 1);
          cur.y = clamp(cur.y + dy, 0, grid.h - 1);
          if (op && op.kbd) moveOp({ x: cur.x, y: cur.y });
          updateHover({ x: cur.x, y: cur.y });
          schedule();
        }
      } else if (k === ' ' || k === 'Enter') {
        var pt = { x: cur.x, y: cur.y };
        if (op && op.kbd) {
          endOp(pt, ev.shiftKey);
        } else if (tool === 'line' || tool === 'rect') {
          beginOp(tool, pt, ev.shiftKey, true);
        } else if (tool === 'fill') {
          beginOp('fill', pt, ev.shiftKey, true);
          endOp(pt, ev.shiftKey);
        } else if (tool === 'pick') {
          pickAt(pt);
        } else {
          beginOp(tool, pt, ev.shiftKey, true);
          endOp(pt, ev.shiftKey);
        }
      } else {
        used = false;
      }
      if (used) { ev.preventDefault(); ev.stopPropagation(); }
    }

    // ---- external sync hooks ---------------------------------------------------------------------------------
    function onExternalEdit() {
      if (writing || !visible || destroyed) return;
      if (ext.version !== seenVersion) {
        rescan();
        if (spritesOn) { refreshSprites(); schedule(); }
      }
    }
    function onExternalBuffer() {
      if (!visible || destroyed) return;
      spriteCacheKey = '';
      rescan();
      if (spritesOn) { refreshSprites(); schedule(); }
    }

    // ---- lifecycle API ---------------------------------------------------------------------------------------
    build();
    loadPalette();

    function show() {
      if (destroyed) return;
      if (!visible) {
        visible = true;
        onWin('resize', function () { if (visible) { fitCanvas(); schedule(); } });
        onDoc('visibilitychange', function () { if (visible && !doc.hidden) schedule(); });
      }
      loadPalette();
      fitCanvas();
      var cartNow = host.cartId ? host.cartId() : '';
      if (cartNow !== seenCart || ext.version !== seenVersion || !cartScan.all.length) {
        spriteCacheKey = '';
        rescan();
      }
      if (spritesOn) refreshSprites();
      fitZoom();
      refreshAll();
    }
    function hide() {
      if (!visible) return;
      visible = false;
      if (op) cancelOp();
      if (raf) { win.cancelAnimationFrame(raf); raf = 0; }
      offAll(docListeners);
      offAll(winListeners);
    }
    function onCartSwitch() {
      if (destroyed) return;
      undo.clear();
      curBlock = null;
      grid = null;
      legend = [];
      activeIndex = -1;
      spriteCacheKey = '';
      spriteCache.clear();
      toggleNewForm(false);
      if (visible) {
        rescan();
        if (spritesOn) refreshSprites();
        fitZoom();
        refreshAll();
      }
    }
    function destroy() {
      if (destroyed) return;
      hide();
      destroyed = true;
      offAll(chipListeners);
      offAll(listeners);
      offAll(docListeners);
      offAll(winListeners);
      while (extUnsubs.length) {
        var u = extUnsubs.pop();
        try { u(); } catch (e) { /* ignore */ }
      }
      if (roObs) { try { roObs.disconnect(); } catch (e2) { /* ignore */ } roObs = null; }
      clear(root);
    }

    return {
      show: show,
      hide: hide,
      selectAtCaret: selectAtCaret,
      refreshPalette: function () { if (visible && !destroyed) { loadPalette(); schedule(); } },   // the game set other colours: show them
      onCartSwitch: onCartSwitch,
      destroy: destroy
    };
  }

  EP.TilemapUI = { mount: mount };
})();
