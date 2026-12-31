// room_404_test.cjs - ROOM 404, lean checks through the console ABI (node, committed web module):
//   1. boot cleanly to Title and enter Room 401 with zero diagnostics
//   2. analog stick dead zone ignores small drift (<= 16), falls through to D-pad, moves above dead zone
//   3. door 403 debounce/cooldown prevents strobing back when mashing A right after entry
//   4. 403 Host choice does NOT preselect "Polite Smile (debt)" and does not open door 404 on first press
//   5. pause menu RESTART and TITLE require confirmation; cancel preserves run; confirm resets / returns to title
//   6. pause menu renders the E/L/M HUD legend row; 401 desk note has 3 pages
// usage: node room_404_test.cjs [root] [module.js]
'use strict';
const fs = require('fs');
const path = require('path');
const enc = new TextEncoder();

const L = 1, R = 2, U = 4, D = 8, A = 16, B = 32, ST = 64, SE = 128;
const HEAD = '@on_tick\nfn tick() {';
const FIELDS = [
  'scene', 'room', 'px', 'pz', 'fade', 'door_cd',
  'prompt', 'dlg_id', 'dlg_page', 'dlg_pages',
  'choice_ctx', 'choice_sel', 'party_masked', 'debt_len', 'door404',
  'pause_sel', 'pause_confirm', 'spoons', 'load', 'strain',
];

const DUMP = `
@on_tick
fn tick() {
    r404_inner();
    tracen(g_scene); tracen(g_room); tracen(g_px / 16); tracen(g_pz / 16);
    tracen(g_fade_phase); tracen(g_door_cd);
    tracen(get_prompt_id()); tracen(g_dlg_id); tracen(g_dlg_page); tracen(g_dlg_pages);
    tracen(g_choice_ctx); tracen(g_choice_sel); tracen(g_party_masked_wins); tracen(g_debt.len);
    tracen(door404_ready() ? 1 : 0);
    tracen(g_pause_sel); tracen(g_pause_confirm);
    tracen(g_spoons); tracen(g_load); tracen(g_strain);
}
`;

function instrument(src) {
  const idx = src.indexOf(HEAD);
  if (idx < 0 || idx !== src.lastIndexOf(HEAD)) {
    throw new Error('cannot find a single "@on_tick fn tick() {" in room_404.ember');
  }
  return src.replace(HEAD, 'fn r404_inner() {') + DUMP;
}

class Sess {
  constructor(M) { this.M = M; this.maxUnits = 0; }
  start(src) {
    const p = this.M._ec_saves() >> 2;
    for (let i = 0; i < this.M._ec_save_count(); i++) this.M.HEAP32[p + i] = 0;
    this.M._ec_saves_dirty();
    this.M._ec_set_limits(1000000, 10000000, 256);
    this.M._ec_set_seed(404);
    this.M._ec_log_clear();
    const b = enc.encode(src);
    const sp = this.M._ec_src_buffer(b.length);
    this.M.HEAPU8.set(b, sp);
    const rc = this.M._ec_load(b.length, 1);
    const diag = this.M.UTF8ToString(this.M._ec_diag_ptr(), this.M._ec_diag_len());
    if (rc !== 0) throw new Error('load rc ' + rc + ': ' + diag);
    if (diag.trim() !== '') throw new Error('unexpected diagnostics: ' + diag);
    this.M._ec_log_clear();
  }
  tick(mask, lx, ly, rx, ry) {
    const rc = this.M._ec_tick_ex(mask || 0, lx || 0, ly || 0, rx || 0, ry || 0);
    if (rc !== 0) {
      throw new Error('tick rc ' + rc + ': ' + this.M.UTF8ToString(this.M._ec_diag_ptr(), this.M._ec_diag_len()));
    }
    const u = this.M._ec_stat(1);
    if (u > this.maxUnits) this.maxUnits = u;
    const text = this.M.UTF8ToString(this.M._ec_log_ptr(), this.M._ec_log_len());
    this.M._ec_log_clear();
    const nums = text.split('\n').filter((l) => /^-?\d+$/.test(l)).map(Number);
    const o = {};
    FIELDS.forEach((k, i) => { o[k] = nums[i]; });
    return o;
  }
  idle(n) { let s = null; for (let i = 0; i < n; i++) s = this.tick(0); return s; }
  press(mask, down, up) {
    let s = null;
    for (let i = 0; i < (down || 2); i++) s = this.tick(mask);
    for (let i = 0; i < (up || 2); i++) s = this.tick(0);
    return s;
  }
  walkTo(tx, tz, maxTicks) {
    let s = this.tick(0);
    for (let i = 0; i < (maxTicks || 240); i++) {
      let m = 0;
      if (s.px < tx - 1) m |= R;
      else if (s.px > tx + 1) m |= L;
      if (s.pz < tz - 1) m |= D;
      else if (s.pz > tz + 1) m |= U;
      if (m === 0) return s;
      s = this.tick(m);
    }
    return s;
  }
  waitFade(maxTicks) {
    let s = this.tick(0);
    for (let i = 0; i < (maxTicks || 60); i++) {
      if (s.fade === 0) return s;
      s = this.tick(0);
    }
    return s;
  }
  fb() {
    const p = this.M._ec_framebuffer();
    return this.M.HEAPU8.subarray(p, p + 160 * 144);
  }
}

