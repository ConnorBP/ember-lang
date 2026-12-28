#!/usr/bin/env node
// title_logo_test.cjs <REPO>
// The generated title logos (tools/make_title_logos.cjs, console/carts/<game>/title_logo.ember):
//   1. every file is current with its PNGs (the tool's --check), within 14.8 KB and 600 lines;
//   2. every cart that has logo PNGs imports its file, defines the still sprites (title_logo_load) and draws the logo (title_logo_draw);
//   3. the sprite slots of the logo do not collide with a slot the cart's own sprite() calls name (a number, or a constant whose value
//      is found), except for the games listed in SHARES: a game that redefines its own bank on every entry into play may borrow
//      slots while its title is up (the reason is written beside it).
// ASCII only. Prints "title_logo_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');
const { spawnSync } = require('child_process');
const REPO = path.resolve(process.argv[2] || '.');
const Tool = require(path.join(REPO, 'tools', 'make_title_logos.cjs'));

// game -> why its logo may sit on slots its own sprite() calls name
const SHARES = {
  romis_castle: 'its 64 slots are the hub rooms\' banks, which the hub redefines when it opens; the logo reloads on every non-hub mode entry (title.ember)',
  wildfire_karts: 'slots 39 to 63 are a bank that every screen loads for itself: the logo on the title, the faces on the driver card and the podium, the track\'s pictures in a race',
  ember_brawl: 'slots 40 to 63 are a bank that every screen loads for itself: the logo on the title, the stage\'s crowd and things in a fight',
};

let failures = 0, checks = 0;
const check = (c, msg) => { checks++; if (!c) { failures++; console.log('FAIL ' + msg); } return !!c; };

const r = spawnSync(process.execPath, [path.join(REPO, 'tools', 'make_title_logos.cjs'), '--check', REPO], { encoding: 'utf8' });
check(r.status === 0, 'make_title_logos --check: ' + r.stdout + r.stderr);

for (const game of Object.keys(Tool.GAMES)) {
  const logos = path.join(REPO, 'assets', 'logos', game, 'logo.png');
  if (!fs.existsSync(logos)) continue;
  const dir = path.join(REPO, 'console', 'carts', game);
  const file = path.join(dir, 'title_logo.ember');
  if (!check(fs.existsSync(file), game + ': title_logo.ember exists')) continue;
  const text = fs.readFileSync(file, 'utf8');
  check(Buffer.byteLength(text) <= 14800, game + ': at most 14.8 KB of text (' + Buffer.byteLength(text) + ')');
  check(text.split('\n').length - 1 <= 600, game + ': at most 600 lines');
  const mine = fs.readdirSync(dir).filter((n) => /\.ember$/.test(n) && n !== 'title_logo.ember');
  const all = mine.map((n) => fs.readFileSync(path.join(dir, n), 'utf8'));
  check(/import "title_logo\.ember";/.test(fs.readFileSync(path.join(dir, 'main.ember'), 'utf8')), game + ': main.ember imports title_logo.ember');
  check(all.some((t) => /title_logo_load\(\);/.test(t)), game + ': calls title_logo_load()');
  check(all.some((t) => /title_logo_draw\(/.test(t)), game + ': calls title_logo_draw()');
  // the logo's slots
  const g = Tool.generate(REPO, game), m = /^(\d+)\.\.(\d+)$/.exec(g.stats.slots);
  const lo = +m[1], hi = +m[2];
  check(hi <= 63, game + ': the logo slots end at 63 or lower (' + g.stats.slots + ')');
  // the cart's own slots
  const consts = {};
  all.forEach((t) => t.replace(/const\s+([A-Za-z_][A-Za-z0-9_]*)\s*:\s*i64\s*=\s*(-?\d+)\s*;/g, (_, n, v) => { consts[n] = +v; return ''; }));
  const used = new Set(), unknown = [];
  all.forEach((t) => {
    const re = /\bsprite\(\s*r"""[^"]*"""\s*,\s*([A-Za-z0-9_+\- ()*]+?)\s*\)\s*;/g; let mm;     // sprite() only: texture() has its own slots
    while ((mm = re.exec(t))) {
      const e = mm[1].trim();
      if (/^\d+$/.test(e)) used.add(+e); else if (Object.prototype.hasOwnProperty.call(consts, e)) used.add(consts[e]); else unknown.push(e);
    }
  });
  const hit = []; for (let s = lo; s <= hi; s++) if (used.has(s)) hit.push(s);
  if (SHARES[game]) check(true, game + ': shares slots (' + SHARES[game] + ')');
  else check(hit.length === 0, game + ': the logo slots ' + g.stats.slots + ' collide with the cart\'s own sprite slots ' + hit.join(','));
  if (unknown.length) console.log('note ' + game + ': sprite ids not resolved by this test: ' + Array.from(new Set(unknown)).join(', '));
}

console.log(checks + ' checks, ' + failures + ' failed');
if (failures) process.exit(1);
console.log('title_logo_test: PASS');
