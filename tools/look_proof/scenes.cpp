// look_scenes - pictures for look_proof: runs carts headless and writes what the display gets (palette indices, light plane, backlight).
//   look_scenes OUT.bin CART.ember|FRAME.idx[@LEVEL[@PLANE.bin]] ...
// Each cart gives its title (tick 150) and scenes at ticks 700, 1500, 3000 and 5400 of a run with made-up but fixed key presses. A scene
// equal to the one before is left out. File: "LOOKSCN1", u32 count, then per scene: name[48], u8 level, u8 plane, 64 palette bytes,
// 23040 index bytes, 23040 plane bytes.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "ember_console.hpp"

static const int kN = 160 * 144;
static bool read_file(const std::string& p, std::string& out) {
  FILE* f = std::fopen(p.c_str(), "rb");
  if (!f) return false;
  char b[65536];
  size_t n;
  out.clear();
  while ((n = std::fread(b, 1, sizeof b, f)) > 0) out.append(b, n);
  std::fclose(f);
  return true;
}

int main(int argc, char** argv) {
  if (argc < 3) { std::fprintf(stderr, "usage: look_scenes OUT.bin CART.ember|FRAME.idx[@LEVEL[@PLANE.bin]] ...\n"); return 2; }
  std::vector<std::string> recs;
  uint8_t pal[64] = {};
  auto add = [&](const std::string& name, const uint8_t* fb, int level, const uint8_t* plane) {
    std::string r(48, '\0');
    std::memcpy(&r[0], name.data(), std::min<size_t>(47, name.size()));
    r += (char)level;
    r += (char)(plane ? 1 : 0);
    r.append((const char*)pal, 64);
    r.append((const char*)fb, kN);
    if (plane) r.append((const char*)plane, kN); else r.append(kN, (char)255);
    if (!recs.empty() && recs.back().substr(48) == r.substr(48)) return;
    recs.push_back(r);
    std::printf("%-28s level=%d plane=%d\n", name.c_str(), level, plane ? 1 : 0);
  };
  for (int a = 2; a < argc; ++a) {
    const std::string arg = argv[a];
    std::vector<std::string> part;
    for (size_t i = 0;;) { const size_t e = arg.find('@', i); part.push_back(arg.substr(i, e - i)); if (e == std::string::npos) break; i = e + 1; }
    std::string text, name = part[0].substr(part[0].rfind('/') + 1);
    name = name.substr(0, name.rfind('.'));
    if (name == "cart") { name = part[0].substr(0, part[0].rfind('/')); name = name.substr(name.rfind('/') + 1); }   // market/carts/NAME/cart.ember
    if (!read_file(part[0], text)) { std::fprintf(stderr, "cannot read %s\n", part[0].c_str()); return 1; }
    if (part[0].size() > 4 && part[0].compare(part[0].size() - 4, 4, ".idx") == 0) {
      std::string plane;
      if (part.size() > 2 && !read_file(part[2], plane)) return 1;
      std::memcpy(pal, ec_palette_rgba(), 64);
      add(name + (part.size() > 1 ? "_l" + part[1] : ""), (const uint8_t*)text.data(), part.size() > 1 ? std::atoi(part[1].c_str()) : 100, plane.empty() ? nullptr : (const uint8_t*)plane.data());
      continue;
    }
    ec_set_backend(0);
    ec_set_seed(12648430);
    for (int i = 0; i < 64; ++i) ec_saves()[i] = 0;
    std::memcpy(ec_src_buffer((int)text.size()), text.data(), text.size());
    if (ec_load((int)text.size(), 1) == -1) { std::fprintf(stderr, "%s does not load\n", name.c_str()); continue; }
    uint32_t rnd = 2463534242u;
    int mask = 0;
    for (int t = 1; t <= 5400; ++t) {
      if (t > 160) {                              // START and A to get in, then a new handful of keys every 24 ticks
        if (t < 400) mask = (t % 40) < 4 ? ((t / 40) & 1 ? 16 : 64) : 0;
        else if (t % 24 == 0) { rnd ^= rnd << 13; rnd ^= rnd >> 17; rnd ^= rnd << 5; mask = (int)(rnd & 15) | ((rnd >> 4) & 1 ? 16 : 0) | ((rnd >> 6) % 5 == 0 ? 32 : 0); if ((mask & 3) == 3) mask &= ~1; if ((mask & 12) == 12) mask &= ~4; }
        else if (t % 24 == 18) mask &= 15;
      }
      const int rc = ec_tick(mask);
      ec_log_clear();
      if (rc != 0) { std::printf("%s stopped at tick %d (rc %d)\n", name.c_str(), t, rc); break; }
      if (t == 150 || t == 700 || t == 1500 || t == 3000 || t == 5400) {
        const uint8_t* d = ec_display();
        std::memcpy(pal, ec_palette_rgba(), 64);
        add(name + (t == 150 ? "_title" : "_t" + std::to_string(t)), ec_framebuffer(), d[1], d[2] ? ec_light_plane() : nullptr);
      }
    }
  }
  FILE* f = std::fopen(argv[1], "wb");
  if (!f) return 1;
  const uint32_t n = (uint32_t)recs.size();
  std::fwrite("LOOKSCN1", 1, 8, f);
  std::fwrite(&n, 4, 1, f);
  for (const auto& r : recs) std::fwrite(r.data(), 1, r.size(), f);
  std::fclose(f);
  std::printf("%u scenes in %s\n", n, argv[1]);
  return 0;
}