let fails = 0;
const ok = (c, m) => {
  if (!c) { fails++; console.log('FAIL: ' + m); }
  else console.log('ok: ' + m);
};

async function main() {
  const root = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
  const modPath = path.resolve(process.argv[3] || path.join(root, 'web/console/ember_console.js'));
  const src = fs.readFileSync(path.join(root, 'console/carts/room_404.ember'), 'utf8');
  const factory = require(modPath);
  const S = new Sess(await factory());

  // 1. Boot cleanly to Title and enter Room 401
  S.start(instrument(src));
  let s = S.idle(4);
  ok(s.scene === 0, 'boot lands on Title scene (scene=' + s.scene + ')');
  s = S.press(A, 2, 2);
  s = S.waitFade(40);
  ok(s.scene === 1 && s.room === 0, 'pressing A on Title enters Room 401 (scene=' + s.scene + ', room=' + s.room + ')');

  // 2. Analog stick dead zone
  const x0 = s.px, z0 = s.pz;
  for (const [lx, ly] of [[10, 0], [-16, 0], [0, 16], [0, -12], [16, -16]]) {
    for (let i = 0; i < 10; i++) s = S.tick(0, lx, ly, 0, 0);
  }
  ok(s.px === x0 && s.pz === z0, 'stick drift within dead zone (-16..16) does not move player (' + s.px + ',' + s.pz + ')');

  // D-pad still works when stick has slight drift
  for (let i = 0; i < 12; i++) s = S.tick(R, 8, -8, 0, 0);
  ok(s.px > x0, 'D-pad still moves player right during small stick drift (' + x0 + ' -> ' + s.px + ')');

  // Stick past dead zone moves player
  const x1 = s.px, z1 = s.pz;
  for (let i = 0; i < 16; i++) s = S.tick(0, 64, -64, 0, 0);
  ok(s.px > x1 && s.pz < z1, 'stick beyond dead zone moves player in X and Z (' + x1 + ',' + z1 + ' -> ' + s.px + ',' + s.pz + ')');

  // 3. 401 desk note has 3 pages (including E/L/M explanation)
  s = S.walkTo(74, 42);
  ok(s.prompt === 2, 'desk note prompt reachable in 401 (prompt=' + s.prompt + ')');
  s = S.press(A, 2, 2);
  ok(s.scene === 2 && s.dlg_id === 2 && s.dlg_pages === 3, 'desk note opens with 3 pages (pages=' + s.dlg_pages + ')');
  s = S.press(A, 2, 2);
  s = S.press(A, 2, 2);
  s = S.press(A, 2, 2);
  ok(s.scene === 1, 'desk note closes back to play');

  // 4. Enter 4F hallway and Room 403, verify door cooldown / debounce
  s = S.walkTo(126, 20);
  ok(s.prompt === 10, '401 exit door prompt reachable (prompt=' + s.prompt + ')');
  s = S.press(A, 2, 2);
  s = S.waitFade(60);
  ok(s.room === 1, 'entered 4F Hallway (room=' + s.room + ')');

  // Wait out hallway door cooldown, walk to door 403, enter 403
  s = S.idle(35);
  s = S.walkTo(79, 20);
  ok(s.prompt === 13, 'door 403 prompt reachable in 4F (prompt=' + s.prompt + ')');
  s = S.press(A, 2, 2);
  // Step until enter_room_now() fires (room becomes 3)
  for (let i = 0; i < 30 && s.room !== 3; i++) s = S.tick(0);
  ok(s.room === 3 && s.door_cd > 0, 'entered Room 403 with door cooldown active (room=' + s.room + ', cd=' + s.door_cd + ')');

  // Mash A right at the 403 exit door during cooldown: must NOT bounce back to 4F
  let bounced = false;
  for (let i = 0; i < 16; i++) {
    s = S.tick(i % 2 === 0 ? A : 0);
    if (s.room !== 3 || s.fade === 1) bounced = true;
  }
  ok(!bounced && s.room === 3, 'mashing A at door 403 during cooldown does not strobe back to 4F (room=' + s.room + ', cd=' + s.door_cd + ')');

  // 5. 403 Host choice does NOT preselect "Polite Smile (debt)" or unlock 404
  s = S.walkTo(80, 38);
  ok(s.prompt === 30, '403 Host prompt reachable (prompt=' + s.prompt + ')');
  s = S.press(A, 2, 2); // open dialog 7 page 0
  s = S.press(A, 2, 2); // page 1
  s = S.press(A, 2, 2); // open choice ctx 1
  ok(s.scene === 3 && s.choice_ctx === 1, 'Host choice opened (scene=' + s.scene + ', ctx=' + s.choice_ctx + ')');
  ok(s.choice_sel !== 0, 'Polite Smile (index 0) is NOT preselected (choice_sel=' + s.choice_sel + ')');
  s = S.press(A, 2, 2); // confirm default (Step Back)
  ok(s.party_masked === 0 && s.debt_len === 0 && s.door404 === 0, 'confirming default choice banks no debt and does not unlock 404');
  s = S.press(A, 2, 2); // close dialog 18
  ok(s.scene === 1 && s.room === 3, 'returned to play in 403 with no ending');

  // 6. Pause menu confirmation (cancel keeps run, moving clears confirm, confirm resets / returns to title)
  // Also verify E/L/M legend row has lit pixels inside pause panel
  s = S.press(ST, 2, 2);
  ok(s.scene === 5 && s.pause_sel === 0 && s.pause_confirm === 0, 'START opens pause menu at RESUME');
  const fb = S.fb();
  let legendInk = 0;
  for (let y = 103; y <= 107; y++) {
    for (let x = 37; x <= 123; x++) {
      if (fb[y * 160 + x] === 6) legendInk++; // C_MIST = 6
    }
  }
  ok(legendInk > 80, 'pause menu renders E:ENERGY L:LOAD M:MASK legend (mist px=' + legendInk + ')');

  // Navigate to RESTART (index 3)
  s = S.press(D); s = S.press(D); s = S.press(D);
  ok(s.pause_sel === 3, 'selected RESTART in pause menu (sel=' + s.pause_sel + ')');
  s = S.press(A);
  ok(s.scene === 5 && s.pause_confirm === 3 && s.room === 3, 'first A on RESTART asks for confirmation without dropping run');
  s = S.press(B);
  ok(s.scene === 5 && s.pause_confirm === 0 && s.room === 3, 'B cancels RESTART confirmation and stays paused');
  s = S.press(A);
  ok(s.pause_confirm === 3, 'second A on RESTART re-arms confirmation');
  s = S.press(D);
  ok(s.pause_sel === 4 && s.pause_confirm === 0, 'moving to TITLE clears RESTART confirmation');
  s = S.press(A);
  ok(s.scene === 5 && s.pause_confirm === 4 && s.room === 3, 'first A on TITLE asks for confirmation without dropping run');
  s = S.press(ST);
  ok(s.scene === 5 && s.pause_confirm === 0 && s.room === 3, 'START cancels TITLE confirmation and stays paused');
  s = S.press(B);
  ok(s.scene === 1 && s.room === 3, 'B closes pause menu and preserves run in Room 403');

  // Wait past door cooldown and verify exiting 403 back to 4F works cleanly
  s = S.idle(35);
  s = S.walkTo(128, 24);
  ok(s.prompt === 10, '403 exit door prompt reachable (prompt=' + s.prompt + ')');
  s = S.press(A, 2, 2);
  s = S.waitFade(60);
  ok(s.room === 1, 'after cooldown, exiting 403 returns cleanly to 4F (room=' + s.room + ')');

  // Now confirm RESTART really resets to Room 401
  s = S.press(ST);
  s = S.press(D); s = S.press(D); s = S.press(D);
  s = S.press(A); // arm
  s = S.press(A); // confirm
  s = S.waitFade(40);
  ok(s.scene === 1 && s.room === 0 && s.debt_len === 0 && s.party_masked === 0, 'confirmed RESTART resets run to Room 401');

  // Now confirm TITLE really returns to Title screen
  s = S.press(ST);
  s = S.press(D); s = S.press(D); s = S.press(D); s = S.press(D);
  s = S.press(A); // arm
  s = S.press(A); // confirm
  ok(s.scene === 0, 'confirmed TITLE returns to Title screen (scene=' + s.scene + ')');

  ok(S.maxUnits <= 1000000, 'all ticks within 1M unit limit (max=' + S.maxUnits + ')');
}

main().then(() => {
  console.log(fails ? 'room_404_test: FAIL (' + fails + ')' : 'room_404_test: PASS');
  process.exit(fails ? 1 : 0);
}).catch((e) => {
  console.log('FAIL', e.stack);
  process.exit(1);
});
