// node handheld_check.mjs : drives the REAL console page in a headless browser (CDP) and checks "Export for handheld" in the Share menu:
// the row, the dialog (games ticked, the program or only games), the zip that comes out (valid, the layout, the picture of the game on screen),
// the refusal when the program is not on the site, and when its file is damaged.
//   HS=/path/to/chrome-or-chrome-headless-shell OUT=/some/dir [PORT=9771 DBG=9773] node tools/page_check/handheld_check.mjs [repo_root]
// It stages the site (tools/stage_console_site.sh and tools/stage_handheld.sh with a made-up program) into OUT/site, serves it itself and prints
// one line per check; exit code 1 on a failure. Never the user's browser. Not part of CI (like the other page_check scripts): the logic is in
// console/tests/handheld_export_test.cjs and tools/arkos/test_export_qemu.sh, which are.
if (typeof WebSocket === 'undefined') {
  const { spawnSync } = await import('node:child_process');
  const again = spawnSync(process.execPath, ['--experimental-websocket', ...process.argv.slice(1)], { stdio: 'inherit' });
  process.exit(again.status === null ? 1 : again.status);
}
import http from 'node:http';
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import { execFileSync, spawnSync } from 'node:child_process';
import { launch, sleep } from '../display/gl/cdp.mjs';

const root = path.resolve(process.argv[2] || path.join(path.dirname(new URL(import.meta.url).pathname), '..', '..'));
const OUT = process.env.OUT; if (!OUT) throw new Error('set OUT');
const PORT = +(process.env.PORT || 9771), DBG = +(process.env.DBG || 9773);
fs.mkdirSync(OUT, { recursive: true });
let fails = 0;
function check(cond, msg) { console.log((cond ? 'ok   ' : 'FAIL ') + msg); if (!cond) fails++; }

// a made-up program (an AArch64 ELF header and noise) and the staged site
const prog = Buffer.alloc(1200000); let s = 99; for (let i = 0; i < prog.length; i++) { s = (Math.imul(s, 1664525) + 1013904223) >>> 0; prog[i] = s >>> 24; }
Buffer.from([0x7f, 0x45, 0x4c, 0x46, 2, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 0xb7, 0]).copy(prog, 0);
const rt = path.join(OUT, 'rt'), site = path.join(OUT, 'site');
fs.mkdirSync(rt, { recursive: true });
fs.writeFileSync(path.join(rt, 'ember_pocket_arkos'), prog);
fs.writeFileSync(path.join(rt, 'runtime.json'), JSON.stringify({ format: 1, file: 'ember_pocket_arkos', size: prog.length, sha256: crypto.createHash('sha256').update(prog).digest('hex'), version: 'vtest', commit: 'x', glibc_max: '2.27', arch: 'aarch64' }));
execFileSync('bash', [path.join(root, 'tools', 'stage_console_site.sh'), root, site], { stdio: 'ignore' });
execFileSync('bash', [path.join(root, 'tools', 'stage_handheld.sh'), root, site], { stdio: 'ignore', env: { ...process.env, EMBER_HANDHELD_RUNTIME_DIR: rt } });

let damaged = false, missing = false;
const MIME = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css', '.json': 'application/json' };
const srv = http.createServer((q, r) => {
  let u = '/'; try { u = decodeURIComponent(q.url.split('?')[0]); } catch (e) { r.writeHead(400); r.end(); return; }
  if (u === '/') u = '/index.html';
  const f = path.join(site, u);
  if (!f.startsWith(site + path.sep) || !fs.existsSync(f) || fs.statSync(f).isDirectory() || (missing && u.startsWith('/handheld/') && u !== '/handheld/kit.json')) { r.writeHead(404); r.end(); return; }
  let body = fs.readFileSync(f);
  if (damaged && u === '/handheld/ember_pocket_arkos') { body = Buffer.from(body); body[600000] ^= 1; }
  r.writeHead(200, { 'content-type': MIME[path.extname(f)] || 'application/octet-stream', 'cache-control': 'no-store' });
  r.end(body);
}).listen(PORT, '127.0.0.1');

