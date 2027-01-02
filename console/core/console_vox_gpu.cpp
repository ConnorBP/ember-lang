// console_vox_gpu.cpp - see console_vox_gpu.hpp. Float arithmetic here is written to match the GLSL in shader_glsl.cpp operation for operation.
#include "console_vox_gpu.hpp"

#include "console_vox.hpp"
#include "console_vox_far.hpp"
#include "console_vox_internal.hpp"
#include "console_vox_flow.hpp"
#include "console_vox_sun.hpp"
#include "ember_console.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace ember::console::vox {

uint32_t g_row_stamp[4096];   // the rows of the cells, then (when a cross is defined) the rows of their light
uint32_t g_piece_stamp[256];
uint32_t g_piece_cols[256][32];
uint32_t g_piece_bcols[256][32];
uint32_t g_piece_blocks[256];
uint32_t g_stamp = 1;
bool g_world_moved = true;
bool g_heights_dirty = true;
static uint32_t g_look_ver = 1;
extern uint8_t g_map[kMapW * kMapH * 4];   // the map of heights (below)

void touch_range(int64_t i, int64_t n) {
    if (n <= 0) return;
    if (mut().endless) {   // the pieces the range runs through: a column is 64 cells, a piece's columns are 16 in z
        const int64_t c1 = (i + n - 1) >> 6;
        for (int64_t c = i >> 6; c <= c1; ++c) { const int p = piece_of_index(c << 6); g_piece_stamp[p] = g_piece_blocks[p] = g_piece_cols[p][(c >> 8) & 15] = g_piece_cols[p][16 + (c & 15)] = g_piece_bcols[p][(c >> 8) & 15] = g_piece_bcols[p][16 + (c & 15)] = g_stamp; }
    }
    for (int64_t r = (i >> 11) & 4095, e = ((i + n - 1) >> 11) & 4095; r <= e; ++r) {
        g_row_stamp[r] = g_stamp;
        if (mut().xl_on) g_row_stamp[(r + (mut().xl_off >> 11)) & 4095] = g_stamp;   // and the rows of the light plane
    }
    g_world_moved = true;
    g_heights_dirty = true;
}
void touch_all() {
    for (uint32_t& s : g_row_stamp) s = g_stamp;
    for (uint32_t& s : g_piece_stamp) s = g_stamp;
    for (uint32_t& s : g_piece_blocks) s = g_stamp;
    for (auto& p : g_piece_cols) for (uint32_t& s : p) s = g_stamp;
    for (auto& p : g_piece_bcols) for (uint32_t& s : p) s = g_stamp;
    g_world_moved = true;
    g_heights_dirty = true;
    heights_reset();
}
void look_changed() { ++g_look_ver; }
static bool g_skin_wanted = false;
static bool skins_on() { return g_skin_wanted || state().clear_on; }   // the smaller pictures are in the look table: a shader calls vox_skin, or a block is clear glass (its frame is theirs)
static uint32_t g_pal_sig = 0;
uint32_t look_version() {
    if (skins_on()) {   // the smaller pictures depend on the palette's brightness: a cart that sets its colours remakes them
        const uint8_t* pal = ec_palette_rgba();
        uint32_t h = 2166136261u;
        for (int i = 0; i < 64; ++i) { h ^= pal[i]; h *= 16777619u; }
        if (h != g_pal_sig) { g_pal_sig = h; ++g_look_ver; }
    }
    return g_look_ver;
}
void want_skin() { if (!g_skin_wanted) { g_skin_wanted = true; ++g_look_ver; } }
void unwant_skin() { g_skin_wanted = false; }

// ------------------------------------------------------------------ the cells
// An endless world's places are counted from home (console_vox_gpu.hpp): while a shader's pixels are worked out the ints of its call say how.
namespace {
int g_end[kEndInts];
bool g_end_set = false;
}  // namespace
int g_test_ready_cap = 0;
int g_far_near = kFarNear;   // the near view of a world with a far map, in blocks (far_set_near)
void window_home(int64_t* hx, int64_t* hz) {
    const State& S = state();
    *hx = (fl_shr(S.cx, 12) - 8) * 16;   // 4,096 to a piece in 1/256 block
    *hz = (fl_shr(S.cz, 12) - 8) * 16;
}
void end_frame(int* out) {
    const State& S = state();
    for (int i = 0; i < kEndInts; ++i) out[i] = 0;
    if (!S.cells || !S.endless) return;
    int64_t hx, hz;
    window_home(&hx, &hz);
    out[0] = int(hx & 255); out[1] = int(hz & 255);
    out[2] = int(int32_t(uint32_t(uint64_t(hx)))); out[3] = int(int32_t(uint32_t(uint64_t(hz))));
    int64_t u = 0;
    out[4] = int(std::min<int64_t>(ready_radius(&u), 128));
    if (g_test_ready_cap != 0) out[4] = std::min(out[4], std::max(g_test_ready_cap, 0));   // (-1: none ready)
    out[5] = int(fl_shr(S.cx, 8) - hx); out[6] = int(fl_shr(S.cz, 8) - hz);
    if (far_active()) out[7] = (std::min(std::max(far_ok_cells() + 1, 0), 255)) | (g_far_near << 8) | (int((hx >> 8) & 3) << 16) | (int((hz >> 8) & 3) << 18);   // + home's bits 8 and 9: the far map's slot is the cell number mod 256, 1,024 blocks
}
void end_limit(int* out, int64_t cam_x, int64_t cam_z, uint32_t gen) {
    const State& S = state();
    if (!S.cells || !S.endless) return;
    out[4] = int(std::min<int64_t>(std::min<int64_t>(out[4], ready_radius_at(cam_x, cam_z, gen)), 128));
}
void set_frame(const int* ints) {
    if (ints) { std::memcpy(g_end, ints, sizeof g_end); g_end_set = true; }
    else g_end_set = false;
}
namespace {
// what the walks read: the call's own ints, or the live camera's (a test that calls the walk by itself)
int g_end_live[kEndInts];
const int* const kEndOfCall = &g_end[0];
const int* const kEndOfCamera = &g_end_live[0];
inline const int* end_now() {
    if (!g_end_set) end_frame(g_end_live);
    return g_end_set ? kEndOfCall : kEndOfCamera;
}
}  // namespace
int64_t column_top(int64_t x, int64_t z) {
    const State& S = state();
    if (!S.cells) return -1;
    if (S.endless) {
        const int* E = end_now();
        x = (x + E[0]) & 255;
        z = (z + E[1]) & 255;
    } else if (x < 0 || z < 0 || x >= S.sx || z >= S.sz) return -1;   // the map's rows past the world are never sent to a chip
    heights_sync();
    const uint8_t* m = heights_data();
    return m ? int64_t(m[(size_t(x) * kMapW + size_t(z)) * 4]) - 1 : -1;
}
int run_bits(int64_t x, int64_t y, int64_t z) {
    const State& S = state();
    if (!S.cells) return 8;
    if (S.endless) { const int* E = end_now(); x = (x + E[0]) & 255; z = (z + E[1]) & 255; }
    else if (x < 0 || z < 0 || x >= S.sx || z >= S.sz) return 8;
    const uint8_t* t = &g_map[(size_t(kFlowRow0 + x) * kMapW + size_t(z)) * 4];
    int a = t[0] | t[1] << 8;
    if ((a & 32831) != (32768 | int(y))) { a = t[2] | t[3] << 8; if ((a & 32831) != (32768 | int(y))) return 8; }
    return (((a >> 6) & 7) + 1) | ((a >> 9) & 15) << 4;
}
int column_over(int64_t x, int64_t z) {
    const State& S = state();
    if (!S.cells) return 255;
    if (S.endless) { const int* E = end_now(); x = (x + E[0]) & 255; z = (z + E[1]) & 255; }
    else { x = x < 0 ? 0 : x > 255 ? 255 : x; z = z < 0 ? 0 : z > 255 ? 255 : z; }
    heights_sync();
    return heights_data()[(size_t(x) * kMapW + size_t(z)) * 4 + 2];
}
int64_t home_low(int which) {
    const State& S = state();
    if (!S.cells || !S.endless) return 0;
    return end_now()[which == 0 ? 2 : 3];
}
int cell_raw(int64_t x, int64_t y, int64_t z) {
    const State& S = state();
    if (!S.cells || y < 0) return 0;
    if (S.endless) {
        const int* E = end_now();
        if (g_vox_knob[6] & 4) { if (x < 0 || z < 0 || x >= 256 || z >= 256) return 0; }   // the control: a wall, not a wrap
        else { x = (x + E[0]) & 255; z = (z + E[1]) & 255; }
    } else if (x < 0 || z < 0 || x >= S.sx || z >= S.sz) return 0;
    if (y >= S.sy) return 0x87;
    return S.cells[(x * S.sz + z) * S.sy + y];
}
// the byte of a cell for the light: a cross block is air to the light and its light is in xl (the GLSL's e_vox_fix)
int cell_lraw(int64_t x, int64_t y, int64_t z) {
    const int r = cell_raw(x, y, z);
    const State& S = state();
    if (r > 0 && r < 128 && S.xl_on && S.blk[r].open) {
        if (S.endless && !(g_vox_knob[6] & 4)) { const int* E = end_now(); x = (x + E[0]) & 255; z = (z + E[1]) & 255; }
        return S.xl[(x * S.sz + z) * S.sy + y] | 0x80;
    }
    return r;
}
int cell_id(int64_t x, int64_t y, int64_t z) {
    const int r = cell_raw(x, y, z);
    return (r & 0x80) ? 0 : r;
}

// ------------------------------------------------------------------ the map of heights (plan_GPU_SHADERS 7.3 A)
// 256 x 320 texels of 4 bytes (r g b a). Texel (z, x) is column (x, z); texel (gz, 256 + gx) is the group of 4 x 4 columns. See heights_sync().
uint8_t g_map[kMapW * kMapH * 4];
uint32_t g_map_seg[kMapH][16];   // the same for every 16 texels of a row (a piece of the window is 16 rows of 16 texels): see map_touch
uint32_t g_map_stamp[kMapH];   // the stamp of the last sync that changed a texel of the row (in the stamps of g_row_stamp)
namespace {
uint32_t g_hs_seen = 0;        // cell rows with a stamp above this are not worked in yet
int g_top = 0;
const uint8_t* g_hs_cells = nullptr;
uint8_t g_boxed[kMapW * kMapW];   // how many cells of each column hold a shape made of boxes (while S.boxes_on)
int g_boxed_sum = 0;
uint8_t g_cleared[kMapW * kMapW];   // the same for clear blocks (glass, ice), while S.clear_on
int g_cleared_sum = 0;
int g_cleared_piece[(kMapW / 16) * (kMapW / 16)];   // ... and their sums over the pieces of 16 x 16 columns: the in-view test is asked in every picture and must not read 65,536 columns for it
int g_hs_sx = 0, g_hs_sy = 0, g_hs_sz = 0;

// one column's four bytes, from its cells alone (not from `cover`, which is stale while the light is not made). The fourth: 1 + the highest block that is not a liquid,
// the top of the column for a walk that starts in liquid (it passes liquid, so the water over the ground is nothing to it: vox_see's pass under water, see_glsl).
void column_bytes(const uint8_t* c, int sy, uint8_t out[4]) {
    int h = 0;
    for (int y = sy - 1; y >= 0; --y)
        if (c[y] != 0 && !(c[y] & 0x80)) { h = y + 1; break; }
    int d = h;
    while (d > 0 && (c[d - 1] == 0 || (c[d - 1] & 0x80) || liquid_id(c[d - 1]))) --d;
    int bg = h, bk = 255, best = 0;
    for (int y = 0; y < h;) {
        if (c[y] == 0 || (c[y] & 0x80)) {
            int e = y;
            while (e < h && (c[e] == 0 || (c[e] & 0x80))) ++e;
            if (e - y > best) { best = e - y; bg = y; bk = e; }   // the lowest of equal runs: only a longer one replaces it
            y = e;
        } else ++y;
    }
    out[0] = uint8_t(h); out[1] = uint8_t(bg); out[2] = uint8_t(bk); out[3] = uint8_t(d);
}
}  // namespace

void heights_reset() {
    sun_reset();
    for (int i = 0; i < kMapW * kMapH; ++i) { g_map[i * 4] = 0; g_map[i * 4 + 1] = 0; g_map[i * 4 + 2] = 255; g_map[i * 4 + 3] = 0; }
    flow_draw_all();
    for (uint32_t& s : g_map_stamp) s = g_stamp;
    for (auto& r : g_map_seg) for (uint32_t& s : r) s = g_stamp;
    g_hs_seen = 0;
    std::memset(g_boxed, 0, sizeof g_boxed);
    g_boxed_sum = 0;
    std::memset(g_cleared, 0, sizeof g_cleared);
    g_cleared_sum = 0;
    std::memset(g_cleared_piece, 0, sizeof g_cleared_piece);
    g_hs_cells = nullptr;
    g_top = 0;
    g_heights_dirty = true;
}

void heights_kinds_changed() { g_hs_seen = 0; g_heights_dirty = true; }   // a block became a liquid or stopped being one: the fourth byte of every column again

void heights_sync() {
    State& S = mut();
    if (!S.cells) {
        if (g_hs_cells) heights_reset();
        g_heights_dirty = false;
        g_top = 0;
        return;
    }
    if (!g_heights_dirty && g_hs_cells == S.cells && g_hs_sx == S.sx && g_hs_sy == S.sy && g_hs_sz == S.sz) return;
    const int sx = S.sx, sy = S.sy, sz = S.sz;
    if (g_hs_cells != S.cells || g_hs_sx != sx || g_hs_sy != sy || g_hs_sz != sz) {   // another world: all of it again
        heights_reset();
        g_hs_cells = S.cells; g_hs_sx = sx; g_hs_sy = sy; g_hs_sz = sz;
    }
    const uint32_t mark = g_stamp;
    const int64_t ncols = int64_t(sx) * sz, n = ncols * sy;
    const int rows = int((n + kVoxRow - 1) / kVoxRow);
    uint8_t gdirty[64 * 64];
    std::memset(gdirty, 0, sizeof gdirty);
    bool any = false;
    int64_t last = -1;
    for (int r = 0; r < rows; ++r) {
        if (g_row_stamp[r] <= g_hs_seen) continue;
        int64_t c0 = (int64_t(r) * kVoxRow) / sy, c1 = ((int64_t(r) + 1) * kVoxRow - 1) / sy;
        if (c1 >= ncols) c1 = ncols - 1;
        if (c0 <= last) c0 = last + 1;
        for (int64_t col = c0; col <= c1; ++col) {
            const int x = int(col / sz), z = int(col % sz);
            uint8_t b[4];
            column_bytes(S.cells + col * sy, sy, b);
            sun_column(x, z, S.cells + col * sy, sy);
            if (S.boxes_on || S.clear_on) {
                int k = 0, kc = 0;
                for (const uint8_t* c = S.cells + col * sy, *e = c + sy; c < e; ++c) {
                    if ((*c & 0x80) || *c == 0) continue;
                    if ((S.blk[*c].flags & (kFlagMask ^ 255)) != 0) { k += flags_boxes(S.blk[*c].flags) || flow_run_id(*c); kc += S.blk[*c].clear; } else k += flow_run_id(*c);
                }
                uint8_t& n = g_boxed[size_t(x) * kMapW + z], &nc = g_cleared[size_t(x) * kMapW + z];
                g_boxed_sum += k - n; g_cleared_sum += kc - nc;
                g_cleared_piece[(x >> 4) * (kMapW / 16) + (z >> 4)] += kc - nc;
                n = uint8_t(k); nc = uint8_t(kc);
            }
            uint8_t* t = &g_map[(size_t(x) * kMapW + z) * 4];
            if (t[0] != b[0] || t[1] != b[1] || t[2] != b[2] || t[3] != b[3]) {
                t[0] = b[0]; t[1] = b[1]; t[2] = b[2]; t[3] = b[3];
                g_map_stamp[x] = g_map_seg[x][z >> 4] = mark;
                gdirty[(x >> 2) * 64 + (z >> 2)] = 1;
                any = true;
            }
        }
        last = c1;
    }
    for (int gx = 0; gx < 64; ++gx)
        for (int gz = 0; gz < 64; ++gz) {
            if (!gdirty[gx * 64 + gz]) continue;
            int r = 0, g = 0, k = 255, d = 0;
            for (int dx = 0; dx < 4; ++dx)
                for (int dz = 0; dz < 4; ++dz) {
                    const uint8_t* t = &g_map[(size_t(gx * 4 + dx) * kMapW + gz * 4 + dz) * 4];
                    r = std::max<int>(r, t[0]); g = std::max<int>(g, t[1]); k = std::min<int>(k, t[2]); d = std::max<int>(d, t[3]);
                }
            uint8_t* t = &g_map[(size_t(256 + gx) * kMapW + gz) * 4];
            if (t[0] != r || t[1] != g || t[2] != k || t[3] != d) { t[0] = uint8_t(r); t[1] = uint8_t(g); t[2] = uint8_t(k); t[3] = uint8_t(d); g_map_stamp[256 + gx] = g_map_seg[256 + gx][gz >> 4] = mark; }
        }
    if (any || g_top == 0) {
        int top = 0;
        for (int gx = 0; gx < 64; ++gx)
            for (int gz = 0; gz < 64; ++gz) top = std::max<int>(top, g_map[(size_t(256 + gx) * kMapW + gz) * 4]);
        g_top = top;
    }
    g_hs_seen = g_stamp;   // touches from here on get a stamp above it
    ++g_stamp;
    g_heights_dirty = false;
    g_world_moved = false;
}
const uint8_t* heights_data() { heights_sync(); return &g_map[0]; }
uint32_t heights_row_stamp(int row) { return row >= 0 && row < kMapH ? g_map_stamp[row] : 0; }

