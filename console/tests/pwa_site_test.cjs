#!/usr/bin/env node
// pwa_site_test.cjs <REPO>
// The Progressive Web App parts of the STAGED site (tools/pwa/, plan_RETRO_CONSOLE 4.B.19): stages web/console/ with
// tools/stage_console_site.sh into a scratch directory and checks the manifest, the icons, the head tags, the generated sw.js (its precache
// list against the staged files and against what the page loads, its version against a changed file) and, with a fake worker scope, its
// routing; the page in web/console/ must hold none of it. Node only (no browser: tools/page_check/pwa_check.mjs runs the worker for real).
// Prints `pwa_site_test: PASS` or exits 1. ASCII only.
'use strict';
const fs = require('fs');
const os = require('os');
const path = require('path');
const vm = require('vm');
const zlib = require('zlib');
const { execFileSync } = require('child_process');
const tidy = require('../../tools/test_tmp/tidy.cjs');
const pagesHost = require('../../tools/pwa/pages_host.cjs');   // what the public host makes of an address

const args = process.argv.slice(2);
if (args.length < 1) { console.error('usage: pwa_site_test.cjs <REPO>'); process.exit(2); }
const ROOT = path.resolve(args[0]);
const WEB = path.join(ROOT, 'web', 'console');
process.env.EMBER_WORKER = 'on';   // the site with its worker is what is looked at here, whatever tools/pwa/worker_mode says; the site without it has a part of its own
const scratch = tidy.mk('pwa_site_test-');
process.on('exit', () => fs.rmSync(scratch, { recursive: true, force: true }));

let failures = 0, checks = 0;
const pending = [];   // checks that wait for a promise; the last part begins with them
function check(ok, what) { checks++; if (!ok) { failures++; console.log('FAIL ' + what); } }
const read = (p) => fs.readFileSync(p, 'utf8');
function stage(root, name) {
  const out = path.join(scratch, name);
  execFileSync('bash', [path.join(ROOT, 'tools', 'stage_console_site.sh'), root, out], { stdio: ['ignore', 'ignore', 'pipe'] });
  return out;
}
function files(dir, prefix) {
  return fs.readdirSync(dir, { withFileTypes: true }).flatMap((e) => e.isDirectory() ? files(path.join(dir, e.name), prefix + e.name + '/') : [prefix + e.name]);
}
const crcTable = new Int32Array(256).map((_, n) => { let c = n; for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1; return c; });
const crc32 = (buf) => { let c = -1; for (const b of buf) c = crcTable[(c ^ b) & 255] ^ (c >>> 8); return (c ^ -1) >>> 0; };

// ---- the page in web/console/ holds none of it ----
console.log('-- the unstaged page');
{
  const html = read(path.join(WEB, 'index.html'));
  for (const word of ['manifest', 'serviceWorker', 'theme-color', 'apple-', 'sw.js']) check(!html.includes(word), 'web/console/index.html does not mention ' + word);
  for (const name of ['sw.js', 'manifest.webmanifest', 'icons']) check(!fs.existsSync(path.join(WEB, name)), 'web/console/ has no ' + name);
  const registering = files(WEB, '').filter((f) => f.endsWith('.js') && !/^ember_console(_js)?\.js$/.test(f) && /serviceWorker/.test(read(path.join(WEB, f))));
  check(registering.length === 0, 'no page script of web/console/ touches serviceWorker (' + registering.join(', ') + ')');
}

// ---- the sources under tools/pwa ----
console.log('-- tools/pwa sources');
for (const f of ['sw_template.js', 'pwa_register.js', 'pwa_install.js', 'make_icons.cjs', 'stage_pwa.py', 'manifest.webmanifest']) {
  const text = fs.readFileSync(path.join(ROOT, 'tools', 'pwa', f));
  check(!text.some((b) => b > 126 || (b < 32 && b !== 10)), 'tools/pwa/' + f + ' is ASCII');
}
for (const f of ['sw_template.js', 'pwa_register.js', 'pwa_install.js', 'make_icons.cjs']) {
  try { execFileSync(process.execPath, ['--check', path.join(ROOT, 'tools', 'pwa', f)], { stdio: 'pipe' }); check(true, ''); } catch (e) { check(false, 'node --check tools/pwa/' + f); }
}
try { execFileSync(process.execPath, [path.join(ROOT, 'tools', 'pwa', 'make_icons.cjs'), '--check'], { stdio: 'pipe' }); check(true, ''); } catch (e) { check(false, 'the committed icons are not what make_icons.cjs draws'); }

// ---- the staged site ----
const site = stage(ROOT, 'site');
const staged = files(site, '').sort();
const index = read(path.join(site, 'index.html'));
fs.copyFileSync(path.join(ROOT, 'tools', 'pages_404.html'), path.join(site, '404.html'));   // as tools/build_pages_site.sh does it, after the staging
const stamp = (/<meta name="ember-build" content="([0-9a-f]+)">/.exec(index) || [])[1];
check(!!stamp, 'the staged index.html has the build stamp');

