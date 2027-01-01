// shader_pins_test --repo ROOT [--update]: the generated GLSL of every shader in the repository's carts and examples is pinned
// (plan_GPU_SHADERS 10, rule 1): the text may only change with a measurement that shows the new text faster, or with the proof that a driver gets the same
// program (10.15: tools/gpu_proof/same_program.cjs over two folders written with --out). The block world's shader sits at a register limit of the Mali-G31,
// so even one more number that is alive at once counts.
// console/tests/shader_pins.txt lines: "<file> <k> <length> <fnv1a64 hex>" or "<file> refused". --update writes the file.
// Prints "shader_pins_test: PASS" on success.
#include <dirent.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>
#include "ember_console.hpp"

namespace {
bool read_file(const std::string& p, std::string& out) {
  std::ifstream f(p, std::ios::binary);
  if (!f) return false;
  std::stringstream ss;
  ss << f.rdbuf();
  out = ss.str();
  return true;
}
uint64_t fnv64(const char* p, size_t n) {
  uint64_t h = 1469598103934665603ull;
  for (size_t i = 0; i < n; ++i) { h ^= uint8_t(p[i]); h *= 1099511628211ull; }
  return h;
}
void list_dir(const std::string& root, const std::string& rel, std::vector<std::string>& out) {
  if (DIR* d = opendir((root + "/" + rel).c_str())) {
    while (dirent* e = readdir(d)) {
      const std::string n = e->d_name;
      if (n.size() > 6 && n.compare(n.size() - 6, 6, ".ember") == 0) out.push_back(rel + "/" + n);
    }
    closedir(d);
  }
}
}  // namespace

