// node store_check.mjs : a browser store that does not answer must not hold a game, and nothing may go over the saves it could not read. On the REAL console page.
//   HS=/usr/bin/chromium OUT=/some/dir [PORT=9841 DBG=9843 ONLY=saves] node tools/page_check/store_check.mjs [repo_root]
// The silence is a real one: a second tab of the same browser holds the store with an older version open and asks for a newer one, so that every open of the page waits until that tab
// lets go (it then takes its change back: the saves are as they were). Checked: a game with saves, an endless world and a game with neither start all the same (the first two after three
// seconds, with one line for the player); a save, a house and the page going away write nothing; when the store answers, the line offers the save and the running game is not touched;
// Load brings it, Keep saves the running game over it. The line covers no button of the console on a phone. And a Reset with a text that does not compile gives the game its saves again.
import { start, sleep } from './lib_author.mjs';

const S = start(9841, 9843);
await S.begin();
const { check, ev, evj, wait, section, g } = S;
const DB = 'ember-pocket-blobs';
const SAVES = `// STORE CHECK, SAVES
global buf: u8[4];
global v: i64 = 0;
global up: i64 = 0;
@on_tick
fn tick() {
    if (up == 0) { up = 1; let a: u8[] = buf[..]; if (blob_load(a, 0) == 4) { v = buf[0] as i64; } }
    if (btnp(5)) { v += 1; buf[0] = (v & 255) as u8; buf[3] = 77; let a: u8[] = buf[..]; blob_save(a, 4 * 16); }
    cls(1); color(15); cursor(8, 8); text("SAVED GAME "); num(v);
    save(40, v); save(41, blob_info(0, 0)); save(42, 1000);
}
`;
const LAND = `// STORE CHECK, LAND
@land
fn land(x0: i64, z0: i64) {
    vox_box(at(x0, 0, z0), at(x0 + 15, 12, z0 + 15), 1, -1);
}
@entry
fn boot() -> i64 { vox_block(1, 3, 3, 3); vox_block(2, 9, 9, 9); vox_endless(7); return 1; }
@on_tick
fn tick() {
    vox_cam(8 * 256, 20 * 256, 8 * 256); vox_look(0, 0 - 300, 60, 0);
    if (btnp(5)) { vox_box(at(8, 13, 12), at(8, 18, 12), 2, -1); }
    vox_draw(); color(15); cursor(8, 8); text("LAND");
    save(40, vox_get(8, 15, 12)); save(41, vox_saved()); save(42, vox_ready());
}
`;
const PLAIN = '// STORE CHECK, PLAIN\nglobal n: i64 = 0;\n@on_tick\nfn tick() { n += 1; cls(1); color(15); cursor(8, 8); text("PLAIN"); save(40, n); save(42, 1000); }\n';
const slot = (i) => ev('(function () { const M = EP.App.M; return M.HEAP32[(M._ec_saves() >> 2) + ' + i + ']; })()');
const slotIs = (i, v, ms = 15000) => wait('(function () { const M = EP.App.M; return M.HEAP32[(M._ec_saves() >> 2) + ' + i + '] ' + v + '; })()', ms);
const line = () => evj("(function () { const e = document.getElementById('storeLine'); return e && !e.hidden ? { what: e.dataset.what, text: e.firstChild.textContent, buttons: Array.prototype.slice.call(e.children, 1).map(function (b) { return b.textContent; }) } : { what: '' }; })()");
const lineIs = (what, ms = 15000) => wait("(function () { const e = document.getElementById('storeLine'); return (e && !e.hidden ? e.dataset.what : '') === '" + what + "'; })()", ms);
const button = (text) => S.pressEl("Array.prototype.filter.call(document.querySelectorAll('#storeLine button'), function (b) { return b.textContent === '" + text + "'; })[0]", text);
// every record of the store: key, number, first bytes
const recordsNow = async () => { const r = await g.send('Runtime.evaluate', { expression: `(async function () { const db = await new Promise(function (ok) { const r = indexedDB.open('${DB}', 1); r.onsuccess = function () { ok(r.result); }; r.onerror = function () { ok(null); }; }); if (!db) return 'no store';
  const all = await new Promise(function (ok) { const o = [], q = db.transaction('b', 'readonly').objectStore('b').openCursor(); q.onsuccess = function () { const c = q.result; if (!c) { ok(o); return; } o.push(c.key + ' ' + c.value.counter + ' ' + c.value.crc); c.continue(); }; }); db.close(); return JSON.stringify(all); })()`, awaitPromise: true, returnByValue: true }); return r.result.result.value; };
