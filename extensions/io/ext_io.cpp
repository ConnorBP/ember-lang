// ext_io.cpp - ember extension: OS I/O (console, file, path, directory, process).
//
// Implements the full five-group OS I/O surface (docs/planning/plan_OS_IO_EXTENSIONS.md)
// with granular sub-registrations: register_console, register_file, register_path,
// register_dir, register_exec, register_spawn, register_process, register_natives
// (core subset), and register_all.
//
// Every native is gated behind a fine-grained capability bit (security by
// default): PERM_CONSOLE, PERM_FS_READ, PERM_FS_WRITE, or PERM_PROCESS.
// PERM_FFI remains the all-bits alias so `--ffi` and existing hosts continue
// to work. Handles ("dir", "proc") are 1-based integers into host-heap vectors
// guarded by a mutex; reset() closes and releases all live OS handles.
#include "ext_io.hpp"
#include "ast.hpp"                  // type_i64/void/f64, bind_handle
#include "binding_builder.hpp"      // BindingBuilder, PERM_*
#include "../string/ext_string.hpp" // slot(), alloc()
#include "../array/ext_array.hpp"   // copy_bytes(), with_bytes(), alloc_bytes()
#include "handle_table.hpp"           // generation-tagged handles (GA-SAFE-03)

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#elif !defined(__EMSCRIPTEN__)
#  include <cerrno>
#  include <fcntl.h>
#  include <sys/types.h>
#  include <sys/wait.h>
#  include <unistd.h>
#endif

using namespace ember;

