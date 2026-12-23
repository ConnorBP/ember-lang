// The block spike's test world (console/spike/blocks/src/world.ember, tl_main.ember on feat/block-game-spike) in C++, with its light.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>

#include "art.inc"

struct World {
  int sx = 64, sy = 32, sz = 64;
  std::vector<uint8_t> c;                       // (x * sz + z) * sy + y; a block id, or 128 | lamp << 3 | sky
  size_t at(int x, int y, int z) const { return ((size_t)x * sz + z) * sy + y; }
  bool in(int x, int y, int z) const { return x >= 0 && y >= 0 && z >= 0 && x < sx && y < sy && z < sz; }
};

static int64_t hash2(int64_t i, int64_t j) {
  int64_t h = (i * 374761393 + j * 668265263 + 1013904223) & 0x7fffffff;
  h = ((h ^ (h >> 13)) * 1274126177) & 0x7fffffff;
  return (h ^ (h >> 16)) & 0xffff;
}
static int64_t height_at(int64_t x, int64_t z) {
  auto lat = [](int64_t i, int64_t j) { return hash2(i, j) & 15; };
  const int64_t gx = x >> 3, gz = z >> 3, fx = x & 7, fz = z & 7;
  const int64_t top = lat(gx, gz) * (8 - fx) + lat(gx + 1, gz) * fx, bot = lat(gx, gz + 1) * (8 - fx) + lat(gx + 1, gz + 1) * fx;
  int64_t h = 4 + ((top * (8 - fz) + bot * fz) >> 6);
  const int64_t dx = x - 44, dz = z - 20;
  h = std::max(h, 24 - (dx * dx + dz * dz) / 10);
  if (x <= 13 && z >= 34 && z <= 53) h = 6;
  if (x >= 22 && x <= 30 && z >= 42 && z <= 50) h = 10;
  return h;
}

inline World spike_world() {                    // the ids only (0 = air), as the cart's g_vox
  World w;
  w.c.assign(131072, 0);
  auto put = [&](int64_t x, int64_t y, int64_t z, int m) { if (w.in((int)x, (int)y, (int)z)) w.c[w.at((int)x, (int)y, (int)z)] = (uint8_t)m; };
  auto get = [&](int64_t x, int64_t y, int64_t z) { return (int)w.c[w.at((int)x, (int)y, (int)z)]; };
  for (int x = 0; x < 64; ++x)
    for (int z = 0; z < 64; ++z) {
      const int64_t h = height_at(x, z), ur = std::max<int64_t>(h - 3, 0);
      for (int64_t y = 0; y < ur; ++y) put(x, y, z, 3);
      for (int64_t y = ur; y < h - 1; ++y) put(x, y, z, 2);
      put(x, h - 1, z, h <= 9 ? 4 : 1);
      for (int64_t y = h; y < 8; ++y) put(x, y, z, 5);
    }
  for (int x = 29; x <= 46; ++x)
    for (int y = 8; y <= 14; ++y)
      for (int z = 17; z <= 23; ++z) if ((y - 11) * (y - 11) + (z - 20) * (z - 20) <= 5) put(x, y, z, 0);
  for (int y = 11; y < 31; ++y) { put(40, y, 20, 0); put(41, y, 20, 0); }
  for (int x = 44; x <= 49; ++x)
    for (int y = 7; y <= 15; ++y)
      for (int z = 16; z <= 24; ++z) if (get(x, y, z) == 3 && (hash2(x * 31 + y, z) & 3) == 0) put(x, y, z, 8);
  for (int x = 12; x <= 16; ++x) for (int z = 36; z <= 52; ++z) for (int y = 6; y < 17; ++y) put(x, y, z, 3);
  for (int x = 9; x <= 11; ++x) for (int z = 38; z <= 50; ++z) { put(x, 11, z, 3); put(x, 12, z, 2); }
  auto tree = [&](int x, int z) {
    const int64_t h = height_at(x, z), th = 4 + (hash2(x, z) & 1);
    for (int64_t y = h; y < h + th; ++y) put(x, y, z, 6);
    for (int dx = -2; dx <= 2; ++dx) for (int dz = -2; dz <= 2; ++dz) for (int dy = -1; dy <= 1; ++dy)
      if (std::abs(dx) + std::abs(dz) + std::abs(dy) <= 3 && !(dx == 0 && dz == 0 && dy < 1)) put(x + dx, h + th + dy, z + dz, 7);
  };
  tree(20, 12); tree(12, 24); tree(33, 36); tree(54, 44);
  for (int x = 24; x <= 28; ++x)
    for (int z = 44; z <= 48; ++z) {
      const bool wall = x == 24 || x == 28 || z == 44 || z == 48;
      for (int y = 10; y < 14; ++y) {
        if (y == 13) put(x, y, z, 9);
        else if (wall && !(x == 24 && z == 46 && y < 12)) put(x, y, z, 9);
      }
    }
  put(34, 11, 17, 10); put(42, 9, 21, 10); put(26, 12, 46, 10); put(12, 8, 44, 10); put(21, height_at(21, 45), 45, 10);
  for (int x = 0; x < 64; ++x) for (int z = 0; z < 64; ++z) for (int y = 9; y < 12; ++y)
    if (get(x, y, z) == 1 && (hash2(x >> 2, z >> 2) & 3) == 0 && (hash2(x, z) & 7) != 0) put(x, y, z, 11);
  return w;
}
inline uint32_t world_fnv(const World& w) {     // the cart traces the same number at start
  uint32_t h = 2166136261u;
  for (uint8_t b : w.c) { h ^= b; h *= 16777619u; }
  return h;
}

