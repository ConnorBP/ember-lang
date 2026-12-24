// console/tests/halo_cpu_test.cpp: the halo on the processor (console/display/halo_cpu.hpp, plan_ARM_SPEED.md P1 and P1n).
//   1. cells_neon() against cells_plain(): the 160x144 colours, the "does anything glow" answer, the light of every texel (the very same floats) and
//      the halo made from it are equal byte for byte. Where there is no NEON (x64, EMBER_KERN_PLAIN) both sides are the twin and the test still runs.
//   2. both against the first version (console/tests/halo_reference.hpp): the cells byte for byte, the halo to within 1 of 255.
//   3. guard bytes on both sides of every output, a table that changes between calls, "no light wanted".
// Random pictures (sparse glow, solid, noise, light planes with runs, out-of-range plane bytes, level 0 and 100) in every look of the console and in Calm's
// weaker glow. Usage: halo_cpu_test [--rounds N]. Under QEMU in CI and once on the handheld.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "../display/halo_cpu.hpp"
#include "halo_reference.hpp"

using namespace ember::display;

static int g_checks = 0, g_fails = 0;
static void ok(bool cond, const std::string& what) {
  ++g_checks;
  if (!cond) {
    ++g_fails;
    if (g_fails <= 40) std::printf("FAIL: %s\n", what.c_str());
  }
}
static uint32_t g_seed = 0x2545F491u;
static uint32_t rnd() { g_seed = g_seed * 1664525u + 1013904223u; return g_seed >> 8; }

// an output with 64 guard bytes before and after
struct Guarded {
  std::vector<uint8_t> raw;
  size_t n;
  explicit Guarded(size_t bytes) : raw(bytes + 128, 0xA5), n(bytes) {}
  uint8_t* data() { return raw.data() + 64; }
  uint32_t* words() { return reinterpret_cast<uint32_t*>(raw.data() + 64); }
  bool guards_ok() const {
    for (int i = 0; i < 64; ++i) if (raw[i] != 0xA5 || raw[64 + n + i] != 0xA5) return false;
    return true;
  }
  void fill(uint8_t v) { std::memset(data(), v, n); }
};

enum Kind { kNoise, kSparse, kSolidGlow, kSolidPlain, kFew, kKinds };

static void make_picture(int kind, std::vector<uint8_t>& fb, int glow_colour) {
  fb.resize(160 * 144);
  for (auto& v : fb) {
    switch (kind) {
      case kNoise: v = uint8_t(rnd()); break;                                   // the high nibble is ignored: the bytes are full range
      case kSparse: v = (rnd() % 40 == 0) ? uint8_t(glow_colour | (rnd() & 0xF0)) : uint8_t(1 + rnd() % 3); break;
      case kSolidGlow: v = uint8_t(glow_colour); break;
      case kSolidPlain: v = uint8_t(1); break;
      default: v = uint8_t(rnd() & 15); break;
    }
  }
  if (kind == kFew) for (int k = 0; k < 6; ++k) fb[rnd() % fb.size()] = uint8_t(glow_colour);
}

// a light plane: runs of one value (the smooth fields of real games), single odd bytes, and bytes over 100 (follow the backlight)
static void make_plane(std::vector<uint8_t>& p, int mode) {
  p.resize(160 * 144);
  size_t i = 0;
  while (i < p.size()) {
    size_t run = mode == 0 ? 1 + rnd() % 3 : mode == 1 ? 16 + rnd() % 200 : 1 + rnd() % 40;
    const uint32_t r = rnd() % 10;
    const uint8_t v = r < 2 ? uint8_t(101 + rnd() % 155) : r < 3 ? uint8_t(255) : uint8_t(rnd() % 101);
    for (; run && i < p.size(); --run, ++i) p[i] = v;
  }
}