namespace ember::ext_io {

namespace {

static constexpr size_t kMaxOpenDirs = 4096;
static constexpr size_t kMaxOpenProcs = 1024;
static constexpr size_t kMaxExecCaptureBytes = 16u * 1024u * 1024u;  // 16 MiB cap

bool valid_cstr_arg(const std::string* s) noexcept {
    return s && !s->empty() && s->find('\0') == std::string::npos;
}

// ---------------------------------------------------------------------------
// Host slot stores for directory iterators ("dir") and subprocesses ("proc").
// ---------------------------------------------------------------------------
struct DirSlot {
    std::unique_ptr<std::filesystem::directory_iterator> it;
    bool valid = false;
};

struct ProcSlot {
#if defined(_WIN32)
    HANDLE handle = nullptr;
#elif !defined(__EMSCRIPTEN__)
    pid_t pid = -1;
#endif
    bool valid = false;
    bool finished = false;
    bool waiting = false;
    int exit_code = -1;
};

// Generation-tagged handles (src/handle_table.hpp): a closed or reused dir/proc
// handle is rejected instead of acting on the slot's next owner. g_io_mu stays
// the compound-operation lock; lock order is g_io_mu, then a table's own mutex.
// No blocking wait (waitpid without WNOHANG, WaitForSingleObject) ever runs
// under either: proc_wait copies the pid/handle out first.
std::mutex g_io_mu;
HandleTable<DirSlot> g_dirs;
HandleTable<ProcSlot> g_procs;

void close_proc_slot_locked(ProcSlot& slot, bool wait_if_running) noexcept {
    if (!slot.valid) return;
#if defined(_WIN32)
    if (slot.handle) {
        if (wait_if_running && !slot.finished) {
            WaitForSingleObject(slot.handle, INFINITE);
            DWORD code = 0;
            if (GetExitCodeProcess(slot.handle, &code)) slot.exit_code = int(code);
            slot.finished = true;
        }
        CloseHandle(slot.handle);
        slot.handle = nullptr;
    }
#elif !defined(__EMSCRIPTEN__)
    if (slot.pid > 0 && !slot.finished && !slot.waiting) {
        int status = 0;
        pid_t r = ::waitpid(slot.pid, &status, wait_if_running ? 0 : WNOHANG);
        if (r == slot.pid) {
            slot.finished = true;
            slot.exit_code = WIFEXITED(status) ? WEXITSTATUS(status)
                           : (WIFSIGNALED(status) ? (128 + WTERMSIG(status)) : -1);
        }
    }
    slot.pid = -1;
#else
    (void)wait_if_running;
#endif
    slot.valid = false;
}

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
int decode_posix_wait_status(int status) noexcept {
    if (status == -1) return -1;
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return -1;
}
#endif

// ---------------------------------------------------------------------------
// path string helpers -- pure manipulation (find last '/' or '\\'), no FS access.
// ---------------------------------------------------------------------------
std::string path_basename_str(const std::string& p) {
    if (p.empty()) return std::string();
    size_t end = p.size();
    while (end > 0 && (p[end - 1] == '/' || p[end - 1] == '\\')) --end;
    if (end == 0) return std::string();
    size_t pos = end;
    while (pos > 0 && p[pos - 1] != '/' && p[pos - 1] != '\\') --pos;
    return p.substr(pos, end - pos);
}

std::string path_dirname_str(const std::string& p) {
    if (p.empty()) return std::string(".");
    size_t end = p.size();
    while (end > 0 && (p[end - 1] == '/' || p[end - 1] == '\\')) --end;
    if (end == 0) return std::string(".");
    size_t pos = end;
    while (pos > 0 && p[pos - 1] != '/' && p[pos - 1] != '\\') --pos;
    if (pos == 0) return std::string(".");
    while (pos > 0 && (p[pos - 1] == '/' || p[pos - 1] == '\\')) --pos;
    if (pos == 0) return std::string("/");
    return p.substr(0, pos);
}

FILE* open_write_binary(const char* path) {
#if defined(_WIN32)
    return std::fopen(path, "wb");
#elif defined(__EMSCRIPTEN__)
    return std::fopen(path, "wb");
#else
    int flags = O_WRONLY | O_CREAT | O_TRUNC;
#ifdef O_CLOEXEC
    flags |= O_CLOEXEC;
#endif
    int fd = ::open(path, flags, 0644);
    if (fd < 0) return nullptr;
    FILE* fp = ::fdopen(fd, "wb");
    if (!fp) { ::close(fd); return nullptr; }
    return fp;
#endif
}

}  // namespace

// ---------------------------------------------------------------------------
// CONSOLE / FILE / PATH / DIR / PROCESS natives (extern "C")
// ---------------------------------------------------------------------------
extern "C" {

// --- CONSOLE ---
static void n_print(int64_t h) {
    const std::optional<std::string> s_copy = ext_string::copy(h);  // F-5: copy out, never hold a raw slot pointer
    const std::string* s = s_copy ? &*s_copy : nullptr;
    if (s && !s->empty()) std::fwrite(s->data(), 1, s->size(), stdout);
}

static void n_println(int64_t h) {
    const std::optional<std::string> s_copy = ext_string::copy(h);  // F-5: copy out, never hold a raw slot pointer
    const std::string* s = s_copy ? &*s_copy : nullptr;
    if (s && !s->empty()) std::fwrite(s->data(), 1, s->size(), stdout);
    std::fputc('\n', stdout);
}

static void n_print_i64(int64_t v) {
    char buf[32];
    int n = std::snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(v));
    if (n > 0) std::fwrite(buf, 1, static_cast<size_t>(n), stdout);
}

static void n_print_f64(double v) {
    char buf[64];
    int n = v != v ? std::snprintf(buf, sizeof(buf), "nan") : std::snprintf(buf, sizeof(buf), "%g", v);   // never "-nan": the sign is the processor's
    if (n > 0) std::fwrite(buf, 1, static_cast<size_t>(n), stdout);
}

static int64_t n_read_line() {
    std::string line;
    char buf[1024];
    while (true) {
        if (!std::fgets(buf, static_cast<int>(sizeof(buf)), stdin)) {
            if (line.empty()) return 0;
            break;
        }
        line += buf;
        size_t nl = line.find('\n');
        if (nl != std::string::npos) {
            line.erase(nl);
            break;
        }
    }
    return ext_string::alloc(std::move(line));
}

// --- FILE ---
static constexpr unsigned long kMaxReadBytes = 1ul << 30;
static int64_t n_file_read_bytes(int64_t path_h) {
    const std::optional<std::string> path_copy = ext_string::copy(path_h);  // F-5: copy out, never hold a raw slot pointer
    const std::string* path = path_copy ? &*path_copy : nullptr;
    if (!valid_cstr_arg(path)) return 0;
    FILE* fp = std::fopen(path->c_str(), "rb");
    if (!fp) return 0;
    if (std::fseek(fp, 0, SEEK_END) != 0) { std::fclose(fp); return 0; }
    long sz = std::ftell(fp);
    if (sz < 0) { std::fclose(fp); return 0; }
    if (static_cast<unsigned long>(sz) > kMaxReadBytes) { std::fclose(fp); return 0; }
    if (std::fseek(fp, 0, SEEK_SET) != 0) { std::fclose(fp); return 0; }
    std::vector<uint8_t> buf;
    try {
        buf.resize(static_cast<size_t>(sz));
    } catch (const std::exception&) {
        std::fclose(fp);
        return 0;
    }
    size_t got = 0;
    if (sz > 0) {
        got = std::fread(buf.data(), 1, static_cast<size_t>(sz), fp);
        buf.resize(got);
    }
    std::fclose(fp);
    return ext_array::alloc_bytes(buf.data(), static_cast<int64_t>(got));
}

static int64_t n_file_write_bytes(int64_t path_h, int64_t data_h) {
    const std::optional<std::string> path_copy = ext_string::copy(path_h);  // F-5: copy out, never hold a raw slot pointer
    const std::string* path = path_copy ? &*path_copy : nullptr;
    if (!valid_cstr_arg(path)) return 0;
    std::vector<uint8_t> bytes;
    if (!ext_array::copy_bytes(data_h, bytes)) return 0;
    const uint8_t* data = bytes.data();
    const int64_t len = int64_t(bytes.size());
    FILE* fp = open_write_binary(path->c_str());
    if (!fp) return 0;
    bool ok = true;
    if (len > 0 && data) {
        size_t wrote = std::fwrite(data, 1, static_cast<size_t>(len), fp);
        ok = (wrote == static_cast<size_t>(len));
    }
    if (std::fclose(fp) != 0) ok = false;
    return ok ? 1 : 0;
}

static int64_t n_file_exists(int64_t path_h) {
    const std::optional<std::string> path_copy = ext_string::copy(path_h);  // F-5: copy out, never hold a raw slot pointer
    const std::string* path = path_copy ? &*path_copy : nullptr;
    if (!valid_cstr_arg(path)) return 0;
    std::error_code ec;
    return std::filesystem::is_regular_file(*path, ec) && !ec ? 1 : 0;
}

// --- PATH ---
static int64_t n_path_exists(int64_t path_h) {
    const std::optional<std::string> path_copy = ext_string::copy(path_h);  // F-5: copy out, never hold a raw slot pointer
    const std::string* path = path_copy ? &*path_copy : nullptr;
    if (!valid_cstr_arg(path)) return 0;
    std::error_code ec;
    return std::filesystem::exists(*path, ec) && !ec ? 1 : 0;
}

static int64_t n_path_basename(int64_t path_h) {
    const std::optional<std::string> path_copy = ext_string::copy(path_h);  // F-5: copy out, never hold a raw slot pointer
    const std::string* path = path_copy ? &*path_copy : nullptr;
    if (!path) return ext_string::alloc(std::string());
    return ext_string::alloc(path_basename_str(*path));
}

static int64_t n_path_dirname(int64_t path_h) {
    const std::optional<std::string> path_copy = ext_string::copy(path_h);  // F-5: copy out, never hold a raw slot pointer
    const std::string* path = path_copy ? &*path_copy : nullptr;
    if (!path) return ext_string::alloc(std::string("."));
    return ext_string::alloc(path_dirname_str(*path));
}

// --- DIRECTORY LISTING ---
// dir_open(path: string) -> dir (1-based handle; 0 on failure)
static int64_t n_dir_open(int64_t path_h) {
    const std::optional<std::string> path_copy = ext_string::copy(path_h);  // F-5: copy out, never hold a raw slot pointer
    const std::string* path = path_copy ? &*path_copy : nullptr;
    if (!valid_cstr_arg(path)) return 0;
    try {
        std::error_code ec;
        if (!std::filesystem::is_directory(*path, ec) || ec) return 0;
        auto it = std::make_unique<std::filesystem::directory_iterator>(*path, ec);
        if (ec) return 0;
        std::lock_guard<std::mutex> lk(g_io_mu);
        if (g_dirs.live() >= kMaxOpenDirs) return 0;
        return g_dirs.alloc(DirSlot{std::move(it), true}, 0, "dir");
    } catch (const std::exception&) {
        return 0;
    }
}

// dir_next(d: dir) -> string (next entry filename; empty string at end/error)
static int64_t n_dir_next(int64_t dir_h) {
    try {
        std::string name;
        bool have = false;
        {
            std::lock_guard<std::mutex> lk(g_io_mu);
            g_dirs.with(dir_h, [&](DirSlot& s) {
                if (!s.valid || !s.it) return;
                const std::filesystem::directory_iterator end_it;
                if (*s.it == end_it) return;
                name = (*s.it)->path().filename().string();
                have = true;
                std::error_code ec;
                s.it->increment(ec);
                if (ec) s.it.reset();
            });
        }
        // stale/closed handle, end of directory or error -> empty string
        return ext_string::alloc(have ? std::move(name) : std::string());
    } catch (const std::exception&) {
        return ext_string::alloc(std::string());
    }
}

// dir_close(d: dir) -> void
static void n_dir_close(int64_t dir_h) {
    std::lock_guard<std::mutex> lk(g_io_mu);
    g_dirs.free(dir_h);   // a stale or forged handle is rejected (no-op)
}

// dir_create(path: string) -> i64 (1 if created, 0 if exists/error)
static int64_t n_dir_create(int64_t path_h) {
    const std::optional<std::string> path_copy = ext_string::copy(path_h);  // F-5: copy out, never hold a raw slot pointer
    const std::string* path = path_copy ? &*path_copy : nullptr;
    if (!valid_cstr_arg(path)) return 0;
    try {
        std::error_code ec;
        return std::filesystem::create_directory(*path, ec) && !ec ? 1 : 0;
    } catch (const std::exception&) {
        return 0;
    }
}

// dir_exists(path: string) -> i64 (1 if path exists and is a directory, 0 else)
static int64_t n_dir_exists(int64_t path_h) {
    const std::optional<std::string> path_copy = ext_string::copy(path_h);  // F-5: copy out, never hold a raw slot pointer
    const std::string* path = path_copy ? &*path_copy : nullptr;
    if (!valid_cstr_arg(path)) return 0;
    try {
        std::error_code ec;
        return std::filesystem::is_directory(*path, ec) && !ec ? 1 : 0;
    } catch (const std::exception&) {
        return 0;
    }
}

// --- SUBPROCESS EXECUTION ---
#if !defined(__EMSCRIPTEN__)
static int run_captured_process(const std::string& cmd,
                                std::vector<uint8_t>* out_buf,
                                size_t max_bytes) noexcept {
    try {
#  if defined(_WIN32)
        SECURITY_ATTRIBUTES sa{};
        sa.nLength = sizeof(sa);
        sa.bInheritHandle = TRUE;
        HANDLE read_pipe = nullptr, write_pipe = nullptr;
        if (!CreatePipe(&read_pipe, &write_pipe, &sa, 0)) return -1;
        SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);

        std::string cmdline = "cmd.exe /c " + cmd;
        std::vector<char> mutable_cmd(cmdline.begin(), cmdline.end());
        mutable_cmd.push_back('\0');

        STARTUPINFOA si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = write_pipe;
        si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
        si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
        PROCESS_INFORMATION pi{};
        BOOL ok = CreateProcessA(nullptr, mutable_cmd.data(), nullptr, nullptr, TRUE,
                                 0, nullptr, nullptr, &si, &pi);
        CloseHandle(write_pipe);
        if (!ok) {
            CloseHandle(read_pipe);
            return -1;
        }
        CloseHandle(pi.hThread);
        uint8_t scratch[4096];
        DWORD got = 0;
        while (ReadFile(read_pipe, scratch, sizeof(scratch), &got, nullptr) && got > 0) {
            if (out_buf && out_buf->size() < max_bytes) {
                size_t take = std::min(size_t(got), max_bytes - out_buf->size());
                out_buf->insert(out_buf->end(), scratch, scratch + take);
            }
        }
        CloseHandle(read_pipe);
        WaitForSingleObject(pi.hProcess, INFINITE);
        DWORD code = 0;
        int rc = GetExitCodeProcess(pi.hProcess, &code) ? int(code) : -1;
        CloseHandle(pi.hProcess);
        return rc;
#  else
        int fds[2] = {-1, -1};
        if (::pipe(fds) != 0) return -1;
        pid_t pid = ::fork();
        if (pid < 0) {
            ::close(fds[0]);
            ::close(fds[1]);
            return -1;
        }
        if (pid == 0) {
            ::close(fds[0]);
            (void)::dup2(fds[1], STDOUT_FILENO);
            ::close(fds[1]);
            ::execl("/bin/sh", "sh", "-c", cmd.c_str(), static_cast<char*>(nullptr));
            ::_exit(127);
        }
        ::close(fds[1]);
        uint8_t scratch[4096];
        while (true) {
            ssize_t n = ::read(fds[0], scratch, sizeof(scratch));
            if (n > 0) {
                if (out_buf && out_buf->size() < max_bytes) {
                    size_t take = std::min(size_t(n), max_bytes - out_buf->size());
                    out_buf->insert(out_buf->end(), scratch, scratch + take);
                }
            } else if (n < 0 && errno == EINTR) {
                continue;
            } else {
                break;
            }
        }
        ::close(fds[0]);
        int status = 0;
        pid_t r = -1;
        do {
            r = ::waitpid(pid, &status, 0);
        } while (r < 0 && errno == EINTR);
        return (r == pid) ? decode_posix_wait_status(status) : -1;
#  endif
    } catch (const std::exception&) {
        return -1;
    }
}
#endif

