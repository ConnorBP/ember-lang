// console/native/pocket_jit_guard.cpp - see pocket_jit_guard.hpp.
#include "pocket_jit_guard.hpp"

#include "console_market.hpp"   // ember::console::sha256_hex

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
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
volatile std::sig_atomic_t g_armed = 0;

#if defined(__unix__) || defined(__APPLE__)
alignas(16) char g_alt_stack[64 * 1024];

void crash_handler(int sig) {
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

}  // namespace

std::string jit_key(const std::string& id, const std::string& src) {
    return ember::console::sha256_hex(reinterpret_cast<const uint8_t*>(src.data()), src.size()) + " " + id;
}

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
    const std::string tmp = quarantine_path() + ".tmp";
    if (!write_file_sync(tmp, text)) return;
    std::error_code ec;
    fs::rename(tmp, quarantine_path(), ec);
    if (ec) { fs::remove(tmp, ec); return; }
    fsync_dir(dir_);
}

void JitGuard::init(const std::string& saves_dir) {
    dir_ = saves_dir;
    interp_once_.clear();
    armed_ = false;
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
    if (had_marker) {
        interp_once_ = stale_key;   // a stale marker costs one interpreter load, a strike only with a matching crash record
        if (had_record && !stale_key.empty() && crash_key == stale_key) {
            ++strikes_[stale_key];
            save_list();
        }
    }
    std::error_code rec;
    fs::remove(booting_path(), rec);
    fs::remove(crashed_path(), rec);   // an orphan record (no marker, or another key) is discarded
    if (const char* e = std::getenv("EMBER_POCKET_JIT_CLEAN_TICKS")) {
        const long v = std::strtol(e, nullptr, 10);
        if (v >= 1) clean_ticks_ = int(std::min<long>(v, 2000000000L));
    }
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

void JitGuard::arm(const std::string& key) {
    key_ = key;
    clean_ = 0;
    // The handler's buffers first, then the flag, then the marker file: a crash while writing the marker is still recorded.
    if (!usable_) { armed_ = false; g_armed = 0; return; }
    const std::string cp = crashed_path();
    std::snprintf(g_crash_path, sizeof g_crash_path, "%s", cp.c_str());
    std::snprintf(g_crash_key, sizeof g_crash_key, "%s", key.c_str());
    g_armed = 1;
    armed_ = true;
    if (!write_file_sync(booting_path(), key + "\n")) {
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
    if (strikes_.erase(key_) > 0) save_list();   // a clean session resets the count
    disarm();
}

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

}  // namespace ember::pocket