// the B button as the pad gives it, for one tick, through the page's own step
const pressB = () => ev('EP.App.step(32, 1); EP.App.step(0, 1); 1');

// the tab that holds the store
let holder = null;
async function holdStore() {
  if (!holder) {
    const id = (await g.send('Target.createTarget', { url: S.BASE.replace('index.html', 'carts/index.json'), background: true })).result.targetId;
    let t = null;
    for (let i = 0; i < 100 && !t; i++) { t = (await (await fetch('http://127.0.0.1:' + (process.env.DBG || 9843) + '/json/list')).json()).find((x) => x.id === id); if (!t) await sleep(100); }
    const ws = new WebSocket(t.webSocketDebuggerUrl); await new Promise((r, j) => { ws.onopen = r; ws.onerror = j; });
    let n = 0; const pend = new Map();
    ws.onmessage = (m) => { const d = JSON.parse(m.data); if (pend.has(d.id)) { pend.get(d.id)(d); pend.delete(d.id); } };
    holder = { ev: (expression) => new Promise((ok) => { pend.set(++n, (d) => ok(d.result && d.result.result && d.result.result.value)); ws.send(JSON.stringify({ id: n, method: 'Runtime.evaluate', params: { expression, awaitPromise: true, returnByValue: true } })); }) };
    for (let i = 0; i < 50; i++) {
      if ((await holder.ev('document.readyState')) === 'complete') break;
      await sleep(100);
    }
  }
  return holder.ev(`(async function () { const r = indexedDB.open('${DB}', 1); r.onupgradeneeded = function () { r.result.createObjectStore('b'); };
    window.held = await new Promise(function (ok) { r.onsuccess = function () { ok(r.result); }; r.onerror = function () { ok(null); }; });
    const u = window.newer = indexedDB.open('${DB}', 2); u.onupgradeneeded = function () { u.transaction.abort(); }; u.onerror = function (e) { e.preventDefault(); };
    // Timeout fallback if IndexedDB never emits onblocked
    return await new Promise(function (ok) { u.onblocked = function () { ok('held'); }; setTimeout(function () { ok('not held'); }, 5000); }); })()`);
}
const letGo = () => holder.ev('window.held.close(); 1');

// (each section has a cart of its own in the picker, so that none finds the saves of another: the store is never deleted here, a deleteDatabase beside an open can stay without any answer)
async function open(cart, src, held, size = [1280, 900, false], more = '') {
  await S.setViewport(...size);
  await g.nav(S.BASE + '?first=1&embed=1');   // (an embedded page writes nothing when it goes: the draft below stays)
  await ev(`localStorage.clear(); localStorage.setItem('ember-pocket:v1:draft:${cart}', ${JSON.stringify(src)})`);
  await g.nav('about:blank');
  if (held) check((await holdStore()) === 'held', 'another tab holds the store');
  await g.nav(S.BASE + '?cart=' + cart + '&n=' + size[0] + more);
  return wait("window.EP && EP.App && EP.App.state.loaded && EP.App.state.cartId === '" + cart + "'", 60000);
}
const ticks = () => ev('EP.App.M._ec_stat(0)');

await S.setViewport(1280, 900, false); await g.nav(S.BASE + '?first=1');

await section('plain', async () => {
  await open('hello', PLAIN, true);
  check(await wait('EP.App.M._ec_stat(0) > 0', 2500), 'plain: a game that keeps nothing in the store starts at once while the store is silent (tick ' + (await ticks()) + ')');
  // Negative control: wait past the 3 s store-hang timeout to prove no line appears
  await sleep(4500);
  check((await line()).what === '', 'plain: and its player hears nothing of it');
  await letGo();
});