const A = await launch(path.join(OUT, '.profile'), DBG, ['--headless=new', '--no-sandbox', '--disable-dev-shm-usage', '--disable-gpu']);
const dl = path.join(OUT, 'dl'); fs.mkdirSync(dl, { recursive: true });
await A.send('Browser.setDownloadBehavior', { behavior: 'allow', downloadPath: dl });
const wait = async (expr, ms = 15000) => { for (let t = 0; t < ms; t += 100) { if (await A.ev('!!(' + expr + ')')) return true; await sleep(100); } return false; };
const click = (sel) => A.ev('(function(){var e=document.querySelector(' + JSON.stringify(sel) + '); if(!e) return false; e.click(); return true;})()');
const BASE = 'http://127.0.0.1:' + PORT + '/index.html';
async function open() {
  await A.nav(BASE);
  check(await wait('window.EP && EP.HandheldExport && EP.App && EP.App.state.loaded && document.querySelector(".tb-share button, .tb-share .tb-btn")'), 'the page is loaded with the export module');
  // a game is running: the picture of the export is its frame
  await A.ev('(function(){var s=document.getElementById("cartPick"); s.value="last_ember"; s.dispatchEvent(new Event("change"));})()');
  await wait('EP.App.state.loaded && EP.App.state.cartId === "last_ember" && EP.App.M._ec_stat(0) >= 5', 30000);
}
async function dialogTitle() { return A.ev('(document.querySelector(".ep-modal-card h3")||{}).textContent'); }
async function openShare() {
  await A.ev('document.querySelector(".tb-share > button, .tb-share > .tb-btn").click()');
  await wait('Array.prototype.some.call(document.querySelectorAll("#sharePop button"), function(b){return b.textContent==="Export for handheld";})', 10000);
}
const rowButton = () => A.ev('(Array.prototype.find.call(document.querySelectorAll("#sharePop button"), function(b){return b.textContent==="Export for handheld";})||{}).textContent');
const clickRow = () => A.ev('(function(){var b=Array.prototype.find.call(document.querySelectorAll("#sharePop button"), function(b){return b.textContent==="Export for handheld";}); if(!b) return false; b.click(); return true;})()');
const clickModal = (label) => A.ev('(function(){var b=Array.prototype.find.call(document.querySelectorAll(".ep-modal-card button"), function(b){return b.textContent===' + JSON.stringify(label) + ';}); if(!b||b.disabled) return false; b.click(); return true;})()');

await open();
await openShare();
check((await rowButton()) === 'Export for handheld', 'the Share menu has "Export for handheld"');
check(await clickRow(), 'the row can be clicked');
check(await wait('document.querySelector(".ep-modal-card")'), 'a dialog opens');
if (process.env.SHOT) await A.shot(process.env.SHOT);
check((await dialogTitle()) === 'Export for handheld', 'the dialog is titled Export for handheld');
const boxes = await A.ev('document.querySelectorAll(".ep-modal-list input[type=checkbox]").length');
const ticked = await A.ev('document.querySelectorAll(".ep-modal-list input[type=checkbox]:checked").length');
check(boxes >= 5, 'the dialog lists the games (' + boxes + ')');
check(ticked === 1, 'the game on screen is ticked (' + ticked + ')');
check(await A.ev('document.querySelector(".ep-modal-list input[type=checkbox]:checked").value') === 'last_ember', 'and it is Last Ember');
check(await A.ev('document.querySelectorAll(".ep-modal-card input[type=radio]").length') === 2, 'two choices: everything, or only the games');
await A.ev('document.querySelectorAll(".ep-modal-list input[type=checkbox]").forEach(function(b){b.checked=false; b.dispatchEvent(new Event("change"));})');
check((await A.ev('(Array.prototype.find.call(document.querySelectorAll(".ep-modal-card button"), function(b){return b.textContent==="Make the zip";})||{}).disabled')) === true, 'with no game ticked the button waits');
await A.ev('(function(){var l=document.querySelectorAll(".ep-modal-list input[type=checkbox]"); l[0].checked=true; l[1].checked=true; l[0].dispatchEvent(new Event("change"));})()');
check(await clickModal('Make the zip'), 'Make the zip');
let zipFile = null;
for (let i = 0; i < 100 && !zipFile; i++) { await sleep(200); zipFile = fs.readdirSync(dl).find((f) => f.endsWith('.zip')); }
check(!!zipFile, 'a zip was downloaded');
if (zipFile) {
  const z = path.join(dl, zipFile);
  check(spawnSync('unzip', ['-tq', z]).status === 0, 'the zip tests clean');
  const names = spawnSync('unzip', ['-Z1', z], { encoding: 'utf8' }).stdout.split('\n').filter(Boolean);
  check(names.includes('ports/Ember Pocket.sh') && names.includes('ports_scripts/Ember Pocket.sh') && names.includes('ports/emberpocket/ember_pocket_native'), 'the zip holds both launchers and the program');
  check(names.filter((n) => /scripts\/.*\.ember$/.test(n)).length === 2 && names.filter((n) => /scripts\/.*\.bmp$/.test(n)).length === 2, 'two games with two pictures');
  const pic = spawnSync('unzip', ['-p', z, 'ports/emberpocket/scripts/last_ember.bmp'], { maxBuffer: 1 << 20 }).stdout;
  const dflt = fs.readFileSync(path.join(root, 'tools', 'arkos', 'default_icon.bmp'));
  check(pic.length === 54 + 24 * 24 * 3 && pic[0] === 0x42 && pic.readInt32LE(18) === 24 && Buffer.compare(pic, dflt) !== 0, 'the picture of the running game is its own frame, 24 x 24 (not the shared picture)');
  check(!names.some((n) => /gamelist|\.sav$|\.epsav$/.test(n)), 'no gamelist and no save in the zip');
  const nat = spawnSync('unzip', ['-p', z, 'ports/emberpocket/ember_pocket_native'], { maxBuffer: 1 << 26 }).stdout;
  check(Buffer.compare(nat, prog) === 0, 'the program in the zip is the program of the site, byte for byte');
}
check(await wait('Array.prototype.some.call(document.querySelectorAll(".ep-modal-card h3"), function(h){return h.textContent==="Your handheld zip is ready";})'), 'the steps are shown after the download');
check(await A.ev('document.querySelector(".ep-modal-card .ep-modal-text").textContent.indexOf("TOP folder") > 0'), 'the steps say where to unzip');
await clickModal('OK');