int world_top() {
    heights_sync();
    return g_top;
}
int box_cells() { heights_sync(); return g_boxed_sum; }
int clear_cells() { heights_sync(); return g_cleared_sum; }
// Is a shaped cell where the camera could see it (a piece of 16 x 16 columns that holds one, as a ball, against the four sides of the picture and the reach of the shaders)?
// `clear`: the same for the cells of glass and ice.
bool boxes_in_view(bool clear) {
    if ((clear ? clear_cells() : box_cells()) == 0) return false;
    const State& S = state();
    const uint8_t* const cnt = clear ? g_cleared : g_boxed;
    if (S.endless && !clear) return true;
    float c[kCamValues];
    camera(c);
    if (!clear && c[23] > 0.5f) return true;
    if (S.endless) {   // glass and ice in the window of an endless world: the pieces of 16 x 16 columns that hold some, as above, at the place the window has them (a column is (x + home's offset) & 255; the nearest of the window's turns round)
        const int* E = end_now();
        const float z = 2.0f / c[12], ax = 80.0f * z, ay = 72.0f * z, nx = std::sqrt(1.0f + ax * ax), ny = std::sqrt(1.0f + ay * ay);
        for (int px = 0; px < kMapW; px += 16)
            for (int pz = 0; pz < kMapW; pz += 16) {
                if (!g_cleared_piece[(px >> 4) * (kMapW / 16) + (pz >> 4)]) continue;
                float rx = float(((px - E[0]) & 255) + 8) - c[0], rz = float(((pz - E[1]) & 255) + 8) - c[2];
                rx -= 256.0f * std::floor((rx + 128.0f) * (1.0f / 256.0f)); rz -= 256.0f * std::floor((rz + 128.0f) * (1.0f / 256.0f));
                const float r[3] = {rx, float(S.sy) * 0.5f - c[1], rz}, ball = std::sqrt(128.0f + float(S.sy) * float(S.sy) * 0.25f);
                const float f = r[0] * c[3] + r[1] * c[4] + r[2] * c[5], a = r[0] * c[6] + r[1] * c[7] + r[2] * c[8], b = r[0] * c[9] + r[1] * c[10] + r[2] * c[11];
                if (f > -ball && std::fabs(a) - f * ax < ball * nx && std::fabs(b) - f * ay < ball * ny) return true;
            }
        return false;
    }
    const float z = 2.0f / c[12], ax = 80.0f * z, ay = 72.0f * z, nx = std::sqrt(1.0f + ax * ax), ny = std::sqrt(1.0f + ay * ay);
    for (int px = 0; px < S.sx; px += 16)
        for (int pz = 0; pz < S.sz; pz += 16) {
            int n = clear ? g_cleared_piece[(px >> 4) * (kMapW / 16) + (pz >> 4)] : 0;
            if (!clear)
                for (int x = px; x < std::min(px + 16, S.sx) && !n; ++x)
                    for (int zz = pz; zz < std::min(pz + 16, S.sz) && !n; ++zz) n += cnt[size_t(x) * kMapW + zz];
            if (!n) continue;
            const float r[3] = {float(px) + 8.0f - c[0], float(S.sy) * 0.5f - c[1], float(pz) + 8.0f - c[2]}, ball = std::sqrt(128.0f + float(S.sy) * float(S.sy) * 0.25f);
            const float f = r[0] * c[3] + r[1] * c[4] + r[2] * c[5], a = r[0] * c[6] + r[1] * c[7] + r[2] * c[8], b = r[0] * c[9] + r[1] * c[10] + r[2] * c[11];
            if (f > -ball && std::fabs(a) - f * ax < ball * nx && std::fabs(b) - f * ay < ball * ny) return true;
        }
    return false;
}

// ------------------------------------------------------------------ looks
namespace {
// the texture a face of block `id` shows, or 255 (a block that was never set up, a face without a texture or one that was never made)
int tex_of(int id, int side) {
    const State& S = state();
    if (id < 1 || id >= kBlocks) return 255;
    const Block& B = S.blk[id];
    const int ti = side == 0 ? B.top : B.side;
    return (B.set && ti != kNoTex && ti < kTextures && S.texset[ti]) ? ti : 255;
}
inline float fract_f(float v) { return v - std::floor(v); }
// the texel, 0 to 7, at a place 0 to 1 of a picture. Held before the cast: what a cast makes of a huge number (a ray that runs along a face) is the processor's choice.
inline int texel_of(float u) { return int(std::min(std::max(0.0f, u * 8.0f), 7.0f)); }
}  // namespace

int block_flags(int id) {
    const State& S = state();
    if (id < 1 || id >= kBlocks || !S.blk[id].set) return 0;
    const int f = S.blk[id].flags;
    return (f & 15) | (flags_cross(f) ? kKindCross : 0) | (((f >> kFlagShapeShift) & 63) == 2 || (flags_slide(f) && flags_glowtex(f)) ? kKindLoose : 0) | (flags_boxes(f) || flow_run_id(id) ? kKindBoxes : 0) | (flags_clear(f) ? kKindClear : 0) | (flags_glowtex(f) ? kKindGlowTex : 0);
}
bool near_face(float t, float dx, float dy, float dz, int side) {
    if (side == kSideCross) return t < 9.0f;   // a cross has no face to be seen at an angle: its pictures are drawn within 9 blocks
    const float l2 = dx * dx + dy * dy + dz * dz;
    const float ax = std::fabs(side == 1 ? dx : (side == 2 ? dz : dy));
    return t * l2 < 9.0f * ax;
}
int paint(int id, int side, float u, float v, bool near) {
    const int ti = tex_of(id, side);
    if (ti >= kTextures) return 6;
    if (!near) return state().texmain[ti];
    const int uu = texel_of(u), vv = texel_of(v);
    const int t = state().tex[ti][vv * 8 + uu];
    return t == 255 ? state().texmain[ti] : t;
}
int paint_main(int id, int side) {
    const int ti = tex_of(id, side);
    return ti >= kTextures ? 6 : state().texmain[ti];
}

// ---- the smaller pictures of a texture (vox_skin) ----
// Built things (bricks, boards, glass, crates) live by their lines: the frame of a pane, the joints of a wall. Sizes 8, 4, 2, 1 along u and along v, each with each: a sheet of 15 x 15 texels in rows of 16
// (size s starts at 16 - 2 s). The cells of size 4 and 2 lie half a cell before the block's edge, so the last and the first texel, the two sides of one joint, fall into one cell and a frame is as wide in
// size 4 as in size 8. A row (or, between two such rows, a column) of one colour that is not the picture's own is a line: it wins its cell, in at most half of the cells, spread evenly, and its difference in
// light is lowered by as much as the cell is wider than the line. Every other cell has the colour most of its texels have (a tie goes to the colour that is rarer in the whole picture).
// A byte: bits 0..3 the colour, bits 4..7 the light, (8 + (n & 7)) << (n >> 3) sixteenths (n 8 is 1.0, 0.5 to 1.875); 255 a cell that is a hole. Whole numbers: the same on both sides.
inline float skin_light(int n) { return float((8 + (n & 7)) << (n >> 3)) * 0.0625f; }
inline int skin_byte(int colour, float want) {
    int k = 0;
    for (int q = 1; q < 16; ++q) if (std::fabs(skin_light(q) - want) < std::fabs(skin_light(k) - want)) k = q;
    return colour == 15 && k == 15 ? 239 : colour | (k << 4);   // (255 is a hole)
}
namespace {
constexpr int kClear = 16;   // the colour of a hole
// which cells of a picture `size` wide show the lines at the texels `at` (bits 0..7): all cells that hold one, but at most half of them, those with the most lines and the widest apart
int line_cells(int at, int size) {
    if (size == 8 || size == 1 || at == 0) return size == 8 ? at : 0;
    int held[4] = {}, n = 0;
    for (int i = 0; i < 8; ++i) if (at >> i & 1) ++held[((i + 4 / size) & 7) * size / 8];
    for (int c = 0; c < size; ++c) n += held[c] > 0;
    if (size == 2 && n == 2) return 0;   // courses: both halves of the block hold a joint, and one of them as a line would make a wall of stripes a block high. They melt into the wall's light
    n = std::min(n, size / 2);
    int best = 0, bestv = -1;
    for (int m = 1; m < 1 << size; ++m) {
        int k = 0, v = 0;
        for (int c = 0; c < size; ++c) if (m >> c & 1) { ++k; v += held[c] * 4 - 100 * (held[c] == 0); if (size > 2 && (m >> ((c + 1) % size) & 1)) v -= 9; }
        if (k == n && v > bestv) { bestv = v; best = m; }
    }
    return best;
}
inline int bits_of(int m) { int n = 0; for (; m; m &= m - 1) ++n; return n; }
}  // namespace
static uint8_t g_skin[kTextures][256];
static uint32_t g_skin_ver = 0;
const uint8_t* skins() {
    const uint32_t ver = look_version();
    if (g_skin_ver != ver) {
        const State& S = state();
        const uint8_t* pal = ec_palette_rgba();
        for (int t = 0; t < kTextures; ++t) {
            std::memset(g_skin[t], 0, 256);
            if (!S.texset[t]) continue;
            int lum[17], f[64], n[17] = {};
            for (int c = 0; c < 16; ++c) lum[c] = 77 * pal[c * 4] + 150 * pal[c * 4 + 1] + 29 * pal[c * 4 + 2] + 256;
            lum[kClear] = lum[S.texmain[t]] * 3 / 4;   // (a hole far away is shown as the main colour, darker)
            for (int i = 0; i < 64; ++i) { f[i] = S.tex[t][i] < 16 ? S.tex[t][i] : kClear; ++n[f[i]]; }
            float mean = 0.0f; for (int i = 0; i < 64; ++i) mean += float(lum[f[i]]) * 0.015625f;
            // the rows of one colour, and the picture's own colour: the most frequent outside of them
            int same[8], own[17] = {}, field = 0;
            for (int y = 0; y < 8; ++y) { same[y] = f[y * 8]; for (int x = 1; x < 8; ++x) if (f[y * 8 + x] != same[y]) same[y] = -1; if (same[y] < 0) for (int x = 0; x < 8; ++x) ++own[f[y * 8 + x]]; }
            for (int c = 0; c < 17; ++c) if (own[c] > own[field] || (own[c] == own[field] && n[c] > n[field])) field = c;
            int rows = 0, course[8] = {}, joints[8] = {};   // the lines along u; the height of the course a row is in, and the columns of one colour in it
            for (int y = 0; y < 8; ++y) if (same[y] >= 0 && same[y] != field && same[y] != kClear) rows |= 1 << y;
            for (int y = 0; y < 8; ++y) {
                if (rows >> y & 1) continue;
                int a = y, b = y;
                while (a > 0 && !(rows >> (a - 1) & 1)) --a;
                while (b < 7 && !(rows >> (b + 1) & 1)) ++b;
                course[y] = b - a + 1;
                for (int x = 0; x < 8 && course[y] > 1; ++x) {
                    bool line = f[a * 8 + x] != field && f[a * 8 + x] != kClear;
                    for (int k = a; k <= b; ++k) line = line && f[k * 8 + x] == f[a * 8 + x];
                    if (line) joints[y] |= 1 << x;
                }
                if (bits_of(joints[y]) > 5) joints[y] = 0;
            }
            auto soft = [](int lines, int cells, int size) { return (0.1f + 0.9f * std::min(float(lines * size) / float(cells * 8), 1.0f)) * (size == 2 ? 0.8f : 1.0f); };
            for (int h = 8; h; h >>= 1) for (int w = 8; w; w >>= 1) {
                const int rc = line_cells(rows, h), ch = 8 / h, cw = 8 / w, oy = h == 8 || h == 1 ? 0 : ch / 2, ox = w == 8 || w == 1 ? 0 : cw / 2;
                for (int y = 0; y < h; ++y) {
                    int line = -1, row = -1;   // the line this row of cells shows; else the row of texels that speaks for it (the one in the highest course)
                    for (int k = 0; k < ch; ++k) {
                        const int yy = (y * ch - oy + k) & 7;
                        if (rows >> yy & 1) line = yy; else if (row < 0 || course[yy] > course[row]) row = yy;
                    }
                    const bool is_line = rc >> y & 1 && line >= 0;
                    if (!is_line && row < 0) for (int yy = 0; yy < 8; ++yy) if (!(rows >> yy & 1) && (row < 0 || course[yy] > course[row])) row = yy;
                    const int jt = is_line || row < 0 || (w == 2 && course[row] < 6) ? 0 : joints[row], jc = line_cells(jt, w);   // (in size 2 only a frame's uprights are left, not the short joints between two courses)
                    const bool melt_rows = h == 2 && rc == 0 && rows != 0, melt_cols = w == 2 && jc == 0 && jt != 0;   // lines too many to show: they are in the cell's light, not in its colour
                    for (int x = 0; x < w; ++x) {
                        int c = field; float want = 0.0f;
                        if (is_line) { c = same[line]; want = mean + (float(lum[c]) - mean) * soft(bits_of(rows), bits_of(rc), h); }
                        else if (jc >> x & 1) {
                            for (int k = 0; k < cw; ++k) { const int xx = (x * cw - ox + k) & 7; if (jt >> xx & 1) c = f[row * 8 + xx]; }
                            want = mean + (float(lum[c]) - mean) * soft(bits_of(jt), bits_of(jc), w);
                        } else {
                            int v[17] = {}, sum = 0, m = 0, best = -1, msum = 0, mm = 0;
                            for (int k = 0; k < ch; ++k) for (int q = 0; q < cw; ++q) {
                                const int yy = (y * ch - oy + k) & 7, xx = (x * cw - ox + q) & 7, a = f[yy * 8 + xx];
                                if ((h > 1 && rows >> yy & 1) || (w > 1 && joints[yy] >> xx & 1)) {   // (a line that is not shown here; in the last size all texels are counted together)
                                    if ((melt_rows && (rows >> yy & 1)) || (melt_cols && (jt >> xx & 1))) { msum += lum[a]; ++mm; }
                                    continue;
                                }
                                ++v[a]; sum += lum[a]; ++m;
                            }
                            for (int a = 0; a < 17; ++a) if (v[a] && (best < 0 || v[a] > v[best] || (v[a] == v[best] && (n[a] < n[best]) == (m == cw * ch)))) best = a;   // (beside a line half a cell speaks for the whole: a speck does not win it)
                            if (best >= 0) c = best;
                            const float cell = m + mm > 0 ? float(sum + msum) / float(m + mm) : float(lum[c]);
                            want = w * h == 64 ? float(lum[c]) : float(lum[c]) + (cell - float(lum[c])) * 0.6f;
                        }
                        g_skin[t][(16 - 2 * h + y) * 16 + 16 - 2 * w + x] = uint8_t(c == kClear ? 255 : skin_byte(c, w * h == 64 ? 1.0f : want / float(lum[c])));
                    }
                }
            }
        }
        g_skin_ver = ver;
    }
    return &g_skin[0][0];
}
// the texel of a built thing's picture at place `bu`, `bv` (the block's, along u and v), 255 where it is a hole: the walk's rule for the frame of a pane and vox_skin's picture are this one. ku, kv: how many of
// the least width a texel has (skin_wide). Size 8 below 1, size 4 to 3 (some six pixels a block), size 2 to 5.7, then size 2 over two blocks (every second joint) to 11, then the mean.
inline int skin_size(float k) { int32_t b; std::memcpy(&b, &k, 4); return std::max((b >> 23) - 126, 0); }   // 0 below 1, 1 from 1, 2 from 2, 3 from 4 ..: the number's own power of two; 0 for a negative one, as the GLSL's shift of a signed word gives
void skin_wide(int side, const float* d, float far, float focal, float calm, int x, int y, int z, float* ku, float* kv) {   // (the GLSL's e_vox_wide)
    const bool cross = side == kSideCross;   // a cross has no face to be seen at an angle
    const float ax = cross ? 1.0f : std::fabs(d[0]), ay = cross ? 1.0f : std::fabs(d[1]), az = cross ? 1.0f : std::fabs(d[2]);
    const float c = std::max(side == 1 ? ax : (side == 2 ? az : ay), 0.0001f), wu = side == 1 ? az : ax, wv = side == 1 || side == 2 ? ay : az;
    const float k = far * 16.0f / focal * calm * (0.8f + float(int((uint32_t(x) * 7u ^ uint32_t(y) * 5u ^ uint32_t(z) * 13u) & 15u)) * 0.025f) / c;
    *ku = std::max(wu, c) * k; *kv = std::max(wv, c) * k;
}
int built_texel(int ti, int bu, int bv, int uu, int vv, float ku, float kv) {
    auto cell = [](int block, int q, float k, int* size) {
        int l = skin_size(std::max(k, k * 1.5f - 0.5f)); l = std::min(l - (l > 1), 4);
        const int z = l - (l > 2);   // the size of the picture: 8 >> z texels
        *size = 16 - (16 >> z);
        return ((((block & 1) * 8 + q + ((1 << l) >> 1)) & 15) >> l) & ((8 >> z) - 1);
    };
    int su, sv; const int cu = cell(bu, uu, ku, &su), cv = cell(bv, vv, kv, &sv);
    return skins()[size_t(ti) * 256 + size_t((sv + cv) * 16 + su + cu)];
}

