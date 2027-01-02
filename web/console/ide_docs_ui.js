/* EP.DocsUI (lazy): the Docs panel's interface: Start, Reference, Guide and Keys tabs, search, colour-coded code and cards on terms.
 * Everything is built from data the page already has: the natives tables in editor.js, the embedded guide (EP.DOCS, parsed by EP.Md)
 * and the lexer's word lists. Document text reaches the DOM only through textContent and createTextNode, and through the one
 * escaped-lexer sink inside ide_md.js; no element gets a link target and nothing here changes the address or fetches anything.
 * The first half is pure (no DOM) so docs_ui_test can run it: model, searchIndex, search, inlineSpans, card. */
(function () {
  'use strict';
  var EP = (window.EP = window.EP || {});

  var GROUP_ORDER = ['Screen', 'Sprites', 'Depth', 'Text', 'Input', 'Sound', 'Scoreboard', 'Blocks', 'Other'];
  var GROUP_COLOUR = { Screen: 15, Sprites: 12, Depth: 4, Text: 7, Input: 10, Sound: 11, Scoreboard: 13, Blocks: 14, Other: 6, Math: 5 };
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
    var blocks = emberBlocks(home), shownAlready = [];
    groups.forEach(function (g) {
      if (g.headId) g.tip = tipOf(sectionBlocks(home, g.headId), md);
      var names = g.items.map(function (n) { return n.name; }), best = null, bestIn = false;
      blocks.forEach(function (e) {
        if (e.block.text.split('\n').length > MAX_EXAMPLE_LINES || !callsAny(e.block.text, names) || shownAlready.indexOf(e.block) >= 0) return;
        var inside = !!g.headId && e.h3 === g.headId;
        if (!best || (inside && !bestIn) || (inside === bestIn && e.block.text.length < best.text.length)) { best = e.block; bestIn = inside; }
      });
      g.example = best;
      if (best) shownAlready.push(best);
    });
    return { nat: nat, byName: byName, groups: groups, groupByName: gBy, ast: ast, title: title, data: data, md: md, topics: data.topics || {} };
  }

  // Can this example go into a cart at the caret? Not a whole cart (it brings its own entry points), and every call is a native or something the example defines.
  // A name the example assigns to (at the start of a statement) without declaring it: it would need a variable of the cart.
  function assignsUndeclared(bare) {
    var declared = Object.create(null), hit, re = /\b(?:let|mut|const|global|auto|constexpr)\s+(?:mut\s+)?([A-Za-z_]\w*)|\bfor\s*\(\s*([A-Za-z_]\w*)|\b([A-Za-z_]\w*)\s*:(?!:)/g;
    while ((hit = re.exec(bare))) declared[hit[1] || hit[2] || hit[3]] = true;
    var assign = /(?:^|[;{}])\s*([A-Za-z_]\w*)(?:\s*(?:\[[^\]]*\]|\.\w+))*\s*(?:[-+*\/%&|^]|<<|>>)?=(?!=)/g;
    while ((hit = assign.exec(bare))) if (!declared[hit[1]]) return true;
    return false;
  }
  function insertable(m, lex, text) {
    var masked = maskCode(text);
    if (/@(?:entry|on_tick|on_reload|event)\b/.test(masked)) return false;
    if (/\.\.\.|\brettype\b|\bparam2?\b|:\s*type\b|\bname\s*\(/.test(masked)) return false;   // a grammar schematic, not code
    if (/compile error|\btraps?\b/i.test(text) || assignsUndeclared(masked)) return false;     // an example that says it fails, or needs a variable the reader has to have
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
  // Examples that no cart compiles (sized integers, string, @obf_keyed, a declaration with a statement after it): keyed by exampleKey of the
  // text. docs_examples_test.cjs compiles every example in a fixture cart and fails, printing the list, when this one differs.
  var NOT_IN_A_CART = [
    '6b80f4ed', '7c6abdd3', 'a06ec159', 'a2c058da', 'a5cd9ad8', 'b1b78121', 'b1febd9c', 'b77c15ba', 'be6501ff', 'c909c5f3', 'ef59bea7']
  function exampleKey(text) {              // 32-bit FNV-1a of the trimmed text, in hex
    var h = 0x811c9dc5, t = text.trim();
    for (var i = 0; i < t.length; i++) h = Math.imul(h ^ t.charCodeAt(i), 0x01000193) >>> 0;
    return ('0000000' + h.toString(16)).slice(-8);
  }
  // the id of the example (web/console/examples/index.json) that a guide's `console/examples/...` names, or '' for any other text
  function exampleIdOf(text) {
    var x = /^console\/examples\/(shaders\/)?(?:lagoon\/)?([a-z0-9_]+)(\.ember)?$/.exec(String(text || ''));
    if (!x || (!x[3] && !(x[2] === 'voxel' && !x[1]))) return '';
    return (x[1] ? 'shader_' : '') + x[2];
  }
  function offersInsert(m, lex, text) { return insertable(m, lex, text) && NOT_IN_A_CART.indexOf(exampleKey(text)) < 0; }
  // the call a native inserts: its name and parameter names, no types, no semicolon
  function nativeTemplate(n) {
    var m = /\(([^)]*)\)/.exec(n.sig), names = !m ? [] : m[1].split(',').map(function (p) { return p.split(':')[0].trim(); }).filter(Boolean);
    return n.name + '(' + names.join(', ') + ')';
  }

  // the same call with a value of the right type for every parameter, so that it compiles where the template's names do not
  var PROBE_CALLS = { sprite: 'sprite(r"""\n..\n..\n""", 1)', zsprite: 'zsprite(r"""\n0\n""", 1)', backlight: 'backlight(50)', light: 'light(-1)', music: 'music("tune a\\nchords 0")' };
  function nativeProbe(n) {
    if (PROBE_CALLS[n.name]) return PROBE_CALLS[n.name];
    var m = /\(([^)]*)\)/.exec(n.sig), params = !m ? [] : m[1].split(',').map(function (p) { return p.split(':')[1] || ''; }).filter(Boolean);
    return n.name + '(' + params.map(function (t) { t = t.trim(); return t === 'u8[]' ? '"x"' : /^f(32|64)$/.test(t) ? '1.5' : '1'; }).join(', ') + ')';
  }

  // ---- where an insert goes ------------------------------------------------------------------------------------
  var INDENT_UNIT = '    ', DECLARATION_START = /^\s*(?:\/\/[^\n]*\n\s*)*(?:@\w+(?:\([^)\n]*\))?\s+(?:\/\/[^\n]*\n\s*)*)*(?:fn|struct|enum|global|const)\b/;   // annotations with or without (n), and a comment behind them
  function maskCode(code) {                // comments and strings blanked, every offset and line break kept
    var sc = scanOf(code);
    if (sc.mask == null) {
      var out = '', from = 0;
      for (var k = 0; k < sc.spans.length; k += 3) { out += code.slice(from, sc.spans[k]) + code.slice(sc.spans[k], sc.spans[k + 1]).replace(/[^\n]/g, ' '); from = sc.spans[k + 1]; }
      sc.mask = out + code.slice(from);
    }
    return sc.mask;
  }
  // what is read from a masked text more than once: the braces and brackets open before each offset, the indent step, the @on_tick body, the names
  var recentMasked = [];
  function derived(masked) {
    for (var i = 0; i < recentMasked.length; i++) if (recentMasked[i].masked === masked) return recentMasked[i];
    recentMasked.unshift({ masked: masked, braces: null, brackets: null, unit: null, tick: undefined, names: null });
    recentMasked.length = Math.min(recentMasked.length, 3);
    return recentMasked[0];
  }
  function prefixCounts(masked, up, down) {   // counts[i]: the characters of `up` minus those of `down` before offset i
    var counts = new Int32Array(masked.length + 1), n = 0;
    for (var i = 0; i < masked.length; i++) { var c = masked.charAt(i); if (up.indexOf(c) >= 0) n++; else if (down.indexOf(c) >= 0) n--; counts[i + 1] = n; }
    return counts;
  }
  function bracketsBefore(masked, at) {
    var d = derived(masked);
    if (!d.brackets) d.brackets = prefixCounts(masked, '([', ')]');
    return d.brackets[Math.min(at, masked.length)];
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
    var d = derived(maskCode(code));
    if (d.tick === undefined) d.tick = findTickBody(code);
    return d.tick;
  }
  function findTickBody(code) {
    var bare = maskCode(code), head = /@on_tick\s+fn\s+\w+\s*\([^)]*\)\s*(?:->\s*\w+\s*)?\{/.exec(bare);
    if (!head) return null;
    var open = head.index + head[0].length;
    for (var i = open, depth = 1; i < bare.length; i++) {
      if (bare[i] === '{') depth++;
      else if (bare[i] === '}' && --depth === 0) return { open: open, close: i, fnIndent: indentOf(code.slice(lineBounds(code, head.index).start)) };
    }
    return null;
  }
  function depthAt(masked, at) {           // how many braces are open at offset `at` of masked code
    var d = derived(masked);
    if (!d.braces) d.braces = prefixCounts(masked, '{', '}');
    return d.braces[Math.min(at, masked.length)];
  }
  function openHeaders(masked, at) {       // the text before each brace still open at `at`, outermost first
    var stack = [], from = 0;
    for (var i = 0; i < at; i++) {
      var c = masked.charAt(i);
      if (c === '{') { stack.push(masked.slice(from, i).trim()); from = i + 1; }
      else if (c === '}') { stack.pop(); from = i + 1; }
      else if (c === ';') from = i + 1;
    }
    return stack;
  }
  function spanEndAt(code, at) {           // the end of the string or comment that holds offset `at`, else `at`
    var span = spanAt(scanOf(code), at);
    return span ? span.end : at;
  }
  function statementEnd(masked, at) {      // the end of the line where the statement holding `at` stops: calls and brackets closed, no operator left hanging or leading the next line
    var b = lineBounds(masked, at), open = bracketsBefore(masked, b.end);
    function goesOn() {
      var next = b.end < masked.length && lineBounds(masked, b.end + 1);
      return open > 0 || HANGING_END.test(masked.slice(b.start, b.end)) || (next && LEADING_OPERATOR.test(masked.slice(next.start, next.end)));
    }
    while (b.end < masked.length && goesOn()) {
      b = lineBounds(masked, b.end + 1);
      open = bracketsBefore(masked, b.end);
    }
    return b.end;
  }
  function statementStart(masked, at) {   // the first line of the statement that holds `at`: no call or bracket still open, no operator left hanging above
    var b = lineBounds(masked, at);
    while (b.start > 0) {
      var open = bracketsBefore(masked, b.start);
      var above = open > 0 ? lineBounds(masked, b.start - 1) : codeLineAbove(masked, b);
      if (!above || (open <= 0 && !HANGING_END.test(masked.slice(above.start, above.end)) && !LEADING_OPERATOR.test(masked.slice(b.start, b.end)))) break;
      b = above;
    }
    return b;
  }
  var HANGING_END = /[-+*\/%&|=.]\s*$/, OPERATOR_LEAD = '\\|\\||&&|<<|>>|[<>]=?|[=!]=|\\?|:|\\.|[+*\\/%&|^]', LEADING_OPERATOR = new RegExp('^\\s*(?:' + OPERATOR_LEAD + ')');
  var LEAD_LINE = /^\s*(?:\/\/|@\w+(?:\([^)]*\))?\s*$)/, DECLARATION_LINE = /^\s*(?:@\w+(?:\([^)]*\))?\s+)?(?:fn|struct|enum|global|const|constexpr|static_assert|namespace|priv)\b/;
  function lineAbove(code, b) { return b.start > 0 ? lineBounds(code, b.start - 1) : null; }
  function leadStart(code, b) {            // where the comment and annotation lines directly above line b begin (b itself when none)
    for (var p = lineAbove(code, b); p && LEAD_LINE.test(code.slice(p.start, p.end)); p = lineAbove(code, b)) b = p;
    return b.start;
  }
  function leadEnd(code, b) {              // the last line of the run of comment and annotation lines that starts at b
    for (var n = b.end < code.length ? lineBounds(code, b.end + 1) : null; n && LEAD_LINE.test(code.slice(n.start, n.end)); n = b.end < code.length ? lineBounds(code, b.end + 1) : null) b = n;
    return b;
  }
  function topLevelNames(masked) {         // { name: line } of the functions, structs, enums, globals and consts declared outside every block
    var d = derived(masked);
    if (!d.names) d.names = findTopLevelNames(masked);
    return d.names;
  }
  function findTopLevelNames(masked) {
    var names = Object.create(null), depth = 0;
    masked.split('\n').forEach(function (l, i) {
      var hit = depth === 0 && /^\s*(?:@\w+(?:\([^)]*\))?\s+)?(?:fn|struct|enum|global|const|constexpr)\s+(?:mut\s+)?([A-Za-z_]\w*)/.exec(l);
      if (hit && !(hit[1] in names)) names[hit[1]] = i + 1;
      depth += (l.match(/\{/g) || []).length - (l.match(/\}/g) || []).length;
    });
    return names;
  }
  function indentUnitOf(code, masked) {    // the cart's own step as written: the shortest indent a line gains under a line that ends in '{'
    var d = derived(masked);
    if (d.unit === null) d.unit = findIndentUnit(masked);
    return d.unit;
  }
  function findIndentUnit(masked) {
    var unit = '', last = null;
    masked.split('\n').forEach(function (l) {
      if (!l.trim()) return;
      var pad = indentOf(l);
      if (last !== null && pad.length > last.length && pad.slice(0, last.length) === last && (!unit || pad.length - last.length < unit.length)) unit = pad.slice(last.length);
      last = /\{\s*$/.test(l) ? pad : null;
    });
    return unit || INDENT_UNIT;
  }
  function blankLineIndent(code, masked, b, unit) {   // a blank line takes the indentation the line above it asks for
    for (var p = lineAbove(code, b); p; p = lineAbove(code, p)) {
      var l = code.slice(p.start, p.end);
      if (l.trim()) return indentOf(l) + (/\{\s*$/.test(masked.slice(p.start, p.end)) ? unit : '');
    }
    return '';
  }
  var JUMP_LINE = /^\s*(?:return|break|continue)\b/, CONTINUES_LINE = new RegExp('^\\s*(?:else\\b|catch\\b|' + OPERATOR_LEAD + ')');
  function codeLineAbove(masked, b) {      // the nearest line above b that holds code (comments and strings are blanked in masked)
    for (var p = lineAbove(masked, b); p; p = lineAbove(masked, p)) if (masked.slice(p.start, p.end).trim()) return p;
    return null;
  }
  function jumpStatement(masked, b, to) {  // the line where the return, break or continue statement that ends line b begins, else null; to: where the code on b stops
    var s = b && statementStart(masked, b.start);
    if (!s) return null;
    var text = s.start === b.start ? masked.slice(s.start, to === undefined ? s.end : to).replace(/;?\s*$/, '') : masked.slice(s.start, s.end);
    return JUMP_LINE.test(text.slice(Math.max(text.lastIndexOf(';'), text.lastIndexOf('{'), text.lastIndexOf('}')) + 1)) ? s : null;
  }
  function chainEnd(masked, b) {           // line b, or the last line of the else branch, block under a header or expression continuation that follows it
    for (;;) {
      var n = b.end < masked.length ? lineBounds(masked, b.end + 1) : null;
      while (n && !masked.slice(n.start, n.end).trim() && n.end < masked.length) n = lineBounds(masked, n.end + 1);
      var dangling = n && /^\s*\{/.test(masked.slice(n.start, n.end)) && /(?:\belse|\))\s*$/.test(masked.slice(b.start, b.end));   // a header whose brace is on the next line
      if (!n || !(dangling || CONTINUES_LINE.test(masked.slice(n.start, n.end)))) return b;
      var e = lineBounds(masked, statementEnd(masked, n.start)), open = depthAt(masked, e.end) - depthAt(masked, n.start), reopens = false;
      for (var i = e.end; (open > 0 || reopens) && i < masked.length; i++) {
        var c = masked.charAt(i);
        if (c === '{') { open++; reopens = false; }
        else if (c === '}' && --open === 0) {
          var closer = lineBounds(masked, i);
          reopens = masked.slice(i + 1, closer.end).indexOf('{') >= 0;   // "} else {" closes one branch and opens the next
          if (!reopens) e = closer;
        }
      }
      b = e;
    }
  }
  function oneLineFunction(masked, at) {  // { open, close } of the function that a line holds whole (header and braces) when offset `at` is in it, else null
    var line = lineBounds(masked, at), item = line.start, depth = 0, open = -1;
    if (depthAt(masked, line.start) !== 0) return null;
    for (var i = line.start; i < line.end; i++) {
      var c = masked.charAt(i);
      if (c === '{' && depth++ === 0) open = i;
      else if (c === '}' && --depth === 0) {
        if (at <= i && /\bfn\b/.test(masked.slice(item, open))) return { open: open, close: i };
        item = i + 1;
      }
    }
    return null;
  }
  function bodyStatements(masked, open, close) {   // [{ start, end, jump }] of the statements at the top of the body between braces `open` and `close`
    var out = [], from = -1, depth = 0, parens = 0;
    function finish(end) { if (from >= 0) out.push({ start: from, end: end, jump: JUMP_LINE.test(masked.slice(from, end)) }); from = -1; }
    for (var i = open + 1; i < close; i++) {
      var c = masked.charAt(i);
      if (from < 0 && /\S/.test(c) && c !== ';') from = i;
      if (c === '(' || c === '[') parens++;
      else if (c === ')' || c === ']') parens--;
      else if (c === '{') depth++;
      else if (c === '}' && --depth === 0 && !/^\s*(?:else\b|catch\b|[;),.\]])/.test(masked.slice(i + 1, close))) finish(i + 1);
      else if (c === ';' && depth === 0 && parens === 0) finish(i + 1);
    }
    if (from >= 0) finish(from + masked.slice(from, close).replace(/\s+$/, '').length);
    return out;
  }
  // ---- the cart as the compiler's lexer reads it ---------------------------------------------------------------------------------
  // scanCode follows src/lexer.cpp tokenize(): the same comments, strings, raw strings and f-strings, the same token starts (an r""" or f" only
  // where a token begins, numbers with their suffixes), no char literals ('\'' is a lex error there too).
  var LINE_COMMENT = 1, BLOCK_COMMENT = 2, STRING = 3, RAW_STRING = 4, F_STRING = 5;
  function isWordChar(c) { return (c >= 48 && c <= 57) || (c >= 65 && c <= 90) || (c >= 97 && c <= 122) || c === 95; }
  function isDigit(c) { return c >= 48 && c <= 57; }
  function isHexDigit(c) { return isDigit(c) || (c >= 65 && c <= 70) || (c >= 97 && c <= 102); }
  var PUNCT = '(){}[],;:?~.-+*/%=!<>&|^@';
  // scanCode(code) -> { kind: Uint8Array (0 for code), spans: [start, end, kind, ...], open, close, parent (one entry per '{' in code),
  //   lexError: the first error, unclosed: the first comment or string that runs to the end, unclosedBrace: the outermost '{' (index) that never closes, else -1,
  //   strayClose: the offset of the first '}' that closes nothing, else -1, badBracket: the offset of the first ( or [ that a closing bracket or a brace passes unclosed, else -1 }
  function scanCode(code) {
    var n = code.length, kind = new Uint8Array(n), spans = [], open = [], close = [], parent = [], stack = [], strayClose = -1, badBracket = -1, round = [], roundAtOpen = [], roundOpen = [], roundClose = [], roundParent = [], lexError = null, unclosed = null, i = 0, j, e, c;
    function fail(at, what, toEnd) {
      if (!lexError) lexError = { at: at, what: what };
      if (toEnd && !unclosed) unclosed = { at: at, what: what };
    }
    function span(a, b, k) { spans.push(a, b, k); kind.fill(k, a, b); }
    while (i < n) {
      c = code.charCodeAt(i);
      if (c === 32 || c === 9 || c === 13 || c === 10) { i++; continue; }
      if (c === 47 && code.charCodeAt(i + 1) === 47) { e = code.indexOf('\n', i); if (e < 0) e = n; span(i, e, LINE_COMMENT); i = e; continue; }
      if (c === 47 && code.charCodeAt(i + 1) === 42) {
        e = code.indexOf('*/', i + 2);
        if (e < 0) { fail(i, 'comment', true); span(i, n, BLOCK_COMMENT); break; }
        span(i, e + 2, BLOCK_COMMENT); i = e + 2; continue;
      }
      if (c === 102 && code.charCodeAt(i + 1) === 34) {
        var depth = 0, done = false;
        for (j = i + 2; j < n && !done;) {
          var ch = code.charCodeAt(j);
          if (depth === 0 && ch === 34) { done = true; break; }
          if (depth === 0 && (ch === 123 || ch === 125) && code.charCodeAt(j + 1) === ch) { j += 2; continue; }
          if (depth > 0 && ch === 34) {
            for (j++; j < n && code.charCodeAt(j) !== 34;) j += code.charCodeAt(j) === 92 && j + 1 < n ? 2 : 1;
            j++; continue;
          }
          if (ch === 123) depth++; else if (ch === 125 && depth > 0) depth--;
          j++;
        }
        if (!done) { fail(i, 'f-string', true); span(i, n, F_STRING); break; }
        span(i, j + 1, F_STRING); i = j + 1; continue;
      }
      if (c === 114 && i + 3 < n && code.charCodeAt(i + 1) === 34 && code.charCodeAt(i + 2) === 34 && code.charCodeAt(i + 3) === 34) {
        e = code.indexOf('"""', i + 4);
        if (e < 0) { fail(i, 'raw string', true); span(i, n, RAW_STRING); break; }
        span(i, e + 3, RAW_STRING); i = e + 3; continue;
      }
      if (isWordChar(c) && !isDigit(c)) { for (i++; i < n && isWordChar(code.charCodeAt(i)); i++); continue; }
      if (isDigit(c)) {
        if (c === 48 && (code.charCodeAt(i + 1) | 32) === 120) {
          for (i += 2; i < n && isHexDigit(code.charCodeAt(i)); i++);
          if (i < n && isWordChar(code.charCodeAt(i))) { fail(i, 'number'); for (; i < n && isWordChar(code.charCodeAt(i)); i++); }
          continue;
        }
        var isFloat = false;
        for (; i < n && isDigit(code.charCodeAt(i)); i++);
        if (code.charCodeAt(i) === 46 && code.charCodeAt(i + 1) !== 46) { isFloat = true; for (i++; i < n && isDigit(code.charCodeAt(i)); i++); }
        if (!isFloat && (code.charCodeAt(i) | 32) === 101) {
          j = i + 1; if (code.charCodeAt(j) === 43 || code.charCodeAt(j) === 45) j++;
          if (isDigit(code.charCodeAt(j))) { isFloat = true; for (i = j; i < n && isDigit(code.charCodeAt(i)); i++); }
        }
        if (!isFloat && (code.charCodeAt(i) === 117 || code.charCodeAt(i) === 105)) { fail(i, 'number'); for (; i < n && isWordChar(code.charCodeAt(i)); i++); continue; }
        if ((code.charCodeAt(i) | 32) === 102) i++;
        continue;
      }
      if (c === 34) {
        for (j = i + 1; j < n && code.charCodeAt(j) !== 34 && code.charCodeAt(j) !== 10;) j += code.charCodeAt(j) === 92 ? 2 : 1;
        if (j >= n) { fail(i, 'string', true); span(i, n, STRING); break; }
        if (code.charCodeAt(j) === 10) { fail(i, 'string'); span(i, j, STRING); i = j; continue; }
        span(i, j + 1, STRING); i = j + 1; continue;
      }
      if (c === 40 || c === 91) { roundParent.push(round.length ? round[round.length - 1] : -1); round.push(roundOpen.length); roundOpen.push(i); roundClose.push(n); }
      else if (c === 41 || c === 93) { if (round.length > (roundAtOpen.length ? roundAtOpen[roundAtOpen.length - 1] : 0)) roundClose[round.pop()] = i; else if (badBracket < 0) badBracket = i; }
      else if (c === 123) { parent.push(stack.length ? stack[stack.length - 1] : -1); stack.push(open.length); open.push(i); close.push(n); roundAtOpen.push(round.length); }
      else if (c === 125) {
        if (stack.length) {
          close[stack.pop()] = i;
          var base = roundAtOpen.pop();
          if (round.length > base && badBracket < 0) badBracket = roundOpen[round[base]];
          round.length = base;
        } else if (strayClose < 0) strayClose = i;
      }
      else if (PUNCT.indexOf(code.charAt(i)) < 0) fail(i, 'character');
      i++;
    }
    if (round.length && badBracket < 0) badBracket = roundOpen[round[0]];
    return { code: code, kind: kind, spans: spans, open: open, close: close, parent: parent, lexError: lexError, unclosed: unclosed, unclosedBrace: stack.length ? stack[0] : -1, strayClose: strayClose, badBracket: badBracket, roundOpen: roundOpen, roundClose: roundClose, roundParent: roundParent, headers: [] };
  }
  function spanAt(sc, x) {                  // the span strictly around offset x: { start, end, kind }, else null
    var lo = 0, hi = sc.spans.length / 3 - 1, k = -1;
    while (lo <= hi) { var mid = (lo + hi) >> 1; if (sc.spans[mid * 3] < x) { k = mid; lo = mid + 1; } else hi = mid - 1; }
    return k >= 0 && x < sc.spans[k * 3 + 1] ? { start: sc.spans[k * 3], end: sc.spans[k * 3 + 1], kind: sc.spans[k * 3 + 2] } : null;
  }
  function braceAround(sc, x) {             // the innermost '{' (index) whose body holds offset x: open < x <= close, else -1
    var lo = 0, hi = sc.open.length - 1, b = -1;
    while (lo <= hi) { var mid = (lo + hi) >> 1; if (sc.open[mid] < x) { b = mid; lo = mid + 1; } else hi = mid - 1; }
    while (b >= 0 && sc.close[b] < x) b = sc.parent[b];
    return b;
  }
  function codeText(sc, a, b) { var s = ''; for (var i = a; i < b; i++) s += sc.kind[i] ? (sc.code.charAt(i) === '\n' ? '\n' : ' ') : sc.code.charAt(i); return s; }
  var BLOCK_KINDS = [['fn', /\bfn\s+[A-Za-z_]\w*\s*\(/], ['lambda', /\bfn\s*(?:\[\]\s*)?\(\)(?:\s*->[^=;]*)?$/], ['ctl', /^(?:else\s+)?if\b|^else$|^while\b|^for\b|^do$|^try$|^catch\b/], ['arm', /=>$/],
    ['case', /^(?:case\b[\s\S]*|default\s*):$/], ['match', /\bmatch\b/], ['switch', /^switch\b/], ['decl', /^(?:@\w+(?:\([^)]*\))?\s+)*(?:priv\s+)?(?:struct|enum|namespace)\b/], ['block', /^$/]];
  var STATEMENT_BLOCKS = { fn: true, lambda: true, ctl: true, arm: true, case: true, block: true };
  function withoutBracketContents(text) {   // the inside of every balanced () and [] dropped, so a call, a capture list or a condition cannot pose as the header
    var out = [], opens = [];
    for (var i = 0; i < text.length; i++) {
      var c = text.charAt(i);
      if (c === '(' || c === '[') opens.push(out.length);
      else if ((c === ')' || c === ']') && opens.length) out.length = opens.pop() + 1;
      out.push(c);
    }
    return out.join('');
  }
  function headerOf(sc, b) {                // { text, start, kind } of brace b: the code before it back to a ';', '{' or '}' outside brackets
    if (sc.headers[b]) return sc.headers[b];
    var j = sc.open[b] - 1, depth = 0, code = sc.code;
    for (; j >= 0; j--) {
      if (sc.kind[j]) continue;
      var c = code.charAt(j);
      if (c === ')' || c === ']') depth++;
      else if ((c === '(' || c === '[') && depth > 0) depth--;
      else if (depth === 0 && (c === ';' || c === '{' || c === '}')) break;
    }
    var text = codeText(sc, j + 1, sc.open[b]).trim().replace(/^,\s*/, ''), kind = 'expr';
    var shape = withoutBracketContents(text);
    for (var k = 0; k < BLOCK_KINDS.length; k++) if (BLOCK_KINDS[k][1].test(shape)) { kind = BLOCK_KINDS[k][0]; break; }
    return (sc.headers[b] = { text: text, start: j + 1, kind: kind });
  }
  function functionAround(sc, x) {          // the innermost function, named or a lambda, (brace index) whose body holds x, else -1
    for (var b = braceAround(sc, x); b >= 0; b = sc.parent[b]) if (/^(?:fn|lambda)$/.test(headerOf(sc, b).kind)) return b;
    return -1;
  }
  function headerFunctionAt(sc, x) {        // the named function (brace index) whose header holds x: its annotations, fn line, parameters, return type and the comments before its '{', else -1
    var lo = 0, hi = sc.open.length;
    while (lo < hi) { var mid = (lo + hi) >> 1; if (sc.open[mid] < x) lo = mid + 1; else hi = mid; }
    if (lo >= sc.open.length || headerOf(sc, lo).kind !== 'fn') return -1;
    var head = codeAfter(sc, headerOf(sc, lo).start), lineStart = lineBounds(sc.code, head).start;
    return x >= (/^[ \t]*$/.test(sc.code.slice(lineStart, head)) ? lineStart : head) ? lo : -1;
  }
  function codeBefore(sc, x) { for (var i = x - 1; i >= 0; i--) if (!sc.kind[i] && !/\s/.test(sc.code.charAt(i))) return i; return -1; }
  function codeAfter(sc, x) { for (var i = x; i < sc.code.length; i++) if (!sc.kind[i] && !/\s/.test(sc.code.charAt(i))) return i; return -1; }
  // the statements at the top of block b: [{ start, end, jump }], a compound statement ending at its '}' unless an else or catch follows
  function statementsIn(sc, b) {
    var code = sc.code, out = [], cur = -1, depth = 0, i, end = sc.close[b];
    for (i = sc.open[b] + 1; i < end; i++) {
      if (sc.kind[i]) continue;
      var c = code.charAt(i);
      if (/\s/.test(c)) continue;
      if (cur < 0) cur = i;
      if (c === '(' || c === '[') depth++;
      else if (c === ')' || c === ']') depth--;
      else if (c === '{' && depth === 0) {
        var inner = braceAround(sc, i + 1), head = codeText(sc, cur, i).trim();
        i = sc.close[inner];
        if (/^(?:if|else|while|for|match|switch|try|catch)\b/.test(head) || head === '' || /^(?:case\b[\s\S]*|default\s*):$/.test(head)) {
          var next = codeAfter(sc, i + 1), word = next >= 0 ? /^[A-Za-z_]\w*/.exec(code.slice(next, next + 8)) : null;
          if (!(word && (word[0] === 'else' || word[0] === 'catch'))) { out.push({ start: cur, end: i + 1 }); cur = -1; }
        }
      }
      else if (c === ';' && depth === 0) { out.push({ start: cur, end: i + 1 }); cur = -1; }
    }
    if (cur >= 0) out.push({ start: cur, end: end, open: true });
    out.forEach(function (s) { s.jump = /^(?:return|break|continue)\b/.test(code.slice(s.start, s.end)); });
    return out;
  }
  function lineOf(code, x) { return code.lastIndexOf('\n', x - 1); }
  // where a statement from caret point `at` may go: { fn: the function, named or a lambda, whose body holds it (a brace index or -1), attached: the caret sits on
  // a function's header or on a line where a function closes before it, tick: the @on_tick function (a brace index or -1) when the caret sits between top-level items }
  function caretPlaces(sc, at) {
    var out = { fn: functionAround(sc, at), attached: false, tick: -1 }, line = lineOf(sc.code, at), b;
    if (out.fn >= 0 || braceAround(sc, at) >= 0) return out;
    out.attached = headerFunctionAt(sc, at) >= 0;
    for (b = 0; b < sc.open.length; b++) {
      if (sc.close[b] < at && sc.close[b] > line && headerOf(sc, b).kind === 'fn') out.attached = true;
      if (sc.parent[b] < 0 && out.tick < 0 && headerOf(sc, b).kind === 'fn' && /@on_tick\b/.test(headerOf(sc, b).text)) out.tick = b;
    }
    return out;
  }
  function roundAround(sc, x) {             // the innermost ( or [ (index) whose contents hold offset x: open < x <= close, else -1
    var lo = 0, hi = sc.roundOpen.length - 1, r = -1;
    while (lo <= hi) { var mid = (lo + hi) >> 1; if (sc.roundOpen[mid] < x) { r = mid; lo = mid + 1; } else hi = mid - 1; }
    while (r >= 0 && sc.roundClose[r] < x) r = sc.roundParent[r];
    return r;
  }
  function inLambdaCall(sc, x) {            // x is inside a ( or [ that holds a lambda, outside the lambda's own body: where the statement of the call ends is not clear
    for (var r = roundAround(sc, x); r >= 0; r = sc.roundParent[r]) {
      var lo = 0, hi = sc.open.length;
      while (lo < hi) { var mid = (lo + hi) >> 1; if (sc.open[mid] < sc.roundOpen[r]) lo = mid + 1; else hi = mid; }
      for (; lo < sc.open.length && sc.open[lo] < sc.roundClose[r]; lo++) if (headerOf(sc, lo).kind === 'lambda') return true;
    }
    return false;
  }
  function inLambda(sc, x) { for (var b = braceAround(sc, x); b >= 0; b = sc.parent[b]) if (headerOf(sc, b).kind === 'lambda') return true; return false; }
  // '' when the plan is sound, else why not: only blank code is replaced, every comment and string reads as before, a statement is at a statement
  // boundary of the caret's function (the @on_tick body from outside every function), a declaration between top-level items
  function misplacement(sc, to, p, isDecl) {
    var code = sc.code, n = code.length, q = p.from, t = p.text, i;
    var caret = spanAt(sc, to), at = caret ? caret.end : to;
    if (sc.unclosed && (at >= sc.unclosed.at || q >= sc.unclosed.at)) return 'unclosed';
    for (i = p.from; i < p.to; i++) if (sc.kind[i] || !/\s/.test(code.charAt(i))) return 'replaces code';
    if (spanAt(sc, q)) return 'inside a comment or string';
    if (q > 0 && sc.kind[q - 1] === LINE_COMMENT && t.charAt(0) !== '\n') return 'joins a line comment';
    if (q > 0 && !/\s/.test(code.charAt(q - 1)) && !/^\s/.test(t)) return 'joins the token before it';
    if (p.to < n && !/\s/.test(code.charAt(p.to)) && !/\s$/.test(t)) return 'joins the token after it';
    var own = scanCode(t), last = own.spans.length - 3;
    if (own.unclosed) return 'the text opens a comment or string it does not close';
    if (last >= 0 && own.spans[last + 1] === t.length && own.spans[last + 2] === LINE_COMMENT && p.to < n && code.charAt(p.to) !== '\n') return 'its last comment swallows code';
    var bq = braceAround(sc, q);
    if (isDecl) {
      if (bq >= 0) return 'a declaration inside braces';
      var before = codeBefore(sc, q), after = codeAfter(sc, p.to);
      if (before >= 0 && !/[;}]/.test(code.charAt(before))) return 'a declaration inside a top-level item';
      if (after >= 0 && !/[A-Za-z_@]/.test(code.charAt(after))) return 'a declaration inside a top-level item';
      return '';
    }
    var fq = functionAround(sc, q);
    if (fq < 0) return 'outside every function';
    if (inLambda(sc, q) || inLambda(sc, at) || inLambdaCall(sc, q) || inLambdaCall(sc, at)) return 'inside a lambda';
    if (!STATEMENT_BLOCKS[headerOf(sc, bq).kind]) return 'inside ' + headerOf(sc, bq).kind + ' braces';
    var all = statementsIn(sc, bq), prev = null;
    for (i = 0; i < all.length; i++) {
      var s = all[i];
      if (s.start < q && (s.open ? q <= s.end : q < s.end) && codeText(sc, s.start, q).trim() && (s.open || codeText(sc, q, s.end).trim())) return 'inside a statement';
      if (s.end <= q) prev = s;
    }
    if (prev && prev.jump) return 'after a return, break or continue';
    var places = caretPlaces(sc, at);
    if (places.fn >= 0) return places.fn === fq ? '' : 'another function';
    return fq === places.tick && !places.attached ? '' : 'another function';
  }
  function braceKinds(code) { var sc = scanOf(code); return sc.open.map(function (o, b) { return headerOf(sc, b).kind; }); }
  function warmScan(code) { scanCode(code); scanOf(code); }
  var recentScans = [];
  function scanOf(code) {                  // the cart and the example text alternate, so two are kept
    for (var i = 0; i < recentScans.length; i++) if (recentScans[i].code === code) return recentScans[i];
    recentScans.unshift(scanCode(code));
    recentScans.length = Math.min(recentScans.length, 2);
    return recentScans[0];
  }
  // where the same example fits on its own: a statement in a new function at the end of the cart, a declaration at the end. taken: the text of
  // the whole project, so that the function's name is new. Used to tell an example that fits nowhere from one that does not fit at the caret.
  function planProbe(code, text, what, taken) {
    var body = what === 'example' ? text.replace(/\n$/, '') : text + ';', n = code.length;
    if (DECLARATION_START.test(text)) return { from: n, to: n, text: '\n\n' + body + '\n', declaration: true };
    var name = 'docs_probe', k = 1;
    while (new RegExp('\\b' + name + '\\b').test(taken)) name = 'docs_probe' + (++k);
    return { from: n, to: n, text: '\n\nfn ' + name + '() {\n' + reindent(body, indentUnitOf(code, maskCode(code))) + '\n}\n', declaration: false };
  }
  // planInsert(code, from, to, text, what) -> { from, to, text, select: [a, b] | null, line, declaration } | { error }: replace code[from..to] by text.
  // what: 'colour' goes in as typed; 'example' is a block of statements or declarations; any other word is the native whose call it is.
  // The place is read from the code with strings and comments blanked. A statement goes on a line of its own below the line where the caret's
  // statement ends (a caret in a string or comment counts from its end), with that line's indentation (one more after a '{'), and a native gets its ';'.
  // Where that line closes its function the statement goes above it. A declaration goes outside every function, below the line or, from a
  // function header, an annotation or the comment above one, above that whole group.
  function planInsert(code, from, to, text, what) {
    function plan(f, t, body, mark) {      // mark: where in body the first parameter name sits, or -1
      var sel = null;
      if (mark >= 0) { var name = /^[A-Za-z_][A-Za-z0-9_]*/.exec(body.slice(mark)); if (name) sel = [f + mark, f + mark + name[0].length]; }
      return { from: f, to: t, text: body, select: sel, line: code.slice(0, f).split('\n').length + /^\n*/.exec(body)[0].length, declaration: isDecl };
    }
    function markIn(lead, body) { var k = /\(\s*/.exec(body); return what === 'example' || !k ? -1 : lead.length + k.index + k[0].length; }
    function placeAbove(jump) {                // the statement goes on the line above a return, break or continue, where it can run
      var pad = indentOf(code.slice(jump.start, jump.end));
      return plan(jump.start, jump.start, (what === 'example' ? reindent(body, pad) : pad + body) + '\n', markIn(pad, body));
    }
    function placeInBody(open, close, at, fnIndent) {   // a function whose body shares lines with its header: the statement goes on a line of its own after the caret's statement, or above the first jump up to it
      var all = bodyStatements(masked, open, close), k = -1, jump = -1;
      all.forEach(function (st, i) { if (st.start <= at) k = i; if (st.jump && jump < 0) jump = i; });
      var anchor = k >= 0 ? all[k].end : open + 1;
      if (jump >= 0 && jump <= k) anchor = jump > 0 ? all[jump - 1].end : open + 1;
      var gap = /^\s*/.exec(code.slice(anchor, close))[0].length, pad = fnIndent + unit, last = anchor + gap === close;
      return plan(anchor, anchor + gap, '\n' + (what === 'example' ? reindent(body, pad) : pad + body) + '\n' + (last ? fnIndent : pad), markIn('\n' + pad, body));
    }
    var isDecl, body, masked, unit;
    if (what === 'colour') return plan(from, to, text, -1);
    return guarded();
    function prepare() {
      masked = maskCode(code);
      isDecl = DECLARATION_START.test(text); body = what === 'example' ? text.replace(/\n$/, '') : text + ';';
      unit = indentUnitOf(code, masked);
    }
    function lineNumber(x) { return code.slice(0, x).split('\n').length; }
    function guarded() {
      var out, sc, at, places, why;
      try {
        prepare();
        sc = scanOf(code);
        if (sc.lexError && !(sc.unclosed && sc.unclosed.at === sc.lexError.at)) return { error: 'the game has a syntax error (line ' + lineNumber(sc.lexError.at) + '): fix it, then Insert' };
        if (sc.unclosed) return { error: 'line ' + lineNumber(sc.unclosed.at) + ' opens a ' + sc.unclosed.what + ' that never closes: close it, then Insert' };
        if (sc.unclosedBrace >= 0) return { error: 'the game has a syntax error: a { on or after line ' + lineNumber(sc.open[sc.unclosedBrace]) + ' never closes, fix it, then Insert' };
        if (sc.badBracket >= 0) return { error: 'the game has a syntax error: the bracket on line ' + lineNumber(sc.badBracket) + ' does not pair, fix it, then Insert' };
        if (sc.strayClose >= 0) return { error: 'the game has a syntax error: the } on line ' + lineNumber(sc.strayClose) + ' closes nothing, fix it, then Insert' };
        var caretSpan = spanAt(sc, to); at = caretSpan ? caretSpan.end : to; places = caretPlaces(sc, at);
        if (!isDecl && inLambda(sc, at)) return { error: 'the caret is inside a lambda: put the caret on an empty line inside a named function\'s body' };
        if (!isDecl && inLambdaCall(sc, at)) return { error: 'the caret is in a call that holds a lambda: put the caret on an empty line inside a named function\'s body' };
        if (!isDecl && places.fn < 0 && (places.attached || braceAround(sc, at) >= 0)) return { error: 'the caret is not inside a function body: put the caret on an empty line inside a named function\'s body' };
        out = byRules();
        if (out.error && (isDecl || places.fn < 0 || !/inside a function to insert code/.test(out.error))) return out;
        why = out.error ? 'refused' : misplacement(sc, to, out, isDecl);
        if (!why) return out;
        if (isDecl) return { error: braceAround(sc, at) >= 0 ? 'move the caret outside every function to insert a declaration' : 'move the caret to an empty line between two declarations' };
        var f = places.fn >= 0 ? places.fn : places.tick;
        if (f < 0) return { error: 'put the caret inside a function to insert code' };
        var lineStart = lineBounds(code, at).start, lead = codeAfter(sc, lineStart);
        if (places.fn >= 0 && lead > at && lead < lineBounds(code, at).end) at = lead;      // a caret in the indent counts from the code it stands before
        var blocks = [];
        if (places.fn >= 0) for (var k = braceAround(sc, at); k >= 0 && k !== f; k = sc.parent[k]) if (STATEMENT_BLOCKS[headerOf(sc, k).kind]) { blocks.push(k); break; }
        blocks.push(f);
        for (var i = 0; i < blocks.length; i++) {
          var again = placeAfter(sc, blocks[i], places.fn >= 0 ? at : Infinity), whyAgain = again ? misplacement(sc, to, again, false) : 'no statement';
          if (!whyAgain) return again;
        }
        var where = /\bfn\s+([A-Za-z_]\w*)/.exec(headerOf(sc, f).text)[1] + ' (line ' + lineNumber(codeAfter(sc, headerOf(sc, f).start)) + ')';
        return { error: 'Insert found no safe place in ' + where + ': ' + (lineOf(code, sc.open[f]) === lineOf(code, sc.close[f]) ? 'open its body onto lines, then Insert' : 'put the caret on an empty line in its body') };
      } catch (e) {
        return { error: 'Insert could not check where this goes (' + e.message + ')' };
      }
    }
    // the statement on a line of its own after the statement of block b that holds `from` (and a comment that trails it), or above the first jump up to it
    function placeAfter(sc, b, from) {
      var all = statementsIn(sc, b), open = sc.open[b], close = sc.close[b], k = -1, jump = -1;
      all.forEach(function (st, i) { if (st.start <= from) k = i; if (st.jump && jump < 0) jump = i; });
      var anchor = k >= 0 ? all[k].end : open + 1;
      if (jump >= 0 && jump <= k) anchor = jump > 0 ? all[jump - 1].end : open + 1;
      for (;;) {                             // a comment that starts on the anchor's line stays with its statement
        var j = anchor;
        while (j < close && (code.charAt(j) === ' ' || code.charAt(j) === '\t')) j++;
        if (j >= close || (sc.kind[j] !== LINE_COMMENT && sc.kind[j] !== BLOCK_COMMENT)) break;
        anchor = spanAt(sc, j + 1).end;
      }
      var gap = /^\s*/.exec(code.slice(anchor, close))[0].length, last = anchor + gap === close;
      var first = codeAfter(sc, headerOf(sc, b).start), outer = indentOf(code.slice(lineBounds(code, first).start)), pad = outer + unit;
      return plan(anchor, anchor + gap, '\n' + (what === 'example' ? reindent(body, pad) : pad + body) + '\n' + (last ? outer : pad), markIn('\n' + pad, body));
    }
    function byRules() {
    var caret = spanEndAt(code, to), here = isDecl ? null : oneLineFunction(masked, caret);
    if (here) {
      var inner = caret > here.open ? openHeaders(masked, caret) : [];
      if (/^switch\b/.test(inner[inner.length - 1] || '')) return { error: 'move the caret into a case block or out of the switch' };
      if (/^match\b/.test(inner[inner.length - 1] || '')) return { error: 'move the caret into an arm block or out of the match' };
      if (inner.length > 1) return { error: 'put the caret on a line of its own inside the function' };
      return placeInBody(here.open, here.close, caret > here.open ? caret : -1, indentOf(code.slice(lineBounds(code, caret).start)));
    }
    var b = lineBounds(code, statementEnd(masked, caret)), line = code.slice(b.start, b.end);
    var reopens = !isDecl && lineBounds(code, caret).start === b.start && caret <= b.start + indentOf(line).length && /^\s*\}[^{}]*\{\s*$/.test(masked.slice(b.start, b.end));
    var noCode = !masked.slice(b.start, b.end).trim(), ownJump = noCode ? null : jumpStatement(masked, b);   // a line of comment alone holds no code
    if (!isDecl && !ownJump && !reopens) {
      var chain = chainEnd(masked, b);
      if (chain !== b) {                     // the caret is on or above an if whose else branches follow: the statement goes after them all
        var above = noCode && codeLineAbove(masked, b);
        if (above) caret = above.start;
        b = chain; line = code.slice(b.start, b.end); noCode = false;
      }
    }
    var depthStart = depthAt(masked, b.start), depthEnd = depthAt(masked, b.end);
    if (isDecl) {
      if (depthStart > 0 && depthEnd > 0) return { error: 'move the caret outside every function to insert a declaration' };
      var have = topLevelNames(masked), mine = topLevelNames(maskCode(text)), clash = Object.keys(mine).filter(function (n) { return n in have; })[0];
      if (clash) return { error: 'this game already declares ' + clash + ' (line ' + have[clash] + ')' };
      var out = what === 'example' ? reindent(body, '') : body;
      if (!line.trim()) {
        var over = lineAbove(code, b), gap = over && code.slice(over.start, over.end).trim() ? '\n' : '';
        return plan(b.start, b.end, gap + out, markIn(gap, body));
      }
      var run = leadEnd(code, b), after = run.end < code.length ? lineBounds(code, run.end + 1) : null;
      if (depthEnd > 0 || (LEAD_LINE.test(line) && after && DECLARATION_LINE.test(code.slice(after.start, after.end)))) {
        var at = leadStart(code, b);       // a header, an annotation or a comment that belongs to the declaration below it: go above the group
        return plan(at, at, out + '\n\n', markIn('', body));
      }
      if (LEAD_LINE.test(line)) b = run;
      return plan(b.end, b.end, '\n\n' + out, markIn('\n\n', body));
    }
    if (depthStart === 0 && depthEnd === 0) {
      var tick = tickBody(code);
      if (!tick) return { error: 'put the caret inside a function to insert code' };
      var kept = code.slice(tick.open, tick.close).replace(/\s+$/, ''), end = tick.open + kept.length;
      var prior = kept.indexOf('\n') >= 0 ? code.slice(lineBounds(code, end - 1).start, end) : '', pad = prior.trim() ? indentOf(prior) : tick.fnIndent + unit;
      var codeEnd = tick.open + masked.slice(tick.open, tick.close).replace(/\s+$/, '').length, jump = codeEnd > tick.open && jumpStatement(masked, lineBounds(masked, codeEnd - 1), codeEnd);
      if (jump && jump.start > tick.open) return placeAbove(jump);     // the function ends in a return, even one with a comment after it: the statement goes above
      if (jump) return placeInBody(tick.open, tick.close, Infinity, tick.fnIndent);   // the return shares its line with the function header
      var placed = what === 'example' ? reindent(body, pad) : pad + body, lead = '\n' + placed;
      if (code.slice(end, tick.close).indexOf('\n') >= 0) return plan(end, end, lead, markIn('\n' + pad, body));
      return plan(end, tick.close, lead + '\n' + tick.fnIndent, markIn('\n' + pad, body));
    }
    var closing = reopens || (depthStart > 0 && depthEnd === 0), headers = openHeaders(masked, closing ? b.start : b.end);
    if (!headers.some(function (h) { return /\bfn\b/.test(h); }) || /^(?:struct|enum)\b/.test(headers[headers.length - 1])) return { error: 'put the caret inside a function to insert code' };
    if (/^switch\b/.test(headers[headers.length - 1])) return { error: 'move the caret into a case block or out of the switch' };
    if (/^match\b/.test(headers[headers.length - 1])) return { error: 'move the caret into an arm block or out of the match' };
    if (closing) {                         // the caret's line ends the function: the statement goes above it, one level in
      var last = jumpStatement(masked, codeLineAbove(masked, b));
      if (last) return placeAbove(last);
      var innerPad = indentOf(line) + unit;
      return plan(b.start, b.start, (what === 'example' ? reindent(body, innerPad) : innerPad + body) + '\n', markIn(innerPad, body));
    }
    if (ownJump) return placeAbove(ownJump);
    var first = statementStart(masked, caret);
    if (noCode) { var before = jumpStatement(masked, codeLineAbove(masked, b)); if (before) return placeAbove(before); }
    var indent = line.trim() ? indentOf(code.slice(first.start, first.end)) : blankLineIndent(code, masked, b, unit);
    if (line.trim() && /\{\s*$/.test(masked.slice(b.start, b.end))) indent += unit;
    var stmt = what === 'example' ? reindent(body, indent) : indent + body;
    if (!line.trim()) return plan(b.start, b.end, stmt, markIn(indent, body));
    return plan(b.end, b.end, '\n' + stmt, markIn('\n' + indent, body));
  }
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
  function wordAt(text, word) {            // where `word` stands in text as a whole word, else -1
    var at = text.indexOf(word);
    while (at >= 0) {
      if (!/[A-Za-z0-9_@]/.test(text.charAt(at - 1) || ' ') && !/[A-Za-z0-9_]/.test(text.charAt(at + word.length) || ' ')) return at;
      at = text.indexOf(word, at + 1);
    }
    return -1;
  }
  function codeMentions(spans, word) { return spans.some(function (x) { return x.s === 'code' ? wordAt(x.t, word) >= 0 : !!x.kids && codeMentions(x.kids, word); }); }
  function sliceSpans(md, spans, from) {   // the spans from plain-text offset `from` on; a code span is kept whole
    var out = [], pos = 0;
    spans.forEach(function (x) {
      var len = md.plainText([x]).length;
      if (pos + len > from) {
        if (x.kids) out.push({ s: x.s, kids: sliceSpans(md, x.kids, from - pos) });
        else if (x.s === 'code' || pos >= from) out.push(x);
        else out.push({ s: x.s, t: x.t.slice(from - pos) });
      }
      pos += len;
    });
    return out;
  }
  function fromSentenceOf(md, spans, word) {   // the paragraph, or from the sentence that first names the word when the card's room would end before it
    var text = md.plainText(spans), at = wordAt(text, word), start = 0, re = /[.!?]\s+/g, hit;
    while (at > CARD_MAX - 60 && (hit = re.exec(text)) && hit.index < at) start = hit.index + hit[0].length;
    return start > 0 ? sliceSpans(md, spans, start) : spans;
  }
  // The short passage a card shows for a keyword, annotation or type, from its guide section: the table row that names it, else the first
  // paragraph or list item that names it inside code, else in words (a paragraph that only introduces something with ':' comes last), else the
  // first paragraph when the heading is the word itself. The section's own blocks come first, its sub-sections after; a line of code that uses
  // the word, and the first paragraph, are the last resorts. Cut after a sentence or two.
  var PLAIN_ENGLISH = { 'in': true, as: true, 'do': true };   // words that also turn up in ordinary sentences: only code counts as naming them
  var INTERNAL_NOTE = /\bdocs\/|not documented/;   // notes that point at repository files a cart writer cannot open
  function topicPassage(m, topic, word) {
    var md = m.md, plain = md.plainText, ast = m.ast(topic.path), all = sectionBlocks(ast, topic.id), head = ast.filter(function (b) { return b.id === topic.id; })[0];
    var own = all.slice(0, all.findIndex(function (b) { return b.k === 'h'; }) < 0 ? all.length : all.findIndex(function (b) { return b.k === 'h'; }));
    var example = null, first = null;
    function colon(sp) { return /:\s*$/.test(plain(sp).trim()); }
    function find(blocks, headIsWord) {
      var row = null, form = null, mention = null, codeColon = null, firstOwn = null, aside = null;
      (function walk(list, inQuote) {
        list.forEach(function (b) {
          if (b.k === 'quote') { walk(b.blocks, true); return; }
          if (b.k === 'table') {
            b.rows.forEach(function (r) {
              if (!row && plain(r[0]).trim().replace(/\(.*$/, '') === word) {
                var spans = [];
                r.slice(1).forEach(function (cell, c) {
                  if (!plain(cell).trim() || plain(cell).trim() === 'n/a') return;
                  if (spans.length) spans.push({ s: 'p', t: '. ' });
                  spans.push({ s: 'b', kids: [{ s: 'p', t: plain(b.head[c + 1]) + ': ' }] });
                  spans = spans.concat(cell);
                });
                row = spans;
              } else if (!form && codeMentions(r[0], word)) form = r[0].concat([{ s: 'p', t: ' - ' + r.slice(1).map(plain).filter(Boolean).join(', ') }]);
            });
          } else if (b.k === 'code') {
            if (!example) b.text.split('\n').forEach(function (l) { if (!example && wordAt(l, word) >= 0 && l.replace(word, '').replace(/[\s:;{}()]/g, '')) example = [{ s: 'p', t: 'Example: ' }, { s: 'code', t: l.trim() }]; });
          } else {
            (b.k === 'p' ? [b.spans] : b.k === 'ul' || b.k === 'ol' ? b.items.map(function (it) { return it.spans; }) : []).forEach(function (sp) {
              if (INTERNAL_NOTE.test(plain(sp))) return;
              if (inQuote) { aside = aside || (!colon(sp) && wordAt(plain(sp), word) >= 0 ? sp : null); return; }
              if (!first && !colon(sp)) first = sp;
              if (!firstOwn && !colon(sp)) firstOwn = sp;
              if (colon(sp)) { if (codeMentions(sp, word)) codeColon = codeColon || sp; }
              else if (codeMentions(sp, word) || (!PLAIN_ENGLISH[word] && wordAt(plain(sp), word) >= 0)) mention = mention || sp;
            });
          }
        });
      })(blocks, false);
      var named = headIsWord && head && head.text.replace(/`/g, '').trim() === word ? firstOwn : null, pick = mention || codeColon || named || aside;
      return row || (form && cutSpans(form)) || (pick && cutSpans(fromSentenceOf(md, pick, word))) || null;
    }
    return find(own, true) || find(all, false) || example || (first && cutSpans(first)) || null;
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
    model: model, nativeTemplate: nativeTemplate, nativeProbe: nativeProbe, exampleIdOf: exampleIdOf, planInsert: planInsert, planProbe: planProbe, braceDepth: braceDepth, insertable: insertable, offersInsert: offersInsert, exampleKey: exampleKey, notInACart: NOT_IN_A_CART, inlineSpans: inlineSpans, readsAsEmber: readsAsEmber, card: card, termKind: termKind, topicTarget: topicTarget,
    searchIndex: searchIndex, search: search, guideSections: guideSections, pageOrder: pageOrder, outline: outline, sectionBlocks: sectionBlocks,
    GROUP_ORDER: GROUP_ORDER, GROUP_COLOUR: GROUP_COLOUR, snippet: snippet,
    maskCode: maskCode, scanCode: scanCode, misplacement: misplacement, braceKinds: braceKinds, warmScan: warmScan
  };

  // ---- DOM ---------------------------------------------------------------------------------------------------
  // create(host, o) -> { open(target), show(tab), state(), search(q), focusSearch(), root, model }
  //   o: { doc, md, lex, data, natives, math, palette() -> { rgba, names }, keysSource (the Keys table), keysNote, insert(text, what),
  //        errors() -> how many errors the cart has now, copy(text, codeEl), log(message), place: { tab, group, page } (where it opens), remember(place) }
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
      if (o.openExample && exampleIdOf(text)) code.setAttribute('data-example', exampleIdOf(text));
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
      var rendered = md.render(blocks, doc, highlight, {
        baseLevel: baseLevel, toc: false, page: path, paths: pagePaths, applies: p && p.applies, callouts: true, inlineCode: inlineCode,
        copy: o.copy, openPage: function (q, id) { open({ tab: 'guide', page: q, id: id }); }, scrollTo: scrollToId, codeActions: codeActions
      });
      // an example the guide names (console/examples/...) gets a button that opens a copy of it as a game of the reader's own
      Array.prototype.forEach.call(rendered.querySelectorAll('code[data-example]'), function (c) {
        var id = c.getAttribute('data-example');
        var b = btn('dx-act dx-openex', 'OPEN AS A GAME', null, function (e) {
          var t = e.currentTarget; t.disabled = true;
          Promise.resolve(o.openExample(id)).then(function (r) { t.disabled = false; if (r && r.ok) showToast({ ok: true, message: r.message }); }, function () { t.disabled = false; });   // the message is shown where the reader is looking
        });
        b.setAttribute('aria-label', 'Open a copy of the example ' + id.replace(/^shader_/, '') + ' as a game of your own');
        c.parentNode.insertBefore(b, c.nextSibling);
      });
      parent.appendChild(rendered);
    }
    function codeActions(box, info) {
      var row = el('div', 'dx-codeacts'), copyBtn = box.querySelector('.doc-copy');
      box.appendChild(row);
      if (copyBtn) row.appendChild(copyBtn);
      if (info.inCart && o.insert && offersInsert(m, lex, info.text)) {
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
      else if (sc) { owed = -1; sc.scrollTop += t.getBoundingClientRect().top - pinnedBottom() - 8; rememberReading(); }
      else if (t.scrollIntoView) t.scrollIntoView({ block: 'start' });
    }
    function scrollToTop() {
      if (scrollsItself()) { ui.view.scrollTop = 0; return; }
      var sc = sheetScroller();
      if (sc) { owed = -1; sc.scrollTop = 0; rememberReading(); }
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
    // The browser sets the place to 0 as the sheet closes and tells it a frame later. Open again by then, that is not the reader's doing: a place is taken only after the kept
    // one was put back. owed: the kept one, while the text is not high enough for it (it is put back when the height comes, unless the reader scrolls first).
    var reading = {}, wasShown = false, owed = -1, panelWatch = null;
    function readerMoves() { owed = -1; }
    function putBack() {
      var want = reading[state.tab];
      if (want === undefined) { owed = -1; return; }
      ui.sheet.scrollTop = want;
      owed = Math.abs(ui.sheet.scrollTop - want) > 1 ? want : -1;
    }
    function hasClassToken(val, name) { return !!val && (' ' + val + ' ').indexOf(' ' + name + ' ') >= 0; }
    function rememberReading() {
      if (wasShown && owed < 0 && ui.root.clientHeight > 0 && ui.sheet) {
        if (panel && (!panel.open || !hasClassToken(panel.className, 'on'))) return;
        reading[state.tab] = ui.sheet.scrollTop;
      }
    }
    var MOVES = ['pointerdown', 'wheel', 'keydown'];
    function unwatchSheet() {
      if (!ui.sheet) return;
      ui.sheet.removeEventListener('scroll', rememberReading); MOVES.forEach(function (k) { ui.sheet.removeEventListener(k, readerMoves); });
    }
    function watchSheet() {
      var sc = ui.root.closest('.ph-pbody');
      if (sc && sc !== ui.sheet) { unwatchSheet(); ui.sheet = sc; sc.addEventListener('scroll', rememberReading, { passive: true }); MOVES.forEach(function (k) { sc.addEventListener(k, readerMoves, { passive: true }); }); }
    }
    function onPanelHide() {
      watchSheet();
      rememberReading();
      closeToast();
      wasShown = false;
    }
    function onPanelShow() {
      if (panelWatch) panelWatch.takeRecords();
      measure();
    }
    function onPanelMutate(records) {
      var blinked = false;
      if (ui.sheet) {
        for (var i = 0; i < records.length; i++) {
          var r = records[i];
          if ((r.attributeName === 'class' && !hasClassToken(r.oldValue, 'on')) || (r.attributeName === 'open' && r.oldValue === null)) { blinked = true; break; }
        }
      }
      if (blinked && wasShown) wasShown = false;
      measure();
    }
    function measure() {
      watchSheet();
      var shown = ui.root.clientHeight > 0;
      if (shown && ui.sheet && (!wasShown || owed >= 0)) putBack();
      if (wasShown && !shown) closeToast();
      wasShown = shown;
      var w = ui.root.clientWidth;
      if (w > 0) { var was = ui.root.classList.contains('dx-narrow'); ui.root.classList.toggle('dx-narrow', w < 620); if (was !== (w < 620)) fitRail(); }
      if (ui.top.offsetHeight) {
        doc.documentElement.style.setProperty('--dx-toph', ui.top.offsetHeight + 'px');
        doc.documentElement.style.setProperty('--dx-stick', ui.top.offsetHeight + ui.rail.offsetHeight + 'px');
      }
    }

    function fitRail() {                     // the narrow window's rail wraps and scrolls: it ends below a whole row, never through one
      var rail = ui.rail;
      rail.style.maxHeight = '';
      if (phone() || !ui.root.classList.contains('dx-narrow') || rail.scrollHeight <= rail.clientHeight) return;
      var cs = win.getComputedStyle(rail), top = rail.getBoundingClientRect().top, room = parseFloat(cs.maxHeight), fit = 0, next = Infinity;
      var frame = parseFloat(cs.paddingBottom) + parseFloat(cs.borderBottomWidth), content = cs.boxSizing === 'border-box' ? 0 : parseFloat(cs.paddingTop) + frame;
      if (!(room > 0)) return;
      var edge = rail.scrollTop; rail.scrollTop = 0;
      Array.prototype.forEach.call(rail.querySelectorAll('.dx-rrow, .dx-orow'), function (r) {
        var b = r.getBoundingClientRect();
        if (b.height > 0 && b.bottom - top + frame <= room) fit = Math.max(fit, b.bottom - top);
      });
      Array.prototype.forEach.call(rail.querySelectorAll('.dx-rrow, .dx-orow'), function (r) { var t = r.getBoundingClientRect().top - top; if (r.offsetHeight > 0 && t >= fit) next = Math.min(next, t); });
      rail.scrollTop = edge;
      if (fit > 0) rail.style.maxHeight = Math.min(fit + frame, next) - content + 'px';
    }
    function show(tab, keepScroll) {
      state.tab = tab;
      closeCard(); closeToast();
      Array.prototype.forEach.call(ui.tabs.children, function (b) {
        var on = b.getAttribute('data-tab') === tab;
        b.setAttribute('aria-selected', String(on)); b.tabIndex = on ? 0 : -1;
        if (on) ui.view.setAttribute('aria-labelledby', b.id);
      });
      clear(ui.rail); clear(ui.view); stopSpy(); shownPage = ''; picked = '';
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
      fitRail();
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
      el('h2', '', hero, 'Make a game');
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
      railRow('Remix a game', false, function () { scrollToEl(more); });
      railHead('Elsewhere');
      railRow('Reference', false, function () { show('ref'); });
      railRow('Guide', false, function () { show('guide'); });
      railRow('Keys', false, function () { show('keys'); });
    }

    // ---- Reference
    function showRef() {
      railHead('Natives');
      m.groups.forEach(function (g) {
        railRow(g.name, g.name === state.group, function () { state.group = picked = g.name; scrollToEl(ui.view.querySelector('[id="dx-g-' + g.name + '"]')); markGroup(g.name); }, { colour: GROUP_COLOUR[g.name], count: g.items.length });
      });
      railHead('Console');
      railRow('Buttons', false, function () { picked = 'Buttons'; scrollToEl(ui.view.querySelector('#dx-buttons')); markGroup('Buttons'); });
      railRow('Palette', false, function () { picked = 'Palette'; scrollToEl(ui.view.querySelector('#dx-palette')); markGroup('Palette'); });
      m.groups.forEach(groupSection);
      buttonsWidget(); paletteWidget();
      startSpy(refSpy);
    }
    var picked = '';
    function markGroup(name) {
      mark(ui.rail.querySelectorAll('.dx-rrow'), function (b) { return b.querySelector('.dx-rtxt').textContent === name; });
      var row = ui.rail.querySelector('.dx-rrow.on');
      if (row) keepInRail(row);
    }
    function sectionName(sec) { return sec.id === 'dx-buttons' ? 'Buttons' : sec.id === 'dx-palette' ? 'Palette' : sec.id.replace(/^dx-g-/, ''); }
    function refSpy() {                      // the chip of the section at the reading line; at the very end the one just picked, which may never reach the line
      var secs = Array.prototype.slice.call(ui.view.querySelectorAll('.dx-group')), line = readingLine(), cur = 0, sc = scrollsItself() ? ui.view : sheetScroller();
      secs.forEach(function (g, i) { if (g.getBoundingClientRect().top <= line) cur = i; });
      var want = secs.map(sectionName).indexOf(picked);
      if (want > cur && sc && sc.scrollTop + sc.clientHeight >= sc.scrollHeight - 2) cur = want;
      if (secs[cur]) markGroup(sectionName(secs[cur]));
    }
    function keepInRail(row) {               // the chip stays in sight in a rail that scrolls (narrow and phone layouts), without moving anything around it
      var r = row.getBoundingClientRect(), R = ui.rail.getBoundingClientRect();
      if (r.left < R.left) ui.rail.scrollLeft -= R.left - r.left; else if (r.right > R.right) ui.rail.scrollLeft += r.right - R.right;
      if (r.top >= R.top && r.bottom <= R.bottom) return;
      if (!ui.root.classList.contains('dx-narrow') || phone()) {
        if (r.top < R.top) ui.rail.scrollTop -= R.top - r.top; else if (r.bottom > R.bottom) ui.rail.scrollTop += r.bottom - R.bottom;
        return;
      }
      var rail = ui.rail, pad = parseFloat(win.getComputedStyle(rail).paddingTop) || 0, scrolled = rail.scrollTop, tops = [];
      Array.prototype.forEach.call(rail.querySelectorAll('.dx-rrow, .dx-orow'), function (x) {
        var t = Math.round(x.getBoundingClientRect().top - R.top + scrolled);
        if (x.offsetHeight > 0 && tops.indexOf(t) < 0) tops.push(t);
      });
      var chipTop = r.top - R.top + scrolled, chipBottom = r.bottom - R.top + scrolled;
      var rows = tops.sort(function (x, y) { return x - y; }).filter(function (t) { return t <= chipTop + 1; });
      var rowTop = rows.length ? rows[rows.length - 1] : chipTop;
      if (r.top < R.top) { rail.scrollTop = Math.max(0, rowTop - pad); return; }
      var first = tops.filter(function (t) { return t + rail.clientHeight - pad >= chipBottom; })[0];   // the first row that, as the top row, still shows the chip
      rail.scrollTop = first !== undefined ? Math.max(0, first - pad) : scrolled + r.bottom - R.bottom;
    }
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
      if (o.insert) btn('dx-act', 'Insert', acts, function (e) { doInsert(nativeTemplate(n), n.name, e.currentTarget, null, nativeProbe(n)); }).setAttribute('aria-label', 'Insert ' + n.name + ' at the caret');
      if (!n.math) btn('dx-act', 'Guide', acts, function () { open({ tab: 'guide', page: data.home, id: g && g.headId }); }).setAttribute('aria-label', 'Open ' + n.name + ' in the guide');
      var d = el('p', 'dx-desc', a);
      if (n.detail) spansToDom(d, n.detail); else d.textContent = n.desc;
    }
    function buttonsWidget() {
      var s = el('section', 'dx-group dx-widget', ui.view); s.id = 'dx-buttons';
      var h = el('header', 'dx-ghead', s); el('i', 'dx-gbar sw-10', h); el('h3', '', h, 'Buttons'); el('span', 'dx-gcount', h, 'btn(b) held, btnp(b) pressed this frame');
      var names = ['LEFT', 'RIGHT', 'UP', 'DOWN', 'A', 'B', 'START', 'SELECT', 'X', 'Y', 'L1', 'R1', 'L2', 'R2'], keys = ['Left or A', 'Right or D', 'Up or W', 'Down or S', 'Z, J or Space', 'X or K', 'Enter', 'Shift', 'C or U', 'V or I', 'Q', 'E', 'R', 'F'];
      var pad = el('div', 'dx-pad', s);
      names.forEach(function (n, i) {
        var b = el('div', 'dx-pb dx-pb-' + n.toLowerCase(), pad);
        el('b', '', b, String(i)); el('span', '', b, n); el('small', '', b, keys[i]);
      });
    }
    function hex2(v) { return (v < 16 ? '0' : '') + v.toString(16); }
    // The palette widget shows the 16 colours the game shows now: its own when it called palette(), with the names it gave them,
    // and no console-only ramp labels then (plan_CART_PALETTES 4).
    function paletteWidget() {
      var s = el('section', 'dx-group dx-widget', ui.view); s.id = 'dx-palette';
      fillPalette(s);
    }
    function fillPalette(s) {
      clear(s);
      var h = el('header', 'dx-ghead', s); el('i', 'dx-gbar sw-12', h); el('h3', '', h, 'Palette'); el('span', 'dx-gcount', h, 'click a colour to insert its hex digit');
      var pal = o.palette ? o.palette() : { rgba: null, names: [] };
      var own = !!pal.rgba && !!pal.own;
      (own ? [['This game\'s colours', 0, 16]] : [['Blue-grey ramp', 0, 8], ['Fire ramp', 8, 15], ['Accent', 15, 16]]).forEach(function (r) {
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
    function refreshPalette() { var s = ui.view && ui.view.querySelector ? ui.view.querySelector('#dx-palette') : null; if (s) fillPalette(s); }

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
          if (notInCarts(q)) el('span', 'dx-tag', rb, 'not in games');
          if (q.path !== path) return;
          rb.setAttribute('aria-current', 'page');
          var sub = el('div', 'dx-outline', group);
          outline(ast).forEach(function (h) { var label = h.text.replace(/^\d+\.\s*/, ''), row = btn('dx-orow', label, sub, function () { scrollToId(h.id); }); row.setAttribute('data-id', h.id); row.title = label; });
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
      startSpy(spy);
    }
    function startSpy(run) {                 // run() now and after each scroll of the view (or of the sheet around it) has settled
      spyOn = function (e) { if (e.target === ui.view || (e.target.contains && e.target.contains(ui.root))) { win.clearTimeout(spyTimer); spyTimer = win.setTimeout(run, 60); } };
      doc.addEventListener('scroll', spyOn, true);
      run();
    }
    function readingLine() { return scrollsItself() ? ui.view.getBoundingClientRect().top + 90 : pinnedBottom() + 40; }
    function spy() {
      var rows = ui.rail.querySelectorAll('.dx-orow');
      if (!rows.length) return;
      var line = readingLine(), cur = rows[0];
      Array.prototype.forEach.call(rows, function (r) {
        var h = ui.view.querySelector('[id="' + r.getAttribute('data-id') + '"]');
        if (h && h.getBoundingClientRect().top <= line) cur = r;
      });
      mark(rows, function (r) { return r === cur; });
      keepInRail(cur);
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
          var combo = null;                       // a chord (keys joined by '+') stays on one line: lines break only between chords and words
          Array.prototype.forEach.call(r.cell.childNodes, function (c) {
            var plus = c.nodeType === 3 && c.textContent.trim() === '+';
            if (c.tagName === 'KBD' || (plus && combo)) { combo = combo || el('span', 'dx-combo', kk); combo.appendChild(c.cloneNode(true)); return; }
            combo = null;
            if (c.nodeType !== 3 || c.textContent.trim()) kk.appendChild(c.cloneNode(true));
          });
          row.id = 'dx-key-' + (n++);
          el('div', 'dx-kact', row, r.action);
        });
      });
    }


    // ---- inserting: o.insert(text, what) answers { ok, message, caretVisible, undo }; the answer shows here, where the reader is looking.
    // The message goes at the first edit of the cart, so its Undo never takes back anything but the insert; o.errors() says how the cart compiled.
    var toastTimer = 0, errorTimer = 0;
    function closeToast() {
      win.clearTimeout(toastTimer); win.clearTimeout(errorTimer);
      doc.removeEventListener('input', onEdit, true);
      win.removeEventListener('scroll', placeToast);
      if (ui.toast) { ui.toast.hidden = true; clear(ui.toast); }
    }
    function placeToast() {                // along the foot of the part of the panel that shows; gone when the panel is out of sight
      if (phone() || ui.toast.hidden) return;
      var R = ui.root.getBoundingClientRect(), top = Math.max(0, R.top), foot = Math.min(win.innerHeight, R.bottom);
      if (foot - top < 80) { closeToast(); return; }
      ui.toast.style.left = Math.max(0, R.left) + 8 + 'px';
      ui.toast.style.width = Math.min(R.width, win.innerWidth - Math.max(0, R.left)) - 16 + 'px';
      ui.toast.style.bottom = win.innerHeight - foot + 8 + 'px';
    }
    function onEdit(e) { if (!ui.root.contains(e.target)) closeToast(); }
    function showToast(res) {
      closeToast();
      var said = el('span', 'dx-toast-msg', ui.toast, res.message);
      var acts = el('span', 'dx-toast-acts', ui.toast);
      if (res.ok && res.undo) btn('dx-act', 'Undo', acts, function () { var done = res.undo(); closeToast(); if (done === false) showToast({ ok: false, message: 'The code changed since the insert; use Ctrl+Z to undo.' }); });
      if (o.showCode) btn('dx-act', res.ok ? 'Show in code' : 'Go to code', acts, function () { closeToast(); o.showCode(); });
      btn('dx-act dx-toast-x', 'Close', acts, closeToast).setAttribute('aria-label', 'Dismiss this message');
      ui.toast.hidden = false;
      placeToast();
      if (!ui.toast.hidden && !phone()) win.addEventListener('scroll', placeToast, { passive: true });
      if (res.ok) {
        doc.addEventListener('input', onEdit, true);
        if (o.errors) errorTimer = win.setTimeout(function () {
          var n = o.errors();
          if (n > 0) { said.textContent = res.message + ' - ' + n + (n === 1 ? ' error' : ' errors'); ui.live.textContent = said.textContent; }
        }, 1100);
      }
      toastTimer = win.setTimeout(closeToast, res.ok ? 7000 : 12000);
    }
    function doInsert(text, what, button, focusTarget, probe) {
      var res = o.insert(text, what, probe);
      if (res && typeof res.then === 'function') res.then(function (r) { afterInsert(r, button, focusTarget); }); else afterInsert(res, button, focusTarget);
    }
    function afterInsert(res, button, focusTarget) {
      if (!res) return;
      if (res.ok && button && button.classList.contains('dx-act')) {
        var was = button.getAttribute('data-label') || button.textContent;
        button.setAttribute('data-label', was);
        button.textContent = 'Inserted'; win.setTimeout(function () { button.textContent = was; button.removeAttribute('data-label'); }, 1200);
      }
      if (res.ok && phone()) closeToast(); else showToast(res);    // on a phone the insert shows the code: a message left here would be stale when the sheet returns
      ui.live.textContent = res.message;
      var keep = focusTarget || button;
      if (res.ok && res.caretVisible === false && keep && keep.isConnected) { if (!keep.hasAttribute('tabindex') && keep.tagName !== 'BUTTON') keep.tabIndex = -1; keep.focus({ preventScroll: true }); }   // keys the reader types next stay in the docs
    }

    // ---- cards on terms
    function openCard(t) {
      var word = t.getAttribute('data-term'), c = card(m, lex, word);
      if (!c) return;
      var box = ui.card; clear(box);
      closeToast();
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
        if (o.insert) btn('dx-act', 'Insert', acts, function () { var term = cardFor; closeCard(); doInsert(nativeTemplate(nat), nat.name, null, term, nativeProbe(nat)); });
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
      closeCard(); closeToast();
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
    var panel = null;
    function onPanelToggle() { if (!panel.open) closeToast(); }
    function destroy() {
      if (panel) {
        panel.removeEventListener('toggle', onPanelToggle);
        panel.removeEventListener('ep-panel-hide', onPanelHide);
        panel.removeEventListener('ep-panel-show', onPanelShow);
      }
      if (panelWatch) { panelWatch.disconnect(); panelWatch = null; }
      doc.removeEventListener('pointerdown', onOutsidePointer, true);
      stopSpy();
      unwatchSheet();
      closeToast();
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
      panel = root.closest ? root.closest('.panel, details') : null;          // (the page's panels: ui_workspace.js gives them `open` and the event toggle)
      if (panel) {
        panel.addEventListener('toggle', onPanelToggle);
        panel.addEventListener('ep-panel-hide', onPanelHide);
        panel.addEventListener('ep-panel-show', onPanelShow);
        if (win.MutationObserver) { panelWatch = new win.MutationObserver(onPanelMutate); panelWatch.observe(panel, { attributes: true, attributeFilter: ['class', 'open'], attributeOldValue: true }); }
      }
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
    return { open: open, show: show, root: ui.root, model: m, codeChanged: closeToast, refreshPalette: refreshPalette,
      state: function () { return { tab: state.tab, group: state.group, page: state.page }; },
      search: function (q) { ui.root.classList.add('dx-searching'); ui.q.value = q; renderResults(); },
      focusSearch: function () { ui.root.classList.add('dx-searching'); ui.q.focus(); } };
  }

  EP.DocsUI = { create: create, pure: Pure };
})();