// exec(cmd: string, stdout_dst: i64) -> i64
// Runs cmd synchronously, capturing stdout into caller-sized array<u8>
// `stdout_dst` (or discarding stdout if stdout_dst == 0). Returns the normalized
// process exit code, or -1 on invalid command/handle/spawn failure.
static int64_t n_exec(int64_t cmd_h, int64_t stdout_dst_h) {
    const std::optional<std::string> cmd_copy = ext_string::copy(cmd_h);  // F-5: copy out, never hold a raw slot pointer
    const std::string* cmd = cmd_copy ? &*cmd_copy : nullptr;
    if (!valid_cstr_arg(cmd)) return -1;
    bool has_dst = false;
    int64_t dst_cap = 0;
    if (stdout_dst_h != 0) {
        // Only the capacity is read here; the blocking process runs with NO
        // store lock held and the bytes are written under with_bytes at the end.
        if (!ext_array::with_bytes(stdout_dst_h, [&](uint8_t*, int64_t n) { dst_cap = n; })) return -1;
        has_dst = true;
        if (dst_cap > int64_t(kMaxExecCaptureBytes)) dst_cap = int64_t(kMaxExecCaptureBytes);
    }
#if defined(__EMSCRIPTEN__)
    (void)has_dst; (void)dst_cap;
    return -1;
#else
    std::vector<uint8_t> captured;
    int rc = run_captured_process(*cmd, has_dst ? &captured : nullptr,
                                  has_dst ? size_t(dst_cap) : 0);
    if (rc < 0) return -1;
    if (has_dst && dst_cap > 0) {
        // Final copy under the store lock; the array may have shrunk or been
        // freed while the process ran, so clamp to its current length.
        ext_array::with_bytes(stdout_dst_h, [&](uint8_t* dst, int64_t n) {
            const size_t cap = std::min(size_t(dst_cap), size_t(n));
            size_t take = std::min(captured.size(), cap);
            if (take > 0) std::memcpy(dst, captured.data(), take);
            if (take < cap) std::memset(dst + take, 0, cap - take);
        });
    }
    return int64_t(rc);
#endif
}

