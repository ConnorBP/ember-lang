#!/usr/bin/env node
// console/tests/saves_isolation_test.cjs <REPO>
// Tests per-cart web save isolation across built-in/official, community market, local My Carts,
// and shared preview origins, plus upsertMarketCart hardening, legacy save-key migration,
// EP.MyCarts local save lifecycle, and EP.Saves export/import backward compatibility.
// Prints `saves_isolation_test: PASS` or exits 1. Pure 7-bit ASCII.
'use strict';

const fs = require('fs');
const path = require('path');

const REPO = path.resolve(process.argv[2] || '.');
const WEB = path.join(REPO, 'web', 'console');

const Saves = require(path.join(WEB, 'saves.js'));
const MyCarts = require(path.join(WEB, 'my_carts.js'));
const CartStore = require(path.join(WEB, 'cart_store.js'));

let checks = 0;
let failures = 0;

function check(ok, msg) {
  checks++;
  if (!ok) {
    failures++;
    console.log('FAIL ' + msg);
  }
}

function eq(a, b, msg) {
  checks++;
  const x = JSON.stringify(a);
  const y = JSON.stringify(b);
  if (x !== y) {
    failures++;
    console.log('FAIL ' + msg + '\n  got      ' + x + '\n  expected ' + y);
  }
}

function makeStore() {
  const m = new Map();
  return {
    get: (k) => (m.has(k) ? m.get(k) : null),
    set: (k, v) => { m.set(k, String(v)); },
    del: (k) => { m.delete(k); },
    keys: (p) => Array.from(m.keys()).filter((k) => k.startsWith(p)),
    durable: () => true,
    _map: m,
  };
}

const NS = 'ember-pocket:v1:';

console.log('-- 1. origin classification & save key namespacing');
{
  const builtin = { id: 'homefire', title: 'HOMEFIRE', orig: '// builtin' };
  const officialMkt = { id: 'homefire', slug: 'homefire', title: 'HOMEFIRE', orig: '// off v2', market: true, official: true };
  const communityMkt = { id: 'mkt_homefire', slug: 'homefire', title: 'Community Homefire', orig: '// comm', market: true, official: false };
  const localCart = { id: 'my_homefire', title: 'My Homefire', orig: '', user: true };
  const previewCart = { id: '#link', title: 'Shared', orig: '', preview: true };

  eq(Saves.cartOrigin(builtin), 'official', 'built-in origin is official');
  eq(Saves.cartOrigin(officialMkt), 'official', 'official market cart origin is official');
  eq(Saves.cartOrigin(communityMkt), 'market', 'community market cart origin is market');
  eq(Saves.cartOrigin(localCart), 'local', 'user cart origin is local');
  eq(Saves.cartOrigin(previewCart), 'preview', 'shared preview origin is preview');

  eq(Saves.saveKey(NS, builtin), NS + 'saves:official:homefire', 'built-in saveKey');
  eq(Saves.saveKey(NS, officialMkt), NS + 'saves:official:homefire', 'official market update shares built-in saveKey');
  eq(Saves.saveKey(NS, communityMkt), NS + 'saves:market:homefire', 'community market saveKey uses slug');
  eq(Saves.saveKey(NS, localCart), NS + 'saves:local:my_homefire', 'local cart saveKey');
  eq(Saves.saveKey(NS, previewCart), NS + 'saves:#link', 'preview saveKey stays in previewMem namespace');

  const keys = new Set([
    Saves.saveKey(NS, builtin),
    Saves.saveKey(NS, communityMkt),
    Saves.saveKey(NS, localCart),
    Saves.saveKey(NS, previewCart),
  ]);
  eq(keys.size, 4, 'built-in, community market, local, and preview save keys are all distinct');

  eq(Saves.stampKey(NS, builtin), NS + 'saves-stamp:official:homefire', 'official stampKey');
  eq(Saves.stampKey(NS, communityMkt), NS + 'saves-stamp:market:homefire', 'community market stampKey');
  eq(Saves.stampKey(NS, localCart), NS + 'saves-stamp:local:my_homefire', 'local stampKey');
  eq(Saves.stampKey(NS, previewCart), NS + 'saves-stamp:#link', 'preview stampKey');
}

