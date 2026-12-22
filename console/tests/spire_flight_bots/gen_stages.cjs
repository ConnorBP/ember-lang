#!/usr/bin/env node
// gen_stages.cjs <out stages.ember>: writes the three stage scripts of SPIRE FLIGHT as const tables (rows of tick, op, a, b, c).
// ops: 1..10 spawn an enemy kind (a y, b param, c phase) | 20 a spire from the bottom (a height, b width) | 21 a chain from the top (a length,
// b width) | 22 a lightning column at x=a | 23 a gust lane (a top y, b height, c duration). Run: node gen_stages.cjs console/carts/spire_flight/stages.ember
'use strict';
const fs = require('fs');
const out = process.argv[2];
const EK = { kite: 1, dust: 2, spout: 3, pod: 4, bell: 5, chain: 6, cloud: 7, thim: 8, lamp: 9, gilt: 10 };
const PK = { thistle: 1, moon: 2, firefly: 3, dew: 4, star: 5 };
function mk() {
  const rows = [];
  const add = (t, op, a, b, c) => rows.push([t, op, a || 0, b || 0, c || 0]);
  const api = {
    rows, add,
    flock: (t, y, n, gap) => { for (let i = 0; i < (n || 5); i++) add(t + i * (gap || 14), EK.kite, y, 0, 0); },
    dust: (t, y, q) => add(t, EK.dust, y, 0, q || 0),
    pod: (t, y, kind) => add(t, EK.pod, y, PK[kind], 0),
    // a spire from the bottom with a turret of kind `k` (spout or lamp) standing on its top
    spire: (t, h, w, k) => { add(t, 20, h, w, 0); if (k) add(t + Math.floor(w / 2) - 4, EK[k], 144 - h - 5, 0, 0); },
    // a chain from the top with a hanging lamp (enemy) or nothing
    chain: (t, len, lamp) => { add(t, 21, len, 4, 0); if (lamp) add(t + 3, EK.chain, 10 + len + 4, 0, 0); },
    wind: (t, y, h, dur) => add(t, 23, y, h, dur),
    beam: (t, x) => add(t, 22, x, 0, 0),
    bell: (t, y) => add(t, EK.bell, y, 0, 0),
    cloud: (t, y, q) => add(t, EK.cloud, y, 0, q || 0),
    thim: (t, y, q) => add(t, EK.thim, y, 0, q || 0),
    gilt: (t, y) => add(t, EK.gilt, y, 0, 0),
  };
  return api;
}

// ---- stage 1: MOONRISE BATTLEMENTS: open sky; kites, dustlings, roof spouts; teaches dodging and the two weapons ----
function s1() {
  const s = mk();
  s.flock(60, 50, 5); s.flock(260, 100, 5);
  s.dust(480, 40); s.dust(540, 95, 20);
  s.pod(660, 40, 'thistle'); s.pod(690, 105, 'moon');          // the first choice: the fan or the beam
  s.spire(820, 28, 22, 'spout'); s.flock(900, 60, 4);
  s.spire(1000, 40, 18, 'spout'); s.dust(1060, 50, 10); s.flock(1100, 30, 5);
  s.spire(1180, 22, 26, 'spout'); s.pod(1240, 70, 'firefly');
  s.wind(1300, 44, 44, 300); s.flock(1330, 76, 6);
  s.dust(1500, 60, 5); s.dust(1530, 100, 30);
  s.spire(1600, 34, 20, 'spout'); s.flock(1660, 90, 5); s.pod(1740, 60, 'star');
  // second half
  s.flock(1840, 40, 5); s.flock(1900, 110, 5);
  s.spire(1960, 36, 20, 'spout'); s.spire(2050, 24, 18, 'spout');
  s.dust(2120, 45); s.dust(2150, 75, 15); s.dust(2180, 105, 30);
  s.pod(2240, 60, 'thistle');
  s.wind(2300, 70, 50, 280); s.flock(2330, 50, 6);
  s.spire(2500, 44, 24, 'spout'); s.flock(2560, 70, 5);
  s.dust(2700, 40); s.dust(2730, 100, 20); s.spire(2760, 30, 22, 'spout');
  s.pod(2800, 80, 'dew');
  s.flock(2850, 36, 5); s.flock(2900, 104, 5);
  s.spire(2950, 38, 20, 'spout'); s.spire(3050, 26, 24, 'spout');
  s.pod(3200, 60, 'moon'); s.flock(3200, 100, 5);
  s.dust(3300, 50); s.dust(3330, 90, 10); s.flock(3380, 70, 4);
  return s.rows;
}