console.log('-- head tags and registration');
check(/<link rel="manifest" href="manifest\.webmanifest">/.test(index), 'index.html links the manifest');
check(/<meta name="theme-color" content="#[0-9a-f]{6}" media="\(prefers-color-scheme: light\)">/.test(index) && /<meta name="theme-color" content="#[0-9a-f]{6}" media="\(prefers-color-scheme: dark\)">/.test(index), 'index.html has a theme colour for each colour scheme');
check(/<link rel="apple-touch-icon" href="icons\/apple-touch-icon\.png">/.test(index), 'index.html links the apple-touch-icon');
check(/name="apple-mobile-web-app-capable" content="yes"/.test(index) && /name="apple-mobile-web-app-title" content="Ember Pocket"/.test(index), 'index.html has the Apple home-screen tags');
check(/navigator\.serviceWorker\.register\('sw\.js'\)/.test(index) && /isEmbed|EP\.Embed\.parse/.test(index) && /window\.top !== window\.self/.test(index), 'index.html registers sw.js, not in an embed or a frame');
check((index.match(/<script>/g) || []).length === 2, 'exactly two inline scripts were added: the start script and the registration');
{ // the install offer comes after everything else, and a dialog the browser offered before that is kept for it
  const run = (o) => { const on = {}, added = [], window = { addEventListener: (k, f) => { (on[k] = on[k] || []).push(f); } }; window.self = window; window.top = o.framed ? {} : window; if (o.embed) window.EP = { Embed: { parse: () => ({}) } };
    const document = { readyState: 'loading', querySelector: () => ({ content: 'abc123' }), createElement: () => ({}), body: { appendChild: (s) => added.push(s.src) }, addEventListener() {} };
    require('vm').runInNewContext(read(path.join(ROOT, 'tools', 'pwa', 'pwa_register.js')), { window, EP: window.EP, document, navigator: {}, location: { search: '', hostname: 'x', protocol: 'https:' }, setTimeout() {} }); const before = added.length; const e = { stopped: false, preventDefault() { e.stopped = true; } }; (on.beforeinstallprompt || []).forEach((f) => f(e)); (on.load || []).forEach((f) => f()); return { before, added: added.join(), kept: window.EmberInstall === e && e.stopped }; };
  const a = run({});
  check(a.before === 0 && a.added === 'pwa_install.js?v=abc123' && a.kept && !/<script[^>]*src="pwa_install/.test(index) && /pwa_install\.js/.test(index) && staged.includes('pwa_install.js'), 'the page loads the install offer once, stamped, when everything else is here, and keeps the browser\'s dialog for it ' + JSON.stringify(a));
  check(run({ framed: true }).added === '' && run({ embed: true }).added === '', 'and not in a frame');
}
check(!fs.existsSync(path.join(WEB, 'pwa_install.js')) && !read(path.join(WEB, 'index.html')).includes('pwa_install'), 'the page in web/console/ has no install offer');

console.log('-- manifest');
const manifest = JSON.parse(read(path.join(site, 'manifest.webmanifest')));
for (const key of ['name', 'short_name', 'description', 'start_url', 'scope', 'display', 'orientation', 'background_color', 'theme_color', 'icons']) check(manifest[key] !== undefined && manifest[key] !== '', 'the manifest has ' + key);
check(manifest.name === 'Ember Pocket' && manifest.short_name === 'Ember', 'name Ember Pocket, short name Ember');
check(manifest.start_url === './' && manifest.scope === './' && manifest.display === 'standalone', 'start_url and scope are ./, display standalone');
check(/^#[0-9a-f]{6}$/.test(manifest.background_color) && /^#[0-9a-f]{6}$/.test(manifest.theme_color), 'the colours are hex');
{
  const css = read(path.join(WEB, 'console.css'));
  for (const c of [manifest.background_color, manifest.theme_color]) check(css.includes(c), 'the manifest colour ' + c + ' is one of console.css');
}
const icons = manifest.icons || [];
const want = (size, purpose) => icons.some((i) => i.sizes === size + 'x' + size && i.purpose === purpose);
check(want(192, 'any') && want(512, 'any') && want(512, 'maskable'), 'icons 192 any, 512 any and 512 maskable are listed');
{
  // lets the browser tell a page in a tab that the app is installed (getInstalledRelatedApps); prefer_related_applications would stop the install dialog
  const rel = manifest.related_applications || [];
  check(rel.length === 1 && rel[0].platform === 'webapp' && rel[0].url === 'https://ember.segfault.site/manifest.webmanifest' && !manifest.prefer_related_applications, 'the manifest names itself as the related app and does not prefer another');
}
console.log('-- icons');
function png(file) {
  const buf = fs.readFileSync(path.join(site, file));
  if (buf.subarray(0, 8).toString('hex') !== '89504e470d0a1a0a') return { error: 'no PNG signature' };
  let at = 8, size = null, idat = [], iend = false;
  while (at < buf.length) {
    const len = buf.readUInt32BE(at), type = buf.toString('latin1', at + 4, at + 8), data = buf.subarray(at + 8, at + 8 + len);
    if (buf.readUInt32BE(at + 8 + len) !== crc32(buf.subarray(at + 4, at + 8 + len))) return { error: 'bad CRC in ' + type };
    if (type === 'IHDR') size = { w: data.readUInt32BE(0), h: data.readUInt32BE(4), depth: data[8], color: data[9] };
    if (type === 'IDAT') idat.push(data);
    if (type === 'IEND') iend = true;
    at += 12 + len;
  }
  if (!size || !iend || at !== buf.length) return { error: 'no IHDR, no IEND or trailing bytes' };
  let raw;
  try { raw = zlib.inflateSync(Buffer.concat(idat)); } catch (e) { return { error: 'the image data does not inflate' }; }
  if (size.depth !== 8 || size.color !== 6 || raw.length !== size.h * (size.w * 4 + 1)) return { error: 'not 8 bit RGBA of the stated size' };
  const alpha = (x, y) => raw[y * (size.w * 4 + 1) + 1 + x * 4 + 3];   // rows are filter 0 (the generator writes no other)
  return { w: size.w, h: size.h, corner: alpha(0, 0), centre: alpha(size.w >> 1, size.h >> 1), rows0: Array.from({ length: size.h }, (_, y) => raw[y * (size.w * 4 + 1)]).every((f) => f === 0) };
}
for (const i of icons) {
  const m = /^(\d+)x(\d+)$/.exec(i.sizes || '');
  check(i.type === 'image/png' && !!m && staged.includes(i.src), 'icon ' + i.src + ' is staged and typed image/png');
  const p = staged.includes(i.src) ? png(i.src) : { error: 'missing' };
  check(!p.error && m && p.w === +m[1] && p.h === +m[2], 'icon ' + i.src + ' is a valid PNG of the stated size' + (p.error ? ' (' + p.error + ')' : ''));
  if (!p.error) check(i.purpose === 'maskable' ? p.corner === 255 : p.corner === 0 && p.centre === 255, 'icon ' + i.src + (i.purpose === 'maskable' ? ' is full-bleed (opaque corners)' : ' is a tile (transparent corners, opaque middle)'));
}
{
  const p = png('icons/apple-touch-icon.png');
  check(!p.error && p.w === 180 && p.h === 180 && p.corner === 255, 'apple-touch-icon.png is a valid, opaque 180 by 180 PNG' + (p.error ? ' (' + p.error + ')' : ''));
}

console.log('-- sw.js');
const swText = read(path.join(site, 'sw.js'));
try { execFileSync(process.execPath, ['--check', path.join(site, 'sw.js')], { stdio: 'pipe' }); check(true, ''); } catch (e) { check(false, 'node --check sw.js'); }
const versionOf = (text) => (/^const VERSION = '([^']+)';$/m.exec(text) || [])[1];
const precacheOf = (text) => JSON.parse(/^const PRECACHE = (\[[\s\S]*?\n\]);$/m.exec(text)[1]);
const precache = precacheOf(swText);
check(versionOf(swText) === stamp, 'the worker version is the build stamp ' + stamp);
check(!/skipWaiting\s*\(|clients\.claim\s*\(/.test(swText), 'the worker never calls skipWaiting or clients.claim');
const plain = (e) => e.replace(/\?v=.*$/, '');
const sha16 = (b) => require('crypto').createHash('sha256').update(b).digest('hex').slice(0, 16);
const HALVES = ['ember_console_page.js', 'ember_console.wasm'].map((f) => f + '?v=' + sha16(fs.readFileSync(path.join(site, f)))), own = (e) => HALVES.includes(e);   // the program's two files lie under the start of their SHA-256
const LISTS = ['carts/index.json', 'examples/index.json'];   // these under the site's stamp, like the scripts
check(precache.every((e) => e === './' || staged.includes(plain(e))), 'every precache entry is a staged file');
{ // the worker takes only what comes as it is: one file that the public host answers with a redirect, and no visitor ever gets a worker
  const ask = (e) => pagesHost(site, e === './' ? '' : plain(e)), bent = precache.filter((e) => ask(e).status !== 200 || ask(e).file !== path.join(site, e === './' ? 'index.html' : plain(e)));
  check(bent.length === 0, 'the public host gives every file of the precache list as it is, without a redirect (' + bent.join(', ') + ')');
  check(pagesHost(site, 'admin/index.html').status === 308 && pagesHost(site, 'admin/').status === 200 && pagesHost(site, 'agent/login.html').to === 'agent/login' && pagesHost(site, 'nothing.js').status === 404, 'control: that host does redirect, and says 404 for what is not there');
}
check(precache[0] === './' && new Set(precache).size === precache.length, 'the page is the first entry, once, and no entry repeats');
check(precache.filter((e) => !own(e)).every((e) => (/\.(js|css)\?v=/.test(e)) === /\.(js|css)$/.test(plain(e)) && (!/\.(js|css)$/.test(plain(e)) || e.endsWith('?v=' + stamp))), 'every script and stylesheet is keyed as the page asks for it, with ?v=' + stamp);
{
  // the page's fonts are files of the site, offline too: no stylesheet, script or font URL points at another host
  const fcss = read(path.join(site, 'fonts.css'));
  const woffs = [...fcss.matchAll(/url\(([^)]+)\)/g)].map((m) => m[1]);
  check(woffs.length > 0 && woffs.every((u) => /^fonts\/[a-z0-9-]+\.woff2$/.test(u) && staged.includes(u) && precache.includes(u)), 'fonts.css names only staged woff2 files under fonts/, all precached (' + woffs.length + ' faces)');
  check(/<link rel="stylesheet" href="fonts\.css\?v=[0-9a-f]+">/.test(index) && precache.includes('fonts.css?v=' + stamp), 'index.html loads fonts.css stamped, and the worker precaches it');
  check(!/(?:href|src)\s*=\s*["']\s*(?:https?:)?\/\//i.test(index) && !/https?:\/\//.test(fcss), 'the staged page links no other host');
  check(/font-display:\s*swap/.test(fcss) && staged.includes('fonts/OFL-Archivo.txt') && staged.includes('fonts/OFL-JetBrainsMono.txt'), 'fonts swap in, and each family ships its licence');
}
check(!precache.some((e) => plain(e) === 'ember_console_js.js' || plain(e) === 'sw.js'), 'the wasm2js fallback and the worker itself are not precached');
{ // the games the page fetches (carts/): precached under the addresses the page asks for, checked against them when the worker installs
  const games = staged.filter((f) => /^carts\/[a-z0-9_]+\.ember$/.test(f));
  const want = games.map((f) => f + '?v=' + require('crypto').createHash('sha256').update(fs.readFileSync(path.join(site, f))).digest('hex').slice(0, 16));
  check(games.length >= 20 && want.every((e) => precache.includes(e)) && precache.includes('carts/index.json?v=' + stamp) && !precache.includes('carts/index.json'),
    'the precache holds the list of games and each of the ' + games.length + ' games under the address the page asks for (carts/NAME.ember?v=<start of its SHA-256>)');
  check(/is not the one of build/.test(swText), 'the worker checks what it is given when it installs');
  // the editor's examples (examples/) are asked for the same way: an author offline can still open one as a game
  const exs = staged.filter((f) => /^examples\/[a-z0-9_]+\.ember$/.test(f));
  const wantEx = exs.map((f) => f + '?v=' + require('crypto').createHash('sha256').update(fs.readFileSync(path.join(site, f))).digest('hex').slice(0, 16));
  check(exs.length >= 25 && wantEx.every((e) => precache.includes(e)) && precache.includes('examples/index.json?v=' + stamp) && !precache.some((e) => /^examples\/[^?]*\.ember$/.test(e)),
    'the precache holds the list of examples and each of the ' + exs.length + ' examples under the address the page asks for');
}
// the scripts the page gets inside of another one (tools/pwa/join_scripts.py): on the site under their own names for the agent kit, and nothing a player fetches twice
const INSIDE = staged.filter((f) => /^[^/]+\.js$/.test(f)).flatMap((f) => (/^\/\* in this file: ([^*]*) \*\//.exec(read(path.join(site, f))) || ['', ''])[1].split(' ').filter((n) => n && n !== f));
check(INSIDE.length > 35 && INSIDE.every((f) => staged.includes(f)) && !precache.some((e) => INSIDE.includes(plain(e))) && !INSIDE.some((f) => swText.includes('"' + f + '"')), 'the ' + INSIDE.length + ' scripts that stand inside of another one are on the site by their own names, and the worker neither fetches nor keeps them');
const must = staged.filter((f) => !INSIDE.includes(f) && f !== 'sw.js' && f !== 'ember_console_js.js' && f !== 'ember_console.js' && !/^(carts|examples)\/.*\.ember$/.test(f) && !/^(agent|admin)\//.test(f));
const missing = must.filter((f) => !precache.includes(f === 'index.html' ? './' : HALVES.map(plain).includes(f) ? HALVES.find((e) => plain(e) === f) : /\.(js|css)$/.test(f) || LISTS.includes(f) ? f + '?v=' + stamp : f));
check(missing.length === 0, 'the precache covers every other staged file (' + missing.join(', ') + ' missing)');
{   // the agent kit (agent/: the kit's own file, its page, the manifest, the skills) is for people's coding agents: no player's offline store fetches it
  const kit = staged.filter((f) => f.startsWith('agent/'));
  check(kit.length > 0 || !fs.existsSync(path.join(WEB, 'agent')), 'the staged site holds the agent kit (' + kit.length + ' files)');
  const listed = Object.entries(JSON.parse(read(path.join(site, 'agent', 'manifest.json'))).files), at = (f) => [f, 'agent/' + f].map((x) => path.join(site, x)).find((x) => fs.existsSync(x));
  const off = listed.filter(([f, e]) => !at(f) || require('crypto').createHash('sha256').update(fs.readFileSync(at(f))).digest('hex') !== e.sha256).map(([f]) => f);
  check(listed.length > 5 && off.length === 0, 'the kit\'s list has the length and the hash of the files as they are served, after everything staging does to them (' + off.join(', ') + ' do not fit)');
  check(!precache.some((e) => e.startsWith('agent/') || e.includes('/agent/')), 'the precache holds none of the ' + kit.length + ' agent kit files');
  check(staged.includes('admin/index.html') && !precache.some((e) => e.startsWith('admin/')), 'nor anything of admin/, for which the worker never answers');
  const control = staged.filter((f) => f.startsWith('agent/')).length > 0 && precache.length > 0;
  check(control, 'control: the kit files are staged and the precache is not empty, so the line above looks at something');
}
{
  const refs = [...index.matchAll(/<(?:script src|link [^>]*href)="([^":]+)"/g)].map((m) => m[1]).filter((r) => !/^https?:/.test(r));
  const notIn = refs.filter((r) => !precache.includes(r));
  check(refs.length > 7 && notIn.length === 0, 'the precache holds everything index.html loads (' + refs.length + ' references; missing: ' + notIn.join(', ') + ')');
  const app = read(path.join(WEB, 'app.js'));
  const lazy = [...app.matchAll(/load(?:Script|Style)\('([^']+)'\)/g)].map((m) => m[1]).filter((f) => !f.startsWith('dev/'));
  const lazyMissing = lazy.filter((f) => !precache.includes(f + '?v=' + stamp));
  check(lazy.length >= 6 && lazyMissing.length === 0, 'the precache holds every lazily loaded part (' + lazy.length + ' named in app.js; missing: ' + lazyMissing.join(', ') + ')');
  const groups = [...app.matchAll(/EP\.Load\.group\(\[([^\]]*)\]/g)].flatMap((m) => [...m[1].matchAll(/'([^']+)'/g)].map((x) => x[1]));
  check(groups.every((f) => precache.includes(f + '?v=' + stamp)), 'and every file of the groups that are loaded later (' + groups.length + ')');
  check(HALVES.every((e) => precache.includes(e)) && !precache.some((e) => plain(e) === 'ember_console.js'), 'the precache holds the program in two halves and not a second time in one file');
}

console.log('-- the page\'s scripts in few files (tools/pwa/join_scripts.py)');
{
  // Every script file the page names is a thread of the browser's pool while the page starts; with many of them every thread is taken, and the page can stand still for good. Not more
  // than two: what stands in the head, which has run before there is anything to lay out, and the page itself. The script of the program comes as text beside that one (page_start.js).
  const MOST = 2, tags = (html) => [...html.replace(/<!--[^]*?-->/g, '').matchAll(/<script\b[^>]*\bsrc\s*=\s*"?([^"?\s>]+)/g)].map((m) => m[1]), source = read(path.join(WEB, 'index.html')), few = (html) => tags(html).length <= MOST;
  check(few(index) && tags(index).join() === 'page_sign.js,app.js', 'the staged page names ' + tags(index).length + ' script files, not more than ' + MOST + ' (' + tags(index).join(' ') + ')');
  check(!few(source), 'control: the page in web/console/ names ' + tags(source).length + ', and staged as it is it would be too many');
  const held = (f) => (/^\/\* in this file: ([^*]*) \*\//.exec(read(path.join(site, f))) || ['', ''])[1].split(' ');
  check([...held('page_sign.js'), ...held('app.js')].join() === tags(source).join(), 'the two hold every script of web/console/index.html once, in the same order');
  for (const f of ['page_sign.js', 'app.js']) {
    const all = read(path.join(site, f)), names = held(f); let at = all.indexOf('\n') + 1, ok = true;
    for (const n of names) { const own = (n === f ? execFileSync('python3', ['-I', path.join(ROOT, 'tools', 'pwa', 'thin_scripts.py'), '--print', path.join(WEB, n)], { encoding: 'utf8', maxBuffer: 1e8 }) : read(path.join(site, n))).replace(/\n+$/, ''), head = '/* ' + n + ' */\ntry {\n'; if (!all.startsWith(head + own, at)) { ok = false; break; } const end = '\n} catch (e) { setTimeout(function () { throw e; }, 0); }\n'; at += head.length + own.length; if (!own || !all.startsWith(end, at)) { ok = false; break; } at += end.length; }
    check(ok && at === all.length, f + ': each of its ' + names.length + ' parts is the file of that name, letter by letter');
  }
  { let wrong = ''; for (const f of ['page_sign.js', 'app.js']) try { new (require('vm').Script)(read(path.join(site, f)), { filename: f }); } catch (e) { wrong += f + ': ' + e.message + ' '; } check(wrong === '', 'both are scripts a browser can read (' + wrong + '): one wrong sign in any part would stop all of them'); }
  // what the step takes, and what it stops at: every file has to be closed in itself
  const good = "(function () {\n'use strict';\nwindow.ran.push(NAME);\n})();\n", join = (files, around = ['', '']) => {
    const dir = fs.mkdtempSync(path.join(scratch, 'join-')), names = Object.keys(files); for (const [n, t] of Object.entries(files)) fs.writeFileSync(path.join(dir, n), t.replace('NAME', JSON.stringify(n)));
    fs.writeFileSync(path.join(dir, 'index.html'), '<head><script src="alone.js"></script>\n</head><body>\n' + around[0] + names.map((n) => '<script src="' + n + '"></script>').join('\n') + around[1] + '\n</body>'); fs.writeFileSync(path.join(dir, 'alone.js'), 'let free = 1;\n');
    const r = require('child_process').spawnSync('python3', ['-I', path.join(ROOT, 'tools', 'pwa', 'join_scripts.py'), dir], { encoding: 'utf8' }); return { code: r.status, said: r.stdout + r.stderr, page: read(path.join(dir, 'index.html')), last: read(path.join(dir, names[names.length - 1])) }; };
  const run = (text) => { const window = { ran: [] }, late = []; window.window = window; let thrown = null; try { require('vm').runInNewContext(text, { window, setTimeout: (f) => late.push(f) }); } catch (e) { thrown = e; } return { ran: window.ran.join(), late: late.map((f) => { try { f(); } catch (e) { return String(e.message || e); } return ''; }).join(), thrown, window }; };
  { const r = join({ 'a.js': good, 'b.js': 'window.DATA = {"x":[1,"}"]};\n', 'c.js': "(function (root) {\n'use strict';\nconst re = /[)(/]\\)/g, t = `a${'}' + `)`}(`; root.ran.push(NAME, re.test('/)'), t);\n})(typeof window !== 'undefined' ? window : this);\n" }), x = run(r.last);
    check(r.code === 0 && join({ 'a.js': good, 'b.js': good }, ['<!-- ', ' -->']).page.includes('<!-- <script src="a.js"></script>'), 'tags in a comment of the page stay as they are');
    check(r.code === 0 && tags(r.page).join() === 'alone.js,c.js' && x.ran === 'a.js,c.js,true,a})(' && x.window.DATA.x[1] === '}', 'scripts that stand together become the last of them and run in their order; one that stands alone stays as it is (' + x.ran + ')'); }
  { const r = join({ 'a.js': good.replace('window.ran', 'throw new Error("no store"); window.ran'), 'b.js': good }), x = run(r.last);
    check(r.code === 0 && x.ran === 'b.js' && x.late === 'no store' && !x.thrown, 'one that throws does not take the next one with it, and its error still reaches the console'); }
  for (const [text, why] of [["const free = 1;\n" + good, 'a name at the top level'], ["'use strict';\n" + good, 'strict mode at the head of the file'], [good.replace("'use strict';", ''), 'a function that is not strict'], ["(function () {\n'use strict';\n});\n", 'a function that nobody calls'],
    [good + 'void 1;\n', 'something after the function'], [good.replace('NAME', 'document.currentScript'), 'a script that asks for its own tag'], ['window.DATA = { x: load() };\n', 'a value that is code'], ["(function () {\n'use strict';\n", 'a file without an end'], ['function free() {}\n', 'a function of the page'], [good.replace(';\n})();', ';\n})()'), 'an end without a semicolon']]) {
    const r = join({ 'first.js': good, 'bad_one.js': text, 'last.js': good }); check(r.code === 1 && /::error::bad_one\.js cannot stand in one file/.test(r.said), 'the staging stops at ' + why + ' and names the file (' + r.said.trim().slice(0, 130) + ')'); }
}

console.log('-- the program in two halves (tools/pwa/stage_program.py)');
{
  const whole = read(path.join(site, 'ember_console.js')), half = read(path.join(site, 'ember_console_page.js')), wasm = fs.readFileSync(path.join(site, 'ember_console.wasm'));
  check(whole === read(path.join(WEB, 'ember_console.js')), 'ember_console.js is on the site as it is (the agent kit takes it, and the page when something is wrong with the halves)');
  const text = whole.slice(whole.indexOf('base64Decode("') + 14), program = Buffer.from(text.slice(0, text.indexOf('"')), 'base64');
  check(program.length > 1e6 && wasm.subarray(0, program.length).equals(program), 'ember_console.wasm is the program of ember_console.js, byte by byte');
  const digits = require('crypto').createHash('sha256').update(program).update(half.replace(/createEmberConsole\.wasmBuild=.*\n$/, '')).digest('hex').slice(0, 16);
  check(wasm.subarray(program.length + 2).toString('latin1') === '\x0bember.build' + digits && WebAssembly.Module.customSections(new WebAssembly.Module(wasm), 'ember.build').length === 1, 'with the digits of its build at the end, in a section of their own');
  check(half.endsWith('createEmberConsole.wasmBuild="' + digits + '";\n') && half.length < 60000 && half.includes('base64Decode("")'), 'ember_console_page.js is the rest of it, with the same digits (' + half.length + ' bytes)');
  const at = index.indexOf('EmberStart = ');
  check(at > index.indexOf('<meta name="ember-build"') && at < index.indexOf('<link ') && at < index.indexOf('<script src='), 'the start script stands after the build stamp and before the first stylesheet and the first script file, which it would have to wait for');
  {   // the same of a page that has a script file before its stylesheets
    const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'pwa_site_head-')), put = (n, t) => fs.writeFileSync(path.join(dir, n), t); fs.mkdirSync(path.join(dir, 'carts'));
    put('ember_console.js', whole); put('carts/index.json', '{"carts":[]}'); put('index.html', '<!DOCTYPE html>\n<html><head>\n<meta charset="utf-8">\n<script src="first.js"></script>\n<link rel="stylesheet" href="a.css">\n</head><body></body></html>\n');
    execFileSync('python3', [path.join(ROOT, 'tools', 'pwa', 'stage_program.py'), dir], { stdio: 'ignore' });
    const page = read(path.join(dir, 'index.html')), s = page.indexOf('EmberStart = '); check(s > 0 && s < page.indexOf('<script src="first.js"'), 'also where a script file stands before the stylesheets');
  }
  const games = JSON.parse(/const GAMES = (\{.*?\});/.exec(index)[1]), listed = JSON.parse(read(path.join(site, 'carts', 'index.json'))).carts;
  check(Object.keys(games).length === listed.length && listed.every((c) => games[c.id] === c.sha256.slice(0, 16)), 'it knows the address of each of the ' + listed.length + ' games');
  check(/\n\/\*\.wasm\n  ! Content-Type\n  Content-Type: application\/wasm\n/.test(read(path.join(ROOT, 'tools', 'build_pages_site.sh'))), 'the host is told what a .wasm file is');
  // what it asks for: run with a page of its own
  const script = /<script>\n(\(function \(\) \{[\s\S]*?EmberStart[\s\S]*?)<\/script>/.exec(index)[1];
  const run = (search, hash, o) => {
    const asked = [], put = [], w = { location: { search, hash: hash || '' }, document: { querySelector: () => ({ content: stamp }), createElement: () => ({}), head: { appendChild: (l) => put.push(l) } }, URLSearchParams, Map, Object, Error, Promise, Uint8Array, WebAssembly: (o && o.WebAssembly) || WebAssembly,
      fetch: (u) => { asked.push(u); return o && o.half && u === HALVES[0] ? Promise.resolve(o.half) : Promise.reject(new Error('no network here')); } };
    w.window = w; vm.runInNewContext(script, w, { filename: 'page_start.js' });
    return { asked, put, start: w.EmberStart };
  };
  const plainPage = run(''), ridge = run('?cart=ridge_run'), js = run('?js=1');
  check(plainPage.asked.join() === HALVES[1] + ',' + HALVES[0] + ',carts/index.json?v=' + stamp, 'the plain page asks for the two halves of the program and the list of games before anything else');
  check(ridge.asked[3] === 'carts/ridge_run.ember?v=' + games.ridge_run && ridge.asked.length === 4, 'a page with ?cart= for its game too');
  check(run('?cart=nosuchgame').asked.length === 3 && run('?cart=__proto__').asked.length === 3, 'a name that is no game asks for nothing more');
  {   // the script around the program comes as text, and the page runs it when it is asked to: as a script file it would take a second thread of the pool beside app.js
    const answer = (text, ok) => ({ ok: ok !== false, status: ok === false ? 404 : 200, text: () => Promise.resolve(text) }), why = (p) => p.start.script().then(() => '', (e) => e.message);
    const text = read(path.join(site, 'ember_console_page.js')), good = run('', '', { half: answer(text) }), page = run('', '', { half: answer('<!DOCTYPE html>') }), gone = run('', '', { half: answer('gone', false) });
    for (const p of [plainPage, good, page, gone]) p.start.program.catch(() => {});
    pending.push((async () => {
      check(ridge.put.length === 0 && good.put.length === 0, 'the start script puts no script and no link into the page by itself: app.js is the only script file on its way');
      check(await why(good) === '' && good.put.length === 1 && !good.put[0].src && good.put[0].textContent.startsWith(text) && /\n\/\/# sourceURL=ember_console_page\.js\?v=[0-9a-f]{16}\n$/.test(good.put[0].textContent), 'the script around the program is run from its text, under its own name');
      check(/something else/.test(await why(page)) && page.put.length === 0 && /404/.test(await why(gone)) && gone.put.length === 0 && /no network/.test(await why(plainPage)) && plainPage.put.length === 0, 'a web page in its place, an error and no network: nothing is run, and app.js is told why');
    })());
  }
  check(js.asked.length === 0 && js.put.length === 0 && !js.start && !run('', '#js').start && !run('', '#mock').start, 'a page that will not use the program asks for nothing');
  check(!run('', '', { WebAssembly: { validate: () => false } }).start, 'nor does a browser whose WebAssembly has no exceptions: app.js gives it the JavaScript form');
  const LIST = 'carts/index.json?v=' + stamp, first = ridge.start.take(LIST);
  {
    const asks = []; require(path.join(WEB, 'cart_fetch.js')).create({ stamp, sha256Hex: () => '', fetch: (u) => { asks.push(u); return Promise.reject(new Error('no network here')); } }).list().catch(() => {});
    setTimeout(() => check(asks.join() === LIST, 'the page asks for the list under the very address the start script asked for (' + asks.join() + ')'), 0);
  }
  check(first && !ridge.start.take(LIST) && !ridge.start.take('carts/hello.ember'), 'each answer is given once');
  if (first) first.catch(() => {}); ridge.start.program.catch(() => {});
}

{ // ?worker=1 is a trial for the page in web/console/ (dev/worker_try.js): the published page has neither its files nor an ear for it
  const line = (/^if\(?.*QS\.get\('worker'\).*$|^if \(QS\.get\('worker'\).*$/m.exec(read(path.join(site, 'app.js'))) || [''])[0];
  check(!staged.some((f) => /worker_(try|run)\.js$/.test(f)) && /\|\| document\.querySelector\('meta\[name="ember-build"\]'\)\) boot\(\);/.test(line), 'the trial of the console in a worker is not on the site, and ?worker=1 does nothing there');
}
console.log('-- the site never goes out without a worker, and the worker can be taken back');
{
  const { spawnSync } = require('child_process'), pwa = path.join(ROOT, 'tools', 'pwa', 'stage_pwa.py'), last = (dir) => spawnSync('python3', ['-I', pwa, 'check', dir], { encoding: 'utf8' }), dir = path.join(scratch, 'without');
  fs.mkdirSync(dir); fs.copyFileSync(path.join(site, 'index.html'), path.join(dir, 'index.html'));
  const none = last(dir); check(none.status === 1 && /has no sw\.js/.test(none.stdout) && /write off into tools\/pwa\/worker_mode/.test(none.stdout), 'a site without sw.js stops the build, and the message says what to do instead');
  fs.writeFileSync(path.join(dir, 'sw.js'), swText.replace(/^const VERSION = '[^']*';$/m, "const VERSION = '0123456789';")); check(last(dir).status === 1, 'so does a worker of another build than the page');
  fs.writeFileSync(path.join(dir, 'sw.js'), swText); check(last(dir).status === 0, 'control: with the worker of its build it may go');
  for (const sh of ['stage_console_site.sh', 'build_pages_site.sh']) check(/^python3 -I "[^\n]*stage_pwa\.py" check "\$out"$/m.test(read(path.join(ROOT, 'tools', sh))), 'tools/' + sh + ' asks for it at its end');
  {   // the switch: one word in a file of the repository, and the environment wins
    const tools = path.join(scratch, 'pwa_copy'), env = { ...process.env }; delete env.EMBER_WORKER; fs.cpSync(path.join(ROOT, 'tools', 'pwa'), tools, { recursive: true });
    const mode = (text, e) => { const d = fs.mkdtempSync(path.join(scratch, 'mode-')); fs.writeFileSync(path.join(d, 'index.html'), '<!DOCTYPE html><html><head><title>x</title></head><body></body></html>'); fs.writeFileSync(path.join(tools, 'worker_mode'), text);
      const r = spawnSync('python3', ['-I', path.join(tools, 'stage_pwa.py'), 'before', d], { encoding: 'utf8', env: { ...env, ...e } }); if (r.status !== 0) return r.stdout.trim();
      const sw = read(path.join(d, 'sw.js')), page = (/const WORKER = '(\w+)';/.exec(read(path.join(d, 'index.html'))) || [])[1]; return page === (/unregister\(\)/.test(sw) ? 'off' : 'on') ? page : 'page and worker differ'; };
    const got = [mode('# a word\non\n'), mode('# a word\noff\n'), mode('off\n', { EMBER_WORKER: 'on' }), mode('on\n', { EMBER_WORKER: 'off' })];
    check(got.join() === 'on,off,on,off', 'tools/pwa/worker_mode says whether the site has the worker, EMBER_WORKER wins, and page and sw.js agree (' + got.join() + ')');
    check(/^::error::/.test(mode('')) && /^::error::/.test(mode('on\noff\n')) && /^::error::/.test(mode('yes\n')), 'no word, two words or another one stop the staging');
    const now = read(path.join(ROOT, 'tools', 'pwa', 'worker_mode')); check(['on', 'off'].includes(mode(now)), 'and the one of this repository is a word it knows: ' + mode(now));
  }
  const off = path.join(scratch, 'off'), r = spawnSync('bash', [path.join(ROOT, 'tools', 'stage_console_site.sh'), ROOT, off], { encoding: 'utf8', env: { ...process.env, EMBER_WORKER: 'off' } }), t = r.status === 0 ? read(path.join(off, 'sw.js')) : '';
  check(r.status === 0 && versionOf(t) === (/ember-build" content="([0-9a-f]+)/.exec(read(path.join(off, 'index.html'))) || [])[1] && !/PRECACHE|'fetch'/.test(t) && /skipWaiting\(\)/.test(t) && /unregister\(\)/.test(t), 'EMBER_WORKER=off publishes the worker that takes itself out, of the build of its page');
  check(spawnSync('bash', [path.join(ROOT, 'tools', 'stage_console_site.sh'), ROOT, path.join(scratch, 'of')], { encoding: 'utf8', env: { ...process.env, EMBER_WORKER: 'of' } }).status !== 0, 'and a slip in that word stops the build');
}
console.log('-- the version follows the files');
{
  const copy = path.join(scratch, 'copy');
  fs.cpSync(WEB, path.join(copy, 'web', 'console'), { recursive: true });
  fs.cpSync(path.join(ROOT, 'ai-skills'), path.join(copy, 'ai-skills'), { recursive: true });   // the skills the agent kit's manifest is made from
  const same = versionOf(read(path.join(stage(copy, 'same'), 'sw.js')));
  { const f = path.join(copy, 'web', 'console', 'display.js'); fs.writeFileSync(f, read(f).replace("'use strict';", "'use strict';\n  void 1;")); }
  const changed = versionOf(read(path.join(stage(copy, 'changed'), 'sw.js')));
  check(same === stamp, 'the same files give the same version in another checkout');
  check(!!changed && changed !== stamp, 'a changed page file gives a new version (' + stamp + ' -> ' + changed + ')');
}

console.log('-- 404.html');
{
  const build = fs.readFileSync(path.join(ROOT, 'tools', 'build_pages_site.sh'), 'utf8'), lost = fs.readFileSync(path.join(ROOT, 'tools', 'pages_404.html'), 'utf8');
  check(/cp "\$root\/tools\/pages_404\.html" "\$out\/404\.html"/.test(build) && build.indexOf('pages_404.html" "$out') > build.indexOf('stage_console_site.sh" "$root"'), 'the site gets its 404.html, after the staging');
  check(!/<(?:script|link|img)[^>]*(?:src|href)=/.test(lost) && /<a href="\/">/.test(lost), 'it asks for no other file, so it works at every address, and it has a way to the page without a script too');
  const went = (pathname) => { let to = ''; require('vm').runInNewContext(/<script>([^]*?)<\/script>/.exec(lost)[1], { location: { pathname, replace: (u) => { to = u; } }, encodeURIComponent }); return to; };
  check(went('/a/b') === '/?nothing=%2Fa%2Fb' && went('//evil.example/x').indexOf('/?nothing=') === 0 && went('/' + 'x'.repeat(5000)).length < 200, 'it leads to the start page of this site and to nowhere else, with the address that was asked for');
}
console.log('-- _headers');
{
  const text = read(path.join(ROOT, 'tools', 'build_pages_site.sh'));
  const block = (/<<'HEADERS'\n([\s\S]*?)\nHEADERS/.exec(text) || [])[1] || '';
  const rules = {};
  let cur = null;
  for (const line of block.split('\n')) { if (/^\S/.test(line)) { cur = line.trim(); rules[cur] = []; } else if (cur) rules[cur].push(line.trim()); }
  const REVALIDATE = 'Cache-Control: public, max-age=0, must-revalidate';
  check((rules['/*.js'] || []).includes(REVALIDATE), 'sw.js is revalidated: /*.js carries ' + REVALIDATE);
  check(!('/sw.js' in rules), 'sw.js has no rule of its own (Pages would join it with the /*.js value)');
  check((rules['/manifest.webmanifest'] || []).includes('Content-Type: application/manifest+json') && (rules['/manifest.webmanifest'] || []).includes(REVALIDATE), 'the manifest is application/manifest+json and revalidated');
  check((rules['/carts/*.ember'] || []).includes('Content-Type: text/plain; charset=utf-8'), 'a game (carts/NAME.ember) is sent as text/plain, a type the host compresses (an unknown extension is sent as a binary file, which a host leaves uncompressed)');
  for (const k of ['/', '/index.html', '/*.css']) check((rules[k] || []).includes(REVALIDATE), 'the rule for ' + k + ' is kept');
  for (const k of ['/admin', '/admin/*']) {
    const r = rules[k] || [];
    const csp = (r.find((l) => l.startsWith('Content-Security-Policy: ')) || '');
    check(r.includes('X-Frame-Options: DENY') && /frame-ancestors 'none'/.test(csp), 'the rule for ' + k + ' forbids framing');
    check(/script-src 'self'(;|$)/.test(csp) && /default-src 'self'/.test(csp) && !/script-src[^;]*unsafe-inline/.test(csp), 'the rule for ' + k + ' lets only the page\'s own scripts run');
  }
  for (const k of ['/agent/login', '/agent/login.html']) {
    const r = rules[k] || [];
    check(r.includes('X-Frame-Options: DENY') && r.some((l) => /^Content-Security-Policy: .*frame-ancestors 'none'/.test(l)), 'the rule for ' + k + ' (where a person says yes to an agent) forbids framing');
  }
  check(!('/agent/*' in rules) && !('/agent/index.html' in rules), 'the other pages of /agent/ are not affected by the framing rule (they are shown in other pages on purpose)');
  // the admin page has no inline script or handler for that policy to break
  {
    const page = read(path.join(ROOT, 'web', 'console', 'admin', 'index.html'));
    check(!/<script(?![^>]*\bsrc=)[^>]*>/i.test(page) && !/\son[a-z]+\s*=/i.test(page) && !/\sstyle\s*=/i.test(page), 'the admin page has no inline script, handler or style attribute');
  }
  check((rules['/*'] || []).length === 3 && (rules['/*'] || []).includes('X-Content-Type-Options: nosniff'), 'the /* security headers are kept');
}

// ---- the worker's routing, in a fake worker scope ----
console.log('-- sw.js in a fake scope');
const ORIGIN = 'https://example.test', SCOPE = ORIGIN + '/app/', VERSION = versionOf(swText);
function boot(serve, before) {   // before: caches that are there already
  const handlers = {}, store = new Map(before || []), log = { fetched: [], timers: [] };
  const cacheOf = (name) => {
    if (!store.has(name)) store.set(name, new Map());
    const m = store.get(name);
    const keyOf = (r) => typeof r === 'string' ? new URL(r).href : (r.url || r.href);
    return { put: async (r, res) => { const b = Buffer.from(await res.arrayBuffer()), init = { status: res.status, headers: [...res.headers] }; m.set(keyOf(r), { clone: () => new Response(b, init) }); },   // (the bytes, as a store has them: a Response of node's that was cloned may lose its body)
      match: async (r) => { const hit = m.get(keyOf(r)); return hit ? hit.clone() : undefined; }, keys: async () => [...m.keys()] };
  };
  const caches = { open: async (n) => cacheOf(n), keys: async () => [...store.keys()], delete: async (n) => store.delete(n), match: async (r) => { for (const m of store.values()) { const hit = m.get(typeof r === 'string' ? r : r.url); if (hit) return hit.clone(); } return undefined; } };
  const fetchFake = async (req) => { const url = new URL(typeof req === 'string' ? req : req.url).href; log.fetched.push(url); return serve(url, req); };
  const self = { registration: { scope: SCOPE }, location: { href: SCOPE + 'sw.js', origin: ORIGIN }, addEventListener: (t, f) => { handlers[t] = f; } };
  vm.runInNewContext(swText, { self, caches, fetch: fetchFake, URL, Request, Response, Promise, Error, console, crypto: require('crypto').webcrypto, Uint8Array, Array, setTimeout: (f, ms, x) => { log.timers.push({ ms, ring: () => f(x) }); } }, { filename: 'sw.js' });
  const dispatch = (type, extra) => {
    let waited = Promise.resolve(), answered, used = false;
    const event = Object.assign({ waitUntil: (p) => { waited = Promise.all([waited, p]); }, respondWith: (p) => { used = true; answered = Promise.resolve(p); } }, extra);
    handlers[type](event);
    return { used: () => used, answer: () => answered, done: () => waited };
  };
  const fetchEvent = (url, init) => dispatch('fetch', { request: { url, method: (init && init.method) || 'GET', mode: (init && init.mode) || 'no-cors', cache: (init && init.cache) || 'default' } });   // a plain object: node's Request refuses mode navigate
  return { handlers, store, log, caches, dispatch, fetchEvent, cacheOf };
}
const basic = (res) => Object.defineProperty(res, 'type', { value: 'basic' });   // what a same-origin fetch gives; a constructed Response is 'default'
const gameFile = (url) => { const m = /\/app\/((?:carts|examples)\/[a-z0-9_]+\.ember|ember_console(?:_page\.js|\.wasm))\?v=/.exec(url); return m ? fs.readFileSync(path.join(site, m[1])) : null; };   // a game is served as it is: the worker checks its bytes
const realFile = (url) => { const f = path.join(site, new URL(url).pathname.slice(new URL(SCOPE).pathname.length)); return new RegExp('[?]v=').test(url) && fs.existsSync(f) ? fs.readFileSync(f) : null; }, textOf = (url) => String(realFile(url));   // and so is whatever has a stamp
const held = new Map(), bytesOf = (f) => { if (!held.has(f)) held.set(f, fs.readFileSync(f)); return held.get(f); };
const okServe = (url) => {   // the staged site on a host that answers as the public one does; a redirect is followed, and the answer says so, as with a browser's fetch
  const first = pagesHost(site, new URL(url).pathname.slice(new URL(SCOPE).pathname.length)), a = first.status === 308 ? pagesHost(site, first.to) : first;
  const res = basic(new Response(bytesOf(a.file), { status: a.status, headers: { 'content-type': a.file.endsWith('.html') ? 'text/html; charset=utf-8' : 'text/plain' } }));
  return first.status === 308 ? Object.defineProperty(res, 'redirected', { value: true }) : res;
};
(async () => {
  await Promise.all(pending);
  let w = boot(okServe);
  await w.dispatch('install').done();
  const cache = w.store.get('ember-pocket-' + VERSION);
  check(!!cache && cache.size === precache.length, 'install caches every precache entry (' + (cache && cache.size) + ' of ' + precache.length + ')');
  check(cache && cache.has(SCOPE) && cache.has(SCOPE + 'app.js?v=' + VERSION), 'the page is cached under the scope URL and the scripts under their stamped URLs');

  { // the page's second try for a game that failed its check has another address (&again=1): the worker's cache does not hold it, so it is fetched
    const g = precache.find((e) => /^carts\/hello\.ember\?v=/.test(e)), u = SCOPE + g;
    const before = w.log.fetched.length;
    await w.fetchEvent(u).answer();
    check(w.log.fetched.length === before, 'a game asked for as the page does comes from the worker\'s cache');
    await w.fetchEvent(u, { cache: 'reload' }).answer();
    check(w.log.fetched.length === before, 'and so does one asked for by a page that is reloaded (cache: reload): the worker does not look at that mode');
    await w.fetchEvent(u + '&again=1').answer();
    check(w.log.fetched.length === before + 1, 'the second try (&again=1) is fetched, not taken from the worker\'s cache');
  }
  // One version: a page runs the scripts, the list and the games of its own version, whatever the line does. The list is asked for under the stamp of the page, so the worker sees whose it is.
  for (const dir of ['carts', 'examples']) {
    const asks = (st) => { let u = ''; require(path.join(WEB, 'cart_fetch.js')).create({ dir, stamp: st, sha256Hex: () => '', fetch: (x) => { u = x; return new Promise(() => {}); } }).list(); return new Promise((ok) => setImmediate(() => ok(SCOPE + u))); };   // as the page itself asks
    const MINE = await asks(VERSION), OTHER = await asks('0123456789'), BARE = SCOPE + dir + '/index.json', what = dir + '/index.json', KEPT = SCOPE + precache.find((e) => plain(e) === what);
    const before = w.log.fetched.length, mine = await (await w.fetchEvent(MINE, { cache: 'no-cache' }).answer()).text();
    check(mine === textOf(KEPT) && w.log.fetched.length === before, what + ': the page of this version gets the list that lies beside it, without a request');
    let give = null; const stored = (serve) => { const x = boot(serve); x.store.set('ember-pocket-' + VERSION, new Map([[SCOPE, new Response('KEPT PAGE')], [KEPT, new Response('KEPT LIST')]])); return x; };
    for (const [whose, url] of [['another version\'s', OTHER], ['one of before the stamp\'s', BARE]]) {
      const x = stored(() => new Promise((ok) => { give = ok; })), e = x.fetchEvent(url, { cache: 'no-cache' }).answer();
      for (const t of x.log.timers) t.ring();
      await new Promise((ok) => setTimeout(ok, 5)); if (give) give(new Response('NEW LIST')); give = null;
      check((await (await e).text()) === 'NEW LIST', what + ': ' + whose + ' page waits for the network\'s, however long that takes');
      const off = stored(() => { throw new TypeError('Failed to fetch'); });
      let got = ''; try { const a = await off.fetchEvent(url).answer(); got = a.type === 'error' ? 'nothing' : await a.text(); } catch (err) { got = 'nothing'; }
      check(got === 'nothing', what + ': and without a network it gets none, never this version\'s (' + got + ')');
    }
    // the other way round: the line hangs for the page and is fast for the rest
    const y = stored((url) => url === SCOPE ? new Promise(() => {}) : new Response('NEW LIST')), p = y.fetchEvent(SCOPE, { mode: 'navigate' }).answer();
    y.log.timers[0].ring();
    check((await (await p).text()) === 'KEPT PAGE' && (await (await y.fetchEvent(MINE, { cache: 'no-cache' }).answer()).text()) === 'KEPT LIST', what + ': a page that comes from the worker\'s store because the line hangs goes on with the list of its own version, not with the new one');
  }
  { // a half-updated site: a game that is not the one its address names cannot be installed
    const bad = boot((url) => { const g = gameFile(url); return g ? basic(new Response(Buffer.concat([g, Buffer.from(' ')]))) : okServe(url); });
    let refusedGame = false;
    try { await bad.dispatch('install').done(); } catch (e) { refusedGame = /is not the one of build/.test(String(e && e.message)); }
    check(refusedGame && !bad.store.has('ember-pocket-' + VERSION), 'a game that does not match its address stops the install and leaves no cache');
  }
  { // an update: what lies under digits of its own content, the games and the program, is taken from the version before; everything else is fetched
    const fresh = boot(okServe); await fresh.dispatch('install').done();
    const old = new Map(); for (const [k, v] of fresh.store.get('ember-pocket-' + VERSION)) old.set(k.replace('?v=' + VERSION, '?v=0000000000'), v);
    const up = boot(okServe, [['ember-pocket-0000000000', old]]);
    await up.dispatch('install').done();
    const again = up.log.fetched.filter((u) => /\?v=[0-9a-f]{16}$/.test(u)), now = up.store.get('ember-pocket-' + VERSION);
    check(now.size === precache.length && again.length === 0 && up.log.fetched.length === precache.filter((e) => !/\?v=[0-9a-f]{16}$/.test(e)).length, 'an update fetches neither the program nor a game that it has (' + up.log.fetched.length + ' of ' + precache.length + ' files are asked for)');
    const g = precache.find((e) => /^carts\/hello\.ember/.test(e)), bad = new Map(old); bad.set(SCOPE + g, new Response('not that game'));
    const sick = boot(okServe, [['ember-pocket-0000000000', bad]]);
    await sick.dispatch('install').done();
    check(sick.log.fetched.filter((u) => /\?v=[0-9a-f]{16}$/.test(u)).join() === SCOPE + g, 'but one whose copy is damaged is fetched again, and only that');
  }
  { // a line that hangs: this version's page after a while, not a white screen for ever; the network's when it comes in time; and with no copy it is waited for
    const kept = () => [['ember-pocket-' + VERSION, new Map([[SCOPE, new Response('KEPT PAGE')]])]], url = SCOPE + '?cart=hello', init = { mode: 'navigate' };
    let give = null; const hang = () => new Promise((ok) => { give = ok; });
    const w1 = boot(hang, kept()), a1 = w1.fetchEvent(url, init).answer();
    check(w1.log.timers.length === 1 && w1.log.timers[0].ms >= 2000 && w1.log.timers[0].ms <= 10000, 'the page: there is a limit (' + (w1.log.timers[0] || {}).ms + ' ms)');
    w1.log.timers[0].ring(); check((await (await a1).text()) === 'KEPT PAGE', 'the page: when the line hangs, the copy of this version');
    const w2 = boot(hang, kept()), a2 = w2.fetchEvent(url, init).answer(); give(new Response('NEW')); check((await (await a2).text()) === 'NEW', 'the page: the network\'s answer when it comes in time');
    const w3 = boot(hang, []), a3 = w3.fetchEvent(url, init).answer(); w3.log.timers[0].ring(); setTimeout(() => give(new Response('LATE')), 20); check((await (await a3).text()) === 'LATE', 'the page: without a copy it is waited for');
  }
  { // a file the host does not have: many send their start page, with 200, in its place. Nothing of that kind is ever kept as a part of the page
    const asPage = () => basic(new Response('<!DOCTYPE html><title>Ember Pocket</title>', { status: 200, headers: { 'content-type': 'text/html; charset=utf-8' } }));
    for (const f of [HALVES[0], HALVES[1], precache.find((e) => /^examples\/[a-z0-9_]+\.ember/.test(e)), precache.find((e) => /^carts\/hello\.ember/.test(e)), 'app.js?v=' + stamp, 'console.css?v=' + stamp, 'carts/index.json?v=' + stamp, 'fonts/archivo-latin.woff2']) {
      const x = boot((url) => url === SCOPE + f ? asPage() : okServe(url)); let stopped = false;
      try { await x.dispatch('install').done(); } catch (e) { stopped = /is not the one of build/.test(String(e && e.message)); }
      check(stopped && !x.store.has('ember-pocket-' + VERSION), 'a web page in the place of ' + plain(f) + ' stops the install and leaves no cache');
      if (!/\?v=[0-9a-f]{16}$/.test(f)) continue;
      const poisoned = new Map(); poisoned.set(SCOPE + f, asPage()); const y = boot(okServe, [['ember-pocket-0000000000', poisoned]]); await y.dispatch('install').done();
      check(y.log.fetched.includes(SCOPE + f) && !/DOCTYPE/.test(await y.store.get('ember-pocket-' + VERSION).get(SCOPE + f).clone().text()), 'and one that an older version kept there is not taken over: it is fetched again');
    }
    const late = boot(okServe); await late.dispatch('install').done(); const z = boot(asPage, [...late.store]), u = SCOPE + 'ember_console_js.js?v=' + VERSION;
    await z.fetchEvent(u).answer(); await z.fetchEvent(u).done(); await new Promise((ok) => setTimeout(ok, 5));
    check(!(await z.cacheOf('ember-pocket-' + VERSION).match(u)), 'nor is it kept when the fallback program is asked for the first time');
  }
  { // every file that is asked for under the stamp of the site has its digits in the worker: the stamp says nothing about the content
    const sums = JSON.parse(/^const SUMS = (\{[\s\S]*?\n\});$/m.exec(swText)[1]), stamped = precache.filter((e) => e.endsWith('?v=' + VERSION)), want = stamped.map(plain).concat(['ember_console.js', 'ember_console_js.js']).sort();
    check(stamped.length > 20 && Object.keys(sums).sort().join() === want.join() && want.every((f) => sums[f] === sha16(fs.readFileSync(path.join(site, f)))), 'the worker knows the digits of each of the ' + want.length + ' files under the stamp, the two other forms of the program too');
    check(!('index.html' in sums) && !('./' in sums), 'and none of the page: a host may add something to it');
    const more = boot((url) => url === SCOPE ? basic(new Response('<meta name="ember-build" content="' + VERSION + '"><script>/* added by the host */</script>')) : okServe(url)); await more.dispatch('install').done();
    check(more.store.get('ember-pocket-' + VERSION).size === precache.length, 'so a page with something added installs as ever');
    // A site that is being updated gives one file of this version and the next one of another, in any order. The page is this version's all the time here.
    const other = (url) => basic(new Response(Buffer.concat([realFile(url), Buffer.from('\n')]), { headers: { 'content-type': 'text/plain' } })), kept = [];
    for (const f of stamped) { const x = boot((url) => url === SCOPE + f ? other(url) : okServe(url)); let stopped = false; try { await x.dispatch('install').done(); } catch (e) { stopped = String(e && e.message).startsWith(f + ' is not the one of build'); } if (!stopped || x.store.has('ember-pocket-' + VERSION)) kept.push(plain(f)); }
    check(kept.length === 0, 'one file of another version among those of this one, whichever of the ' + stamped.length + ' it is: nothing is installed' + (kept.length ? ' (kept: ' + kept.slice(0, 4).join(' ') + ' ... ' + kept.length + ')' : ''));
    // and the site moves on for good while the worker installs
    for (const [when, at, whole] of [['after the page', 1, false], ['in the middle', precache.length >> 1, false], ['before the last file', precache.length - 1, false], ['after the last file', precache.length, true]]) {
      let n = 0; const x = boot((url) => n++ < at ? okServe(url) : url === SCOPE ? basic(new Response('<meta name="ember-build" content="0000000000">')) : /\?v=/.test(url) ? other(url) : okServe(url)); let stopped = false;
      try { await x.dispatch('install').done(); } catch (e) { stopped = true; }
      const have = x.store.get('ember-pocket-' + VERSION);
      check(whole ? !stopped && have.size === precache.length && (await have.get(SCOPE + 'carts/index.json?v=' + VERSION).clone().text()) === textOf(SCOPE + 'carts/index.json?v=' + VERSION) : stopped && !have, 'the site is updated ' + when + ' of an install: ' + (whole ? 'this version is there, whole' : 'nothing is installed'));
    }
    // the other forms of the program are kept at their first use: this version's only, though the page gets what the server has
    const js = SCOPE + 'ember_console_js.js?v=' + VERSION, y = boot((url) => url === js ? other(url) : okServe(url)); await y.dispatch('install').done();
    const e = y.fetchEvent(js), got = await (await e.answer()).text(); await e.done(); await new Promise((ok) => setTimeout(ok, 5));
    check(got === textOf(js) + '\n' && !(await y.cacheOf('ember-pocket-' + VERSION).match(js)), 'the program for old browsers, asked for first when the site has moved on: the page gets it, and it is not kept as this version\'s');
  }
  { // a worker that cannot be installed is tried again at every visit: that may cost one file's question, never the whole list again (for two weeks it cost everybody 3 MB at each visit)
    const modes = [], serveAs = (answer) => (url, req) => { modes.push(req.cache); return answer(url, req); }, go = async (x) => { modes.length = 0; x.log.fetched.length = 0; try { await x.dispatch('install').done(); return true; } catch (e) { return false; } };
    const late = precache.filter((e) => /\?v=/.test(e)).pop(), cases = [['gone', () => basic(new Response('no', { status: 404 }))], ['redirected', (url) => Object.defineProperty(okServe(url), 'redirected', { value: true })],
      ['other bytes', () => basic(new Response('other'))], ['no answer', () => { throw new TypeError('Failed to fetch'); }]];
    for (const [what, answer] of cases) {
      let broken = true; const x = boot(serveAs((url) => broken && url === SCOPE + late ? answer(url) : okServe(url))), first = await go(x), n1 = x.log.fetched.length;
      const second = await go(x), n2 = x.log.fetched.join(), third = await go(x), n3 = x.log.fetched.join(); await new Promise((ok) => setTimeout(ok, 5));
      check(!first && n1 > precache.length - 8 && !second && !third && n2 === SCOPE + late && n3 === n2 && !modes.includes('reload') && !x.store.has('ember-pocket-' + VERSION), 'a file late in the list that is ' + what + ': the first try asks for the list, the next two for that file only (' + n1 + ', ' + n2.split(',').length + ', ' + n3.split(',').length + ')');
      broken = false; const healed = await go(x);
      check(healed && x.store.get('ember-pocket-' + VERSION).size === precache.length && x.log.fetched.length === precache.length && !x.store.has('ember-tried'), 'and when it is right again the worker is installed, whole, and the note is gone');
      broken = true; await go(x); x.store.set('ember-tried', new Map([[SCOPE + 'tried', new Response('0000000000 ' + late)]])); broken = false; const other = await go(x);
      check(other && x.log.fetched[0] === SCOPE, 'a note of another version is none');
    }
    // the browser's own store may hold damaged bytes under the right tag: it gives them for 'no-cache' (the server says "unchanged"), and only a request past it brings the file
    const hurt = boot(serveAs((url, req) => url === SCOPE + 'app.js?v=' + VERSION && req.cache !== 'reload' ? basic(new Response('half a fi')) : okServe(url)));
    check(await go(hurt) && modes.filter((m) => m === 'reload').length === 1 && hurt.store.get('ember-pocket-' + VERSION).size === precache.length, 'a damaged copy in the browser\'s own store is fetched once more past it, that file alone, and the worker is installed');
  }
  { // who registers asks at once for a newer worker, when there is one from before: a short visit is enough to find it
    const src = read(path.join(ROOT, 'tools', 'pwa', 'pwa_register.js'));
    const run = async (reg) => {
      let n = 0, sent = 0; const on = {}; if (reg) reg.update = () => { n++; return Promise.reject(new Error('no network')); };
      const w = { location: { protocol: 'https:', hostname: 'x.example', search: '' }, navigator: { serviceWorker: { register: () => { sent++; return reg ? Promise.resolve(reg) : Promise.reject(new Error('refused')); } } }, document: { readyState: 'loading', addEventListener: (t, f) => { on[t] = f; } }, addEventListener: () => {}, setTimeout: () => 0 };
      w.window = w; w.top = w; w.self = w; let loose = null; const see = (e) => { loose = e; }; process.on('unhandledRejection', see);
      vm.runInNewContext(src, w); const before = sent; on['ember-shown'](); await new Promise((ok) => setTimeout(ok, 5)); process.off('unhandledRejection', see);
      return [before, sent, n, loose ? 'loose' : 'quiet'].join();
    };
    check(await run({ active: {}, installing: null, waiting: null }) === '0,1,1,quiet', 'after the first picture the page asks the worker of an earlier visit for a newer one, and no network is no fault');
    check(await run({ active: null, installing: {}, waiting: null }) === '0,1,0,quiet' && await run({ active: {}, installing: {}, waiting: null }) === '0,1,0,quiet' && await run({ active: {}, installing: null, waiting: {} }) === '0,1,0,quiet' && await run(null) === '0,1,0,quiet', 'not on the first visit, and not when a newer one is on its way or here already');
  }
  const wrongPage = boot((url) => new Response(url === SCOPE ? '<meta name="ember-build" content="0000000000">' : 'x'));
  let refused = false;
  try { await wrongPage.dispatch('install').done(); } catch (e) { refused = true; }
  check(refused && !wrongPage.store.has('ember-pocket-' + VERSION), 'install fails, leaving no cache, when the server page is another build');
  const broken = boot((url) => url.includes('music_kit.js') ? new Response('nope', { status: 404 }) : okServe(url));
  refused = false;
  try { await broken.dispatch('install').done(); } catch (e) { refused = true; }
  check(refused && !broken.store.has('ember-pocket-' + VERSION), 'install fails, leaving no cache, when one file is missing');

  w.store.set('ember-pocket-old', new Map()); w.store.set('other-app', new Map());
  await w.dispatch('activate').done();
  check(!w.store.has('ember-pocket-old') && w.store.has('other-app') && w.store.has('ember-pocket-' + VERSION), 'activate deletes the other versions\' caches and nothing else');

  const nav = (path, init) => w.fetchEvent(SCOPE + path, Object.assign({ mode: 'navigate' }, init));
  let e = nav('?cart=homefire');
  check(e.used() && (await (await e.answer()).text()) === index && w.log.fetched.pop() === SCOPE + '?cart=homefire', 'online, a page navigation is answered by the network, query intact');
  const offline = boot((url, req) => { throw new TypeError('Failed to fetch'); });
  await w.caches.open('x');
  offline.store.set('ember-pocket-' + VERSION, new Map([[SCOPE, new Response('CACHED PAGE')]]));
  for (const p of ['', '?cart=homefire', '?embed=1&cart=hello&view=code', '?link=1', 'index.html', 'index.html?cart=warmlings']) {
    e = offline.fetchEvent(SCOPE + p, { mode: 'navigate' });
    check(e.used() && (await (await e.answer()).text()) === 'CACHED PAGE', 'offline, the navigation ' + (p || '(root)') + ' is answered with the cached page');
  }
  check(!offline.fetchEvent(SCOPE + 'other/page', { mode: 'navigate' }).used(), 'a navigation to another path is left to the browser');
  const down = boot(() => new Response('boom', { status: 503 }));
  down.store.set('ember-pocket-' + VERSION, new Map([[SCOPE, new Response('CACHED PAGE')]]));
  check((await (await down.fetchEvent(SCOPE, { mode: 'navigate' }).answer()).text()) === 'CACHED PAGE', 'a 5xx from the server falls back to the cached page');
  const down2 = boot(() => new Response('boom', { status: 503 }));
  check((await down2.fetchEvent(SCOPE, { mode: 'navigate' }).answer()).status === 503, 'a 5xx with nothing cached is passed on');
  const gone = boot(() => { throw new TypeError('Failed to fetch'); });
  let rejected = false;
  try { const r = await gone.fetchEvent(SCOPE, { mode: 'navigate' }).answer(); rejected = r.type === 'error'; } catch (err) { rejected = true; }
  check(rejected, 'offline with nothing cached the navigation fails like any offline page');

  const before = w.log.fetched.length;
  e = w.fetchEvent(SCOPE + 'app.js?v=' + VERSION);
  check(e.used() && (await (await e.answer()).text()) === textOf(SCOPE + 'app.js?v=' + VERSION) && w.log.fetched.length === before, 'a stamped script is answered from the cache with no network request');
  e = w.fetchEvent(SCOPE + 'icons/icon-192.png');
  check(e.used() && w.log.fetched.length === before, 'an icon is answered from the cache');
  e = w.fetchEvent(SCOPE + 'ember_console_js.js?v=' + VERSION);
  const fallback = await (await e.answer()).text(); await e.done();
  check(fallback === textOf(SCOPE + 'ember_console_js.js?v=' + VERSION) && w.log.fetched.length === before + 1 && (await w.cacheOf('ember-pocket-' + VERSION).match(SCOPE + 'ember_console_js.js?v=' + VERSION)), 'the wasm2js module goes to the network once and is cached');
  e = w.fetchEvent(SCOPE + 'ember_console_js.js?v=' + VERSION);
  await e.answer();
  check(w.log.fetched.length === before + 1, 'then it comes from the cache');
  e = w.fetchEvent(SCOPE + 'ide_md.js?v=0123456789');
  const old = await (await e.answer()).text(); await e.done();
  check(old === textOf(SCOPE + 'ide_md.js?v=0123456789') && w.log.fetched.length === before + 2 && !(await w.cacheOf('ember-pocket-' + VERSION).match(SCOPE + 'ide_md.js?v=0123456789')), 'an older page\'s stamped lazy load goes to the network and is not cached');
  const lone = boot(() => { throw new TypeError('Failed to fetch'); });
  rejected = false;
  try { await lone.fetchEvent(SCOPE + 'ide_md.js?v=' + VERSION).answer(); } catch (err) { rejected = true; }
  check(rejected, 'a cache miss with no network fails as a network error, not as a made-up 404');

  check(!w.fetchEvent(SCOPE + 'app.js', { method: 'POST' }).used(), 'a POST is left alone');
  check(!w.fetchEvent('https://example.com/fonts.css').used() && !w.fetchEvent(ORIGIN + '/app.js?v=' + VERSION).used(), 'another origin and a path outside the scope are left alone');
  check(!w.fetchEvent(SCOPE + 'sw.js').used(), 'the worker\'s own file is left alone');
  check(['admin', 'admin/', 'admin/index.html'].every((p) => !w.fetchEvent(SCOPE + p, { mode: 'navigate' }).used()) && !w.fetchEvent(SCOPE + 'admin/admin.js?v=' + VERSION).used(), 'and so is all of admin/, which is not in its list');

  if (failures) { console.log('pwa_site_test: FAILED ' + failures + ' of ' + checks); process.exit(1); }
  console.log('pwa_site_test: PASS (' + checks + ' checks)');
})().catch((err) => { console.log('FAIL ' + (err && err.stack || err)); console.log('pwa_site_test: FAILED'); process.exit(1); });