// Loose stuff (turf, loam, sand, leaves) has no lines to keep: what makes it look like itself is the SHARE of each colour. Its texels are therefore never counted together. One texel stands for a square
// of 2, 4, 8 .. texels, up to 32 blocks: the one in its corner (so a spot that is cut in four when one comes nearer stays where it was), and every block shows the picture shifted by a hash of its place,
// so the specks of a field have the shares of the picture at every distance. Four sheets of 8 x 8 for each texture: the picture itself, then the same with less and less difference in light.
constexpr float kLooseCalm[4] = {1.0f, 0.8f, 0.5f, 0.3f};
static uint8_t g_loose[kTextures][256];
static uint32_t g_loose_ver = 0;
const uint8_t* loose_skins() {
    const uint32_t ver = look_version();
    if (g_loose_ver != ver) {
        const State& S = state();
        const uint8_t* pal = ec_palette_rgba();
        int lum[16];
        for (int c = 0; c < 16; ++c) lum[c] = 77 * pal[c * 4] + 150 * pal[c * 4 + 1] + 29 * pal[c * 4 + 2] + 256;
        bool cross[kTextures] = {};
        for (int id = 1; id < kBlocks; ++id) if (S.blk[id].set && flags_cross(S.blk[id].flags) && tex_of(id, 1) < kTextures) cross[tex_of(id, 1)] = true;
        for (int t = 0; t < kTextures; ++t) {
            std::memset(g_loose[t], 0, 256);
            if (!S.texset[t]) continue;
            int f[64]; float mean = 0.0f;
            for (int i = 0; i < 64; ++i) {
                f[i] = S.tex[t][i];
                if (f[i] >= 16) {   // a hole: the main colour; in a plant (a cross) the colour that is most frequent in the rows near it, so that far away it keeps its leaves over its root
                    int near[16] = {}; f[i] = S.texmain[t];
                    if (cross[t]) for (int j = 0; j < 64; ++j) { const int c = S.tex[t][j], dy = (i >> 3) - (j >> 3); if (c < 16 && dy * dy <= 4 && ++near[c] > near[f[i]]) f[i] = c; }
                }
                mean += float(lum[f[i]]) * 0.015625f;
            }
            int n[16] = {}, second = -1;   // the picture's second colour, if it is as light as the picture or lighter: far away some of the main colour's texels take its hue (their light stays)
            for (int i = 0; i < 64; ++i) ++n[f[i]];
            for (int c = 0; c < 16; ++c) if (n[c] && c != S.texmain[t] && float(lum[c]) >= mean && (second < 0 || n[c] > n[second])) second = c;
            for (int q = 0; q < 4; ++q) for (int i = 0; i < 64; ++i) {
                static const float grain[2][4] = {{0.9375f, 1.0f, 0.9375f, 1.0f}, {0.875f, 0.9375f, 1.0f, 1.125f}};
                static const int dapple[4] = {0, 2, 3, 3};   // of 32 texels
                int c = f[i];
                float light = mean + (float(lum[c]) - mean) * kLooseCalm[q];
                if (n[c] <= 6 && (q == 3 || (q == 2 && float(lum[c]) < mean * 0.6f))) c = S.texmain[t];   // farther away a rare speck is only a darker spot of the main colour, then the light ones too
                else if (c == S.texmain[t]) {
                    light *= grain[q > 0][((i * 2654435 + 77) >> 9) & 3];
                    if (second >= 0 && n[second] < 12 && ((i * 13 + (i >> 3) * 7) & 31) < dapple[q]) c = second;
                }
                const float want = light / float(lum[c]);
                g_loose[t][q * 64 + i] = uint8_t(skin_byte(c, want));
            }
        }
        g_loose_ver = ver;
    }
    return &g_loose[0][0];
}
inline uint32_t skin_hash(int x, int y, int z) { uint32_t r = uint32_t(x) * 73856093u ^ uint32_t(y) * 19349663u ^ uint32_t(z) * 83492791u; r = (r ^ (r >> 13)) * 625341585u; return r >> 16; }
// Large soft patches, so that a field is not one colour from end to end: 128 x 128 blocks of smooth noise (waves of 8 blocks, whole numbers only; it repeats without a seam). On top of a block it is read by
// x and z, on its sides by the height above all: layers.
const uint8_t* patches() {
    static uint8_t P[128 * 128];
    static const bool made = [] {
        auto corner = [](int a, int b) { const uint32_t h = skin_hash((a & 15) + 1000, 7, (b & 15) + 2000); return int(h & 255u); };
        static const int ease[8] = {0, 11, 40, 81, 128, 175, 216, 245};   // 3 t^2 - 2 t^3, of 256
        for (int z = 0; z < 128; ++z) for (int x = 0; x < 128; ++x) {
            const int a = x >> 3, b = z >> 3, fx = ease[x & 7], fz = ease[z & 7];
            P[z * 128 + x] = uint8_t(((corner(a, b) * (256 - fx) + corner(a + 1, b) * fx) * (256 - fz) + (corner(a, b + 1) * (256 - fx) + corner(a + 1, b + 1) * fx) * fz) >> 16);
        }
        return true;
    }();
    (void)made;
    return P;
}
int skin(int id, int side, int x, int y, int z, float u, float v, float far, const float* d, float focal, float calm, int frame) {
    const int ti = tex_of(id, side), kind = block_flags(id);
    if (ti >= kTextures) return 6 | 128;
    const bool cross = side == kSideCross, wall = side == 1 || side == 2, loose = cross || (kind & kKindLoose) != 0;
    float ku, kv; skin_wide(side, d, far, focal, calm, x, y, z, &ku, &kv);
    int uu = texel_of(u), vv = texel_of(v);
    if (side == 0 && flags_slide(state().blk[id].flags)) {   // the top picture slides toward a side by the clock, a texel every `slide` frames: the PLACE it is read at moves (block and texel), so at every
        const int q = flags_slide_side(state().blk[id].flags), go = frame / state().blk[id].slide, sl = q < 2 ? go : -go;   // distance the whole pattern of the ground moves as one piece (the size of a texel stays the place's own)
        int& at = (q & 1) != 0 ? uu : vv; int& block = (q & 1) != 0 ? x : z;
        const int p = at - sl; at = p & 7; block = int(uint32_t(block) + uint32_t(p >> 3));
    }
    // (built things have no patches, 128 is the middle: a tower whose rows of blocks differ in light is a tower of stripes; the sum wraps as the chip's does)
    const int patch = (loose ? patches()[wall ? ((y * 5) & 127) * 128 + ((int(uint32_t(x) + uint32_t(z)) >> 1) & 127) : (z & 127) * 128 + (x & 127)] : 128) << 8;
    if (loose) {
        int lu = skin_size(std::max(ku, ku * 2.0f - 1.0f)), lv = skin_size(std::max(kv, kv * 2.0f - 1.0f));   // (the spots of loose stuff are larger the farther they are, up to twice)
        const int lo = std::min(lu, lv), hi = std::min(std::max(lu, lv), 8), sheet = std::min((lo + (hi > 0 ? 2 : 0)) >> 1, cross || (kind & 4) != 0 ? 2 : 3);
        // a spot is at most four times as long as it is wide on the ground (seen flat it would be sixteen times and more, and every one would point at the horizon)
        lu = std::max(std::min(lu, 8) - (lu > lo + 1), hi - 3); lv = std::max(std::min(lv, 8) - (lv > lo + 1), hi - 3);
        if (sheet == 3) { lu = std::min(lu + 1, 8); lv = std::min(lv + 1, 8); }
        if (cross) lu = lv = std::min(lu, 2);   // (a plant keeps its four quarters: leaves above, root below)
        const int mu = (1 << lu) - 1, mv = (1 << lv) - 1;
        if (side == 1) z &= ~(mu >> 3); else x &= ~(mu >> 3);
        if (wall) y &= ~(mv >> 3); else z &= ~(mv >> 3);
        uint32_t r = skin_hash(x, y, z);
        if ((kind & 4) != 0 && hi == 0) r = 0;   // a picture with holes near by: the holes are the walk's, which does not shift
        const int su = int(r >> 4) & 7, sv = int(r >> 8) & 7;
        uu = cross ? (uu & ~mu) | (su & mu) : ((uu & ~mu) + su) & 7;   // (a plant stands where it stands: any texel of the spot, but never of the other side)
        vv = cross || wall ? (vv & ~mv) | (sv & mv) : ((vv & ~mv) + sv) & 7;
        return patch | loose_skins()[size_t(ti) * 256 + size_t(sheet) * 64 + size_t(vv * 8 + uu)];
    }
    const int b = built_texel(ti, side == 1 ? z : x, wall ? -y : z, uu, vv, ku, kv);
    return patch | (b == 255 ? state().texmain[ti] | 64 : b);   // (a hole that the walk did not go through: the main colour, darker)
}

void look_pack(uint8_t* out) {
    const State& S = state();
    std::memset(out, 0, size_t(kLookW) * kLookH);
    if (skins_on()) std::memcpy(out + size_t(496) * kLookW, patches(), 128 * 128);
    for (int t = 0; t < kTextures; ++t) {
        std::memcpy(out + size_t(t) * kLookW, S.tex[t], 64);
        if (skins_on()) { std::memcpy(out + size_t(176 + t) * kLookW, skins() + size_t(t) * 256, 256); std::memcpy(out + size_t(336 + t) * kLookW, loose_skins() + size_t(t) * 256, 256); }
        out[size_t(160) * kLookW + t] = S.texmain[t];
        out[size_t(165) * kLookW + t] = S.texset[t] ? 1 : 0;
        out[size_t(164) * kLookW + t] = S.texrows[t];
        out[size_t(166) * kLookW + t] = S.texcols[t];
    }
    for (int id = 0; id < kBlocks; ++id) {
        out[size_t(161) * kLookW + id] = uint8_t(tex_of(id, 1));
        out[size_t(162) * kLookW + id] = uint8_t(tex_of(id, 0));
        out[size_t(163) * kLookW + id] = uint8_t(block_flags(id));
        out[size_t(kLookFx) * kLookW + id] = uint8_t((flags_slide(S.blk[id].flags) ? 1 | flags_slide_side(S.blk[id].flags) << 1 : 0) | (flags_glowtex(S.blk[id].flags) ? 8 : 0) | (flags_clear(S.blk[id].flags) ? 16 | (flags_look(S.blk[id].flags) == kShapeClearIce ? 32 : 0) : 0));
        out[size_t(kLookSlide) * kLookW + id] = S.blk[id].slide;
        const Shape& sh = shape_of(S.blk[id].flags);
        for (int k = 0; k < 6 && sh.n; ++k) {
            const ShapeBox& b = sh.box[k / 3];
            out[size_t(kLookBoxes + k) * kLookW + id] = k / 3 < sh.n ? uint8_t(b.lo[k % 3] | (b.hi[k % 3] - 1) << 4) : 15;
        }
    }
}

