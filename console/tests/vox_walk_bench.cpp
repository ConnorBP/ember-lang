// A sprint over an endless world, headless: the time of every tick (the console's own work: the land rule, the heights, the light) and where the time of
// making pieces goes (vox::prof). A tool, not a test: vox_walk_bench [cart.ember] [ticks]; the cart defaults to console/examples/endless.ember (the repo is the
// working directory or --repo). The buttons held are up and A (a run): 0.7 blocks a tick, so 2,845 ticks are 2,000 blocks.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
#include "console_vox.hpp"
#include "ember_console.hpp"
namespace vox = ember::console::vox;
int main(int argc, char** argv) {
  std::string cart = "console/examples/endless.ember";
  int ticks = 2845;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--repo" && i + 1 < argc) cart = std::string(argv[++i]) + "/console/examples/endless.ember";
    else if (a == "--ticks" && i + 1 < argc) ticks = std::atoi(argv[++i]);
    else cart = a;
  }
  std::ifstream f(cart, std::ios::binary);
  if (!f) { std::fprintf(stderr, "no cart %s\n", cart.c_str()); return 2; }
  std::string src((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  ec_set_backend(0);
  if (const char* lv = std::getenv("EMBER_JIT_LEVEL")) ec_set_codegen_level(std::atoi(lv));   // as the pocket host does
  ec_shade_host(1);
  char* buf = ec_src_buffer(int(src.size()));
  std::memcpy(buf, src.data(), src.size());
  if (ec_load(int(src.size()), 1) < 0) { std::fprintf(stderr, "%s\n", ec_diag_ptr()); return 2; }
  std::printf("backend %s\n", ec_backend_reason());
  for (int t = 0; t < 120; ++t) ec_tick(0);   // the first pieces
  vox::prof_reset();
  std::vector<double> ms;
  std::vector<int> ready;
  int64_t u = 0;
  for (int t = 0; t < ticks; ++t) {
    const auto t0 = std::chrono::steady_clock::now();
    ec_tick((1 << 0) | (1 << 4));
    ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    ready.push_back(int(vox::ready_radius(&u)));
  }
  std::vector<double> s = ms;
  std::sort(s.begin(), s.end());
  double sum = 0, worst_sec = 0;
  int over2 = 0, over5 = 0, minready = 1 << 20;
  for (size_t i = 0; i < ms.size(); ++i) { sum += ms[i]; over2 += ms[i] > 2.0; over5 += ms[i] > 5.0; if (i > 240) minready = std::min(minready, ready[i]); }
  for (size_t i = 0; i + 60 <= ms.size(); ++i) { double w = 0; for (int k = 0; k < 60; ++k) w += ms[i + size_t(k)]; worst_sec = std::max(worst_sec, w); }
  const vox::Prof& p = vox::prof();
  std::printf("TICKS %d: mean %.3f ms, p50 %.3f, p99 %.3f, max %.3f; over 2 ms: %d, over 5 ms: %d; worst 60 ticks %.1f ms; least ready %d\n", ticks, sum / ms.size(), s[s.size() / 2], s[size_t(s.size() * 0.99)], s.back(), over2, over5, worst_sec, minready);
  std::printf("PIECES %lld made: land rule %.3f ms each (worst %.3f), heights %.3f (worst %.3f), light %.3f (worst %.3f); worst piece in all %.3f ms\n", (long long)p.pieces,
              p.pieces ? p.ns[0] / 1e6 / p.pieces : 0.0, p.worst_ns[0] / 1e6, p.pieces ? p.ns[1] / 1e6 / p.pieces : 0.0, p.worst_ns[1] / 1e6, p.pieces ? p.ns[2] / 1e6 / p.pieces : 0.0, p.worst_ns[2] / 1e6, p.worst_piece_ns / 1e6);
  std::printf("UNITS the land rule reports %.0f units a piece\n", p.pieces ? double(p.rule_units) / p.pieces : 0.0);
  std::printf("BUDGET %.0f units spent a piece in all; the stages cost (evict, rule, cells, light) %.0f %.0f %.0f %.0f units\n", p.pieces ? double(p.spent) / p.pieces : 0.0, p.est[0], p.est[1], p.est[2], p.est[3]);
  std::printf("EVICT %lld pieces left the window in %.3f ms each (worst burst %.3f ms)\n", (long long)p.evicted, p.evicted ? p.ns[3] / 1e6 / p.evicted : 0.0, p.evict_worst / 1e6);
  const int64_t* lp = vox::g_light_prof_ns;
  std::printf("VISITS a piece: light removal %.0f cells, light add %.0f cells\n", double(p.ev_visits) / std::max<int64_t>(1, p.pieces), double(p.add_visits) / std::max<int64_t>(1, p.pieces));
  std::printf("EVICT parts: seeds+clear %.3f ms, light removal %.3f ms\n", vox::g_light_prof_ns[6] / 1e6 / std::max<int64_t>(1, p.evicted), vox::g_light_prof_ns[7] / 1e6 / std::max<int64_t>(1, p.evicted));
  std::printf("LIGHT per piece: columns %.3f ms, sky seeds %.3f, sky spread %.3f, lamp seeds+borders %.3f, lamp spread %.3f; %.0f cells visited\n", lp[0] / 1e6 / p.pieces, lp[1] / 1e6 / p.pieces, lp[2] / 1e6 / p.pieces, lp[3] / 1e6 / p.pieces, lp[4] / 1e6 / p.pieces, double(lp[5]) / p.pieces);
  return 0;
}