// ---- stage 2: LANTERN SPIRES: dusk; hanging chain-lamps, divers, armoured beetles, rising spires ----
function s2() {
  const s = mk();
  s.bell(60, 40); s.bell(100, 110); s.flock(200, 76, 5);
  s.chain(360, 40, true); s.chain(440, 64, true);
  s.pod(520, 90, 'thistle'); s.pod(550, 40, 'moon');
  s.gilt(640, 76); s.bell(760, 60); s.bell(790, 100);
  s.spire(900, 36, 20, null); s.chain(960, 34, true); s.flock(1000, 100, 5);
  s.gilt(1150, 50); s.pod(1220, 100, 'firefly'); s.bell(1240, 70);
  s.chain(1320, 52, true); s.chain(1400, 30, true); s.chain(1480, 60, true);
  s.bell(1540, 40); s.bell(1560, 100); s.bell(1580, 70);
  s.pod(1700, 76, 'star');
  // second half
  s.spire(1840, 40, 22, null); s.gilt(1900, 40); s.gilt(1960, 110);
  s.chain(2040, 58, true); s.chain(2090, 26, true); s.bell(2140, 90);
  s.pod(2200, 60, 'dew');
  s.flock(2280, 50, 6); s.spire(2330, 30, 20, null); s.spire(2400, 46, 20, null);
  s.bell(2460, 40); s.bell(2480, 70); s.bell(2500, 100);
  s.chain(2580, 44, true); s.chain(2650, 66, true); s.gilt(2700, 76);
  s.pod(2760, 50, 'thistle'); s.pod(2790, 100, 'moon');
  s.chain(2860, 36, true); s.spire(2900, 34, 20, null); s.chain(2960, 56, true); s.bell(3000, 76);
  s.gilt(3080, 50); s.bell(3140, 110); s.chain(3200, 48, true); s.chain(3260, 28, true);
  s.flock(3300, 90, 5); s.bell(3380, 60); s.bell(3410, 100);
  return s.rows;
}

// ---- stage 3: STORM CROWN: rain; hush clouds, thimble flyers, lantern turrets, lightning columns ----
function s3() {
  const s = mk();
  s.cloud(60, 60); s.thim(160, 100); s.flock(240, 40, 5);
  s.spire(340, 30, 22, 'lamp'); s.pod(420, 70, 'thistle'); s.pod(450, 110, 'moon');
  s.beam(110, 0 + 0); // placeholder replaced below
  s.rows.pop();
  s.beam(560, 100); s.beam(600, 60); s.cloud(640, 90);
  s.thim(760, 50); s.thim(800, 90, 2); s.spire(860, 38, 20, 'lamp');
  s.cloud(960, 40); s.cloud(1010, 100, 20); s.pod(1060, 70, 'firefly');
  s.beam(1160, 70); s.beam(1200, 110); s.beam(1240, 40); s.thim(1300, 76);
  s.spire(1360, 26, 24, 'lamp'); s.flock(1420, 60, 5); s.cloud(1500, 80); s.pod(1600, 50, 'star');
  s.beam(1680, 90); s.thim(1720, 100);
  // second half
  s.cloud(1840, 50); s.cloud(1890, 100, 30); s.thim(1960, 70);
  s.beam(2040, 50); s.beam(2060, 100); s.spire(2120, 36, 20, 'lamp'); s.pod(2200, 60, 'dew');
  s.thim(2260, 40); s.thim(2290, 110, 3); s.cloud(2360, 76);
  s.beam(2440, 80); s.beam(2480, 40); s.beam(2520, 120); s.spire(2580, 44, 22, 'lamp');
  s.pod(2640, 70, 'thistle'); s.pod(2670, 100, 'moon'); s.cloud(2720, 50); s.cloud(2760, 100, 25);
  s.thim(2840, 60); s.thim(2860, 100, 2); s.beam(2920, 70); s.beam(2960, 110);
  s.spire(3000, 32, 22, 'lamp'); s.flock(3060, 80, 6); s.cloud(3140, 60); s.thim(3200, 100);
  s.beam(3260, 50); s.beam(3290, 90); s.beam(3320, 130); s.cloud(3380, 76);
  return s.rows;
}

function table(name, rows) {
  rows.sort((a, b) => a[0] - b[0]);
  const lines = rows.map((r) => '    ' + r.join(', '));
  return 'const ' + name + ': i64[' + rows.length * 5 + '] = [\n' + lines.join(',\n') + '\n];\n';
}
const all = [s1(), s2(), s3()];
let t = '// SPIRE FLIGHT - the stage scripts (generated by console/tests/spire_flight_bots/gen_stages.cjs; edit that, not this).\n';
t += '// A row is [tick, op, a, b, c]: ops 1..10 spawn an enemy kind at y=a (b its param, c its phase), 20 a spire (a height, b width),\n';
t += '// 21 a chain (a length, b width), 22 a lightning column at x=a, 23 a gust lane (a top y, b height, c ticks). Sorted by tick.\n\n';
all.forEach((r, i) => { t += table('SC' + (i + 1), r) + '\n'; });
t += 'const SC_N: i64[3] = [' + all.map((r) => r.length).join(', ') + '];\n\n';
t += `fn fl_sc(stage: i64, i: i64) -> i64 {
    if (stage == 0) { return SC1[i]; }
    if (stage == 1) { return SC2[i]; }
    return SC3[i];
}

fn fl_script_n(stage: i64) -> i64 {
    return SC_N[stage];
}

// the first row at or after tick t (a checkpoint resumes the script there)
fn fl_script_from(stage: i64, t: i64) -> i64 {
    let n: i64 = SC_N[stage];
    let mut i: i64 = 0;
    while (i < n && fl_sc(stage, i * 5) < t) { i += 1; }
    return i;
}
`;
fs.writeFileSync(out, t);
console.log('stages: ' + all.map((r) => r.length + ' rows').join(', '));
