/* EP.Publish: the page that puts a game into the Market: on the left how it will look there, on the right a title, one sentence, a picture and the kind of game.
 * Everything else is worked out (the address from the title, the version counted up, the handheld from the code) and stands under Details.
 *   create(env) -> { open(), resume() }       (env: see app.js, installPublish)
 *   words(status, error, about) -> { text, field, act }      every answer of the server as a sentence that helps
 *   check(fields, about) -> null or { text, field }          the same, before anything is sent
 * What a person typed is kept for each game (env.keep) until the game is published: signing in, closing, an error and a reload lose nothing.
 * A game one has in the Market already opens as its update (known by the address it was sent to or fetched from, or by the address in its own head lines); when only the title is the
 * same, the person is asked which is meant. The last press of an update asks once more and says what would be lost. A remix of somebody else's game is a new game. */
(function () {
  'use strict';
  var EP = typeof window !== 'undefined' ? (window.EP = window.EP || {}) : {};
  var API = EP.AuthPublishUi || (typeof require === 'function' ? require('./auth_publish_ui.js') : null);
  var Words = EP.BoardWords || (typeof require === 'function' ? require('./board_words.js') : null);

  var KINDS = [['ARCADE', 'Arcade'], ['ACTION', 'Action'], ['PUZZLE', 'Puzzle'], ['RPG', 'Role playing'], ['MUSIC', 'Music'], ['TOOL', 'Tool'], ['DEMO', 'Demo'], ['GAME', 'Something else']];
  var MAX_TITLE = 32, MAX_LINE = 140, MAX_AUTHOR = 20, MAX_BYTES = 1048576;
  // a kind in words; one that is not on the list (an older game, a tool of somebody's own) is written as the others are: FIGHTING, fighting -> Fighting
  function kindWord(tag) {
    var t = String(tag || '').trim(), k = KINDS.filter(function (x) { return x[0] === t.toUpperCase(); })[0], w = t.replace(/[_-]+/g, ' ').trim().toLowerCase();
    return k ? k[1] : w.charAt(0).toUpperCase() + w.slice(1);
  }

  // ---- what is worked out -------------------------------------------------------------------------------------------
  // The Market's letters are plain ones (the handheld's font has no others): accents go, curly quotes and long dashes become straight and short ones.
  function plain(text) {
    return String(text == null ? '' : text).normalize('NFD').replace(/[\u0300-\u036f]/g, '').replace(/\u00df/g, 'ss').replace(/[\u2018\u2019\u201a\u00b4`]/g, "'").replace(/[\u201c\u201d\u201e]/g, '"')
      .replace(/[\u2010-\u2015]/g, '-').replace(/\u2026/g, '...').replace(/\u00e6/g, 'ae').replace(/\u00c6/g, 'AE').replace(/\u00f8/g, 'o').replace(/\u00d8/g, 'O').replace(/[^\x20-\x7e]/g, '');
  }
  function addressOf(title) {
    return plain(title).toLowerCase().replace(/[^a-z0-9]+/g, '_').replace(/^[^a-z]+/, '').slice(0, 32).replace(/_+$/, '') || 'my_game';
  }
  // Each time a game is published its version goes up by one: 1, 2, 3 (kept as 3.0.0). After 99 the smaller numbers count on.
  function nextVersion(code) {
    if (!(code > 0)) return { version: '1.0.0', version_code: 10000 };
    var next = code >= 990000 ? code + 1 : (Math.floor(code / 10000) + 1) * 10000;
    return { version: Math.floor(next / 10000) + '.' + Math.floor(next / 100) % 100 + '.' + next % 100, version_code: next };
  }
  function sayVersion(v) { return String(v || '1.0.0').replace(/(\.0){1,2}$/, ''); }

  // ---- words ---------------------------------------------------------------------------------------------------------
  // about: { title, slug, kb, name: the account's name, games: [the games it has] }. field: 'title' | 'line' | 'news' | 'picture' | 'kind' | 'slug' | 'shell'. act: 'signin' | 'again'.
  var WORDS = [
    [/^(sign in to publish|authentication required|invalid session|invalid or expired session|session revoked or expired|user not found)$/, 'You are no longer signed in. Sign in once more: what you typed stays here.', '', 'signin'],
    [/CSRF/, 'Your sign-in changed in another window. Press the button once more.', '', 'again'],
    [/banned/, 'This account can no longer publish. If you think that is a mistake, ask the people who run the Market.'],
    [/^(session store unavailable|market storage is read-only|auth storage unavailable)/, 'The Market takes no games at the moment. Nothing you typed is lost: try again later.'],
    [/^(user )?rate limit exceeded$/, 'That was a lot in a short time. Wait a minute, then press the button again.', '', 'again'],
    [/^an account may publish (\d+) versions a day$/, 'You have published $1 times today, and that is the most for one day. What you typed is kept: go on tomorrow.'],
    [/^(source exceeds max size|request body too large)$/, function (a) { return 'The game is too big for the Market: it is ' + a.kb + ' KB, and 1,024 KB is the most. Long tables and long texts are where the most can be saved.'; }],
    [/^the request ended early$/, 'The connection broke while the game was being sent. Press the button again.', '', 'again'],
    [/^(invalid JSON body|missing cart source string|invalid kind|sha256 mismatch|icon_sha256 mismatch)$/, 'The game did not arrive whole. Press the button again. If it happens twice, reload this page: what you typed stays.', '', 'again'],
    [/^(empty cart source)$/, 'There is no code in this game yet. Write some, then publish.'],
    [/^source contains NUL byte$/, 'There is a sign in the code that no game may have (an empty byte, often from a copied file). Type the last line you pasted by hand.'],
    [/^invalid slug( path)?$/, 'The address has only small letters, digits, - and _, and begins with a letter.', 'slug'],
    [/^(bootloader releases must use slug|reserved bootloader slug)/, 'This name belongs to the menu of the console. Give your game another title.', 'title'],
    [/^invalid title$/, 'The title needs 1 to 32 letters, digits and signs, without emoji.', 'title'],
    [/^invalid summary$/, 'The sentence can have up to 140 letters, digits and signs, without emoji.', 'line'],
    [/^invalid changelog$/, 'This can have up to 140 letters, digits and signs, without emoji.', 'news'],
    [/^invalid tag$/, 'Choose what kind of game it is.', 'kind'],
    [/^invalid author$/, 'The name of your account cannot be shown in the Market: it needs 1 to 20 plain letters and digits. Change it where you sign in, then sign in again.'],
    [/^this author name is reserved$/, function (a) { return 'The name ' + (a.name || 'of your account') + ' is kept for the makers of Ember Pocket. Sign in with another account to publish.'; }],
    [/^(invalid version|invalid version_code|version_code must be (strictly )?greater than)/, 'There is a newer version in the Market already, perhaps from another window. Press the button again to publish this one after it.', '', 'again'],
    [/^invalid min_runtime_version$/, 'The line @cart.min_runtime_version in your code needs a whole number, such as 10000.'],
    [/^@board in line (\d+): (.+)$/, function (a, m) { return 'Line ' + m[1] + ' of your code names a scoreboard, but not so that the Market can read it: ' + m[2] + '.'; }],
    [/^shell must be/, 'Choose the handheld again, under Details.', 'shell'],
    [/(^icon |icon_bmp_base64|base64 icon|\bBMP\b)/, 'The picture did not arrive well. Take another one.', 'picture'],
    [/^official cart (requires|can only be updated with)/, function (a) { return a.title + ' is a game of the Ember Pocket team. Give yours another title.'; }, 'title'],
    [/^(invalid Ed25519 signature|an official release must also be signed|official carts require admin|bootloader releases require)/, 'Official games are not published from this page: they are signed first, with the signing tool.'],
    [/^a community cart of this name is in the store behind/, 'A player\'s game of the same name stands behind this one. Take that one off in Admin first, then publish.'],
    [/^a cart may have (\d+) shaders, this one has \d+$/, 'A game may have $1 shaders, and this one has more. Join some of them, or take out the ones it does not use.'],
    [/^names that begin with two underscores are .*: (__\w*)$/, 'The name $1 in the code belongs to the console. Give it a name without the two lines in front, then publish again.'],
    [/^this agent pass may publish only the game "([^"]*)", as a game$/, 'This yes was given for the game $1 only. Ask for a new one for this game.'],
    [/^cart slug is owned by another author$/, function (a) { return 'Somebody else has a game called ' + a.title + '. Give yours another title.'; }, 'title'],
    [/^this name is kept for a game of the site/, function (a) { return a.title + ' comes with Ember Pocket. Give yours another title.'; }, 'title'],
    [/^this name was used by another cart/, function (a) { return 'There was another game called ' + a.title + ' before. Give yours another title.'; }, 'title'],
    [/^cart has no owner on record/, 'The Market does not know whose game this is, so it cannot be updated from here. Ask the people who run the Market.'],
    [/^the Market has no room/, 'The Market is full at the moment. What you typed is kept: try again in a few days.'],
    [/^an author may keep at most (\d+) carts$/, 'You have $1 games in the Market, and that is the most for one person. Take one off under My games, then publish this one.'],
    [/^an account may have (\d+) carts in its first week$/, 'A new account can publish $1 games in its first week, and you have them. You can change those as often as you like, and publish more next week.'],
    [/^a newer version of this cart was published while/, 'You published a newer version while this one was being looked at. The newer one counts.'],
    [/^the cart was removed while/, 'The game was taken off the Market while it was being looked at. Publish it again if you want it back.', '', 'again']
  ];
  var TROUBLE = 'Something went wrong in the Market, and nothing was published. Press the button again in a minute: what you typed is kept.';
  var OFFLINE = 'The Market cannot be reached. Are you online? What you typed is kept: press the button again.';
  function words(status, error, about) {
    var a = Object.assign({ title: 'this', slug: '', kb: 0, name: '' }, about || {}), e = String(error || '');
    for (var i = 0; i < WORDS.length; i++) {
      var w = WORDS[i], m = w[0].exec(e);
      if (!m) continue;
      return { text: typeof w[1] === 'function' ? w[1](a, m) : w[1].replace('$1', m[1] || ''), field: w[2] || '', act: w[3] || '', known: true };
    }
    if (status === 401) return words(0, 'sign in to publish', a);
    if (status === 413) return words(0, 'source exceeds max size', a);
    if (status === 429) return words(0, 'rate limit exceeded', a);
    return { text: TROUBLE, field: '', act: 'again', known: false };
  }
  // before anything is sent. fields as they go out; about also { kept: [names of the games that come with the page], admin }
  function check(f, about) {
    about = about || {};
    if (!f.title) return { field: 'title', text: 'Your game needs a title.' };
    if (!/^[\x20-\x7e]{1,32}$/.test(f.title)) return words(0, 'invalid title', about);
    if (!API.isValidSlug(f.slug)) return words(0, 'invalid slug', about);
    if (f.slug === 'launcher' || f.slug === 'bootloader') return words(0, 'reserved bootloader slug', about);
    var bare = function (s) { return String(s).replace(/[-_]/g, ''); };
    if (!about.admin && !about.update && (about.kept || []).some(function (k) { return bare(k) === bare(f.slug); })) return words(0, 'this name is kept for a game of the site', Object.assign({}, about, { title: f.title }));
    if (!/^[\x20-\x7e]{0,140}$/.test(f.summary)) return words(0, 'invalid summary', about);
    if (!/^[\x20-\x7e]{0,140}$/.test(f.changelog)) return words(0, 'invalid changelog', about);
    if (!KINDS.some(function (k) { return k[0] === f.tag; }) && !/^[A-Z0-9_-]{1,10}$/.test(f.tag || '')) return words(0, 'invalid tag', about);
    if (!/^[\x20-\x7e]{1,20}$/.test(f.author || '')) return words(0, 'invalid author', about);
    if (!about.admin && API.isReservedAuthorName(f.author)) return words(0, 'this author name is reserved', Object.assign({}, about, { name: f.author }));
    if (f.shell !== undefined && f.shell !== 'pocket' && f.shell !== 'plus') return words(0, 'shell must be', about);
    if (!(f.version_code > 0)) return words(0, 'invalid version_code', about);
    if (!f.source) return words(0, 'empty cart source', about);
    if (about.bytes > MAX_BYTES) return words(0, 'source exceeds max size', about);
    var boards = Words.boardsOf(f.source);
    if (boards.error) return words(0, boards.error, about);
    return null;
  }

  // ---- the picture: 24 x 24, kept as the file the Market takes ---------------------------------------------------------
  function drawPicture(canvas, bytes, launcher) {
    var px = bytes && API.bmpPixels(bytes), ctx = canvas.getContext('2d');
    canvas.width = 24; canvas.height = 24;
    if (!px) return 0;
    var off = launcher ? API.launcherIconInPlace(px) : 0, img = ctx.createImageData(24, 24);
    img.data.set(px); ctx.putImageData(img, 0, 0);
    return off;
  }
  // The middle of a screen (fb: 160 x 144 colour numbers, rgb: 16 colours as 0xrrggbb), six by six pixels to one. Of the colours in such a square the one counts that
  // is there most, and a bright or strong one counts more than a dark one: the mean would be a dark blur. null when the screen is empty.
  function screenPicture(fb, rgb) {
    var out = new Uint8ClampedArray(24 * 24 * 4), weight = rgb.map(function (v) { var r = v >> 16 & 255, g = v >> 8 & 255, b = v & 255; return 0.25 + (0.3 * r + 0.59 * g + 0.11 * b) / 255 + (Math.max(r, g, b) - Math.min(r, g, b)) / 255; }), seen = {};
    for (var y = 0; y < 24; y++) for (var x = 0; x < 24; x++) {
      var n = new Array(16).fill(0), best = 0, top = -1, i;
      for (i = 0; i < 36; i++) n[fb[(y * 6 + (i / 6 | 0)) * 160 + 8 + x * 6 + i % 6] & 15]++;
      for (i = 0; i < 16; i++) if (n[i] * weight[i] > top) { top = n[i] * weight[i]; best = i; }
      seen[best] = 1;
      var o = (y * 24 + x) * 4, v = rgb[best]; out[o] = v >> 16 & 255; out[o + 1] = v >> 8 & 255; out[o + 2] = v & 255; out[o + 3] = 255;
    }
    return Object.keys(seen).length > 1 ? API.encodeBmp24x24(out) : null;
  }
  // a picture of any size and shape: its middle square, made small in halves so that nothing flickers
  function fromFile(file) {
    return createImageBitmap(file).then(function (b) {
      var side = Math.min(b.width, b.height), c = document.createElement('canvas'), x = c.getContext('2d'), n = Math.max(24, Math.min(side, 768));
      c.width = c.height = n; x.imageSmoothingQuality = 'high';
      x.drawImage(b, (b.width - side) / 2, (b.height - side) / 2, side, side, 0, 0, n, n);
      while (n > 24) {
        var m = Math.max(24, Math.floor(n / 2)), d = document.createElement('canvas'), y = d.getContext('2d');
        d.width = d.height = m; y.imageSmoothingQuality = 'high'; y.drawImage(c, 0, 0, n, n, 0, 0, m, m);
        c = d; n = m;
      }
      var flat = document.createElement('canvas'), z = flat.getContext('2d');
      flat.width = flat.height = 24; z.fillStyle = '#0b0e14'; z.fillRect(0, 0, 24, 24); z.drawImage(c, 0, 0);
      return API.encodeBmp24x24(z.getImageData(0, 0, 24, 24).data);
    });
  }
  // a game without a picture gets its first letter
  function letterPicture(title) {
    var c = document.createElement('canvas'), x = c.getContext('2d');
    c.width = c.height = 24;
    x.fillStyle = '#212a3a'; x.fillRect(0, 0, 24, 24); x.fillStyle = '#d4401c'; x.fillRect(0, 21, 24, 3);
    x.fillStyle = '#ffb53d'; x.font = '800 17px sans-serif'; x.textAlign = 'center'; x.textBaseline = 'middle';
    x.fillText((plain(title).trim()[0] || '?').toUpperCase(), 12, 11.500);
    return API.encodeBmp24x24(x.getImageData(0, 0, 24, 24).data);
  }

  function create(env) {
    var U = EP.Ui, h = U.h, dlg = null;

    function readDraft(id) { try { return JSON.parse(env.keep.get(id) || 'null') || {}; } catch (e) { return {}; } }
    function writeDraft(id, d) { env.keep.set(id, JSON.stringify(d)); }

    function nothing() { /* all that was typed is kept */ }
    var keep = nothing;                              // what was typed in the last moment, kept when the window is closed or the page is left
    window.addEventListener('pagehide', function () { keep(); });
    async function open() {
      var game = env.game(), acc = env.account();
      if (acc.user && !acc.mine.length) { await env.refreshMine(); acc = env.account(); }
      var b = env.bundle();
      if (!b.ok) { brokenImport(b); return; }
      var begin = null;
      dlg = U.open({ title: 'Publish ' + game.title, cls: 'dlg-publish', back: env.backTo(), build: function (body, close, d) { begin = form(body, d, game, b); }, focus: '.pb-title', onClose: function () { dlg = null; keep(); } });
      begin();
    }
    function brokenImport(b) {
      var r = (b.rows || []).filter(function (x) { return x && x.kind === 'import'; })[0];
      U.ask({ title: 'One thing first', text: r ? 'Line ' + r.line + ' of ' + r.path + ' asks for a file that is not there. Put it right, then publish.' : 'A file of this game asks for another one that is not there. Put it right, then publish.',
        buttons: r ? [{ label: 'Show me the line', value: 'go', kind: 'primary' }] : [], dismiss: 'Close' }).then(function (a) { if (a.value === 'go') env.goTo(r.path, r.line); });
    }

    function form(body, d, game, bundled) {
      var draft = readDraft(game.id), heads = API.parseCartHeaders(bundled.text), named = Words.boardsOf(bundled.text), bytes = new TextEncoder().encode(bundled.text).length;
      var timer = 0, busy = false, retried = false, asking = false, agreed = '', remix = /^\s*\/\/ remix of /.test(bundled.text);      // (a remix has the head lines of the game it was made from)
      var head = !remix && API.isValidSlug(heads.slug) ? heads.slug : '', typed = draft.typed !== undefined ? draft.typed : draft.live ? !!draft.news : draft.title !== undefined || draft.line !== undefined;
      // what goes out, typed or worked out
      var v = {
        title: draft.title !== undefined ? draft.title : plain((!remix && heads.title) || game.title).slice(0, MAX_TITLE),
        line: draft.line !== undefined ? draft.line : plain(heads.summary || '').slice(0, MAX_LINE),
        kind: draft.kind || (KINDS.some(function (k) { return k[0] === String(heads.tag || '').toUpperCase(); }) ? heads.tag.toUpperCase() : 'GAME'),
        news: draft.news !== undefined ? draft.news : plain(heads.changelog || '').slice(0, MAX_LINE),
        slug: draft.slug || head, shell: draft.shell || '', live: draft.live || '', out: draft.out, fresh: !!draft.fresh, was: draft.was || '', picture: null
      };
      if (draft.picture) { try { v.picture = API.base64ToBytes(draft.picture); } catch (e) { v.picture = null; } }
      if (!v.picture) v.picture = env.bestPicture();

      function save() {
        clearTimeout(timer); keep = nothing;
        writeDraft(game.id, { title: v.title, line: v.line, kind: v.kind, news: v.news, slug: v.slug, shell: v.shell, live: v.live, out: v.out, fresh: v.fresh || undefined, was: v.was || undefined, typed: typed, picture: v.picture && !v.letter ? API.bytesToBase64(v.picture) : undefined });
      }
      function saveSoon() { clearTimeout(timer); timer = setTimeout(save, 250); keep = save; }
      function slug() { return v.live || v.slug || addressOf(v.title); }
      function mine(address) { return env.account().mine.filter(function (c) { return c.slug === address; })[0] || null; }
      // the game in the Market this is the next version of, and, when that is not known, one of mine that is called the same
      function owned() { return v.live ? mine(v.live) : null; }
      function alike() {
        var t = plain(v.title).trim().toLowerCase();
        return v.live ? null : mine(slug()) || env.account().mine.filter(function (c) { return c.kind !== 'bootloader' && String(c.title).toLowerCase() === t; })[0] || null;
      }
      // from now on this is the update of o: what nobody typed here is as it is in the Market
      function adopt(o) {
        v.live = o.slug; v.fresh = false; v.was = ''; looked = looked && typed;
        if (!typed) fill(o);
      }
      function fill(o) {
        v.title = o.title || v.title; v.line = o.summary || ''; if (KINDS.some(function (k) { return k[0] === o.tag; })) v.kind = o.tag;
        inTitle.value = v.title; inLine.value = v.line;
        Array.prototype.forEach.call(chips.querySelectorAll('input'), function (r) { r.checked = r.value === v.kind; });
      }
      var filled = '';
      function settle() {
        if (!v.live && !v.fresh && head && mine(head)) adopt(mine(head));
        var o = owned();
        if (o && !typed && filled !== o.slug + o.version_code) { filled = o.slug + o.version_code; fill(o); }
      }
      // Only the name is the same: is it that game, or a new one?
      async function which(o) {
        if (asking) return;
        asking = true;
        var a = await U.ask({ title: 'Is it ' + o.title + '?', text: 'You have a game of that name in the Market, version ' + sayVersion(o.version) + '. Is this its next version, or another game?',
          buttons: [{ label: 'Update that game', value: 'update', kind: 'primary' }, { label: 'It is a new game', value: 'new' }], dismiss: 'Back' });
        asking = false;
        if (a.value === 'update') { adopt(o); save(); draw(); toNews(); }
        else if (a.value === 'new') asNew(o);
      }
      function toNews() { if (!document.documentElement.classList.contains('ph')) inNews.focus(); }      // (on a phone the keyboard would come up over it)
      function asNew(o) { v.was = o.slug; v.live = ''; v.slug = ''; v.out = undefined; v.fresh = true; save(); draw(); ownTitle(o); }
      function ownTitle(o) { mark('title', 'You have ' + o.title + ' in the Market. Give this one a title of its own: its address is made from it.'); inTitle.focus(); inTitle.select(); }
      function author() { var a = env.account(), o = owned(); return a.user ? (o && o.author && a.user.role === 'admin' ? o.author : a.user.handle.slice(0, MAX_AUTHOR)) : ''; }
      function about() {
        var a = env.account();
        return { title: plain(v.title).trim() || 'this', slug: slug(), kb: Math.ceil(bytes / 1024).toLocaleString('en-US'), bytes: bytes, name: a.user ? a.user.handle : '', kept: env.kept(), admin: !!(a.user && a.user.role === 'admin'), update: !!owned() };
      }

      // ---- the two sides ----
      var left = h('div', 'pb-look'), right = h('form', 'pb-form');
      right.noValidate = true;
      right.addEventListener('submit', function (e) { e.preventDefault(); main.click(); });
      left.appendChild(h('h3', '', 'In the Market'));
      var cardHost = h('div'); left.appendChild(cardHost);
      var small = h('p', 'pb-small'); left.appendChild(small);
      body.appendChild(left); body.appendChild(right);
      if (env.marketHost && env.marketHost()) right.appendChild(h('p', 'dlg-warn', 'This goes to ' + env.marketHost() + ', another Market than the Ember Market.'));

      function field(key, label, input, hint) {
        var f = h('div', 'pb-field'), l = h('label', '', label), id = 'pb-' + key;
        input.id = id; l.htmlFor = id; input.dataset.field = key;
        var err = h('p', 'pb-err'); err.id = id + '-err'; err.hidden = true; err.setAttribute('role', 'alert');
        f.appendChild(l); f.appendChild(input);
        if (hint) { var n = h('p', 'pb-hint', hint); n.id = id + '-hint'; f.appendChild(n); }
        f.appendChild(err);
        input.setAttribute('aria-describedby', (hint ? id + '-hint ' : '') + id + '-err');
        return f;
      }
      function textIn(cls, max, value, on) {
        var i = h('input', 'dlg-input ' + cls); i.type = 'text'; i.maxLength = max; i.value = value; i.autocomplete = 'off';
        i.addEventListener('input', function () { typed = true; on(i.value); say(''); mark(i.dataset.field, ''); draw(); saveSoon(); });
        return i;
      }
      // a sentence: the field grows with it; the letters left are said when few are left
      function lineIn(value, on) {
        var i = h('textarea', 'dlg-input is-line'), left = h('span', 'pb-left');
        i.rows = 1; i.maxLength = MAX_LINE; i.value = value; left.hidden = true;
        function fit() {
          i.style.height = 'auto'; i.style.height = i.scrollHeight + 2 + 'px';
          var n = MAX_LINE - i.value.length; left.hidden = n > 30; left.textContent = n === 1 ? '1 letter left' : n + ' letters left';
          if (!left.parentNode && i.parentNode) i.insertAdjacentElement('afterend', left);
        }
        i.addEventListener('keydown', function (e) { if (e.key === 'Enter') e.preventDefault(); });
        i.addEventListener('input', function () { if (/[\r\n]/.test(i.value)) i.value = i.value.replace(/\s*[\r\n]+\s*/g, ' '); typed = true; fit(); on(i.value); say(''); mark(i.dataset.field, ''); draw(); saveSoon(); });
        i.fit = fit;
        return i;
      }
      var now = h('p', 'pb-now'); now.hidden = true; right.appendChild(now);
      var inTitle = textIn('pb-title', MAX_TITLE, v.title, function (t) { v.title = t; });
      right.appendChild(field('title', 'Title', inTitle));
      var inLine = lineIn(v.line, function (t) { v.line = t; });
      inLine.placeholder = 'What do you do in it?';
      right.appendChild(field('line', 'One sentence about it', inLine));
      var inNews = lineIn(v.news, function (t) { v.news = t; });
      inNews.placeholder = 'New levels, a fixed jump...';
      var newsField = field('news', 'What is new?', inNews);
      right.insertBefore(newsField, now.nextSibling);              // (an update: what is new comes first, the rest is as it was)

      var pics = h('div', 'pb-pics'), file = h('input', 'sr'); file.type = 'file'; file.accept = 'image/*'; file.tabIndex = -1; file.setAttribute('aria-hidden', 'true');
      var again = U.btn('Take another', '', function () {
        var p = env.picture();
        if (!p) { mark('picture', 'The screen of the game is empty just now. Play a moment, then take it.'); return; }
        v.picture = p; v.letter = false; typed = true; mark('picture', ''); draw(); save();
      });
      again.dataset.field = 'picture';
      var pick = U.btn('Choose a file', '', function () { file.value = ''; file.click(); });
      file.addEventListener('change', function () {
        if (!file.files || !file.files[0]) return;
        fromFile(file.files[0]).then(function (p) { v.picture = p; v.letter = false; typed = true; mark('picture', ''); draw(); save(); },
          function () { mark('picture', 'This browser cannot read that file as a picture. A PNG, JPG or GIF works.'); });
      });
      pics.appendChild(again); pics.appendChild(pick); pics.appendChild(file);
      var picField = h('div', 'pb-field'), picErr = h('p', 'pb-err'); picErr.id = 'pb-picture-err'; picErr.hidden = true; picErr.setAttribute('role', 'alert');
      picField.appendChild(h('span', 'pb-label', 'Picture')); picField.appendChild(pics);
      var TAKEN = env.playsBeside() ? 'From the game as it runs. Play on to a moment you like, then take another.' : 'From the game as it runs.';
      var picHint = h('p', 'pb-hint', TAKEN), looked = !!draft.picture && !draft.theirs && typed; picField.appendChild(picHint);
      // an update: the picture the game has in the Market stays; one that has none gets one, and that is said
      function oldPicture(o) {
        if (looked || !o) return;
        looked = true;
        var was = v.picture;
        if (!o.has_icon && !o.icon_url) { picHint.textContent = o.title + ' has no picture in the Market yet, so it gets this one. ' + TAKEN; return; }
        env.oldPicture(o).then(function (p) { if (v.picture !== was && !v.letter) return; v.picture = p; v.letter = false; picHint.textContent = 'The one it has in the Market. Take another if you like.'; draw(); }, function () { /* the one just taken */ });
      }
      picField.appendChild(picErr);
      right.appendChild(picField);

      var kinds = h('fieldset', 'pb-field pb-kinds'), chips = h('div', 'chips'); kinds.appendChild(h('legend', 'pb-label', 'Kind of game'));
      KINDS.forEach(function (k) {
        var l = h('label', 'chip-pick'), r = h('input'); r.type = 'radio'; r.name = 'pb-kind'; r.value = k[0]; r.checked = k[0] === v.kind;
        r.addEventListener('change', function () { v.kind = k[0]; typed = true; draw(); save(); });
        l.appendChild(r); l.appendChild(h('span', '', k[1])); chips.appendChild(l);
      });
      kinds.appendChild(chips); right.appendChild(kinds);

      // ---- details ----
      var det = h('details', 'pb-more'); det.appendChild(h('summary', '', 'Details'));
      var inSlug = h('input', 'dlg-input'); inSlug.type = 'text'; inSlug.maxLength = 32; inSlug.spellcheck = false; inSlug.autocapitalize = 'none';
      inSlug.addEventListener('input', function () { v.slug = inSlug.value.trim(); mark('slug', ''); say(''); draw(); saveSoon(); });
      var slugField = field('slug', 'Address in the Market', inSlug, 'Made from the title. Once the game is out it stays.');
      var inShell = h('select', 'dlg-input');
      [['', 'What the code asks for (' + (heads.shell === 'plus' ? 'Pocket Plus' : 'Pocket') + ')'], ['pocket', 'Pocket'], ['plus', 'Pocket Plus, with two sticks']].forEach(function (o) { var op = h('option', '', o[1]); op.value = o[0]; inShell.appendChild(op); });
      inShell.value = v.shell;
      inShell.addEventListener('change', function () { v.shell = inShell.value; mark('shell', ''); save(); draw(); });
      det.appendChild(slugField); det.appendChild(field('shell', 'Handheld', inShell));
      var facts = h('p', 'pb-hint'); det.appendChild(facts);
      var other = U.btn('', 'quiet', function () { var o = owned(), w = v.was && mine(v.was); if (o) asNew(o); else if (w) { adopt(w); mark('title', ''); save(); draw(); toNews(); } }); other.dataset.act = 'other'; det.appendChild(other);
      if (env.pretendScores) {
        var ps = h('label', 'dlg-choice'), pc = h('input'); pc.type = 'checkbox'; pc.checked = env.pretendScores.get();
        pc.addEventListener('change', function () { pc.checked = env.pretendScores.set(pc.checked); });
        ps.appendChild(pc); ps.appendChild(h('span', '', 'Try the scoreboard here with made-up scores (nothing is sent)')); det.appendChild(ps);
      }
      det.appendChild(U.btn('Save as a Market file', 'quiet', function () {
        var p = payload(), no = check(p, Object.assign(about(), { update: true }));
        if (no) { tell(no); return; }
        env.saveFile(p.slug + '-market.json', JSON.stringify(p, null, 2) + '\n'); say('Saved ' + p.slug + '-market.json.', 'ok');
      }));
      right.appendChild(det);

      // ---- the foot: one button that says what happens ----
      var foot = d.foot(), said = h('p', 'pb-said'); said.setAttribute('role', 'status');
      var main = U.btn('Publish', 'main', go); main.dataset.act = 'publish';
      var how = h('p', 'pb-how'); how.hidden = true;             // what the button will do to somebody who is not signed in
      foot.appendChild(said); foot.appendChild(how); foot.appendChild(main);
      function say(t, kind) { said.textContent = t || ''; said.className = 'pb-said' + (kind ? ' is-' + kind : ''); }
      function mark(key, text) {
        var err = d.card.querySelector('#pb-' + key + '-err'), input = d.card.querySelector('[data-field="' + key + '"]');
        if (err) { err.textContent = text || ''; err.hidden = !text; }
        if (input && input.tagName !== 'BUTTON') { if (text) input.setAttribute('aria-invalid', 'true'); else input.removeAttribute('aria-invalid'); }
      }
      function tell(w) {
        if (w.field) {
          if (w.field === 'slug' || w.field === 'shell') det.open = true;
          mark(w.field, w.text); say('');
          var input = d.card.querySelector('[data-field="' + w.field + '"]');
          if (input) { input.scrollIntoView({ block: 'nearest' }); input.focus(); }
        } else say(w.text, 'bad');
      }

      function draw() {
        settle();
        var a = env.account(), o = owned(), title = plain(v.title).trim(), w = !o && v.fresh && v.was ? mine(v.was) : null;
        oldPicture(o);
        var n = nextVersion(o ? o.version_code : 0);
        cardHost.textContent = '';
        var pic = h('canvas', 'gm-pic'); if (!v.picture || v.letter) { v.letter = true; v.picture = letterPicture(title || game.title); } drawPicture(pic, v.picture);
        cardHost.appendChild(API.card({ title: title || 'Your title', author: author() || 'your name', summary: plain(v.line).trim() || 'One sentence about it.', tag: v.kind, version: n.version, shell: shellNow() }, pic));
        small.textContent = '';
        var lc = h('canvas', 'pb-lc'), off = drawPicture(lc, v.picture, true);
        if (off > 60) { small.appendChild(lc); small.appendChild(h('span', '', 'On the handheld the picture gets the console\'s 16 colours.')); }
        var typed = v.title + v.line + v.news, shown = plain(typed);
        if (typed !== shown && typed.normalize('NFC') !== shown) say('The Market has plain letters only, so a few signs look different there: see the card.');
        d.title(o ? 'Update ' + o.title : 'Publish ' + (title || 'your game'));
        newsField.hidden = now.hidden = !o;
        now.textContent = o ? 'Version ' + sayVersion(o.version) + ' is in the Market. This will be version ' + sayVersion(n.version) + '.' : '';
        other.hidden = !o && !w; other.textContent = o ? 'Publish as a new game instead' : w ? 'It is the next version of ' + w.title + ' after all' : '';
        inLine.fit(); inNews.fit();
        if (document.activeElement !== inSlug) inSlug.value = slug();
        inSlug.readOnly = !!v.live || !!o;
        facts.textContent = 'Version ' + sayVersion(n.version) + '. ' + (bundled.included.length === 1 ? '1 file' : bundled.included.length + ' files') + ', ' + about().kb + ' KB.' + (a.user ? ' Published as ' + a.user.handle + '.' : '')
          + (named.boards.length ? ' Scoreboards: ' + named.boards.map(function (b) { return b.label; }).join(', ') + '.' : '');
        main.textContent = busy ? 'Publishing...' : !a.online ? 'Try again' : a.user ? (o ? 'Publish update' : 'Publish') : 'Sign in to publish';
        main.disabled = busy || (a.online && !a.user && !a.providers.length);
        how.hidden = !(a.online && !a.user && a.providers.length);
        how.textContent = how.hidden ? '' : 'You sign in with ' + a.providers.map(function (p) { return p.name; }).join(' or ') + '. What you wrote here stays.';
        if (!said.textContent) {
          if (!a.online) say(OFFLINE.replace('press the button again', 'try again when you are'), 'bad');
          else if (!a.user && !a.providers.length) say('Nobody can sign in on this site, so it cannot publish. Under Details you can save the game as a Market file.', 'bad');
          else if (o && v.out && o.sha256 && o.sha256 !== v.out.sha && o.version_code > v.out.code) say('The Market has version ' + sayVersion(o.version) + ' already, sent from somewhere else. What you publish here takes its place. To look at it first, open it under My games.', 'bad');
          else if (env.errors() > 0) say(broken(), 'bad');
          else if (API.hasUnconditionalTickLbSubmit(bundled.text)) say('The game sends a score 60 times a second. Send it once, when a round ends, or the scoreboard will refuse it.', 'bad');
          else if (named.hint) say('A hint: ' + named.hint + '. If it is only a note, go on.');
        }
      }
      function broken() { return 'The code has ' + (env.errors() === 1 ? '1 error' : env.errors() + ' errors') + ': whoever plays it gets that, not the game.'; }
      function shellNow() { return v.shell || (heads.shell === 'plus' ? 'plus' : 'pocket'); }
      function payload() {
        var o = owned(), n = nextVersion(o ? o.version_code : 0), p = {
          kind: 'game', slug: slug(), title: plain(v.title).trim(), author: author() || 'Author', tag: v.kind, version: n.version, version_code: n.version_code,
          min_runtime_version: heads.min_runtime_version > 0 ? heads.min_runtime_version : 10000, summary: plain(v.line).trim(), changelog: o ? plain(v.news).trim() : '', shell: shellNow(), source: bundled.text };
        if (v.picture) p.icon_bmp_base64 = API.bytesToBase64(v.picture);
        return p;
      }

      // The last press of an update asks once more: what happens to those who play it, and what would be lost.
      var oldText = null;
      function textOf(o) { if (!oldText || oldText.slug !== o.slug + o.version_code) oldText = { slug: o.slug + o.version_code, text: env.oldText(o).then(function (r) { return r && r.ok ? r.text : ''; }, function () { return ''; }) }; return oldText.text; }
      async function sure(o, p) {
        var key = o.slug + o.version_code + p.version, lost = [], V = 'version ' + sayVersion(o.version);
        if (agreed === key) return true;                // (sent once more after an error: it was said already)
        main.disabled = true;
        p.sha256 = await API.sha256Hex(new TextEncoder().encode(p.source));
        if (env.errors() > 0) lost.push(broken());
        if (p.sha256 === o.sha256) lost.push('Nothing has changed in the game since ' + V + '.');
        else {
          var was = Words.boardsOf(await Promise.race([textOf(o), new Promise(function (ok) { setTimeout(function () { ok(''); }, 4000); })])).boards;
          was.forEach(function (b) {
            var is = named.boards.filter(function (x) { return x.board === b.board; })[0];
            if (!is) lost.push('The scoreboard ' + b.label + ' is gone from it: nobody sees those scores any more.');
            else if (is.kind !== b.kind) lost.push('The scoreboard ' + b.label + ' counts something else now than in ' + V + ': the scores that are there do not fit it.');
          });
        }
        if (v.out && o.sha256 && o.sha256 !== v.out.sha && o.version_code > v.out.code) lost.push('V' + V.slice(1) + ' was sent from somewhere else, and what is here does not come from it.');
        if ((o.has_icon || o.icon_url) && v.letter) lost.push('V' + V.slice(1) + ' has a picture, this one has none and gets a letter.');
        var a = await U.ask({ title: 'Update ' + o.title + '?', text: 'Everybody who opens it gets version ' + sayVersion(p.version) + ' from now on. Its link, scores and stars stay.' + (lost.length ? '\n\n' + lost.join('\n\n') : ''),
          buttons: [{ label: 'Publish update', value: 'yes', kind: 'primary' }], dismiss: 'Not yet' });
        main.disabled = false;
        if (a.value === 'yes') agreed = key;
        return a.value === 'yes';
      }

      async function go() {
        var a = env.account();
        say('');
        if (!a.online) { main.disabled = true; say('Looking for the Market...'); await env.refreshAccount(); say(''); draw(); return; }
        if (!a.user) { save(); env.signIn(); return; }
        var like = alike();
        if (like) { if (v.fresh) ownTitle(like); else which(like); return; }
        var p = payload(), no = check(p, about()), o = owned();
        if (no) { tell(no); return; }
        save();
        if (o && !(await sure(o, p))) { main.focus(); return; }
        busy = true; draw();
        say('Sending ' + p.title + '...');
        var resp = null, doc = null;
        try {
          p.sha256 = await API.sha256Hex(new TextEncoder().encode(p.source));
          resp = await env.send(p);
          try { doc = await resp.json(); } catch (e) { doc = null; }
        } catch (e) { busy = false; say(''); draw(); say(OFFLINE, 'bad'); return; }
        busy = false;
        if (resp.ok && doc && doc.ok && doc.cart) {
          v.live = doc.cart.slug; v.news = ''; v.slug = ''; v.fresh = false; v.was = ''; typed = false; v.out = { code: doc.cart.version_code || p.version_code, sha: doc.cart.sha256 || p.sha256, here: p.sha256 }; save();
          await env.refreshMine(); env.published(doc.cart);
          done(body, d, doc.cart, v.picture, !!(p.version_code > 10000));
          return;
        }
        var w = words(resp.status, doc && doc.error, about());
        if (w.act === 'signin') { await env.refreshAccount(); }
        if (w.act === 'again' && w.known && !retried && /CSRF|version_code/.test(String(doc && doc.error))) {   // put right by looking again: done once without asking
          retried = true; await env.refreshAccount(); draw(); return go();
        }
        draw(); tell(w);
        if (!w.field) main.focus();
      }

      draw();
      return function () {                            // once the window stands
        if (owned()) { toNews(); textOf(owned()); } else if (env.account().user && alike() && !v.fresh) which(alike());
        if (env.account().user) env.refreshMine().then(function () { if (!busy && dlg === d && !said.textContent) draw(); });      // (it may have been published from somewhere else meanwhile)
      };
    }

    // ---- it is out ----
    function done(body, d, cart, picture, update) {
      body.textContent = '';
      body.classList.add('pb-done');
      var waits = cart.status === 'pending', held = cart.status === 'rejected' || cart.status === 'delisted';
      d.title(held ? 'Not in the Market' : waits ? 'Sent: it is being looked at' : update ? 'The update is out' : cart.title + ' is in the Market');
      var pic = h('canvas', 'gm-pic'), side = h('div'), acts = h('div', 'pb-acts');
      drawPicture(pic, picture);
      body.appendChild(API.card(cart, pic)); body.appendChild(side);
      side.appendChild(h('p', 'dlg-text', held ? 'The people who run the Market keep this game back.' + (cart.review_note ? ' They wrote: "' + cart.review_note + '"' : ' Ask them why.') + ' Your new version is stored with them.'
        : waits ? 'Somebody looks at a game before everybody can see it. That takes a little while: My games tells you how far it is.' : 'Everybody can find it now. This is its link:'));
      d.foot().remove();
      var link = env.cartLink(cart.slug), box = h('input', 'dlg-input pb-link'); box.type = 'text'; box.readOnly = true; box.value = link; box.setAttribute('aria-label', 'Link to the game');
      box.addEventListener('focus', function () { box.select(); });
      if (!held) {
        side.appendChild(box);
        var copy = U.btn('Copy link', 'main', function () { env.copyOut(copy, 'Copy link', link); }); copy.dataset.act = 'copy';
        acts.appendChild(copy);
      }
      var see = U.btn(waits || held ? 'My games' : 'See it in the Market', '', function () { d.close('quiet'); if (waits || held) env.openMine(); else env.openMarket(cart.slug); });
      see.dataset.act = 'see';
      acts.appendChild(see); side.appendChild(acts);
      (acts.querySelector('.tb-main') || see).focus();
    }

    return { open: open, isOpen: function () { return !!dlg; } };
  }

  EP.Publish = { create: create, words: words, check: check, plain: plain, addressOf: addressOf, nextVersion: nextVersion, sayVersion: sayVersion, kindWord: kindWord, KINDS: KINDS, TROUBLE: TROUBLE, drawPicture: drawPicture, screenPicture: screenPicture };
  if (typeof module === 'object' && module && module.exports) module.exports = EP.Publish;
})();
