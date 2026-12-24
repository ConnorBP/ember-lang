'use strict';
// make_bench.cjs OUTDIR [levels]: one cart per chamber that plays the chamber's solution through the real game tick (drawing, sound
// calls, the lot), for the handheld bench. Each prints its length in ticks to OUTDIR/scripts/LIST.
const fs = require('fs');
const path = require('path');
const root = path.resolve(__dirname, '..', '..', '..');
const { open, playChamber, levels } = require('./chamber.cjs');
const out = path.resolve(process.argv[2]);
const sel = (process.argv[3] || '1,3,5,8,11,13,20,21,22').split(',').map(Number);
(async () => {
  const h = await open({});
  fs.mkdirSync(path.join(out, 'scripts'), { recursive: true });
  const base = fs.readFileSync(path.join(root, 'console/carts/steamworks.ember'), 'utf8');
  const head = '@on_tick\nfn tick() {';
  const list = [];
  for (const n of sel) {
    const r = playChamber(h, n, levels[n - 1].solution);
    const calls = r.acts.map(([t, op, arg]) => {
      if (op === 2) return `    if (bt == ${t}) { undo_push(); g_acted = true; toggle_gate_group(${arg}); }`;
      if (op === 3) return `    if (bt == ${t}) { if (tool_would_dig(${arg % 100}, ${Math.floor(arg / 100)})) { undo_push(); g_acted = true; } tool_dig(${arg % 100}, ${Math.floor(arg / 100)}); }`;
      return `    if (bt == ${t}) { if (tool_would_clay(${arg % 100}, ${Math.floor(arg / 100)})) { undo_push(); g_acted = true; } tool_clay(${arg % 100}, ${Math.floor(arg / 100)}); }`;
    });
    const src = base.replace(head, 'fn sw_game() {') + `
global bt: i64 = 0;
@on_tick
fn tick() {
    if (bt == 0) { g_unlocked = NUM_LEVELS; start_puzzle(${n - 1}); }
    if (g_ph == 0) {
${calls.join('\n')}
    }
    sw_game();
    bt += 1;
}
`;
    const name = `sw_l${n}`;
    fs.writeFileSync(path.join(out, 'scripts', name + '.ember'), src);
    list.push(`${name} ${2 * r.steps + 90} ${levels[n - 1].id} won=${r.won} steps=${r.steps}`);
  }
  fs.writeFileSync(path.join(out, 'LIST'), list.join('\n') + '\n');
  console.log(list.join('\n'));
  process.exit(0);
})().catch((e) => { console.error(e.stack || e); process.exit(1); });
