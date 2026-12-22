// SPIKE ONLY (not for merge): textures and light for the voxel raycaster of console_vox.inc, included right after it.
// Spec and numbers: docs/planning/block_spike/TEXTURES_AND_LIGHT.md. The old vox_draw is left alone: it is the flat
// renderer every number is compared with. Integer math only.
//
// THE CELL BYTE. The core owns a copy of the world. A block is its id, 1..63. Air is 0x80 | torch << 3 | sky, so an air
// cell carries its own light (torch light 0..15, sky light 0..7) and light costs no memory and no second array. A face is
// lit by the air cell in front of it, which the ray has just read.
//
//   vt_tex(art: u8[], t)              texture t (0..63): 8x8 or 16x16 in the sprite() text format (the size picks the set)
//   vt_block(id, tex, emit, flags)    looks: tex = top | side << 8 | bottom << 16; emit = light given off, 0..15
//   vt_ramp(c, darker)                the next darker colour of c (15 steps of it are the shade table)
//   vt_env(day, range, hi, lo)        sky light 0..15; darkness of an unlit cell in 1/16 shade steps; sky colours
//   vt_opts(flags, lod, ao, dist)     feature switches (VtFlag), texture range, corner and distance darkness
//   vt_load(world: u8[], big) -> n    copies the vox_dims world in and lights it; big 1 tiles it to 128x48x128
//   vt_set(cell, id) -> n             changes one block and its light; cell = x | y << 8 | z << 16. n = cells visited
//   vt_draw() -> pick                 draws with the vox_cam / vox_look camera (160x72, mode 2 only)
//   vt_pal(rgb: u8[])                 the prototype's own 16 colours (48 bytes); an empty slice goes back to the console's
//   vt_stat(k) -> i64                 0 cells visited by the last light update, 1 light hash, 2 relight and compare (0 = equal)
#include <vector>