for (const [name, cart, src, there] of [['saves', 'hello', SAVES, 2], ['land', 'last_ember', LAND, 2]]) {
  await section(name, async () => {
      // the save of before
    await open(cart, src, false); await slotIs(42, '> 40', 60000);
    await pressB();
    if (name === 'saves') { await slotIs(41, '=== 2', 5000); await pressB(); }
    else await wait('EP.App.M._ec_stat(0) > 0', 5000);
    await slotIs(40, '=== ' + there); check((await slot(40)) === there && (await slotIs(41, name === 'saves' ? '=== 2' : '=== 0', 60000)), name + ': the game of before is stored (' + (await slot(40)) + ', ' + (await slot(41)) + ')');
    const was = await recordsNow(); check(was.length > 10, name + ': ' + was.slice(0, 120));
    // the silent store
    await open(cart, src, true);
    const t0 = Date.now(), up = await wait('EP.App.M._ec_stat(0) > 0', 15000);
    check(up && (await lineIs('late', 2000)), name + ': the store is silent: the game starts without its saves after ' + (Date.now() - t0) + ' ms, and the line says so ' + JSON.stringify(await line()));
    await S.shot(name + '_late');
    check(await slotIs(42, '> 40', 60000) && (await slot(40)) !== there, name + ': it runs, as a new game (' + (await slot(40)) + ', ready ' + (await slot(42)) + ')');
    await pressB();
    if (name === 'saves') {
      await slotIs(41, '=== 3', 5000);
      await slotIs(40, '=== 1', 5000);
      check((await slot(41)) === 3 && (await slot(40)) === 1, 'saves: a save is told NOT KEPT (state ' + (await slot(41)) + ')');
    } else {
      await slotIs(40, '=== 2', 5000);
      await wait('(EP.App.M.HEAP32[(EP.App.M._ec_saves() >> 2) + 41] & 1) === 1', 5000);
      check((await slot(40)) === 2 && ((await slot(41)) & 1) === 1, 'land: a house is built and stays unsaved (vox_saved ' + (await slot(41)) + ')');
    }
    const before = await slot(40);
    await letGo();
    check(await lineIs('offer', 20000), name + ': the other tab lets go: the line offers the saves ' + JSON.stringify(await line()));
    await S.shot(name + '_offer');
    const n0 = await ticks(); await wait('EP.App.M._ec_stat(0) >= ' + (n0 + 10), 5000);
    check((await slot(40)) === before && (await ticks()) > n0, name + ': the running game is not touched');
    const n1 = await ticks(); await pressB();
    if (name === 'saves') await slotIs(40, '=== 2', 5000);
    else await wait('EP.App.M._ec_stat(0) >= ' + (n1 + 5), 5000);
    await ev("window.dispatchEvent(new Event('pagehide')); 1"); await sleep(300);
    check((await recordsNow()) === was, name + ': the store is as it was, byte for byte, also after another save and after the page went away');
    const oldTicks = await ticks();
    await button('Load my saves');
    await wait(`EP.App.M._ec_stat(0) < ${oldTicks}`, 15000);
    // The restarted game waits for its saves to be read from the store (the page's own loop does; EP.App.step does not): a press before that reaches a game that has none yet (it counts
    // from 0 and saves 1), and slot 40 still shows the running game's 2 from before the restart. So: until the page lets the game tick, and it has ticked once.
    await wait('!EP.App.state.waitsForSaves && EP.App.M._ec_stat(0) > 0', 60000);
    check(await slotIs(40, '=== ' + there, 60000) && (await line()).what === '', name + ': Load: the game starts again with what was stored (' + (await slot(40)) + ')');
    if (name === 'saves') {
      await pressB();
      const a40 = await slotIs(40, '=== 3', 5000), a41 = a40 && await slotIs(41, '=== 2', 15000);
      check(a40 && a41, 'saves: and saves again' + (a40 && a41 ? '' : ' (what the page shows now: ' + JSON.stringify({ s40: await slot(40), s41: await slot(41), s42: await slot(42), ticks: await ticks(), line: await line(), waits: await ev('EP.App.state.waitsForSaves'), pending: await ev('EP.App.M._ec_blob_pending(0)') }) + ')'));
    }
    if (name === 'saves') {
      // Control: what the wait above is for. With the store silent again a restart waits for its saves; a press in that time reaches a game that has none, and it counts from 0
      // (slot 40 is 1, not 3). So the check "and saves again" sees a press that came too early.
      check((await holdStore()) === 'held', 'saves: control: another tab holds the store again');
      await ev("EP.App.compile('reset'); 1");
      check(await wait('EP.App.state.waitsForSaves', 5000), 'saves: control: the restarted game waits for its saves');
      await pressB();
      check((await slot(40)) !== 3, 'saves: control: a press that comes before the saves are read reaches a game without them (slot 40 is ' + (await slot(40)) + ', not 3)');
      await letGo();
      await wait('!EP.App.state.waitsForSaves', 30000);
    }
  });
}