// the program is damaged on the way: refused, nothing downloaded
for (const f of fs.readdirSync(dl)) fs.renameSync(path.join(dl, f), path.join(dl, 'first_' + f));
damaged = true;
await open(); await openShare(); await clickRow();
await wait('document.querySelector(".ep-modal-card")'); await clickModal('Make the zip');
check(await wait('Array.prototype.some.call(document.querySelectorAll(".ep-modal-card .ep-modal-text"), function(p){return /damaged/.test(p.textContent);})'), 'a damaged program is refused with a clear text');
await sleep(500); // negative control: confirm no zip download starts after refusal
check(!fs.readdirSync(dl).some((f) => f.endsWith('.zip') && !f.startsWith('first_')), 'and no zip is made');
await clickModal('OK');
damaged = false;

// the program is not on the site: the dialog still opens, says so and offers only the games
missing = true;
await open(); await openShare(); await clickRow();
check(await wait('Array.prototype.some.call(document.querySelectorAll(".ep-modal-card .ep-modal-text"), function(p){return /not on this site yet/.test(p.textContent);})'), 'no program on the site: the dialog says so');
check(await A.ev('document.querySelectorAll(".ep-modal-card input[type=radio]").length') === 1, 'and offers only the games');
for (const f of fs.readdirSync(dl)) if (f.endsWith('.zip') && !f.startsWith('first_')) fs.renameSync(path.join(dl, f), path.join(dl, 'second_' + f));
check(await clickModal('Make the zip'), 'Make the zip with only games');
let gz = null;
for (let i = 0; i < 100 && !gz; i++) { await sleep(200); gz = fs.readdirSync(dl).find((f) => f.endsWith('.zip') && !f.startsWith('first_') && !f.startsWith('second_')); }
check(!!gz, 'a zip was downloaded');
if (gz) {
  const names = spawnSync('unzip', ['-Z1', path.join(dl, gz)], { encoding: 'utf8' }).stdout.split('\n').filter(Boolean);
  check(names.length > 0 && names.every((n) => n.startsWith('ports/emberpocket/scripts/')), 'it holds nothing but the game and its picture');
}
A.close(); srv.close();
console.log(fails ? fails + ' FAILED' : 'handheld_check: PASS');
process.exit(fails ? 1 : 0);
