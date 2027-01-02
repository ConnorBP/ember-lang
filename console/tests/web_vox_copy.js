// The copy of an endless world that the chip draws from against the core's window, column by column (e_vox_tx), and its map of heights: the page's side of endless_copy_equals in
// shader_gl_test.cpp. Used by the endless, ride and far pages.
// What was sent is equal, all of it, but for one thing that is not owed: in a world whose light has a plane of its own (rows 2,048 and up) a piece is sent again into the cells' plane only
// when a block changed, so there an air cell may keep the light of before. That it is air is owed; its light is asked of the light's plane alone (redrawn() of web_shader_endless_common.js
// draws the picture again with every such light wrong). Gives { same, why: the first difference, old: how many air cells hold the light of before in the cells' plane }.
window.voxCopyCheck = function (M, pipe) {
  const c = M._ec_vox_info(7), gpu = pipe.readVoxCopy(c), cp = M._ec_vox_cells(), H = M.HEAPU8, bad = (why) => ({ same: false, why: why, old: 0 });
  if (!gpu || !cp) return bad('no copy can be read');
  const planes = gpu.length / (2048 * 2048);
  if (planes !== 1 && planes !== 2) return bad('the copy has ' + gpu.length + ' bytes');
  let old = 0;
  for (let px = 0; px < 256; px++) for (let pz = 0; pz < 256; pz++) for (let pl = 0; pl < planes; pl++) {
    const g0 = ((((px & 240) << 3) | ((pz >> 5) << 4) | (px & 15)) + pl * 2048) * 2048 + ((pz & 31) << 6), w0 = cp + pl * 4194304 + (px * 256 + pz) * 64;
    for (let y = 0; y < 64; y++) {
      const a = gpu[g0 + y], b = H[w0 + y];
      if (a === b) continue;
      if (pl === 0 && planes === 2 && (a & 128) && (b & 128)) { old++; continue; }
      return bad((pl ? 'the light' : 'the cells') + ' at column (' + px + ', ' + pz + ') y ' + y + ': ' + a + ' on the chip, ' + b + ' in the window');
    }
  }
  const map = pipe.readVhCopy(c), hp = M._ec_vox_heights();
  if (!map || !hp || map.length !== 256 * 576 * 4) return bad('no map of heights can be read');
  for (let i = 0; i < map.length; i++) if (map[i] !== H[hp + i]) return bad('the map of heights at row ' + (i >> 10) + ', texel ' + ((i >> 2) & 255) + ', byte ' + (i & 3) + ': ' + map[i] + ' on the chip, ' + H[hp + i] + ' in the window');
  return { same: true, why: '', old: old };
};
