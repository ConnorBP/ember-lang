// vox_draw_edge_test: the eye inside a shaped block on its lower face (a cell coordinate of 0) must not make vox_draw read before the first cell
// of the world. The cell array is put right after a protected page (Linux, glibc), so a read at cells[-1] stops the program; elsewhere the scenes
// only run. CONTROL: with --control the guard is armed and the test reads one byte before the cells itself: it must be stopped (exit 0 after the stop).
#include "console_vox.hpp"
#include "console_vox_internal.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
namespace vx = ember::console::vox;
#if defined(__linux__) && defined(__GLIBC__)
#include <signal.h>
#include <sys/mman.h>
#include <unistd.h>
extern "C" void* __libc_malloc(size_t);
extern "C" void __libc_free(void*);
static bool g_armed = false;
static void* g_map[64]; static size_t g_len[64]; static void* g_ptr[64];
extern "C" void* malloc(size_t n) {
  if (!g_armed || n < 4096) return __libc_malloc(n);
  const size_t pg = size_t(sysconf(_SC_PAGESIZE)), len = ((n + pg - 1) / pg + 2) * pg;
  void* m = mmap(nullptr, len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (m == MAP_FAILED) return nullptr;
  mprotect(m, pg, PROT_NONE);
  for (int i = 0; i < 64; ++i) if (!g_map[i]) { g_map[i] = m; g_len[i] = len; g_ptr[i] = static_cast<char*>(m) + pg; return g_ptr[i]; }
  munmap(m, len); return nullptr;
}
extern "C" void free(void* p) {
  for (int i = 0; i < 64; ++i) if (p && g_ptr[i] == p) { munmap(g_map[i], g_len[i]); g_map[i] = nullptr; g_ptr[i] = nullptr; return; }
  __libc_free(p);
}
static void on_segv(int) { const char m[] = "vox_draw_edge_test: read before the first cell (stopped by the guard page)\n"; if (write(2, m, sizeof m - 1)) {} _exit(g_armed ? 3 : 4); }
static void arm() { signal(SIGSEGV, on_segv); g_armed = true; }
#else
static void arm() {}
#endif
static int fails = 0;
static bool empty_rule(void*, int64_t, int64_t, int64_t* units) { *units = 1; return true; }   // land of air only
static void scene(bool endless) {
  vx::reset();
  uint8_t art[64]; for (int i = 0; i < 64; ++i) art[i] = uint8_t(i % 7 == 0 ? 3 : 5); vx::set_texture(1, art);
  int64_t u; vx::set_block(1, 1, 1, 0, &u);
  static const int sh[] = {4, 5, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20};
  for (int i = 0; i < 15; ++i) vx::set_block(10 + i, 1, 1, int64_t(sh[i]) << 8, &u);
  if (endless) { vx::endless_new(3, &u); vx::set_cam(128, 64, 128); int made = 0; vx::land_pump(int64_t(1) << 50, &empty_rule, nullptr, &made); } else { vx::new_world(16, 16, 16, &u); while (!vx::relight(&u)) {} }
}
static void sweep(bool endless) {
  std::vector<uint8_t> cb(vx::kRays), lv(vx::kRays);
  const int64_t ys[] = {0, 5, 256, 513};   // the corner of the first cell and places further in
  for (int id = 10; id < 25; ++id) {
    scene(endless);
    int64_t u; bool bad = false;
    for (int x = 0; x < 3; ++x) for (int y = 0; y < 3; ++y) for (int z = 0; z < 3; ++z) vx::set(x, y, z, id, &u, &bad);
    if (vx::world_cell(0, 0, 0) != id) { printf("FAIL the block %d was not put in (cell is %lld)\n", id, (long long)vx::world_cell(0, 0, 0)); ++fails; }
    for (int a = 0; a < 4; ++a) for (int b = 0; b < 4; ++b) for (int c = 0; c < 4; ++c) for (int yaw = 0; yaw < 4096; yaw += 1024) for (int pit = -1024; pit <= 1024; pit += 1024) {
      vx::set_cam(ys[a], ys[b], ys[c]);
      vx::set_look(yaw, pit, 28, 0);
      vx::DrawResult r; vx::draw(cb.data(), lv.data(), &r);
    }
  }
}
int main(int argc, char** argv) {
  if (argc > 1 && !strcmp(argv[1], "--control")) {
#if defined(__linux__) && defined(__GLIBC__)
    arm(); scene(false); int64_t u; vx::new_world(16, 16, 16, &u);
    volatile uint8_t v = vx::mut_cells_for_test()[-1]; (void)v;   // must be stopped by the guard: exit code 3
    printf("control: NOT stopped\n"); return 1;
#else
    printf("control skipped\n"); return 0;
#endif
  }
  arm();
  const bool only_endless = argc > 1 && !strcmp(argv[1], "--endless");   // (to see the endless scenes alone)
  if (!only_endless) sweep(false);
  sweep(true);
  printf("vox_draw_edge_test: %s\n", fails ? "FAIL" : "PASS");
  return fails ? 1 : 0;
}