console.log('-- 2. legacy save migration & strict community isolation');
{
  const store = makeStore();
  const builtin = { id: 'homefire', title: 'HOMEFIRE', orig: '// builtin' };
  const community = { id: 'mkt_homefire', slug: 'homefire', title: 'Community Homefire', orig: '// comm', market: true, official: false };
  const local = { id: 'my_homefire', title: 'My Homefire', orig: '', user: true };

  // Pre-existing legacy saves before origin namespacing
  store.set(NS + 'saves:homefire', JSON.stringify([42, 99]));
  store.set(NS + 'saves:my_homefire', JSON.stringify([7, 8]));

  eq(Saves.readSlots(store, NS, builtin), [42, 99], 'built-in transparently reads legacy saves:homefire');
  eq(Saves.readSlots(store, NS, local), [7, 8], 'local My Cart transparently reads legacy saves:my_homefire');
  eq(Saves.readSlots(store, NS, community), [], 'community market cart NEVER reads legacy saves:homefire');
  eq(Saves.legacySaveKey(NS, community), null, 'community market cart has no legacy fallback key');

  // Writing to community cart does NOT affect built-in or local saves
  Saves.writeSlots(store, NS, community, [500, 600]);
  eq(Saves.readSlots(store, NS, community), [500, 600], 'community market reads its own saves');
  eq(Saves.readSlots(store, NS, builtin), [42, 99], 'built-in save untouched by community write');
  eq(Saves.readSlots(store, NS, local), [7, 8], 'local save untouched by community write');

  // Writing to built-in persists to saves:official:homefire and takes precedence over legacy
  Saves.writeSlots(store, NS, builtin, [42, 100]);
  eq(store.get(NS + 'saves:official:homefire'), '[42,100]', 'built-in writes to saves:official:homefire');
  eq(Saves.readSlots(store, NS, builtin), [42, 100], 'built-in reads updated official save');

  // Clearing built-in (writing []) overrides legacy instead of falling back
  Saves.writeSlots(store, NS, builtin, []);
  eq(Saves.readSlots(store, NS, builtin), [], 'cleared official save does not fall back to legacy');
}

console.log('-- 3. upsertMarketCart hardening (community never overwrites built-in; official updates preserve saves)');
{
  const store = makeStore();
  const carts = [
    { id: 'launcher', title: 'LAUNCHER', orig: '// boot' },
    { id: 'homefire', title: 'HOMEFIRE', orig: '// builtin homefire v1' },
    { id: 'last_ember', title: 'LAST EMBER', orig: '// builtin last_ember v1' },
    { id: 'my_quest', title: 'My Quest', orig: '', user: true },
  ];

  // Existing built-in homefire legacy save
  store.set(NS + 'saves:homefire', JSON.stringify([1234, 56]));

  // Unofficial community cart tries to use built-in slug "homefire"
  const r1 = Saves.resolveMarketUpsert(carts, {
    id: 'homefire', slug: 'homefire', title: 'Unofficial Homefire Clone',
    src: '// rogue community cart', official: false,
  });
  check(r1.created === true, 'unofficial homefire creates distinct entry');
  eq(r1.cart.id, 'mkt_homefire', 'unofficial colliding cart gets mkt_homefire internal id');
  eq(r1.cart.slug, 'homefire', 'unofficial cart preserves slug');
  check(r1.cart.market === true && r1.cart.official === false, 'unofficial cart flags set');
  const builtInHf = carts.find((c) => c.id === 'homefire');
  eq(builtInHf.orig, '// builtin homefire v1', 'built-in homefire source NOT overwritten by unofficial cart');

  // Unofficial community cart tries hyphenated slug "last-ember" (sanitizes to last_ember)
  const r2 = Saves.resolveMarketUpsert(carts, {
    id: 'last_ember', slug: 'last-ember', title: 'Community Last Ember',
    src: '// community last-ember', official: false,
  });
  eq(r2.cart.id, 'mkt_last_ember', 'unofficial last-ember gets mkt_last_ember');
  eq(Saves.saveKey(NS, r2.cart), NS + 'saves:market:last-ember', 'community saveKey uses raw slug');
  eq(carts.find((c) => c.id === 'last_ember').orig, '// builtin last_ember v1', 'built-in last_ember untouched');

  // Unofficial community cart tries slug "my-quest" (sanitizes to my_quest, collides with My Cart!)
  const r3 = Saves.resolveMarketUpsert(carts, {
    id: 'my_quest', slug: 'my-quest', title: 'Market My Quest',
    src: '// market my-quest', official: false,
  });
  eq(r3.cart.id, 'mkt_my_quest', 'unofficial my-quest gets mkt_my_quest (never collides with user cart)');
  check(carts.find((c) => c.id === 'my_quest').user === true, 'user cart my_quest untouched');

  // Community cart writes save, then upgrades v1 -> v2 in place preserving saves!
  Saves.writeSlots(store, NS, r1.cart, [999]);
  const r1v2 = Saves.resolveMarketUpsert(carts, {
    id: 'homefire', slug: 'homefire', title: 'Unofficial Homefire Clone v2',
    src: '// community v2', official: false,
  });
  check(r1v2.created === false && r1v2.cart.id === 'mkt_homefire', 'community v2 updates mkt_homefire in place');
  eq(r1v2.cart.orig, '// community v2', 'community v2 source updated');
  eq(Saves.readSlots(store, NS, r1v2.cart), [999], 'community v2 preserves saves:market:homefire');
  eq(carts.find((c) => c.id === 'homefire').orig, '// builtin homefire v1', 'built-in still untouched');

  // Official SIGNED Market update for homefire updates built-in in place AND shares save slot!
  const rOff = Saves.resolveMarketUpsert(carts, {
    id: 'homefire', slug: 'homefire', title: 'HOMEFIRE 1.5',
    src: '// official signed homefire v1.5', official: true,
  });
  check(rOff.created === false && rOff.cart.id === 'homefire', 'official signed update updates built-in homefire in place');
  eq(rOff.cart.orig, '// official signed homefire v1.5', 'built-in homefire upgraded by official update');
  eq(Saves.readSlots(store, NS, rOff.cart), [1234, 56], 'official update preserves existing legacy built-in save');
  Saves.writeSlots(store, NS, rOff.cart, [1234, 57]);
  eq(Saves.readSlots(store, NS, r1v2.cart), [999], 'community mkt_homefire save still isolated from official update');

  // Non-colliding community cart works smoothly
  const rFresh = Saves.resolveMarketUpsert(carts, {
    id: 'ember_spark', slug: 'ember_spark', title: 'Ember Spark',
    src: '// spark v1', official: false,
  });
  eq(rFresh.cart.id, 'ember_spark', 'non-colliding community cart keeps id ember_spark');
  eq(Saves.saveKey(NS, rFresh.cart), NS + 'saves:market:ember_spark', 'non-colliding community cart uses saves:market:ember_spark');
}