// exec_read_bytes(cmd: string) -> i64
// Runs cmd synchronously and returns captured stdout (capped at 16 MiB) in a
// newly allocated array<u8> handle (0 on error). Mirrors file_read_bytes.
static int64_t n_exec_read_bytes(int64_t cmd_h) {
    const std::optional<std::string> cmd_copy = ext_string::copy(cmd_h);  // F-5: copy out, never hold a raw slot pointer
    const std::string* cmd = cmd_copy ? &*cmd_copy : nullptr;
    if (!valid_cstr_arg(cmd)) return 0;
#if defined(__EMSCRIPTEN__)
    return 0;
#else
    std::vector<uint8_t> captured;
    int rc = run_captured_process(*cmd, &captured, kMaxExecCaptureBytes);
    if (rc < 0) return 0;
    return ext_array::alloc_bytes(captured.data(), int64_t(captured.size()));
#endif
}

// spawn(cmd: string) -> proc (1-based handle; 0 on failure)
static int64_t n_spawn(int64_t cmd_h) {
    const std::optional<std::string> cmd_copy = ext_string::copy(cmd_h);  // F-5: copy out, never hold a raw slot pointer
    const std::string* cmd = cmd_copy ? &*cmd_copy : nullptr;
    if (!valid_cstr_arg(cmd)) return 0;
#if defined(__EMSCRIPTEN__)
    return 0;
#elif defined(_WIN32)
    try {
        std::string cmdline = "cmd.exe /c " + *cmd;
        std::vector<char> mutable_cmd(cmdline.begin(), cmdline.end());
        mutable_cmd.push_back('\0');
        STARTUPINFOA si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        if (!CreateProcessA(nullptr, mutable_cmd.data(), nullptr, nullptr, FALSE,
                            0, nullptr, nullptr, &si, &pi)) {
            return 0;
        }
        CloseHandle(pi.hThread);
        std::lock_guard<std::mutex> lk(g_io_mu);
        if (g_procs.live() >= kMaxOpenProcs) {
            CloseHandle(pi.hProcess);
            return 0;
        }
        const int64_t ph = g_procs.alloc(ProcSlot{pi.hProcess, true, false, false, -1}, 0, "proc");
        if (ph == 0) CloseHandle(pi.hProcess);
        return ph;
    } catch (const std::exception&) {
        return 0;
    }
#else
    try {
        std::string cmd_copy = *cmd;
        pid_t pid = ::fork();
        if (pid < 0) return 0;
        if (pid == 0) {
            ::execl("/bin/sh", "sh", "-c", cmd_copy.c_str(), static_cast<char*>(nullptr));
            ::_exit(127);
        }
        int64_t ph = 0;
        {
            std::lock_guard<std::mutex> lk(g_io_mu);
            if (g_procs.live() < kMaxOpenProcs) {
                ph = g_procs.alloc(ProcSlot{pid, true, false, false, -1}, 0, "proc");
            }
        }
        if (ph == 0) {
            int st = 0;
            while (::waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
        }
        return ph;
    } catch (const std::exception&) {
        return 0;
    }
#endif
}

// spawn_detach(cmd: string) -> i64 (1 if launched, 0 on failure)
static int64_t n_spawn_detach(int64_t cmd_h) {
    const std::optional<std::string> cmd_copy = ext_string::copy(cmd_h);  // F-5: copy out, never hold a raw slot pointer
    const std::string* cmd = cmd_copy ? &*cmd_copy : nullptr;
    if (!valid_cstr_arg(cmd)) return 0;
#if defined(__EMSCRIPTEN__)
    return 0;
#elif defined(_WIN32)
    try {
        std::string cmdline = "cmd.exe /c " + *cmd;
        std::vector<char> mutable_cmd(cmdline.begin(), cmdline.end());
        mutable_cmd.push_back('\0');
        STARTUPINFOA si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        if (!CreateProcessA(nullptr, mutable_cmd.data(), nullptr, nullptr, FALSE,
                            DETACHED_PROCESS, nullptr, nullptr, &si, &pi)) {
            return 0;
        }
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return 1;
    } catch (const std::exception&) {
        return 0;
    }
#else
    try {
        // Double-fork so the detached grandchild is adopted by init (zero zombies).
        std::string cmd_copy = *cmd;
        pid_t first = ::fork();
        if (first < 0) return 0;
        if (first == 0) {
            pid_t second = ::fork();
            if (second < 0) ::_exit(127);
            if (second > 0) ::_exit(0);
            ::execl("/bin/sh", "sh", "-c", cmd_copy.c_str(), static_cast<char*>(nullptr));
            ::_exit(127);
        }
        int status = 0;
        while (::waitpid(first, &status, 0) < 0 && errno == EINTR) {}
        return (WIFEXITED(status) && WEXITSTATUS(status) == 0) ? 1 : 0;
    } catch (const std::exception&) {
        return 0;
    }
#endif
}

// proc_status(p: proc) -> i64 (0 = running, 1 = finished, -1 = invalid handle)
static int64_t n_proc_status(int64_t proc_h) {
    std::lock_guard<std::mutex> lk(g_io_mu);
    int64_t result = -1;   // invalid (null, stale or forged) handle
    g_procs.with(proc_h, [&](ProcSlot& s) {
        if (!s.valid) return;
        if (s.finished) { result = 1; return; }
        if (s.waiting) { result = 0; return; }
#if defined(__EMSCRIPTEN__)
        return;
#elif defined(_WIN32)
        DWORD wr = WaitForSingleObject(s.handle, 0);
        if (wr == WAIT_TIMEOUT) { result = 0; return; }
        if (wr == WAIT_OBJECT_0) {
            DWORD code = 0;
            s.exit_code = GetExitCodeProcess(s.handle, &code) ? int(code) : -1;
            CloseHandle(s.handle);
            s.handle = nullptr;
            s.finished = true;
            result = 1;
        }
#else
        int status = 0;
        pid_t r = ::waitpid(s.pid, &status, WNOHANG);
        if (r == 0) { result = 0; return; }
        if (r == s.pid) {
            s.exit_code = decode_posix_wait_status(status);
            s.finished = true;
            s.pid = -1;
            result = 1;
        }
#endif
    });
    return result;
}

// proc_wait(p: proc) -> i64 (blocks until finished, returns exit code; -1 = bad handle)
static int64_t n_proc_wait(int64_t proc_h) {
#if defined(__EMSCRIPTEN__)
    (void)proc_h;
    return -1;
#elif defined(_WIN32)
    HANDLE h = nullptr;
    {
        std::lock_guard<std::mutex> lk(g_io_mu);
        int64_t early = 0; bool have_early = false;
        const bool found = g_procs.with(proc_h, [&](ProcSlot& s) {
            if (!s.valid || s.waiting) { early = -1; have_early = true; return; }
            if (s.finished) { early = int64_t(s.exit_code); have_early = true; return; }
            s.waiting = true;
            h = s.handle;
        });
        if (!found) return -1;
        if (have_early) return early;
    }
    if (!h) return -1;
    DWORD wr = WaitForSingleObject(h, INFINITE);
    int exit_code = -1;
    if (wr == WAIT_OBJECT_0) {
        DWORD code = 0;
        if (GetExitCodeProcess(h, &code)) exit_code = int(code);
    }
    std::lock_guard<std::mutex> lk(g_io_mu);
    g_procs.with(proc_h, [&](ProcSlot& s) {   // stale/closed meanwhile: rejected
        if (s.valid && s.handle == h) {
            CloseHandle(s.handle);
            s.handle = nullptr;
            s.finished = true;
            s.waiting = false;
            s.exit_code = exit_code;
        }
    });
    return int64_t(exit_code);
#else
    pid_t pid = -1;
    {
        std::lock_guard<std::mutex> lk(g_io_mu);
        int64_t early = 0; bool have_early = false;
        const bool found = g_procs.with(proc_h, [&](ProcSlot& s) {
            if (!s.valid || s.waiting) { early = -1; have_early = true; return; }
            if (s.finished) { early = int64_t(s.exit_code); have_early = true; return; }
            s.waiting = true;
            pid = s.pid;
        });
        if (!found) return -1;
        if (have_early) return early;
    }
    if (pid <= 0) return -1;
    int status = 0;
    pid_t r = -1;
    do {
        r = ::waitpid(pid, &status, 0);
    } while (r < 0 && errno == EINTR);
    int exit_code = (r == pid) ? decode_posix_wait_status(status) : -1;
    std::lock_guard<std::mutex> lk(g_io_mu);
    g_procs.with(proc_h, [&](ProcSlot& s) {   // stale/closed meanwhile: rejected
        if (s.valid && s.pid == pid) {
            s.finished = true;
            s.waiting = false;
            s.exit_code = exit_code;
            s.pid = -1;
        }
    });
    return int64_t(exit_code);
#endif
}

}  // extern "C"

