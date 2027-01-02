#!/usr/bin/env node
// room_cost.cjs REPO - the units of a still tick in every room of ROMI'S CASTLE (instrumented bundle, so only the differences between runs mean anything): max and mean over 60 ticks of a Romi standing on a floor spot.
'use strict';
const fs = require('fs'), path = require('path');
const repo = path.resolve(process.argv[2] || '.');
const BOTS = path.join(repo, 'console/tests/romis_castle_bots');
const lib = require(path.join(BOTS, 'lib.cjs')), HM = require(path.join(BOTS, 'hub_model.cjs'));
const cart = HM.loadCart(repo);
const INSTR = lib.instrument(require('../cart_text.cjs').readCartFile(process.env.ROMI_BUNDLE || path.join(repo, 'console/carts/romis_castle.ember')));
const solid = (k) => k === 1 || k === 2 || k === 3 || k === 8 || k === 20;
function spot(name) {
  const kinds = cart.rooms[name].kinds, at = (x, y) => (x < 0 || x > 19 || y < 0 || y > 15 ? 1 : kinds[y * 20 + x]);
  const best = [];
  for (let x = 1; x < 19; x++) for (let y = 3; y < 15; y++) if (!solid(at(x, y)) && !solid(at(x, y - 1)) && solid(at(x, y + 1)) && at(x, y + 1) !== 7 && ![7, 12].includes(at(x, y)) && at(x + 1, y) !== 7) best.push([x, y]);
  if (!best.length) return [10, 14];
  best.sort((a, b) => (b[1] - a[1]) || (Math.abs(a[0] - 10) - Math.abs(b[0] - 10)));
  return best[0];
}
(async () => {
  const M = await require(path.join(repo, 'web/console/ember_console.js'))();
  const S = new lib.Sess(M);
  S.start(INSTR, { saves: lib.validBlock({ 1: (1 << 10) | 15, 2: (3 << 3), 3: 2047, 4: 0 }) });
  for (let i = 0; i < 4; i++) S.tick(0);
  S.tick(lib.A);
  for (let i = 0; i < 70; i++) S.tick(0);
  cart.order.forEach((name, r) => {
    const [tx, ty] = spot(name); S.tp(r, tx * 8 + 1, ty * 8 + 8);
    S.units.length = 0;
    const OV = process.env.ROOM_OVERLAY;     // ROOM_OVERLAY=start|select: the units of the pause menu or the map on top of each room
    if (OV) { S.tick(OV === 'select' ? lib.SE : lib.ST); S.tick(0); }
    for (let i = 0; i < 60; i++) S.tick(0);
    const u = S.units.slice(10), mx = Math.max(...u), mean = u.reduce((a, b) => a + b, 0) / u.length;
    console.log(String(r).padStart(2) + ' ' + name.padEnd(3) + ' max ' + mx + ' mean ' + mean.toFixed(0));
  });
})();
