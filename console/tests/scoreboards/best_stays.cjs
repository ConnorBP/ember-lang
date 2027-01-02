'use strict';
// "YOUR BEST STAYS n" on the run-end board: the server keeps the better score per tag and ranks that entry, so when a LOWER score was
// sent the entry that holds lb_my_rank() has a higher score than the run, and the banner says so. Works from the entries and the rank
// only (what every server version answers). The cart is the v3 probe with each overlay (v3 and v2) appended.
//   - lower score sent: the banner reads YOUR BEST STAYS <best> (also with a 10 digit best, inside the box)
//   - equal or higher score, no rank (not in the list): the old banner (POSTED! RANK #n, SUBMITTED!)
//   - control: with the best-score branch switched off, the lower-score case no longer reads YOUR BEST STAYS
// The banner is read from the picture: the 3x5 glyphs of console/core/console_font.inc matched cell by cell (4 px a character).
const fs = require('fs');
const path = require('path');
const V3 = require('./palette_v3.cjs');
const A = 16, START = 64, SELECT = 128;

function loadFont(root) {
  const t = fs.readFileSync(path.join(root, 'console/core/console_font.inc'), 'utf8');
  const nums = (t.match(/0x[0-9a-f]{4}/g) || []).map((h) => parseInt(h, 16));
  if (nums.length !== 95) throw new Error('font: ' + nums.length + ' glyphs');
  return nums;
}
function glyphBits(g) { const rows = []; for (let r = 0; r < 5; r++) { const v = (g >> (3 * (4 - r))) & 7; rows.push([(v >> 2) & 1, (v >> 1) & 1, v & 1]); } return rows; }
// the text of one banner line starting at x, y (top of the glyph row): characters until a blank run of 3 cells
function readLine(fb, font, x0, y, bg) {
  let out = '', blanks = 0, lastInk = -1;
  let first = -1;   // the first column with ink: the text starts there (the cart centres it)
  for (let x = x0; x < 150 && first < 0; x++) for (let r = 0; r < 5; r++) if (fb[(y + r) * 160 + x] !== bg) { first = x; break; }
  if (first < 0) return '';
  for (let x = first; x + 3 <= 150; x += 4) {
    const cell = [];
    for (let r = 0; r < 5; r++) { const row = []; for (let c = 0; c < 3; c++) row.push(fb[(y + r) * 160 + x + c] !== bg ? 1 : 0); cell.push(row); }
    let ch = null;
    for (let i = 0; i < 95; i++) { if (JSON.stringify(glyphBits(font[i])) === JSON.stringify(cell)) { ch = String.fromCharCode(32 + i); break; } }
    if (ch === null) { out += '?'; blanks = 0; continue; }
    out += ch;
    if (ch === ' ') blanks++; else { blanks = 0; lastInk = x; }
    if (blanks >= 3 && lastInk >= 0) break;
  }
  return out.trim().toUpperCase();
}

// the cart drives to the run-end board with 1234 points and a posted run; entries: the player's own is at rank 4
function posted(M, H, src, entries, rank, status) {
  const c = H.loadCart(M, { src, online: true, seed: 42 });
  c.setSave(10, 0);
  c.run(3, 0);
  c.tick(START); c.run(2, 0);
  c.tick(SELECT);
  c.setEntries(entries); c.setStatus(2);
  c.run(12, 0);
  c.tick(A); c.takeRequest();
  c.setMyRank(rank); c.setStatus(status || 2);
  c.run(2, 0);
  return c.fb();
}
const list = (own) => [['ACE', 25000], ['MOS', 21800], ['BLK', 19040], ['EMB', own], ['ZED', 12100], ['KIT', 9800]].map(([tag, score]) => ({ tag, score }));
const sorted = (own) => list(own).sort((a, b) => b.score - a.score);

module.exports = async function run(ctx) {
  const { root, M, H, check } = ctx;
  const font = loadFont(root);
  const { v3, v2 } = V3.sources(root);
  const banner = (src, entries, rank, status) => {
    const fb = posted(M, H, src, entries, rank, status);
    return readLine(fb, font, 12, 28, fb[25 * 160 + 12]);
  };
  for (const [name, src] of [['v3', v3], ['v2', v2]]) {
    // a lower score (1234) was sent; the list holds the player's better 17000 at rank 4
    const lower = banner(src, list(17000), 4);
    check(lower === 'YOUR BEST STAYS 17000', name + ': a lower score was sent -> "' + lower + '"');
    // a 10 digit best sits inside the 138 wide box
    const big = banner(src, [{ tag: 'EMB', score: 2000000000 }, ...list(1).slice(0, 0)], 1);
    check(big === 'YOUR BEST STAYS 2000000000', name + ': a 10 digit best is read in full inside the box -> "' + big + '"');
    // the new score is the best: the old banner (the player's entry holds 1234 at rank 4, or less)
    const equal = banner(src, sorted(1234), sorted(1234).findIndex((e) => e.tag === 'EMB') + 1);
    check(/^POSTED! RANK #\d$/.test(equal), name + ': an equal score keeps POSTED! RANK -> "' + equal + '"');
    const higher = banner(src, sorted(900), sorted(900).findIndex((e) => e.tag === 'EMB') + 1);
    check(/^POSTED! RANK #\d$/.test(higher), name + ': the entry holds less than the run (older answer shape) keeps POSTED! RANK -> "' + higher + '"');
    // not in the list (rank 0): nothing is known, the old banner
    const none = banner(src, list(17000), 0);
    check(none === 'SUBMITTED!', name + ': rank 0 keeps SUBMITTED! -> "' + none + '"');
    // control: the best-score branch off -> the lower-score case reads the old banner
    const off = H.patchSource(src, ['if (best > g_lb_run_score) {', 'if (false) {']);
    const ctl = banner(off, list(17000), 4);
    check(ctl !== 'YOUR BEST STAYS 17000' && /^POSTED! RANK #4$/.test(ctl), 'control (' + name + '): with the best-score branch removed the lower score reads "' + ctl + '"');
  }
};
module.exports.loadFont = loadFont;   // (the specs of the games that draw their own values read their banner with these)
module.exports.readLine = readLine;