static void check_picture(const std::string& what, const uint8_t* lut, const PresetDef& P, double k1, double k2, const std::vector<uint8_t>& fb,
                          const std::vector<uint8_t>* plane, int level, bool want, long& diff_halo, int& max_halo, long& halo_bytes) {
  HaloCpu plain, neon;
  HaloReference ref;
  Guarded cp(160 * 144 * 4), cn(160 * 144 * 4), cr(160 * 144 * 4), hp(80 * 72 * 4), hn(80 * 72 * 4), hr(80 * 72 * 4);
  cp.fill(0x11); cn.fill(0x22); cr.fill(0x33); hp.fill(0x44); hn.fill(0x55); hr.fill(0x66);
  const uint8_t* pl = plane ? plane->data() : nullptr;
  const bool a = plain.cells_plain(lut, fb.data(), level, pl, cp.words(), want);
#ifdef KERN_NEON
  const bool b = neon.cells_neon(lut, fb.data(), level, pl, cn.words(), want);
#else
  const bool b = neon.cells(lut, fb.data(), level, pl, cn.words(), want);
#endif
  const bool r = ref.cells(lut, fb.data(), level, pl, cr.words(), want);
  ok(cp.guards_ok() && cn.guards_ok() && cr.guards_ok(), what + ": no write outside the cells");
  ok(a == b && a == r, what + ": the answer 'anything glows' is the same");
  ok(std::memcmp(cp.data(), cn.data(), cp.n) == 0, what + ": the colours of the twin and the NEON version are equal");
  ok(std::memcmp(cp.data(), cr.data(), cp.n) == 0, what + ": the colours equal the reference");
  if (!want || !a) return;
  bool same_light = true;
  for (int y = 0; y < 72 && same_light; ++y) {
    same_light = plain.lit_row(y) == neon.lit_row(y);
    if (same_light && plain.lit_row(y))
      for (int c = 0; c < 3; ++c) same_light = same_light && std::memcmp(plain.light(c, y), neon.light(c, y), 80 * sizeof(float)) == 0;
  }
  ok(same_light, what + ": the light of the twin and of the NEON version are the same floats");
  plain.halo(P, k1, k2, hp.data());
  neon.halo(P, k1, k2, hn.data());
  ref.halo(P, k1, k2, hr.data());
  ok(hp.guards_ok() && hn.guards_ok() && hr.guards_ok(), what + ": no write outside the halo");
  ok(std::memcmp(hp.data(), hn.data(), hp.n) == 0, what + ": the halo of the twin and of the NEON version are equal");
  int mx = 0;
  for (size_t i = 0; i < hp.n; ++i) {
    const int d = std::abs(int(hp.data()[i]) - int(hr.data()[i]));
    mx = std::max(mx, d);
    if (d) ++diff_halo;
  }
  halo_bytes += (long)hp.n;
  max_halo = std::max(max_halo, mx);
  ok(mx <= 1, what + ": the halo is within 1 of the reference (largest difference " + std::to_string(mx) + ")");
  bool alpha = true;
  for (int i = 0; i < 80 * 72; ++i) alpha = alpha && hp.data()[i * 4 + 3] == 255;
  ok(alpha, what + ": the alpha of the halo is 255");
}