console.log('-- 4. EP.MyCarts local save key lifecycle (keysOf, remove, putBack, recovery)');
{
  const store = makeStore();
  const mc = MyCarts.create(store, NS);
  const cs = CartStore.create(store, NS);

  const id = mc.freeId('Forge', []);
  cs.writeEntry(id, 'fn main() {}\n', '');
  store.set(Saves.saveKey(NS, { id, user: true }), JSON.stringify([314, 159]));
  store.set(Saves.stampKey(NS, { id, user: true }), 'st1');
  // Unrelated community market save with similar slug must NEVER be owned or deleted by MyCarts!
  store.set(NS + 'saves:market:' + id, JSON.stringify([888]));
  store.set(NS + 'saves:official:homefire', JSON.stringify([777]));
  check(mc.add({ id, title: 'Forge', from: 'new', at: 1 }), 'registered My Cart');

  const owned = mc.keysOf(id);
  check(owned.includes(NS + 'saves:local:' + id), 'MyCarts.keysOf includes saves:local:' + id);
  check(owned.includes(NS + 'saves-stamp:local:' + id), 'MyCarts.keysOf includes saves-stamp:local:' + id);
  check(!owned.includes(NS + 'saves:market:' + id), 'MyCarts.keysOf excludes saves:market:' + id);

  check(mc.remove(id), 'MyCarts.remove deletes cart');
  check(store.get(NS + 'saves:local:' + id) === null, 'local save deleted on remove');
  check(store.get(NS + 'saves-stamp:local:' + id) === null, 'local save stamp deleted on remove');
  eq(store.get(NS + 'saves:market:' + id), '[888]', 'market save untouched by MyCarts.remove');
  eq(store.get(NS + 'saves:official:homefire'), '[777]', 'official save untouched by MyCarts.remove');

  check(mc.putBack(id), 'MyCarts.putBack restores cart');
  eq(store.get(NS + 'saves:local:' + id), '[314,159]', 'local save restored by putBack');
  eq(store.get(NS + 'saves-stamp:local:' + id), 'st1', 'local save stamp restored by putBack');

  // Corrupt registry recovery finds cart from saves:local:my_* alone
  const s2 = makeStore();
  const mc2 = MyCarts.create(s2, NS);
  s2.set(NS + 'saves:local:my_orphan', '[5]');
  s2.set(NS + 'saves:market:my_not_local', '[6]');
  const listed = mc2.list().carts.map((c) => c.id);
  eq(listed, ['my_orphan'], 'broken/missing registry recovers saves:local:my_* and ignores saves:market:*');
}

