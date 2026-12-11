/* EP.Md (lazy, pure parser plus a DOM renderer and viewer that only use the document they are handed): a small markdown
 * subset and a multi-page doc viewer for the Docs panel (spec 2.13.2, 4.E.10, 4.E.11).
 * Blocks: h1-h4, paragraphs, ul/ol, fenced code, pipe tables, blockquotes (which hold blocks), hr. Inline: `code`,
 * **bold**, *italic*, links. A link is a same-page anchor button, a page-link button (resolve()) or inert text.
 * Document text only ever reaches the DOM through createTextNode and textContent; the one exception is a fenced
 * ember code block, whose lexer output (every character escaped by EP.Lex.esc) is set on a `code` element on the
 * single marked line below. Raw HTML renders as text; images are never rendered; no element gets an href. */
(function () {
  'use strict';
  var EP = (window.EP = window.EP || {});

  // ---- inline ---------------------------------------------------------------------------------------------
  var ESCAPABLE = '\\`*_[]()#|<>!{}-+.';
  function matchBracket(t, i) {            // index of the ']' matching the '[' at i (code spans skipped), or -1
    var d = 0;
    for (var k = i; k < t.length; k++) {
      var c = t.charAt(k);
      if (c === '`') { var e = t.indexOf('`', k + 1); if (e > k) { k = e; continue; } }
      else if (c === '\\') k++;
      else if (c === '[') d++;
      else if (c === ']') { d--; if (d === 0) return k; }
    }
    return -1;
  }
  function inline(t) {
    var out = [], plain = '', i = 0, n = t.length;
    function flush() { if (plain) { out.push({ s: 'p', t: plain }); plain = ''; } }
    while (i < n) {
      var c = t.charAt(i);
      if (c === '\\' && i + 1 < n && ESCAPABLE.indexOf(t.charAt(i + 1)) >= 0) { plain += t.charAt(i + 1); i += 2; continue; }
      if (c === '`') {
        var k = t.indexOf('`', i + 1);
        if (k > i) { flush(); out.push({ s: 'code', t: t.slice(i + 1, k) }); i = k + 1; continue; }
      } else if (c === '*' && t.charAt(i + 1) === '*') {
        var kb = t.indexOf('**', i + 2);
        if (kb > i + 2) { flush(); out.push({ s: 'b', kids: inline(t.slice(i + 2, kb)) }); i = kb + 2; continue; }
      } else if (c === '*' && t.charAt(i + 1) !== ' ' && t.charAt(i + 1) !== '*') {
        var ki = t.indexOf('*', i + 1);
        if (ki > i + 1 && t.charAt(ki - 1) !== ' ') { flush(); out.push({ s: 'i', kids: inline(t.slice(i + 1, ki)) }); i = ki + 1; continue; }
      } else if (c === '[' || (c === '!' && t.charAt(i + 1) === '[')) {
        var img = c === '!', o = img ? i + 1 : i, cb = matchBracket(t, o);
        if (cb > 0 && t.charAt(cb + 1) === '(') {
          var cp = -1, pd = 1;
          for (var q = cb + 2; q < n; q++) {                       // the target may hold balanced parentheses
            var qc = t.charAt(q);
            if (qc === '(') pd++; else if (qc === ')') { pd--; if (pd === 0) { cp = q; break; } }
          }
          if (cp > 0) {
            if (img) { plain += t.slice(i, cp + 1); i = cp + 1; continue; }          // images are shown as source text
            flush();
            out.push({ s: 'a', kids: inline(t.slice(o + 1, cb)), href: t.slice(cb + 2, cp).trim() });
            i = cp + 1; continue;
          }
        }
      }
      plain += c; i++;
    }
    flush();
    return out;
  }

  function plainText(spans) {
    var s = '';
    for (var i = 0; i < spans.length; i++) {
      var x = spans[i];
      s += x.s === 'p' || x.s === 'code' ? x.t : plainText(x.kids || []);
    }
    return s;
  }

  // GitHub-like heading slug restricted to [a-z0-9-]: lower-case, punctuation and '_' dropped, spaces -> '-'
  function slug(s) {
    var r = String(s).toLowerCase().replace(/[^a-z0-9 _-]/g, '').replace(/ /g, '-').replace(/_/g, '');
    return r || 'section';
  }
  // the only href the renderer accepts: an in-page anchor of safe characters
  function safeHref(h) { return /^#[A-Za-z0-9_-]{1,64}$/.test(String(h)) ? String(h) : null; }

  // page links (4.E.11): a relative .md path, optionally with a #fragment, joined to the folder of fromPath and
  // accepted only when it equals one of paths exactly. Returns {path, id} or null. Nothing here builds a URL.
  function resolve(href, fromPath, paths) {
    var h = String(href), k = h.indexOf('#'), p = k < 0 ? h : h.slice(0, k), frag = k < 0 ? null : h.slice(k + 1);
    if (frag !== null && !/^[A-Za-z0-9_-]{1,64}$/.test(frag)) return null;
    if (!/^[A-Za-z0-9_.\/-]+\.md$/.test(p) || p.charAt(0) === '/') return null;
    var parts = String(fromPath).split('/'), segs = p.split('/'), i;
    parts.pop();
    for (i = 0; i < segs.length; i++) {
      var sg = segs[i];
      if (sg === '' || sg === '.') continue;
      if (sg === '..') { if (!parts.length) return null; parts.pop(); } else parts.push(sg);
    }
    var joined = parts.join('/');
    if (!paths || paths.indexOf(joined) < 0) return null;
    return { path: joined, id: frag === null ? null : 'doc-' + slug(frag) };
  }

  // FNV-1a 32 over UTF-16 code units, each fed as its low byte then its high byte (2.13.7)
  function fnv32(s) {
    var h = 0x811c9dc5;
    for (var i = 0; i < s.length; i++) {
      var c = s.charCodeAt(i);
      h ^= c & 0xff; h = Math.imul(h, 0x01000193) >>> 0;
      h ^= c >>> 8; h = Math.imul(h, 0x01000193) >>> 0;
    }
    return (h >>> 0).toString(16).padStart(8, '0');
  }
  function stamp(pages) {
    var s = '';
    for (var i = 0; i < pages.length; i++) s += pages[i].path + '\u0000' + pages[i].text + '\u0000';
    return fnv32(s);
  }

  // ---- blocks ---------------------------------------------------------------------------------------------
  function cells(line) {
    var t = line.trim();
    if (t.charAt(0) === '|') t = t.slice(1);
    if (t.charAt(t.length - 1) === '|' && t.charAt(t.length - 2) !== '\\') t = t.slice(0, -1);
    var out = [], cur = '', code = false;
    for (var i = 0; i < t.length; i++) {
      var ch = t.charAt(i);
      if (ch === '\\' && t.charAt(i + 1) === '|') { cur += '|'; i++; continue; }
      if (ch === '`') code = !code;
      if (ch === '|' && !code) { out.push(cur.trim()); cur = ''; } else cur += ch;
    }
    out.push(cur.trim());
    return out.map(inline);
  }
  var RE_FENCE = /^(\s*)```\s*([A-Za-z0-9_+-]*)\s*$/, RE_FENCE_ANY = /^\s*```/;
  var RE_H = /^(#{1,4}) +(.*?)(?: +#+)?\s*$/, RE_UL = /^(\s*)[-*+] +/, RE_OL = /^(\s*)(\d+)[.)] +/, RE_SEP = /^\s*\|?[\s|:-]*-[\s|:-]*\|?\s*$/;
  var RE_HR = /^\s*(?:---+|\*\*\*+|___+)\s*$/;

  var MAX_QUOTE = 3;                       // quotes nest at most 3 deep; a deeper '>' stays text (4.E.10)
  function startsBlock(L, i, qd) {
    var l = L[i];
    return RE_FENCE_ANY.test(l) || RE_H.test(l) || (qd < MAX_QUOTE && /^\s*>/.test(l)) || RE_UL.test(l) || RE_OL.test(l) || RE_HR.test(l) ||
      (l.trim().charAt(0) === '|' && i + 1 < L.length && RE_SEP.test(L[i + 1]) && L[i + 1].indexOf('-') >= 0);
  }

  // parse(src) -> blocks.  A `quote` block holds `blocks` (its lines, with '>' and one optional space removed, parsed
  // as blocks); heading ids are de-duplicated across the whole page, quotes included.
  function parse(src) {
    var used = Object.create(null);
    function uniqueId(base) {
      var id = 'doc-' + base, n = 2;
      while (used[id]) id = 'doc-' + base + '-' + (n++);
      used[id] = true;
      return id;
    }
    return parseBlocks(String(src).replace(/\r/g, '').split('\n'), 0, uniqueId);
  }
  function parseBlocks(L, qd, uniqueId) {
    var blocks = [], i = 0;
    while (i < L.length) {
      var l = L[i];
      if (!l.trim()) { i++; continue; }
      var m = RE_FENCE.exec(l);
      if (!m && RE_FENCE_ANY.test(l)) m = /^(\s*)```\s*(\S*)/.exec(l);
      if (m) {
        var ind = m[1].length, body = [];
        i++;
        while (i < L.length && !RE_FENCE_ANY.test(L[i])) {
          var bl = L[i++], strip = 0;
          while (strip < ind && bl.charAt(strip) === ' ') strip++;
          body.push(bl.slice(strip));
        }
        i++;
        blocks.push({ k: 'code', lang: m[2] || '', text: body.join('\n') });
        continue;
      }
      var h = RE_H.exec(l);
      if (h) {
        var spans = inline(h[2]);
        blocks.push({ k: 'h', level: h[1].length, spans: spans, text: plainText(spans), id: uniqueId(slug(plainText(spans))) });
        i++; continue;
      }
      if (RE_HR.test(l)) { blocks.push({ k: 'hr' }); i++; continue; }
      if (qd < MAX_QUOTE && /^\s*>/.test(l)) {
        var inner = [];
        while (i < L.length && /^\s*>/.test(L[i])) inner.push(L[i++].replace(/^\s*> ?/, ''));
        blocks.push({ k: 'quote', blocks: parseBlocks(inner, qd + 1, uniqueId) });
        continue;
      }
      var isUl = RE_UL.test(l), isOl = RE_OL.test(l);
      if (isUl || isOl) {
        var re = isOl ? RE_OL : RE_UL, items = [], start = 1;
        if (isOl) start = Number(RE_OL.exec(l)[2]);
        var baseInd = (re.exec(l)[1] || '').length;
        while (i < L.length && re.test(L[i]) && !RE_HR.test(L[i])) {
          var mm = re.exec(L[i]), txt = L[i].slice(mm[0].length), lvl = Math.min(3, Math.floor(Math.max(0, mm[1].length - baseInd) / 2));
          i++;
          while (i < L.length && L[i].trim() && /^\s{2,}\S/.test(L[i]) && !RE_UL.test(L[i]) && !RE_OL.test(L[i]) && !RE_FENCE_ANY.test(L[i])) txt += ' ' + L[i++].trim();
          items.push({ spans: inline(txt), lvl: lvl });
        }
        blocks.push({ k: isOl ? 'ol' : 'ul', items: items, start: start });
        continue;
      }
      if (l.trim().charAt(0) === '|' && i + 1 < L.length && RE_SEP.test(L[i + 1]) && L[i + 1].indexOf('-') >= 0) {
        var head = cells(l), rows = [];
        i += 2;
        while (i < L.length && L[i].trim().charAt(0) === '|') rows.push(cells(L[i++]));
        blocks.push({ k: 'table', head: head, rows: rows });
        continue;
      }
      var p = [l.trim()];
      i++;
      while (i < L.length && L[i].trim() && !startsBlock(L, i, qd)) p.push(L[i++].trim());
      blocks.push({ k: 'p', spans: inline(p.join(' ')) });
    }
    return blocks;
  }

  // ---- DOM ------------------------------------------------------------------------------------------------
  function defaultCopy(doc, text, codeEl) {
    var win = doc.defaultView, nav = win && win.navigator;
    function selectAll() {
      try {
        var sel = win.getSelection(), r = doc.createRange();
        r.selectNodeContents(codeEl); sel.removeAllRanges(); sel.addRange(r);
      } catch (e) { /* nothing to select */ }
    }
    if (nav && nav.clipboard && nav.clipboard.writeText) {
      try { nav.clipboard.writeText(text).catch(selectAll); return; } catch (e) { /* fall through */ }
    }
    selectAll();
  }

  var CALL_LABEL = { WARNING: 'Warning', TIP: 'Tip', NOTE: 'Note', STALENESS: 'Out of date', CORRECTED: 'Corrected' };
  var LEAD = { none: 'Not in carts:', some: 'In a cart:', swap: 'In a cart:', stale: 'Out of date:' };
  var RE_SCHEME = /^[A-Za-z][A-Za-z0-9+.-]*:/;

  // render(ast, doc, highlight, opts) -> DocumentFragment.  highlight(codeText) -> escaped lexer html (EP.Lex.lexBlock)
  // opts: { baseLevel: 3 (an md h1 becomes an h3), toc: true, scrollTo(id), copy(text, codeEl), lang: ['', 'ember'],
  //         page, paths, openPage(path, id)  (page links; without all three every non-anchor link is inert),
  //         applies: {notes: [{s, note}], sections: [{id, s, note}]} | null,
  //         inlineCode(el, text)  (fills a `code` element; default textContent), callouts: true (a quote led by NOTE, WARNING, TIP,
  //         STALENESS or CORRECTED becomes a labelled callout), codeActions(box, {text, lang, code, inCart})  (after each code block;
  //         inCart is false inside a page or section that is not for carts) }
  function render(ast, doc, highlight, opts) {
    opts = opts || {};
    var base = opts.baseLevel || 3, frag = doc.createDocumentFragment();
    var langs = opts.lang || ['', 'ember'];
    var pageLinks = !!(opts.page && opts.paths && opts.openPage);
    var applies = opts.applies || null, secNotes = Object.create(null);
    if (applies && applies.sections) applies.sections.forEach(function (r) { (secNotes[r.id] = secNotes[r.id] || []).push(r); });
    function scrollTo(id) {
      if (opts.scrollTo) { opts.scrollTo(id); return; }
      var t = doc.getElementById(id);
      if (t) { if (t.scrollIntoView) t.scrollIntoView({ block: 'start' }); if (t.focus) t.focus(); }
    }
    function note(row) {                    // p.doc-applies: a bold lead from the status, then the text; all through textContent
      var p = doc.createElement('p'), lead = doc.createElement('strong');
      p.className = 'doc-applies doc-applies-' + (LEAD[row.s] ? row.s : 'some'); p.setAttribute('role', 'note');
      lead.textContent = LEAD[row.s] || LEAD.some;
      p.appendChild(lead); p.appendChild(doc.createTextNode(' ' + row.note));
      return p;
    }
    function inl(parent, spans, inA) {      // inA: inside a link; an inner link renders as its plain text (no button inside a button)
      for (var i = 0; i < spans.length; i++) {
        var x = spans[i], el;
        if (x.s === 'p') parent.appendChild(doc.createTextNode(x.t));
        else if (x.s === 'code') {
          el = doc.createElement('code');
          if (opts.inlineCode) opts.inlineCode(el, x.t); else el.textContent = x.t;
          parent.appendChild(el);
        }
        else if (x.s === 'b') { el = doc.createElement('strong'); inl(el, x.kids, inA); parent.appendChild(el); }
        else if (x.s === 'i') { el = doc.createElement('em'); inl(el, x.kids, inA); parent.appendChild(el); }
        else if (x.s === 'a' && inA) inl(parent, x.kids, true);
        else if (x.s === 'a') {
          var href = safeHref(x.href), res = !href && pageLinks ? resolve(x.href, opts.page, opts.paths) : null;
          if (href) {
            el = doc.createElement('button'); el.type = 'button'; el.className = 'doc-link';
            inl(el, x.kids, true);
            (function (id) { el.addEventListener('click', function () { scrollTo(id); }); })('doc-' + slug(href.slice(1)));
            parent.appendChild(el);
          } else if (res) {
            el = doc.createElement('button'); el.type = 'button'; el.className = 'doc-link';
            inl(el, x.kids, true);
            (function (r) { el.addEventListener('click', function () { opts.openPage(r.path, r.id); }); })(res);
            parent.appendChild(el);
          } else {                          // inert: the text, then a dim suffix; the raw target goes in the title
            el = doc.createElement('span'); el.className = 'doc-link-off';
            inl(el, x.kids, true);
            el.title = x.href;
            parent.appendChild(el);
            var sfx = doc.createElement('span'); sfx.className = 'doc-link-sfx';
            sfx.textContent = RE_SCHEME.test(x.href) || x.href.slice(0, 2) === '//' ? ' (external)' : ' (not in the guide)';
            parent.appendChild(sfx);
          }
        }
      }
    }
    function heading(b) {
      var el = doc.createElement('h' + Math.min(6, b.level + base - 1));
      el.id = b.id; el.setAttribute('tabindex', '-1');
      inl(el, b.spans);
      return el;
    }
    if (opts.toc !== false) {
      var tocItems = ast.filter(function (b) { return b.k === 'h' && (b.level === 2 || b.level === 3); });
      if (tocItems.length) {
        var nav = doc.createElement('nav'); nav.className = 'doc-toc'; nav.setAttribute('aria-label', 'Guide contents');
        var ul = doc.createElement('ul');
        tocItems.forEach(function (b) {
          var li = doc.createElement('li'), bt = doc.createElement('button');
          li.className = 'doc-toc-' + b.level;
          bt.type = 'button'; bt.textContent = b.text;
          bt.addEventListener('click', function () { scrollTo(b.id); });
          li.appendChild(bt); ul.appendChild(li);
        });
        nav.appendChild(ul); frag.appendChild(nav);
      }
    }
    var codeN = 0, pageInCart = !(applies && applies.notes && applies.notes.some(function (r) { return r.s === 'none' || r.s === 'swap'; }));
    var blockedLevel = 0;                    // the level of the heading whose section note says it is not for carts; 0 = none
    function callout(b, parent) {
      var f = b.blocks[0], lead = f && f.k === 'p' && f.spans[0] && f.spans[0].s === 'b' ? plainText(f.spans[0].kids) : '';
      var m = /^(WARNING|TIP|NOTE|STALENESS|CORRECTED)\b/.exec(lead);
      if (!m) return false;
      var kind = { WARNING: 'warn', TIP: 'tip', NOTE: 'note', STALENESS: 'stale', CORRECTED: 'stale' }[m[1]];
      var el = doc.createElement('aside'), p = doc.createElement('p'), tag = doc.createElement('strong'), meta = /\(([^)]*)\)/.exec(lead);
      el.className = 'doc-call doc-call-' + kind; el.setAttribute('role', 'note');
      tag.className = 'doc-call-lead'; tag.textContent = CALL_LABEL[m[1]];
      p.appendChild(tag);
      if (meta) { var d = doc.createElement('span'); d.className = 'doc-call-meta'; d.textContent = meta[1]; p.appendChild(d); }
      p.appendChild(doc.createTextNode(' '));
      inl(p, f.spans.slice(1));
      el.appendChild(p);
      blocks(b.blocks.slice(1), el, false);
      parent.appendChild(el);
      return true;
    }
    function blocks(list, parent, top) {
      var h1 = -1, k;
      if (top && applies && applies.notes && applies.notes.length) {      // page notes: right after the page's H1, or at the top
        for (k = 0; k < list.length; k++) if (list[k].k === 'h' && list[k].level === 1) { h1 = k; break; }
        if (h1 < 0) applies.notes.forEach(function (r) { parent.appendChild(note(r)); });
      }
      list.forEach(function (b, idx) {
        var el, i;
        if (b.k === 'h') {
          if (blockedLevel && b.level <= blockedLevel) blockedLevel = 0;
          parent.appendChild(heading(b));
          if (secNotes[b.id] && secNotes[b.id].some(function (r) { return r.s === 'none' || r.s === 'stale'; })) blockedLevel = b.level;
          if (top && idx === h1) applies.notes.forEach(function (r) { parent.appendChild(note(r)); });
          if (secNotes[b.id]) secNotes[b.id].forEach(function (r) { parent.appendChild(note(r)); });
        }
        else if (b.k === 'p') { el = doc.createElement('p'); inl(el, b.spans); parent.appendChild(el); }
        else if (b.k === 'hr') parent.appendChild(doc.createElement('hr'));
        else if (b.k === 'quote') {
          if (opts.callouts && callout(b, parent)) return;
          var f = b.blocks[0], warn = f && f.k === 'p' && f.spans[0] && f.spans[0].s === 'b' && plainText(f.spans[0].kids).indexOf('WARNING') === 0;
          el = doc.createElement('blockquote'); el.className = warn ? 'doc-q-warn' : 'doc-q-note';
          blocks(b.blocks, el, false);
          parent.appendChild(el);
        } else if (b.k === 'ul' || b.k === 'ol') {
          el = doc.createElement(b.k);
          if (b.k === 'ol' && b.start !== 1) el.setAttribute('start', String(b.start));
          b.items.forEach(function (it) {
            var li = doc.createElement('li');
            if (it.lvl) li.style.marginLeft = (it.lvl * 18) + 'px';
            inl(li, it.spans); el.appendChild(li);
          });
          parent.appendChild(el);
        } else if (b.k === 'table') {
          var wrap = doc.createElement('div'); wrap.className = 'doc-tablewrap';
          var tb = doc.createElement('table'), th = doc.createElement('thead'), tr = doc.createElement('tr');
          b.head.forEach(function (c) { var t = doc.createElement('th'); inl(t, c); tr.appendChild(t); });
          th.appendChild(tr); tb.appendChild(th);
          var tbody = doc.createElement('tbody');
          b.rows.forEach(function (r) {
            var row = doc.createElement('tr');
            for (i = 0; i < b.head.length; i++) { var td = doc.createElement('td'); inl(td, r[i] || []); row.appendChild(td); }
            tbody.appendChild(row);
          });
          tb.appendChild(tbody); wrap.appendChild(tb); parent.appendChild(wrap);
        } else if (b.k === 'code') {
          codeN++;
          var box = doc.createElement('div'); box.className = 'doc-code';
          var pre = doc.createElement('pre'), code = doc.createElement('code');
          pre.setAttribute('tabindex', '0'); pre.setAttribute('aria-label', 'Code example ' + codeN);
          if (highlight && langs.indexOf(b.lang) >= 0) code.innerHTML = highlight(b.text); // innerHTML: escaped lexer output
          else code.textContent = b.text;
          pre.appendChild(code);
          var cp = doc.createElement('button'); cp.type = 'button'; cp.className = 'doc-copy'; cp.textContent = 'Copy';
          cp.setAttribute('aria-label', 'Copy code example ' + codeN);
          cp.addEventListener('click', function () {
            (opts.copy || function (t, c) { defaultCopy(doc, t, c); })(b.text, code);
          });
          box.appendChild(pre); box.appendChild(cp); parent.appendChild(box);
          if (opts.codeActions) opts.codeActions(box, { text: b.text, lang: b.lang, code: code, inCart: pageInCart && !blockedLevel && b.lang === 'ember' });
        }
      });
    }
    blocks(ast, frag, true);
    return frag;
  }

  // ---- viewer ---------------------------------------------------------------------------------------------
  function clear(el) { while (el.firstChild) el.removeChild(el.firstChild); }
  function findId(el, id) {                 // the element with this id below el (ids are unique within one page)
    var kids = el.children || [];
    for (var i = 0; i < kids.length; i++) {
      if (kids[i].id === id) return kids[i];
      var d = findId(kids[i], id);
      if (d) return d;
    }
    return null;
  }
  function firstHeading(el) {
    var kids = el.children || [];
    for (var i = 0; i < kids.length; i++) {
      if (/^h[1-6]$/.test(String(kids[i].tagName || kids[i].tag || '').toLowerCase())) return kids[i];
      var d = firstHeading(kids[i]);
      if (d) return d;
    }
    return null;
  }

  // viewer(root, doc, docs, opts) -> { open(path, id), current() }.  docs is EP.DOCS; opts = {highlight, copy, log, initial}.
  // Builds the page nav, the narrow-layout select and 'On this page', and the content pane inside root; nothing is fetched,
  // no element gets an href and nothing touches location.
  function viewer(root, doc, docs, opts) {
    opts = opts || {};
    var pages = docs.pages || [], paths = pages.map(function (p) { return p.path; });
    var byPath = Object.create(null);
    pages.forEach(function (p) { byPath[p.path] = p; });
    function el(tag, cls, parent, text) {
      var e = doc.createElement(tag);
      if (cls) e.className = cls;
      if (text !== undefined) e.textContent = text;
      if (parent) parent.appendChild(e);
      return e;
    }
    if (!pages.length) { el('p', 'doc-status', root, 'The guide has no pages.'); return { open: function () {}, current: function () { return null; } }; }
    if (stamp(pages) !== docs.version) {
      el('p', 'doc-stale', root, 'This copy of the guide does not match its version stamp (stale or partial copy). Regenerate it with node tools/embed_console_docs.cjs.');
    }
    var view = el('div', 'doc-viewer', root);
    // narrow layout: a labelled select, then 'On this page'
    var selWrap = el('div', 'doc-selwrap', view), selLabel = el('label', 'doc-sellabel', selWrap, 'Guide page'), sel = el('select', 'doc-select', selWrap);
    sel.id = 'docsPageSel'; selLabel.htmlFor = 'docsPageSel';
    var grp = null, lastGroup = '';
    function optionText(p) { var t = p.applies && p.applies.notes && p.applies.notes.some(function (n) { return n.s === 'none'; }); return { text: p.label + (t ? ' - not in carts' : ''), none: !!t }; }
    pages.forEach(function (p) {
      if (p.group && p.group !== lastGroup) { grp = el('optgroup', '', sel); grp.label = p.group; }
      lastGroup = p.group;
      var o = el('option', '', p.group ? grp : sel, optionText(p).text);
      o.value = p.path;
    });
    var onPage = el('details', 'doc-onpage', view); el('summary', '', onPage, 'On this page');
    var onList = el('div', 'doc-onlist', onPage);
    var nav = el('nav', 'doc-nav', view); nav.setAttribute('aria-label', 'Guide pages');
    var content = el('section', 'doc-content', view); content.setAttribute('aria-label', 'Guide page');
    var live = el('p', 'sr', view); live.setAttribute('aria-live', 'polite');
    el('p', 'doc-foot', root, 'Language guide: ' + pages.length + ' pages, version ' + docs.version);

    var asts = Object.create(null), cur = null, curAst = null;
    function astOf(p) { return asts[p.path] || (asts[p.path] = parse(p.text)); }
    function btn(cls, text, parent, fn) {
      var b = el('button', cls, parent, text); b.type = 'button';
      b.addEventListener('click', fn);
      return b;
    }
    function h2s() { return curAst ? curAst.filter(function (b) { return b.k === 'h' && b.level === 2; }) : []; }
    function buildNav() {
      clear(nav); clear(onList);
      var ul = el('ul', '', nav), gul = null, gname = '';
      pages.forEach(function (p) {
        if (p.group && p.group !== gname) {
          var gli = el('li', 'doc-navgroup', ul); el('div', 'doc-navhead', gli, p.group);
          gul = el('ul', '', gli); gul.setAttribute('aria-label', p.group);
        }
        gname = p.group;
        var li = el('li', '', p.group ? gul : ul), ot = optionText(p);
        var b = btn('doc-navrow', p.label, li, function () { openPage(p.path, null, 'nav'); });
        if (ot.none) el('span', 'doc-nav-sfx', b, ' not in carts');
        if (p.path === cur) {
          b.setAttribute('aria-current', 'page');
          var heads = h2s();
          if (heads.length) {
            var sub = el('ul', 'doc-subnav', li);
            heads.forEach(function (h) { btn('doc-subrow', h.text, el('li', '', sub), function () { openPage(p.path, h.id, 'sub'); }); });
          }
        }
      });
      h2s().forEach(function (h) { btn('doc-onrow', h.text, onList, function () { openPage(cur, h.id, 'sub'); }); });
    }
    function wide() {                        // the two-column layout gives the content pane its own scroll area
      var w = doc.defaultView;
      try { return !!(w && w.getComputedStyle && w.getComputedStyle(content).overflowY === 'auto'); } catch (e) { return false; }
    }
    function scrollHeading(t) {              // the heading goes to the top of the content pane (or of the page, in the narrow layout)
      if (!t) return;
      if (wide() && content.getBoundingClientRect && t.getBoundingClientRect) {
        content.scrollTop += t.getBoundingClientRect().top - content.getBoundingClientRect().top;
      } else if (t.scrollIntoView) t.scrollIntoView({ block: 'start' });
    }
    function focusEl(t) { if (t && t.focus) t.focus({ preventScroll: true }); }
    function scrollToId(id) {                // a same-page anchor
      var t = findId(content, id);
      if (t) { scrollHeading(t); focusEl(t); }
    }
    // how: 'init' (first render: no focus), 'select' (focus stays on the select), otherwise focus the target heading
    function openPage(path, id, how) {
      var p = byPath[path];
      if (!p) return;
      cur = path;
      var failed = false;
      clear(content);
      try {
        curAst = astOf(p);
        content.appendChild(render(curAst, doc, opts.highlight, { baseLevel: 3, toc: false, page: path, paths: paths, openPage: function (q, i) { openPage(q, i, 'link'); },
          applies: p.applies, scrollTo: scrollToId, copy: opts.copy }));
      } catch (e) {
        failed = true; curAst = null; clear(content);
        el('p', 'doc-status', content, 'This page could not be shown.');
        if (opts.log) opts.log('docs: ' + path + ': ' + (e && e.message || e));
      }
      if (how !== 'init') content.scrollTop = 0;   // a fresh pane is already at 0; the write forces a whole-document layout
      var target = id && !failed ? findId(content, id) : null;
      if (target) scrollHeading(target);
      else if (how !== 'init' && how !== 'select' && !failed && !wide()) scrollHeading(firstHeading(content));   // narrow: the page itself scrolls; wide: scrollTop 0 is the top
      buildNav();
      sel.value = path;
      live.textContent = 'Showing ' + p.label;
      if (how !== 'init' && how !== 'select' && !failed) focusEl(target || firstHeading(content));
    }
    sel.addEventListener('change', function () { openPage(sel.value, null, 'select'); });
    var init = opts.initial && byPath[opts.initial.path] ? opts.initial : { path: byPath[docs.home] ? docs.home : paths[0], id: null };
    openPage(init.path, init.id, 'init');
    return { open: function (path, id, keepFocus) { openPage(path, id || null, keepFocus ? 'select' : 'api'); }, current: function () { return cur; } };
  }

  EP.Md = { parse: parse, inline: inline, render: render, safeHref: safeHref, slug: slug, plainText: plainText, resolve: resolve, stamp: stamp, viewer: viewer };
})();