// ------------------------------------------------------------------ the walk by heights
// The same text as the GLSL of the prelude (e_vox_go, e_vox_clear, e_vox_light3 in shader_glsl.cpp), operation for operation, in C++ float (this
// file is built with -ffp-contract=off). It reads the live map. Where the GLSL leaves a read outside the texture to the driver (returns 0), this has
// a test: the answers are the same, and a stranger's cart cannot make the console read outside its memory. One whole number is made from a float
// only through ifl(), which clamps (the GLSL's conversion of a huge number is undefined there).
namespace {
int g_oob_reads = 0;   // cell reads outside their column (a bug if ever not 0); see walk_oob_reads()
int64_t g_map_oob = 0;   // reads of the map outside its texture (no harm: zeros; the walk steps at most one column beyond its group)
int64_t g_turns = 0;   // turns of the three loops of the walks, see walk_turns()

inline int ifl(float v) {
    v = std::floor(v);
    if (!(v > -1.0e9f)) return -1000000000;
    if (v > 1.0e9f) return 1000000000;
    return int(v);
}
inline int cell_at(const State& S, int64_t n, int i) { return (i < 0 || i >= n) ? 0 : S.cells[i]; }

struct VH { int cx = 0, cy = 0, cz = 0, side = 0, id = 0; float t = 0, u = 0, v = 0; };   // id: the block | its flags << 8

struct WalkCtx {
    const State& S;
    int64_t padded;   // bytes of cells there are (whole rows)
    int vdx, vdy, vdz, vdt;
    const uint8_t* vh;   // u_vh: 4 bytes a texel
    bool endless = false;   // the window: places are counted from home, a column is (x + ofx) & 255, a group of 4 x 4 is ((x + ofx) >> 2) & 63; no walls
    int ofx = 0, ofz = 0, ready = 0, ebx = 0, ebz = 0;
    bool dry = false;   // the eye is in the cell of running liquid, over its surface
    // (test knob 6 leaves one wrap out, so a test can show that it notices: 1 the columns, 2 the groups of 4 x 4, 4 the cells the light and vox[] read)
    inline int colx(int x) const { return endless ? (g_vox_knob[6] & 1 ? x : (x + ofx) & 255) : x; }
    inline int colz(int z) const { return endless ? (g_vox_knob[6] & 1 ? z : (z + ofz) & 255) : z; }
    inline int grpx(int g) const { return endless ? (g_vox_knob[6] & 2 ? g : (g + (ofx >> 2)) & 63) : g; }
    inline int grpz(int g) const { return endless ? (g_vox_knob[6] & 2 ? g : (g + (ofz >> 2)) & 63) : g; }
    // where the ray leaves the square of the ready cells (eye - ready + 1 .. eye + ready, in each axis), with the walk's own reciprocals: the walks end there
    inline float square_exit(float fx, float fz, float qx, float qz, float ix, float iz) const {
        const float px = qx > 0.0f ? float(ebx + ready) : float(ebx - ready + 1), pz = qz > 0.0f ? float(ebz + ready) : float(ebz - ready + 1);
        return std::min((px - fx) * ix, (pz - fz) * iz) - 0.001f;   // (a little short of it: the first cell beyond the square is entered exactly there and must not be tried)
    }
    // A read outside the map (the walk may step one column beyond its group, and so beyond the map at the world's edge) gives zeros, as a GL texture read outside does
    inline const uint8_t* texh(int row, int col) const {
        static const uint8_t zero[4] = {0, 0, 0, 0};
        if (unsigned(row) >= unsigned(kMapH) || unsigned(col) >= unsigned(kMapW)) { ++g_map_oob; return zero; }
        return vh + (size_t(row) * kMapW + size_t(col)) * 4;
    }
    inline float top(int row, int col) const { return float(texh(row, col)[0]); }
};

// beyond 9 blocks a cross is its picture's box (the first and last row and column that hold a texel), solid: true when (row, col) is outside it
inline bool cross_far_clear(int ti, int row, int col) {
    const int rb = state().texrows[ti], cb = state().texcols[ti];
    return (rb & 128) == 0 || row < (rb & 7) || row > ((rb >> 3) & 7) || col < (cb & 7) || col > ((cb >> 3) & 7);
}

// what the map's rows say of running liquid in the cell y of a column (console_vox_flow.cpp make_col); 448, a whole block, where they say nothing: it falls, or its hollow is full
inline int run_word(const uint8_t* t, int y) {
    const int a = t[0] | t[1] << 8, b = t[2] | t[3] << 8;
    return (a & 32831) == (32768 | y) ? a : (b & 32831) == (32768 | y) ? b : 448;
}
inline int run_height(const uint8_t* t, int y) { return ((run_word(t, y) >> 6) & 7) + 1; }
// running liquid: a block cut off by its surface, which may lean the way it runs (the GLSL's e_vox_water, operation for operation)
bool water_cell(const WalkCtx& C, int id, int kind, int cx, int cy, int cz, float fx, float fy, float fz, float dx, float dy, float dz, float m, VH& h) {
    const int w = run_word(C.texh(kFlowRow0 + C.colx(cx), C.colz(cz)), cy);
    const float y = float(((w >> 6) & 7) + 1) * 0.125f, an = float(((w >> 9) & 15) - 1) * 0.7853982f, st = float((w >> 13) & 3) * 0.0625f;
    auto sg = [](float a) { a = std::floor(a * 2.0f + 0.5f); return a > 0.0f ? 1.0f : a < 0.0f ? -1.0f : 0.0f; };
    const float gx = st * sg(std::sin(an)), gz = st * sg(std::cos(an));
    const float o[3] = {fx - float(cx), fy - float(cy), fz - float(cz)}, d[3] = {dx, dy, dz};
    float a[3], e[3]; bool q[3];
    for (int i = 0; i < 3; ++i) { q[i] = d[i] >= 0.0f; const float v = 1.0f / (std::max(std::fabs(d[i]), 0.000001f) * (q[i] ? 1.0f : -1.0f)); a[i] = ((q[i] ? 0.0f : 1.0f) - o[i]) * v; e[i] = ((q[i] ? 1.0f : 0.0f) - o[i]) * v; }
    const float p = std::max(a[0], std::max(a[1], a[2])), l = std::min(e[0], std::min(e[1], e[2]));
    float n = std::max(p, 0.0f);
    const float rx = o[0] + dx * n, ry = o[1] + dy * n, rz = o[2] + dz * n;
    int s = 0;
    if (p >= 0.0f && ry <= y - (gx * (rx - 0.5f) + gz * (rz - 0.5f))) {
        s = p == a[0] ? 1 : (p == a[2] ? 2 : (q[1] ? 3 : 0));
        if (s == 1 || s == 2) {   // a step between two heights of the same water is its surface, not a wall
            const int nx = s == 1 ? cx + (q[0] ? -1 : 1) : cx, nz = s == 2 ? cz + (q[2] ? -1 : 1) : cz;
            if ((block_flags(cell_id(nx, cy, nz)) & 1) != 0) s = 0;
        }
    } else {
        const float u = dy + (gx * dx + gz * dz);
        if (u >= 0.0f) return false;
        n = (y - (gx * (o[0] - 0.5f) + gz * (o[2] - 0.5f)) - o[1]) / u;
        if (n < std::max(p, 0.0f) || n > l) return false;
    }
    if (n >= m) return false;
    const float hx = o[0] + dx * n, hy = o[1] + dy * n, hz = o[2] + dz * n;
    h.cx = cx; h.cy = cy; h.cz = cz; h.side = s; h.id = id | (kind << 8); h.t = n;
    h.u = std::min(std::max(s == 1 ? hz : hx, 0.0f), 0.999f); h.v = std::min(std::max(s == 1 || s == 2 ? 0.999f - hy : hz, 0.0f), 0.999f);
    return true;
}

// a block of boxes: the nearest box the ray enters (the GLSL's e_vox_box, operation for operation). A face at the border of the cell is a face like a cube's, one inside it says so (bit 16 of h.id).
bool box_cell(const WalkCtx& C, int id, int kind, int cx, int cy, int cz, float fx, float fy, float fz, float dx, float dy, float dz, float m, VH& h) {
    if ((kind & 1) != 0) return water_cell(C, id, kind, cx, cy, cz, fx, fy, fz, dx, dy, dz, m, h);
    const Shape& sh = shape_of(C.S.blk[id].flags);
    const float f[3] = {fx, fy, fz}, d[3] = {dx, dy, dz}; const int c[3] = {cx, cy, cz};
    float o[3], v[3]; bool q[3];
    for (int a = 0; a < 3; ++a) { o[a] = (f[a] - float(c[a])) * 16.0f; q[a] = d[a] >= 0.0f; v[a] = 0.0625f / (std::max(std::fabs(d[a]), 0.000001f) * (q[a] ? 1.0f : -1.0f)); }
    bool got = false;
    for (int k = 0; k < sh.n; ++k) {
        const ShapeBox& b = sh.box[k];
        float a[3], e[3], w[3];
        for (int i = 0; i < 3; ++i) { const float lo = float(b.lo[i]), hi = float(b.hi[i]); w[i] = q[i] ? lo : hi; a[i] = (w[i] - o[i]) * v[i]; e[i] = ((q[i] ? hi : lo) - o[i]) * v[i]; }
        const float p = std::max(a[0], std::max(a[1], a[2]));
        if (p < 0.0f || p >= m || p > std::min(e[0], std::min(e[1], e[2]))) continue;
        const int side = p == a[0] ? 1 : (p == a[2] ? 2 : (q[1] ? 3 : 0));
        const float at = side == 1 ? w[0] : (side == 2 ? w[2] : w[1]);
        const float rx = fx + dx * p - float(cx), ry = fy + dy * p - float(cy), rz = fz + dz * p - float(cz);
        const float u = std::min(std::max(side == 1 ? rz : rx, 0.0f), 0.999f), y = std::min(std::max((side == 1 || side == 2) ? 0.999f - ry : rz, 0.0f), 0.999f);
        if ((kind & 4) != 0 && p < 9.0f * std::fabs(side == 1 ? dx : (side == 2 ? dz : dy))) {
            const int ti = tex_of(id, side);
            if (ti < 160 && C.S.tex[ti][int(y * 8.0f) * 8 + int(u * 8.0f)] == 255) continue;
        }
        h.cx = cx; h.cy = cy; h.cz = cz; h.side = side; h.id = id | (kind << 8) | (at > 0.0f && at < 16.0f ? 65536 : 0); h.t = p; h.u = u; h.v = y;
        m = p; got = true;
    }
    return got;
}

// is the cell a block the ray stops at?
bool try_cell(const WalkCtx& C, int i, int cx, int cy, int cz, float t, int side, float fx, float fy, float fz, float dx, float dy, float dz, bool wet, VH& h) {
    if (cy < 0 || cy >= C.vdy || (!C.endless && (cx < 0 || cx >= C.vdx || cz < 0 || cz >= C.vdz))) { ++g_oob_reads; return false; }
    const int id = cell_at(C.S, C.padded, i);
    if (id == 0 || id >= 128) return false;
    const int kind = block_flags(id);
    if (wet && (kind & 1) != 0) return false;
    if ((kind & kKindCross) != 0) {   // two planes, x = z and x + z = 1, from corner to corner of the cell; the nearer first; a clear texel lets the ray through
        const float ox = fx - float(cx), oy = fy - float(cy), oz = fz - float(cz);
        const float b1 = dx - dz, b2 = dx + dz;
        const float t1 = std::fabs(b1) > 1.0e-6f ? (oz - ox) * (1.0f / b1) : 3.0e38f, t2 = std::fabs(b2) > 1.0e-6f ? (1.0f - ox - oz) * (1.0f / b2) : 3.0e38f;
        const int ti = tex_of(id, 1);
        for (int k = 0; k < 2; ++k) {
            const float tp = (k == 0) == (t1 <= t2) ? t1 : t2;
            if (!(tp >= t && tp <= h.t)) continue;
            const float px = ox + dx * tp, py = oy + dy * tp;
            if (!(px >= 0.0f && px < 1.0f && py >= 0.0f && py < 1.0f)) continue;
            const float u = std::min(std::max(px, 0.0f), 0.999f), v = std::min(std::max(0.999f - py, 0.0f), 0.999f);
            if (ti < 160) {
                if (tp < 9.0f ? C.S.tex[ti][int(v * 8.0f) * 8 + int(u * 8.0f)] == 255 : cross_far_clear(ti, int(v * 8.0f), int(u * 8.0f))) continue;
            }
            h.cx = cx; h.cy = cy; h.cz = cz; h.side = kSideCross; h.id = id | (kind << 8); h.t = tp; h.u = u; h.v = v;
            return true;
        }
        return false;
    }
    const float qx = fx + dx * t - float(cx), qy = fy + dy * t - float(cy), qz = fz + dz * t - float(cz);
    h.u = std::min(std::max(side == 1 ? qz : qx, 0.0f), 0.999f);
    h.v = std::min(std::max((side == 1 || side == 2) ? 0.999f - qy : qz, 0.0f), 0.999f);
    if ((kind & (4 | kKindBoxes)) == 4 && t < 9.0f * std::fabs(side == 1 ? dx : (side == 2 ? dz : dy))) {   // the near rule for a unit direction (the GLSL's e_vox_nearf)
        const int ti = tex_of(id, side);
        if (ti < 160 && C.S.tex[ti][int(h.v * 8.0f) * 8 + int(h.u * 8.0f)] == 255) return false;
    }
    h.cx = cx; h.cy = cy; h.cz = cz; h.side = side; h.id = id | (kind << 8); h.t = t;
    return true;
}

// the ray's first block, for a start inside the column area and finite numbers below 1e6 (the callers test that)
void go(const WalkCtx& C, float fx, float fy, float fz, float dx, float dy, float dz, float reach, float t0, int groups, VH& h) {
    h = VH();
    h.t = reach;
    const int cx0 = ifl(fx), cy0 = ifl(fy), cz0 = ifl(fz);
    const float qx = dx >= 0.0f ? 1.0f : 0.0f, qy = dy >= 0.0f ? 1.0f : 0.0f, qz = dz >= 0.0f ? 1.0f : 0.0f;
    const float ix = 1.0f / (std::max(std::fabs(dx), 0.000001f) * (qx * 2.0f - 1.0f));
    const float iy = 1.0f / (std::max(std::fabs(dy), 0.000001f) * (qy * 2.0f - 1.0f));
    const float iz = 1.0f / (std::max(std::fabs(dz), 0.000001f) * (qz * 2.0f - 1.0f));
    const int stx = int(qx) * 2 - 1, stz = int(qz) * 2 - 1;
    const bool up = dy >= 0.0f;
    float far = up ? std::min(reach, (float(C.vdt) - fy) * iy) : reach;
    if (C.endless) far = std::min(far, C.square_exit(fx, fz, qx, qz, ix, iz));
    const bool wet = !C.dry && (block_flags(cell_id(cx0, cy0, cz0)) & 1) != 0;
    int gx = ifl(fx + dx * t0) >> 2, gz = ifl(fz + dz * t0) >> 2;
    const int gnx = (C.vdx + 3) >> 2, gnz = (C.vdz + 3) >> 2;
    if (!C.endless && (gx < 0 || gz < 0 || gx >= gnx || gz >= gnz)) return;
    float tgx = (float(gx << 2) + 4.0f * qx - fx) * ix, tgz = (float(gz << 2) + 4.0f * qz - fz) * iz;
    const float dgx = 4.0f * std::fabs(ix), dgz = 4.0f * std::fabs(iz);
    float t = t0;
    int side = -1;   // -1: still in the cell the ray starts in, which is never a hit
    for (int i = 0; i < groups; i++) {   // group by group, then column by column, then cell by cell
        ++g_turns;
        const float te = std::min(tgx, tgz);
        const float hh = C.top(256 + C.grpx(gx), C.grpz(gz));
        const float tH = (hh - fy) * iy;
        bool in4 = up ? (tH > t || (tH == t && t > 0.0f)) : tH <= te;
        if (in4) {
            const uint8_t* m = C.texh(256 + C.grpx(gx), C.grpz(gz));
            const float k0 = (float(m[1]) - fy) * iy, k1 = (float(m[2]) - fy) * iy;
            in4 = up ? !(k0 < t && k1 > te) : !(k1 < t && k0 > te);
        }
        if (in4) {
            float tc = up ? t : std::max(t, tH);
            const int lox = gx << 2, loz = gz << 2;
            int px = std::min(std::max(ifl(fx + dx * tc), lox), lox + 3), pz = std::min(std::max(ifl(fz + dz * tc), loz), loz + 3);
            float txx = (float(px) + qx - fx) * ix, txz = (float(pz) + qz - fz) * iz;
            const float ddx = std::fabs(ix), ddz = std::fabs(iz);
            for (int j = 0; j < 8; j++) {
                ++g_turns;
                const float tn = std::min(txx, txz);
                const float hc = C.top(C.colx(px), C.colz(pz));
                const float th = (hc - fy) * iy;
                bool in1 = up ? (th > tc || (th == tc && tc > 0.0f)) : th <= tn;
                if (in1) {
                    const uint8_t* m = C.texh(C.colx(px), C.colz(pz));
                    const float k0 = (float(m[1]) - fy) * iy, k1 = (float(m[2]) - fy) * iy;
                    in1 = up ? !(k0 < tc && k1 > tn) : !(k1 < tc && k0 > tn);
                }
                if (in1) {
                    const float yv = fy + dy * tc; int yi = ifl(yv);
                    if (tc > 0.0f && (float(yi) - fy) * iy == tc && (up ? side == 2 : side == 1)) yi--;   // exactly on a y plane: after a z step the cell before the y step, after an x step the one after it (the old order z, y, x)
                    int y = std::min(yi, int(hc) - 1), s = side;
                    float tt = tc;
                    if (!up && th >= tc && cy0 >= int(hc)) { y = int(hc) - 1; tt = th; s = 0; }
                    if (s < 0 && t0 == 0.0f) y = cy0;
                    const int base = (C.colx(px) * C.vdz + C.colz(pz)) * C.vdy;
                    for (int k = 0; k < 64; k++) {   // cell by cell up or down the column
                        ++g_turns;
                        if (tt > far || y < 0) break;   // y < 0: a column without a block (or one beyond the world) with a ray going down: nothing to read
                        if (s >= 0 && try_cell(C, base + y, px, y, pz, tt, s, fx, fy, fz, dx, dy, dz, wet, h)) return;
                        if (up) { y++; tt = (float(y) - fy) * iy; s = 3; if (float(y) >= hc) break; }
                        else { tt = (float(y) - fy) * iy; y--; s = 0; if (y < 0) break; }
                        if (tt > tn || (tt == tn && !(txx == tn && txz > tn))) break;   // a cell the ray reaches exactly where it leaves through an x plane is tried first (the old order: y before x)
                    }
                }
                if (tn >= te || tn > far) break;
                tc = tn;
                if (txx < txz) { px += stx; txx += ddx; side = 1; } else { pz += stz; txz += ddz; side = 2; }
            }
        }
        if (te > far) break;
        t = te;
        if (tgx < tgz) { gx += stx; tgx += dgx; side = 1; if (!C.endless && (gx < 0 || gx >= gnx)) break; }
        else { gz += stz; tgz += dgz; side = 2; if (!C.endless && (gz < 0 || gz >= gnz)) break; }
    }
}

// vox_see and the shapes. The walk takes a shaped cell as a cube (the first pass on the chip); this tests its boxes and goes on where the ray passes them (the second pass, e_vox_seek): one flat
// loop, cell by cell, and by the column or the group of 4 x 4 where the map of heights says that the ray is free.
struct Pane { unsigned word = 0; float f[3] = {0, 0, 0}, d[3] = {0, 0, 0}, T = 0; };   // what the last seek did to the ray: the pane (see WalkHit), where the ray ended and the way before that
Pane g_pane;
// a face of a clear block: the place r (in the cell c) where the ray meets side s, the face's two axes a0 and a1 and its own, an
struct PaneFace {
    int a0, a1, an, lc[2], t8[2];
    float lk[2];
    PaneFace(int s, const int c[3], const float r[3]) : a0(s == 1 ? 2 : 0), a1((s == 1 || s == 2) ? 1 : 2), an(s == 1 ? 0 : (s == 2 ? 2 : 1)) {
        lk[0] = std::min(std::max(r[a0], 0.0f), 0.999f); lk[1] = std::min(std::max(r[a1], 0.0f), 0.999f); lc[0] = c[a0]; lc[1] = c[a1];
        t8[0] = int(lk[0] * 8.0f); t8[1] = int(lk[1] * 8.0f);
    }
};
inline bool is_ice(int id) { return (state().blk[id].flags >> kFlagShapeShift & 63) == kShapeClearIce; }   // (the GLSL's e_ice: look row 173 bit 32)
// the GLSL's e_pane_frame: true where the pixel is the pane's frame (where vox_skin's picture of it has a texel that is no hole); w: the word's bits 12..17, 26 and 28..29
bool pane_frame(float focal, int id, int kind, int s, const int c[3], const float r[3], const float d[3], float tt, unsigned& w) {
    const PaneFace p(s, c, r);
    float ku, kv; skin_wide(s, d, tt, focal, float(1300) * 0.001f, c[0], c[1], c[2], &ku, &kv);
    w = unsigned(p.t8[0]) << 12 | unsigned(p.t8[1]) << 15 | unsigned(std::max(ku, kv) < 1.0f) << 26 | unsigned((p.lc[0] + p.lc[1]) & 3) << 28;
    const int ti = tex_of(id, s == 0 ? 0 : 1);
    const bool wall = s == 1 || s == 2;
    return (kind & 4) != 0 && ti < 160 && built_texel(ti, s == 1 ? c[2] : c[0], wall ? -c[1] : c[2], p.t8[0], wall ? int(std::min(std::max(0.999f - r[1], 0.0f), 0.999f) * 8.0f) : p.t8[1], ku, kv) != 255;
}
// the GLSL's e_ice_word: the pane word of ice but its count
unsigned ice_word(const WalkCtx& C, const float cam[kCamValues], int id, int s, const int c[3], const float r[3], const float d[3], float tt) {
    const PaneFace p(s, c, r);
    const float px = tt * (2.0f / cam[12]) / std::max(std::fabs(d[p.an]), 0.25f), hw = std::max(px * 0.5f, 0.125f);
    const bool nr = px <= 0.125f;
    int tq = 0;
    if (nr) { const int ti = tex_of(id, s == 0 ? 0 : 1); if (ti < 160) tq = C.S.tex[ti][((s == 1 || s == 2) ? 7 - p.t8[1] : p.t8[1]) * 8 + p.t8[0]] & 15; }
    auto beside = [&](int axis, int by) { int n[3] = {c[0], c[1], c[2]}; n[axis] += by; return cell_id(n[0], n[1], n[2]) != id; };
    const int ex = p.lk[0] < hw ? -1 : (p.lk[0] >= 1.0f - hw ? 1 : 0), ey = p.lk[1] < hw ? -1 : (p.lk[1] >= 1.0f - hw ? 1 : 0);
    const bool edge = (ex != 0 && beside(p.a0, ex)) || (ey != 0 && beside(p.a1, ey)), top = (s == 1 || s == 2) && beside(1, 1);
    return unsigned(id) | unsigned(s) << 7 | unsigned(p.t8[0]) << 12 | unsigned(p.t8[1]) << 15 | unsigned(edge) << 21 | unsigned(tq) << 22 | unsigned(nr) << 26 | unsigned(top) << 27 | unsigned((p.lc[0] + p.lc[1]) & 3) << 28;
}
// The second pass's twin (see_clear_glsl, where the rules of glass and ice stand: keep every expression equal). Without a clear block in the world it is the pass of the shapes alone.
void seek(WalkCtx& C, float fx, float fy, float fz, float dx, float dy, float dz, float reach, float t0, int groups, VH& h) {
    g_pane = Pane();
    float f[3] = {fx, fy, fz}, d[3] = {dx, dy, dz};
    const int i0 = cell_id(ifl(fx), ifl(fy), ifl(fz)), k0 = block_flags(i0);
    C.dry = (k0 & (kKindBoxes | 1)) == (kKindBoxes | 1) && (fy - float(ifl(fy))) * 8.0f >= float(run_height(C.texh(kFlowRow0 + C.colx(ifl(fx)), C.colz(ifl(fz))), ifl(fy)));   // the eye is over running liquid in its own cell
    if ((k0 & kKindBoxes) != 0 && ((k0 & 1) == 0 || C.dry)) {   // the eye in the cell of a shape (an open door): the one cell a walk does not try
        h = VH();
        if (box_cell(C, i0, k0, ifl(fx), ifl(fy), ifl(fz), fx, fy, fz, dx, dy, dz, reach, h)) return;
    }
    go(C, fx, fy, fz, dx, dy, dz, reach, t0, groups, h);
    if ((h.id & (kKindBoxes << 8)) == 0) return;
    int c[3] = {h.cx, h.cy, h.cz};
    float t = h.t, T = 0.0f; int s = h.side, gin = 0;
    const bool wet = (k0 & 1) != 0 && !C.dry;
    bool bent = false;
    float cam[kCamValues]; bool have_cam = false;   // the camera, asked for when the first pane is met
    auto need_camera = [&] { if (!have_cam) { camera(cam); have_cam = true; } };
    auto end = [&] { for (int a = 0; a < 3; ++a) { g_pane.f[a] = f[a]; g_pane.d[a] = d[a]; } g_pane.T = T; };
    auto place = [&](float r[3]) { for (int a = 0; a < 3; ++a) r[a] = f[a] + d[a] * t - float(c[a]); };
    auto sgn = [](float x) { return x > 0.0f ? 1.0f : (x < 0.0f ? -1.0f : 0.0f); };
    auto axis = [](int side, float ax[3]) { ax[0] = side == 1 ? 1.0f : 0.0f; ax[1] = (side == 1 || side == 2) ? 0.0f : 1.0f; ax[2] = side == 2 ? 1.0f : 0.0f; };
    // Snell at the face of side `side`, from an index to another (nn: their quotient): the new direction, or false where the ray cannot get out
    auto snell = [&](int side, float nn, float out[3]) {
        float ax[3], w[3]; axis(side, ax);
        for (int a = 0; a < 3; ++a) w[a] = d[a] * nn * (1.0f - ax[a]);
        const float r = 1.0f - (w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
        if (!(r > 0.0f)) return false;
        const float sr = std::sqrt(r);
        for (int a = 0; a < 3; ++a) out[a] = w[a] + ax[a] * sgn(d[a]) * sr;
        return true;
    };
    auto frame_hit = [&](int id, int kind, const float r[3]) {
        h.cx = c[0]; h.cy = c[1]; h.cz = c[2]; h.side = s; h.id = id | (kind << 8); h.t = t + T;
        h.u = std::min(std::max(s == 1 ? r[2] : r[0], 0.0f), 0.999f); h.v = std::min(std::max((s == 1 || s == 2) ? 0.999f - r[1] : r[2], 0.0f), 0.999f);
        end();
    };
    {   // a clear block first (nearly always): glass, or ice
        const int id = h.id & 127, kind = block_flags(id);
        if ((kind & kKindClear) == kKindClear && !wet) {
            float r[3]; place(r);
            unsigned pw = 0;
            if (is_ice(id)) {
                need_camera();
                g_pane.word = ice_word(C, cam, id, s, c, r, d, t) | 1u << 10;
                float in[3] = {d[0], d[1], d[2]}; snell(s, 1.0f / 1.31f, in);
                T = t;
                for (int a = 0; a < 3; ++a) { g_pane.f[a] = f[a] + d[a] * t + in[a]; g_pane.d[a] = d[a]; }
                g_pane.T = T; h.id = 0; h.t = reach; return;
            }
            need_camera();
            if (pane_frame(cam[12], id, kind, s, c, r, d, t, pw)) { frame_hit(id, kind, r); return; }
            g_pane.word = unsigned(id) | unsigned(s) << 7 | 1u << 10 | pw | unsigned((s == 1 || s == 2) && cell_id(c[0], c[1] + 1, c[2]) != id) << 27;
            gin = id; reach = std::min(reach, t + 48.0f);
            if (t < 10.0f) {
                float in[3] = {d[0], d[1], d[2]}; snell(s, 1.0f / 1.5f, in);
                for (int a = 0; a < 3; ++a) { f[a] += d[a] * t; d[a] = in[a]; }
                T = t; reach -= t; t = 0.0f; bent = true;
            }
        }
    }
    float q[3], v[3]; int st[3];
    auto aim = [&] { for (int a = 0; a < 3; ++a) { q[a] = d[a] >= 0.0f ? 1.0f : 0.0f; v[a] = 1.0f / (std::max(std::fabs(d[a]), 0.000001f) * (q[a] * 2.0f - 1.0f)); st[a] = int(q[a]) * 2 - 1; } };
    aim();
    h.id = 0; h.t = reach;
    float far = reach;
    if (C.endless) far = std::min(far, C.square_exit(f[0], f[2], q[0], q[2], v[0], v[2]));
    for (int i = 0; i < 224; ++i) {
        ++g_turns;
        const int j = (C.colx(c[0]) * C.vdz + C.colz(c[2])) * C.vdy + c[1];
        int id = cell_at(C.S, C.padded, j);
        if (id >= 128) id = 0;
        if (gin != 0 && id != gin && !bent) gin = 0;   // out of a block that did not bend it: straight on
        if (gin != 0) {
            if (id != gin) {   // the block the ray is bent in is left
                float ax[3], out[3]; axis(s, ax);
                for (int a = 0; a < 3; ++a) f[a] += d[a] * t;
                T += t; reach -= t; t = 0.0f;
                if (id != 0) { gin = 0; bent = false; }
                else if (snell(s, 1.5f, out)) { for (int a = 0; a < 3; ++a) d[a] = out[a]; gin = 0; bent = false; }
                else for (int a = 0; a < 3; ++a) { c[a] -= st[a] * int(ax[a]); d[a] -= 2.0f * d[a] * ax[a]; }
                aim();
                h.t = reach;
                if (C.endless) far = std::min(reach, C.square_exit(f[0], f[2], q[0], q[2], v[0], v[2]));
                continue;
            }
        } else if (id != 0) {
            const int kind = block_flags(id);
            if ((kind & kKindClear) == kKindClear && !wet && !is_ice(id)) {   // glass, after the first pane or behind a shape: its frame, or straight through
                float r[3]; place(r);
                unsigned pw = 0;
                need_camera();
                if (pane_frame(cam[12], id, kind, s, c, r, d, t + T, pw)) { frame_hit(id, kind, r); return; }
                if (g_pane.word == 0) { g_pane.word = unsigned(id) | unsigned(s) << 7 | pw; reach = std::min(reach, t + 48.0f); h.t = reach; far = std::min(far, reach); }
                if (((g_pane.word >> 10) & 3u) < 3u) g_pane.word += 1u << 10;
                gin = id;
            } else if ((kind & kKindClear) == kKindBoxes ? box_cell(C, id, kind, c[0], c[1], c[2], f[0], f[1], f[2], d[0], d[1], d[2], reach, h) : try_cell(C, j, c[0], c[1], c[2], t, s, f[0], f[1], f[2], d[0], d[1], d[2], wet, h)) { h.t += T; end(); return; }
        }
        const float ex = (float(c[0]) + q[0] - f[0]) * v[0], ey = (float(c[1]) + q[1] - f[1]) * v[1], ez = (float(c[2]) + q[2] - f[2]) * v[2];
        const float tn = std::min(ex, ez), y0 = f[1] + d[1] * t, y1 = f[1] + d[1] * tn;
        auto open = [&](const uint8_t* m, float a, float b) { const float lo = std::min(a, b), hi = std::max(a, b); return lo >= float(wet ? m[3] : m[0]) || (lo >= float(m[1]) && hi <= float(m[2])); };
        auto side_step = [&]() { t = tn; if (ex < ez) { c[0] += st[0]; s = 1; } else { c[2] += st[2]; s = 2; } };
        if (gin == 0 && open(C.texh(C.colx(c[0]), C.colz(c[2])), y0, y1)) {
            const int gx = c[0] >> 2, gz = c[2] >> 2;
            const float egx = (float(gx * 4) + 4.0f * q[0] - f[0]) * v[0], egz = (float(gz * 4) + 4.0f * q[2] - f[2]) * v[2], tg = std::min(egx, egz);
            if (open(C.texh(256 + C.grpx(gx), C.grpz(gz)), y0, f[1] + d[1] * tg)) {
                const int px = std::min(std::max(ifl(f[0] + d[0] * tg), gx * 4), gx * 4 + 3), pz = std::min(std::max(ifl(f[2] + d[2] * tg), gz * 4), gz * 4 + 3);
                t = tg;
                if (egx < egz) { c[0] = gx * 4 + (st[0] > 0 ? 4 : -1); c[2] = pz; s = 1; } else { c[2] = gz * 4 + (st[2] > 0 ? 4 : -1); c[0] = px; s = 2; }
            } else side_step();
            c[1] = ifl(f[1] + d[1] * t);
        } else if (ey < tn) { t = ey; c[1] += st[1]; s = q[1] > 0.0f ? 3 : 0; }
        else side_step();
        if (t > far || (!C.endless && (c[0] < 0 || c[2] < 0 || c[0] >= C.vdx || c[2] >= C.vdz)) || c[1] < 0 || (c[1] >= C.vdt && d[1] >= 0.0f && gin == 0) || (c[1] >= C.vdy && d[1] >= 0.0f)) { end(); return; }
        c[1] = std::min(c[1], C.vdy - 1);
    }
    end();
}

// 1.0 when nothing stands in the way of a climbing ray (d.y > 0), as walk(...).id == 0 (a shape of boxes is a whole block to both); start inside the column area, finite numbers below 1e6
float clear_go(const WalkCtx& C, float fx, float fy, float fz, float dx, float dy, float dz, float reach) {
    const int cx0 = ifl(fx), cy0 = ifl(fy), cz0 = ifl(fz);
    const float qx = dx >= 0.0f ? 1.0f : 0.0f, qz = dz >= 0.0f ? 1.0f : 0.0f;
    const float ix = 1.0f / (std::max(std::fabs(dx), 0.000001f) * (qx * 2.0f - 1.0f));
    const float iz = 1.0f / (std::max(std::fabs(dz), 0.000001f) * (qz * 2.0f - 1.0f));
    const float ddx = std::fabs(ix), ddz = std::fabs(iz);
    const int stx = int(qx) * 2 - 1, stz = int(qz) * 2 - 1;
    int gx = cx0 >> 2, gz = cz0 >> 2;
    const int gnx = (C.vdx + 3) >> 2, gnz = (C.vdz + 3) >> 2;
    const float ivy = 1.0f / std::max(dy, 0.000001f);
    float far = std::min(reach, (float(C.vdt) - fy) * ivy);
    if (C.endless) far = std::min(far, C.square_exit(fx, fz, qx, qz, ix, iz));
    float t = 0.0f;
    float tgx = (float(gx << 2) + 4.0f * qx - fx) * ix, tgz = (float(gz << 2) + 4.0f * qz - fz) * iz;
    int side = -1;
    VH h;
    h.t = -1.0f;   // a cross block is never in the way of a sun ray: its planes need a hit time in [entry, h.t]
    for (int i = 0; i < 48; i++) {
        ++g_turns;
        const float te = std::min(tgx, tgz);
        const float tH = (C.top(256 + C.grpx(gx), C.grpz(gz)) - fy) * ivy; bool in4 = tH > t || (tH == t && t > 0.0f);
        if (in4) {
            const uint8_t* m = C.texh(256 + C.grpx(gx), C.grpz(gz));
            const float k0 = (float(m[1]) - fy) * ivy, k1 = (float(m[2]) - fy) * ivy;
            in4 = !(k0 < t && k1 > te);
        }
        if (in4) {
            float tc = t;
            const int lox = gx << 2, loz = gz << 2;
            int px = std::min(std::max(ifl(fx + dx * tc), lox), lox + 3), pz = std::min(std::max(ifl(fz + dz * tc), loz), loz + 3);
            float txx = (float(px) + qx - fx) * ix, txz = (float(pz) + qz - fz) * iz;
            for (int j = 0; j < 8; j++) {
                ++g_turns;
                const float tn = std::max(std::min(txx, txz), tc), hc = C.top(C.colx(px), C.colz(pz));
                const float th = (hc - fy) * ivy; bool in1 = th > tc || (th == tc && tc > 0.0f);
                if (in1) {
                    const uint8_t* m = C.texh(C.colx(px), C.colz(pz));
                    const float k0 = (float(m[1]) - fy) * ivy, k1 = (float(m[2]) - fy) * ivy;
                    in1 = !(k0 < tc && k1 > tn);
                }
                if (in1) {
                    int yi = ifl(fy + dy * tc);
                    if (tc > 0.0f && (float(yi) - fy) * ivy == tc && side == 2) yi--;   // as in the walk
                    int y = side < 0 ? cy0 : std::min(yi, int(hc) - 1), s = side;
                    const int base = (C.colx(px) * C.vdz + C.colz(pz)) * C.vdy;
                    float tt = tc;
                    for (int k = 0; k < 64; k++) {
                        ++g_turns;
                        if (tt > far) break;
                        if (s >= 0 && y >= 0 && try_cell(C, base + y, px, y, pz, tt, s, fx, fy, fz, dx, dy, dz, false, h)) {   // from inside liquid, liquid is not in the way (as in the walk): asked only when liquid is hit
                            if (((h.id >> 8) & 1) == 0 || (block_flags(cell_id(cx0, cy0, cz0)) & 1) == 0) return 0.0f;
                        }
                        y++; tt = (float(y) - fy) * ivy; s = 3;
                        if (float(y) >= hc || tt > tn || (tt == tn && !(txx == tn && txz > tn))) break;
                    }
                }
                if (tn >= te || tn > far) break;
                tc = tn;
                if (txx < txz) { px += stx; txx += ddx; side = 1; } else { pz += stz; txz += ddz; side = 2; }
            }
        }
        if (te > far) break;
        t = te;
        if (tgx < tgz) { gx += stx; tgx += 4.0f * ddx; side = 1; if (!C.endless && (gx < 0 || gx >= gnx)) break; }
        else { gz += stz; tgz += 4.0f * ddz; side = 2; if (!C.endless && (gz < 0 || gz >= gnz)) break; }
    }
    return 1.0f;
}

bool walk_ctx(WalkCtx& store, const State& S) {
    if (!S.cells) return false;
    heights_sync();
    store.padded = ((int64_t(S.sx) * S.sy * S.sz + kVoxRow - 1) / kVoxRow) * kVoxRow;
    store.vdx = S.sx; store.vdy = S.sy; store.vdz = S.sz; store.vdt = world_top();
    store.vh = g_map;
    if (S.endless) {
        const int* E = end_now();
        store.endless = true; store.ofx = E[0]; store.ofz = E[1]; store.ready = E[4]; store.ebx = E[5]; store.ebz = E[6];
    }
    return true;
}
// a ray with broken numbers (the sum of all |from|, |dir| and |reach| not below 1e6: infinity, NaN, huge) finds nothing; the numbers are not repaired
inline bool numbers_ok(float fx, float fy, float fz, float dx, float dy, float dz, float reach) {
    const float gx = std::fabs(fx) + std::fabs(dx), gy = std::fabs(fy) + std::fabs(dy), gz = std::fabs(fz) + std::fabs(dz);
    return gx + gy + gz + std::fabs(reach) < 1.0e6f;
}
}  // namespace

void aim(const float* cam, float* out) {
    for (int i = 0; i < kAimW * kAimH; ++i) out[i] = 0.0f;
    const State& S = state(); WalkCtx C{S, 0, 0, 0, 0, 0, nullptr};
    if (S.endless) return;   // the aim reads the groups of a bounded world; an endless one starts every ray at the eye
    if (!walk_ctx(C, S)) return;
    uint8_t m16[16][16][3];   // the map of heights once more, groups of 16 x 16 columns
    for (int a = 0; a < 16; ++a) for (int b = 0; b < 16; ++b) { uint8_t* q = m16[a][b]; q[0] = q[1] = 0; q[2] = 255; for (int x = a * 4; x < a * 4 + 4; ++x) for (int z = b * 4; z < b * 4 + 4; ++z) { const uint8_t* m = C.texh(256 + x, z); q[0] = std::max(q[0], m[0]); q[1] = std::max(q[1], m[1]); q[2] = std::min(q[2], m[2]); } }
    const float ex = cam[0], ey = cam[1], ez = cam[2], z = 2.0f / cam[12], half = 3.55f * z;
    if (!(std::fabs(ex) + std::fabs(ey) + std::fabs(ez) < 1.0e6f)) return;
    const float wx = (std::fabs(cam[6]) + std::fabs(cam[9])) * half + 1.0e-6f, wy = (std::fabs(cam[7]) + std::fabs(cam[10])) * half + 1.0e-6f, wz = (std::fabs(cam[8]) + std::fabs(cam[11])) * half + 1.0e-6f;
    for (int n = 0; n < kAimW * kAimH; ++n) {
        const float a = (float((n % kAimW) * 8) + 4.0f - 80.0f) * z, b = (68.0f - float((n / kAimW) * 8)) * z;   // the middle of the square's pixel centres
        const float x = cam[3] + cam[6] * a + cam[9] * b, y = cam[4] + cam[7] * a + cam[10] * b, w = cam[5] + cam[8] * a + cam[11] * b;
        const float x0 = x - wx, x1 = x + wx, y0 = y - wy, y1 = y + wy, z0 = w - wz, z1 = w + wz, most = std::max(std::max(std::fabs(x0), std::fabs(x1)), std::max(std::fabs(z0), std::fabs(z1)));
        float s = 0.0f; int lv = 2; bool sky = false;
        for (int it = 0; it < 200; ++it) {
            if (s > kAimFar || (y0 > 0.0f && ey + s * y0 >= float(C.vdt))) { sky = true; break; }
            const int sh = lv * 2; const float e = s + float(1 << sh) / most;
            const int gx0 = std::max(ifl(ex + std::min(s * x0, e * x0) - 0.001f), 0) >> sh, gx1 = std::min(ifl(ex + std::max(s * x1, e * x1) + 0.001f), C.vdx - 1) >> sh;
            const int gz0 = std::max(ifl(ez + std::min(s * z0, e * z0) - 0.001f), 0) >> sh, gz1 = std::min(ifl(ez + std::max(s * z1, e * z1) + 0.001f), C.vdz - 1) >> sh;
            const float lo = ey + std::min(s * y0, e * y0) - 0.001f, hi = ey + std::max(s * y1, e * y1) + 0.001f;
            bool free = true;
            for (int gx = gx0; free && gx <= gx1; ++gx) for (int gz = gz0; gz <= gz1; ++gz) {
                const uint8_t* m = lv == 2 ? m16[gx & 15][gz & 15] : C.texh(lv == 1 ? 256 + gx : gx, gz);
                if (lo < float(m[0]) && !(lo >= float(m[1]) && hi <= float(m[2]))) { free = false; break; }
            }
            if (free) { s = e; if (lv < 2 && it % 3 == 2) ++lv; } else if (lv > 0) --lv; else break;
        }
        out[n] = sky ? -1.0f : s;
    }
}
float aim_start(const float* cam, const float* table, float x, float y) {
    const int i = ifl(x) >> 3, j = ifl(y) >> 3;
    if (i < 0 || j < 0 || i >= kAimW || j >= kAimH) return 0.0f;
    const float z = 2.0f / cam[12], a = (x + 0.5f - 80.0f) * z, b = (71.5f - y) * z, s = table[j * kAimW + i];
    return s <= 0.0f ? s : s * 0.999f * std::sqrt(1.0f + a * a + b * b);
}

int64_t walk_oob_reads() { return g_oob_reads; }
int64_t walk_turns() { return g_turns; }
int64_t walk_map_oob_reads() { return g_map_oob; }

namespace {
// what the second pass wrote to its second target: the pane word with the signs of the direction at the end, and the place (the hit's, or the ray's end when it hit nothing: `t` is the hit's distance, 0 for none)
void note_pane(WalkHit* h, float t) {
    if (g_pane.word == 0) return;
    h->pane = g_pane.word | unsigned(g_pane.d[0] < 0.0f) << 18 | unsigned(g_pane.d[1] < 0.0f) << 19 | unsigned(g_pane.d[2] < 0.0f) << 20;
    const float tt = t != 0.0f ? t - g_pane.T : 0.0f;
    for (int a = 0; a < 3; ++a) { h->at[a] = g_pane.f[a] + g_pane.d[a] * tt; h->dir[a] = g_pane.d[a]; }
}
}  // namespace

void walk(float fx, float fy, float fz, float dx, float dy, float dz, float reach, WalkHit* h, float start, int groups, bool boxes) {
    *h = WalkHit();
    h->far = reach;
    const State& S = state();
    WalkCtx C{S, 0, 0, 0, 0, 0, nullptr};
    if (!walk_ctx(C, S)) return;
    reach = std::min(reach, 1.0e5f);
    if (!numbers_ok(fx, fy, fz, dx, dy, dz, reach)) return;
    const int cx = ifl(fx), cz = ifl(fz);
    if ((!C.endless && (cx < 0 || cz < 0 || cx >= C.vdx || cz >= C.vdz)) || fy < 0.0f) return;   // a ray that starts beside the world's columns or under its floor finds nothing
    VH v;
    if (boxes) { seek(C, fx, fy, fz, dx, dy, dz, reach, start, groups, v); note_pane(h, v.id != 0 ? v.t : 0.0f); } else go(C, fx, fy, fz, dx, dy, dz, reach, start, groups, v);
    if (v.id == 0) return;
    h->id = v.id & 255; h->kind = (v.id >> 8) & 255; h->inner = v.id >> 16; h->x = v.cx; h->y = v.cy; h->z = v.cz; h->side = v.side; h->far = v.t; h->u = v.u; h->v = v.v;
}

float clear(float fx, float fy, float fz, float dx, float dy, float dz, float reach) {
    reach = std::min(reach, 1.0e5f);
    if (!(numbers_ok(fx, fy, fz, dx, dy, dz, reach) && dy > 0.0f)) return 0.0f;
    const State& S = state();
    WalkCtx C{S, 0, 0, 0, 0, 0, nullptr};
    if (!walk_ctx(C, S)) return 1.0f;
    const int cx = ifl(fx), cz = ifl(fz);
    if ((!C.endless && (cx < 0 || cz < 0 || cx >= C.vdx || cz >= C.vdz)) || fy < 0.0f) return 1.0f;
    return clear_go(C, fx, fy, fz, dx, dy, dz, reach);
}

// ------------------------------------------------------------------ light
namespace {
// one channel of an air cell's byte, 0..1; a block gives 0
inline float chan(int raw, int which) {
    if (!(raw & 0x80)) return 0.0f;
    return which ? float((raw >> 3) & 15) * (1.0f / 15.0f) : float(raw & 7) * (1.0f / 7.0f);
}
}  // namespace

float light(int64_t ax, int64_t ay, int64_t az, int side, float u, float v, int which) {
    const int own_raw = cell_lraw(ax, ay, az);
    const float own = chan(own_raw, which);
    // the face's two axes: a runs along u, b along the other
    int64_t sa[3] = {0, 0, 0}, sb[3] = {0, 0, 0};
    float fa = u, fb = v;
    if (side == kSideCross) { sa[0] = 1; sb[2] = 1; fa = fb = 0.5f; }   // a cross: the light of its own cell, no blend
    else if (side == 1) { sa[2] = 1; sb[1] = 1; fb = 1.0f - v; }        // faces towards x: u runs along z, v down y
    else if (side == 2) { sa[0] = 1; sb[1] = 1; fb = 1.0f - v; }   // faces towards z: u along x, v down y
    else { sa[0] = 1; sb[2] = 1; }                                 // top and underside: u along x, v along z
    const int da = fa < 0.5f ? -1 : 1, db = fb < 0.5f ? -1 : 1;
    const int ra = cell_lraw(ax + da * sa[0], ay + da * sa[1], az + da * sa[2]);
    const int rb = cell_lraw(ax + db * sb[0], ay + db * sb[1], az + db * sb[2]);
    const int rd = cell_lraw(ax + da * sa[0] + db * sb[0], ay + da * sa[1] + db * sb[1], az + da * sa[2] + db * sb[2]);
    auto val = [&](int r) { return (r & 0x80) ? chan(r, which) : own * 0.8f; };
    const float la = val(ra), lb = val(rb), ld = (!(ra & 0x80) && !(rb & 0x80)) ? la : val(rd);
    const float wa = fa < 0.5f ? 0.5f - fa : fa - 0.5f, wb = fb < 0.5f ? 0.5f - fb : fb - 0.5f;
    return own * (1.0f - wa) * (1.0f - wb) + la * wa * (1.0f - wb) + lb * (1.0f - wa) * wb + ld * wa * wb;
}

// The light in front of a face from four cells, as the GLSL e_vox_light3: x the sky's light, y the lamps' light (as light() with which 0 and 1), z the corner
// shade 0..1. `cs` packs the face's air cell and its side: see light_cs(). Two blocks (0: none) and liquid cast no shade.
int light_cs(int64_t ax, int64_t ay, int64_t az, int side) {
    return int((ax + 1) & 511) | (int((ay + 1) & 511) << 9) | (int((az + 1) & 511) << 18) | ((side & 7) << 27);
}
void light3(int cs, int soft1, int soft2, float u, float v, float* out) {
    const int px = (cs & 511) - 1, py = ((cs >> 9) & 511) - 1, pz = ((cs >> 18) & 511) - 1, side = (cs >> 27) & 7;
    int sa[3] = {1, 0, 0}, sb[3] = {0, 0, 1};
    float fa = u, fb = v;
    if (side == kSideCross) { fa = fb = 0.5f; }   // a cross: the light of its own cell, no blend
    else if (side == 1) { sa[0] = 0; sa[1] = 0; sa[2] = 1; sb[0] = 0; sb[1] = 1; sb[2] = 0; fb = 1.0f - v; }
    else if (side == 2) { sb[0] = 0; sb[1] = 1; sb[2] = 0; fb = 1.0f - v; }
    if (fa < 0.5f) for (int& c : sa) c = -c;
    if (fb < 0.5f) for (int& c : sb) c = -c;
    const int r0 = cell_lraw(px, py, pz), ra = cell_lraw(px + sa[0], py + sa[1], pz + sa[2]), rb = cell_lraw(px + sb[0], py + sb[1], pz + sb[2]);
    const int rd = cell_lraw(px + sa[0] + sb[0], py + sa[1] + sb[1], pz + sa[2] + sb[2]);
    const bool aa = ra >= 128, ab = rb >= 128, ad = rd >= 128;
    const float own0 = r0 >= 128 ? chan(r0, 0) : 0.0f, own1 = r0 >= 128 ? chan(r0, 1) : 0.0f;
    const float dim0 = own0 * 0.8f, dim1 = own1 * 0.8f;
    const float la0 = aa ? chan(ra, 0) : dim0, la1 = aa ? chan(ra, 1) : dim1, lb0 = ab ? chan(rb, 0) : dim0, lb1 = ab ? chan(rb, 1) : dim1;
    const float ld0 = (!aa && !ab) ? la0 : (ad ? chan(rd, 0) : dim0), ld1 = (!aa && !ab) ? la1 : (ad ? chan(rd, 1) : dim1);
    const float wa = std::fabs(fa - 0.5f), wb = std::fabs(fb - 0.5f);
    out[0] = own0 * (1.0f - wa) * (1.0f - wb) + la0 * wa * (1.0f - wb) + lb0 * (1.0f - wa) * wb + ld0 * wa * wb;
    out[1] = own1 * (1.0f - wa) * (1.0f - wb) + la1 * wa * (1.0f - wb) + lb1 * (1.0f - wa) * wb + ld1 * wa * wb;
    auto shades = [&](int r) { return r != 0 && r != soft1 && r != soft2 && (block_flags(r & 127) & (1 | kKindCross)) == 0; };
    const bool ba = !aa && shades(ra), bb = !ab && shades(rb);
    const bool bd = (ba && bb) || (!ad && shades(rd));
    out[2] = (ba ? wa * (1.0f - wb) : 0.0f) + (bb ? (1.0f - wa) * wb : 0.0f) + (bd ? wa * wb : 0.0f);
}

// ------------------------------------------------------------------ the camera
void camera(float* c) {
    const State& S = state();
    for (int i = 0; i < kCamValues; ++i) c[i] = 0.0f;
    int64_t hx = 0, hz = 0;
    if (S.cells && S.endless) window_home(&hx, &hz);   // an endless world: the eye is counted from home, so these numbers stay small and exact
    const int64_t ex = S.cells ? (S.endless ? S.cx - hx * 256 : std::min<int64_t>(std::max<int64_t>(S.cx, 0), int64_t(S.sx) * 256 - 1)) : S.cx;
    const int64_t ey = S.cells ? std::min<int64_t>(std::max<int64_t>(S.cy, 0), int64_t(S.sy) * 256 - 1) : S.cy;
    const int64_t ez = S.cells ? (S.endless ? S.cz - hz * 256 : std::min<int64_t>(std::max<int64_t>(S.cz, 0), int64_t(S.sz) * 256 - 1)) : S.cz;
    const int64_t sn_y = sinq(S.yaw), cs_y = cosq(S.yaw), sn_p = sinq(S.pitch), cs_p = cosq(S.pitch);
    const int64_t Fx = fl_shr(sn_y * cs_p, 14), Fy = sn_p, Fz = fl_shr(cs_y * cs_p, 14);
    const int64_t Rx = cs_y, Rz = -sn_y;
    const int64_t Ux = -fl_shr(sn_y * sn_p, 14), Uy = cs_p, Uz = -fl_shr(cs_y * sn_p, 14);
    const float k = 1.0f / 16384.0f;
    c[0] = float(ex) * (1.0f / 256.0f); c[1] = float(ey) * (1.0f / 256.0f); c[2] = float(ez) * (1.0f / 256.0f);
    c[3] = float(Fx) * k; c[4] = float(Fy) * k; c[5] = float(Fz) * k;
    c[6] = float(Rx) * k; c[7] = 0.0f; c[8] = float(Rz) * k;
    c[9] = float(Ux) * k; c[10] = float(Uy) * k; c[11] = float(Uz) * k;
    c[12] = float(S.focal);
    c[13] = float(S.dist);
    if (S.cells && S.endless) {   // the marked cell, counted from home (-1 for none or outside the window's 512 blocks)
        const int64_t rx = S.mark_x - hx, rz = S.mark_z - hz;
        if (S.mark_abs && rx >= 0 && rx < 512 && rz >= 0 && rz < 512 && S.mark_y >= 0 && S.mark_y < 256) { c[14] = float(rx); c[15] = float(S.mark_y); c[16] = float(rz); }
        else c[14] = c[15] = c[16] = -1.0f;
    } else if (S.mark_cell >= 0) {
        c[14] = float(S.mark_cell & 255); c[15] = float((S.mark_cell >> 8) & 255); c[16] = float((S.mark_cell >> 16) & 255);
    } else {
        c[14] = c[15] = c[16] = -1.0f;
    }
    c[17] = float(S.mark_crack);
    c[18] = float(S.mark_col);
    c[19] = float(S.sky_high); c[20] = float(S.sky_low); c[21] = float(S.night);
    c[22] = float(S.lamp) * (1.0f / 256.0f);
    if (S.boxes_on) {   // the eye stands in the cell of a shape made of boxes (an open door): the one cell a walk does not try, so vox_see's second pass walks alone, from the eye
        const int64_t w = world_cell(fl_shr(S.endless ? S.cx : ex, 8), fl_shr(ey, 8), fl_shr(S.endless ? S.cz : ez, 8));
        c[23] = w > 0 && w < 128 && flags_boxes(S.blk[w].flags) ? 1.0f : 0.0f;
        if (w > 0 && w < 128 && flow_run_id(int(w))) c[23] = (ey & 255) >= (flow_level(fl_shr(S.endless ? S.cx : ex, 8), fl_shr(ey, 8), fl_shr(S.endless ? S.cz : ez, 8)) & 15) * 32 ? 1.0f : 0.0f;   // over running liquid in its own cell
    }
}

void latch_frame() {
    State& S = mut();
    if (!S.cells) return;
    const int64_t ex = S.endless ? S.cx : std::min<int64_t>(std::max<int64_t>(S.cx, 0), int64_t(S.sx) * 256 - 1);   // the window has no wall: sprites are in world places
    const int64_t ey = std::min<int64_t>(std::max<int64_t>(S.cy, 0), int64_t(S.sy) * 256 - 1);
    const int64_t ez = S.endless ? S.cz : std::min<int64_t>(std::max<int64_t>(S.cz, 0), int64_t(S.sz) * 256 - 1);
    const int64_t sn_y = sinq(S.yaw), cs_y = cosq(S.yaw), sn_p = sinq(S.pitch), cs_p = cosq(S.pitch);
    S.f_ex = ex; S.f_ey = ey; S.f_ez = ez; S.f_dist256 = S.sprite_dist * 256;
    S.f_fx = fl_shr(sn_y * cs_p, 14); S.f_fy = sn_p; S.f_fz = fl_shr(cs_y * cs_p, 14);
    S.f_rx = cs_y; S.f_rz = -sn_y;
    S.f_ux = -fl_shr(sn_y * sn_p, 14); S.f_uy = cs_p; S.f_uz = -fl_shr(cs_y * sn_p, 14);
    S.f_night = S.night; S.f_high = S.sky_high; S.f_low = S.sky_low; S.f_lamp = S.lamp; S.f_focal = S.focal;
    S.shaded = true;
}

// ------------------------------------------------------------------ the planner
int gpu_rows() {
    const State& S = state();
    if (!S.cells) return 0;
    const int rows = int((int64_t(S.sx) * S.sy * S.sz + kVoxRow - 1) / kVoxRow);
    return S.xl_on ? 2 * rows : rows;
}
// The bytes `first` .. `first` + `width` of the light plane (after the cells): the cells as the light sees them, a cross cell as the air it is with its light. A row of the
// texture is 2,048 of them; a piece of an endless world's 16 stripes are 1,024 each.
void fill_light_range(int64_t first, int64_t width) {
    State& S = mut();
    const int64_t n = int64_t(S.sx) * S.sy * S.sz, base = S.xl_off;
    if (!S.xl_on || first < 0) return;
    uint8_t* out = S.cells + base + first;
    const int64_t len = std::min<int64_t>(width, std::max<int64_t>(0, n - first));
    if (len > 0) std::memcpy(out, S.cells + first, size_t(len));
    if (len < width) std::memset(out + len, 0, size_t(width - len));
    bool cr[128];
    bool any = false;
    for (int v = 0; v < 128; ++v) any |= (cr[v] = v != 0 && S.blk[v].open);
    if (!any) return;
    const uint8_t* src = S.cells + first;
    for (int64_t k = 0; k < len; ++k) {   // the plants: the light's own byte for the block
        const uint8_t v = src[k];
        if (!(v & 0x80) && cr[v]) out[k] = uint8_t(S.xl[first + k] | 0x80);
    }
}
void fill_light_row(int r) { fill_light_range(int64_t(r) * kVoxRow - mut().xl_off, kVoxRow); }
// The 16 stripes of piece `slot` in the light plane (an endless world), each 1,024 bytes at a stride of 16,384
void fill_light_piece(int slot) {
    const int64_t px0 = (slot >> 4) * 16, pz0 = (slot & 15) * 16;
    for (int i = 0; i < 16; ++i) fill_light_range(((px0 + i) * 256 + pz0) * 64, 1024);
}
// A host that can send a part of a piece and a part of the map's rows says so (ec_vox_rects, the ops of kinds 4 and 5); one of before gets whole pieces and whole rows, as ever.
// With it, in an endless world: a piece that is still being made is not sent (no walk goes there: the ready count stops before it; before, it went up empty, then again in parts), and of a piece
// that is whole only the rectangle of columns that changed, the cells' plane only for blocks when the light has its own.
static bool g_rects = false;
void gpu_rects(bool on) { if (on != g_rects) { g_rects = on; gpu_reset(); } }   // (a host may say it before every plan)
namespace {
struct Planner {
    int rows = 0;
    bool made[3] = {false, false, false};
    uint32_t gen[3] = {0, 0, 0};
    std::vector<uint8_t> need[3];
    int need_n[3] = {0, 0, 0};
    struct Owed { uint16_t x[2] = {0, 0}, z[2] = {0, 0}; };   // of a piece: the rows of columns x and z that changed, [0] in the cells, [1] in the light's plane
    Owed owed[3][256];
    std::vector<uint8_t> mneed[3];   // map rows owed to a copy
    uint16_t mseg[3][kMapH] = {};    // ... and which 16 texels of each
    int mneed_n[3] = {0, 0, 0};
    bool once[3] = {false, false, false};   // the copy has been complete once (every row it owed was sent)
    int disp = -1, prev = -1, fill = -1;
    bool ready = false;
    std::vector<VoxOp> ops;
    int64_t last_calls = 0, last_bytes = 0, calls = 0, bytes = 0, plans = 0;
    void forget() {
        for (int c = 0; c < 3; ++c) { made[c] = false; gen[c] = 0; need[c].assign(4096, 0); need_n[c] = 0; mneed[c].assign(kMapH, 0); mneed_n[c] = 0; }
        for (int c = 0; c < 3; ++c) { once[c] = false; for (Owed& o : owed[c]) o = Owed(); std::memset(mseg[c], 0, sizeof mseg[c]); }
        disp = prev = fill = -1;
        ready = false;
    }
};
Planner P;

// The map rows a world's walks can read: the rows of its columns, rounded up to whole groups, and the rows of its groups. The rest of the 320 rows is never
// read (a walk ends when it leaves the groups of the world), so a small world does not owe them to a copy.
bool map_row_used(int r) {
    const int gnx = (state().sx + 3) >> 2;
    return r < gnx * 4 || (r >= 256 && r < 256 + gnx) || (r >= kFlowRow0 && r < kFlowRow0 + state().sx && flow_on());
}

bool behind(int c) {
    if (!P.made[c] || P.need_n[c] > 0 || P.mneed_n[c] > 0) return true;
    if (state().endless) {
        for (int u = 0; u < 256; ++u)
            if (g_piece_stamp[u] > P.gen[c] && (!g_rects || win_slot_whole(u))) return true;
    } else
        for (int r = 0; r < P.rows; ++r)
            if (g_row_stamp[r] > P.gen[c]) return true;
    for (int r = 0; r < kMapH; ++r)
        if (g_map_stamp[r] > P.gen[c] && map_row_used(r)) return true;
    return false;
}
}  // namespace

int gpu_plan(int budget) {
    P.ops.clear();
    P.last_calls = P.last_bytes = 0;
    const State& S = state();
    if (!S.cells) { P.forget(); P.rows = 0; return 0; }
    heights_sync();   // the map first: its stamps are below the one this plan takes
    const int rows = gpu_rows();
    if (P.need[0].empty()) P.forget();
    if (rows != P.rows) { P.forget(); P.rows = rows; }
    const bool E = S.endless;
    const uint32_t V = g_stamp++;
    ++P.plans;
    if (P.fill < 0) {   // start on the copy that is behind and that no frame in flight can still be reading
        int cand = -1;
        for (int c = 0; c < 3; ++c) {
            if (c == P.disp || c == P.prev) continue;
            if (behind(c) && (cand < 0 || P.gen[c] < P.gen[cand])) cand = c;
        }
        P.fill = cand;
    }
    if (P.fill >= 0) {
        const int c = P.fill;
        if (!P.made[c]) {
            P.ops.push_back({0, c, 0, rows});
            P.made[c] = true;
            P.gen[c] = 0;
            std::fill(P.need[c].begin(), P.need[c].end(), uint8_t(0));
            for (int r = 0; r < (E ? 256 : rows); ++r) P.need[c][size_t(r)] = 1;
            P.need_n[c] = E ? 256 : rows;
            if (E) for (int u = 256; u < 4096; ++u) P.need[c][size_t(u)] = 0;
            P.mneed_n[c] = 0;
            for (int r = 0; r < kMapH; ++r) { P.mneed[c][size_t(r)] = map_row_used(r) ? 1 : 0; P.mneed_n[c] += P.mneed[c][size_t(r)]; P.mseg[c][r] = 0xFFFF; }
            for (Planner::Owed& o : P.owed[c]) { o.x[0] = o.x[1] = o.z[0] = o.z[1] = 0xFFFF; }
        }
        if (E && g_rects) {
            for (int u = 0; u < 256; ++u) {
                Planner::Owed& o = P.owed[c][u];
                uint8_t& n = P.need[c][size_t(u)];
                if (!win_slot_whole(u)) { if (n) { n = 0; --P.need_n[c]; } o = Planner::Owed(); continue; }   // (when it is whole all of it is stamped anew)
                if (g_piece_stamp[u] <= P.gen[c]) continue;
                for (int p = 0; p < 2; ++p) {
                    const uint32_t* t = p == 0 && S.xl_on ? g_piece_bcols[u] : g_piece_cols[u];
                    for (int k = 0; k < 16; ++k) { if (t[k] > P.gen[c]) o.x[p] |= uint16_t(1 << k); if (t[16 + k] > P.gen[c]) o.z[p] |= uint16_t(1 << k); }
                }
                if (!n && (o.x[0] | o.x[1]) != 0) { n = 1; ++P.need_n[c]; }
            }
        } else if (E) {
            for (int u = 0; u < 256; ++u)
                if (g_piece_stamp[u] > P.gen[c] && !P.need[c][size_t(u)]) { P.need[c][size_t(u)] = 1; ++P.need_n[c]; }
        } else
            for (int r = 0; r < rows; ++r)
                if (g_row_stamp[r] > P.gen[c] && !P.need[c][size_t(r)]) { P.need[c][size_t(r)] = 1; ++P.need_n[c]; }
        for (int r = 0; r < kMapH; ++r)
            if (g_map_stamp[r] > P.gen[c] && map_row_used(r)) {
                if (!P.mneed[c][size_t(r)]) { P.mneed[c][size_t(r)] = 1; ++P.mneed_n[c]; P.mseg[c][r] = 0; }
                for (int k = 0; k < 16; ++k) if (g_map_seg[r][k] > P.gen[c]) P.mseg[c][r] |= uint16_t(1 << k);
            }
        P.gen[c] = V;
        int64_t room = budget < kVoxRow ? kVoxRow : budget;   // at least one row a frame, or a big change never ends
        int r = 0;
        if (E && g_rects) {
            for (int u = 0; u < 256 && P.need_n[c] > 0 && room > 0; ++u) {
                if (!P.need[c][size_t(u)]) continue;
                Planner::Owed& o = P.owed[c][u];
                for (int p = 0; p < (S.xl_on ? 2 : 1); ++p) {
                    if (o.x[p] == 0 || o.z[p] == 0) continue;
                    int x0 = 0, x1 = 15, z0 = 0, z1 = 15;
                    while (!(o.x[p] >> x0 & 1)) ++x0;
                    while (!(o.x[p] >> x1 & 1)) --x1;
                    while (!(o.z[p] >> z0 & 1)) ++z0;
                    while (!(o.z[p] >> z1 & 1)) --z1;
                    if (p == 1) for (int x = x0; x <= x1; ++x) fill_light_range(((int64_t(u >> 4) * 16 + x) * 256 + (u & 15) * 16 + z0) * 64, int64_t(z1 - z0 + 1) * 64);
                    const bool whole = (x1 - x0 + 1) * (z1 - z0 + 1) == 256;
                    P.ops.push_back(whole ? VoxOp{3, c, u, p} : VoxOp{4, c, u | p << 8, x0 | x1 << 4 | z0 << 8 | z1 << 12});
                    const int64_t n = int64_t(x1 - x0 + 1) * (z1 - z0 + 1) * 64;
                    room -= n;
                    P.last_bytes += n;
                }
                o = Planner::Owed();
                P.need[c][size_t(u)] = 0;
                --P.need_n[c];
            }
            r = rows;
        } else if (E) {   // an endless world goes up by pieces: a rectangle of 1,024 x 16 texels each (and the same of the light plane), one op each
            for (int u = 0; u < 256 && P.need_n[c] > 0 && room > 0; ++u) {
                if (!P.need[c][size_t(u)]) continue;
                P.ops.push_back({3, c, u, 0});
                room -= 16384;
                P.last_bytes += 16384;
                if (S.xl_on) {
                    fill_light_piece(u);
                    P.ops.push_back({3, c, u, 1});
                    room -= 16384;
                    P.last_bytes += 16384;
                }
                P.need[c][size_t(u)] = 0;
                --P.need_n[c];
            }
            r = rows;   // (the loop for rows below is for the bounded worlds)
        }
        while (r < rows && P.need_n[c] > 0 && room > 0) {
            if (!P.need[c][size_t(r)]) { ++r; continue; }
            int e = r;   // the run: needed rows, joined over a gap of one row (fewer calls)
            for (int k = r + 1; k < rows && k <= e + 2; ++k)
                if (P.need[c][size_t(k)]) e = k;
            int len = e - r + 1;
            if (int64_t(len) * kVoxRow > room) len = int(std::max<int64_t>(1, room / kVoxRow));
            P.ops.push_back({1, c, r, len});
            for (int k = r; k < r + len; ++k) fill_light_row(k);   // the rows of the light plane are made as they are sent
            for (int k = r; k < r + len; ++k)
                if (P.need[c][size_t(k)]) { P.need[c][size_t(k)] = 0; --P.need_n[c]; }
            room -= int64_t(len) * kVoxRow;
            P.last_bytes += int64_t(len) * kVoxRow;
            r += len;
        }
        r = 0;   // then the map's rows, out of the same budget
        if (E && g_rects) {   // of each row the 16 texels that changed: rows one after the other that owe the same are one rectangle
            for (; r < kMapH && P.mneed_n[c] > 0 && room > 0; ++r) {
                if (!P.mneed[c][size_t(r)]) continue;
                const uint16_t m = P.mseg[c][r];
                int e = r + 1;
                while (e < kMapH && P.mneed[c][size_t(e)] && P.mseg[c][e] == m) ++e;
                for (int k = 0; k < 16;) {
                    if (!(m >> k & 1)) { ++k; continue; }
                    int j = k;
                    while (j + 1 < 16 && (m >> (j + 1) & 1)) ++j;
                    P.ops.push_back({5, c, r, (e - r) | k << 16 | (j - k + 1) << 24});
                    const int64_t n = int64_t(e - r) * (j - k + 1) * 64;
                    room -= n;
                    P.last_bytes += n;
                    k = j + 1;
                }
                for (int k = r; k < e; ++k) { P.mneed[c][size_t(k)] = 0; P.mseg[c][k] = 0; --P.mneed_n[c]; }
                r = e - 1;
            }
            r = kMapH;
        }
        while (r < kMapH && P.mneed_n[c] > 0 && room > 0) {
            if (!P.mneed[c][size_t(r)]) { ++r; continue; }
            int e = r;
            for (int k = r + 1; k < kMapH && k <= e + 2; ++k)
                if (P.mneed[c][size_t(k)]) e = k;
            int len = e - r + 1;
            if (int64_t(len) * kMapRow > room) len = int(std::max<int64_t>(1, room / kMapRow));
            P.ops.push_back({2, c, r, len});
            for (int k = r; k < r + len; ++k)
                if (P.mneed[c][size_t(k)]) { P.mneed[c][size_t(k)] = 0; --P.mneed_n[c]; }
            room -= int64_t(len) * kMapRow;
            P.last_bytes += int64_t(len) * kMapRow;
            r += len;
        }
        if (P.need_n[c] == 0 && P.mneed_n[c] == 0) {
            P.once[c] = true;
            if (P.disp != c) P.prev = P.disp;
            P.disp = c;
            P.fill = -1;
        }
    }
    P.last_calls = int64_t(P.ops.size());
    P.calls += P.last_calls;
    P.bytes += P.last_bytes;
    P.ready = P.disp >= 0 && !behind(P.disp);
    shade_limit_ready(P.disp >= 0 ? P.gen[P.disp] : 1);   // the chip draws from that copy: what it holds is what the calls of an endless world may see
    return int(P.ops.size());
}
int gpu_op_count() { return int(P.ops.size()); }
VoxOp gpu_op(int i) { return (i >= 0 && size_t(i) < P.ops.size()) ? P.ops[size_t(i)] : VoxOp(); }
int gpu_display() { return P.disp; }
uint32_t gpu_display_gen() { return P.disp >= 0 ? P.gen[P.disp] : 1; }
bool gpu_ready() { return P.ready; }
bool gpu_settled() { return P.ready && P.once[0] && P.once[1] && P.once[2]; }
void gpu_reset() { P.forget(); P.rows = 0; sun_resend(); }   // (the sun map's textures died with the rest)
int64_t gpu_stat(int which) {
    switch (which) {
    case 0: return P.last_calls;
    case 1: return P.last_bytes;
    case 2: return P.calls;
    case 3: return P.bytes;
    case 4: return P.plans;
    case 5: return P.rows;
    default: return 0;
    }
}

}  // namespace ember::console::vox

