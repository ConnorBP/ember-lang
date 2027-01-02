/* EP.ShareUi: the Share dialog (copy a link, publish, and the other ways out) and the bar of a shared preview. It owns no game: app.js
 * hands in what is on screen and the actions. Every node is built with createElement and textContent: text from a shared link
 * or file (a title, a name) reaches the page as text and never as markup.
 *   create(env) -> { open, close, setPreview }
 * env: { button, bar, moreBars, state(), copyOut, textFallback, framed, publish: button or null, act: { ... } } (see app.js) */
(function () {
  'use strict';
  var EP = typeof window !== 'undefined' ? (window.EP = window.EP || {}) : {};
  var Share = EP.CartShare, U = EP.Ui, h = U.h;

  // CompressionStream is feature-detected: where it is missing (Safari before 16.4) a link is made plain, and every browser still reads both
  function deflateFn() {
    try {
      if (typeof CompressionStream !== 'function' || typeof Response !== 'function') return null;
      void new CompressionStream('deflate-raw');
    } catch (e) { return null; }
    return function (bytes) {
      var cs = new CompressionStream('deflate-raw'), w = cs.writable.getWriter();
      w.write(bytes); w.close();
      return new Response(cs.readable).arrayBuffer().then(function (b) { return new Uint8Array(b); });
    };
  }

  function create(env) {
    var deflate = deflateFn(), dlg = null, gen = 0;
    var opts = { view: 'game', sound: true, shell: false, openLink: true };
    var linkCache = { key: '', value: null };

    // ---- the link ----
    function keyOf(p) { return p.title + '\n' + Object.keys(p.files).map(function (n) { return n + '\n' + p.files[n]; }).join('\n'); }
    function makeLink(st, then) {
      var base = Share.shareBase(window.location, env.framed);
      if (st.stock) { var url = Share.shippedLink(base, st.stockId); then({ kind: 'stock', cart: st.stockId, title: st.title, url: url, base: base, tier: 'fits' }); return; }
      var p = st.project(), key = keyOf(p), problem = Share.nameProblem(p);
      if (problem) { then({ kind: 'refused', reason: problem + '. Rename that file, then share.' }); return; }
      if (linkCache.key === key && linkCache.value) { then(linkCache.value); return; }
      Share.encode(p, deflate).then(function (e) {
        var url = e.tooBig ? '' : base + e.fragment, tier = e.tooBig ? 'big' : Share.tier(url.length);
        if (tier === 'big') { then({ kind: 'link', title: p.title, tier: tier }); return; }
        var v = { kind: 'link', title: p.title, url: url, fragment: e.fragment, base: base, tier: tier };
        linkCache = { key: key, value: v };
        then(v);
      }, function () { then({ kind: 'error' }); });
    }
    // what there is to say about a link: nothing, unless its length matters
    function linkWords(l) {
      if (!l) return 'Making the link...';
      if (l.kind === 'refused') return l.reason;
      if (l.kind === 'error') return 'This browser could not make the link. Publish the game, or download it and send the file.';
      if (l.tier === 'big') return 'This game is too big for a link. Publish it to get a short one.';
      if (l.tier === 'long') return 'Whoever has the link can play it. It is a long link: some chat apps cut it. Publish the game to get a short one.';
      return 'Whoever has the link can play it.';
    }

    // ---- the dialog ----
    function choice(ico, title, words, button) {
      var c = h('div', 'sh-choice'), t = h('div', 'sh-t'), i = h('span', 'sh-i');
      i.appendChild(U.icon(ico));
      t.appendChild(h('strong', '', title)); var w = h('p', '', words); t.appendChild(w);
      c.appendChild(i); c.appendChild(t); c.appendChild(button);
      return { el: c, words: w };
    }
    function way(list, ico, title, words, label, fn) {
      var r = h('div', 'sh-way'), t = h('div', 'sh-t');
      t.appendChild(h('strong', '', title)); if (words) t.appendChild(h('p', '', words));
      var b = U.btn(label, '', fn);
      b.setAttribute('aria-label', label + ': ' + title);
      r.appendChild(U.icon(ico)); r.appendChild(t); r.appendChild(b); list.appendChild(r);
      return { el: r, button: b };
    }
    function canSendFile() {
      try { return !!(navigator.canShare && navigator.share && navigator.canShare({ files: [new File(['x'], 'cart.ember', { type: 'text/plain' })] })); } catch (e) { return false; }
    }
    function build(body) {
      var st = env.state(), link = null;
      if (st.errors > 0) {
        var warn = h('p', 'dlg-warn', 'This game has ' + (st.errors === 1 ? '1 error' : st.errors + ' errors') + ' in its code. Whoever opens it sees that, not the game. ');
        var go = h('button', 'link', 'Show me the first one'); go.type = 'button';
        go.addEventListener('click', function () { close('quiet'); env.act.firstError(); });
        warn.appendChild(go); body.appendChild(warn);
      }
      var copy = U.btn('Copy link', 'main', function () { env.copyOut(copy, 'Copy link', link.url, env.textFallback(link.url), 'Copy link'); });
      copy.dataset.act = 'link'; copy.disabled = true;
      var one = choice('link', 'Send a link', linkWords(null), copy);
      body.appendChild(one.el);
      if (env.publish) {
        var two = choice('market', 'Publish to the Market', st.preview ? 'This is somebody else\'s game. Save it as your own first, then make it yours.' : 'It gets its own page, and everybody can find it there.', env.publish);
        env.publish.disabled = !!st.preview;
        body.appendChild(two.el);
      }

      body.appendChild(h('h3', '', 'More ways'));
      var list = h('div', 'sh-ways'); body.appendChild(list);
      var problem = Share.nameProblem(st.project());
      way(list, 'download', 'Download', 'The game as one file.', 'Download', function () { env.act.downloadEmber(); }).button.dataset.act = 'ember';
      if (st.multi) {
        var whole = way(list, 'file', 'Download every file', problem ? problem + '. Rename that file first.' : 'With the files nothing uses yet and the open tabs, to go on working elsewhere.', 'Download', function () { env.act.downloadProject(); });
        whole.button.dataset.act = 'project'; whole.button.disabled = !!problem;
      }
      if (canSendFile()) way(list, 'share', 'Send the file', 'With the apps of this device.', 'Send', function () { env.act.sendFile(); });
      if (env.act.exportHandheld) way(list, 'handheld', 'Put on a handheld', 'For an R36S, RG36, ANS13 and the like: one zip for its SD card.', 'Make the zip', function () { close('quiet'); env.act.exportHandheld(); }).button.dataset.act = 'handheld';
      var emb = way(list, 'embed', 'Embed in a page', 'The game inside a web page of yours.', 'Show', function () {
        var on = box.hidden;
        box.hidden = !on; emb.button.textContent = on ? 'Hide' : 'Show'; emb.button.setAttribute('aria-expanded', on ? 'true' : 'false');
        if (on) { fillEmbed(box, link); box.scrollIntoView({ block: 'nearest' }); }
      });
      emb.button.dataset.act = 'embed'; emb.button.setAttribute('aria-expanded', 'false');
      var box = h('div', 'sh-embed'); box.hidden = true; list.appendChild(box);
      var code = way(list, 'copy', 'Copy the code', st.multi ? 'All files of the game as one text.' : '', 'Copy', function () { if (st.multi) env.act.copyCart(code.button, 'Copy'); else env.act.copyCode(code.button, 'Copy'); });
      code.button.dataset.act = 'code';
      if (st.multi) { var file = way(list, 'file', 'Copy one file', 'The file that is open in the editor: ' + st.project().active + '.', 'Copy', function () { env.act.copyCode(file.button, 'Copy'); }); file.button.dataset.act = 'onefile'; }

      var mine = ++gen;
      makeLink(st, function (l) {
        if (mine !== gen) return;
        link = l;
        one.words.textContent = linkWords(l);
        copy.disabled = !l.url;
        if (!l.url && env.publish && !env.publish.disabled) { copy.classList.remove('tb-main'); env.publish.classList.add('tb-main'); } else env.publish && env.publish.classList.remove('tb-main');
        if (!box.hidden) fillEmbed(box, link);
        if (l.url && document.activeElement && (document.activeElement === document.body || document.activeElement.classList.contains('dlg-x'))) copy.focus({ preventScroll: true });
      });
    }

    // ---- the embed code ----
    function fillEmbed(box, l) {
      box.textContent = '';
      if (!l) { box.appendChild(h('p', 'dlg-note', 'One moment...')); return; }
      if (!l.url) { box.appendChild(h('p', 'dlg-note', l.kind === 'refused' ? l.reason : 'This game is too big to be embedded like this. Publish it: its page in the Market works for every size.')); return; }
      var row = h('div', 'sh-opts'), view = h('select', 'dlg-input');
      view.setAttribute('aria-label', 'What the page shows');
      [['game', 'The game'], ['code', 'The game and its code']].forEach(function (o) { var op = h('option', '', o[1]); op.value = o[0]; view.appendChild(op); });
      view.value = opts.view;
      view.addEventListener('change', function () { opts.view = view.value; write(); });
      row.appendChild(view);
      [['sound', 'Sound'], ['shell', 'The whole handheld'], ['openLink', 'A link to the full page']].forEach(function (o) {
        var lab = h('label', 'dlg-choice'), box1 = h('input'); box1.type = 'checkbox'; box1.checked = opts[o[0]]; box1.dataset.k = o[0];
        box1.addEventListener('change', function () { opts[o[0]] = box1.checked; write(); });
        lab.appendChild(box1); lab.appendChild(h('span', '', o[1])); row.appendChild(lab);
      });
      var text = h('textarea', 'dlg-input sh-code'); text.readOnly = true; text.rows = 4; text.setAttribute('aria-label', 'Code for your page');
      text.addEventListener('focus', function () { text.select(); });
      var copy = U.btn('Copy this code', '', function () { env.copyOut(copy, 'Copy this code', text.value, env.textFallback(text.value)); });
      function write() {
        var url = Share.embedUrl(l.base, l.kind === 'stock' ? '' : l.fragment, { view: opts.view, sound: opts.sound, shell: opts.shell, openLink: opts.openLink, cart: l.kind === 'stock' ? l.cart : '' });
        text.value = url.length > Share.LINK_MAX ? '' : Share.embedSnippet(url, { view: opts.view, shell: opts.shell, title: l.title });
        copy.disabled = !text.value;
      }
      write();
      box.appendChild(row); box.appendChild(text); box.appendChild(copy);
    }

    function close(why) { if (dlg) dlg.close(why); }
    function open() {
      dlg = U.open({ title: 'Share ' + env.state().title, cls: 'dlg-share', build: build, back: env.button, onClose: function () { dlg = null; gen++; if (env.onClosed) env.onClosed(); } });
    }
    env.button.addEventListener('click', open);

    // ---- the line over the tools: null (hidden), { title } for a shared preview, { title, author, more() } for a game that a link to the Market brought ----
    function setPreview(info) { [env.bar].concat(env.moreBars || []).forEach(function (one) { fillBar(one, info); }); }
    function fillBar(bar, info) {
      bar.textContent = '';
      bar.hidden = !info;
      if (!info) return;
      var msg = h('span', 'pv-msg');
      bar.classList.toggle('pv-market', !!info.more);
      if (info.more) {
        msg.appendChild(h('strong', '', info.title)); msg.appendChild(document.createTextNode((info.author ? ' by ' + info.author : '') + ', from the Market.'));
        bar.appendChild(msg); bar.appendChild(U.btn('More in the Market', 'quiet', info.more));
        return;
      }
      msg.appendChild(h('strong', '', info.title + ' came with a link. '));
      msg.appendChild(document.createTextNode('You can play it and read its code. Save it to keep it and to change it.'));
      bar.appendChild(msg);
      bar.appendChild(U.btn('Save as my game', 'main', function () { env.act.saveAs(); }));
      bar.appendChild(U.btn('Close', 'quiet', function () { env.act.closePreview(); }));
    }
    return { open: open, close: close, setPreview: setPreview };
  }

  EP.ShareUi = { create: create };
  if (typeof module === 'object' && module && module.exports) module.exports = EP.ShareUi;
})();
