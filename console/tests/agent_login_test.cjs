#!/usr/bin/env node
// agent_login_test.cjs [REPO]: "let my coding agent publish one game": the kit's login, publish and logout against the local Market server
// (tools/market/server.cjs, which serves the staged site too), with a person who signs in with the dev sign-in, reads the code and says yes or no.
// Shared rules (tools/market/agent_grants.cjs) are tried directly as well. Every refusal has a CONTROL: the same request, made right, must work,
// so that a refusal is shown to come from the rule and not from a broken request. Nothing leaves 127.0.0.1. ASCII only.
'use strict';
const fs = require('fs');
const path = require('path');
const { KIT, SITE_DIR, scratch, check, finish, fresh, write, run, LAMP } = require('./agent_kit_lib.cjs');
const { createMarketServer } = require(path.join(__dirname, '..', '..', 'tools', 'market', 'server.cjs'));
const AG = require(path.join(__dirname, '..', '..', 'tools', 'market', 'agent_grants.cjs'));

(async () => {
  const srv = createMarketServer({ cartsDir: path.join(scratch, 'carts'), staticWebDir: SITE_DIR, sessionSecret: 'test-session-secret-32-bytes-minimum-key', rateLimitMax: 200, env: { EMBER_ALLOW_DEV_AUTH: '1' } });
  await new Promise((r) => srv.listen(0, '127.0.0.1', r));
  const port = srv.address().port, SITE = 'http://127.0.0.1:' + port + '/';
  const cache = fresh('cache');
  const http = async (method, p, body, headers) => {
    const r = await fetch(SITE.slice(0, -1) + p, { method, redirect: 'manual', headers: Object.assign(body === undefined ? {} : { 'content-type': 'application/json' }, headers || {}), body: body === undefined ? undefined : JSON.stringify(body) });
    let j = null, text = '';
    try { text = await r.text(); j = JSON.parse(text); } catch { /* not JSON */ }
    return { status: r.status, json: j || {}, text, headers: r.headers };
  };
  const cookiesOf = (h) => (h.getSetCookie ? h.getSetCookie() : []).map((c) => c.split(';')[0]).join('; ');
  // a person who signs in (the dev sign-in of the local server)
  const person = async (handle) => {
    const l = await http('GET', '/api/v1/auth/login?provider=dev&handle=' + handle + '&return_to=' + encodeURIComponent('/agent/login'));
    const c1 = cookiesOf(l.headers);
    const loc = new URL(l.headers.get('location'), SITE);
    const cb = await http('GET', loc.pathname + loc.search, undefined, { cookie: c1 });
    const cookie = cookiesOf(cb.headers);
    const me = await http('GET', '/api/v1/auth/me', undefined, { cookie });
    return { cookie, csrf: me.json.csrf_token, authed: !!me.json.authenticated };
  };
  const asPerson = (P, method, p, body) => http(method, p, body, { cookie: P.cookie, 'x-csrf-token': P.csrf });

  const proj = fresh('agentproj');
  write(path.join(proj, 'game', 'main.ember'), LAMP);
  const kit = (args, o) => run(KIT, args, Object.assign({ cwd: proj, cache, site: SITE }, o || {}));
  // the kit keeps the pass and the waiting code in its private cache folder, outside every project: one file for each site and project folder
  const placeOf = (dir, name) => path.join(cache, 'passes', require('crypto').createHash('sha256').update(new URL(SITE).origin + '\0' + fs.realpathSync(dir)).digest('hex').slice(0, 32) + '-' + name);
  const passPath = placeOf(proj, 'agent-pass.json'), pendPath = placeOf(proj, 'agent-login.json');
  const mode = (f) => (fs.statSync(f).mode & 0o777).toString(8);

  console.log('-- the page and the code');
  const page = await http('GET', '/agent/login');
  check(page.status === 200 && /Only go on if YOU asked an agent/.test(page.text) && !/<script[^>]*src=["']?https?:/.test(page.text), 'the login page is served and says, in plain words, to go on only if the person asked an agent');
  const alice = await person('alice');
  check(alice.authed && !!alice.csrf, 'a person can sign in (dev sign-in)');

  const l1 = await kit(['login', '--slug', 'lampgame']);
  const code = (/enter ([A-Z2-9]{4}-[A-Z2-9]{4})\./.exec(l1.out) || [])[1];
  check(l1.code === 0 && !!code && /Open http:\/\/127\.0\.0\.1:\d+\/agent\/login and enter/.test(l1.out) && /ONE game/.test(l1.out) && /Only go on if you asked me/.test(l1.out), 'login --slug: prints the words for the person with the address and the code (' + code + ')');
  check(fs.existsSync(pendPath) && mode(pendPath) === '600', 'the waiting code is kept with mode 0600 (' + (fs.existsSync(pendPath) ? mode(pendPath) : 'missing') + ')');
  const w0 = await kit(['login', '--wait', '--seconds', '5']);
  check(w0.code === 2 && /not answered yet/.test(w0.out), 'login --wait before the person answers: says so, exit 2');

  console.log('-- the person looks and says yes');
  const noSess = await http('POST', '/api/v1/agent/device/lookup', { user_code: code });
  const noCsrf = await http('POST', '/api/v1/agent/device/lookup', { user_code: code }, { cookie: alice.cookie });
  const bad = await asPerson(alice, 'POST', '/api/v1/agent/device/lookup', { user_code: 'ZZZZ-ZZZZ' });
  const look = await asPerson(alice, 'POST', '/api/v1/agent/device/lookup', { user_code: code.toLowerCase().replace('-', ' ') });
  check(noSess.status === 401 && noCsrf.status === 403 && bad.status === 400 && look.status === 200 && look.json.slug === 'lampgame' && look.json.minutes === 60, 'lookup needs a session and the CSRF token; a wrong code is refused; the right one shows the game name and 60 minutes (typed as "' + code.toLowerCase().replace('-', ' ') + '")');
  const noApprove = await http('POST', '/api/v1/agent/device/decide', { user_code: code, approve: true }, { cookie: alice.cookie });
  check(noApprove.status === 403, 'deciding without the CSRF token is refused');
  const yes = await asPerson(alice, 'POST', '/api/v1/agent/device/decide', { user_code: code, approve: true });
  check(yes.status === 200 && yes.json.state === 'approved', 'the person says yes');
  const w1 = await kit(['login', '--wait', '--seconds', '10', '--json']);
  const pass = JSON.parse(fs.readFileSync(passPath, 'utf8')).pass;
  check(w1.code === 0 && /"state":\s*"approved"/.test(w1.out) && !w1.out.includes(pass) && !w1.err.includes(pass) && !/epa1\./.test(w1.out + w1.err), 'login --wait: gets the pass; neither the text nor the JSON nor stderr holds it');
  check(mode(passPath) === '600' && !fs.existsSync(pendPath) && /^epa1\.[0-9a-f]{16}\.[0-9a-f]{16}\.[0-9a-f]{64}$/.test(pass), 'the pass is kept with mode 0600, the waiting code is gone, and it has the expected shape');
  check(JSON.parse(w1.out).handle === 'alice' && JSON.parse(fs.readFileSync(passPath, 'utf8')).handle === 'alice', 'login --wait tells who the person is signed in as (alice): the game will appear in public under that name');
  check(fs.existsSync(passPath) && !fs.existsSync(path.join(proj, '.ember-kit', 'agent-pass.json')) && !fs.existsSync(path.join(proj, '.ember-kit', 'agent-login.json')) && (fs.statSync(path.join(cache, 'passes')).mode & 0o077) === 0, 'the pass lies in the kit\'s private cache folder (mode 0700), not in the project: git never sees it and no file of a project can name it');
  const st = await kit(['login', '--status']);
  check(/there is a pass to publish "lampgame"/.test(st.out) && !st.out.includes(pass), 'login --status says a pass exists and does not show it');

  console.log('-- publish');
  const bareSite = await kit(['publish', 'game', '--title', 'Lamp Catcher', '--summary', 'Catch the lamps.'], { site: 'http://127.0.0.1:1/' });
  check(bareSite.code !== 0, 'control: against another site the command does not succeed');
  const otherOrigin = JSON.parse(fs.readFileSync(passPath, 'utf8'));
  fs.writeFileSync(passPath, JSON.stringify(Object.assign({}, otherOrigin, { origin: 'http://127.0.0.1:1' })));
  const wrongSite = await kit(['publish', 'game', '--title', 'Lamp Catcher', '--summary', 'Catch the lamps.']);
  check(wrongSite.code === 1 && /no pass for http:\/\/127\.0\.0\.1:\d+/.test(wrongSite.out), 'a pass made by another site is not used on this one');
  fs.writeFileSync(passPath, JSON.stringify(otherOrigin));
  const noSum = await kit(['publish', 'game', '--title', 'Lamp Catcher']);
  check(noSum.code !== 0 && /--summary/.test(noSum.out + noSum.err), 'publish without a sentence is refused with a word about it');
  const pFlat = await kit(['publish', 'game', '--title', 'Lamp Catcher', '--summary', 'Catch the falling lamps before the night ends.']);
  const noneYet = await http('GET', '/api/v1/carts/lampgame.json');
  check(pFlat.code === 1 && /publish: not yet\. Ground: flat or shader\?/.test(pFlat.out) && /--flat/.test(pFlat.out) && noneYet.status === 404, 'publish: a game with no @shader is asked about its ground and nothing goes out without --flat (then the next check publishes it with --flat)');
  const p1 = await kit(['publish', 'game', '--title', 'Lamp Catcher', '--summary', 'Catch the falling lamps before the night ends.', '--flat']);
  check(p1.code === 0 && /is on the Market/.test(p1.out) && new RegExp('/\\?cart=lampgame').test(p1.out) && !p1.out.includes(pass) && !p1.err.includes(pass), 'publish: the game is on the Market and the short link is given (' + p1.out.split('\n').slice(0, 2).join(' | ').slice(0, 160) + ')');
  const cat = await http('GET', '/api/v1/carts/lampgame.json');
  check(cat.status === 200 && cat.json.cart && cat.json.cart.version === '1.0.0' && cat.json.cart.author === 'alice' && cat.json.cart.has_icon === true, 'the catalog has it: version 1.0.0, the author is the person who said yes, with an icon from a play (' + JSON.stringify(cat.json.cart && { v: cat.json.cart.version, a: cat.json.cart.author, i: cat.json.cart.has_icon }) + ')');
  const p2 = await kit(['publish', 'game', '--title', 'Lamp Catcher', '--summary', 'Catch the falling lamps before the night ends.', '--changelog', 'Faster lamps.', '--flat']);
  const cat2 = await http('GET', '/api/v1/carts/lampgame.json');
  check(p2.code === 0 && /\(an update\)/.test(p2.out) && cat2.json.cart.version === '1.0.1' && cat2.json.cart.version_code > cat.json.cart.version_code, 'a second publish is an update: 1.0.1, the version count goes up');

  console.log('-- what the pass may not do (each with its control)');
  const raw = async (over) => http('POST', '/api/v1/carts', Object.assign({ slug: 'lampgame', title: 'X', summary: 's', version: '1.0.2', version_code: 99999, source: LAMP }, over || {}), { authorization: 'Bearer ' + pass });
  const okRaw = await raw();
  check(okRaw.status === 200 || okRaw.status === 201, 'control: a plain publish of its own game with the pass works (' + okRaw.status + ' ' + (okRaw.json.error || '') + ')');
  const other = await raw({ slug: 'othergame', version_code: 1, version: '1.0.0' });
  check(other.status === 403 && /only the game "lampgame"/.test(other.json.error || ''), 'another game name is refused (' + other.status + ')');
  const boot = await raw({ kind: 'bootloader', version_code: 100000 });
  const signed = await raw({ pubkey: 'ab'.repeat(32), signature: 'cd'.repeat(64), version_code: 100001 });
  const offic = await raw({ official: true, version_code: 100002 });
  check(boot.status === 403 && signed.status === 403 && offic.status === 403, 'a bootloader, a signature and an "official" claim are refused');
  const mixed = await http('POST', '/api/v1/carts', { slug: 'lampgame', title: 'X', summary: 's', version: '1.0.9', version_code: 100003, source: LAMP }, { authorization: 'Bearer ' + pass.slice(0, -1) + (pass.endsWith('0') ? '1' : '0') });
  const none = await http('POST', '/api/v1/carts', { slug: 'lampgame', title: 'X', summary: 's', version: '1.0.9', version_code: 100003, source: LAMP });
  check(mixed.status === 401 && none.status === 401, 'a pass with one wrong character, and no pass at all, are refused (401)');
  const meP = await http('GET', '/api/v1/auth/me', undefined, { authorization: 'Bearer ' + pass });
  const myc = await http('GET', '/api/v1/my-carts', undefined, { authorization: 'Bearer ' + pass });
  const stats = await http('GET', '/api/v1/admin/stats', undefined, { authorization: 'Bearer ' + pass });
  check(meP.json.authenticated !== true && myc.status === 401 && (stats.status === 401 || stats.status === 403), 'the pass is nothing on any other route: not a session, not my-carts, not admin');
  const star = await http('POST', '/api/v1/carts/lampgame/star', {}, { authorization: 'Bearer ' + pass });
  check(star.status === 401, 'the pass cannot star, sign out or change anything else (star: ' + star.status + ')');

  console.log('-- the person ends it');
  const list = await asPerson(alice, 'GET', '/api/v1/agent/passes');
  const id = list.json.passes && list.json.passes[0] && list.json.passes[0].id;
  const bob = await person('bob');
  const bobList = await asPerson(bob, 'GET', '/api/v1/agent/passes');
  const bobEnd = await asPerson(bob, 'DELETE', '/api/v1/agent/passes/' + id);
  check(list.status === 200 && list.json.passes.length === 1 && bobList.json.passes.length === 0, 'the list shows the person their own pass and nobody else\'s');
  const still = await raw({ version: '1.1.0', version_code: 100010 });
  check(bobEnd.status === 404 && (still.status === 200 || still.status === 201), 'control: another person "ending" that pass changes nothing (they only reach their own)');
  const noCsrfEnd = await http('DELETE', '/api/v1/agent/passes/' + id, undefined, { cookie: alice.cookie });
  const end = await asPerson(alice, 'DELETE', '/api/v1/agent/passes/' + id);
  const after = await raw({ version: '1.1.1', version_code: 100011 });
  check(noCsrfEnd.status === 403 && end.status === 200 && after.status === 401, 'ending needs the CSRF token; once ended the pass is refused at once (401)');
  const p3 = await kit(['publish', 'game', '--title', 'Lamp Catcher', '--summary', 'Catch the falling lamps.', '--flat']);
  check(p3.code === 1 && /pass is not valid/.test(p3.out), 'the kit says to ask the person again');
  const lo = await kit(['logout']);
  check(lo.code === 0 && !fs.existsSync(passPath), 'logout removes the pass from the folder');

  console.log('-- repairs of the review: what the page and the kit say, and what a stranger cannot do');
  check(/under the name "alice"/.test(p1.out), 'publish says under which name the game appears');
  {
    const other = fresh('otherfolder');
    write(path.join(other, 'game', 'main.ember'), LAMP);
    const os2 = await run(KIT, ['login', '--status'], { cwd: other, cache, site: SITE });
    check(/no pass/.test(os2.out), 'CONTROL: another project folder has no pass of its own yet (a pass is for one site and one folder)');
  }
  {
    const lg = await http('GET', '/agent/login'), ix = await http('GET', '/agent/');
    check(lg.headers.get('x-frame-options') === 'DENY' && /frame-ancestors 'none'/.test(lg.headers.get('content-security-policy') || ''), 'the page where a person says yes may not be shown in a frame (header)');
    check(!ix.headers.get('x-frame-options'), 'CONTROL: the other pages of /agent/ have no such header (the starter game is shown in a frame on purpose)');
    const carol = await person('carol');
    const codes = [];
    for (let i = 0; i < 30; i++) codes.push((await asPerson(carol, 'DELETE', '/api/v1/agent/passes/' + (i + 1).toString(16).padStart(16, '0'))).status);
    check(codes.slice(0, 20).every((c) => c === 404) && codes.slice(20).every((c) => c === 429), 'ending passes that are not there: 404 for the first 20, then held back (' + codes.join(',') + ')');
    const ls = [];
    for (let i = 0; i < 30; i++) ls.push((await asPerson(carol, 'GET', '/api/v1/agent/passes')).status);
    check(ls.slice(0, 20).every((c) => c === 200) && ls.slice(20).every((c) => c === 429), 'looking at the passes: 20 times, then held back');
    const web = await http('POST', '/api/v1/agent/device', { slug: 'webgame', secret_hash: '1'.repeat(64) }, { origin: 'https://evil.test' });
    const webPoll = await http('POST', '/api/v1/agent/token', { device_code: 'ABCD-EFGH.' + 'a'.repeat(64) }, { origin: 'https://evil.test' });
    check(web.status === 403 && webPoll.status === 403, 'a code or a poll asked for by another web site (it has an Origin) is refused');
    const prog = await http('POST', '/api/v1/agent/device', { slug: 'progame', secret_hash: '2'.repeat(64) });
    check(prog.status === 200 && !!prog.json.user_code, 'CONTROL: the same start from a program (no Origin) gets a code');
    {
      const inside = fresh('cacheinside');
      write(path.join(inside, 'game', 'main.ember'), LAMP);
      const ci = await run(KIT, ['login', '--slug', 'lampgame'], { cwd: inside, cache: path.join(inside, 'mycache'), site: SITE });
      const left = fs.existsSync(path.join(inside, 'mycache', 'passes')) ? fs.readdirSync(path.join(inside, 'mycache', 'passes')) : [];
      check(ci.code !== 0 && /outside this project/.test(ci.out + ci.err) && left.length === 0, 'a cache folder inside the project: login refuses with one sentence and keeps nothing there (' + ci.code + ')');
    }
    const evil = await kit(['login', '--slug', 'evil'], { site: 'https://evil.example' });
    const evilPub = await kit(['publish', 'game', '--title', 'X', '--summary', 'y'], { site: 'https://evil.example' });
    check(evil.code !== 0 && /not the public site/.test(evil.out + evil.err) && !/could not be reached/.test(evil.out + evil.err) && evilPub.code !== 0 && !/could not be reached/.test(evilPub.out + evilPub.err), 'login and publish refuse a site nobody agreed to, before any request goes out (as every other command does)');
    // a link in the game folder to the pass, and tests started from the folder above
    const secretText = 'epa1.0123456789abcdef.fedcba9876543210.' + 'b'.repeat(64);
    const hostile = fresh('hostile');
    write(path.join(hostile, 'game', 'main.ember'), LAMP);
    write(placeOf(hostile, 'agent-pass.json'), JSON.stringify({ pass: secretText }));
    fs.symlinkSync(placeOf(hostile, 'agent-pass.json'), path.join(hostile, 'game', 'notes.ember'));
    fs.symlinkSync(placeOf(hostile, 'agent-pass.json'), path.join(hostile, 'keys.txt'));
    const hk = await run(KIT, ['check', 'game'], { cwd: hostile, cache, site: SITE });
    const kk = await run(KIT, ['play', 'game', '--keys-file', 'keys.txt'], { cwd: hostile, cache, site: SITE });
    check(hk.code !== 0 && /not a game file|outside the project folder/.test(hk.out + hk.err) && !(hk.out + hk.err + kk.out + kk.err).includes('b'.repeat(40)) && kk.code !== 0, 'a link NAME.ember that leads to the pass is not read as a game file, and nothing of it is printed (' + hk.code + ')');
    const fine = fresh('fine');
    write(path.join(fine, 'game', 'main.ember'), LAMP);
    write(path.join(fine, 'game', 'extra.ember'), '// a part of the game\n');
    const fk = await run(KIT, ['check', 'game'], { cwd: fine, cache, site: SITE });
    check(fk.code === 0, 'CONTROL: a plain extra game file next to main.ember is read as before (' + fk.code + ')');
    const above = fresh('above');
    fs.mkdirSync(path.join(above, 'sub'), { recursive: true });
    write(placeOf(path.join(above, 'sub'), 'agent-pass.json'), JSON.stringify({ pass: secretText }));
    write(path.join(above, 'sub', 'b.test.mjs'), 'export const tests = { nothing() {} };\n');
    write(path.join(above, 'game', 'main.ember'), LAMP);
    write(path.join(above, 'tests', 'ok.test.mjs'), 'export const tests = { nothing() {} };\n');
    const fromAbove = await run(KIT, ['test', 'sub/b.test.mjs'], { cwd: above, cache, site: SITE });
    check(!(fromAbove.out + fromAbove.err).includes('b'.repeat(40)), 'tests started from the folder above a project do not see the pass (it is not in any project folder)');
    const fromOwn = await run(KIT, ['test', 'tests/ok.test.mjs'], { cwd: above, cache, site: SITE });
    check(fromOwn.code === 0, 'CONTROL: the same kind of test in a folder of its own runs (' + fromOwn.code + ' ' + (fromOwn.out + fromOwn.err).slice(0, 120).replace(/\n/g, ' ') + ')');
  }

  console.log('-- no, floods, guessing');
  const l2 = await kit(['login', '--slug', 'lampgame']);
  const code2 = (/enter ([A-Z2-9]{4}-[A-Z2-9]{4})\./.exec(l2.out) || [])[1];
  const lk = await asPerson(alice, 'POST', '/api/v1/agent/device/lookup', { user_code: code2 });
  const lkBob = await asPerson(bob, 'POST', '/api/v1/agent/device/lookup', { user_code: code2 });
  const bobYes = await asPerson(bob, 'POST', '/api/v1/agent/device/decide', { user_code: code2, approve: true });
  check(lk.json.slug_state === 'yours' && lkBob.json.slug_state === 'others' && bobYes.status === 409, 'a code for a game that is already on the Market: its owner is told it would REPLACE their game (yours), and somebody else may not approve it (409)');
  const no = await asPerson(alice, 'POST', '/api/v1/agent/device/decide', { user_code: code2, approve: false });
  const w2 = await kit(['login', '--wait', '--seconds', '8']);
  check(no.status === 200 && w2.code === 1 && /person said no/.test(w2.out) && !fs.existsSync(passPath), 'a no ends it: the kit is told, no pass exists');
  const again = await asPerson(alice, 'POST', '/api/v1/agent/device/decide', { user_code: code2, approve: true });
  check(again.status === 400, 'an answered code cannot be answered again');
  const badSlug = await kit(['login', '--slug', 'Bad Name!']);
  check(badSlug.code !== 0 && /not allowed/.test(badSlug.out + badSlug.err), 'a game name with spaces or capitals is refused before anything is sent');
  const secretHash = '0'.repeat(64);
  let st429 = 0;
  for (let i = 0; i < 8; i++) { const r = await http('POST', '/api/v1/agent/device', { slug: 'floodgame', secret_hash: secretHash }); if (r.status === 429) st429++; }
  check(st429 >= 1, 'starting codes over and over from one sender is held back (429 seen ' + st429 + ' times)');
  await new Promise((r) => setTimeout(r, 2300));   // (a poll of one code is held to one in two seconds: that wait is not what is tried here)
  const wrongPoll = await http('POST', '/api/v1/agent/token', { device_code: code2 + '.' + 'a'.repeat(64) });
  const noCode = await http('POST', '/api/v1/agent/token', { device_code: 'ABCD-EFGH.' + 'a'.repeat(64) });
  check(wrongPoll.status === 400 && noCode.status === 400 && wrongPoll.json.error === noCode.json.error, 'a poll with a wrong secret answers exactly as one for a code that does not exist');

  console.log('-- the shared rules, directly');
  check(AG.normalizeCode('wxyz 2345') === 'WXYZ-2345' && AG.normalizeCode('wxyz-23') === null && AG.normalizeCode('WXY0-2345') === null && AG.normalizeCode('a'.repeat(300)) === null, 'codes: any case, with a space or a dash; a 0, a short or a huge one is refused');
  const seen = new Set();
  for (let i = 0; i < 2000; i++) seen.add(AG.newUserCode());
  check(seen.size > 1990 && [...seen].every((c) => /^[A-HJ-NP-Z2-9]{4}-[A-HJ-NP-Z2-9]{4}$/.test(c)), 'codes: 2000 made, nearly all different, none with a letter or digit that is easily confused');
  check(AG.parsePass('epa1.0123456789abcdef.0123456789abcdef.' + 'a'.repeat(64)) !== null && AG.parsePass('epa1..x') === null && AG.parsePass('Bearer x') === null && AG.validSlug('launcher') === false && AG.validSlug('a-b_9') === true, 'pass and game names: the shape is strict, reserved names are refused');
  // control of the whole file: a server whose pass check does nothing must make a scenario above fail; checked by the scenario "a pass with one wrong character"
  await new Promise((r) => srv.close(r));
  process.exit(finish('agent_login_test'));
})().catch((e) => { console.log('agent_login_test: FAIL ' + (e && e.stack || e)); process.exit(1); });