// Copies the 64 x 32 x 64 tile over a bigger world and lights it: sky 0..7 falls straight down without loss, lamps 0..15.
inline World lit_world(const World& t, int sx, int sy, int sz) {
  World w;
  w.sx = sx; w.sy = sy; w.sz = sz;
  w.c.assign((size_t)sx * sy * sz, 0x80);
  for (int x = 0; x < sx; ++x) for (int z = 0; z < sz; ++z) for (int y = 0; y < std::min(sy, 32); ++y) {
    const uint8_t v = t.c[t.at(x & 63, y, z & 63)];
    if (v) w.c[w.at(x, y, z)] = v;
  }
  struct P { short x, y, z; };
  std::vector<P> q;
  static const int D[6][3] = {{0, -1, 0}, {0, 1, 0}, {1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}};
  auto run = [&](int shift, int mask, bool sky) {
    for (size_t h = 0; h < q.size(); ++h) {
      const P p = q[h];
      const uint8_t v = w.c[w.at(p.x, p.y, p.z)];
      const int l = (v & 0x80) ? (v >> shift) & mask : 14;   // a lamp gives 14
      for (int k = 0; k < 6; ++k) {
        const int x = p.x + D[k][0], y = p.y + D[k][1], z = p.z + D[k][2];
        if (!w.in(x, y, z)) continue;
        uint8_t& n = w.c[w.at(x, y, z)];
        const int nl = sky && k == 0 && l == 7 ? 7 : l - 1;
        if (!(n & 0x80) || nl <= ((n >> shift) & mask)) continue;
        n = (uint8_t)((n & ~(mask << shift)) | (nl << shift));
        q.push_back({(short)x, (short)y, (short)z});
      }
    }
    q.clear();
  };
  for (int x = 0; x < sx; ++x) for (int z = 0; z < sz; ++z) if (w.c[w.at(x, sy - 1, z)] & 0x80) { w.c[w.at(x, sy - 1, z)] |= 7; q.push_back({(short)x, (short)(sy - 1), (short)z}); }
  run(0, 7, true);
  for (int x = 0; x < sx; ++x) for (int z = 0; z < sz; ++z) for (int y = 0; y < sy; ++y) if (w.c[w.at(x, y, z)] == 10) q.push_back({(short)x, (short)y, (short)z});
  run(3, 15, false);
  return w;
}

// The coarse occupancy: one byte per 4x4x4 cells, same axis order.
inline std::vector<uint8_t> bricks(const World& w) {
  const int bx = w.sx / 4, by = w.sy / 4, bz = w.sz / 4;
  std::vector<uint8_t> b((size_t)bx * by * bz, 0);
  for (int x = 0; x < w.sx; ++x) for (int z = 0; z < w.sz; ++z) for (int y = 0; y < w.sy; ++y)
    if (!(w.c[w.at(x, y, z)] & 0x80)) b[((size_t)(x / 4) * bz + z / 4) * by + y / 4] = 1;
  return b;
}

