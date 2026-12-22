// SPIKE ONLY (not for merge): candidate C of docs/planning/plan_BLOCK_GAME_SPIKE.md section 3.C. A prototype native voxel
// raycaster `vox_*`, included by console_device.cpp after the music natives. Integer math only (fixed point and a literal
// sine table), so every platform draws the same pixels. Charge: (pixels >> 4) + (ray steps >> kVoxStepShift; the shift is 2, see RESULTS.md).
//
//   vox_dims(sx, sy, sz)               world size; index (x * sz + z) * sy + y, one byte a block, 0 = air
//   vox_mat(id, top, side_x, side_z)   colours of material id 1..255 (the bottom face uses side_z)
//   vox_cam(x, y, z, yaw)              eye in 1/256 block, yaw 0..1023 (0 looks along +z, 256 along +x)
//   vox_look(pitch, dist, mode, flags) pitch -256..256 (1/1024 turn), view distance 1..64 blocks (3 * dist / 2 cell
//                                      crossings), mode 0 160x144, 1 80x72 as 2x2, 2 160x72 as 1x2; flags bit 0 block
//                                      edges, bit 1 fog dither (checker toward the sky in the far band), bit 2 half
//                                      frame (draw only the columns of parity bit 3)
//   vox_draw(world: u8[]) -> pick      draws; returns the pick of the screen centre ray x | y << 8 | z << 16 | face << 24
//                                      (face 0 x side, 1 top, 2 z side, 3 bottom), -1 for sky, -2 on a size mismatch
namespace {

constexpr int kVoxStepShift = 2;
const int16_t kVoxSin[1024] = {
#include "console_vox_sin.inc"
};
struct VoxState {
    int64_t sx = 64, sy = 32, sz = 64;
    uint8_t col[256][4] = {};      // [material][face: 0 side x, 1 top, 2 side z, 3 bottom]
    int64_t cx = 0, cy = 0, cz = 0, yaw = 0, pitch = 0, dist = 16, mode = 1, flags = 0;
};
VoxState g_vox;

inline int vox_far(int face, int c, const uint8_t* m) {   // the far band: the next darker face colour
    return face == 1 ? m[0] : (face == 0 ? m[2] : c);
}

void n_vox_dims(int64_t sx, int64_t sy, int64_t sz) {
    g_vox.sx = clampi(sx, 1, 256);
    g_vox.sy = clampi(sy, 1, 256);
    g_vox.sz = clampi(sz, 1, 256);
}
void n_vox_mat(int64_t id, int64_t top, int64_t side_x, int64_t side_z) {
    if (id < 1 || id > 255) return;
    uint8_t* m = g_vox.col[id];
    m[0] = uint8_t(side_x & 15);
    m[1] = uint8_t(top & 15);
    m[2] = uint8_t(side_z & 15);
    m[3] = uint8_t(side_z & 15);
}
void n_vox_cam(int64_t x, int64_t y, int64_t z, int64_t yaw) {
    g_vox.cx = clampi(x, -(1 << 20), 1 << 20);
    g_vox.cy = clampi(y, -(1 << 20), 1 << 20);
    g_vox.cz = clampi(z, -(1 << 20), 1 << 20);
    g_vox.yaw = yaw & 1023;
}
void n_vox_look(int64_t pitch, int64_t dist, int64_t mode, int64_t flags) {
    g_vox.pitch = clampi(pitch, -256, 256) & 1023;
    g_vox.dist = clampi(dist, 1, 64);
    g_vox.mode = clampi(mode, 0, 2);
    g_vox.flags = flags & 15;
}

inline void vox_put(int64_t x, int64_t y, int64_t w, int64_t h, int c) {
    if (!g_dev.zm && !g_dev.disp[2] && g_dev.cam_x == 0 && g_dev.cam_y == 0) {
        const uint8_t v = g_dev.palmap[c & 15];
        for (int64_t j = 0; j < h; ++j) std::memset(g_dev.fb + (y + j) * kScreenW + x, v, size_t(w));
        g_px += w * h;
    } else {
        fill_cam(x, y, w, h, c);
    }
}

int64_t n_vox_draw(uint8_t* world, int64_t len) {
    Work wk;
    const VoxState& S = g_vox;
    if (!world || len != S.sx * S.sy * S.sz) {
        log_str("vox_draw: world length does not match vox_dims");
        return -2;
    }
    const int64_t sin_y = kVoxSin[S.yaw], cos_y = kVoxSin[(S.yaw + 256) & 1023];
    const int64_t sin_p = kVoxSin[S.pitch], cos_p = kVoxSin[(S.pitch + 256) & 1023];
    const int64_t fx = (sin_y * cos_p) >> 14, fy = sin_p, fz = (cos_y * cos_p) >> 14;
    const int64_t rgx = cos_y, rgz = -sin_y;
    const int64_t ux = -((sin_y * sin_p) >> 14), uy = cos_p, uz = -((cos_y * sin_p) >> 14);
    const int64_t RW = S.mode == 1 ? 80 : 160, RH = S.mode == 0 ? 144 : 72;
    const int64_t PXW = 160 / RW, PXH = 144 / RH;
    const int64_t maxs = (3 * S.dist) / 2, fogn = (maxs * 3) / 4;
    const int64_t ox = S.cx << 8, oy = S.cy << 8, oz = S.cz << 8;
    const int64_t x0 = ox >> 16, y0 = oy >> 16, z0 = oz >> 16;
    const int64_t fxr = ox & 65535, fyr = oy & 65535, fzr = oz & 65535;
    const int64_t BIG = int64_t(1) << 40;
    const int64_t sxm = S.sx, sym = S.sy, szm = S.sz;
    const int64_t yhi_up = sym - 1;
    const bool edges = (S.flags & 1) != 0, dither = (S.flags & 2) != 0, half = (S.flags & 4) != 0;
    const int64_t parity = (S.flags >> 3) & 1;
    int64_t steps = 0, pick = -1;
    for (int64_t py = 0; py < RH; ++py) {
        const int64_t v2 = 144 - (2 * py + 1) * PXH;
        const int64_t rx0 = fx * 228 + ux * v2, ry = fy * 228 + uy * v2, rz0 = fz * 228 + uz * v2;
        const int64_t sy_ = ry > 0 ? 1 : -1;
        const int64_t tdy = BIG / ((ry < 0 ? -ry : ry) + 1);
        const int64_t tmy0 = (((ry > 0) ? (65536 - fyr) : fyr) * tdy) >> 16;
        const int64_t fyf = ry > 0 ? 3 : 1;
        const int64_t yhi = ry > 0 ? yhi_up : sym - 1;
        const int64_t prow = py * PXH;
        for (int64_t px = half ? parity : 0; px < RW; px += half ? 2 : 1) {
            const int64_t u2 = (2 * px + 1) * PXW - 160;
            const int64_t dx = rx0 + rgx * u2, dz = rz0 + rgz * u2;
            const int64_t nx = dx >> 63, nz = dz >> 63;
            const int64_t sx_ = nx | 1, sz_ = nz | 1;
            const int64_t tdx = BIG / (((dx ^ nx) - nx) + 1), tdz = BIG / (((dz ^ nz) - nz) + 1);
            int64_t tmx = (((nx == 0) ? (65536 - fxr) : fxr) * tdx) >> 16;
            int64_t tmz = (((nz == 0) ? (65536 - fzr) : fzr) * tdz) >> 16;
            int64_t tmy = tmy0, x = x0, y = y0, z = z0, face = 0, m = 0, n = 0, tt = 0;
            while (n < maxs) {
                if (tmx < tmy && tmx < tmz) { x += sx_; tt = tmx; tmx += tdx; face = 0; }
                else if (tmy < tmz) { y += sy_; tt = tmy; tmy += tdy; face = fyf; }
                else { z += sz_; tt = tmz; tmz += tdz; face = 2; }
                if (uint64_t(x) >= uint64_t(sxm) || uint64_t(z) >= uint64_t(szm) || uint64_t(y) >= uint64_t(sym) || y > yhi) break;
                m = world[(x * szm + z) * sym + y];
                if (m != 0) break;
                ++n;
            }
            steps += n + 1;
            int c = 6;
            if (m != 0) {
                const uint8_t* mc = S.col[m];
                c = mc[face];
                if (n >= fogn) {
                    c = vox_far(int(face), c, mc);
                    if (dither && ((px + py) & 1)) c = 6;
                }
                if (edges) {
                    // within 1/8 block of a face edge: one shade darker (the hit point from the crossing's time)
                    const int64_t t = tt;
                    const int64_t pxz = (ox + ((dx * t) >> 24)) & 65535, pzz = (oz + ((dz * t) >> 24)) & 65535, pyy = (oy + ((ry * t) >> 24)) & 65535;
                    const bool ex = face != 0 && (pxz < 8192 || pxz >= 57344);
                    const bool ez = face != 2 && (pzz < 8192 || pzz >= 57344);
                    const bool ey = face != fyf && (pyy < 8192 || pyy >= 57344);
                    if (ex || ez || ey) c = vox_far(int(face), c, mc);
                }
            }
            if (px == RW / 2 && py == RH / 2) pick = m == 0 ? -1 : (x | (y << 8) | (z << 16) | (face << 24));
            vox_put(px * PXW, prow, PXW, PXH, c);
        }
    }
    wk.extra = steps >> kVoxStepShift;
    return pick;
}

}  // namespace
