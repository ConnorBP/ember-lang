/* EP.MyPublished: the games one has in the Market, in the browser one is in. Somebody who published from another computer, or whose agent did, finds them under My games and opens
 * them as games of their own: the real files again, and the address in the Market with them, so that Publish sends an update to the same place.
 *   create(env) -> { look(), open(slug) }         (env: see app.js, installMyPublished)
 *   judge(entry, out, sha) -> how                 pure: how the game here stands to the one in the Market (my_published_test)
 *   say(entry, how) -> a line for the list; ask(entry, how, copy) -> what is asked before the Market's version is opened over the one here
 * What is kept of a published game (the record `publish:ID`, ui_publish.js) says since when it is the same: out = { code, sha, here }: the Market's version number and SHA-256 when this
 * browser sent or fetched it, and the SHA-256 of the game here at that moment. Nothing is overwritten in silence: what was changed here stays as a game of its own. */
(function () {
  'use strict';
  var EP = typeof window !== 'undefined' ? (window.EP = window.EP || {}) : {};

  // same: nothing differs. changed: only here. newer: only in the Market. both: here and there. differs: nobody knows who was first (it was published before this was kept).
  function judge(m, out, sha) {
    if (sha && sha === m.sha256) return 'same';
    if (!out || !out.here || !out.sha) return 'differs';
    var here = sha !== out.here, there = m.sha256 !== out.sha && !(m.version_code < out.code);      // (a list that is a minute late does not know the version that was sent just now)
    return here && there ? 'both' : there ? 'newer' : here ? 'changed' : 'same';
  }
  function version(m) { return EP.Publish ? EP.Publish.sayVersion(m.version) : String(m.version || '').replace(/(\.0)+$/, ''); }
  function say(m, how) {
    var v = version(m), st = m.status || 'active';
    if (how === 'changed') return 'Changed here since version ' + v;
    if (how === 'newer') return 'The Market has a newer version: ' + v;
    if (how === 'both') return 'Changed here, and the Market has version ' + v;
    if (how === 'differs') return 'Not the same as version ' + v + ' in the Market';
    return st === 'pending' ? 'Being looked at, version ' + v : st === 'rejected' ? 'Kept back by the Market' : st === 'delisted' ? 'Taken off the Market' : 'In the Market, version ' + v;
  }
  function ask(m, how, copy) {
    var v = version(m);
    return how === 'newer' ? 'Nothing was changed here since the version before. Open version ' + v + '?'
      : (how === 'both' ? 'You changed it here, and version ' + v + ' came from somewhere else.' : 'The one here is not the same as version ' + v + '.') + ' If you open version ' + v + ', what is here now stays under My games as ' + copy + '.';
  }
  function cannot(m) {
    return m.status === 'pending' ? 'It is still being looked at. You can open it here as soon as it is in the Market.' : 'It is not in the Market now, so it cannot be opened from there.';
  }

  function create(env) {
    // the record of a game here: what the publish page keeps
    function record(id) { try { return JSON.parse(env.kept(id) || 'null') || {}; } catch (e) { return {}; } }
    function keep(id, d) { env.keep(id, JSON.stringify(d)); }

    // The game here that is this one of the Market: the one that was sent from here or fetched, else the one Publish would send to that address (its rule: the title makes it).
    function twin(m) {
      var own = env.games(), hit = function (f) { return own.filter(f).sort(function (a, b) { return b.at - a.at; })[0] || null; };
      return hit(function (g) { return record(g.id).live === m.slug; })
        || hit(function (g) { var d = record(g.id); return !d.live && !d.fresh && (d.slug || env.addressOf(d.title !== undefined ? d.title : g.title)) === m.slug; });
    }
    async function stand(m) {
      var g = twin(m), row = { slug: m.slug, title: m.title || m.slug, entry: m, id: g ? g.id : '', how: '', at: Date.parse(m.published_at || m.updated_at || '') || 0 };
      if (g) {
        var sha = null, d = record(g.id);
        try { sha = await env.sha256(env.textOf(g.id)); } catch (e) { sha = null; }      // (an import is broken: it has no whole text)
        row.how = judge(m, d.out, sha);
        if (sha && sha === m.sha256 && (!d.out || d.out.sha !== sha || d.out.here !== sha)) { d.live = m.slug; d.out = { code: m.version_code, sha: sha, here: sha }; if (d.title === undefined) d.title = m.title; if (d.line === undefined) d.line = m.summary || ''; if (!d.kind) d.kind = m.tag; keep(g.id, d); }
      }
      row.say = say(m, row.how);
      return row;
    }
    // (the list that was just shown opens its games at once; what is asked for is checked against its SHA-256 anyway)
    var last = null;
    async function mine(fresh) {
      if (!fresh && last && Date.now() - last.at < 120000) return last.r;
      var r = await env.mine();
      last = r.state === 'in' ? { at: Date.now(), r: r } : null;
      return r;
    }
    function inList(r, slug) { return (r.state === 'in' && r.carts.filter(function (c) { return c && c.slug === slug; })[0]) || null; }
    // -> { state: 'in', rows } | { state: 'out', ways } | { state: 'away', text? }
    async function look() {
      var r = await mine(true);
      if (r.state !== 'in') return r;
      var rows = [];
      for (var i = 0; i < r.carts.length; i++) if (r.carts[i] && r.carts[i].slug && r.carts[i].kind !== 'bootloader') rows.push(await stand(r.carts[i]));
      rows.sort(function (a, b) { return b.at - a.at; });
      return { state: 'in', rows: rows };
    }

    // Opens the game at this address as one's own -> its id here, or '' (the person went back, or it did not work and that was said)
    async function open(slug) {
      var r = await mine(), m = inList(r, slug);
      if (!m) { await env.tell('It cannot be opened just now', r.state === 'in' ? 'The Market does not count this game as yours any more.' : r.state === 'out' ? 'You are not signed in any more. Sign in, then try once more.' : r.text || 'The Market cannot be reached. Are you online?'); return ''; }
      var row = await stand(m);
      if (row.id && (row.how === 'same' || row.how === 'changed')) { env.open(row.id); return row.id; }
      var copy = row.id && row.how !== 'newer' ? env.copyName(row.id) : '';
      if (row.id) {
        var a = await env.ask('The Market has version ' + version(m) + ' of ' + row.title, ask(m, row.how, copy), 'Open version ' + version(m), 'Open the one here');
        if (a === 'here') { env.open(row.id); return row.id; }
        if (a !== 'market') return '';
      }
      return bring(m, row);
    }
    async function bring(m, row) {
      var quiet = (m.status || 'active') !== 'active', again = false, get = async function (on) {
        var t = await env.text(m, on), now = t.ok || again ? null : inList(await mine(true), m.slug);
        again = true;
        if (!now || now.sha256 === m.sha256) return t;
        m = now; return env.text(m, on);               // it was published anew since the list was asked for
      };
      var got = quiet ? await get(function () { /* no sign */ }) : await env.underSign(m, get);
      if (!got) return '';
      if (!got.ok) { await env.tell(row.title + ' cannot be opened here', quiet ? cannot(m) : got.error); return ''; }
      var files = env.split(got.text), pic = await env.picture(m), id = row.id;
      if (id) { if (row.how !== 'newer' && !env.copy(id)) { env.signOff(); return ''; } if (!env.replace(id, files, m)) { env.signOff(); return ''; } } else id = env.make(files, m);
      if (!id) { env.signOff(); return ''; }
      var here = null; try { here = await env.sha256(env.textOf(id)); } catch (e) { here = m.sha256; }
      keep(id, { title: m.title, line: m.summary || '', kind: m.tag, news: '', slug: '', shell: m.shell === 'plus' ? 'plus' : '', live: m.slug, picture: pic || undefined, theirs: pic ? 1 : undefined, out: { code: m.version_code, sha: m.sha256, here: here } });
      env.opened(id, m);
      return id;
    }
    return { look: look, open: open };
  }

  EP.MyPublished = { create: create, judge: judge, say: say, ask: ask };
  if (typeof module === 'object' && module && module.exports) module.exports = EP.MyPublished;
})();
