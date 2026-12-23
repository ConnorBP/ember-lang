// the scenes of cairnlight_look_dump.cjs: the places the colour work looks at, through the real display path (the light plane included).
// 'world' 1 is the wide island, 0 the small isle (the cave is the small isle's). The same fields as cairnlight_wide_scenes.cjs; `bag` opens the
// satchel (0) or the making page (1) with a workstone put next to the player; `dead` shows the death screen.
const DAY = 43200;
module.exports = [
  { name: 'l01_title', world: 1, title: true, ticks: 90 },
  { name: 'l02_meadow', world: 1, at: [60.5, 'g', 66.5], yaw: 200, pitch: 4, time: 9000 },
  { name: 'l03_fen', world: 1, at: [172.5, 'g', 64.5], yaw: 90, pitch: 3, time: 9000 },
  { name: 'l04_teeth', world: 1, at: [62.5, 'g', 160.5], yaw: 0, pitch: 6, time: 9000 },
  { name: 'l05_rime', world: 1, at: [200.5, 'g', 160.5], yaw: 0, pitch: 8, time: 9000 },
  { name: 'l06_rime_ice', world: 1, at: [192.5, 'g', 172.5], yaw: 0, pitch: 22, time: 8 * DAY + 9000, hold: 1500 },
  { name: 'l07_dusk', world: 1, at: [70.5, 'g', 70.5], yaw: 270, pitch: 6, time: 26500, cmds: [[16, 66, 18, 70, 15]] },
  { name: 'l08_night_lamp', world: 1, at: [60.5, 'g', 66.5], yaw: 180, pitch: -14, time: 32000, put: [[0, -3, 30], [3, -4, 30], [-3, -5, 30], [-2, -2, 15]] },
  { name: 'l09_cave_tunnel', world: 0, at: [102.5, 17, 83.5], yaw: 90, pitch: 0, time: 9000 },
  { name: 'l10_cave_hall', world: 0, at: [106.5, 17, 84.5], yaw: 100, pitch: 0, time: 9000 },
  { name: 'l11_workstone_menu', world: 1, at: [60.5, 'g', 66.5], yaw: 180, pitch: 0, time: 9000, put: [[0, -1, 13]], give: [[0, 6, 9], [1, 3, 12], [2, 2, 4], [3, 14, 3]], bag: 1 },
  { name: 'l12_satchel', world: 1, at: [60.5, 'g', 66.5], yaw: 0, pitch: 0, time: 9000, give: [[0, 6, 9], [1, 3, 12], [2, 2, 4], [3, 14, 3], [4, 4, 7], [5, 7, 5], [6, 19, 8], [7, 40, 2]], bag: 0 },
  { name: 'l13_ledger', world: 1, at: [60.5, 'g', 66.5], yaw: 0, pitch: 0, time: 9000, ledger: true },
  { name: 'l14_ledger_cairns', world: 1, at: [60.5, 'g', 66.5], yaw: 0, pitch: 0, time: 9000, ledger: true, cmds: [[68, 1], [63, 3]] },
  { name: 'l15_ending', world: 1, at: [128.5, 'g', 117.5], yaw: 0, pitch: 10, time: 9000, cmds: [[67]] },
  { name: 'l16_creatures', world: 1, at: [60.5, 'g', 60.5], yaw: 0, pitch: 4, time: 9000, crit: [[1, 57, 17, 66], [3, 60, 18, 66], [4, 63, 17, 66], [5, 58, 17, 68], [6, 62, 17, 68], [8, 64, 17, 68]] },
  { name: 'l17_hearth_lit', world: 1, at: [60.5, 'g', 66.5], yaw: 180, pitch: -12, time: 30000, put: [[0, -3, 15], [2, -3, 25], [-2, -3, 13], [1, -5, 18]] },
  { name: 'l18_crops_reeds', world: 1, at: [60.5, 'g', 66.5], yaw: 180, pitch: 25, time: 9000, put: [[-1, -2, 44], [0, -2, 22], [1, -2, 45], [-1, -3, 19], [0, -3, 19], [1, -3, 20], [0, -5, 12]] },
  { name: 'l19_hints', world: 1, hints: true, at: [60.5, 'g', 66.5], yaw: 0, pitch: 0, time: 9000 },
  { name: 'l20_dead', world: 1, at: [60.5, 'g', 66.5], yaw: 0, pitch: 0, time: 9000, dead: true },
];
