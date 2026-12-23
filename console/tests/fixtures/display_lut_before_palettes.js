/* The display look-up table as it was before cart palettes (EPD.buildLut at commit 4cdc82dd), frozen. display_lut_test checks the new
   EPD.buildLut with the default glow equals it for every look and every floor 0..100 (303 tables). Not shipped. */
'use strict';
function effLevel(r, floor) {
  r = Math.max(0, Math.min(100, r | 0)); floor = Math.max(0, Math.min(100, floor | 0));
  return floor + (((100 - floor) * r + 50) / 100 | 0);
}
module.exports = function buildLut(pal, P, floor, out) {
    out = out || new Uint8Array(16 * 256 * 4);
    out.fill(0);
    for (let i = 3; i < out.length; i += 4) out[i] = 255;
    const E = [], A = [];
    const acc = Math.floor(255 * (1 - P.self) + 0.5);
    for (let i = 0; i < 16; i++) {
      E[i] = [];
      for (let c = 0; c < 3; c++) {
        const t = (i >= 8 && i <= 14) ? P.tint[c] : 1.0;
        E[i][c] = Math.floor(256 * Math.sqrt(P.w[i] * t) + 0.5);
      }
      A[i] = P.w[i] === 0 ? 255 : acc;
    }
    for (let r = 0; r <= 100; r++) {
      const L = effLevel(r, floor || 0);
      for (let i = 0; i < 16; i++) {
        const o = (r * 16 + i) * 4, e = ((128 + r) * 16 + i) * 4;
        for (let c = 0; c < 3; c++) {
          const shown = (pal[i * 4 + c] * L + 50) / 100 | 0;
          out[o + c] = shown;
          out[e + c] = Math.min(255, (shown * E[i][c] + 128) >> 8);
        }
        out[o + 3] = A[i];
      }
    }
    return out;
};