struct Tables { uint8_t tex[24][256]; uint8_t blk[4][64]; uint8_t lut[128]; };
inline Tables tables() {
  Tables T = {};
  auto common = [](const uint8_t* c, int n) {
    int h[16] = {}, best = 0;
    for (int i = 0; i < n; ++i) ++h[c[i]];
    for (int i = 1; i < 16; ++i) if (h[i] > h[best]) best = i;
    return (uint8_t)best;
  };
  for (int t = 0; t < kTiles; ++t) {
    uint8_t a[64];
    for (int i = 0; i < 64; ++i) a[i] = (uint8_t)(kArt[t][i] <= '9' ? kArt[t][i] - '0' : kArt[t][i] - 'a' + 10);
    const uint8_t mc = common(a, 64);
    for (int i = 0; i < 64; ++i) { T.tex[i >> 3][t * 8 + (i & 7)] = a[i]; T.tex[16 + (i >> 3)][t * 8 + (i & 7)] = mc; }
    for (int by = 0; by < 4; ++by) for (int bx = 0; bx < 4; ++bx) {
      uint8_t alt[4];
      int na = 0;
      for (int k = 0; k < 4; ++k) { const uint8_t q = a[(by * 2 + (k >> 1)) * 8 + bx * 2 + (k & 1)]; if (q != mc) alt[na++] = q; }
      const uint8_t c = na >= 3 ? common(alt, na) : mc;
      for (int k = 0; k < 4; ++k) T.tex[8 + by * 2 + (k >> 1)][t * 8 + bx * 2 + (k & 1)] = c;
    }
  }
  for (const Blk& b : kBlk) {
    const uint8_t g = b.emit ? 128 : 0;
    T.blk[0][b.id] = T.blk[2][b.id] = (uint8_t)(b.side | g); T.blk[1][b.id] = (uint8_t)(b.top | g); T.blk[3][b.id] = (uint8_t)(b.bottom | g);
  }
  static const int kSky[8] = {0, 14, 24, 33, 41, 48, 54, 60};
  static const int kTorch[16] = {0, 4, 8, 12, 17, 22, 27, 32, 37, 42, 47, 51, 55, 58, 60, 60};
  for (int i = 0; i < 128; ++i) T.lut[i] = (uint8_t)(((60 - std::max(kSky[i & 7], kTorch[i >> 3])) * 88) / 60);
  return T;
}

// The spike's camera path (768 places in six stations) and its six fixed views.
struct Cam { double x, y, z, yaw, pitch; };     // blocks; 1024 units to a turn
inline double surface(const World& t, int x, int z) {
  x = std::min(63, std::max(0, x)); z = std::min(63, std::max(0, z));
  int y = 31;
  while (y > 0 && t.c[t.at(x, y, z)] == 0) --y;
  return y + 1;
}
inline Cam cam_path(const World& t, int p) {
  static const double X0[6] = {2560, 11264, 11264, 6912, 512, 5376}, Z0[6] = {2560, 5120, 4096, 5120, 11264, 11776}, Y0[6] = {0, 0, 6784, 2944, 2458, 3584};
  static const double X1[6] = {7680, 11264, 11264, 11008, 1536, 5376}, Z1[6] = {6144, 5120, 4096, 5120, 11264, 11776};
  static const double W0[6] = {156, 0, 0, 256, 256, 256}, W1[6] = {156, 1024, 96, 256, 256, 256}, P0[6] = {-28, -14, -28, 0, 0, -200}, P1[6] = {-28, -14, -28, 0, 85, 200};
  static const bool F[6] = {true, true, false, false, false, false};
  const int s = (p >> 7) % 6;
  const double k = (p & 127) / 128.0;
  auto L = [&](const double* a, const double* b) { return a[s] + (b[s] - a[s]) * k; };
  Cam c = {L(X0, X1) / 256, Y0[s] / 256, L(Z0, Z1) / 256, L(W0, W1), L(P0, P1)};
  if (F[s]) c.y = surface(t, (int)c.x, (int)c.z) + 2;
  return c;
}
inline Cam view_at(const World& t, int v) {
  static const double X[6] = {5120, 7680, 2560, 4736, 9216, 1664}, Y[6] = {0, 2918, 0, 3379, 2918, 2253}, Z[6] = {7680, 5120, 7680, 11776, 4915, 10368};
  static const double W[6] = {420, 256, 100, 256, 240, 100}, P[6] = {-60, -10, -20, -30, -50, 20};
  Cam c = {X[v] / 256, Y[v] / 256, Z[v] / 256, W[v], P[v]};
  if (Y[v] == 0) c.y = surface(t, (int)c.x, (int)c.z) + 2;
  return c;
}