int main(int argc, char** argv) {
  std::string repo = ".";
  bool update = false;
  std::vector<std::string> probe;
  std::string out_dir;   // --file PATH: print what the writer made of one cart (size, cost, counted loops, pixel) and its messages; no pin check
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--repo" && i + 1 < argc) repo = argv[++i];
    else if (a == "--update") update = true;
    else if (a == "--file" && i + 1 < argc) probe.push_back(argv[++i]);
    else if (a == "--out" && i + 1 < argc) out_dir = argv[++i];   // write every generated text there, to see what changed
  }
  if (!probe.empty()) {
    ec_set_backend(std::getenv("PROBE_JIT") ? 1 : 0);
    for (const std::string& f : probe) {
      std::string src;
      if (!read_file(f, src)) { std::printf("%s: cannot read\n", f.c_str()); continue; }
      char* buf = ec_src_buffer(int(src.size()));
      std::memcpy(buf, src.data(), src.size());
      const int rc = ec_load(int(src.size()), 1);
      std::printf("%s: %s\n%s", f.c_str(), rc < 0 ? "REFUSED" : "loads", std::string(ec_diag_ptr(), size_t(ec_diag_len())).c_str());
      if (rc >= 0) {
        ec_tick(0);
        ec_framebuffer();
        std::printf("  first pixels:");
        for (int i = 0; i < 12; ++i) std::printf(" %d", ec_framebuffer()[i]);
        std::printf("\n");
      }
      for (int k = 0; rc >= 0 && k < ec_shader_count(); ++k)
        std::printf("  shader %d: glsl %d bytes, size %d steps, cost %d steps, pixel %d x %d, counted %d\n", k, ec_shader_glsl_len(k), ec_shader_info(k, 5), ec_shader_info(k, 4), ec_shader_info(k, 6), ec_shader_info(k, 7), ec_shader_info(k, 8));
    }
    return 0;
  }
  std::vector<std::string> files;
  list_dir(repo, "console/examples/shaders", files);
  list_dir(repo, "console/examples/shaders/lagoon", files);
  list_dir(repo, "console/tests/shaders", files);
  list_dir(repo, "console/tests/shaders_vox", files);
  for (const char* c : {"wyrm_grid", "lantern_cross", "drift_rock", "cairnlight", "kiln_stack", "prism_break", "room_404", "romis_castle"}) files.push_back(std::string("console/carts/") + c + ".ember");
  files.push_back("console/examples/voxel.ember");
  std::sort(files.begin(), files.end());

  std::vector<std::string> lines;
  int shaders = 0, max_size = 0, max_cost = 0;
  std::string max_name;
  ec_set_backend(0);
  for (const std::string& f : files) {
    std::string src;
    if (!read_file(repo + "/" + f, src)) { std::fprintf(stderr, "cannot read %s\n", f.c_str()); return 1; }
    char* buf = ec_src_buffer(int(src.size()));
    std::memcpy(buf, src.data(), src.size());
    if (ec_load(int(src.size()), 1) < 0) { lines.push_back(f + " refused"); continue; }
    for (int k = 0; k < ec_shader_count(); ++k) {
      char line[512];
      std::snprintf(line, sizeof line, "%s %d %d %016llx", f.c_str(), k, ec_shader_glsl_len(k),
                    (unsigned long long)fnv64(ec_shader_glsl(k), size_t(ec_shader_glsl_len(k))));
      lines.push_back(line);
      ++shaders;
      if (!out_dir.empty()) {
        std::string n = f;
        for (char& c : n) if (c == '/') c = '_';
        std::ofstream o(out_dir + "/" + n + "." + std::to_string(k) + ".glsl", std::ios::binary);
        o.write(ec_shader_glsl(k), ec_shader_glsl_len(k));
      }
      if (ec_shader_info(k, 5) > max_size) { max_size = ec_shader_info(k, 5); max_name = f; }
      max_cost = std::max(max_cost, ec_shader_info(k, 4));
    }
  }
  if (!out_dir.empty()) {   // and the console's own passes of vox_see (not pinned: the console's text, no cart changes it)
    auto put = [&](const std::string& n, const char* t) { std::ofstream(out_dir + "/" + n + ".glsl", std::ios::binary) << t; };
    put("pass_see_0", ec_see_glsl()); put("pass_see_1", ec_see_glsl_endless()); put("pass_see_2", ec_see_glsl_far());
    for (int kind = 0; kind < 3; ++kind) {
      const std::string n = "_" + std::to_string(kind);
      put("pass_aim" + n, ec_aim_glsl(kind)); put("pass_aimed" + n, ec_see_glsl_aimed(kind)); put("pass_boxes" + n, ec_see_glsl_boxes(kind)); put("pass_clear" + n, ec_see_glsl_clear(kind));
    }
  }
  const std::string pinfile = repo + "/console/tests/shader_pins.txt";
  std::string want;
  if (update) {
    std::ofstream o(pinfile, std::ios::binary);
    for (const auto& l : lines) o << l << "\n";
    std::printf("shader_pins_test: wrote %zu lines (%d shaders)\n", lines.size(), shaders);
    return 0;
  }
  if (!read_file(pinfile, want)) { std::printf("shader_pins_test: FAIL: %s is missing (run with --update)\n", pinfile.c_str()); return 1; }
  std::map<std::string, std::string> pinned;
  {
    std::stringstream ss(want);
    std::string l;
    while (std::getline(ss, l)) {
      const size_t sp = l.find(' ', l.find(' ') + 1);
      pinned[sp == std::string::npos ? l.substr(0, l.find(' ')) : l.substr(0, sp)] = l;   // key: "<file> <k>" or "<file> refused"
    }
  }
  int bad = 0, checks = 0;
  for (const auto& l : lines) {
    const size_t sp = l.find(' ', l.find(' ') + 1);
    const std::string key = sp == std::string::npos ? l.substr(0, l.find(' ')) : l.substr(0, sp);
    ++checks;
    auto it = pinned.find(key);
    if (it == pinned.end() || it->second != l) {
      ++bad;
      std::fprintf(stderr, "FAIL the generated GLSL changed: now '%s', pinned '%s'\n", l.c_str(), it == pinned.end() ? "(none)" : it->second.c_str());
    }
  }
  if (pinned.size() != lines.size()) { ++bad; std::fprintf(stderr, "FAIL pinned %zu shaders, found %zu\n", pinned.size(), lines.size()); }
  if (bad) { std::printf("shader_pins_test: FAIL (%d of %d)\n", bad, checks); return 1; }
  std::printf("shader_pins_test: PASS (%d shaders in %zu files; largest written-out size %d steps in %s, worst counted cost %d)\n", shaders, files.size(), max_size, max_name.c_str(), max_cost);
  return 0;
}