// ---------------------------------------------------------------------------
// Granular sub-registration functions (fine-grained PERM_* capability bits)
// ---------------------------------------------------------------------------
static void merge_builder(BindingBuilder& b, std::unordered_map<std::string, NativeSig>& m) {
    NativeTable t = b.build();
    for (auto& kv : t.natives) m[kv.first] = std::move(kv.second);
}

void register_console(std::unordered_map<std::string, NativeSig>& m, bool console_free) {
    BindingBuilder b;
    const auto Str = bind_handle("string");
    // console_free: output (print*) needs no permission; reading stdin still
    // requires PERM_CONSOLE.
    const uint32_t out_perm = console_free ? 0u : PERM_CONSOLE;
    b.add("print",     type_void(), {Str},        (void*)&n_print,     out_perm);
    b.add("println",   type_void(), {Str},        (void*)&n_println,   out_perm);
    b.add("print_i64", type_void(), {type_i64()}, (void*)&n_print_i64, out_perm);
    b.add("print_f64", type_void(), {type_f64()}, (void*)&n_print_f64, out_perm);
    b.add("read_line", Str,         {},           (void*)&n_read_line, PERM_CONSOLE);
    merge_builder(b, m);
}

void register_file(std::unordered_map<std::string, NativeSig>& m) {
    BindingBuilder b;
    const auto Str = bind_handle("string");
    b.add("file_read_bytes",  type_i64(), {Str},             (void*)&n_file_read_bytes,  PERM_FS_READ);
    b.add("file_write_bytes", type_i64(), {Str, type_i64()}, (void*)&n_file_write_bytes, PERM_FS_WRITE);
    b.add("file_exists",      type_i64(), {Str},             (void*)&n_file_exists,      PERM_FS_READ);
    merge_builder(b, m);
}

