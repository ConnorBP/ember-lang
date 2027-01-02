// ProgramCache: saved GPU programs (docs/planning/plan_GPU_SHADERS.md 10.2). One file for each linked program, named by a key made of the
// shader's text, the driver's name and version and the console's build, so a cart cannot name or write one. A file is used only when its key,
// its length, the driver's name (kept inside the checked part) and its checksum match; a cut, flipped or foreign file is refused and the program is
// built again. Files are written to a side name and renamed (never half written), the folder is kept under a cap (the oldest go first, one file at
// a time, by name). On Unix the folder and the files must be this user's own and not open to others (the folder is made 0700, a file 0600), a
// link is never followed (a planted link where a file or the side name should be is not read and not written through), and the side file is made
// exclusively. A write that fails (a full card) is no error: nothing is stored and no half file stays.
// A card without owners and modes (FAT, exFAT: where the handhelds keep the games and this folder) shows the mount's one owner and mode on everything
// and chmod changes nothing there: the owner and mode tests say nothing about a file on it and are left out (who may write the card may replace the
// program itself); the link, the one-name, the length, the driver's name and the checksum tests stay.
// No GL here: the binary is a byte string and a format number. ShaderGl does the glGetProgramBinary / glProgramBinary part.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <chrono>
#include <string>
#include <vector>
#include <filesystem>
#include <system_error>
#if defined(__unix__) || defined(__APPLE__)
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#define EMBER_PC_POSIX 1
#if defined(__linux__)
#include <sys/vfs.h>
#endif
#endif

namespace ember::display {

class ProgramCache {
 public:
  static constexpr uint64_t kCapBytes = 8ull * 1024 * 1024;
  struct Key { uint64_t a = 0, b = 0; };

  // Two 64-bit FNV-1a runs with different seeds over each part (a part's length goes in first, so "ab"+"c" is not "a"+"bc").
  // The number of OUR file format and of what goes into a key. Change it when either changes; a program update that changes neither keeps the
  // saved files (the key is the program's text, the driver's vendor, renderer and version, and this number: not the date of the build).
  static constexpr uint32_t kFormat = 2;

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

  // False for no file, a wrong key, a wrong driver name (`tag`), a wrong length or a wrong checksum, a file that is not this user's own regular file
  // or a folder that is not this user's own.
  bool load(const Key& key, const std::string& tag, uint32_t& format, std::vector<uint8_t>& out) const {
    if (!enabled() || !dir_is_ours(false)) return false;
    Reader r(path_of(key));
    if (!r.open()) return false;
    Head h;
    bool ok = r.read(&h, sizeof h) && std::memcmp(h.magic, "EMSP0002", 8) == 0 && h.ka == key.a && h.kb == key.b &&
              h.len > 0 && h.len <= kCapBytes && h.taglen == tag.size() && h.taglen <= 1024;
    std::string got_tag;
    if (ok) { got_tag.resize(h.taglen); ok = h.taglen == 0 || r.read(&got_tag[0], h.taglen); ok = ok && got_tag == tag; }
    if (ok) {
      out.resize(h.len);
      ok = r.read(out.data(), h.len);
      if (ok) { uint8_t extra; ok = !r.read(&extra, 1); }   // longer than it says: refused
      ok = ok && sum_of(h, got_tag, out.data(), out.size()) == h.sum;
    }
    if (!ok) { out.clear(); return false; }
    format = h.format;
    return true;
  }

