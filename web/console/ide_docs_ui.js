/* EP.DocsUI (lazy): the Docs panel's interface: Start, Reference, Guide and Keys tabs, search, colour-coded code and cards on terms.
 * Everything is built from data the page already has: the natives tables in editor.js, the embedded guide (EP.DOCS, parsed by EP.Md)
 * and the lexer's word lists. Document text reaches the DOM only through textContent and createTextNode, and through the one
 * escaped-lexer sink inside ide_md.js; no element gets a link target and nothing here changes the address or fetches anything.
 * The first half is pure (no DOM) so docs_ui_test can run it: model, searchIndex, search, inlineSpans, card. */
(function () {
  'use strict';
  var EP = (window.EP = window.EP || {});

  var GROUP_ORDER = ['Screen', 'Sprites', 'Depth', 'Text', 'Input', 'Sound', 'Other'];
  var GROUP_COLOUR = { Screen: 15, Sprites: 12, Depth: 4, Text: 7, Input: 10, Sound: 11, Other: 6, Math: 5 };
  var MAX_EXAMPLE_LINES = 14;

  // ---- model ---------------------------------------------------------------------------------------------
  function emberBlocks(ast) {              // every fenced ember block with the ids of the H2 and H3 above it
    var out = [], h2 = '', h3 = '';
    (function walk(list) {
      list.forEach(function (b) {
        if (b.k === 'h') { if (b.level === 2) { h2 = b.id; h3 = ''; } else if (b.level === 3) h3 = b.id; }
        else if (b.k === 'code' && b.lang === 'ember') out.push({ block: b, h2: h2, h3: h3 });
        else if (b.k === 'quote') walk(b.blocks);
      });
    })(ast);
    return out;
  }
  function callsAny(text, names) {
    for (var i = 0; i < names.length; i++) if (new RegExp('\\b' + names[i] + '\\s*\\(').test(text)) return true;
    return false;
  }
  function sectionBlocks(ast, id) {        // the blocks under heading `id`, up to the next heading of the same or a higher level
    var i = 0, level = 0, out = [];
    for (; i < ast.length; i++) if (ast[i].k === 'h' && ast[i].id === id) { level = ast[i].level; break; }
    for (i++; i < ast.length && level; i++) {
      if (ast[i].k === 'h' && ast[i].level <= level) break;
      out.push(ast[i]);
    }
    return out;
  }
  function tipOf(blocks, md) {             // a `> **TIP:**` quote among blocks, or null
    for (var i = 0; i < blocks.length; i++) {
      var q = blocks[i], f = q.k === 'quote' && q.blocks[0];
      if (f && f.k === 'p' && f.spans[0] && f.spans[0].s === 'b' && /^TIP\b/.test(md.plainText(f.spans[0].kids))) return q;
    }
    return null;
  }
  function notInCarts(p) { return !!(p.applies && p.applies.notes && p.applies.notes.some(function (n) { return n.s === 'none'; })); }

  // model({ natives, math, data, md }) -> { nat, byName, groups, groupByName, ast(path), title(path), data, md, topics }
  //   natives and math: the editor's [name, signature, description] rows; data: EP.DOCS; md: EP.Md
  function model(d) {
    var md = d.md, data = d.data, asts = Object.create(null), byPath = Object.create(null);
    data.pages.forEach(function (p) { byPath[p.path] = p; });
    function ast(path) { return asts[path] || (asts[path] = md.parse(byPath[path].text)); }
    function title(path) { var p = byPath[path]; return p ? p.title || p.label : path; }
    var nat = [], byName = Object.create(null);
    (d.natives || []).forEach(function (r) { var n = { name: r[0], sig: r[1], desc: r[2], math: false, group: '', detail: null }; nat.push(n); byName[n.name] = n; });
    (d.math || []).forEach(function (r) { var n = { name: r[0], sig: r[1], desc: r[2], math: true, group: 'Math', detail: null }; nat.push(n); byName[n.name] = n; });
    var home = ast(data.home), gBy = Object.create(null), inNatives = false, h3 = null;
    GROUP_ORDER.forEach(function (name) { gBy[name] = { name: name, items: [], headId: null, tip: null, example: null }; });
    home.forEach(function (b) {
      if (b.k === 'h' && b.level === 2) { inNatives = /^\d+\.\s*The natives$/.test(b.text); h3 = null; }
      else if (b.k === 'h' && b.level === 3) h3 = b;
      else if (b.k === 'table' && inNatives && h3 && gBy[h3.text] && md.plainText(b.head[0]) === 'Signature') {
        var g = gBy[h3.text];
        g.headId = h3.id;
        b.rows.forEach(function (r) {
          var n = byName[md.plainText(r[0]).split('(')[0].trim()];
          if (n && !n.math && !n.group) { n.group = g.name; n.detail = r[1]; g.items.push(n); }
        });
      }
    });
    nat.forEach(function (n) { if (!n.math && !n.group) { n.group = 'Other'; gBy.Other.items.push(n); } });
    gBy.Math = { name: 'Math', items: nat.filter(function (n) { return n.math; }), headId: null, tip: null, example: null };
    var groups = GROUP_ORDER.concat(['Math']).map(function (name) { return gBy[name]; });
    var blocks = emberBlocks(home);
    groups.forEach(function (g) {
      if (g.headId) g.tip = tipOf(sectionBlocks(home, g.headId), md);
      var names = g.items.map(function (n) { return n.name; }), best = null, bestIn = false;
      blocks.forEach(function (e) {
        if (e.block.text.split('\n').length > MAX_EXAMPLE_LINES || !callsAny(e.block.text, names)) return;
        var inside = !!g.headId && e.h3 === g.headId;
        if (!best || (inside && !bestIn) || (inside === bestIn && e.block.text.length < best.text.length)) { best = e.block; bestIn = inside; }
      });
      g.example = best;
    });
    return { nat: nat, byName: byName, groups: groups, groupByName: gBy, ast: ast, title: title, data: data, md: md, topics: data.topics || {} };
  }

  // Can this example go into a cart at the caret? Not a whole cart (it brings its own entry points), and every call is a native or something the example defines.
  function insertable(m, lex, text) {
    if (/@(?:entry|on_tick|on_reload|event)\b/.test(text)) return false;
    if (/\.\.\.|\brettype\b|\bparam2?\b|:\s*type\b|\bname\s*\(/.test(maskCode(text))) return false;   // a grammar schematic, not code
    var defined = Object.create(null), re = /\bfn\s+([A-Za-z_][A-Za-z0-9_]*)/g, hit;
    while ((hit = re.exec(text))) defined[hit[1]] = true;
    var bare = text.replace(/\/\/[^\n]*|"(?:[^"\\\n]|\\.)*"/g, ''), call = /([A-Za-z_][A-Za-z0-9_]*)\s*\(/g, prior;
    while ((hit = call.exec(bare))) {
      prior = bare.slice(0, hit.index).match(/([A-Za-z_][A-Za-z0-9_]*)\s*$/);
      if (prior && prior[1] === 'fn') continue;
      if (!m.byName[hit[1]] && !defined[hit[1]] && lex.KEYWORDS.indexOf(hit[1]) < 0 && lex.TYPES.indexOf(hit[1]) < 0) return false;
    }
    return true;
  }
  // the call a native inserts: its name and parameter names, no types, no semicolon
  function nativeTemplate(n) {
    var m = /\(([^)]*)\)/.exec(n.sig), names = !m ? [] : m[1].split(',').map(function (p) { return p.split(':')[0].trim(); }).filter(Boolean);
    return n.name + '(' + names.join(', ') + ')';
  }

  // ---- where an insert goes ------------------------------------------------------------------------------------
  var INDENT_UNIT = '    ', DECLARATION_START = /^\s*(?:\/\/[^\n]*\n\s*)*(?:@\w+\s+)?(?:fn|struct|enum|global|const)\b/;
  function maskCode(code) {                // comments and strings blanked, every offset and line break kept
    return code.replace(/\/\*[\s\S]*?\*\/|\/\/[^\n]*|r?"""[\s\S]*?"""|"(?:[^"\\\n]|\\.)*"|'(?:[^'\\\n]|\\.)*'/g, function (t) { return t.replace(/[^\n]/g, ' '); });
  }
  function braceDepth(code) {
    var bare = maskCode(code);
    return (bare.match(/\{/g) || []).length - (bare.match(/\}/g) || []).length;
  }
  function lineBounds(code, at) {
    var a = code.lastIndexOf('\n', at - 1) + 1, b = code.indexOf('\n', at);
    return { start: a, end: b < 0 ? code.length : b };
  }
  function indentOf(line) { return /^[ \t]*/.exec(line)[0]; }
  function reindent(text, indent) {        // the example's own margin becomes indent; lines inside a triple-quoted string stay as written
    var lines = text.split('\n'), inString = false, least = Infinity;
    lines.forEach(function (l) {
      if (!inString && l.trim()) least = Math.min(least, indentOf(l).length);
      if ((l.match(/"""/g) || []).length % 2) inString = !inString;
    });
    inString = false;
    return lines.map(function (l) {
      var keep = inString;
      if ((l.match(/"""/g) || []).length % 2) inString = !inString;
      return keep || !l.trim() ? l : indent + l.slice(least === Infinity ? 0 : least);
    }).join('\n');
  }
  // the @on_tick body: where a statement goes when the caret is outside every function
  function tickBody(code) {
    var bare = maskCode(code), head = /@on_tick\s+fn\s+\w+\s*\([^)]*\)\s*(?:->\s*\w+\s*)?\{/.exec(bare);
    if (!head) return null;
    var open = head.index + head[0].length;
    for (var i = open, depth = 1; i < bare.length; i++) {
      if (bare[i] === '{') depth++;
      else if (bare[i] === '}' && --depth === 0) return { open: open, close: i, fnIndent: indentOf(code.slice(lineBounds(code, head.index).start)) };
    }
    return null;
  }
  // planInsert(code, from, to, text, what) -> { from, to, text, select: [a, b] | null, line } | { error }: replace code[from..to] by text.
  // what: 'colour' goes in as typed; 'example' is a block of statements or declarations; any other word is the native whose call it is.
  // Code goes on a line of its own below the caret's line, with that line's indentation (one more after a '{'), and a native gets its ';'.
  function planInsert(code, from, to, text, what) {
    function plan(f, t, body, mark) {      // mark: where in body the first parameter name sits, or -1
      var sel = null;
      if (mark >= 0) { var name = /^[A-Za-z_][A-Za-z0-9_]*/.exec(body.slice(mark)); if (name) sel = [f + mark, f + mark + name[0].length]; }
      return { from: f, to: t, text: body, select: sel, line: code.slice(0, f).split('\n').length + (body.charAt(0) === '\n' ? 1 : 0) };
    }
    function markIn(lead, body) { var k = /\(\s*/.exec(body); return what === 'example' || !k ? -1 : lead.length + k.index + k[0].length; }
    if (what === 'colour') return plan(from, to, text, -1);
    var isDecl = DECLARATION_START.test(text), inside = braceDepth(code.slice(0, to)) > 0;
    var body = what === 'example' ? text.replace(/\n$/, '') : text + ';';
    if (isDecl && inside) return { error: 'move the caret outside every function to insert a declaration' };
    if (!isDecl && !inside) {
      var tick = tickBody(code);
      if (!tick) return { error: 'put the caret inside a function to insert code' };
      var kept = code.slice(tick.open, tick.close).replace(/\s+$/, ''), end = tick.open + kept.length;
      var prior = kept.trim() ? code.slice(lineBounds(code, end - 1).start, end) : '', pad = prior.trim() ? indentOf(prior) : tick.fnIndent + INDENT_UNIT;
      var placed = what === 'example' ? reindent(body, pad) : pad + body, lead = '\n' + placed;
      if (code.slice(end, tick.close).indexOf('\n') >= 0) return plan(end, end, lead, markIn('\n' + pad, body));
      return plan(end, tick.close, lead + '\n' + tick.fnIndent, markIn('\n' + pad, body));
    }
    var b = lineBounds(code, to), line = code.slice(b.start, b.end), indent = isDecl ? '' : indentOf(line);
    if (!isDecl && /\{\s*$/.test(maskCode(line))) indent += INDENT_UNIT;
    var out = what === 'example' ? reindent(body, indent) : indent + body;
    if (!line.trim()) return plan(b.start, b.end, out, markIn(indent, body));
    var gap = isDecl ? '\n\n' : '\n';
    return plan(b.end, b.end, gap + out, markIn(gap + indent, body));
  }

  // ---- terms and spans -------------------------------------------------------------------------------------
  function topicTarget(m, word) {          // { path, id } for a word the guide covers, else null
    if (!Object.prototype.hasOwnProperty.call(m.topics, word)) return null;
    var t = String(m.topics[word]), k = t.indexOf('#');
    return k < 0 ? { path: t, id: null } : { path: t.slice(0, k), id: t.slice(k + 1) };
  }
  function termKind(m, lex, word) {        // 'native' | 'annotation' | 'type' | 'keyword' | '' (not a term)
    if (m.byName[word]) return 'native';
    if (!topicTarget(m, word)) return '';
    return word.charAt(0) === '@' ? 'annotation' : lex.TYPES.indexOf(word) >= 0 ? 'type' : 'keyword';
  }
  var RE_SINGLE = /^@?[A-Za-z_][A-Za-z0-9_]*$/, RE_NUMBER = /^-?(?:0[xX][0-9a-fA-F_]+|[0-9][0-9_]*(?:\.[0-9_]+)?)$/, RE_CALL = /[A-Za-z_][A-Za-z0-9_]*\s*\(/;
  function isWord(lex, w) { return lex.KEYWORDS.indexOf(w) >= 0 || lex.DECLS.indexOf(w) >= 0 || lex.TYPES.indexOf(w) >= 0; }
  // Does this inline code read as ember source (so it is coloured), or is it a message, a file name or a phrase?
  function readsAsEmber(m, lex, text) {
    var t = String(text).trim();
    if (!t) return false;
    if (RE_NUMBER.test(t)) return true;
    if (RE_SINGLE.test(t)) return !!m.byName[t] || isWord(lex, t) || t.charAt(0) === '@';
    if (t.charAt(0) === '@' || RE_CALL.test(t)) return true;
    var first = /^[A-Za-z_][A-Za-z0-9_]*/.exec(t);
    return !!first && (lex.KEYWORDS.indexOf(first[0]) >= 0 || lex.DECLS.indexOf(first[0]) >= 0) && /[;=(){}]/.test(t);
  }
  // inlineSpans(m, lex, text) -> [[cls, text, term], ...] for ember-looking text, else null. cls is the editor's token class or ''.
  // term is the word a card can be opened for, else ''. The lexer marks a native only before '(': here it is marked everywhere.
  function inlineSpans(m, lex, text) {
    if (!readsAsEmber(m, lex, text)) return null;
    var out = [];
    lex.tokens(String(text), 0, null).tokens.forEach(function (tk) {
      if (tk[0]) { out.push(tk); return; }
      tk[1].split(/([A-Za-z_][A-Za-z0-9_]*)/).forEach(function (piece) {
        if (!piece) return;
        var cls = m.byName[piece] ? 'nat' : lex.KEYWORDS.indexOf(piece) >= 0 ? 'kw' : lex.DECLS.indexOf(piece) >= 0 ? 'decl' : lex.TYPES.indexOf(piece) >= 0 ? 'type' : '';
        out.push([cls, piece]);
      });
    });
    return out.map(function (tk) { return [tk[0], tk[1], tk[0] && termKind(m, lex, tk[1]) ? tk[1] : '']; });
  }
  // The short passage a card shows for a keyword, annotation or type: the table row that names it, else the first paragraph or list item of
  // its guide section that mentions it (a paragraph that only introduces something with ':' does not count), cut after a sentence or two.
  var CARD_MAX = 230;
  function cutSpans(spans) {
    var out = [], len = 0;
    for (var i = 0; i < spans.length; i++) {
      var sp = spans[i], text = sp.t !== undefined ? sp.t : '';
      if (sp.kids) { len += sp.kids.reduce(function (n, k) { return n + (k.t || '').length; }, 0); out.push(sp); continue; }
      if (len + text.length > CARD_MAX) {
        var stop = -1, re = /[.!?](?=\s|$)/g, hit;
        while ((hit = re.exec(text))) { if (len + hit.index + 1 >= 60 && len + hit.index + 1 <= CARD_MAX) stop = hit.index + 1; else if (len + hit.index + 1 > CARD_MAX) break; }
        out.push({ s: sp.s, t: stop > 0 ? text.slice(0, stop) : text.slice(0, Math.max(0, CARD_MAX - len)).replace(/\s+\S*$/, '') + '...' });
        return out;
      }
      len += text.length; out.push(sp);
    }
    return out;
  }
  function mentions(md, spans, word) {
    var t = md.plainText(spans), at = t.indexOf(word);
    while (at >= 0) {
      if (!/[A-Za-z0-9_@]/.test(t.charAt(at - 1) || ' ') && !/[A-Za-z0-9_]/.test(t.charAt(at + word.length) || ' ')) return true;
      at = t.indexOf(word, at + 1);
    }
    return false;
  }
  function topicPassage(m, topic, word) {
    var a = m.ast(topic.path), md = m.md, i = 0, plain = md.plainText, rowHit = null, loose = null, tableHit = null;
    for (; i < a.length; i++) if (a[i].id === topic.id) break;
    for (i++; i < a.length && a[i].k !== 'h'; i++) {
      var b = a[i];
      if (b.k === 'table') {
        b.rows.forEach(function (r) {
          if (rowHit) return;
          if (plain(r[0]).trim() === word) {
            var spans = [];
            r.slice(1).forEach(function (cell, c) {
              if (!plain(cell).trim() || plain(cell).trim() === 'n/a') return;
              if (spans.length) spans.push({ s: 'p', t: '. ' });
              spans.push({ s: 'b', kids: [{ s: 'p', t: plain(b.head[c + 1]) + ': ' }] });
              spans = spans.concat(cell);
            });
            rowHit = spans;
          } else if (!tableHit && mentions(md, r[0], word)) tableHit = r;
        });
      } else if (!loose) {
        var spansList = b.k === 'p' ? [b.spans] : b.k === 'ul' || b.k === 'ol' ? b.items.map(function (it) { return it.spans; }) : [];
        spansList.forEach(function (sp) { if (!loose && !/:\s*$/.test(plain(sp).trim()) && mentions(md, sp, word)) loose = sp; });
      }
    }
    return rowHit || (loose && cutSpans(loose)) || null;
  }
  // everything a card shows for a word: { kind, word, native, topic, title, para }, or null when the word is not a term
  function card(m, lex, word) {
    var kind = termKind(m, lex, word);
    if (!kind) return null;
    var topic = topicTarget(m, word);
    return { kind: kind, word: word, native: m.byName[word] || null, topic: topic, title: topic ? m.title(topic.path) : '',
      para: topic && topic.id && kind !== 'native' ? topicPassage(m, topic, word) : null };
  }

  // ---- search ----------------------------------------------------------------------------------------------
  // searchIndex(m, keyRows) -> index.  keyRows: [{ keys, action, group }], the Keys tab's rows in order
  function searchIndex(m, keyRows) {
    var heads = [], texts = [];
    m.data.pages.forEach(function (p) {
      var cur = '', none = notInCarts(p);
      (function walk(list) {
        list.forEach(function (b) {
          if (b.k === 'h') { cur = b.id; heads.push({ path: p.path, id: b.id, text: b.text, lower: b.text.toLowerCase(), level: b.level, none: none }); return; }
          var s = '';
          if (b.k === 'p') s = m.md.plainText(b.spans);
          else if (b.k === 'ul' || b.k === 'ol') s = b.items.map(function (it) { return m.md.plainText(it.spans); }).join(' ');
          else if (b.k === 'table') s = b.rows.map(function (r) { return r.map(m.md.plainText).join(' '); }).join(' ');
          else if (b.k === 'quote') { walk(b.blocks); return; }
          if (s) texts.push({ path: p.path, id: cur, text: s, lower: s.toLowerCase(), none: none });
        });
      })(m.ast(p.path));
    });
    return { m: m, heads: heads, texts: texts, keys: (keyRows || []).map(function (r, i) { return { i: r.id !== undefined ? r.id : i, keys: r.keys, action: r.action, group: r.group, lower: (r.keys + ' ' + r.action).toLowerCase() }; }) };
  }
  function snippet(s, at) {                // about 90 characters around the match, cut between words
    var from = Math.max(0, at - 30), to = Math.min(s.length, from + 90);
    if (from > 0) { var sp = s.indexOf(' ', from); if (sp >= 0 && sp < at) from = sp + 1; }
    if (to < s.length) { var back = s.lastIndexOf(' ', to); if (back > at) to = back; }
    return (from > 0 ? '...' : '') + s.slice(from, to) + (to < s.length ? '...' : '');
  }
  // A query word matches where a word of the text starts with it; up to three letters it must be the whole word, so 'if' does not find 'specific'.
  // A word made only of symbols (like '#' or '+') is taken literally, and only for key rows.
  function wordStart(w, symbolsToo) {
    var c = w.replace(/[^a-z0-9_]/g, '');
    if (!c) return symbolsToo ? new RegExp(w.replace(/[.*+?^${}()|[\]\\\/-]/g, '\\$&')) : null;   // only symbols, like '#' or '+': for key rows alone
    return new RegExp('(?:^|[^a-z0-9_])' + c + (c.length <= 3 ? '(?![a-z0-9_])' : ''));
  }
  // search(index, query) -> { topics, natives, heads, texts, keys }: each a list of { score, ... }, best first; an empty query gives empty lists
  function search(ix, query) {
    var q = String(query || '').trim().toLowerCase(), res = { topics: [], natives: [], heads: [], texts: [], keys: [] };
    if (!q) return res;
    var words = q.split(/[\s+\/]+/).filter(Boolean);                // 'ctrl+z' asks for the words ctrl and z, as 'ctrl z' does
    if (!words.length) words = q.split(/\s+/);
    var starts = words.map(wordStart);
    var keyStarts = words.map(function (w) { return wordStart(w, true); });
    function matches(lower, forKeys) { return (forKeys ? keyStarts : starts).every(function (re) { return re && re.test(lower); }); }
    var bare = q.replace(/^@/, '');
    [q, '@' + bare].forEach(function (w) {
      if (words.length === 1 && !ix.m.byName[w] && Object.prototype.hasOwnProperty.call(ix.m.topics, w) && !res.topics.some(function (t) { return t.word === w; })) res.topics.push({ score: 500, word: w });
    });
    ix.m.nat.forEach(function (n) {
      var nm = n.name.toLowerCase(), s = nm === q ? 400 : nm.indexOf(q) === 0 ? 300 : nm.indexOf(q) > 0 ? 150 : matches(n.desc.toLowerCase()) ? 60 : 0;
      if (s) res.natives.push({ score: s, native: n });
    });
    ix.heads.forEach(function (h) {
      if (matches(h.lower)) res.heads.push({ score: (h.none ? 40 : 100) + (h.lower.replace(/^\d+\.\s*/, '').indexOf(q) === 0 ? 30 : 0) - h.level, head: h });
    });
    ix.texts.forEach(function (t) {
      if (matches(t.lower)) res.texts.push({ score: t.none ? 10 : 20, text: t, at: starts[0].exec(t.lower).index });
    });
    ix.keys.forEach(function (k) { if (matches(k.lower, true)) res.keys.push({ score: 50, key: k }); });
    Object.keys(res).forEach(function (k) { res[k].sort(function (a, b) { return b.score - a.score; }); });
    return res;
  }

  // ---- guide navigation ------------------------------------------------------------------------------------
  function guideSections(data) {           // [{ name, folded, pages: [page] }] in reading order; pages the table forgot go last
    var by = Object.create(null), seen = Object.create(null), out = [];
    data.pages.forEach(function (p) { by[p.path] = p; });
    (data.sections || []).forEach(function (s) {
      var pages = s.pages.filter(function (p) { return by[p]; }).map(function (p) { seen[p] = true; return by[p]; });
      if (pages.length) out.push({ name: s.name, folded: !!s.folded, pages: pages });
    });
    var rest = data.pages.filter(function (p) { return !seen[p.path]; });
    if (rest.length) out.push({ name: 'More', folded: true, pages: rest });
    return out;
  }
  function pageOrder(data) { return guideSections(data).reduce(function (a, s) { return a.concat(s.pages.map(function (p) { return p.path; })); }, []); }
  function outline(ast) { return ast.filter(function (b) { return b.k === 'h' && b.level === 2; }); }

  var Pure = {
    model: model, nativeTemplate: nativeTemplate, planInsert: planInsert, braceDepth: braceDepth, insertable: insertable, inlineSpans: inlineSpans, readsAsEmber: readsAsEmber, card: card, termKind: termKind, topicTarget: topicTarget,
    searchIndex: searchIndex, search: search, guideSections: guideSections, pageOrder: pageOrder, outline: outline, sectionBlocks: sectionBlocks,
    GROUP_ORDER: GROUP_ORDER, GROUP_COLOUR: GROUP_COLOUR, snippet: snippet
  };

  // ---- DOM ---------------------------------------------------------------------------------------------------
  // create(host, o) -> { open(target), show(tab), state(), search(q), focusSearch(), root, model }
  //   o: { doc, md, lex, data, natives, math, palette() -> { rgba, names }, keysSource (the Keys table), keysNote, insert(text, what),
  //        copy(text, codeEl), log(message), place: { tab, group, page } (where it opens), remember(place) }
  function create(host, o) {
    var doc = o.doc || host.ownerDocument, win = doc.defaultView, md = o.md, lex = o.lex, data = o.data;
    if (!data.pages.length) throw new Error('The guide has no pages.');
    var m = model({ natives: o.natives, math: o.math, data: data, md: md });
    var ui = {}, state = { tab: 'start', group: 'Screen', page: data.home }, index = null, hitTimer = 0, cardFor = null, cardTimer = 0, shownPage = '';
    var TABS = [['start', 'Start'], ['ref', 'Reference'], ['guide', 'Guide'], ['keys', 'Keys']];
    var pagePaths = data.pages.map(function (p) { return p.path; }), pageBy = Object.create(null);
    data.pages.forEach(function (p) { pageBy[p.path] = p; });

    function el(tag, cls, parent, text) {
      var e = doc.createElement(tag);
      if (cls) e.className = cls;
      if (text !== undefined) e.textContent = text;
      if (parent) parent.appendChild(e);
      return e;
    }
    function btn(cls, text, parent, fn) { var b = el('button', cls, parent, text); b.type = 'button'; if (fn) b.addEventListener('click', fn); return b; }
    function clear(e) { while (e.firstChild) e.removeChild(e.firstChild); }
    function phone() { return doc.documentElement.classList.contains('ph'); }

    // ---- code as coloured spans (textContent only)
    function spansInto(parent, spans) {
      spans.forEach(function (s) {
        if (!s[0]) { parent.appendChild(doc.createTextNode(s[1])); return; }
        var sp = el('span', 'tk-' + s[0] + (s[2] ? ' dx-term' : ''), parent, s[1]);
        if (s[2]) sp.setAttribute('data-term', s[2]);
      });
    }
    function inlineCode(code, text) {
      var spans = inlineSpans(m, lex, text);
      code.className = 'dx-ic';
      if (spans) spansInto(code, spans); else code.textContent = text;
      if (/^#[0-9a-fA-F]{6}$/.test(text)) { var chip = el('i', 'dx-chip'); chip.style.background = text; code.insertBefore(chip, code.firstChild); }
    }
    function signature(parent, n) {
      var c = el('code', 'dx-sig', parent);
      lex.tokens(n.sig, 0, null).tokens.forEach(function (tk) {
        if (tk[0]) { el('span', 'tk-' + tk[0], c, tk[1]); return; }
        tk[1].split(/([A-Za-z_][A-Za-z0-9_]*)/).forEach(function (w) { if (!w) return; if (w === n.name) el('span', 'tk-nat', c, w); else c.appendChild(doc.createTextNode(w)); });
      });
      return c;
    }
    function spansToDom(parent, spans) {      // markdown spans (EP.Md.inline) as DOM, for cards and descriptions
      spans.forEach(function (x) {
        if (x.s === 'p') parent.appendChild(doc.createTextNode(x.t));
        else if (x.s === 'code') inlineCode(el('code', '', parent), x.t);
        else if (x.s === 'b') spansToDom(el('strong', '', parent), x.kids);
        else if (x.s === 'i') spansToDom(el('em', '', parent), x.kids);
        else if (x.s === 'a') spansToDom(parent, x.kids);
      });
    }
    function highlight(text) { return lex.lexBlock(text, true); }

    // ---- guide blocks
    function renderBlocks(blocks, parent, path, baseLevel) {
      var p = pageBy[path];
      parent.appendChild(md.render(blocks, doc, highlight, {
        baseLevel: baseLevel, toc: false, page: path, paths: pagePaths, applies: p && p.applies, callouts: true, inlineCode: inlineCode,
        copy: o.copy, openPage: function (q, id) { open({ tab: 'guide', page: q, id: id }); }, scrollTo: scrollToId, codeActions: codeActions
      }));
    }
    function codeActions(box, info) {
      var row = el('div', 'dx-codeacts'), copyBtn = box.querySelector('.doc-copy');
      box.appendChild(row);
      if (copyBtn) row.appendChild(copyBtn);
      if (info.inCart && o.insert && insertable(m, lex, info.text)) {
        btn('doc-copy dx-act', 'Insert', row, function (e) { doInsert(info.text, 'example', e.currentTarget); }).setAttribute('aria-label', 'Insert this example at the caret in the editor');
      }
      Array.prototype.forEach.call(info.code.querySelectorAll('.nat, .kw, .decl, .type, .ann'), function (s) {
        if (termKind(m, lex, s.textContent)) { s.classList.add('dx-term'); s.setAttribute('data-term', s.textContent); }
      });
    }

    // ---- scrolling: the view scrolls itself in the bounded window; on a phone the sheet around it does
    function scrollsItself() { return win.getComputedStyle(ui.view).overflowY === 'auto'; }
    function sheetScroller() {
      for (var p = ui.root.parentNode; p && p.nodeType === 1; p = p.parentNode) {
        var oy = win.getComputedStyle(p).overflowY;
        if ((oy === 'auto' || oy === 'scroll') && p.scrollHeight > p.clientHeight) return p;
      }
      return null;
    }
    function pinnedBottom() { return ui.top.getBoundingClientRect().bottom + ui.rail.offsetHeight; }   // the sheet pins the tab row and the chip rail
    function scrollToEl(t) {
      if (!t) return;
      var sc = scrollsItself() ? null : sheetScroller();
      if (scrollsItself()) ui.view.scrollTop += t.getBoundingClientRect().top - ui.view.getBoundingClientRect().top - 6;
      else if (sc) sc.scrollTop += t.getBoundingClientRect().top - pinnedBottom() - 8;
      else if (t.scrollIntoView) t.scrollIntoView({ block: 'start' });
    }
    function scrollToTop() {
      if (scrollsItself()) { ui.view.scrollTop = 0; return; }
      var sc = sheetScroller();
      if (sc) sc.scrollTop = 0;
    }
    function scrollToId(id) {
      var t = id && ui.view.querySelector('[id="' + id + '"]');
      if (t) { scrollToEl(t); flash(t); }
      return t || null;
    }
    function flash(t) {
      Array.prototype.forEach.call(ui.root.querySelectorAll('.dx-hit'), function (x) { x.classList.remove('dx-hit'); });
      t.classList.add('dx-hit');
      win.clearTimeout(hitTimer);
      hitTimer = win.setTimeout(function () { t.classList.remove('dx-hit'); }, 2200);
    }

    // ---- shell
    function build() {
      var root = ui.root = el('div', 'dx', host);
      root.setAttribute('data-look', o.look || 'handbook');
      root.setAttribute('role', 'region'); root.setAttribute('aria-label', 'Docs');
      var top = ui.top = el('div', 'dx-top', root);
      var tabs = ui.tabs = el('div', 'dx-tabs', top); tabs.setAttribute('role', 'tablist'); tabs.setAttribute('aria-label', 'Docs sections');
      TABS.forEach(function (t) {
        var b = btn('dx-tab', t[1], tabs, function () { show(t[0]); });
        b.setAttribute('role', 'tab'); b.setAttribute('data-tab', t[0]); b.id = 'dxTab-' + t[0];
      });
      tabs.addEventListener('keydown', function (e) {
        if (e.key !== 'ArrowRight' && e.key !== 'ArrowLeft') return;
        var i = TABS.map(function (t) { return t[0]; }).indexOf(state.tab);
        i = (i + (e.key === 'ArrowRight' ? 1 : TABS.length - 1)) % TABS.length;
        e.preventDefault(); show(TABS[i][0]); ui.tabs.children[i].focus();
      });
      if (md.stamp(data.pages) !== data.version) el('p', 'doc-stale', root, 'This copy of the guide does not match its version stamp (stale or partial copy). Regenerate it with node tools/embed_console_docs.cjs.');
      var sw = el('div', 'dx-search', top);
      ui.q = el('input', 'dx-q', sw); ui.q.type = 'search'; ui.q.id = 'dxSearch'; ui.q.placeholder = 'Search natives, guide and keys';
      ui.q.setAttribute('aria-label', 'Search the docs'); ui.q.setAttribute('autocomplete', 'off'); ui.q.setAttribute('autocapitalize', 'none'); ui.q.setAttribute('spellcheck', 'false');
      ui.q.setAttribute('aria-controls', 'dxResults');
      el('kbd', 'dx-slash', sw, '/').setAttribute('aria-hidden', 'true');
      ui.sbtn = btn('dx-sbtn', 'Search', top, function () {
        var on = root.classList.toggle('dx-searching');
        if (on) ui.q.focus(); else closeResults();
        measure();
      });
      ui.sbtn.setAttribute('aria-label', 'Search the docs');
      var main = el('div', 'dx-main', root);
      ui.rail = el('nav', 'dx-rail', main); ui.rail.setAttribute('aria-label', 'In this section');
      ui.view = el('div', 'dx-view', main); ui.view.setAttribute('role', 'tabpanel'); ui.view.tabIndex = -1;
      ui.card = el('div', 'dx-card', root); ui.card.hidden = true; ui.card.setAttribute('role', 'dialog'); ui.card.setAttribute('aria-label', 'Term card');
      ui.results = el('div', 'dx-results', root); ui.results.hidden = true; ui.results.id = 'dxResults'; ui.results.setAttribute('role', 'listbox'); ui.results.setAttribute('aria-label', 'Search results');
      ui.live = el('p', 'sr', root); ui.live.setAttribute('aria-live', 'polite');
      ui.toast = el('div', 'dx-toast', root); ui.toast.hidden = true; ui.toast.setAttribute('role', 'status');
      wireEvents();
    }
    // On a phone the sheet around the docs scrolls, and it forgets its place when it closes: each tab's place is kept here and put back when the sheet shows again.
    var reading = {}, wasShown = false;
    function rememberReading() { if (ui.root.clientHeight > 0 && ui.sheet) reading[state.tab] = ui.sheet.scrollTop; }
    function watchSheet() {
      var sc = ui.root.closest('.ph-pbody');
      if (sc && sc !== ui.sheet) { if (ui.sheet) ui.sheet.removeEventListener('scroll', rememberReading); ui.sheet = sc; sc.addEventListener('scroll', rememberReading, { passive: true }); }
    }
    function measure() {
      watchSheet();
      var shown = ui.root.clientHeight > 0;
      if (shown && !wasShown && ui.sheet && reading[state.tab] !== undefined) ui.sheet.scrollTop = reading[state.tab];
      wasShown = shown;
      var w = ui.root.clientWidth;
      if (w > 0) ui.root.classList.toggle('dx-narrow', w < 620);
      if (ui.top.offsetHeight) {
        doc.documentElement.style.setProperty('--dx-toph', ui.top.offsetHeight + 'px');
        doc.documentElement.style.setProperty('--dx-stick', ui.top.offsetHeight + ui.rail.offsetHeight + 'px');
      }
    }

    function show(tab, keepScroll) {
      state.tab = tab;
      closeCard();
      Array.prototype.forEach.call(ui.tabs.children, function (b) {
        var on = b.getAttribute('data-tab') === tab;
        b.setAttribute('aria-selected', String(on)); b.tabIndex = on ? 0 : -1;
        if (on) ui.view.setAttribute('aria-labelledby', b.id);
      });
      clear(ui.rail); clear(ui.view); stopSpy(); shownPage = '';
      ui.rail.scrollLeft = 0;
      ui.rail.classList.remove('dx-pages-open');
      ui.root.setAttribute('data-tab', tab);
      try {
        if (tab === 'ref') showRef(); else if (tab === 'guide') showGuide(); else if (tab === 'keys') showKeys(); else showStart();
      } catch (e) {
        clear(ui.view);
        el('p', 'doc-status', ui.view, 'This page could not be shown.');
        if (o.log) o.log('docs: ' + (tab === 'guide' ? state.page : tab) + ': ' + String((e && e.message) || e));
      }
      if (!keepScroll) scrollToTop();
      measure();
      if (o.remember) o.remember({ tab: state.tab, group: state.group, page: state.page });
    }

    function railHead(text) { return el('div', 'dx-rhead', ui.rail, text); }
    function railRow(text, on, fn, extra) {
      var b = btn('dx-rrow' + (on ? ' on' : ''), '', ui.rail, fn);
      if (extra && extra.colour !== undefined) el('i', 'dx-dot sw-' + extra.colour, b);
      el('span', 'dx-rtxt', b, text);
      if (extra && extra.count) el('span', 'dx-rcount', b, String(extra.count));
      if (on) b.setAttribute('aria-current', 'true');
      return b;
    }
    function mark(rows, test) {
      Array.prototype.forEach.call(rows, function (b) { var on = test(b); b.classList.toggle('on', on); if (on) b.setAttribute('aria-current', 'true'); else b.removeAttribute('aria-current'); });
    }

    // ---- Start: guide section 1 (the shape of a cart) and 11 (HELLO), straight from the guide
    function showStart() {
      var home = m.ast(data.home), article = el('article', 'dx-doc doc-guide', ui.view);
      var intro = [], h2s = home.filter(function (b) { return b.k === 'h' && b.level === 2; });
      for (var i = 0; i < home.length && !(home[i].k === 'h' && home[i].level === 2); i++) if (home[i].k !== 'h') intro.push(home[i]);
      var hero = el('header', 'dx-hero', article);
      el('h2', '', hero, 'Make a cart');
      renderBlocks(intro, hero, data.home, 3);
      railHead('Quick start');
      h2s.filter(function (h) { return /^(1|11)\./.test(h.text); }).forEach(function (h) {
        renderBlocks([h].concat(sectionBlocks(home, h.id)), el('section', 'dx-startsec', article), data.home, 2);
        railRow(h.text.replace(/^\d+\.\s*/, ''), false, function () { scrollToId(h.id); });
      });
      var more = el('div', 'dx-startgo', article);
      el('h3', '', more, 'Go further');
      [['Remix LAST EMBER', /^12\./], ['Remix HOMEFIRE', /^13\./]].forEach(function (g) {
        var h = h2s.filter(function (x) { return g[1].test(x.text); })[0];
        if (h) btn('dx-go', g[0], more, function () { open({ tab: 'guide', page: data.home, id: h.id }); });
      });
      btn('dx-go', 'Browse the natives', more, function () { open({ tab: 'ref' }); });
      railRow('Remix a cart', false, function () { scrollToEl(more); });
      railHead('Elsewhere');
      railRow('Reference', false, function () { show('ref'); });
      railRow('Guide', false, function () { show('guide'); });
      railRow('Keys', false, function () { show('keys'); });
    }

    // ---- Reference
    function showRef() {
      railHead('Natives');
      m.groups.forEach(function (g) {
        railRow(g.name, g.name === state.group, function () { state.group = g.name; scrollToEl(ui.view.querySelector('[id="dx-g-' + g.name + '"]')); markGroup(g.name); }, { colour: GROUP_COLOUR[g.name], count: g.items.length });
      });
      railHead('Console');
      railRow('Buttons', false, function () { scrollToEl(ui.view.querySelector('#dx-buttons')); });
      railRow('Palette', false, function () { scrollToEl(ui.view.querySelector('#dx-palette')); });
      m.groups.forEach(groupSection);
      buttonsWidget(); paletteWidget();
    }
    function markGroup(name) { mark(ui.rail.querySelectorAll('.dx-rrow'), function (b) { return b.querySelector('.dx-rtxt').textContent === name; }); }
    function groupSection(g) {
      var s = el('section', 'dx-group', ui.view); s.id = 'dx-g-' + g.name;
      var h = el('header', 'dx-ghead', s);
      el('i', 'dx-gbar sw-' + GROUP_COLOUR[g.name], h);
      el('h3', '', h, g.name === 'Math' ? 'Math (ext_math)' : g.name);
      el('span', 'dx-gcount', h, g.items.length + (g.items.length === 1 ? ' native' : ' natives'));
      var list = el('div', 'dx-natlist', s);
      g.items.forEach(function (n) { nativeEntry(list, n); });
      if (g.tip) renderBlocks([g.tip], el('div', 'dx-group-tip', s), data.home, 3);
      if (g.example) {
        var w = el('div', 'dx-example', s);
        el('div', 'dx-exlabel', w, 'Example');
        renderBlocks([g.example], w, data.home, 3);
      }
    }
    function nativeEntry(list, n) {
      var a = el('article', 'dx-nat', list); a.id = 'dx-n-' + n.name; a.tabIndex = -1;
      var top = el('div', 'dx-nat-top', a);
      signature(top, n);
      var acts = el('div', 'dx-acts', top), g = m.groupByName[n.group];
      if (o.insert) btn('dx-act', 'Insert', acts, function (e) { doInsert(nativeTemplate(n), n.name, e.currentTarget); }).setAttribute('aria-label', 'Insert ' + n.name + ' at the caret');
      if (!n.math) btn('dx-act', 'Guide', acts, function () { open({ tab: 'guide', page: data.home, id: g && g.headId }); }).setAttribute('aria-label', 'Open ' + n.name + ' in the guide');
      var d = el('p', 'dx-desc', a);
      if (n.detail) spansToDom(d, n.detail); else d.textContent = n.desc;
    }
    function buttonsWidget() {
      var s = el('section', 'dx-group dx-widget', ui.view); s.id = 'dx-buttons';
      var h = el('header', 'dx-ghead', s); el('i', 'dx-gbar sw-10', h); el('h3', '', h, 'Buttons'); el('span', 'dx-gcount', h, 'btn(b) held, btnp(b) pressed this frame');
      var names = ['LEFT', 'RIGHT', 'UP', 'DOWN', 'A', 'B', 'START', 'SELECT'], keys = ['Left or A', 'Right or D', 'Up or W', 'Down or S', 'Z, J or Space', 'X or K', 'Enter', 'Shift'];
      var pad = el('div', 'dx-pad', s);
      names.forEach(function (n, i) {
        var b = el('div', 'dx-pb dx-pb-' + n.toLowerCase(), pad);
        el('b', '', b, String(i)); el('span', '', b, n); el('small', '', b, keys[i]);
      });
    }
    function hex2(v) { return (v < 16 ? '0' : '') + v.toString(16); }
    function paletteWidget() {
      var s = el('section', 'dx-group dx-widget', ui.view); s.id = 'dx-palette';
      var h = el('header', 'dx-ghead', s); el('i', 'dx-gbar sw-12', h); el('h3', '', h, 'Palette'); el('span', 'dx-gcount', h, 'click a colour to insert its hex digit');
      var pal = o.palette ? o.palette() : { rgba: null, names: [] };
      [['Blue-grey ramp', 0, 8], ['Fire ramp', 8, 15], ['Accent', 15, 16]].forEach(function (r) {
        var row = el('div', 'dx-ramp', s); el('span', 'dx-ramp-l', row, r[0]);
        var sws = el('div', 'dx-ramp-s', row);
        for (var i = r[1]; i < r[2]; i++) {
          (function (i) {
            var b = btn('dx-sw pal-' + i, '', sws, function (e) { if (o.insert) doInsert(i.toString(16), 'colour', e.currentTarget); });
            b.setAttribute('aria-label', 'Palette ' + i + ' ' + (pal.names[i] || '') + ': insert ' + i.toString(16));
            el('b', '', b, i.toString(16)); el('span', '', b, pal.names[i] || '');
            if (pal.rgba) el('small', '', b, '#' + hex2(pal.rgba[i * 4]) + hex2(pal.rgba[i * 4 + 1]) + hex2(pal.rgba[i * 4 + 2]));
          })(i);
        }
      });
    }

    // ---- Guide
    var spyTimer = 0, spyOn = null;
    function stopSpy() { if (spyOn) { doc.removeEventListener('scroll', spyOn, true); spyOn = null; } }
    function showGuide() {
      var path = pageBy[state.page] ? state.page : data.home, p = pageBy[path], ast = m.ast(path), sections = guideSections(data);
      state.page = path; shownPage = path;
      var pagesBtn = btn('dx-rrow dx-pages-btn', '', ui.rail, function () { pagesBtn.setAttribute('aria-expanded', String(ui.rail.classList.toggle('dx-pages-open'))); });
      el('span', 'dx-rtxt', pagesBtn, 'Pages'); pagesBtn.setAttribute('aria-expanded', 'false');
      sections.forEach(function (sec) {
        var group = el('div', 'dx-rgroup' + (sec.folded && !sec.pages.some(function (q) { return q.path === path; }) ? ' dx-folded' : ''), ui.rail);
        var head = btn('dx-rhead dx-rhead-btn', '', group, function () { head.setAttribute('aria-expanded', String(!group.classList.toggle('dx-folded'))); });
        head.setAttribute('aria-expanded', String(!group.classList.contains('dx-folded')));
        el('span', '', head, sec.name);
        sec.pages.forEach(function (q) {
          var rb = btn('dx-rrow dx-prow' + (q.path === path ? ' on' : ''), '', group, function () { open({ tab: 'guide', page: q.path }); });
          el('span', 'dx-rtxt', rb, q.title || q.label);
          if (notInCarts(q)) el('span', 'dx-tag', rb, 'not in carts');
          if (q.path !== path) return;
          rb.setAttribute('aria-current', 'page');
          var sub = el('div', 'dx-outline', group);
          outline(ast).forEach(function (h) { btn('dx-orow', h.text.replace(/^\d+\.\s*/, ''), sub, function () { scrollToId(h.id); }).setAttribute('data-id', h.id); });
        });
      });
      var crumbs = el('div', 'dx-crumbs', ui.view), sec0 = sections.filter(function (s) { return s.pages.indexOf(p) >= 0; })[0];
      el('span', '', crumbs, 'Guide'); el('span', 'dx-sep', crumbs, '/');
      if (sec0 && sec0.pages.length > 1) { el('span', '', crumbs, sec0.name); el('span', 'dx-sep', crumbs, '/'); }
      el('span', 'dx-crumb-now', crumbs, m.title(path));
      renderBlocks(ast, el('article', 'dx-doc doc-guide', ui.view), path, 2);
      var order = pageOrder(data), at = order.indexOf(path), pn = el('nav', 'dx-pn', ui.view); pn.setAttribute('aria-label', 'Previous and next page');
      if (at > 0) btn('dx-pn-prev', 'Previous: ' + m.title(order[at - 1]), pn, function () { open({ tab: 'guide', page: order[at - 1] }); });
      if (at < order.length - 1) btn('dx-pn-next', 'Next: ' + m.title(order[at + 1]), pn, function () { open({ tab: 'guide', page: order[at + 1] }); });
      el('p', 'doc-foot', ui.view, 'Language guide: ' + data.pages.length + ' pages, version ' + data.version);
      spyOn = function (e) { if (e.target === ui.view || (e.target.contains && e.target.contains(ui.root))) { win.clearTimeout(spyTimer); spyTimer = win.setTimeout(spy, 60); } };
      doc.addEventListener('scroll', spyOn, true);
      spy();
    }
    function spy() {
      var rows = ui.rail.querySelectorAll('.dx-orow');
      if (!rows.length) return;
      var line = scrollsItself() ? ui.view.getBoundingClientRect().top + 90 : pinnedBottom() + 40, cur = rows[0];
      Array.prototype.forEach.call(rows, function (r) {
        var h = ui.view.querySelector('[id="' + r.getAttribute('data-id') + '"]');
        if (h && h.getBoundingClientRect().top <= line) cur = r;
      });
      mark(rows, function (r) { return r === cur; });
    }

    // ---- Keys: the page's own table (index.html), drawn as keycaps
    function keyGroups() {
      var groups = [{ name: 'Editor', rows: [] }];
      Array.prototype.forEach.call(o.keysSource ? o.keysSource.querySelectorAll('tr') : [], function (tr) {
        var cells = tr.children;
        if (cells.length === 1) groups.push({ name: cells[0].textContent.split('(')[0].trim() || 'More', rows: [] });
        else if (cells.length >= 2) groups[groups.length - 1].rows.push({ cell: cells[0], action: cells[1].textContent.trim() });
      });
      return groups;
    }
    function keyRows() {
      var rows = keyGroups().reduce(function (a, g) { return a.concat(g.rows.map(function (r) { return { keys: r.cell.textContent.trim(), action: r.action, group: g.name }; })); }, []);
      if (o.keysNote) rows.push({ id: 'note', keys: 'Game keys', action: o.keysNote, group: 'Keys' });
      return rows;
    }
    function showKeys() {
      railHead('Keys');
      var n = 0;
      keyGroups().forEach(function (g, gi) {
        railRow(g.name, gi === 0, function () { scrollToEl(ui.view.querySelector('[id="dx-k-' + gi + '"]')); mark(ui.rail.querySelectorAll('.dx-rrow'), function (b) { return b.querySelector('.dx-rtxt').textContent === g.name; }); });
        var s = el('section', 'dx-group', ui.view); s.id = 'dx-k-' + gi;
        el('h3', '', el('header', 'dx-ghead', s), g.name);
        if (gi === 0 && o.keysNote) el('p', 'dx-knote', s, o.keysNote).id = 'dx-key-note';
        var list = el('div', 'dx-keys', s);
        g.rows.forEach(function (r) {
          var row = el('div', 'dx-krow', list), kk = el('div', 'dx-kk', row);
          Array.prototype.forEach.call(r.cell.childNodes, function (c) { kk.appendChild(c.cloneNode(true)); });
          row.id = 'dx-key-' + (n++);
          el('div', 'dx-kact', row, r.action);
        });
      });
    }


    // ---- inserting: o.insert(text, what) answers { ok, message, caretVisible }; the answer shows here, where the reader is looking
    var toastTimer = 0;
    function closeToast() { win.clearTimeout(toastTimer); ui.toast.hidden = true; clear(ui.toast); }
    function showToast(res) {
      closeToast();
      el('span', 'dx-toast-msg', ui.toast, res.message);
      var acts = el('span', 'dx-toast-acts', ui.toast);
      if (res.ok && o.undo) btn('dx-act', 'Undo', acts, function () { o.undo(); closeToast(); });
      if (o.showCode) btn('dx-act', res.ok ? 'Show in code' : 'Go to code', acts, function () { closeToast(); o.showCode(); });
      btn('dx-act dx-toast-x', 'Close', acts, closeToast).setAttribute('aria-label', 'Dismiss this message');
      ui.toast.hidden = false;
      if (!phone()) {                                // along the foot of the panel as far as it shows
        var R = ui.root.getBoundingClientRect();
        ui.toast.style.left = Math.max(0, R.left) + 8 + 'px';
        ui.toast.style.width = Math.min(R.width, win.innerWidth - Math.max(0, R.left)) - 16 + 'px';
        ui.toast.style.bottom = Math.max(0, win.innerHeight - R.bottom) + 8 + 'px';
      }
      toastTimer = win.setTimeout(closeToast, res.ok ? 7000 : 12000);
    }
    function doInsert(text, what, button) {
      var res = o.insert(text, what);
      if (!res) return;
      if (res.ok && button) {
        var was = button.getAttribute('data-label') || button.textContent;
        button.setAttribute('data-label', was);
        if (button.classList.contains('dx-act')) { button.textContent = 'Inserted'; win.setTimeout(function () { button.textContent = was; button.removeAttribute('data-label'); }, 1200); }
      }
      showToast(res);
      ui.live.textContent = res.message;
      if (res.ok && res.caretVisible === false && button && button.isConnected) button.focus({ preventScroll: true });   // keys the reader types next stay in the docs
    }

    // ---- cards on terms
    function openCard(t) {
      var word = t.getAttribute('data-term'), c = card(m, lex, word);
      if (!c) return;
      var box = ui.card; clear(box);
      cardFor = t;
      el('div', 'dx-kind', box, c.native ? 'native: ' + c.native.group : c.kind);
      var sg = el('div', 'dx-card-sig', box);
      if (c.native) signature(sg, c.native); else spansInto(sg, [[c.kind === 'annotation' ? 'ann' : c.kind === 'type' ? 'type' : 'kw', word, '']]);
      if (c.native) {
        if (c.native.detail && c.native.detail.length) spansToDom(el('div', 'dx-card-doc', box), c.native.detail);
        else el('div', 'dx-card-doc', box, c.native.desc);
      } else if (c.para) spansToDom(el('div', 'dx-card-doc', box), c.para);
      var acts = el('div', 'dx-card-acts', box);
      if (c.native) {
        var nat = c.native, g = m.groupByName[nat.group];
        btn('dx-act', 'Reference', acts, function () { open({ native: nat.name }); });
        if (!nat.math) btn('dx-act', 'Guide', acts, function () { open({ tab: 'guide', page: data.home, id: g && g.headId }); });
        if (o.insert) btn('dx-act', 'Insert', acts, function (e) { var from = e.currentTarget; doInsert(nativeTemplate(nat), nat.name, from); closeCard(); });
      } else if (c.topic) btn('dx-act', 'Guide: ' + c.title, acts, function () { open({ tab: 'guide', page: c.topic.path, id: c.topic.id }); });
      box.hidden = false;
      placeCard(t);
      Array.prototype.forEach.call(ui.root.querySelectorAll('.dx-term.open'), function (x) { x.classList.remove('open'); });
      t.classList.add('open');
    }
    function placeCard(t) {
      var c = ui.card, R = ui.root.getBoundingClientRect(), r = t.getBoundingClientRect();
      if (phone()) { c.style.left = ''; c.style.top = ''; c.style.width = ''; return; }
      var w = Math.min(380, R.width - 16);
      c.style.width = w + 'px';
      c.style.left = Math.max(8, Math.min(r.left - R.left, R.width - w - 8)) + 'px';
      var top = r.bottom - R.top + 6;
      if (r.bottom + c.offsetHeight + 8 > win.innerHeight) top = r.top - R.top - c.offsetHeight - 6;
      c.style.top = Math.max(4, top) + 'px';
    }
    function followTerm() {                          // the card stays beside its term while the view scrolls, and goes when the term does
      if (!cardFor || ui.card.hidden || phone()) return;
      var r = cardFor.getBoundingClientRect(), v = ui.view.getBoundingClientRect();
      if (r.bottom < v.top || r.top > v.bottom) closeCard(); else placeCard(cardFor);
    }
    function closeCard() {
      if (!ui.card || ui.card.hidden) return;
      ui.card.hidden = true; cardFor = null;
      Array.prototype.forEach.call(ui.root.querySelectorAll('.dx-term.open'), function (x) { x.classList.remove('open'); });
    }
    function termAt(target) { return target && target.closest ? target.closest('.dx-term') : null; }

    // ---- search
    var shown = [], sel = 0;
    function ensureIndex() { if (!index) index = searchIndex(m, keyRows()); return index; }
    function renderResults() {
      var r = ui.results, q = ui.q.value.trim(), any = false;
      clear(r); shown = []; sel = 0;
      if (!q) { closeResults(); return; }
      var res = search(ensureIndex(), q);
      function group(title, list, limit, draw, goto) {
        if (!list.length) return;
        any = true;
        el('div', 'dx-reshead', r, title + ' (' + list.length + ')');
        list.slice(0, limit).forEach(function (it) {
          var row = el('div', 'dx-res', r), go = goto(it);
          row.setAttribute('role', 'option'); row.id = 'dxRes-' + shown.length;
          draw(row, it);
          row.addEventListener('click', function () { choose(go); });
          row.addEventListener('mousemove', function () { select(shown.indexOf(go)); });
          shown.push(go); row._go = go;
        });
      }
      group('Keywords', res.topics, 2, function (row, it) {
        var kind = termKind(m, lex, it.word);
        el('span', 'dx-rest tk-' + (kind === 'annotation' ? 'ann' : kind === 'type' ? 'type' : 'kw'), row, it.word);
        el('span', 'dx-resd', row, 'the guide: ' + m.title(topicTarget(m, it.word).path));
      }, function (it) { return { topic: it.word }; });
      var byName = res.natives.filter(function (it) { return it.score >= 150; }), byDesc = res.natives.filter(function (it) { return it.score < 150; });
      function drawNative(row, it) { signature(row, it.native); el('span', 'dx-resd', row, it.native.group + ' - ' + it.native.desc); }
      function nativeGoto(it) { return { native: it.native.name }; }
      group('Natives', byName, 6, drawNative, nativeGoto);
      group('Guide headings', res.heads, 5, function (row, it) { el('span', 'dx-rest', row, it.head.text); el('span', 'dx-resd', row, m.title(it.head.path)); }, function (it) { return { tab: 'guide', page: it.head.path, id: it.head.id }; });
      group('Keys', res.keys, 4, function (row, it) { el('span', 'dx-rest dx-mono', row, it.key.keys.length > 44 ? it.key.keys.slice(0, 44) + '...' : it.key.keys); el('span', 'dx-resd', row, it.key.action); }, function (it) { return { tab: 'keys', key: it.key.i }; });
      group('Guide text', res.texts, 4, function (row, it) { el('span', 'dx-rest dx-rest-text', row, snippet(it.text.text, it.at)); el('span', 'dx-resd', row, m.title(it.text.path)); }, function (it) { return { tab: 'guide', page: it.text.path, id: it.text.id }; });
      group('Natives by description', byDesc, 4, drawNative, nativeGoto);
      if (!any) el('div', 'dx-resnone', r, 'Nothing found for "' + q + '".');
      else el('div', 'dx-reskeys', r, 'Up and Down to move, Enter to open, Esc to close');
      r.hidden = false;
      var field = ui.q.getBoundingClientRect();
      r.style.top = (phone() ? field.bottom + 6 : field.bottom - ui.root.getBoundingClientRect().top + 6) + 'px';
      ui.q.setAttribute('aria-expanded', 'true');
      select(0);
      ui.live.textContent = shown.length + (shown.length === 1 ? ' result' : ' results');
    }
    function select(i) {
      if (!shown.length) return;
      sel = (i + shown.length) % shown.length;
      Array.prototype.forEach.call(ui.results.querySelectorAll('.dx-res'), function (row) {
        var on = row._go === shown[sel];
        row.classList.toggle('sel', on);
        if (on) { row.setAttribute('aria-selected', 'true'); ui.q.setAttribute('aria-activedescendant', row.id); if (row.scrollIntoView) row.scrollIntoView({ block: 'nearest' }); } else row.removeAttribute('aria-selected');
      });
    }
    function closeResults() { ui.results.hidden = true; ui.q.setAttribute('aria-expanded', 'false'); ui.q.removeAttribute('aria-activedescendant'); }
    function choose(go) {
      closeResults(); ui.root.classList.remove('dx-searching');
      var target = open(go);
      measure();
      if (target) { if (!target.hasAttribute('tabindex')) target.tabIndex = -1; target.focus({ preventScroll: true }); }
    }

    // ---- opening targets: { native } | { topic: word } | { tab, page?, id?, key? }; returns the element it scrolled to, or null
    function open(t) {
      t = t || {};
      if (t.topic) { var tt = topicTarget(m, t.topic); t = tt ? { tab: 'guide', page: tt.path, id: tt.id } : { tab: 'guide' }; }
      closeCard();
      if (t.native && m.byName[t.native]) {
        var n = m.byName[t.native];
        state.group = n.group;
        if (state.tab !== 'ref') show('ref', true);
        markGroup(n.group);
        var a = ui.view.querySelector('[id="dx-n-' + n.name + '"]');
        scrollToEl(a); if (a) flash(a);
        if (o.remember) o.remember({ tab: 'ref', group: n.group, page: state.page });
        return a;
      }
      var tab = t.tab || state.tab;
      if (tab === 'guide') {
        var page = t.page && pageBy[t.page] ? t.page : state.page;
        if (!(state.tab === 'guide' && shownPage === page)) { state.page = page; show('guide'); }
        return t.id ? scrollToId(t.id) : null;
      }
      show(tab);
      if (t.key !== undefined) { var kr = ui.view.querySelector('[id="dx-key-' + t.key + '"]'); scrollToEl(kr); if (kr) flash(kr); return kr; }
      return t.id ? scrollToId(t.id) : null;
    }

    function onOutsidePointer(e) {
      if (!ui.results.hidden && !ui.results.contains(e.target) && e.target !== ui.q) closeResults();
      if (!ui.card.hidden && !ui.card.contains(e.target) && !termAt(e.target)) closeCard();
    }
    function destroy() {
      doc.removeEventListener('pointerdown', onOutsidePointer, true);
      stopSpy();
      if (ui.sheet) ui.sheet.removeEventListener('scroll', rememberReading);
      win.clearTimeout(toastTimer);
      if (ui.watch) ui.watch.disconnect();
      if (ui.root && ui.root.parentNode) ui.root.parentNode.removeChild(ui.root);
    }

    function wireEvents() {
      var root = ui.root;
      ui.q.addEventListener('input', renderResults);
      ui.q.addEventListener('focus', function () { if (ui.q.value.trim() && ui.results.hidden) renderResults(); });
      ui.q.addEventListener('keydown', function (e) {
        if (e.key === 'ArrowDown') { e.preventDefault(); select(sel + 1); }
        else if (e.key === 'ArrowUp') { e.preventDefault(); select(sel - 1); }
        else if (e.key === 'Enter') { e.preventDefault(); if (shown[sel]) choose(shown[sel]); }
        else if (e.key === 'Escape') {
          e.stopPropagation();
          if (!ui.results.hidden) closeResults(); else if (ui.q.value) ui.q.value = ''; else { root.classList.remove('dx-searching'); measure(); }
        }
      });
      root.addEventListener('keydown', function (e) {
        if (e.key === '/' && !e.ctrlKey && !e.metaKey && !e.altKey && e.target.tagName !== 'INPUT' && e.target.tagName !== 'TEXTAREA') { e.preventDefault(); root.classList.add('dx-searching'); ui.q.focus(); }
        else if (e.key === 'Escape' && !ui.card.hidden) { e.stopPropagation(); closeCard(); }
      });
      ui.view.addEventListener('scroll', followTerm, { passive: true });
      doc.addEventListener('pointerdown', onOutsidePointer, true);
      // a pointer that can hover opens a card after a short rest; a tap opens it on touch. The card holds buttons, so it stays while the pointer is on it.
      root.addEventListener('mouseover', function (e) {
        win.clearTimeout(cardTimer);
        var t = termAt(e.target);
        if (t && t !== cardFor && win.matchMedia && win.matchMedia('(hover: hover)').matches) cardTimer = win.setTimeout(function () { openCard(t); }, 140);
      });
      root.addEventListener('mouseout', function (e) {
        win.clearTimeout(cardTimer);
        if (ui.card.hidden || phone() || !(termAt(e.target) || ui.card.contains(e.target))) return;
        var to = e.relatedTarget;
        if (to && (ui.card.contains(to) || termAt(to) === cardFor)) return;
        cardTimer = win.setTimeout(closeCard, 260);
      });
      root.addEventListener('click', function (e) {
        var t = termAt(e.target);
        if (t) { e.preventDefault(); if (t === cardFor && !ui.card.hidden) closeCard(); else openCard(t); }
      });
      if (win.ResizeObserver) { ui.watch = new win.ResizeObserver(measure); ui.watch.observe(root); } else win.addEventListener('resize', measure);
    }

    try {
      build();
      var start = o.place || {};
      if (start.group && m.groupByName[start.group]) state.group = start.group;
      if (start.page && pageBy[start.page]) state.page = start.page;
      show(start.tab && TABS.some(function (t) { return t[0] === start.tab; }) ? start.tab : 'start');
    } catch (e) { destroy(); throw e; }
    return { open: open, show: show, root: ui.root, model: m,
      state: function () { return { tab: state.tab, group: state.group, page: state.page }; },
      search: function (q) { ui.root.classList.add('dx-searching'); ui.q.value = q; renderResults(); },
      focusSearch: function () { ui.root.classList.add('dx-searching'); ui.q.focus(); } };
  }

  EP.DocsUI = { create: create, pure: Pure };
})();