// ------------------------------------------------------------------ the ABI
using namespace ember::console;

// 12 the look table's height in rows (its width is 256)
// 0 a world exists, 1 2 3 its sides, 4 the highest block (y + 1), 5 rows of 2,048 bytes, 6 the version of the look table, 7 the copy to draw from
// (-1: none yet), 8 the drawn copy holds every change made before the last plan (1/0)
EC_API int ec_vox_info(int which) {
    const vox::State& S = vox::state();
    switch (which) {
    case 0: return S.cells ? 1 : 0;
    case 1: return S.sx;
    case 2: return S.sy;
    case 3: return S.sz;
    case 4: return vox::world_top();
    case 5: return S.cells ? vox::gpu_rows() : 0;
    case 6: return int(vox::look_version());
    case 12: return vox::kLookH;
    case 7: return vox::gpu_display();
    case 8: return vox::gpu_ready() ? 1 : 0;
    case 11: return vox::gpu_settled() ? 1 : 0;
    case 10: return int(vox::land_step_worst_ns_take() / 1000);   // the longest land_step call since the last look, in microseconds
    case 13: return vox::flow_on() ? 1 : 0;   // liquids run in this cart; 14 .. 21 (since the start of the cart): cells looked at, waves, blocks written, states written, cells of basins, ticks that worked, their microseconds in all, the worst (since the last look)
    case 14: return int(vox::flow_stat().looks);
    case 15: return int(vox::flow_stat().waves);
    case 16: return int(vox::flow_stat().wrote);
    case 17: return int(vox::flow_stat().levels);
    case 18: return int(vox::flow_stat().basin);
    case 19: return int(vox::flow_stat().ticks);
    case 20: return int(vox::flow_stat().ns / 1000);
    case 21: { const int64_t w = vox::flow_stat().worst_ns; vox::flow_stat().worst_ns = 0; return int(w / 1000); }
    case 9: { int64_t u = 0; return S.cells && S.endless ? int(std::min<int64_t>(vox::ready_radius(&u), 128)) : 0; }
    default: return 0;
    }
}
EC_API const uint8_t* ec_vox_cells(void) { return vox::state().cells; }
// the map of heights, 256 x 320 texels of 4 bytes (console_vox_gpu.hpp): always this size, kept by the core; the bytes of the planner's kind 2 ops
EC_API int ec_vox_boxes(void) {   // (the copy on the chip may still hold a shape that was just taken away)
    if (!vox::state().boxes_on && !vox::state().clear_on) return 0;
    if (!vox::boxes_in_view() && !vox::boxes_in_view(true) && vox::gpu_ready()) return 0;
    float c[vox::kCamValues];
    vox::camera(c);
    return c[23] > 0.5f ? 2 : 1;
}
EC_API int ec_vox_clear(void) {   // 1 while a clear block (glass, ice) may be in view: the second pass takes the text of ec_see_glsl_clear and bends the rays; else 0
    if (!vox::state().clear_on) return 0;
    return vox::boxes_in_view(true) || !vox::gpu_ready() ? 1 : 0;
}
EC_API const uint8_t* ec_vox_heights(void) { return vox::heights_data(); }
EC_API const uint8_t* ec_vox_look(void) {
    static std::vector<uint8_t> buf;
    static uint32_t ver = 0;
    if (buf.empty() || ver != vox::look_version()) {
        buf.assign(size_t(vox::kLookW) * vox::kLookH, 0);
        vox::look_pack(buf.data());
        ver = vox::look_version();
    }
    return buf.data();
}
EC_API int ec_vox_plan(int budget) { return vox::gpu_plan(budget); }
// 0 kind (0 make the copy's texture, 2,048 wide and `rows` high, R8UI, no data, and its map textures, 256 x 320 RGBA8UI (u_vh), no data; 1 upload cell rows;
// 2 upload map rows: rows `row`.. of ec_vox_heights(), 1,024 bytes a row), 1 copy, 2 first row, 3 rows
EC_API int ec_vox_op(int i, int which) {
    const vox::VoxOp o = vox::gpu_op(i);
    switch (which) {
    case 0: return o.kind;
    case 1: return o.copy;
    case 2: return o.row;
    case 3: return o.rows;
    default: return 0;
    }
}
EC_API void ec_vox_gpu_reset(void) { vox::gpu_reset(); }
// 1: this host can carry out the ops of kinds 4 and 5 (a part of a piece, a part of the map's rows: see console_vox_gpu.hpp VoxOp); every copy is then owed anew. A host that never asks gets kinds 0 to 3
EC_API void ec_vox_rects(int on) { vox::gpu_rects(on != 0); }
// 0 calls in the last plan, 1 bytes in it, 2 calls in all, 3 bytes in all, 4 plans, 5 rows of the world
EC_API int ec_vox_stat(int which) { return int(std::min<int64_t>(vox::gpu_stat(which), 2147483647)); }