void register_path(std::unordered_map<std::string, NativeSig>& m) {
    BindingBuilder b;
    const auto Str = bind_handle("string");
    b.add("path_exists",   type_i64(), {Str}, (void*)&n_path_exists,   PERM_FS_READ);
    b.add("path_basename", Str,        {Str}, (void*)&n_path_basename, PERM_FS_READ);
    b.add("path_dirname",  Str,        {Str}, (void*)&n_path_dirname,  PERM_FS_READ);
    merge_builder(b, m);
}

void register_dir(std::unordered_map<std::string, NativeSig>& m) {
    BindingBuilder b;
    const auto Str = bind_handle("string");
    const auto Dir = bind_handle("dir");
    b.add("dir_open",   Dir,         {Str}, (void*)&n_dir_open,   PERM_FS_READ);
    b.add("dir_next",   Str,         {Dir}, (void*)&n_dir_next,   PERM_FS_READ);
    b.add("dir_close",  type_void(), {Dir}, (void*)&n_dir_close,  PERM_FS_READ);
    b.add("dir_create", type_i64(),  {Str}, (void*)&n_dir_create, PERM_FS_WRITE);
    b.add("dir_exists", type_i64(),  {Str}, (void*)&n_dir_exists, PERM_FS_READ);
    merge_builder(b, m);
}