int main(int argc, char** argv) {
  int rounds = 60;
  for (int i = 1; i < argc; ++i)
    if (std::string(argv[i]) == "--rounds" && i + 1 < argc) rounds = std::atoi(argv[++i]);
#ifdef KERN_NEON
  std::printf("halo_cpu_test: NEON against the plain twin, %d rounds a look\n", rounds);
#else
  std::printf("halo_cpu_test: no NEON in this build; the twin against the reference, %d rounds a look\n", rounds);
#endif
  uint8_t pal[64];
  static uint8_t lut[kLutBytes];
  long diff_halo = 0, halo_bytes = 0;
  int max_halo = 0;
  std::vector<uint8_t> fb, plane;
  for (int look = 0; look < kPresetCount; ++look) {
    for (int round = 0; round < rounds; ++round) {
      // the console's glow table (colours 9 to 14 glow), or a random one
      uint8_t glow[32];
      std::memcpy(glow, kDefaultGlow, 32);
      if (round % 3 == 2) for (int i = 0; i < 16; ++i) glow[i] = uint8_t(rnd() % 4 == 0 ? rnd() % 97 : 0);
      for (int i = 0; i < 16; ++i) { pal[i * 4] = uint8_t(rnd()); pal[i * 4 + 1] = uint8_t(rnd()); pal[i * 4 + 2] = uint8_t(rnd()); pal[i * 4 + 3] = 255; }
      const PresetDef& P = preset_for_look(look);
      const int floor = round % 4 == 3 ? 20 : 0;
      build_lut(pal, P, floor, lut, glow);
      const int kind = round % kKinds;
      const int level = round % 7 == 0 ? 0 : round % 7 == 1 ? 100 : int(rnd() % 101);
      const bool use_plane = round % 2 == 1;
      make_picture(kind, fb, 9 + int(rnd() % 6));
      if (use_plane) make_plane(plane, round / 2 % 3);
      const double calm = round % 5 == 4 ? 0.5 : 1.0;
      const PresetDef E = effective_preset(P, round % 4 == 3 ? 1 : 0);   // the ladder's level 1 leaves the wide halo out (k2 = 0)
      const std::string what = std::string(P.name) + " round " + std::to_string(round) + (use_plane ? " plane" : "") + " level " + std::to_string(level);
      check_picture(what, lut, P, E.k1 * calm, E.k2 * calm, fb, use_plane ? &plane : nullptr, level, true, diff_halo, max_halo, halo_bytes);
      if (round % 10 == 0) check_picture(what + " (no light wanted)", lut, P, E.k1, E.k2, fb, use_plane ? &plane : nullptr, level, false, diff_halo, max_halo, halo_bytes);
    }
  }
  // all-clear and all-solid, and the table changing between two calls of the same object
  {
    HaloCpu a, b;
    HaloReference ref;
    Guarded c1(160 * 144 * 4), c2(160 * 144 * 4), c3(160 * 144 * 4);
    std::vector<uint8_t> dark(160 * 144, 0);
    for (int i = 0; i < 16; ++i) { pal[i * 4] = uint8_t(i * 16); pal[i * 4 + 1] = uint8_t(i * 8); pal[i * 4 + 2] = uint8_t(255 - i * 16); pal[i * 4 + 3] = 255; }
    static uint8_t lut2[kLutBytes];
    build_lut(pal, preset_for_look(kDefaultPreset), 0, lut, nullptr);
    build_lut(pal, preset_for_look(kDefaultPreset), 0, lut2, nullptr);
    std::memset(lut2 + 128 * 16 * 4 + 100 * 64, 0, 64);   // the emission of level 100 off in the second table
    make_picture(kNoise, fb, 12);
    a.cells(lut, fb.data(), 100, nullptr, c1.words(), true);
    const bool second = a.cells(lut2, fb.data(), 100, nullptr, c2.words(), true);   // the same object, another table
    const bool fresh = b.cells(lut2, fb.data(), 100, nullptr, c3.words(), true);
    ok(second == fresh && std::memcmp(c2.data(), c3.data(), c2.n) == 0, "a table that changes between calls is noticed");
    const bool any_ref = ref.cells(lut, dark.data(), 100, nullptr, c3.words(), true);
    const bool any_neon = a.cells(lut, dark.data(), 100, nullptr, c2.words(), true);
    ok(any_ref == any_neon, "an all-clear picture agrees with the reference");
  }
  std::printf("halo bytes differing from the reference: %ld of %ld (largest difference %d)\n", diff_halo, halo_bytes, max_halo);
  std::printf("%d checks, %d failed\n", g_checks, g_fails);
  if (g_fails) { std::printf("halo_cpu_test: FAIL\n"); return 1; }
  std::printf("halo_cpu_test: PASS\n");
  return 0;
}
