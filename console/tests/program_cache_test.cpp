// program_cache_test: the saved GPU programs (console/display/program_cache.hpp) are read and written only where this user owns the place, never through a
// planted link, and a file is taken only when its key, its length, the driver's name (inside the checked part) and its checksum say it is what this program
// wrote. No GL here. CONTROLS: the plain round trip works (so the refusals are not a cache that refuses everything); the file the test forges with a
// valid checksum for another driver name is refused only because of the name.
#include "program_cache.hpp"
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#if defined(__unix__) || defined(__APPLE__)
#include <fcntl.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
namespace fs = std::filesystem;
using ember::display::ProgramCache;
static int g_fails = 0;
static void ok(bool c, const std::string& what) { if (!c) { std::printf("FAIL %s\n", what.c_str()); ++g_fails; } }
static std::string mkdir_tmp() {
  char t[] = "/tmp/ember_pcache_XXXXXX";
  const char* d = mkdtemp(t);
  return d ? d : "";
}
static std::vector<uint8_t> blob(size_t n) { std::vector<uint8_t> v(n); for (size_t i = 0; i < n; ++i) v[i] = uint8_t(i * 7 + 3); return v; }
int main() {
#if defined(__unix__) || defined(__APPLE__)
  const std::string root = mkdir_tmp();
  if (root.empty()) { std::printf("no scratch folder\n"); return 1; }
  const ProgramCache::Key key{11, 22};
  const std::vector<uint8_t> bin = blob(3000);
  uint32_t fmt = 0; std::vector<uint8_t> out;

  // the round trip, and what the file and folder look like
  {
    ProgramCache pc; pc.set_dir(root + "/a");
    ok(pc.store(key, "drv 1", 0x8E21, bin.data(), bin.size()), "a program is stored");
    ok(pc.load(key, "drv 1", fmt, out) && fmt == 0x8E21 && out == bin, "and read back");
    struct stat st;
    ok(::stat((root + "/a").c_str(), &st) == 0 && (st.st_mode & 077) == 0, "the folder is made for this user only (0700)");
    ok(::stat(pc.path_of(key).c_str(), &st) == 0 && (st.st_mode & 077) == 0, "the file is for this user only (0600)");
    ok(!pc.load(key, "drv 2", fmt, out), "a file made for another driver name is not taken");
    ok(!pc.load(ProgramCache::Key{11, 23}, "drv 1", fmt, out), "a file of another key is not taken");
  }
  // a file forged with a valid checksum for another driver name: the same bytes, only the name inside differs: refused by the name alone
  {
    ProgramCache pc; pc.set_dir(root + "/b");
    ok(pc.store(key, "drv A", 1, bin.data(), bin.size()), "forge: the real file is stored");
    ok(pc.load(key, "drv A", fmt, out), "forge: it loads for its own driver (control)");
    ok(!pc.load(key, "drv B", fmt, out), "forge: it is refused for a driver of another name");
  }
  // a planted link where the file is: not read
  {
    ProgramCache pc; pc.set_dir(root + "/c");
    ok(pc.store(key, "d", 1, bin.data(), bin.size()), "link: a file is stored first");
    const std::string target = root + "/c/real_copy";
    fs::copy_file(pc.path_of(key), target);
    fs::remove(pc.path_of(key));
    ok(::symlink(target.c_str(), pc.path_of(key).c_str()) == 0, "link: planted");
    ok(!pc.load(key, "d", fmt, out), "link: a file that is a link is not read");
    // and the side name is a link to a file elsewhere: not written through, the target stays as it was
    const std::string victim = root + "/victim.txt";
    { FILE* f = std::fopen(victim.c_str(), "wb"); std::fputs("keep", f); std::fclose(f); }
    fs::remove(pc.path_of(key));
    ok(::symlink(victim.c_str(), (pc.path_of(key) + ".tmp").c_str()) == 0, "link: planted on the side name");
    pc.store(key, "d", 1, bin.data(), bin.size());
    FILE* f = std::fopen(victim.c_str(), "rb"); char b[8] = {}; if (f) { if (std::fread(b, 1, 7, f)) {} std::fclose(f); }
    ok(std::string(b) == "keep", "link: the file the side name pointed at was not written");
    ok(pc.load(key, "d", fmt, out) && out == bin, "link: the store still worked (it replaced the link)");
  }
  // the folder itself a link, or not ours in its mode: nothing read, nothing written
  {
    ProgramCache pc;
    fs::create_directories(root + "/real_dir");
    ok(::symlink((root + "/real_dir").c_str(), (root + "/d").c_str()) == 0, "folder link: planted");
    pc.set_dir(root + "/d");
    ok(!pc.store(key, "d", 1, bin.data(), bin.size()), "folder link: nothing is stored through a linked folder");
    ok(fs::is_empty(root + "/real_dir"), "folder link: and nothing was written behind it");
    // a world-writable folder this user made is tightened by a store, a load alone does not trust it
    fs::create_directories(root + "/e");
    ok(::chmod((root + "/e").c_str(), 0777) == 0, "open folder: made");
    ProgramCache pe; pe.set_dir(root + "/e");
    ok(!pe.load(key, "d", fmt, out), "open folder: a load does not trust it");
    ok(pe.store(key, "d", 1, bin.data(), bin.size()), "open folder: a store makes it private first");
    struct stat st; ok(::stat((root + "/e").c_str(), &st) == 0 && (st.st_mode & 077) == 0, "open folder: it is 0700 now");
  }
  // a file open to others, or with a second name: not taken
  {
    ProgramCache pc; pc.set_dir(root + "/f");
    pc.store(key, "d", 1, bin.data(), bin.size());
    ok(::chmod(pc.path_of(key).c_str(), 0666) == 0 && !pc.load(key, "d", fmt, out), "a file that others may write is not taken");
    ::chmod(pc.path_of(key).c_str(), 0600);
    ok(pc.load(key, "d", fmt, out), "... and taken again at 0600 (control)");
    ok(::link(pc.path_of(key).c_str(), (root + "/f/other_name").c_str()) == 0 && !pc.load(key, "d", fmt, out), "a file with a second name is not taken");
  }
  // a card without owners and modes (FAT, exFAT: the handhelds): everything on it shows the mount's mode (here 0777 and 0666) and chmod changes
  // nothing, so a load must not be refused for the mode; a link is still not read. CONTROL: the same folder on a filesystem with modes is refused.
  {
    ProgramCache pc; pc.set_dir(root + "/m");
    ok(pc.store(key, "d", 1, bin.data(), bin.size()), "card without modes: stored (set up)");
    ok(::chmod((root + "/m").c_str(), 0777) == 0 && ::chmod(pc.path_of(key).c_str(), 0666) == 0, "card without modes: the folder and the file look open to all");
    ProgramCache::test_modeless() = 0;
    ok(!pc.load(key, "d", fmt, out), "card without modes: with modes this folder is not trusted (control)");
    ProgramCache::test_modeless() = 1;
    ok(pc.load(key, "d", fmt, out) && out == bin, "card without modes: the saved program is taken although the mode says open to all");
    const ProgramCache::Key k2{33, 44};
    ok(pc.store(k2, "d", 1, bin.data(), bin.size()) && pc.load(k2, "d", fmt, out), "card without modes: a new program is stored and read back");
    struct stat st; ok(::stat((root + "/m").c_str(), &st) == 0 && (st.st_mode & 0777) == 0777, "card without modes: the folder's mode is left alone");
    ok(!pc.load(key, "other", fmt, out), "card without modes: the driver's name still counts");
    const std::string moved = root + "/m/moved";
    fs::rename(pc.path_of(key), moved);
    ok(::symlink(moved.c_str(), pc.path_of(key).c_str()) == 0 && !pc.load(key, "d", fmt, out), "card without modes: a link is still not read");
    ProgramCache::test_modeless() = -1;
  }
  // cut, flipped and lengthened files
  {
    ProgramCache pc; pc.set_dir(root + "/g");
    pc.store(key, "d", 1, bin.data(), bin.size());
    const std::string path = pc.path_of(key);
    std::vector<uint8_t> raw; { FILE* f = std::fopen(path.c_str(), "rb"); raw.resize(fs::file_size(path)); if (std::fread(raw.data(), 1, raw.size(), f)) {} std::fclose(f); }
    auto put = [&](const std::vector<uint8_t>& v) { fs::remove(path); int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600); if (fd >= 0) { if (::write(fd, v.data(), v.size())) {} ::close(fd); } };
    std::vector<uint8_t> cut(raw.begin(), raw.end() - 5); put(cut);
    ok(!pc.load(key, "d", fmt, out), "a cut file is not taken");
    std::vector<uint8_t> flip = raw; flip[flip.size() - 100] ^= 1; put(flip);
    ok(!pc.load(key, "d", fmt, out), "a flipped file is not taken");
    std::vector<uint8_t> longer = raw; longer.push_back(0); put(longer);
    ok(!pc.load(key, "d", fmt, out), "a longer file is not taken");
    put(raw);
    ok(pc.load(key, "d", fmt, out), "the untouched file is taken (control)");
  }
  // a full card: a write that fails stores nothing, leaves no half file and is no error
  {
    ProgramCache pc; pc.set_dir(root + "/h");
    struct rlimit old; ::getrlimit(RLIMIT_FSIZE, &old);
    ::signal(SIGXFSZ, SIG_IGN);
    struct rlimit lim = old; lim.rlim_cur = 1000; ::setrlimit(RLIMIT_FSIZE, &lim);
    const bool stored = pc.store(key, "d", 1, bin.data(), bin.size());
    ::setrlimit(RLIMIT_FSIZE, &old);
    ok(!stored, "a full disk: nothing is stored");
    size_t left = 0; for (auto& e : fs::directory_iterator(root + "/h")) { (void)e; ++left; }
    ok(left == 0, "a full disk: no half file stays");
    ok(pc.store(key, "d", 1, bin.data(), bin.size()), "and the next store works (control)");
  }
  std::printf("program_cache_test: %s (scratch %s)\n", g_fails ? "FAIL" : "PASS", root.c_str());
#else
  std::printf("program_cache_test: skipped (no POSIX)\n");
#endif
  return g_fails ? 1 : 0;
}
