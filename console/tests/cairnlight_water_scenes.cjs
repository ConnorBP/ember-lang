// the places the water's pictures are taken at (cairnlight_look_dump.cjs with SCENES_FILE=this file; the same fields as cairnlight_look_scenes.cjs).
// The wide island is world 1 (the sea at y 13, the lakes and ponds at y 15). The clock is g_time (43200 a day: dawn 0, noon 9000, dusk 25200 to 28800, night to 39600).
// 'lamp' puts one lamp block (id 30) on the ground at an offset [dx, dz] from the player, like `put`.
module.exports = [
  { name: 'w01_beach_noon', world: 1, at: [19.5, 'g', 46.5], yaw: 280, pitch: -27, time: 9000, dy: 1 },
  { name: 'w02_deep_open', world: 1, at: [12.5, 'g', 44.5], yaw: 270, pitch: -8, time: 9000, dy: 3 },
  { name: 'w03_stream', world: 1, at: [79.5, 'g', 86.5], yaw: 175, pitch: -30, time: 9000, dy: 2 },
  { name: 'w04_pond_woods', world: 1, at: [164.5, 'g', 66.5], yaw: 85, pitch: -14, time: 9000, dy: 2 },
  { name: 'w05_shore_dusk', world: 1, at: [19.5, 'g', 46.5], yaw: 270, pitch: -22, time: 26500, dy: 2 },
  { name: 'w06_lake_night', world: 1, at: [19.5, 'g', 46.5], yaw: 270, pitch: -22, time: 33000, dy: 2 },
  { name: 'w07_lake_night_lamp', world: 1, at: [19.5, 'g', 46.5], yaw: 270, pitch: -22, time: 33000, dy: 2, put: [[-3, 2, 30], [-4, -2, 30]] },
  { name: 'w08_high_above', world: 1, at: [19.5, 'g', 46.5], yaw: 270, pitch: -45, time: 9000, dy: 14 },
  { name: 'w09_low_angle', world: 1, at: [12.5, 'g', 44.5], yaw: 270, pitch: -1, time: 9000, dy: -2 },
  { name: 'w10_under_water', world: 1, at: [8.5, 'g', 44.5], yaw: 90, pitch: 6, time: 9000, dy: -2 },
  { name: 'w11_sun_glints', world: 1, at: [19.5, 'g', 46.5], yaw: 285, pitch: -16, time: 24000, dy: 2 },
  { name: 'w12_corner', world: 1, at: [76.5, 'g', 82.5], yaw: 40, pitch: -20, time: 9000, dy: 2 },
  // the eye under the sea (x 245.5, z 128.5 is open sea; y is the eye's height, the body sinks to the bed in the settling ticks)
  { name: 'w13_under_up', world: 1, at: [245.5, 11.2, 128.5], yaw: 270, pitch: 30, time: 9000, view: 1, settle: 3 },
  { name: 'w14_under_up_steep', world: 1, at: [245.5, 11.2, 128.5], yaw: 270, pitch: 60, time: 9000, view: 1, settle: 3 },
  { name: 'w15_under_level', world: 1, at: [245.5, 11.2, 128.5], yaw: 270, pitch: 4, time: 9000, view: 1, settle: 3 },
  { name: 'w16_under_dusk', world: 1, at: [245.5, 11.2, 128.5], yaw: 270, pitch: 30, time: 26500, view: 1, settle: 3 },
  { name: 'w17_under_night', world: 1, at: [245.5, 11.2, 128.5], yaw: 270, pitch: 30, time: 33000, view: 1, settle: 3 },
];