void register_exec(std::unordered_map<std::string, NativeSig>& m) {
    BindingBuilder b;
    const auto Str = bind_handle("string");
    b.add("exec",            type_i64(), {Str, type_i64()}, (void*)&n_exec,            PERM_PROCESS);
    b.add("exec_read_bytes", type_i64(), {Str},             (void*)&n_exec_read_bytes, PERM_PROCESS);
    merge_builder(b, m);
}

void register_spawn(std::unordered_map<std::string, NativeSig>& m) {
    BindingBuilder b;
    const auto Str = bind_handle("string");
    const auto Proc = bind_handle("proc");
    b.add("spawn",        Proc,       {Str},  (void*)&n_spawn,        PERM_PROCESS);
    b.add("spawn_detach", type_i64(), {Str},  (void*)&n_spawn_detach, PERM_PROCESS);
    b.add("proc_status",  type_i64(), {Proc}, (void*)&n_proc_status,  PERM_PROCESS);
    b.add("proc_wait",    type_i64(), {Proc}, (void*)&n_proc_wait,    PERM_PROCESS);
    merge_builder(b, m);
}

void register_process(std::unordered_map<std::string, NativeSig>& m) {
    register_exec(m);
    register_spawn(m);
}

void register_natives(std::unordered_map<std::string, NativeSig>& m, bool console_free) {
    register_console(m, console_free);
    register_file(m);
    register_path(m);
}

void register_all(std::unordered_map<std::string, NativeSig>& m, bool console_free) {
    register_natives(m, console_free);
    register_dir(m);
    register_process(m);
}

void reset() {
    std::lock_guard<std::mutex> lk(g_io_mu);
    g_dirs.reset_with([](DirSlot& d) {
        d.it.reset();
        d.valid = false;
    });
    g_procs.reset_with([](ProcSlot& p) {
        close_proc_slot_locked(p, /*wait_if_running=*/false);
    });
}

}  // namespace ember::ext_io