// ------------------------------------------------------------------ vox_see in a world with a far map
namespace ember::console::vox {
void far_set_near(int blocks) { g_far_near = std::min(std::max(blocks, 8), 127); }
void see_far(float fx, float fy, float fz, float dx, float dy, float dz, float reach, float dth, WalkHit* h) {
    *h = WalkHit();
    h->far = reach;
    const State& S = state();
    WalkCtx C{S, 0, 0, 0, 0, 0, nullptr};
    if (!walk_ctx(C, S)) return;
    reach = std::min(reach, 1.0e5f);
    if (!numbers_ok(fx, fy, fz, dx, dy, dz, reach) || fy < 0.0f) return;
    const int* E = end_now();
    const int ncap = (E[7] >> 8) & 255;
    const bool far_on = S.endless && (E[7] & 255) != 0;
    const float rn = far_on ? std::min(reach, float(ncap) - float(kFarBand) * dth) : reach;
    VH v;
    seek(C, fx, fy, fz, dx, dy, dz, rn, 0.0f, kSeeGroups, v);
    note_pane(h, v.id != 0 ? v.t : 0.0f);
    if (v.id != 0) {
        h->id = v.id & 255; h->kind = (v.id >> 8) & 255; h->inner = v.id >> 16; h->x = v.cx; h->y = v.cy; h->z = v.cz; h->side = v.side; h->far = v.t; h->u = v.u; h->v = v.v;
        return;
    }
    if (!far_on || g_pane.word != 0) return;   // (behind a pane the look has ended long before)
    const float qx = dx >= 0.0f ? 1.0f : 0.0f, qz = dz >= 0.0f ? 1.0f : 0.0f;
    const float ix = 1.0f / (std::max(std::fabs(dx), 0.000001f) * (qx * 2.0f - 1.0f));
    const float iz = 1.0f / (std::max(std::fabs(dz), 0.000001f) * (qz * 2.0f - 1.0f));
    const float t0 = std::max(std::min(rn, C.square_exit(fx, fz, qx, qz, ix, iz)), 0.0f);
    FarHit fh;
    if (!far_walk(fx, fy, fz, dx, dy, dz, t0, reach, E, &fh)) return;
    if (fh.dcx < 0 || fh.dcz < 0 || fh.dcx > 255 || fh.dcz > 255) return;   // (the pass packs the cell beside the eye's in 8 bits)
    {   // the pass packs the hit's distance with the low nine bits cleared (they carry the cell's sun byte and its lamp bit): the same here
        uint32_t tb; std::memcpy(&tb, &fh.t, 4); tb &= ~511u; std::memcpy(&fh.t, &tb, 4);
    }
    const float px = fx + dx * fh.t, py = fy + dy * fh.t, pz = fz + dz * fh.t;
    const float rx = (px - float(fh.cx * 4)) * 0.25f, rz = (pz - float(fh.cz * 4)) * 0.25f, ry = py - float(fh.y);
    h->id = fh.id; h->kind = block_flags(fh.id); h->x = fh.cx * 4; h->y = fh.y; h->z = fh.cz * 4; h->side = fh.side; h->far = fh.t; h->land = 1; h->farx = fh.sun | (fh.lamp >= 128 ? 256 : 0);
    h->u = std::min(std::max(fh.side == 1 ? rz : rx, 0.0f), 0.999f);
    h->v = std::min(std::max((fh.side == 1 || fh.side == 2) ? 0.999f - ry : rz, 0.0f), 0.999f);
}
}  // namespace ember::console::vox

