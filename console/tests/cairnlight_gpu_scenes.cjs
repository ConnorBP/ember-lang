// the places the shader renderer's pictures are taken at (cairnlight_look_dump.cjs with SCENES_FILE=this file): same fields as cairnlight_look_scenes.cjs.
// The wide island is world 1. The names say what a picture shows; the clock is g_time (43200 a day: dawn 0, noon 9000, dusk 25200 to 28800, night to 39600).
const DAY = 43200;
module.exports = [
  { name: 'g01_start', world: 1, at: [60.5, 'g', 68.5], yaw: 0, pitch: 4, time: 1500 },
  { name: 'g02_meadow_noon', world: 1, at: [60.5, 'g', 66.5], yaw: 200, pitch: 4, time: 9000 },
  { name: 'g03_evening_shadows', world: 1, at: [66.5, 'g', 60.5], yaw: 245, pitch: 5, time: 24500 },
  { name: 'g04_fen', world: 1, at: [172.5, 'g', 64.5], yaw: 90, pitch: 3, time: 9000 },
  { name: 'g05_teeth_far', world: 1, at: [62.5, 'g', 128.5], yaw: 0, pitch: 6, time: 9000 },
  { name: 'g06_rime', world: 1, at: [192.5, 'g', 172.5], yaw: 0, pitch: 5, time: 8 * DAY + 9000, hold: 1500 },
  { name: 'g07_night_lamp', world: 1, at: [60.5, 'g', 66.5], yaw: 180, pitch: -14, time: 32000, put: [[0, -3, 30], [3, -4, 30], [-3, -5, 30], [-2, -2, 15]] },
  { name: 'g08_cave_emberstone', world: 0, at: [106.5, 17, 84.5], yaw: 100, pitch: 0, time: 9000 },
  { name: 'g09_great_flame_night', world: 1, at: [100.5, 'g', 100.5], yaw: 45, pitch: 15, time: 32000, cmds: [[63, 31]] },
  { name: 'g10_creature_behind_hill', world: 1, at: [60.5, 'g', 66.5], yaw: 200, pitch: 4, time: 9000, crit: [[1, 52, 18, 72], [3, 49, 18, 74]] },
  { name: 'g11_water', world: 1, at: [75.5, 'g', 76.5], yaw: 75, pitch: -8, time: 12000 },
  { name: 'g12_dusk_west', world: 1, at: [70.5, 'g', 70.5], yaw: 270, pitch: 6, time: 26500 },
  { name: 'g13_dawn', world: 1, at: [60.5, 'g', 66.5], yaw: 90, pitch: 6, time: 41500 },
  { name: 'g14_night_open', world: 1, at: [60.5, 'g', 66.5], yaw: 0, pitch: 8, time: 33000 },
  { name: 'g15_cave_tunnel', world: 0, at: [102.5, 17, 83.5], yaw: 90, pitch: 0, time: 9000 },
  { name: 'g16_dusk_far', world: 1, at: [62.5, 'g', 128.5], yaw: 0, pitch: 8, time: 26500 },
  { name: 'g17_dawn_far', world: 1, at: [62.5, 'g', 128.5], yaw: 0, pitch: 8, time: 41000 },
  { name: 'g18_under_water_day', world: 1, at: [92.5, 'g', 78.5], dy: -2, yaw: 180, pitch: 5, time: 9000 },
];
// (the view: field is the setting's index: 0, 1, 2 = 40, 80, 112 blocks)
// the places of the handheld's bench carts (tools/make_cairnlight_bench_carts.cjs), for picture pairs: the same view, light, clock and 48 lamps in a ring
const lamps = [];
for (let k = 0; k < 48; k++) { const a = k * 2 * Math.PI / 48, r = 7 + (k % 3) * 4; lamps.push([Math.trunc(Math.sin(a) * r), Math.trunc(Math.cos(a) * r) - 2, 30]); }
const bench = [
  { name: 'b_day_v40', world: 1, at: [60.5, 'g', 68.5], yaw: 0, pitch: 4, time: 9000, view: 0 },
  { name: 'b_day_v80', world: 1, at: [60.5, 'g', 68.5], yaw: 0, pitch: 4, time: 9000, view: 1 },
  { name: 'b_day_v112', world: 1, at: [60.5, 'g', 68.5], yaw: 0, pitch: 4, time: 9000, view: 2 },
  { name: 'b_night_lamps48', world: 1, at: [60.5, 'g', 68.5], yaw: 0, pitch: 4, time: 31000, view: 0, put: lamps },
  { name: 'b_dusk', world: 1, at: [60.5, 'g', 68.5], yaw: 0, pitch: 4, time: 26500, view: 0 },
  { name: 'b_forest', world: 1, at: [114.5, 'g', 98.5], yaw: 225, pitch: 3, time: 9000, view: 0 },
  { name: 'b_cave', world: 0, at: [106.5, 17, 84.5], yaw: 90, pitch: 0, time: 9000, view: 0 },
  { name: 'b_steep', world: 1, at: [76.5, 'g', 160.5], yaw: 0, pitch: 12, time: 9000, view: 0 },
];
module.exports.push(...bench);
