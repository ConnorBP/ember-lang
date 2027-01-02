// console/native/pocket_jit_guard.cpp - see pocket_jit_guard.hpp.
#include "pocket_jit_guard.hpp"

#include "console_market.hpp"   // ember::console::sha256_hex

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <sstream>

#if defined(__unix__) || defined(__APPLE__)
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

namespace fs = std::filesystem;

namespace ember::pocket {

namespace {

// What the crash handler may touch: plain static buffers set by arm() BEFORE g_armed is raised.
char g_crash_path[1024];
char g_crash_key[256];
char g_marker_path[1024], g_booting_path[1024];
std::atomic<bool> g_booting{false};
bool (*volatile g_crash_note)() = nullptr;
volatile std::sig_atomic_t g_armed = 0;

#if defined(__unix__) || defined(__APPLE__)
alignas(16) char g_alt_stack[64 * 1024];

void crash_handler(int sig) {
    bool others = false;      // it is somebody else's crash, and noted there
    if (bool (*note)() = g_crash_note) others = note();
    if (g_armed && others) { g_armed = 0; ::unlink(g_marker_path); }
    if (g_armed) {
        const int fd = ::open(g_crash_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) {
            const size_t n = std::strlen(g_crash_key);
            ssize_t w = ::write(fd, g_crash_key, n);
            (void)w;
            ::fsync(fd);
            ::close(fd);
        }
    }
    // SA_RESETHAND restored the default action: raise it again so the status (128 + sig) and core dumps are as before.
    std::raise(sig);
}
#endif

bool write_file_sync(const std::string& path, const std::string& text) {
#if defined(__unix__) || defined(__APPLE__)
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return false;
    bool ok = true;
    size_t off = 0;
    while (off < text.size()) {
        const ssize_t w = ::write(fd, text.data() + off, text.size() - off);
        if (w < 0) { if (errno == EINTR) continue; ok = false; break; }
        off += size_t(w);
    }
    if (ok) ::fsync(fd);
    ::close(fd);
    return ok;
#else
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f << text;
    return bool(f);
#endif
}

void fsync_dir(const std::string& dir) {
#if defined(__unix__) || defined(__APPLE__)
    const int fd = ::open(dir.c_str(), O_RDONLY);
    if (fd >= 0) { ::fsync(fd); ::close(fd); }
#else
    (void)dir;
#endif
}

std::string read_first_line(const std::string& path, bool* exists) {
    std::ifstream f(path, std::ios::binary);
    if (exists) *exists = bool(f);
    std::string line;
    if (f) std::getline(f, line);
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ')) line.pop_back();
    return line;
}

// The marker's second line is "<pid> <start time>" of the process that armed it. A marker whose owner is still running is not a
// crash: another instance on the same saves dir must leave it alone. The start time (Linux, clock ticks since boot) guards against a
// pid reused after a reboot or a power cut. EPERM from kill(pid, 0) means the process exists.
unsigned long long process_start_time(long pid) {
#if defined(__linux__)
    std::ifstream f("/proc/" + std::to_string(pid) + "/stat");
    std::string line;
    if (!f || !std::getline(f, line)) return 0;
    const size_t rp = line.rfind(')');
    if (rp == std::string::npos) return 0;
    std::istringstream in(line.substr(rp + 1));
    std::string tok;
    for (int i = 0; i < 20; ++i)   // state is field 3; starttime is field 22
        if (!(in >> tok)) return 0;
    return std::strtoull(tok.c_str(), nullptr, 10);
#else
    (void)pid;
    return 0;
#endif
}

// The marker's third line, "level N": the code generation level of the load that armed it (0 when the line is absent: an older marker).
int read_marker_level(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::string line;
    if (!f || !std::getline(f, line) || !std::getline(f, line) || !std::getline(f, line)) return 0;
    return line.compare(0, 6, "level ") == 0 ? std::atoi(line.c_str() + 6) : 0;
}

bool marker_owner_alive(const std::string& path) {
#if defined(__unix__) || defined(__APPLE__)
    std::ifstream f(path, std::ios::binary);
    std::string key, own;
    if (!f || !std::getline(f, key) || !std::getline(f, own)) return false;
    long pid = 0;
    unsigned long long start = 0;
    if (std::sscanf(own.c_str(), "%ld %llu", &pid, &start) < 1 || pid <= 0) return false;
    if (pid == long(::getpid())) return false;   // our own earlier marker (a re-init in this process) is stale
    if (::kill(pid_t(pid), 0) != 0 && errno != EPERM) return false;
    if (start != 0) {
        const unsigned long long now = process_start_time(pid);
        if (now != 0 && now != start) return false;
    }
    return true;
#else
    (void)path;
    return false;
#endif
}

}  // namespace

static std::string own_stamp() {
#if defined(__unix__) || defined(__APPLE__)
    const long pid = long(::getpid());
    return std::to_string(pid) + " " + std::to_string(process_start_time(pid)) + "\n";
#else
    return "0 0\n";
#endif
}

std::string cart_text_sha256(const std::string& src) {
    // The same text is asked for several times during one start (is the cart locked, on which level, what to write into the record, the
    // leaderboard, the shader pace): the last text and its hash are remembered. The whole text is compared, so a changed one never gets the
    // hash of another; that is a hundred times cheaper than the hash (20 ms for a game of 600 KB on a handheld).
    static std::mutex mu;
    static std::string last, hex;
    std::lock_guard<std::mutex> lk(mu);
    if (hex.empty() || last != src) {
        hex = ember::console::sha256_hex(reinterpret_cast<const uint8_t*>(src.data()), src.size());
        last = src;
    }
    return hex;
}

// (the id is cut at 160 bytes: the key must fit the crash handler's buffer, and the hash of the text already tells the games apart)
std::string jit_key(const std::string& id, const std::string& src) { return cart_text_sha256(src) + " " + id.substr(0, 160); }

std::string file_identity(const std::string& path) {
    // sha256 of the file's bytes: it survives a copy (the packaged launcher copies the binary to a fresh RAM directory on
    // every launch from a noexec SD card, so size+mtime changed each start and the strikes were dropped).
    std::ifstream f(path, std::ios::binary);
    if (!f) return "unknown";
    const std::string bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (bytes.empty()) return "unknown";
    return ember::console::sha256_hex(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size());
}

std::string exe_identity() {
    static const std::string id = [] {
#if defined(__linux__)
        return file_identity("/proc/self/exe");
#elif defined(__APPLE__)
        char buf[4096];
        uint32_t n = sizeof buf;
        if (_NSGetExecutablePath(buf, &n) == 0) return file_identity(buf);
        return std::string("unknown");
#else
        return std::string("unknown");
#endif
    }();
    return id;
}

std::string JitGuard::booting_path() const { return (fs::path(dir_) / "jit.booting").string(); }
std::string JitGuard::crashed_path() const { return (fs::path(dir_) / "jit.crashed").string(); }
std::string JitGuard::quarantine_path() const { return (fs::path(dir_) / "jit_quarantine.txt").string(); }

int JitGuard::strikes(const std::string& key) const {
    const auto it = strikes_.find(key);
    return it == strikes_.end() ? 0 : it->second;
}

void JitGuard::load_list() {
    strikes_.clear();
    level0_.clear();
    stale_.clear();
    std::ifstream f(quarantine_path(), std::ios::binary);
    if (!f) return;
    std::string line;
    bool first = true, same_build = false;
    while (std::getline(f, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.empty()) continue;
        if (first) {
            first = false;
            same_build = line == "exe " + exe_identity();
            if (!same_build) return;   // another build: every entry expires
            continue;
        }
        if (line.compare(0, 7, "level0 ") == 0) {   // a key that crashed above level 0 (the keys start with a hex digit: no clash)
            if (line.size() > 7) level0_.insert(line.substr(7));
            continue;
        }
        if (line.compare(0, 6, "stale ") == 0) {   // one stale marker without a crash record (the keys start with a hex digit: no clash)
            if (line.size() > 6) stale_.insert(line.substr(6));
            continue;
        }
        const size_t sp = line.rfind(' ');
        if (sp == std::string::npos || sp == 0) continue;
        const int n = std::atoi(line.c_str() + sp + 1);
        if (n > 0) strikes_[line.substr(0, sp)] = n;
    }
}

void JitGuard::save_list() {
    if (!usable_) return;
    std::string text = "exe " + exe_identity() + "\n";
    for (const auto& kv : strikes_)
        if (kv.second > 0) text += kv.first + " " + std::to_string(kv.second) + "\n";
    for (const std::string& k : level0_) text += "level0 " + k + "\n";
    for (const std::string& k : stale_) text += "stale " + k + "\n";
    const std::string tmp = quarantine_path() + ".tmp";
    if (!write_file_sync(tmp, text)) return;
    std::error_code ec;
    fs::rename(tmp, quarantine_path(), ec);
    if (ec) { fs::remove(tmp, ec); return; }
    fsync_dir(dir_);
}

void JitGuard::read_clean_ticks() {
    if (const char* e = std::getenv("EMBER_POCKET_JIT_CLEAN_TICKS")) {
        const long v = std::strtol(e, nullptr, 10);
        if (v >= 1) clean_ticks_ = int(std::min<long>(v, 2000000000L));
    }
}

void JitGuard::init(const std::string& saves_dir) {
    dir_ = saves_dir;
    interp_once_.clear();
    armed_ = false;
    broke_ = false;
    std::error_code ec;
    if (dir_.empty()) { usable_ = false; return; }
    fs::create_directories(dir_, ec);
    usable_ = !ec && fs::is_directory(dir_, ec);
    if (!usable_) {
        // The JIT stays on (plan 4.7), without the crash marker: say so once, as arm() does for a read-only directory.
        if (!warned_) {
            warned_ = true;
            std::fprintf(stderr, "jit guard: cannot use %s as the saves directory: crash quarantine is off\n", dir_.c_str());
        }
        return;
    }
    load_list();
    bool had_marker = false;
    const std::string stale_key = read_first_line(booting_path(), &had_marker);
    bool had_record = false;
    const std::string crash_key = read_first_line(crashed_path(), &had_record);
    if (had_marker && marker_owner_alive(booting_path())) {
        // Another running instance owns this marker: not a crash. Leave its marker and any crash record alone.
        read_clean_ticks();
        return;
    }
    broke_ = had_marker || had_record;   // (a record alone: the marker could not be written)
    if (had_marker) {
        const bool matching_record = had_record && !stale_key.empty() && crash_key == stale_key;
        const int level = read_marker_level(booting_path());
        if (matching_record && level > 0) {
            // A crash above level 0: the cart goes to level 0 and keeps the JIT; no strike, no interpreter load.
            level0_.insert(stale_key);
            stale_.erase(stale_key);
            save_list();
        } else if (matching_record) {
            interp_once_ = stale_key;   // a crash at level 0: one interpreter load and a strike
            ++strikes_[stale_key];
            stale_.erase(stale_key);
            save_list();
        } else if (!stale_key.empty() && stale_.count(stale_key) != 0) {
            // The second stale marker without a record for this cart and no clean run between (tick_clean forgets the first): a hang, not a
            // flat battery. One strike at the level it was made at: above level 0 the cart moves to level 0, at level 0 it is a strike.
            stale_.erase(stale_key);
            if (level > 0) {
                level0_.insert(stale_key);
            } else {
                interp_once_ = stale_key;
                ++strikes_[stale_key];
            }
            save_list();
        } else {
            interp_once_ = stale_key;   // the first one costs one interpreter load and is remembered
            if (!stale_key.empty()) { stale_.insert(stale_key); save_list(); }
        }
    }
    std::error_code rec;
    fs::remove(booting_path(), rec);
    fs::remove(crashed_path(), rec);   // an orphan record (no marker, or another key) is discarded
    read_clean_ticks();
}

bool JitGuard::quarantined(const std::string& key, std::string* reason) {
    if (strikes(key) >= 2) {
        if (reason) *reason = "quarantined after 2 crashes with the JIT; remove the line from jit_quarantine.txt or pass --jit-retry";
        return true;
    }
    if (!interp_once_.empty() && key == interp_once_) {
        interp_once_.clear();
        if (reason) *reason = "crash with the JIT last time; retrying the JIT next time";
        return true;
    }
    return false;
}

void JitGuard::arm(const std::string& key, int level) {
    key_ = key;
    clean_ = 0;
    // The handler's buffers first, then the flag, then the marker file: a crash while writing the marker is still recorded.
    if (!usable_) { armed_ = false; g_armed = 0; return; }
    const std::string cp = crashed_path();
    if (cp.size() >= sizeof g_crash_path || key.size() >= sizeof g_crash_key) { armed_ = false; g_armed = 0; return; }   // (a cut path would write the marker somewhere else)
    std::snprintf(g_crash_path, sizeof g_crash_path, "%s", cp.c_str());
    std::snprintf(g_crash_key, sizeof g_crash_key, "%s", key.c_str());
    std::snprintf(g_marker_path, sizeof g_marker_path, "%s", booting_path().c_str());
    std::atomic_signal_fence(std::memory_order_release);
    g_armed = 1;
    armed_ = true;
    if (!write_file_sync(booting_path(), key + "\n" + own_stamp() + "level " + std::to_string(level > 0 ? level : 0) + "\n")) {
        if (!warned_) {
            warned_ = true;
            std::fprintf(stderr, "jit guard: cannot write %s: crash quarantine is off\n", booting_path().c_str());
        }
        return;
    }
    fsync_dir(dir_);
}

void JitGuard::disarm() {
    g_armed = 0;
    if (!armed_) return;
    armed_ = false;
    std::error_code ec;
    fs::remove(booting_path(), ec);
}

void JitGuard::tick_clean() {
    if (!armed_) return;
    if (++clean_ < clean_ticks_) return;
    const bool had_strikes = strikes_.erase(key_) > 0;
    const bool had_stale = stale_.erase(key_) > 0;
    if (had_strikes || had_stale) save_list();   // a clean session resets the counts
    disarm();
}

void forget_marker() {
#if defined(__unix__) || defined(__APPLE__)
    if (g_booting.exchange(false)) ::unlink(g_booting_path);
    if (!g_armed) return;
    g_armed = 0;
    ::unlink(g_marker_path);
#endif
}

void set_boot_marker(const std::string& path) {
    g_booting.store(false);
    if (path.empty() || path.size() >= sizeof g_booting_path) return;
    std::snprintf(g_booting_path, sizeof g_booting_path, "%s", path.c_str());
    g_booting.store(true);
}

void set_crash_note(bool (*fn)()) { g_crash_note = fn; }

void install_crash_handler() {
#if defined(__unix__) || defined(__APPLE__)
    static bool done = false;
    if (done) return;
    done = true;
    stack_t ss{};
    ss.ss_sp = g_alt_stack;
    ss.ss_size = sizeof g_alt_stack;
    ss.ss_flags = 0;
    sigaltstack(&ss, nullptr);
    struct sigaction sa{};
    sa.sa_handler = crash_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_ONSTACK | SA_RESETHAND;
    for (int sig : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT}) sigaction(sig, &sa, nullptr);
#endif
}

void install_thread_altstack() {
#if defined(__unix__) || defined(__APPLE__)
    static thread_local char alt[64 * 1024];
    stack_t ss{};
    ss.ss_sp = alt;
    ss.ss_size = sizeof alt;
    ss.ss_flags = 0;
    sigaltstack(&ss, nullptr);
#endif
}

void remove_thread_altstack() {
#if defined(__unix__) || defined(__APPLE__)
    stack_t ss{};
    ss.ss_flags = SS_DISABLE;   // the stack is a thread_local array that goes away with the thread: leave nothing pointing at it
    sigaltstack(&ss, nullptr);
#endif
}

}  // namespace ember::pocket
