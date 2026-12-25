// ProgramCache: saved GPU programs (docs/planning/plan_GPU_SHADERS.md 10.2). One file for each linked program, named by a key made of the
// shader's text, the driver's name and version and the console's build, so a cart cannot name or write one. A file is used only when its key,
// its length and its checksum match; a cut, flipped or foreign file is refused and the program is built again. Files are written to a side name
// and renamed (never half written), the folder is kept under a cap (the oldest go first, one file at a time, by name).
// No GL here: the binary is a byte string and a format number. ShaderGl does the glGetProgramBinary / glProgramBinary part.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <string>
#include <vector>
#include <filesystem>
#include <system_error>

namespace ember::display {

class ProgramCache {
 public:
  static constexpr uint64_t kCapBytes = 8ull * 1024 * 1024;
  struct Key { uint64_t a = 0, b = 0; };

  // Two 64-bit FNV-1a runs with different seeds over each part (a part's length goes in first, so "ab"+"c" is not "a"+"bc").
  // The number of OUR file format and of what goes into a key. Change it when either changes; a program update that changes neither keeps the
  // saved files (the key is the program's text, the driver's vendor, renderer and version, and this number: not the date of the build).
  static constexpr uint32_t kFormat = 1;

  class KeyBuilder {
   public:
    KeyBuilder() { const uint32_t f = kFormat; mix(&f, sizeof f); }
    KeyBuilder& add(const std::string& s) { return add(s.data(), s.size()); }
    KeyBuilder& add(const void* d, size_t n) {
      const uint64_t len = n;
      mix(&len, sizeof len);
      mix(d, n);
      return *this;
    }
    Key done() const { return k_; }
   private:
    void mix(const void* d, size_t n) {
      const uint8_t* p = (const uint8_t*)d;
      for (size_t i = 0; i < n; ++i) {
        k_.a = (k_.a ^ p[i]) * 0x100000001b3ull;
        k_.b = (k_.b ^ p[i]) * 0x100000001b3ull;
        k_.b ^= k_.b >> 29;
      }
    }
    Key k_{0xcbf29ce484222325ull, 0x9e3779b97f4a7c15ull};
  };

  static uint64_t checksum(const uint8_t* d, size_t n) {
    uint64_t h = 0x84222325cbf29ce4ull;
    for (size_t i = 0; i < n; ++i) { h ^= d[i]; h *= 0x100000001b3ull; h ^= h >> 31; }
    return h ^ (uint64_t(n) * 0x9e3779b97f4a7c15ull);
  }

  void set_dir(const std::string& dir) { dir_ = dir; }
  bool enabled() const { return !dir_.empty(); }
  const std::string& dir() const { return dir_; }
  void set_cap(uint64_t bytes) { cap_ = bytes; }

  static std::string name_of(const Key& k) {
    char b[48];
    std::snprintf(b, sizeof b, "sp_%016llx%016llx.bin", (unsigned long long)k.a, (unsigned long long)k.b);
    return std::string(b);
  }
  std::string path_of(const Key& k) const { return dir_ + "/" + name_of(k); }

  // False for no file, a wrong key, a wrong length or a wrong checksum.
  bool load(const Key& key, uint32_t& format, std::vector<uint8_t>& out) const {
    if (!enabled()) return false;
    FILE* f = std::fopen(path_of(key).c_str(), "rb");
    if (!f) return false;
    Head h;
    bool ok = std::fread(&h, sizeof h, 1, f) == 1 && std::memcmp(h.magic, "EMSP0001", 8) == 0 && h.ka == key.a && h.kb == key.b &&
              h.len > 0 && h.len <= kCapBytes;
    if (ok) {
      out.resize(h.len);
      ok = std::fread(out.data(), 1, h.len, f) == h.len;
      if (ok) { uint8_t extra; ok = std::fread(&extra, 1, 1, f) == 0; }   // longer than it says: refused
      ok = ok && checksum(out.data(), out.size()) == h.sum;
    }
    std::fclose(f);
    if (!ok) { out.clear(); return false; }
    format = h.format;
    return true;
  }

  bool store(const Key& key, uint32_t format, const uint8_t* d, size_t n) const {
    if (!enabled() || !d || n == 0 || n + sizeof(Head) > cap_) return false;
    std::error_code ec;
    std::filesystem::create_directories(dir_, ec);
    const std::string fin = path_of(key), tmp = fin + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) return false;
    Head h;
    std::memcpy(h.magic, "EMSP0001", 8);
    h.ka = key.a; h.kb = key.b; h.format = format; h.len = (uint32_t)n; h.sum = checksum(d, n);
    bool ok = std::fwrite(&h, sizeof h, 1, f) == 1 && std::fwrite(d, 1, n, f) == n && std::fflush(f) == 0;
    ok = (std::fclose(f) == 0) && ok;
    if (ok) { std::filesystem::rename(tmp, fin, ec); ok = !ec; }
    if (!ok) { std::filesystem::remove(tmp, ec); return false; }
    trim(name_of(key));
    return true;
  }

  // Keep the folder under the cap: remove the oldest files of ours (sp_*.bin and left-over sp_*.tmp), one by one by name; `keep` stays.
  void trim(const std::string& keep = std::string()) const {
    struct E { std::string name; uint64_t size; std::filesystem::file_time_type t; };
    std::vector<E> v;
    uint64_t total = 0;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(dir_, ec), end; !ec && it != end; it.increment(ec)) {
      const std::string n = it->path().filename().string();
      std::error_code e1, e2, e3;   // (one for each question: a file that cannot be measured, a link to nothing, is left alone; its error must not stop the walk or count as -1 bytes)
      if (n.compare(0, 3, "sp_") != 0 || it->is_directory(e1)) continue;
      const uint64_t sz = (uint64_t)it->file_size(e2);
      const auto tm = it->last_write_time(e3);
      if (e2 || e3) continue;
      E e{n, sz, tm};
      total += e.size;
      v.push_back(e);
    }
    if (total <= cap_) return;
    std::sort(v.begin(), v.end(), [](const E& a, const E& b) { return a.t != b.t ? a.t < b.t : a.name < b.name; });
    for (const E& e : v) {
      if (total <= cap_) break;
      if (e.name == keep) continue;
      std::filesystem::remove(dir_ + "/" + e.name, ec);
      total -= std::min(total, e.size);
    }
  }

 private:
  struct Head { char magic[8]; uint64_t ka, kb; uint32_t format, len; uint64_t sum; };
  std::string dir_;
  uint64_t cap_ = kCapBytes;
};

}  // namespace ember::display