console.log('-- 5. EP.Saves export/import origin isolation & v1 backward compatibility');
{
  const pageCarts = [
    { id: 'homefire', title: 'HOMEFIRE', origin: 'official' },
    { id: 'mkt_homefire', slug: 'homefire', title: 'Homefire Mod', origin: 'market' },
    { id: 'my_homefire', title: 'My Homefire', origin: 'local' },
  ];
  const built = Saves.build([
    { id: 'homefire', title: 'HOMEFIRE', origin: 'official', slots: [10, 20] },
    { id: 'mkt_homefire', slug: 'homefire', title: 'Homefire Mod', origin: 'market', slots: [30, 40] },
    { id: 'my_homefire', title: 'My Homefire', origin: 'local', slots: [50] },
  ], { saved: '2026-12-15T12:00:00.000Z' });
  const parsed = Saves.read(built.text);
  check(parsed.ok, 'origin-tagged export parses cleanly');
  eq(parsed.file.carts.length, 3, 'all 3 origins preserved in export');
  eq(parsed.file.carts[0].origin, 'official', 'entry 0 origin=official');
  eq(parsed.file.carts[1].origin, 'market', 'entry 1 origin=market');
  eq(parsed.file.carts[1].slug, 'homefire', 'entry 1 slug=homefire');
  eq(parsed.file.carts[2].origin, 'local', 'entry 2 origin=local');

  // Importing a market-only export with id "homefire" NEVER touches built-in official "homefire"!
  const mktOnly = Saves.read(JSON.stringify({
    format: 'ember-pocket-saves',
    version: 1,
    saved: '2026-12-15T12:00:00.000Z',
    carts: [{ id: 'homefire', origin: 'market', title: 'Homefire Mod', slots: [777] }],
  }));
  check(mktOnly.ok, 'market-origin save with id=homefire reads cleanly');
  const plMkt = Saves.plan(mktOnly.file, pageCarts, () => []);
  eq(plMkt.rows.map((r) => [r.id, r.slots]), [['mkt_homefire', [777]]],
    'market-origin save routes to mkt_homefire (via slug) and NEVER touches official homefire');

  // Legacy v1 JSON save export (NO origin field) still imports 100% cleanly!
  const legacyV1 = Saves.read(JSON.stringify({
    format: 'ember-pocket-saves',
    version: 1,
    saved: '2026-12-08T14:03:11.000Z',
    carts: [
      { id: 'homefire', title: 'HOMEFIRE', slots: [111] },
      { id: 'my_homefire', title: 'My Homefire', slots: [222] },
    ],
  }));
  check(legacyV1.ok, 'legacy v1 JSON save imports cleanly');
  const plLeg = Saves.plan(legacyV1.file, pageCarts, () => []);
  eq(plLeg.rows.map((r) => [r.id, r.slots]), [['homefire', [111]], ['my_homefire', [222]]],
    'legacy v1 import routes to official homefire and local my_homefire, leaving mkt_homefire untouched');
  eq(plLeg.unknown, [], 'no spurious unknowns on legacy v1 import');
}

console.log('-- 6. app.js static wiring check');
{
  const appSrc = fs.readFileSync(path.join(WEB, 'app.js'), 'utf8');
  check(appSrc.includes('EP.Saves.saveKey(NS, ref)'), 'app.js delegates keySaves to EP.Saves.saveKey');
  check(appSrc.includes('SF.stampKey(NS, ref)'), 'app.js delegates keyStamp to EP.Saves.stampKey');
  check(appSrc.includes('EP.Saves.readSlots(store, NS, saveRef(id))'), 'app.js delegates storedSaves to EP.Saves.readSlots');
  check(appSrc.includes('EP.Saves.resolveMarketUpsert(carts, rec)'), 'app.js delegates upsertMarketCart to EP.Saves.resolveMarketUpsert');
}

console.log('checks: ' + checks + ', failures: ' + failures);
if (failures) {
  console.log('saves_isolation_test: FAIL');
  process.exit(1);
}
console.log('saves_isolation_test: PASS');