namespace {

enum VtFlag : int64_t {
    kVtTex = 1,         // 8x8 textures
    kVtTex16 = 2,       // 16x16 textures instead (needs kVtTex)
    kVtMip = 4,         // big shapes only (2x2 texels), between the full texture and the flat colour
    kVtFace = 8,        // a brightness per face direction
    kVtDist = 16,       // darker with distance (with kVtLight: the less sky light, the more)
    kVtLight = 32,      // flood-filled sky and torch light
    kVtCover = 64,      // the cheap stand-in for sky light: darker below the column's highest block
    kVtAo = 128,        // soft corners
    kVtSmooth = 256,    // light blended between cells
    kVtBayer = 512,     // dither between shades on the screen grid
    kVtTexel = 1024,    // dither between shades on the texel grid
    kVtPlane = 2048,    // shade with the console's light plane, not with darker colours
    kVtFog = 4096,      // the far quarter dissolves into the sky
    kVtSky2 = 8192,     // two sky colours
    kVtSphere = 16384,  // texture range by distance only (else by distance over the cosine of the view angle)
    kVtLantern = 32768, // the light the player carries: full at the eye, gone at 7 blocks
};
constexpr int kVtTexN = 64, kVtShades = 8;
constexpr int64_t kVtMaxCells = 1 << 20;
struct VtBlk { uint8_t tex[4], emit, flags; };   // tex by face: 0 x side, 1 top, 2 z side, 3 bottom
struct VtState {
    uint8_t cell[kVtMaxCells];
    uint8_t top[256 * 256];              // y + 1 of the highest block of a column (kVtCover)
    uint8_t tex[kVtTexN][64], mip[kVtTexN][64], tex16[kVtTexN][256], mainc[kVtTexN];
    VtBlk blk[64];
    uint8_t darker[16], shade[kVtShades][16];
    int16_t lut[128];                    // the light bits of an air cell -> darkness in 1/16 shade steps
    uint8_t level[128];                  // darkness -> light plane level 0..100
    int64_t flags, lod, ao, dist, day, range, hi, lo, skyl, visited;
    uint8_t pal[64];
    bool pal_on;
};
VtState g_vt;

const uint8_t kVtBayer4[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
// x side, top, z side, bottom: darkness in 1/16 shade steps. Whole steps for the ramps, or every wall would be dithered.
const int8_t kVtFaceL[2][4] = {{0, 0, 16, 32}, {8, 0, 18, 26}};

// ---- looks ----
int64_t n_vt_tex(uint8_t* p, int64_t len, int64_t t) {
    Work wk;
    wk.extra = len > 0 ? len >> 3 : 0;
    Sprite s;
    if (t < 0 || t >= kVtTexN || !parse_art(p, len, int(t), "vt_tex", s)) return 0;
    if (s.w != s.h || (s.w != 8 && s.w != 16)) { log_str("vt_tex: want 8x8 or 16x16"); return 0; }
    auto at = [&](int x, int y) { return uint8_t(s.px[y * kMaxSpriteDim + x] & 15); };
    // the most common of n colours; ties go to the lowest index
    auto common = [](const uint8_t* c, int n) {
        int h[16] = {}, best = 0;
        for (int i = 0; i < n; ++i) ++h[c[i]];
        for (int i = 1; i < 16; ++i) if (h[i] > h[best]) best = i;
        return uint8_t(best);
    };
    VtState& V = g_vt;
    if (s.w == 16) {
        for (int i = 0; i < 256; ++i) V.tex16[t][i] = at(i & 15, i >> 4);
        return 1;
    }
    for (int i = 0; i < 64; ++i) V.tex[t][i] = at(i & 7, i >> 3);
    V.mainc[t] = common(V.tex[t], 64);
    for (int by = 0; by < 4; ++by)
        for (int bx = 0; bx < 4; ++bx) {
            uint8_t q[4], alt[4];
            int na = 0;
            for (int k = 0; k < 4; ++k) {
                q[k] = at(bx * 2 + (k & 1), by * 2 + (k >> 1));
                if (q[k] != V.mainc[t]) alt[na++] = q[k];
            }
            const uint8_t c = na >= 3 ? common(alt, na) : V.mainc[t];   // big shapes stay (the turf's edge), marks and joints go
            for (int k = 0; k < 4; ++k) V.mip[t][(by * 2 + (k >> 1)) * 8 + bx * 2 + (k & 1)] = c;
        }
    return 1;
}
void n_vt_block(int64_t id, int64_t tex, int64_t emit, int64_t flags) {
    if (id < 1 || id > 63) return;
    VtBlk& b = g_vt.blk[id];
    b.tex[1] = uint8_t(tex & 63);
    b.tex[0] = b.tex[2] = uint8_t((tex >> 8) & 63);
    b.tex[3] = uint8_t((tex >> 16) & 63);
    b.emit = uint8_t(clampi(emit, 0, 15));
    b.flags = uint8_t(flags & 255);
}
void n_vt_ramp(int64_t c, int64_t darker) {
    VtState& V = g_vt;
    V.darker[c & 15] = uint8_t(darker & 15);
    for (int i = 0; i < 16; ++i) V.shade[0][i] = uint8_t(i);
    for (int l = 1; l < kVtShades; ++l)
        for (int i = 0; i < 16; ++i) V.shade[l][i] = V.darker[V.shade[l - 1][i]];
}
void n_vt_env(int64_t day, int64_t range, int64_t hi, int64_t lo) {
    Work wk;
    wk.extra = 8;
    VtState& V = g_vt;
    V.day = clampi(day, 0, 15);
    V.range = clampi(range, 0, 112);
    V.hi = hi & 15;
    V.lo = lo & 15;
    static const uint8_t kSky[8] = {0, 14, 24, 33, 41, 48, 54, 60};
    static const uint8_t kTorch[16] = {0, 4, 8, 12, 17, 22, 27, 32, 37, 42, 47, 51, 55, 58, 60, 60};
    for (int i = 0; i < 128; ++i) {
        const int64_t s = (kSky[i & 7] * V.day) / 15, t = kTorch[i >> 3];
        V.lut[i] = int16_t(((60 - (s > t ? s : t)) * V.range) / 60);
    }
    V.skyl = (V.range * (15 - V.day)) / 15;   // the sky itself darkens with the light plane
    // each shade step multiplies the level by 0.78, in integers
    int64_t v = 100 * 4096;
    for (int i = 0; i < 128; ++i) {
        V.level[i] = uint8_t((v + 2048) >> 12);
        v = (v * 4032) >> 12;   // 0.9844 = 0.78 ^ (1 / 16)
    }
}
void n_vt_opts(int64_t flags, int64_t lod, int64_t ao, int64_t dist) {
    VtState& V = g_vt;
    V.flags = flags;
    V.lod = clampi(lod, 0, 4096);
    V.ao = clampi(ao, 0, 64);
    V.dist = clampi(dist, 0, 256);
    if (flags & kVtPlane) {
        if (!g_dev.disp[2]) n_light(-1);
    } else {
        g_dev.disp[2] = 0;
    }
}
void n_vt_pal(uint8_t* p, int64_t len) {
    VtState& V = g_vt;
    V.pal_on = p && len == 48;
    if (!V.pal_on) return;
    for (int i = 0; i < 16; ++i) {
        for (int k = 0; k < 3; ++k) V.pal[i * 4 + k] = p[i * 3 + k];
        V.pal[i * 4 + 3] = 255;
    }
}

// ---- light ----
// Channel 0: sky, bits 0..2, falls straight down without loss at 7. Channel 1: torch, bits 3..6. One step costs 1.
struct VtLight {
    std::vector<uint32_t> add, rem;   // x | y << 8 | z << 16 | level << 24
    int64_t visited = 0;
    static int64_t idx(int x, int y, int z) { return (int64_t(x) * g_vox.sz + z) * g_vox.sy + y; }
    static int get(uint8_t v, int ch) { return !(v & 0x80) ? 0 : (ch ? (v >> 3) & 15 : v & 7); }
    static void put(uint8_t& v, int ch, int l) { v = uint8_t(ch ? (v & 0x87) | (l << 3) : (v & 0xF8) | l); }
    static uint32_t pack(int x, int y, int z, int l) { return uint32_t(x) | uint32_t(y) << 8 | uint32_t(z) << 16 | uint32_t(l) << 24; }
    template <class F> static void around(uint32_t e, F f) {   // f(x, y, z, down)
        const int x = int(e & 255), y = int((e >> 8) & 255), z = int((e >> 16) & 255);
        if (y > 0) f(x, y - 1, z, true);
        if (y + 1 < g_vox.sy) f(x, y + 1, z, false);
        if (x > 0) f(x - 1, y, z, false);
        if (x + 1 < g_vox.sx) f(x + 1, y, z, false);
        if (z > 0) f(x, y, z - 1, false);
        if (z + 1 < g_vox.sz) f(x, y, z + 1, false);
    }
    void raise(int ch, int x, int y, int z, int l) {
        uint8_t& v = g_vt.cell[idx(x, y, z)];
        if (!(v & 0x80) || get(v, ch) >= l) return;
        put(v, ch, l);
        add.push_back(pack(x, y, z, 0));
    }
    void spread(int ch) {
        for (size_t h = 0; h < add.size(); ++h) {
            const uint32_t e = add[h];
            ++visited;
            const int l = get(g_vt.cell[idx(int(e & 255), int((e >> 8) & 255), int((e >> 16) & 255))], ch);
            if (l <= 1) continue;
            around(e, [&](int x, int y, int z, bool down) { raise(ch, x, y, z, ch == 0 && down && l == 7 ? 7 : l - 1); });
        }
        add.clear();
    }
    // the light that came from (or through) this cell at level l goes; what is left around it spreads back
    void darken(int ch, int x, int y, int z, int l) {
        rem.push_back(pack(x, y, z, l));
        std::vector<uint32_t> lamps;
        for (size_t h = 0; h < rem.size(); ++h) {
            const uint32_t e = rem[h];
            ++visited;
            const int el = int(e >> 24);
            around(e, [&](int nx, int ny, int nz, bool down) {
                uint8_t& v = g_vt.cell[idx(nx, ny, nz)];
                if (!(v & 0x80)) {
                    if (ch == 1 && g_vt.blk[v & 63].emit) lamps.push_back(pack(nx, ny, nz, g_vt.blk[v & 63].emit));
                    return;
                }
                const int nl = get(v, ch);
                if (nl == 0) return;
                if (nl < el || (ch == 0 && down && el == 7 && nl == 7)) {
                    put(v, ch, 0);
                    rem.push_back(pack(nx, ny, nz, nl));
                } else {
                    add.push_back(pack(nx, ny, nz, 0));
                }
            });
        }
        rem.clear();
        for (const uint32_t e : lamps)
            around(e, [&](int nx, int ny, int nz, bool) { raise(1, nx, ny, nz, int(e >> 24) - 1); });
        spread(ch);
    }
};
VtLight g_vtl;

void vt_relight() {
    VtState& V = g_vt;
    VtLight& L = g_vtl;
    const int sx = int(g_vox.sx), sy = int(g_vox.sy), sz = int(g_vox.sz);
    for (int64_t i = 0; i < int64_t(sx) * sy * sz; ++i) if (V.cell[i] & 0x80) V.cell[i] = 0x80;
    for (int x = 0; x < sx; ++x)
        for (int z = 0; z < sz; ++z) {
            uint8_t* c = V.cell + VtLight::idx(x, 0, z);
            int y = sy - 1;
            while (y >= 0 && (c[y] & 0x80)) { VtLight::put(c[y], 0, 7); --y; }
            V.top[x * sz + z] = uint8_t(y + 1);
        }
    for (int x = 0; x < sx; ++x)
        for (int z = 0; z < sz; ++z) {
            int h = 0;   // sky cells beside a covered cell are the seeds
            if (x > 0) h = std::max(h, int(V.top[(x - 1) * sz + z]));
            if (x + 1 < sx) h = std::max(h, int(V.top[(x + 1) * sz + z]));
            if (z > 0) h = std::max(h, int(V.top[x * sz + z - 1]));
            if (z + 1 < sz) h = std::max(h, int(V.top[x * sz + z + 1]));
            for (int y = V.top[x * sz + z]; y < h; ++y) L.add.push_back(VtLight::pack(x, y, z, 0));
        }
    L.visited = 0;
    L.spread(0);
    for (int x = 0; x < sx; ++x)
        for (int z = 0; z < sz; ++z)
            for (int y = 0; y < sy; ++y) {
                const uint8_t v = V.cell[VtLight::idx(x, y, z)];
                if (!(v & 0x80) && V.blk[v & 63].emit)
                    VtLight::around(VtLight::pack(x, y, z, 0), [&](int nx, int ny, int nz, bool) { L.raise(1, nx, ny, nz, V.blk[v & 63].emit - 1); });
            }
    L.spread(1);
    V.visited = L.visited;
}

int64_t n_vt_load(uint8_t* world, int64_t len, int64_t big) {
    Work wk;
    VtState& V = g_vt;
    const int64_t sx = g_vox.sx, sy = g_vox.sy, sz = g_vox.sz;
    if (!world || len != sx * sy * sz || len > kVtMaxCells || (big && (sx != 64 || sy != 32 || sz != 64))) { log_str("vt_load: bad world size"); return -1; }
    if (!big) {
        for (int64_t i = 0; i < len; ++i) V.cell[i] = world[i] ? uint8_t(world[i] & 63) : 0x80;
    } else {
        for (int64_t x = 0; x < 128; ++x)
            for (int64_t z = 0; z < 128; ++z) {
                uint8_t* d = V.cell + (x * 128 + z) * 48;
                const uint8_t* s = world + ((x & 63) * 64 + (z & 63)) * 32;
                for (int y = 0; y < 48; ++y) d[y] = y < 32 && s[y] ? uint8_t(s[y] & 63) : 0x80;
            }
        g_vox.sx = g_vox.sz = 128;
        g_vox.sy = 48;
    }
    vt_relight();
    wk.extra = (g_vox.sx * g_vox.sy * g_vox.sz) >> 6;
    return V.visited;
}

int64_t vt_change(int64_t cell, int64_t id) {   // the block and its light; returns the cells visited
    VtState& V = g_vt;
    VtLight& L = g_vtl;
    const int x = int(cell & 255), y = int((cell >> 8) & 255), z = int((cell >> 16) & 255);
    if (x >= g_vox.sx || y >= g_vox.sy || z >= g_vox.sz || id < 0 || id > 63) return -1;
    uint8_t& v = V.cell[VtLight::idx(x, y, z)];
    L.visited = 0;
    const uint8_t old = v;
    if (id == 0 ? (old & 0x80) != 0 : old == id) return 0;
    if (!(old & 0x80)) {   // a block goes: its own light first, then light flows in from around it
        v = 0x80;
        if (V.blk[old].emit) L.darken(1, x, y, z, V.blk[old].emit);
        if (id == 0) {
            int s = y + 1 >= g_vox.sy ? 7 : 0, t = 0;
            VtLight::around(VtLight::pack(x, y, z, 0), [&](int nx, int ny, int nz, bool) {
                const uint8_t n = V.cell[VtLight::idx(nx, ny, nz)];
                const int ns = VtLight::get(n, 0), nt = (n & 0x80) ? VtLight::get(n, 1) : V.blk[n & 63].emit;
                s = std::max(s, ny > y && ns == 7 ? 7 : ns - 1);
                t = std::max(t, nt - 1);
            });
            if (s > 0) { L.raise(0, x, y, z, s); L.spread(0); }
            if (t > VtLight::get(v, 1)) { L.raise(1, x, y, z, t); L.spread(1); }
        }
    }
    if (id != 0) {
        const uint8_t was = v;
        v = uint8_t(id);
        if (VtLight::get(was, 0)) L.darken(0, x, y, z, VtLight::get(was, 0));
        if (VtLight::get(was, 1)) L.darken(1, x, y, z, VtLight::get(was, 1));
        if (V.blk[id].emit) {
            VtLight::around(VtLight::pack(x, y, z, 0), [&](int nx, int ny, int nz, bool) { L.raise(1, nx, ny, nz, V.blk[id].emit - 1); });
            L.spread(1);
        }
    }
    int h = int(g_vox.sy) - 1;
    const uint8_t* c = V.cell + VtLight::idx(x, 0, z);
    while (h >= 0 && (c[h] & 0x80)) --h;
    V.top[x * g_vox.sz + z] = uint8_t(h + 1);
    V.visited = L.visited;
    return L.visited;
}
int64_t n_vt_set(int64_t cell, int64_t id) {
    Work wk;
    const int64_t n = vt_change(cell, id);
    wk.extra = 1 + (n > 0 ? n : 0);
    return n;
}

int64_t n_vt_stat(int64_t k) {
    VtState& V = g_vt;
    const int64_t n = g_vox.sx * g_vox.sy * g_vox.sz;
    if (k == 1 || k == 2) {
        uint32_t h = 2166136261u, h2 = 2166136261u;
        for (int64_t i = 0; i < n; ++i) { h ^= V.cell[i]; h *= 16777619u; }
        if (k == 1) return int64_t(h);
        vt_relight();
        for (int64_t i = 0; i < n; ++i) { h2 ^= V.cell[i]; h2 *= 16777619u; }
        return h == h2 ? 0 : 1;
    }
    return V.visited;
}

// ---- drawing ----
int64_t n_vt_draw() {
    Work wk;
    const VoxState& S = g_vox;
    const VtState& V = g_vt;
    const int64_t F = V.flags;
    const bool f_tex = (F & kVtTex) != 0, f_t16 = (F & kVtTex16) != 0, f_mip = (F & kVtMip) != 0, f_face = (F & kVtFace) != 0,
               f_dist = (F & kVtDist) != 0, f_light = (F & kVtLight) != 0, f_cover = (F & kVtCover) != 0, f_ao = (F & kVtAo) != 0,
               f_smooth = (F & kVtSmooth) != 0, f_bayer = (F & kVtBayer) != 0, f_texel = (F & kVtTexel) != 0,
               f_plane = (F & kVtPlane) != 0, f_fog = (F & kVtFog) != 0, f_sky2 = (F & kVtSky2) != 0, f_sphere = (F & kVtSphere) != 0,
               f_lantern = (F & kVtLantern) != 0;
    const bool any = (F & ~kVtSky2) != 0, corners = f_ao || f_smooth, front = f_light || f_cover || corners, place = f_tex || corners;
    const int64_t sin_y = kVoxSin[S.yaw], cos_y = kVoxSin[(S.yaw + 256) & 1023];
    const int64_t sin_p = kVoxSin[S.pitch], cos_p = kVoxSin[(S.pitch + 256) & 1023];
    const int64_t fx = (sin_y * cos_p) >> 14, fy = sin_p, fz = (cos_y * cos_p) >> 14;
    const int64_t rgx = cos_y, rgz = -sin_y;
    const int64_t ux = -((sin_y * sin_p) >> 14), uy = cos_p, uz = -((cos_y * sin_p) >> 14);
    const int64_t maxs = (3 * S.dist) / 2, fogn = (maxs * 3) / 4;
    const int64_t ox = S.cx << 8, oy = S.cy << 8, oz = S.cz << 8;
    const int64_t x0 = ox >> 16, y0 = oy >> 16, z0 = oz >> 16;
    const int64_t fxr = ox & 65535, fyr = oy & 65535, fzr = oz & 65535;
    const int64_t BIG = int64_t(1) << 40;
    const int64_t sxm = S.sx, sym = S.sy, szm = S.sz;
    const int64_t strideX = szm * sym, strideZ = sym;
    const int64_t idx0 = (x0 * szm + z0) * sym + y0;
    const uint8_t* cell = V.cell;
    const int hi = F ? int(V.hi) : 6, lo = F ? int(V.lo) : 6;
    const int64_t lod1 = V.lod, lod2 = f_mip ? V.lod * 2 : V.lod;
    // the distance term starts at a quarter of the view distance; tt is about 2^18 a block
    const int64_t dist0 = (S.dist << 18) >> 2, distk = V.dist;
    const int range = int(V.range), aok = int(V.ao), sky_lv = V.level[V.skyl];
    const int64_t lantk = (range << 6) / 7;
    const int tq = f_t16 ? 0xF0 : 0xE0, th = f_t16 ? 8 : 16;   // texel corner mask and half a texel
    int64_t steps = 0, pick = -1;
    uint8_t row[160], lev[160];
    for (int64_t py = 0; py < 72; ++py) {
        const int64_t v2 = 144 - (2 * py + 1) * 2;
        const int64_t rx0 = fx * 228 + ux * v2, ry = fy * 228 + uy * v2, rz0 = fz * 228 + uz * v2;
        const int64_t sy_ = ry > 0 ? 1 : -1;
        const int64_t tdy = BIG / ((ry < 0 ? -ry : ry) + 1);
        const int64_t tmy0 = (((ry > 0) ? (65536 - fyr) : fyr) * tdy) >> 16;
        const int fyf = ry > 0 ? 3 : 1;
        for (int64_t px = 0; px < 160; ++px) {
            const int64_t u2 = 2 * px + 1 - 160;
            const int64_t dx = rx0 + rgx * u2, dz = rz0 + rgz * u2;
            const int64_t nx = dx >> 63, nz = dz >> 63;
            const int64_t sx_ = nx | 1, sz_ = nz | 1;
            const int64_t tdx = BIG / (((dx ^ nx) - nx) + 1), tdz = BIG / (((dz ^ nz) - nz) + 1);
            int64_t tmx = (((nx == 0) ? (65536 - fxr) : fxr) * tdx) >> 16;
            int64_t tmz = (((nz == 0) ? (65536 - fzr) : fzr) * tdz) >> 16;
            int64_t tmy = tmy0, x = x0, y = y0, z = z0, n = 0, tt = 0, idx = idx0;
            const int64_t ix = sx_ * strideX, iz = sz_ * strideZ;
            int face = 0, m = 0x80;
            while (n < maxs) {
                if (tmx < tmy && tmx < tmz) { x += sx_; idx += ix; tt = tmx; tmx += tdx; face = 0; }
                else if (tmy < tmz) { y += sy_; idx += sy_; tt = tmy; tmy += tdy; face = fyf; }
                else { z += sz_; idx += iz; tt = tmz; tmz += tdz; face = 2; }
                if (uint64_t(x) >= uint64_t(sxm) || uint64_t(z) >= uint64_t(szm) || uint64_t(y) >= uint64_t(sym)) break;
                m = cell[idx];
                if (!(m & 0x80)) break;
                ++n;
            }
            steps += n + 1;
            int c = lo, lv = sky_lv;
            if (m & 0x80) {
                if (f_sky2 && ry > 0) {
                    const int64_t h2 = dx * dx + dz * dz, r2 = ry * ry;
                    if (r2 * 9 > h2 || (r2 * 20 > h2 && ((px + py) & 1))) c = hi;
                }
            } else if (!any) {
                const uint8_t* mc = S.col[m];
                c = mc[face];
                if (n >= fogn) c = vox_far(face, c, mc);
            } else {
                const VtBlk& B = V.blk[m];
                const int ti = B.tex[face];
                int fa = 0, fb = 0, detail = 2;   // the place on the face, 0..255; 0 full texture, 1 half detail, 2 flat
                if (place) {
                    const int64_t q = f_sphere ? (tt * 20) >> 18 : (tt * (face == 0 ? tdx : (face == 2 ? tdz : tdy))) >> 32;
                    detail = q < lod1 ? 0 : (q < lod2 ? 1 : 2);
                    if (detail < 2) {
                        const int pxf = int(((ox + ((dx * tt) >> 24)) >> 8) & 255);
                        if (face & 1) { fa = pxf; fb = int(((oz + ((dz * tt) >> 24)) >> 8) & 255); }
                        else {
                            fa = face == 0 ? int(((oz + ((dz * tt) >> 24)) >> 8) & 255) : pxf;
                            fb = 255 - int(((oy + ((ry * tt) >> 24)) >> 8) & 255);
                        }
                    }
                }
                c = V.mainc[ti];
                if (f_tex && detail < 2) {
                    if (detail == 1) c = f_t16 ? V.tex[ti][(fb >> 5) * 8 + (fa >> 5)] : V.mip[ti][(fb >> 5) * 8 + (fa >> 5)];
                    else c = f_t16 ? V.tex16[ti][(fb >> 4) * 16 + (fa >> 4)] : V.tex[ti][(fb >> 5) * 8 + (fa >> 5)];
                }
                int L = 0;
                bool dark = false;   // the air in front sees less than half of the sky: the far quarter fades to black, not to the sky
                int far = 7;         // how much of the distance darkness counts: none in full daylight, all of it in a cave or at night
                if (!B.emit) {
                    if (front) {
                        const int64_t pi = idx - (face == 0 ? ix : (face == 2 ? iz : sy_));
                        const int f0 = cell[pi];
                        dark = f_light && (f0 & 7) < 4;
                        if (f_light && V.day >= 8) far = 7 - (f0 & 7);
                        int l0 = f_light ? ((f0 & 0x80) ? V.lut[f0 & 127] : range >> 1) : 0;
                        const int64_t qx = face == 0 ? x - sx_ : x, qy = (face & 1) ? y - sy_ : y, qz = face == 2 ? z - sz_ : z;
                        if (f_cover) {   // without a light map a roofed cell counts as a cave: one shade in ramps, about two in the light plane
                            const bool roofed = qy < V.top[qx * szm + qz];
                            if (roofed) l0 += f_plane ? range >> 1 : 16;
                            else far = 0;
                            dark = f_plane && roofed;   // (the ramps keep the block game's rule of today: fog is the horizon colour)
                        }
                        if (corners && detail < 2 && uint64_t(qx - 1) < uint64_t(sxm - 2) && uint64_t(qy - 1) < uint64_t(sym - 2) && uint64_t(qz - 1) < uint64_t(szm - 2)) {
                            const int ga = f_texel ? (fa & tq) + th : fa, gb = f_texel ? (fb & tq) + th : fb;
                            // the two edges and the corner nearest to this pixel: three cells beside the front one
                            const int64_t sa = face == 0 ? strideZ : strideX, sb = (face & 1) ? strideZ : -1;   // fb runs down on sides
                            const int64_t da = ga < 128 ? -sa : sa, db = gb < 128 ? -sb : sb;
                            const int a = cell[pi + da], b = cell[pi + db], d = cell[pi + da + db];
                            const int wa = ga < 128 ? 128 - ga : ga - 127, wb = gb < 128 ? 128 - gb : gb - 127;   // 1..128 of 256
                            auto val = [&](int v) { return (v & 0x80) ? (f_smooth ? int(V.lut[v & 127]) : l0) : (f_ao ? l0 + aok : l0); };
                            if ((a & b & d & 0x80) == 0 || (f_smooth && (a != f0 || b != f0 || d != f0))) {
                                const int la = val(a), lb = val(b), ld = !((a | b) & 0x80) ? la : val(d);
                                l0 = (l0 * (256 - wa) * (256 - wb) + la * wa * (256 - wb) + lb * (256 - wa) * wb + ld * wa * wb) >> 16;
                            }
                        }
                        L = l0;
                    }
                    if (f_lantern) { const int ll = int((tt * lantk) >> 24); if (ll < L) L = ll; }
                    if (f_face) L += kVtFaceL[f_plane ? 1 : 0][face];
                    if (f_dist && tt > dist0) L += int(((tt - dist0) * distk * far) >> 25);
                }
                if (f_plane) lv = V.level[L > 127 ? 127 : L];
                else if (L != 0) {
                    int t = 8;
                    if (f_bayer) t = kVtBayer4[((py & 3) << 2) | (px & 3)];
                    else if (f_texel && detail < 2) t = kVtBayer4[(((fb >> 5) & 3) << 2) | ((fa >> 5) & 3)];
                    int s = (L + t) >> 4;
                    if (s >= kVtShades) s = kVtShades - 1;
                    c = V.shade[s][c];
                }
                if (f_fog && n >= fogn && kVtBayer4[((py & 3) << 2) | (px & 3)] < ((n - fogn + 1) * 16) / (maxs - fogn + 1)) { c = dark ? 0 : lo; lv = sky_lv; }
            }
            if (px == 80 && py == 36) pick = (m & 0x80) ? -1 : (x | (y << 8) | (z << 16) | (int64_t(face) << 24));
            row[px] = uint8_t(c);
            lev[px] = uint8_t(lv);
        }
        uint8_t* o = g_dev.fb + py * 2 * kScreenW;
        for (int i = 0; i < 160; ++i) o[i] = g_dev.palmap[row[i]];
        std::memcpy(o + kScreenW, o, 160);
        if (f_plane) {
            std::memcpy(g_dev.lp + py * 2 * kScreenW, lev, 160);
            std::memcpy(g_dev.lp + (py * 2 + 1) * kScreenW, lev, 160);
        }
    }
    g_px += kFbBytes;
    wk.extra = (steps >> kVoxStepShift) + (any ? 160 * 72 : 0);
    return pick;
}

}  // namespace

const uint8_t* vt_palette() { return g_vt.pal_on ? g_vt.pal : nullptr; }
