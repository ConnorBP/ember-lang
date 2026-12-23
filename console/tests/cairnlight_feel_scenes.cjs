// the pictures of the item label and the first person hand (cairnlight_look_dump.cjs with SCENES_FILE=this file). The hand is drawn after the land by
// the cart on both renderers. cmds: [6, slot] selects a slot; give: [slot, thing, count]; [24, tool, tier, edge] puts a tool in the belt.
const DAY = 43200;
const G = [60.5, 'g', 68.5];
const BASE = { world: 1, at: G, yaw: 0, pitch: 4, time: 9000, hints: 0 };
const loam = [0, 2, 20], wood = [1, 6, 9], stone = [2, 8, 5], lamp = [3, 30, 3], roast = [4, 52, 3], resin = [5, 49, 4], slate = [6, 3, 30], seed = [7, 62, 6];
const bar = [loam, wood, stone, lamp, roast, resin, slate, seed];
const sc = (name, o) => Object.assign({ name, ...BASE, give: bar }, o);
const out = [
  sc('h01_block_day', { cmds: [[6, 0]], settle: 30 }),
  sc('h02_block_wood', { cmds: [[6, 1]], settle: 30 }),
  sc('h03_block_slate', { cmds: [[6, 6]], settle: 30 }),
  sc('h04_food', { cmds: [[6, 4]], settle: 30 }),
  sc('h05_item_resin', { cmds: [[6, 5]], settle: 30 }),
  sc('h06_empty', { give: [], cmds: [[6, 3]], settle: 30 }),
  sc('h07_block_night', { cmds: [[6, 0]], time: 33000, settle: 80 }),
  sc('h08_lamp_night', { cmds: [[6, 3]], time: 33000, settle: 80 }),
  sc('h09_near_lamp_night', { cmds: [[6, 1]], time: 33000, settle: 80, put: [[1, 1, 30], [-1, 2, 30]] }),
  sc('h10_water', { at: [92.5, 'g', 78.5], dy: -2, yaw: 180, pitch: 5, cmds: [[6, 0]], settle: 60 }),
  sc('h11_dip', { cmds: [[6, 0], [6, 1]], settle: 4 }),
  sc('h12_label_first', { cmds: [[6, 0]], settle: 20 }),
  sc('h13_label_middle', { cmds: [[6, 3]], settle: 20 }),
  sc('h14_label_last', { cmds: [[6, 7]], settle: 20 }),
  sc('h15_label_dim_first', { cmds: [[6, 0]], settle: 130 }),
  sc('h16_label_dim_middle', { cmds: [[6, 3]], settle: 130 }),
  sc('h17_label_dim_last', { cmds: [[6, 7]], settle: 130 }),
  sc('h18_label_food_bright', { cmds: [[6, 4]], settle: 20 }),
  sc('h19_label_message', { cmds: [[6, 2], [76, 3]], settle: 6 }),
  sc('h20_walk', { cmds: [[6, 0]], settle: 130, hold: 24, stick: [0, -127, 0, 0], seq: 0, yaw: 0 }),
  sc('h21_sprint', { cmds: [[6, 0]], settle: 130, hold: 24, stick: [0, -127, 0, 0], mask: 1 << 18, seq: 0 }),
  sc('h22_tool_dig', { cmds: [[6, 0], [24, 1, 2, 999]], settle: 130, at: [62.5, 'g', 70.5], pitch: -45, hold: 24, mask: 1 << 13, aim: [0, -511 * 16], seq: 0 }),
  sc('h23_place', { cmds: [[6, 0]], settle: 130, at: [62.5, 'g', 70.5], pitch: -30, hold: 12, mask: 1 << 12, aim: [0, -341 * 16], seq: 0 }),
  sc('h24_hands_only_dig', { give: [], cmds: [[6, 0]], settle: 130, at: [62.5, 'g', 70.5], pitch: -45, hold: 24, mask: 1 << 13, aim: [0, -511 * 16], seq: 0 }),
  sc('h25_dig_sweep', { cmds: [[6, 0], [24, 1, 2, 999]], settle: 130, at: [62.5, 'g', 70.5], pitch: -45, hold: 110, mask: 1 << 13, stick: [0, 0, 22, 0], seq: 0 }),
  sc('h26_dip_seq', { cmds: [[6, 0], [6, 1]], settle: 0, hold: 18, seq: 0 }),
  { name: 'h32_title_a', world: 0, title: true, ticks: 40 },
  { name: 'h33_title_b', world: 1, title: true, ticks: 110 },
  sc('h28_bank_label', { cmds: [[6, 0], [21, 600, 150]], settle: 12 }),
  sc('h29_flat_item_night', { cmds: [[6, 5]], time: 33000, settle: 80 }),
  sc('h30_flat_item_water', { at: [92.5, 'g', 78.5], dy: -2, yaw: 180, pitch: 5, cmds: [[6, 5]], settle: 60 }),
  sc('h31_rate_label', { cmds: [[6, 0], [21, 300, 0]], time: 33000, settle: 40 }),
  sc('h27_swap_dim_night', { cmds: [[6, 0]], time: 33000, settle: 130 }),
];
module.exports = out;
