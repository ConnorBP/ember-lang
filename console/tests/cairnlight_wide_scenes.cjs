// the scenes of cairnlight_wide_render.cjs: where the player stands (block units, y is the feet), yaw 0 looks along +z, 90 along +x
module.exports = [
  { name: 'w01_title', title: true, ticks: 90 },
  { name: 'w02_meadow', at: [60.5, 'g', 68.5], yaw: 0, pitch: 0 },
  { name: 'w03_east_gate', at: [112.5, 'g', 62.5], yaw: 90, pitch: 5 },
  { name: 'w04_fen', at: [170.5, 'g', 64.5], yaw: 90, pitch: 0 },
  { name: 'w05_fen_cairn', at: [178.5, 'g', 64.5], yaw: 90, pitch: 5 },
  { name: 'w06_teeth', at: [62.5, 'g', 150.5], yaw: 0, pitch: 5 },
  { name: 'w07_tooth', at: [70.5, 'g', 184.5], yaw: 0, pitch: 20 },
  { name: 'w08_rime', at: [192.5, 'g', 150.5], yaw: 0, pitch: 0 },
  { name: 'w09_rime_lake', at: [192.5, 'g', 172.5], yaw: 0, pitch: 5 },
  { name: 'w10_peak_foot', at: [100.5, 'g', 100.5], yaw: 45, pitch: 15 },
  { name: 'w11_peak_top', at: [128.5, 'g', 117.5], yaw: 0, pitch: 18 },
];