  // False when nothing was stored (the cache is off, a bad folder, a planted link, a full card): never an error to the caller.
  bool store(const Key& key, const std::string& tag, uint32_t format, const uint8_t* d, size_t n) const {
    if (!enabled() || !d || n == 0 || n + sizeof(Head) + tag.size() > cap_ || tag.size() > 1024) return false;
    std::error_code ec;
    std::filesystem::create_directories(dir_, ec);
    if (!dir_is_ours(true)) return false;
    const std::string fin = path_of(key), tmp = fin + ".tmp";
    Head h;
    std::memset(&h, 0, sizeof h);
    std::memcpy(h.magic, "EMSP0002", 8);
    h.ka = key.a; h.kb = key.b; h.format = format; h.len = (uint32_t)n; h.taglen = (uint32_t)tag.size(); h.sum = sum_of(h, tag, d, n);
    Writer w(tmp);
    if (!w.open()) return false;
    bool ok = w.write(&h, sizeof h) && (tag.empty() || w.write(tag.data(), tag.size())) && w.write(d, n) && w.close();
    if (ok) { std::filesystem::rename(tmp, fin, ec); ok = !ec; }
    if (!ok) { w.abandon(); std::filesystem::remove(tmp, ec); return false; }
    trim(name_of(key));
    return true;
  }