await section('keep', async () => {
  await open('warmlings', SAVES, false); await slotIs(42, '> 40'); await pressB(); await slotIs(41, '=== 2'); await pressB(); await slotIs(40, '=== 2'); await slotIs(41, '=== 2'); await pressB(); await slotIs(40, '=== 3'); await slotIs(41, '=== 2');
  await open('warmlings', SAVES, true, [390, 844, true], '&console=plus'); check(await lineIs('late'), 'keep: on a phone the line comes, too');
  const over = (screen) => evj("(function () { const l = document.getElementById('storeLine').getBoundingClientRect(); return { in: l.left >= 0 && l.right <= innerWidth && l.top >= 0, small: Array.prototype.some.call(document.querySelectorAll('#storeLine button'), function (b) { return b.getBoundingClientRect().height < 44; }), over: Array.prototype.filter.call(document.querySelectorAll('#shell button, #dpad, #stickL, #stickR, .ph-bar-el, .ph-fab" + (screen ? ', #screen' : '') + "'), function (e) { if (!e.getClientRects().length || getComputedStyle(e).visibility === 'hidden') return false; const r = e.getBoundingClientRect(); return l.left < r.right && l.right > r.left && l.top < r.bottom && l.bottom > r.top; }).map(function (e) { return e.id || e.className; }) }; })()");
  const a = await over(true); await S.shot('phone_late');
  await pressB(); await letGo(); await lineIs('offer', 20000);
  const b = await over(true); await S.shot('phone_offer');
  await S.setViewport(844, 390, true);
  await wait('innerWidth === 844 && innerHeight === 390', 5000);
  await g.send('Runtime.evaluate', { expression: 'new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))', awaitPromise: true });
  const c = await over(false); await S.shot('phone_offer_sideways');
  await S.setViewport(390, 844, true);
  await wait('innerWidth === 390 && innerHeight === 844', 5000);
  check(c.in && !c.small && c.over.length === 0, 'keep: sideways it covers no button either ' + JSON.stringify(c));
  check(a.in && b.in && !a.small && !b.small && a.over.length === 0 && b.over.length === 0, 'keep: the line is on the screen, its buttons are 44 px or more, and it covers neither the picture nor a button of the console ' + JSON.stringify([a, b]));
  await button('Replace my old saves');
  check((await line()).what === '' && (await slot(40)) === 1, 'keep: the game runs on as it was (' + (await slot(40)) + ')');
  await pressB();
  check(await slotIs(41, '=== 2') && (await slot(40)) === 2, 'keep: its next save is kept');
  await g.nav(S.BASE + '?cart=warmlings&n=again'); await wait('window.EP && EP.App && EP.App.state.loaded', 60000);
  check(await slotIs(40, '=== 2') , 'keep: and is the one the next start finds (' + (await slot(40)) + ')');
});

await section('reset', async () => {
  await open('homefire', SAVES, false); await slotIs(42, '> 40'); await pressB(); await slotIs(41, '=== 2'); await pressB(); await slotIs(40, '=== 2'); await slotIs(41, '=== 2');
  await ev("EP.App.editor().ext.apply(0, 0, 'fn broken( {\\\\n', 0, 0, 'type'); EP.App.compile('reset'); 1".replace(/\\\\n/, '\\n'));
  check((await ev('EP.App.state.errCount')) > 0 && await slotIs(40, '=== 2') && await slotIs(41, '=== 2'), 'reset: with a text that does not compile the last good build starts again, with its save (' + (await slot(40)) + ', state ' + (await slot(41)) + ')');
  await pressB(); await slotIs(40, '=== 3'); await slotIs(41, '=== 2'); await g.nav('about:blank'); await open('homefire', SAVES, false);
  check(await slotIs(40, '=== 3'), 'reset: and what it saves after that is the newest at the next start (' + (await slot(40)) + ')');
});
check(S.errs().length === 0, 'no console error (' + S.errs().slice(0, 2).join(' ; ') + ')');
S.finish('store_check');