// ------------------------------------------------------------------ the far map for a host (console_vox_far.hpp)
// 0 a far map is kept (an endless world whose cart has an @far function), 1 its stamp (raised when a texel changes), 2 the cells all valid round the eye (-1 none),
// 3 of them not coarse, 4 the bytes of ec_far_data (256 x 288 RGBA8UI texels), 5 the near view in blocks, 6 the most a tick spent on the map in microseconds since the last look
// A page of before the rectangles may stand in a browser's store beside this module. It takes two bytes a cell (height, block) and asks ec_far_rows, which no other host does: from its first question on it
// gets the map in that form, all of it once, and draws the far land as it did. ec_far_rects ends that.
static bool g_far_two = false;
static uint32_t g_far_two_from = 0;   // the stamp at that question: what the page holds up to there was read in the wrong form
EC_API int ec_far_info(int which) {
    switch (which) {
    case 0: return vox::far_active() && vox::state().endless ? 1 : 0;
    case 1: return int(vox::far_stamp());
    case 2: return vox::far_ok_cells();
    case 3: return vox::far_ok_exact();
    case 4: return g_far_two ? vox::kFarBytes / 2 : vox::kFarBytes;
    case 5: return vox::g_far_near;
    case 6: return int(vox::far_worst_ns_take() / 1000);
    default: return 0;
    }
}
EC_API const uint8_t* ec_far_data(void) {
    if (!g_far_two) return vox::far_data();
    static uint8_t two[vox::kFarBytes / 2];
    const uint8_t* d = vox::far_data();
    for (int i = 0; i < vox::kFarBytes / 4; ++i) { two[i * 2] = d[i * 4]; two[i * 2 + 1] = d[i * 4 + 1]; }
    return two;
}
// the rectangles of the texture that changed since the stamp `seen` (console_vox_far.hpp far_rects): ec_far_rects(seen) says how many (0 none, -1 the whole map), then
// ec_far_rect_data() their x, y, width and height, four ints each
static vox::FarRect g_rects[256];
static int g_rect_ints[256 * 4];
static int g_nrects = 0;
EC_API int ec_far_rects(int seen) {
    g_far_two = false;
    g_nrects = vox::far_rects(uint32_t(seen), g_rects, 256);
    for (int i = 0; i < g_nrects; ++i) { g_rect_ints[i * 4] = g_rects[i].x; g_rect_ints[i * 4 + 1] = g_rects[i].y; g_rect_ints[i * 4 + 2] = g_rects[i].w; g_rect_ints[i * 4 + 3] = g_rects[i].h; }
    return g_nrects;
}
EC_API const int* ec_far_rect_data(void) { return g_rect_ints; }   // x, y, w, h of each rectangle ec_far_rects counted
// the rows of the texture that changed since the stamp `seen`: which 0 the first, 1 how many (0: none); for a page of before the rectangles (g_far_two)
EC_API int ec_far_rows(int seen, int which) {
    if (!g_far_two) { g_far_two = true; g_far_two_from = vox::far_stamp(); }
    if (uint32_t(seen) <= g_far_two_from) return which == 0 ? 0 : vox::kFarRows;
    int first = 0;
    const int n = vox::far_dirty_rows(uint32_t(seen), &first);
    return which == 0 ? first : n;
}
// 0 the near view in blocks (8 to 127), 1 tests only: the far map's controls (console_vox_far.hpp far_test_knob)
EC_API void ec_far_set(int which, int value) {
    if (which == 0) vox::far_set_near(value);
    else if (which == 1) vox::far_test_knob(value);
}