  // Keep the folder under the cap: remove the oldest files of ours (sp_*.bin and left-over sp_*.tmp), one by one by name; `keep`, the one just stored, stays.
  // It is the newest whatever the clock says: a clock that stands before the dates of the older files (a handheld whose battery was empty) would make every new file the first to go.
  void trim(const std::string& keep = std::string()) const {
    struct E { std::string name; uint64_t size; std::filesystem::file_time_type t; };
    std::vector<E> v;
    uint64_t total = 0;
    std::filesystem::file_time_type newest = std::filesystem::file_time_type::min(), kept = newest;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(dir_, ec), end; !ec && it != end; it.increment(ec)) {
      const std::string n = it->path().filename().string();
      std::error_code e1, e2, e3;   // (one for each question: a file that cannot be measured, a link to nothing, is left alone; its error must not stop the walk or count as -1 bytes)
      if (n.compare(0, std::strlen(prefix_), prefix_) != 0 || it->is_directory(e1)) continue;
      const uint64_t sz = (uint64_t)it->file_size(e2);
      const auto tm = it->last_write_time(e3);
      if (e2 || e3) continue;
      (n == keep ? kept : newest) = std::max(n == keep ? kept : newest, tm);
      E e{n, sz, tm};
      total += e.size;
      v.push_back(e);
    }
    if (!keep.empty() && kept < newest) std::filesystem::last_write_time(dir_ + "/" + keep, newest + std::chrono::seconds(2), ec);   // (two: the step of the clock of a FAT card)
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
  struct Head { char magic[8]; uint64_t ka, kb; uint32_t format, len; uint32_t taglen, pad; uint64_t sum; };
  // the checksum covers everything of the file but itself: the head's other fields, the driver's name and the program
  static uint64_t sum_of(const Head& h, const std::string& tag, const uint8_t* d, size_t n) {
    Head c = h;
    c.sum = 0;
    return checksum((const uint8_t*)&c, sizeof c) * 0x100000001b3ull ^ checksum((const uint8_t*)tag.data(), tag.size()) ^ checksum(d, n);
  }
 public:
  // tests: 1 = treat the folder as lying on a card without owners and modes, 0 = as on a filesystem with them, -1 = ask the system
  static int& test_modeless() { static int v = -1; return v; }
 protected:   // (CartStore, console/native/cart_store.hpp, keeps its files by the same rules)
#ifdef EMBER_PC_POSIX
  // True when `path` lies on a filesystem that keeps no owner and no mode for a file (FAT, exFAT, NTFS, also through FUSE).
  static bool modeless(const char* path) {
    if (test_modeless() >= 0) return test_modeless() == 1;
#if defined(__linux__)
    struct statfs sf;
    if (::statfs(path, &sf) != 0) return false;
    const unsigned long t = (unsigned long)sf.f_type & 0xfffffffful;
    return t == 0x4d44ul || t == 0x2011bab0ul || t == 0x65735546ul || t == 0x5346544eul || t == 0x7366746eul;   // msdos/vfat, exfat, fuse, ntfs, ntfs3
#else
    (void)path;
    return false;
#endif
  }
  // The folder is this user's own, is no link, and nobody else may write in it. `make`: the first store may tighten a folder an older
  // version made (this user's own, 0755) to 0700; a load never changes anything. On a card without modes: a real folder, no link.
  bool dir_is_ours(bool make) const {
    struct stat st;
    if (::lstat(dir_.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) return false;
    if (modeless(dir_.c_str())) return true;
    if (st.st_uid != ::geteuid()) return false;
    if (st.st_mode & 022) { if (!make || ::chmod(dir_.c_str(), 0700) != 0) return false; }
    else if (make && (st.st_mode & 077) != 0) ::chmod(dir_.c_str(), 0700);
    return true;
  }
  struct Reader {
    std::string path; int fd = -1; uint64_t most, size = 0;
    explicit Reader(const std::string& p, uint64_t most_bytes = kCapBytes + sizeof(Head) + 1100) : path(p), most(most_bytes) {}
    ~Reader() { if (fd >= 0) ::close(fd); }
    bool open() {   // never through a link; a regular file of this user's, that nobody else can write, with one name
      fd = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
      if (fd < 0) return false;
      struct stat st;
      bool good = ::fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_nlink == 1 && (uint64_t)st.st_size <= most;
      size = good ? (uint64_t)st.st_size : 0;
      if (good && !modeless(path.c_str())) good = st.st_uid == ::geteuid() && !(st.st_mode & 022);
      if (!good) { ::close(fd); fd = -1; return false; }
      return true;
    }
    bool read(void* b, size_t n) {
      uint8_t* p = (uint8_t*)b;
      size_t got = 0;
      while (got < n) { const ssize_t r = ::read(fd, p + got, n - got); if (r <= 0) break; got += (size_t)r; }
      return got == n;
    }
  };
  struct Writer {
    std::string path; int fd = -1;
    explicit Writer(const std::string& p) : path(p) {}
    ~Writer() { if (fd >= 0) ::close(fd); }
    bool open() {   // a left-over side file (a crash) is removed (never followed), the new one is made exclusively, 0600
      ::unlink(path.c_str());
      fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
      return fd >= 0;
    }
    bool write(const void* b, size_t n) {
      const uint8_t* p = (const uint8_t*)b;
      size_t put = 0;
      while (put < n) { const ssize_t r = ::write(fd, p + put, n - put); if (r <= 0) return false; put += (size_t)r; }
      return true;
    }
    bool close() { const int r = ::close(fd); fd = -1; return r == 0; }
    void abandon() { if (fd >= 0) { ::close(fd); fd = -1; } }
  };
#else
  bool dir_is_ours(bool) const { return true; }
  struct Reader {
    std::string path; FILE* f = nullptr; uint64_t most, size = 0;
    explicit Reader(const std::string& p, uint64_t most_bytes = kCapBytes + sizeof(Head) + 1100) : path(p), most(most_bytes) {}
    ~Reader() { if (f) std::fclose(f); }
    bool open() {
      f = std::fopen(path.c_str(), "rb");
      if (!f) return false;
      const long n = std::fseek(f, 0, SEEK_END) == 0 ? std::ftell(f) : -1;
      if (n < 0 || (uint64_t)n > most || std::fseek(f, 0, SEEK_SET) != 0) return false;
      size = (uint64_t)n;
      return true;
    }
    bool read(void* b, size_t n) { return std::fread(b, 1, n, f) == n; }
  };
  struct Writer {
    std::string path; FILE* f = nullptr;
    explicit Writer(const std::string& p) : path(p) {}
    ~Writer() { if (f) std::fclose(f); }
    bool open() { f = std::fopen(path.c_str(), "wb"); return f != nullptr; }
    bool write(const void* b, size_t n) { return std::fwrite(b, 1, n, f) == n; }
    bool close() { const bool ok = std::fflush(f) == 0; const bool c = std::fclose(f) == 0; f = nullptr; return ok && c; }
    void abandon() { if (f) { std::fclose(f); f = nullptr; } }
  };
#endif
  std::string dir_;
  uint64_t cap_ = kCapBytes;
  const char* prefix_ = "sp_";   // what the names of our files begin with (trim touches no other)
};

}  // namespace ember::display
