// console/linux/market_client.hpp - Zero-extra-dependency POSIX/Linux Cart Market host bridge.
// Uses bounded POSIX TCP HTTP/1.1 for http://127.0.0.1|localhost|[::1] and safe fork()+execvp("curl")
// for https:// URLs (zero libcurl/libssl link dependencies; cross-compiles cleanly to ARM64 RK3326).
#pragma once

#include "console_catalog.hpp"
#include "console_leaderboard.hpp"
#include "console_market.hpp"
#include "ember_console.hpp"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <csignal>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace ember::linux_market {

namespace fs = std::filesystem;

struct MarketUrl {
    bool is_https = false;
    std::string host;
    std::string port;
    std::string base_path;  // no trailing slash, e.g. "/api/v1"
    std::string raw_base;
};

inline bool parse_market_base_url(const std::string& raw, MarketUrl& out) {
    out = MarketUrl{};
    if (raw.empty() || raw.size() > 512) return false;
    for (unsigned char c : raw) {
        if (c <= 0x20 || c >= 0x7F) return false;
    }
    if (raw.find("..") != std::string::npos || raw.find('@') != std::string::npos ||
        raw.find('?') != std::string::npos || raw.find('#') != std::string::npos) {
        return false;
    }

    size_t pos = 0;
    if (raw.compare(0, 8, "https://") == 0) {
        out.is_https = true;
        out.port = "443";
        pos = 8;
    } else if (raw.compare(0, 7, "http://") == 0) {
        out.is_https = false;
        out.port = "80";
        pos = 7;
    } else {
        return false;
    }

    size_t slash = raw.find('/', pos);
    std::string authority = (slash == std::string::npos) ? raw.substr(pos) : raw.substr(pos, slash - pos);
    std::string path = (slash == std::string::npos) ? "" : raw.substr(slash);
    while (!path.empty() && path.back() == '/') path.pop_back();

    if (authority.empty()) return false;
    if (authority[0] == '[') {
        size_t rb = authority.find(']');
        if (rb == std::string::npos) return false;
        out.host = authority.substr(1, rb - 1);
        if (rb + 1 < authority.size()) {
            if (authority[rb + 1] != ':') return false;
            out.port = authority.substr(rb + 2);
        }
    } else {
        size_t colon = authority.rfind(':');
        if (colon != std::string::npos) {
            out.host = authority.substr(0, colon);
            out.port = authority.substr(colon + 1);
        } else {
            out.host = authority;
        }
    }

    if (out.host.empty() || out.port.empty()) return false;
    for (char c : out.port) {
        if (c < '0' || c > '9') return false;
    }

    // Security policy: plain http:// is strictly limited to loopback hosts.
    if (!out.is_https) {
        if (out.host != "127.0.0.1" && out.host != "localhost" && out.host != "::1") {
            return false;
        }
    }

    out.base_path = path;
    out.raw_base = (out.is_https ? "https://" : "http://") + authority + path;
    return true;
}

inline bool parse_hex32(const std::string& hex, uint8_t out[32]) {
    if (hex.size() != 64) return false;
    auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (int i = 0; i < 32; ++i) {
        int hi = nib(hex[size_t(i * 2)]);
        int lo = nib(hex[size_t(i * 2 + 1)]);
        if (hi < 0 || lo < 0) return false;
        out[i] = uint8_t((hi << 4) | lo);
    }
    return true;
}

// The picture of a cart goes to the card only when it is the one the signed entry names and it decodes (an entry without a checksum has no
// signed picture: its picture is then only shown in the menu, never written).
inline bool market_icon_writable(const std::vector<uint8_t>& bmp, const std::string& signed_sha256) {
    if (signed_sha256.empty() || signed_sha256 == "none") return false;
    if (bmp.size() < 54 || bmp.size() > ember::console::kMaxBmpBytes) return false;
    if (ember::console::sha256_hex(bmp.data(), bmp.size()) != signed_sha256) return false;
    ember::console::DecodedIcon dec;
    return ember::console::decode_bmp_to_palette(bmp.data(), bmp.size(), dec) && dec.valid();
}

// ------------------------------------------------------------------ waiting on the network
// A worker thread names a flag (the program is leaving, or the request is replaced) and a deadline for all it does; every wait below looks at
// both in slices of 100 ms, so a slow server or a dropped connection holds up neither the exit nor the next request. Outside a worker (the
// main thread, tests) there is no flag and no deadline: only the per-wait timeouts count.
struct NetLimits {
    const std::atomic<bool>* cancel = nullptr;
    std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::time_point::max();
};
inline NetLimits& net_limits() { thread_local NetLimits l; return l; }
struct NetScope {
    NetLimits saved;
    NetScope(const std::atomic<bool>* cancel, int deadline_ms) : saved(net_limits()) {
        NetLimits& l = net_limits();
        if (cancel) l.cancel = cancel;
        if (deadline_ms > 0) l.deadline = std::min(l.deadline, std::chrono::steady_clock::now() + std::chrono::milliseconds(deadline_ms));
    }
    ~NetScope() { net_limits() = saved; }
    NetScope(const NetScope&) = delete;
    NetScope& operator=(const NetScope&) = delete;
};
inline bool net_cancelled() {
    const NetLimits& l = net_limits();
    return (l.cancel && l.cancel->load()) || std::chrono::steady_clock::now() >= l.deadline;
}
// poll() on one descriptor that gives up (-1) when the thread's flag is set or its deadline has passed; 0 on timeout.
inline int net_poll(struct pollfd* pfd, int, int timeout_ms) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    for (;;) {
        if (net_cancelled()) return -1;
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(end - std::chrono::steady_clock::now()).count();
        const int r = ::poll(pfd, 1, int(std::max<long long>(0, std::min<long long>(100, left))));
        if (r > 0) return r;
        if (r < 0 && errno != EINTR) return -1;
        if (std::chrono::steady_clock::now() >= end) return 0;
    }
}
// A pipe that no program started later inherits (two threads start curl at once: a child that held the other's pipe made that request wait for it).
inline int pipe_cloexec(int fds[2]) {
#if defined(__linux__)
    return pipe2(fds, O_CLOEXEC);
#else
    if (pipe(fds) != 0) return -1;
    fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    fcntl(fds[1], F_SETFD, FD_CLOEXEC);
    return 0;
#endif
}
// Writing to curl's input when curl is missing or has died must not end the program.
inline void ignore_sigpipe_once() {
    static const bool done = (std::signal(SIGPIPE, SIG_IGN) != SIG_ERR);
    (void)done;
}

// ------------------------------------------------------------------ HTTP transport
inline bool decode_chunked_body(const std::string& raw, size_t max_bytes, std::vector<uint8_t>& out) {
    out.clear();
    size_t pos = 0;
    while (pos < raw.size()) {
        size_t crlf = raw.find("\r\n", pos);
        if (crlf == std::string::npos) return false;
        std::string hex_line = raw.substr(pos, crlf - pos);
        size_t semi = hex_line.find(';');
        if (semi != std::string::npos) hex_line.resize(semi);
        char* end = nullptr;
        unsigned long chunk_sz = std::strtoul(hex_line.c_str(), &end, 16);
        if (!end || end == hex_line.c_str()) return false;
        pos = crlf + 2;
        if (chunk_sz == 0) return true;
        if (chunk_sz > max_bytes || out.size() + chunk_sz > max_bytes) return false;
        if (pos + chunk_sz + 2 > raw.size()) return false;
        const uint8_t* p = reinterpret_cast<const uint8_t*>(raw.data() + pos);
        out.insert(out.end(), p, p + chunk_sz);
        pos += chunk_sz + 2;
    }
    return false;
}

inline bool http_get_loopback(const MarketUrl& base, const std::string& rel_path,
                              size_t max_bytes, int timeout_ms, std::vector<uint8_t>& out) {
    out.clear();
    struct addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo* res = nullptr;
    if (getaddrinfo(base.host.c_str(), base.port.c_str(), &hints, &res) != 0 || !res) {
        return false;
    }

    int fd = -1;
    for (struct addrinfo* p = res; p != nullptr; p = p->ai_next) {
        fd = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (fd < 0) continue;
        int flags = fcntl(fd, F_GETFL, 0);
        if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);

        int rc = connect(fd, p->ai_addr, p->ai_addrlen);
        if (rc == 0) break;
        if (errno == EINPROGRESS) {
            struct pollfd pfd{fd, POLLOUT, 0};
            if (net_poll(&pfd, 1, timeout_ms) > 0) {
                int err = 0;
                socklen_t len = sizeof(err);
                if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) == 0 && err == 0) break;
            }
        }
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    if (fd < 0) return false;

    const std::string full_path = base.base_path + rel_path;
    const std::string host_hdr = (base.host.find(':') != std::string::npos)
        ? ("[" + base.host + "]:" + base.port)
        : (base.host + ":" + base.port);
    const std::string req =
        "GET " + full_path + " HTTP/1.1\r\n"
        "Host: " + host_hdr + "\r\n"
        "User-Agent: EmberPocket/1.3.0\r\n"
        "Accept: */*\r\n"
        "Connection: close\r\n\r\n";

    size_t sent = 0;
    while (sent < req.size()) {
        struct pollfd pfd{fd, POLLOUT, 0};
        if (net_poll(&pfd, 1, timeout_ms) <= 0) { close(fd); return false; }
        ssize_t n = send(fd, req.data() + sent, req.size() - sent, MSG_NOSIGNAL);
        if (n <= 0) { close(fd); return false; }
        sent += size_t(n);
    }

    std::string resp;
    const size_t cap = max_bytes + 32768;
    char buf[8192];
    while (true) {
        struct pollfd pfd{fd, POLLIN, 0};
        int pr = net_poll(&pfd, 1, timeout_ms);
        if (pr <= 0) { close(fd); return false; }
        ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return false;
        }
        if (n == 0) break;
        if (resp.size() + size_t(n) > cap) { close(fd); return false; }
        resp.append(buf, size_t(n));
    }
    close(fd);

    size_t hdr_end = resp.find("\r\n\r\n");
    if (hdr_end == std::string::npos) return false;
    std::string headers = resp.substr(0, hdr_end);
    std::string body_raw = resp.substr(hdr_end + 4);

    // Check HTTP 200 status line
    size_t line_end = headers.find("\r\n");
    std::string status_line = (line_end == std::string::npos) ? headers : headers.substr(0, line_end);
    size_t sp1 = status_line.find(' ');
    if (sp1 == std::string::npos) return false;
    int status = std::atoi(status_line.c_str() + sp1 + 1);
    if (status != 200) return false;

    // Lowercase header copy for transfer-encoding check
    std::string hlow = headers;
    for (char& c : hlow) c = char(std::tolower(static_cast<unsigned char>(c)));
    if (hlow.find("transfer-encoding: chunked") != std::string::npos) {
        return decode_chunked_body(body_raw, max_bytes, out);
    }
    if (body_raw.size() > max_bytes) return false;
    out.assign(reinterpret_cast<const uint8_t*>(body_raw.data()),
               reinterpret_cast<const uint8_t*>(body_raw.data() + body_raw.size()));
    return true;
}

inline bool http_get_https_curl(const MarketUrl& base, const std::string& rel_path,
                                size_t max_bytes, std::vector<uint8_t>& out) {
    out.clear();
    int pipefd[2];
    ignore_sigpipe_once();
    if (pipe_cloexec(pipefd) != 0) return false;

    const std::string url = base.raw_base + rel_path;
    const std::string max_sz = std::to_string(max_bytes);
    pid_t pid = fork();
    if (pid < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return false;
    }
    if (pid == 0) {
        close(pipefd[0]);
        dup2(pipefd[1], STDOUT_FILENO);
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            dup2(devnull, STDERR_FILENO);
            close(devnull);
        }
        close(pipefd[1]);
        char* const argv[] = {
            const_cast<char*>("curl"),
            const_cast<char*>("-sS"),
            const_cast<char*>("-f"),
            const_cast<char*>("--proto"),
            const_cast<char*>("=https"),
            const_cast<char*>("--max-time"),
            const_cast<char*>("15"),
            const_cast<char*>("--connect-timeout"),
            const_cast<char*>("8"),
            const_cast<char*>("--max-filesize"),
            const_cast<char*>(max_sz.c_str()),
            const_cast<char*>("--"),
            const_cast<char*>(url.c_str()),
            nullptr
        };
        execvp("curl", argv);
        _exit(127);
    }

    close(pipefd[1]);
    uint8_t buf[8192];
    bool overflow = false;
    while (true) {
        struct pollfd pf{pipefd[0], POLLIN, 0};
        if (net_poll(&pf, 1, 20000) <= 0) { kill(pid, SIGKILL); overflow = true; break; }   // cancelled, past its deadline, or silent for 20 s (curl's own limit is 15)
        ssize_t n = read(pipefd[0], buf, sizeof(buf));
        if (n < 0) {
            if (errno == EINTR) continue;
            overflow = true;
            break;
        }
        if (n == 0) break;
        if (out.size() + size_t(n) > max_bytes) {
            overflow = true;
            break;
        }
        out.insert(out.end(), buf, buf + n);
    }
    close(pipefd[0]);
    if (overflow) kill(pid, SIGKILL);   // (a program that is still writing would keep waitpid waiting)
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    if (overflow || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        out.clear();
        return false;
    }
    return true;
}

inline bool http_get_bounded(const MarketUrl& base, const std::string& rel_path,
                             size_t max_bytes, std::vector<uint8_t>& out) {
    if (base.is_https) return http_get_https_curl(base, rel_path, max_bytes, out);
    return http_get_loopback(base, rel_path, max_bytes, 8000, out);
}

inline bool http_post_json_loopback(const MarketUrl& base, const std::string& rel_path,
                                    const std::string& json_body, size_t max_bytes,
                                    int timeout_ms, std::vector<uint8_t>& out) {
    out.clear();
    struct addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo* res = nullptr;
    if (getaddrinfo(base.host.c_str(), base.port.c_str(), &hints, &res) != 0 || !res) {
        return false;
    }

    int fd = -1;
    for (struct addrinfo* p = res; p != nullptr; p = p->ai_next) {
        fd = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (fd < 0) continue;
        int flags = fcntl(fd, F_GETFL, 0);
        if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);

        int rc = connect(fd, p->ai_addr, p->ai_addrlen);
        if (rc == 0) break;
        if (errno == EINPROGRESS) {
            struct pollfd pfd{fd, POLLOUT, 0};
            if (net_poll(&pfd, 1, timeout_ms) > 0) {
                int err = 0;
                socklen_t len = sizeof(err);
                if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) == 0 && err == 0) break;
            }
        }
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    if (fd < 0) return false;

    const std::string full_path = base.base_path + rel_path;
    const std::string host_hdr = (base.host.find(':') != std::string::npos)
        ? ("[" + base.host + "]:" + base.port)
        : (base.host + ":" + base.port);
    const std::string req =
        "POST " + full_path + " HTTP/1.1\r\n"
        "Host: " + host_hdr + "\r\n"
        "User-Agent: EmberPocket/1.3.0\r\n"
        "Content-Type: application/json\r\n"
        "Content-Length: " + std::to_string(json_body.size()) + "\r\n"
        "Accept: application/json\r\n"
        "Connection: close\r\n\r\n" + json_body;

    size_t sent = 0;
    while (sent < req.size()) {
        struct pollfd pfd{fd, POLLOUT, 0};
        if (net_poll(&pfd, 1, timeout_ms) <= 0) { close(fd); return false; }
        ssize_t n = send(fd, req.data() + sent, req.size() - sent, MSG_NOSIGNAL);
        if (n <= 0) { close(fd); return false; }
        sent += size_t(n);
    }

    std::string resp;
    const size_t cap = max_bytes + 32768;
    char buf[8192];
    while (true) {
        struct pollfd pfd{fd, POLLIN, 0};
        int pr = net_poll(&pfd, 1, timeout_ms);
        if (pr <= 0) { close(fd); return false; }
        ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return false;
        }
        if (n == 0) break;
        if (resp.size() + size_t(n) > cap) { close(fd); return false; }
        resp.append(buf, size_t(n));
    }
    close(fd);

    size_t hdr_end = resp.find("\r\n\r\n");
    if (hdr_end == std::string::npos) return false;
    std::string headers = resp.substr(0, hdr_end);
    std::string body_raw = resp.substr(hdr_end + 4);

    size_t line_end = headers.find("\r\n");
    std::string status_line = (line_end == std::string::npos) ? headers : headers.substr(0, line_end);
    size_t sp1 = status_line.find(' ');
    if (sp1 == std::string::npos) return false;
    int status = std::atoi(status_line.c_str() + sp1 + 1);
    if (status < 200 || status >= 300) return false;

    std::string hlow = headers;
    for (char& c : hlow) c = char(std::tolower(static_cast<unsigned char>(c)));
    if (hlow.find("transfer-encoding: chunked") != std::string::npos) {
        return decode_chunked_body(body_raw, max_bytes, out);
    }
    if (body_raw.size() > max_bytes) return false;
    out.assign(reinterpret_cast<const uint8_t*>(body_raw.data()),
               reinterpret_cast<const uint8_t*>(body_raw.data() + body_raw.size()));
    return true;
}

inline bool http_post_json_https_curl(const MarketUrl& base, const std::string& rel_path,
                                      const std::string& json_body, size_t max_bytes,
                                      std::vector<uint8_t>& out) {
    out.clear();
    int in_pipe[2];
    int out_pipe[2];
    ignore_sigpipe_once();
    if (pipe_cloexec(in_pipe) != 0) return false;
    if (pipe_cloexec(out_pipe) != 0) {
        close(in_pipe[0]);
        close(in_pipe[1]);
        return false;
    }

    const std::string url = base.raw_base + rel_path;
    const std::string max_sz = std::to_string(max_bytes);
    pid_t pid = fork();
    if (pid < 0) {
        close(in_pipe[0]); close(in_pipe[1]);
        close(out_pipe[0]); close(out_pipe[1]);
        return false;
    }
    if (pid == 0) {
        close(in_pipe[1]);
        close(out_pipe[0]);
        dup2(in_pipe[0], STDIN_FILENO);
        dup2(out_pipe[1], STDOUT_FILENO);
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            dup2(devnull, STDERR_FILENO);
            close(devnull);
        }
        close(in_pipe[0]);
        close(out_pipe[1]);
        char* const argv[] = {
            const_cast<char*>("curl"),
            const_cast<char*>("-sS"),
            const_cast<char*>("-f"),
            const_cast<char*>("-X"),
            const_cast<char*>("POST"),
            const_cast<char*>("-H"),
            const_cast<char*>("Content-Type: application/json"),
            const_cast<char*>("--data-binary"),
            const_cast<char*>("@-"),
            const_cast<char*>("--proto"),
            const_cast<char*>("=https"),
            const_cast<char*>("--max-time"),
            const_cast<char*>("15"),
            const_cast<char*>("--connect-timeout"),
            const_cast<char*>("8"),
            const_cast<char*>("--max-filesize"),
            const_cast<char*>(max_sz.c_str()),
            const_cast<char*>("--"),
            const_cast<char*>(url.c_str()),
            nullptr
        };
        execvp("curl", argv);
        _exit(127);
    }

    close(in_pipe[0]);
    close(out_pipe[1]);

    size_t written = 0;
    bool overflow = false;
    fcntl(in_pipe[1], F_SETFL, fcntl(in_pipe[1], F_GETFL, 0) | O_NONBLOCK);
    while (written < json_body.size()) {
        struct pollfd pw{in_pipe[1], POLLOUT, 0};
        if (net_poll(&pw, 1, 20000) <= 0) { kill(pid, SIGKILL); overflow = true; break; }
        ssize_t n = write(in_pipe[1], json_body.data() + written, json_body.size() - written);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN) continue;
            break;
        }
        written += size_t(n);
    }
    close(in_pipe[1]);

    uint8_t buf[8192];
    while (!overflow) {
        struct pollfd pf{out_pipe[0], POLLIN, 0};
        if (net_poll(&pf, 1, 20000) <= 0) { kill(pid, SIGKILL); overflow = true; break; }
        ssize_t n = read(out_pipe[0], buf, sizeof(buf));
        if (n < 0) {
            if (errno == EINTR) continue;
            overflow = true;
            break;
        }
        if (n == 0) break;
        if (out.size() + size_t(n) > max_bytes) {
            overflow = true;
            break;
        }
        out.insert(out.end(), buf, buf + n);
    }
    close(out_pipe[0]);
    if (overflow) kill(pid, SIGKILL);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    if (overflow || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        out.clear();
        return false;
    }
    return true;
}

inline bool http_post_json_bounded(const MarketUrl& base, const std::string& rel_path,
                                   const std::string& json_body, size_t max_bytes,
                                   std::vector<uint8_t>& out) {
    if (base.is_https) return http_post_json_https_curl(base, rel_path, json_body, max_bytes, out);
    return http_post_json_loopback(base, rel_path, json_body, max_bytes, 8000, out);
}

// Pluggable HTTP transport for MarketHost (tests inject a deterministic mock;
// Windows/macOS/iOS backends can plug in WinHTTP/NSURLSession without touching MarketHost).
struct HttpTransport {
    virtual ~HttpTransport() = default;
    virtual bool get(const MarketUrl& base, const std::string& rel_path,
                     size_t max_bytes, std::vector<uint8_t>& out) = 0;
    virtual bool post_json(const MarketUrl& base, const std::string& rel_path,
                           const std::string& json_body, size_t max_bytes,
                           std::vector<uint8_t>& out) = 0;
};

struct LoopbackHttpTransport : HttpTransport {
    explicit LoopbackHttpTransport(int timeout_ms = 8000) : timeout_ms_(timeout_ms) {}
    bool get(const MarketUrl& base, const std::string& rel_path,
             size_t max_bytes, std::vector<uint8_t>& out) override {
        if (base.is_https) {
            out.clear();
            return false;
        }
        return http_get_loopback(base, rel_path, max_bytes, timeout_ms_, out);
    }
    bool post_json(const MarketUrl& base, const std::string& rel_path,
                   const std::string& json_body, size_t max_bytes,
                   std::vector<uint8_t>& out) override {
        if (base.is_https) {
            out.clear();
            return false;
        }
        return http_post_json_loopback(base, rel_path, json_body, max_bytes, timeout_ms_, out);
    }

private:
    int timeout_ms_;
};

struct CurlHttpTransport : HttpTransport {
    bool get(const MarketUrl& base, const std::string& rel_path,
             size_t max_bytes, std::vector<uint8_t>& out) override {
        if (base.is_https) return http_get_https_curl(base, rel_path, max_bytes, out);
        return http_get_loopback(base, rel_path, max_bytes, 8000, out);
    }
    bool post_json(const MarketUrl& base, const std::string& rel_path,
                   const std::string& json_body, size_t max_bytes,
                   std::vector<uint8_t>& out) override {
        if (base.is_https) return http_post_json_https_curl(base, rel_path, json_body, max_bytes, out);
        return http_post_json_loopback(base, rel_path, json_body, max_bytes, 8000, out);
    }
};

inline std::shared_ptr<HttpTransport> default_http_transport() {
    static const std::shared_ptr<HttpTransport> kDefault = std::make_shared<CurlHttpTransport>();
    return kDefault;
}

// ------------------------------------------------------------------ Minimal strict JSON parser
struct JsonVal {
    enum Type { Null, Bool, Int, Str, Arr, Obj } type = Null;
    bool bval = false;
    int64_t ival = 0;
    std::string sval;
    std::vector<JsonVal> aval;
    std::map<std::string, JsonVal> oval;

    const JsonVal* get(const std::string& key) const {
        if (type != Obj) return nullptr;
        auto it = oval.find(key);
        return it == oval.end() ? nullptr : &it->second;
    }
    std::string str_or(const std::string& key, const std::string& def = "") const {
        const JsonVal* v = get(key);
        return (v && v->type == Str) ? v->sval : def;
    }
    int int_or(const std::string& key, int def = 0) const {
        const JsonVal* v = get(key);
        return (v && v->type == Int) ? int(v->ival) : def;
    }
    bool bool_or(const std::string& key, bool def = false) const {
        const JsonVal* v = get(key);
        return (v && v->type == Bool) ? v->bval : def;
    }
};

class JsonParser {
public:
    explicit JsonParser(const std::string& s) : s_(s) {}
    bool parse(JsonVal& out) {
        skip_ws();
        if (!parse_val(out, 0)) return false;
        skip_ws();
        return pos_ == s_.size();
    }

private:
    const std::string& s_;
    size_t pos_ = 0;

    void skip_ws() {
        while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\n' || s_[pos_] == '\r')) {
            ++pos_;
        }
    }

    bool parse_str(std::string& out) {
        if (pos_ >= s_.size() || s_[pos_] != '"') return false;
        ++pos_;
        out.clear();
        while (pos_ < s_.size()) {
            char c = s_[pos_++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos_ >= s_.size()) return false;
                char e = s_[pos_++];
                switch (e) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        if (pos_ + 4 > s_.size()) return false;
                        unsigned code = 0;
                        for (int i = 0; i < 4; ++i) {
                            char h = s_[pos_++];
                            code <<= 4;
                            if (h >= '0' && h <= '9') code |= unsigned(h - '0');
                            else if (h >= 'a' && h <= 'f') code |= unsigned(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') code |= unsigned(h - 'A' + 10);
                            else return false;
                        }
                        if (code >= 0x20 && code <= 0x7E) out.push_back(char(code));
                        else out.push_back('?');
                        break;
                    }
                    default: return false;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool parse_val(JsonVal& out, int depth) {
        if (depth > 32) return false;
        skip_ws();
        if (pos_ >= s_.size()) return false;
        char c = s_[pos_];
        if (c == '"') {
            out.type = JsonVal::Str;
            return parse_str(out.sval);
        }
        if (c == '{') {
            ++pos_;
            out.type = JsonVal::Obj;
            skip_ws();
            if (pos_ < s_.size() && s_[pos_] == '}') { ++pos_; return true; }
            while (pos_ < s_.size()) {
                skip_ws();
                std::string key;
                if (!parse_str(key)) return false;
                skip_ws();
                if (pos_ >= s_.size() || s_[pos_] != ':') return false;
                ++pos_;
                JsonVal val;
                if (!parse_val(val, depth + 1)) return false;
                out.oval[std::move(key)] = std::move(val);
                skip_ws();
                if (pos_ < s_.size() && s_[pos_] == ',') { ++pos_; continue; }
                if (pos_ < s_.size() && s_[pos_] == '}') { ++pos_; return true; }
                return false;
            }
            return false;
        }
        if (c == '[') {
            ++pos_;
            out.type = JsonVal::Arr;
            skip_ws();
            if (pos_ < s_.size() && s_[pos_] == ']') { ++pos_; return true; }
            while (pos_ < s_.size()) {
                JsonVal item;
                if (!parse_val(item, depth + 1)) return false;
                out.aval.push_back(std::move(item));
                skip_ws();
                if (pos_ < s_.size() && s_[pos_] == ',') { ++pos_; continue; }
                if (pos_ < s_.size() && s_[pos_] == ']') { ++pos_; return true; }
                return false;
            }
            return false;
        }
        if (s_.compare(pos_, 4, "true") == 0) { pos_ += 4; out.type = JsonVal::Bool; out.bval = true; return true; }
        if (s_.compare(pos_, 5, "false") == 0) { pos_ += 5; out.type = JsonVal::Bool; out.bval = false; return true; }
        if (s_.compare(pos_, 4, "null") == 0) { pos_ += 4; out.type = JsonVal::Null; return true; }
        if (c == '-' || (c >= '0' && c <= '9')) {
            size_t start = pos_;
            if (s_[pos_] == '-') ++pos_;
            if (pos_ >= s_.size() || !std::isdigit(static_cast<unsigned char>(s_[pos_]))) return false;
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
            // Consume optional fractional/exponent part safely
            if (pos_ < s_.size() && s_[pos_] == '.') {
                ++pos_;
                while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
            }
            if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
                ++pos_;
                if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
                while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
            }
            out.type = JsonVal::Int;
            out.ival = std::strtoll(s_.substr(start, pos_ - start).c_str(), nullptr, 10);
            return true;
        }
        return false;
    }
};

// ------------------------------------------------------------------ Atomic file helpers
inline bool fsync_dir(const fs::path& dir) {
    const int dfd = ::open(dir.empty() ? "." : dir.c_str(), O_RDONLY
#ifdef O_DIRECTORY
                                                              | O_DIRECTORY
#endif
    );
    if (dfd < 0) return false;
    const bool ok = ::fsync(dfd) == 0;
    ::close(dfd);
    return ok;
}

// Writes `dest` through a temp file: write, fsync the file, rename over `dest`, fsync the directory. Without the fsyncs a
// power cut can leave a zero-length file under the final name (rename reaches the disk before the data), and for
// .market_meta.json that is the record the JIT trust rule reads.
inline bool atomic_write_bytes(const fs::path& dest, const uint8_t* data, size_t len) {
    std::error_code ec;
    fs::create_directories(dest.parent_path(), ec);
    if (ec) return false;
    fs::path tmp = dest;
    tmp += ".tmp";
    const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return false;
    bool ok = true;
    size_t off = 0;
    while (ok && off < len) {
        const ssize_t n = ::write(fd, data + off, len - off);
        if (n < 0) {
            if (errno == EINTR) continue;
            ok = false;
        } else {
            off += size_t(n);
        }
    }
    if (ok && ::fsync(fd) != 0) ok = false;
    if (::close(fd) != 0) ok = false;
    if (!ok) {
        fs::remove(tmp, ec);
        return false;
    }
    fs::rename(tmp, dest, ec);
    if (ec) {
        fs::remove(tmp, ec);
        return false;
    }
    (void)fsync_dir(dest.parent_path());   // best effort: the rename itself is already visible
    return true;
}

// What a record keeps of the entry the cart was installed from, so that the load can check both signatures again over what is on disk (pocket_backend.cpp, market_record_for).
struct MarketProof {
    int kind = 0;
    int min_runtime_version = 10000;
    std::string sha256, icon_sha256 = "none", pubkey, signature;   // the first signature and what it covers (the hash is the one the entry named)
    std::string title, author, tag, summary, changelog, shell = "pocket";   // the words the second signature covers
    bool present() const { return sha256.size() == 64 && pubkey.size() == 64 && signature.size() == 128; }
};

struct MarketMetaRecord {
    std::string version = "1.0.0";
    int version_code = 1;
    bool official = false;
    std::string meta_signature;   // the second signature of the entry (over its words) when it checked out; empty for a record made before it existed
    MarketProof proof;            // empty (present() false) for a record made before the proof existed: such a record is never official at load
};

inline bool is_market_cart_official(const fs::path& dir, const std::string& slug) {
    if (dir.empty() || slug.empty()) return false;
    const fs::path meta_path = dir / ".market_meta.json";
    std::ifstream in(meta_path, std::ios::binary);
    if (!in) return false;
    std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    JsonVal root;
    if (!JsonParser(raw).parse(root) || root.type != JsonVal::Obj) return false;
    const JsonVal* rec = root.get(slug);
    return rec && rec->type == JsonVal::Obj && rec->bool_or("official", false);
}

// The second signature as a record keeps it: exactly 128 lower case hex digits and nothing else (it is written between quotes, and read by a plain text walk).
inline bool is_record_meta_signature(const std::string& s) {
    if (s.size() != 128) return false;
    for (const unsigned char c : s) if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}

inline bool is_lower_hex_of(const std::string& s, size_t n) {
    if (s.size() != n) return false;
    for (const unsigned char c : s) if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}

// JSON string body for a value we write ourselves: the quote, the backslash and every control or non-ASCII byte are
// escaped, so a catalog string can never close the string and add or rewrite a record.
inline std::string json_escape(const std::string& s) {
    std::string o;
    for (const unsigned char c : s) {
        if (c == '"' || c == '\\') { o.push_back('\\'); o.push_back(char(c)); }
        else if (c < 0x20 || c >= 0x7F) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", unsigned(c)); o += b; }
        else o.push_back(char(c));
    }
    return o;
}

// The version string of a record: what a semver-ish tag needs and nothing a JSON writer or reader could trip over.
inline bool is_valid_record_version(const std::string& v) {
    if (v.empty() || v.size() > 16) return false;
    for (const unsigned char c : v)
        if (!(std::isalnum(c) || c == '.' || c == '+' || c == '-')) return false;
    return true;
}

// One record of the file as the reader sees it (every key optional; what is missing keeps its default).
inline MarketMetaRecord market_record_from_json(const JsonVal& v) {
    MarketMetaRecord mr;
    mr.version = v.str_or("version", "1.0.0");
    mr.version_code = v.int_or("version_code", 1);
    mr.official = v.bool_or("official", false);
    { const std::string ms = v.str_or("meta_signature", ""); if (is_record_meta_signature(ms)) mr.meta_signature = ms; }
    MarketProof& pr = mr.proof;
    const std::string sha = v.str_or("sha256", ""), isha = v.str_or("icon_sha256", "none"), pk = v.str_or("pubkey", ""), sg = v.str_or("signature", "");
    if (is_lower_hex_of(sha, 64) && is_lower_hex_of(pk, 64) && is_lower_hex_of(sg, 128) && (isha == "none" || is_lower_hex_of(isha, 64))) {
        pr.sha256 = sha; pr.icon_sha256 = isha; pr.pubkey = pk; pr.signature = sg;
        pr.kind = v.int_or("kind", 0) == 1 ? 1 : 0;
        pr.min_runtime_version = v.int_or("min_runtime_version", 10000);
        pr.title = v.str_or("title"); pr.author = v.str_or("author"); pr.tag = v.str_or("tag");
        pr.summary = v.str_or("summary"); pr.changelog = v.str_or("changelog");
        pr.shell = v.str_or("shell", "pocket") == "plus" ? "plus" : "pocket";
    }
    return mr;
}

inline std::string market_record_to_json(const std::string& slug, const MarketMetaRecord& r) {
    std::string o = "  \"" + json_escape(slug) + "\": { \"version\": \"" + json_escape(r.version) +
                    "\", \"version_code\": " + std::to_string(r.version_code) +
                    ", \"official\": " + (r.official ? "true" : "false") +
                    (r.meta_signature.empty() ? std::string() : ", \"meta_signature\": \"" + r.meta_signature + "\"");
    if (r.proof.present()) {
        const MarketProof& p = r.proof;
        o += ", \"kind\": " + std::to_string(p.kind) + ", \"min_runtime_version\": " + std::to_string(p.min_runtime_version) +
             ", \"sha256\": \"" + p.sha256 + "\", \"icon_sha256\": \"" + p.icon_sha256 + "\", \"pubkey\": \"" + p.pubkey + "\", \"signature\": \"" + p.signature +
             "\", \"title\": \"" + json_escape(p.title) + "\", \"author\": \"" + json_escape(p.author) + "\", \"tag\": \"" + json_escape(p.tag) +
             "\", \"summary\": \"" + json_escape(p.summary) + "\", \"changelog\": \"" + json_escape(p.changelog) + "\", \"shell\": \"" + p.shell + "\"";
    }
    return o + " }";
}

// The file that marks a games folder whose record file was damaged: a game of that folder without a record of its own is run as a community game (on the
// interpreter) until it is installed again (market_record_for reads it).
inline fs::path market_damage_marker(const fs::path& dir) { return dir / ".market_meta.damaged"; }

// The file `meta_path` holds no usable records: moves it aside under the first free number (".bad1", ".bad2", ...) and writes the marker. True when both
// are done; on false the file stays where it was (the reader keeps failing closed for the whole folder).
inline bool move_damaged_record_aside(const fs::path& meta_path) {
    std::error_code ec;
    fs::path aside;
    for (int n = 1; n < 1000; ++n) {
        fs::path cand = meta_path;
        cand += ".bad" + std::to_string(n);
        if (!fs::exists(cand, ec) && !ec) { aside = cand; break; }
    }
    if (aside.empty()) return false;
    static const char kNote[] = "a record file of this folder was damaged and was moved aside; games without a record run on the interpreter until they are installed again\n";
    if (!atomic_write_bytes(market_damage_marker(meta_path.parent_path()), reinterpret_cast<const uint8_t*>(kNote), sizeof kNote - 1)) return false;   // marker first: a crash between the two steps keeps the folder on the interpreter
    fs::rename(meta_path, aside, ec);
    return !ec;
}

// Rewrites one record of `dir`/.market_meta.json (the other records are kept). Returns false, and writes nothing, when the
// slug or version is not acceptable, or when the file exists but cannot be opened. A file that opens but is not a JSON object whose
// every entry is an object is damaged: it is moved aside (market_record_for keeps every game without a record of its own on the
// interpreter, because the marker is written first) and the record is written into a new file. Only an official record with
// a proof (`proof`) can be official at load.
inline bool update_market_meta_json(const fs::path& dir, const std::string& slug,
                                    const std::string& version, int version_code, bool official = false,
                                    const std::string& meta_signature = std::string(), const MarketProof* proof = nullptr) {
    if (slug.empty() || !is_valid_record_version(version)) return false;
    for (const unsigned char c : slug)
        if (!(std::islower(c) || std::isdigit(c) || c == '_' || c == '-')) return false;
    const fs::path meta_path = dir / ".market_meta.json";
    std::map<std::string, MarketMetaRecord> records;
    {
        std::error_code ec;
        std::ifstream in(meta_path, std::ios::binary);
        if (in) {
            std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            in.close();
            JsonVal root;
            bool damaged = !JsonParser(raw).parse(root) || root.type != JsonVal::Obj;
            if (!damaged)
                for (const auto& kv : root.oval)
                    if (kv.second.type != JsonVal::Obj) damaged = true;
            if (damaged) {
                if (!move_damaged_record_aside(meta_path)) return false;
            } else {
                for (const auto& kv : root.oval) records[kv.first] = market_record_from_json(kv.second);
            }
        } else if (fs::exists(meta_path, ec)) {
            return false;   // present but unreadable: do not rebuild it from nothing
        }
    }
    MarketMetaRecord nr{version, version_code, official, official && is_record_meta_signature(meta_signature) ? meta_signature : std::string(), MarketProof{}};
    if (official && proof && proof->present() && is_lower_hex_of(proof->sha256, 64) && is_lower_hex_of(proof->pubkey, 64) && is_lower_hex_of(proof->signature, 128) &&
        (proof->icon_sha256 == "none" || is_lower_hex_of(proof->icon_sha256, 64)))
        nr.proof = *proof;
    records[slug] = std::move(nr);
    std::string out = "{\n";
    size_t i = 0;
    for (const auto& kv : records) {
        out += market_record_to_json(kv.first, kv.second);
        if (++i < records.size()) out += ",";
        out += "\n";
    }
    out += "}\n";
    return atomic_write_bytes(meta_path, reinterpret_cast<const uint8_t*>(out.data()), out.size());
}

// The record files of a games folder. The first is this client's own (update_market_meta_json writes it at an install). The second comes with an export made by the
// page for the handheld: unpacking an export over a card replaces only that one, so the records of the games installed on the handheld itself stay. Same format.
inline const char* const kMarketRecordFiles[2] = {".market_meta.json", ".market_meta.export.json"};

// What one record file says about `slug`.
enum class RecordLookup { Absent, Found, Unreadable };
inline RecordLookup market_lookup_record(const fs::path& file, const std::string& slug, MarketMetaRecord* out) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        // Only a file that is absent means "no record"; one that exists but cannot be opened fails closed.
        std::error_code ec;
        const bool exists = fs::exists(file, ec);
        return (!ec && !exists) ? RecordLookup::Absent : RecordLookup::Unreadable;
    }
    const std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    JsonVal root;
    if (!JsonParser(raw).parse(root) || root.type != JsonVal::Obj) return RecordLookup::Unreadable;
    const JsonVal* rec = root.get(slug);
    if (!rec) return RecordLookup::Absent;
    if (rec->type != JsonVal::Obj) return RecordLookup::Unreadable;
    *out = market_record_from_json(*rec);
    return RecordLookup::Found;
}

// The record of `slug` in `dir`/.market_meta.json (this client's own file), when the file is a usable one and has it.
inline bool market_read_record(const fs::path& dir, const std::string& slug, MarketMetaRecord* out) {
    return market_lookup_record(dir / kMarketRecordFiles[0], slug, out) == RecordLookup::Found;
}

// The hash of a cart file as it is on disk; false when it cannot be read (or is longer than a cart may be).
inline bool market_file_sha256(const fs::path& file, std::string* hex) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return false;
    const std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (raw.size() > size_t(ember::console::kMaxSourceBytes)) return false;
    *hex = ember::console::sha256_hex(reinterpret_cast<const uint8_t*>(raw.data()), raw.size());
    return true;
}

// The record on disk speaks for an installed cart that the console's catalog does not list as a file of the games folder (the
// default install folder is not scanned): an official install is replaced only by an official entry with a higher version.
// Returns 0 when the install may go on, else the Market error to report.
inline int install_over_record_error(const fs::path& dir, const std::string& slug, bool official, int version_code) {
    if (dir.empty() || slug.empty()) return 0;
    std::ifstream in(dir / ".market_meta.json", std::ios::binary);
    if (!in) return 0;
    std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    JsonVal root;
    if (!JsonParser(raw).parse(root) || root.type != JsonVal::Obj) return 0;   // update_market_meta_json refuses such a file
    const JsonVal* rec = root.get(slug);
    if (!rec || rec->type != JsonVal::Obj || !rec->bool_or("official", false)) return 0;
    if (!official) return ember::console::kMarketErrBadSig;
    if (version_code <= rec->int_or("version_code", 1)) return ember::console::kMarketErrAntiRollback;
    return 0;
}

// Installs a cart's files in three steps so every crash point is safe for the JIT trust rule (pocket_backend.hpp: only a
// cart whose record says official runs on the JIT):
//   1. a provisional record with official=false (a crash from here on leaves the interpreter in charge of whatever
//      source is on disk, old or new),
//   2. the cart (and its icon) atomically,
//   3. the real flag, only after the new source is in place.
// A "record before cart" order with the real flag would leave an old community source under official=true after a
// community-to-official upgrade that dies between the two writes. `fail_after` (tests): stop after that many completed
// steps (0 = run all three); the stop reports false like a storage error. Returns false when the cart write fails (the
// provisional record stays).
inline bool install_cart_files(const fs::path& dir, const std::string& slug, const std::vector<uint8_t>& src,
                               const std::vector<uint8_t>& icon, const std::string& version, int version_code,
                               bool official, int fail_after = 0, const std::string& meta_signature = std::string(), const MarketProof* proof = nullptr) {
    if (!update_market_meta_json(dir, slug, version, version_code, /*official=*/false)) return false;   // nothing written yet
    if (fail_after == 1) return false;
    if (!atomic_write_bytes(dir / (slug + ".ember"), src.data(), src.size())) return false;
    if (!icon.empty()) atomic_write_bytes(dir / (slug + ".bmp"), icon.data(), icon.size());
    if (fail_after == 2) return false;
    // The cart is in place; a failure here leaves the provisional (community) record, which is the safe side.
    return update_market_meta_json(dir, slug, version, version_code, official, meta_signature, proof);
}

// ------------------------------------------------------------------ MarketHost
struct FetchedEntry {
    int kind = 0;
    std::string slug;
    std::string title;
    std::string author;
    std::string tag;
    std::string version;
    int version_code = 0;
    int min_runtime_version = 10000;
    int size_bytes = 0;
    std::string sha256;
    std::string icon_sha256;
    std::string pubkey;
    std::string signature;
    std::string summary;
    std::string changelog;
    std::string shell;
    std::string meta_signature;   // as delivered; replaced by the one the console checked out (or emptied) when the entry is added
    bool has_icon = false;
    std::vector<uint8_t> icon_bytes;
};

// One item of the catalog (index.json) as the entry a client works with: every field as delivered, with the defaults the Market gives a release that names none.
inline FetchedEntry fetched_entry_from_json(const JsonVal& item) {
    FetchedEntry fe;
    fe.kind = (item.str_or("kind", "game") == "bootloader") ? 1 : 0;
    fe.slug = item.str_or("slug");
    fe.title = item.str_or("title");
    fe.author = item.str_or("author", "Community");
    fe.tag = item.str_or("tag", fe.kind == 1 ? "SYSTEM" : "GAME");
    fe.version = item.str_or("version", "1.0.0");
    fe.version_code = item.int_or("version_code", 0);
    fe.min_runtime_version = item.int_or("min_runtime_version", 10000);
    fe.size_bytes = item.int_or("size_bytes", 0);
    fe.sha256 = item.str_or("sha256");
    fe.icon_sha256 = item.str_or("icon_sha256", "none");
    fe.pubkey = item.str_or("pubkey");
    fe.signature = item.str_or("signature");
    fe.summary = item.str_or("summary");
    fe.changelog = item.str_or("changelog");
    fe.shell = item.str_or("shell", "pocket");
    fe.meta_signature = item.str_or("meta_signature");
    fe.has_icon = item.bool_or("has_icon", false);
    return fe;
}

// The entry goes into the console's catalog (ec_market_add_entry), with its words and second signature. Returns the index, or -1 when the console refuses it. `kept` is the
// entry as the client keeps it: its meta_signature is the one the console checked out, or empty. A second signature that is present and wrong takes the official standing
// from the entry; the line that says why is written to stderr whatever `quiet` says (it is not a progress line).
inline int add_fetched_entry(const FetchedEntry& fe, FetchedEntry* kept) {
    const int idx = ec_market_add_entry(
        fe.kind, fe.slug.c_str(), fe.title.c_str(), fe.author.c_str(),
        fe.tag.c_str(), fe.version.c_str(), fe.version_code,
        fe.min_runtime_version, fe.size_bytes, fe.sha256.c_str(),
        fe.icon_sha256.c_str(), fe.pubkey.c_str(), fe.signature.c_str());
    if (idx < 0) return -1;
    *kept = fe;
    const int ws = ec_market_set_entry_words(idx, fe.title.c_str(), fe.author.c_str(), fe.tag.c_str(), fe.summary.c_str(),
                                             fe.changelog.c_str(), fe.shell.c_str(), fe.meta_signature.c_str());
    kept->meta_signature = ws == 1 ? std::string(ec_market_entry_meta_sig(idx)) : std::string();
    if (ws == 2) std::fprintf(stderr, "MARKET WORDS slug=%s: the signature over the title, author, tag, summary, changelog and shell does not match what the Market sent; the cart is not shown as official\n", fe.slug.c_str());
    return idx;
}


// What the record of an installed official release keeps (the entry as the client holds it after add_fetched_entry: `meta_signature` only when it checked out).
inline MarketProof market_proof_of(const FetchedEntry& fe) {
    MarketProof p;
    p.kind = fe.kind == 1 ? 1 : 0;
    p.min_runtime_version = fe.min_runtime_version;
    p.sha256 = fe.sha256;
    p.icon_sha256 = (fe.icon_sha256.empty() ? std::string("none") : fe.icon_sha256);
    p.pubkey = fe.pubkey;
    p.signature = fe.signature;
    p.title = fe.title; p.author = fe.author; p.tag = fe.tag; p.summary = fe.summary; p.changelog = fe.changelog;
    p.shell = fe.shell == "plus" ? "plus" : "pocket";
    return p;
}

// A record made before the proof existed says official but cannot prove it, so the start runs it on the interpreter. When the catalog names the same release as an
// official one (the caller has asked the console: `fe` is an entry that checked out as official) and the file on disk is exactly the signed file, the record is written
// again with the proof: no new download. True when the record was renewed.
inline bool market_renew_record(const fs::path& dir, const FetchedEntry& fe) {
    if (fe.kind != 0) return false;
    MarketMetaRecord rec;
    if (!market_read_record(dir, fe.slug, &rec) || !rec.official || rec.proof.present() || rec.version_code != fe.version_code) return false;
    std::string have;
    if (!market_file_sha256(dir / (fe.slug + ".ember"), &have) || have != fe.sha256) return false;
    const MarketProof proof = market_proof_of(fe);
    return update_market_meta_json(dir, fe.slug, rec.version, rec.version_code, true, fe.meta_signature, &proof);
}

struct RefreshResult {
    bool done = false;
    int err = 0;
    int latest_runtime = ember::console::kRuntimeVersion;
    std::vector<FetchedEntry> entries;
};

struct InstallResult {
    bool done = false;
    int idx = -1;
    int err = 0;
    std::vector<uint8_t> src_bytes;
    std::vector<uint8_t> icon_bytes;
};

struct LbNetEntry {
    int rank = 0;
    std::string tag;
    int score = 0;
};

struct LbAsyncResult {
    bool done = false;
    bool ok = false;
    bool is_submit = false;
    uint64_t epoch = 0;
    int my_rank = 0;
    std::vector<LbNetEntry> entries;
};

class MarketHost {
public:
    explicit MarketHost(std::shared_ptr<HttpTransport> transport = nullptr)
        : transport_(transport ? std::move(transport) : default_http_transport()) {}

    ~MarketHost() {
        worker_cancel_.store(true);   // the program is leaving: the requests in flight end at once, not after their own timeouts
        lb_cancel_.store(true);
        join_worker();
        join_lb_worker();
    }

    void set_http_transport(std::shared_ptr<HttpTransport> transport) {
        std::lock_guard<std::mutex> lk(transport_mtx_);
        transport_ = transport ? std::move(transport) : default_http_transport();
    }

    bool init(const std::string& url_str, const std::string& dev_pubkey_hex,
              const std::string& scripts_dir, bool sync_mode, bool quiet) {
        enabled_ = false;
        sync_mode_ = sync_mode;
        quiet_ = quiet;
        ec_lb_reset();
        ec_lb_set_enabled(0);
        if (url_str.empty()) return false;
        if (!parse_market_base_url(url_str, url_)) {
            std::fprintf(stderr, "warning: invalid --market-url '%s' (requires https:// or loopback http://)\n",
                         url_str.c_str());
            return false;
        }
        if (!dev_pubkey_hex.empty()) {
            uint8_t pub[32];
            if (!parse_hex32(dev_pubkey_hex, pub)) {
                std::fprintf(stderr, "warning: invalid --market-pubkey (expected 64 hex chars)\n");
                return false;
            }
            ec_market_set_dev_pubkey(pub);
        }
        use_scripts_dir_ = !scripts_dir.empty();
        if (use_scripts_dir_) {
            install_dir_ = scripts_dir;
        } else {
            const char* xdg = std::getenv("XDG_DATA_HOME");
            const char* home = std::getenv("HOME");
            if (xdg && *xdg) install_dir_ = (fs::path(xdg) / "ember-pocket" / "market_carts").string();
            else if (home && *home) install_dir_ = (fs::path(home) / ".local" / "share" / "ember-pocket" / "market_carts").string();
            else install_dir_ = "./market_carts";
        }
        ec_market_reset();
        ec_market_set_enabled(1);
        ec_lb_reset();
        ec_lb_set_enabled(1);
        enabled_ = true;
        return true;
    }

    bool enabled() const { return enabled_; }
    // True while a Market refresh or install worker runs (the status bar's LED turns amber).
    bool busy() const { return busy_.load(); }
    const std::string& install_dir() const { return install_dir_; }

    void on_cart_changed() {
        std::lock_guard<std::mutex> lk(lb_mtx_);
        ++lb_epoch_;
        pending_lb_ = LbAsyncResult{};
    }

    bool lookup_installed_market_slug(const std::string& slug, int& out_version_code) const {
        out_version_code = 0;
        if (!ember::console::lb_is_valid_game_slug(slug.c_str(), slug.size())) return false;
        if (!install_dir_.empty()) {
            for (const char* file : kMarketRecordFiles) {   // this client's own record first, then the one an export brought
                MarketMetaRecord rec;
                if (market_lookup_record(fs::path(install_dir_) / file, slug, &rec) == RecordLookup::Found) {
                    out_version_code = rec.version_code;
                    return true;
                }
            }
        }
        for (const FetchedEntry& fe : cached_entries_) {
            if (fe.kind == 0 && fe.slug == slug) {
                out_version_code = fe.version_code;
                return true;
            }
        }
        return false;
    }

    bool take_bootloader_reload() {
        if (!bootloader_reload_pending_) return false;
        bootloader_reload_pending_ = false;
        return true;
    }

    void poll() {
        if (!enabled_) return;

        // 1. Apply completed background results on the main thread
        apply_async_results();

        // 2. Check for new refresh request from bootloader cart
        if (ec_market_take_refresh_request()) {
            std::shared_ptr<HttpTransport> tr = current_transport();
            if (sync_mode_) {
                RefreshResult r = do_refresh_work(url_, tr);
                apply_refresh(r);
            } else {
                join_worker();
                MarketUrl u = url_;
                busy_.store(true);
                worker_ = std::thread([this, u, tr]() {
                    NetScope scope(&worker_cancel_, 0);
                    RefreshResult r = do_refresh_work(u, tr);
                    {
                        std::lock_guard<std::mutex> lk(mtx_);
                        pending_refresh_ = std::move(r);
                    }
                    busy_.store(false);
                });
            }
        }

        // 3. Check for new install request from bootloader cart
        const int inst_idx = ec_market_take_install_request();
        if (inst_idx >= 0) {
            const char* sp = ec_market_entry_slug_ptr(inst_idx);
            const int sl = ec_market_entry_slug_len(inst_idx);
            if (!sp || sl <= 0) {
                ec_market_set_state(ember::console::kMarketError, ember::console::kMarketErrBadJson);
                return;
            }
            std::string slug(sp, size_t(sl));
            bool want_icon = false;
            if (size_t(inst_idx) < cached_entries_.size()) {
                want_icon = cached_entries_[size_t(inst_idx)].has_icon;
            }
            std::shared_ptr<HttpTransport> tr = current_transport();
            if (sync_mode_) {
                ec_market_set_progress(25);
                InstallResult r = do_install_work(url_, tr, inst_idx, slug, want_icon);
                apply_install(r);
            } else {
                join_worker();
                ec_market_set_progress(20);
                MarketUrl u = url_;
                busy_.store(true);
                worker_ = std::thread([this, u, tr, inst_idx, slug, want_icon]() {
                    NetScope scope(&worker_cancel_, 0);
                    InstallResult r = do_install_work(u, tr, inst_idx, slug, want_icon);
                    {
                        std::lock_guard<std::mutex> lk(mtx_);
                        pending_install_ = std::move(r);
                    }
                    busy_.store(false);
                });
            }
        }

        // 4. Service global leaderboard fetch/submit requests without blocking render loop
        poll_leaderboard();
    }

private:
    bool enabled_ = false;
    bool sync_mode_ = false;
    bool quiet_ = false;
    bool use_scripts_dir_ = false;
    bool bootloader_reload_pending_ = false;
    MarketUrl url_;
    std::string install_dir_;
    std::vector<FetchedEntry> cached_entries_;

    mutable std::mutex transport_mtx_;
    std::shared_ptr<HttpTransport> transport_;
    std::shared_ptr<HttpTransport> current_transport() const {
        std::lock_guard<std::mutex> lk(transport_mtx_);
        return transport_;
    }

    std::mutex mtx_;
    std::thread worker_;
    std::atomic<bool> busy_{false};
    std::atomic<bool> worker_cancel_{false};
    std::atomic<bool> lb_cancel_{false};
    RefreshResult pending_refresh_;
    InstallResult pending_install_;

    std::mutex lb_mtx_;
    std::thread lb_worker_;
    std::atomic<bool> lb_busy_{false};
    uint64_t lb_epoch_ = 0;
    LbAsyncResult pending_lb_;

    // A refresh or install that is still running is cancelled (it ends within 100 ms) and its answer dropped: the request that comes now replaces it.
    void join_worker() {
        if (!worker_.joinable()) return;
        const bool was_busy = busy_.load();
        if (was_busy) worker_cancel_.store(true);
        worker_.join();
        if (was_busy) {
            std::lock_guard<std::mutex> lk(mtx_);
            pending_refresh_ = RefreshResult{};
            pending_install_ = InstallResult{};
        }
        if (!destructing()) worker_cancel_.store(false);
    }
    bool destructing() const { return lb_cancel_.load(); }

    void join_lb_worker() {
        if (lb_worker_.joinable()) lb_worker_.join();
    }

    static bool parse_lb_entries_json(const JsonVal& root, std::vector<LbNetEntry>& out) {
        out.clear();
        const JsonVal* arr = root.get("entries");
        if (!arr || arr->type != JsonVal::Arr) return false;
        int idx = 0;
        for (const JsonVal& item : arr->aval) {
            if (item.type != JsonVal::Obj) continue;
            LbNetEntry e;
            e.rank = item.int_or("rank", idx + 1);
            e.tag = item.str_or("tag");
            e.score = item.int_or("score", 0);
            std::string norm;
            if (e.rank > 0 &&
                ember::console::lb_validate_and_normalize_tag(e.tag.c_str(), e.tag.size(), norm) &&
                ember::console::lb_is_valid_score(int64_t(e.score))) {
                e.tag = std::move(norm);
                out.push_back(std::move(e));
                if (int(out.size()) >= ember::console::kLbMaxEntries) break;
            }
            ++idx;
        }
        return true;
    }

    static LbAsyncResult do_lb_work(const MarketUrl& u,
                                    const std::shared_ptr<HttpTransport>& transport,
                                    int req_type, uint64_t epoch,
                                    const std::string& slug, const std::string& board,
                                    const std::string& tag, int score,
                                    const std::string& sha256, int version_code) {
        LbAsyncResult res;
        res.done = true;
        res.epoch = epoch;
        res.is_submit = (req_type == ember::console::kLbReqSubmit);
        if (!transport ||
            !ember::console::lb_is_valid_game_slug(slug.c_str(), slug.size()) ||
            !ember::console::lb_is_valid_board(board.c_str(), board.size())) {
            return res;
        }
        std::vector<uint8_t> body;
        if (!res.is_submit) {
            const std::string path = "/leaderboards/" + slug + "?board=" + board + "&limit=20";
            if (!transport->get(u, path, 65536, body)) return res;
        } else {
            std::string norm_tag;
            if (!ember::console::lb_validate_and_normalize_tag(tag.c_str(), tag.size(), norm_tag) ||
                !ember::console::lb_is_valid_score(int64_t(score))) {
                return res;
            }
            std::string payload = "{\"tag\":\"" + norm_tag + "\",\"score\":" + std::to_string(score) +
                                  ",\"board\":\"" + board + "\"";
            if (sha256.size() == 64) payload += ",\"cart_sha256\":\"" + sha256 + "\"";
            if (version_code > 0) payload += ",\"version_code\":" + std::to_string(version_code);
            payload += "}";
            if (!transport->post_json(u, "/leaderboards/" + slug, payload, 65536, body)) return res;
        }
        std::string text(reinterpret_cast<const char*>(body.data()), body.size());
        JsonVal root;
        if (!JsonParser(text).parse(root) || root.type != JsonVal::Obj || !root.bool_or("ok", false)) {
            return res;
        }
        parse_lb_entries_json(root, res.entries);
        if (res.is_submit) {
            res.my_rank = root.int_or("rank", 0);
        }
        res.ok = true;
        return res;
    }

    void apply_lb_result(const LbAsyncResult& r) {
        uint64_t cur_epoch = 0;
        {
            std::lock_guard<std::mutex> lk(lb_mtx_);
            cur_epoch = lb_epoch_;
        }
        if (r.epoch != cur_epoch) return;
        if (!r.ok) {
            ec_lb_set_status(ember::console::kLbStatusError);
            return;
        }
        ec_lb_clear_entries();
        for (const LbNetEntry& e : r.entries) {
            ec_lb_add_entry(e.rank, e.tag.c_str(), e.score);
        }
        if (r.is_submit) {
            ec_lb_set_my_rank(r.my_rank);
        }
        ec_lb_set_status(ember::console::kLbStatusReady);
    }

    void poll_leaderboard() {
        LbAsyncResult done_res;
        {
            std::lock_guard<std::mutex> lk(lb_mtx_);
            if (pending_lb_.done) {
                done_res = std::move(pending_lb_);
                pending_lb_ = LbAsyncResult{};
            }
        }
        if (done_res.done) {
            if (!lb_busy_.load() && lb_worker_.joinable()) lb_worker_.join();
            apply_lb_result(done_res);
        }

        if (lb_busy_.load()) return;
        if (lb_worker_.joinable()) lb_worker_.join();

        const int req_type = ec_lb_take_request();
        if (req_type != ember::console::kLbReqFetch && req_type != ember::console::kLbReqSubmit) return;

        const std::string slug(ec_lb_req_slug_ptr(), size_t(ec_lb_req_slug_len()));
        const std::string board(ec_lb_req_board_ptr(), size_t(ec_lb_req_board_len()));
        const std::string tag(ec_lb_req_tag_ptr(), size_t(ec_lb_req_tag_len()));
        const int score = ec_lb_req_score();
        const std::string sha(ec_lb_req_sha256_ptr(), size_t(ec_lb_req_sha256_len()));
        const int vc = ec_lb_req_version_code();
        uint64_t epoch = 0;
        {
            std::lock_guard<std::mutex> lk(lb_mtx_);
            epoch = lb_epoch_;
        }

        std::shared_ptr<HttpTransport> tr = current_transport();
        if (sync_mode_) {
            LbAsyncResult r = do_lb_work(url_, tr, req_type, epoch, slug, board, tag, score, sha, vc);
            apply_lb_result(r);
        } else {
            lb_busy_.store(true);
            MarketUrl u = url_;
            lb_worker_ = std::thread([this, u, tr, req_type, epoch, slug, board, tag, score, sha, vc]() {
                NetScope scope(&lb_cancel_, 0);
                LbAsyncResult r = do_lb_work(u, tr, req_type, epoch, slug, board, tag, score, sha, vc);
                {
                    std::lock_guard<std::mutex> lk(lb_mtx_);
                    pending_lb_ = std::move(r);
                }
                lb_busy_.store(false);
            });
        }
    }

    // The whole refresh (the index and every picture) may take 30 seconds, and it stops asking for pictures after two that did not come.
    static constexpr int kRefreshDeadlineMs = 30000;
    static constexpr int kInstallDeadlineMs = 60000;
    static RefreshResult do_refresh_work(const MarketUrl& u, const std::shared_ptr<HttpTransport>& transport) {
        NetScope scope(nullptr, kRefreshDeadlineMs);
        RefreshResult res;
        res.done = true;
        std::vector<uint8_t> body;
        if (!transport || !transport->get(u, "/index.json", 512 * 1024, body)) {
            res.err = ember::console::kMarketErrNetwork;
            return res;
        }
        std::string text(reinterpret_cast<const char*>(body.data()), body.size());
        JsonVal root;
        if (!JsonParser(text).parse(root) || root.type != JsonVal::Obj) {
            res.err = ember::console::kMarketErrBadJson;
            return res;
        }
        if (const JsonVal* rt = root.get("latest_runtime")) {
            int vc = rt->int_or("version_code", ember::console::kRuntimeVersion);
            if (vc > 0) res.latest_runtime = vc;
        }
        const JsonVal* arr = root.get("carts");
        if (!arr || arr->type != JsonVal::Arr) {
            res.err = ember::console::kMarketErrBadJson;
            return res;
        }
        int icon_failures = 0;
        for (const JsonVal& item : arr->aval) {
            if (item.type != JsonVal::Obj) continue;
            FetchedEntry fe = fetched_entry_from_json(item);
            if (!ember::console::is_safe_cart_name(fe.slug.c_str(), fe.slug.size())) continue;
            if (fe.has_icon && icon_failures < 2) {
                std::vector<uint8_t> ibuf;
                if (transport->get(u, "/carts/" + fe.slug + "/icon.bmp", ember::console::kMaxBmpBytes, ibuf)) {
                    fe.icon_bytes = std::move(ibuf);
                    icon_failures = 0;
                } else {
                    ++icon_failures;
                }
            }
            res.entries.push_back(std::move(fe));
            if (res.entries.size() >= size_t(ember::console::kMaxMarketEntries)) break;
        }
        return res;
    }

    static InstallResult do_install_work(const MarketUrl& u, const std::shared_ptr<HttpTransport>& transport,
                                         int idx, const std::string& slug, bool want_icon) {
        NetScope scope(nullptr, kInstallDeadlineMs);
        InstallResult res;
        res.done = true;
        res.idx = idx;
        if (!ember::console::is_safe_cart_name(slug.c_str(), slug.size())) {
            res.err = ember::console::kMarketErrBadJson;
            return res;
        }
        if (!transport || !transport->get(u, "/carts/" + slug + "/cart.ember", size_t(ember::console::kMaxSourceBytes), res.src_bytes)) {
            res.err = ember::console::kMarketErrNetwork;
            return res;
        }
        if (want_icon) {
            transport->get(u, "/carts/" + slug + "/icon.bmp", ember::console::kMaxBmpBytes, res.icon_bytes);
        }
        return res;
    }

    void apply_async_results() {
        RefreshResult rr;
        InstallResult ir;
        {
            std::lock_guard<std::mutex> lk(mtx_);
            if (pending_refresh_.done) {
                rr = std::move(pending_refresh_);
                pending_refresh_ = RefreshResult{};
            }
            if (pending_install_.done) {
                ir = std::move(pending_install_);
                pending_install_ = InstallResult{};
            }
        }
        if (rr.done) apply_refresh(rr);
        if (ir.done) apply_install(ir);
    }

    void renew_old_records() {
        if (install_dir_.empty()) return;
        for (size_t i = 0; i < cached_entries_.size(); ++i) {
            if (ec_market_entry_official(int(i)) != 1) continue;
            if (market_renew_record(fs::path(install_dir_), cached_entries_[i]) && !quiet_)
                std::printf("MARKET RENEW slug=%s: the record was made before it kept its proof; the file is the signed one, the record is written again\n", cached_entries_[i].slug.c_str());
        }
    }

    void apply_refresh(const RefreshResult& r) {
        if (r.err != 0) {
            ec_market_set_state(ember::console::kMarketError, r.err);
            return;
        }
        ec_market_clear_entries();
        cached_entries_.clear();
        ec_market_set_latest_runtime(r.latest_runtime);
        for (const FetchedEntry& fe : r.entries) {
            // The installer refuses a version the record writer cannot store, so such a cart is not listed (it would show
            // in the Market and then fail to install with a storage error).
            if (!is_valid_record_version(fe.version)) {
                if (!quiet_) std::fprintf(stderr, "MARKET SKIP slug=%s: version '%s' is not [0-9A-Za-z.+-]{1,16}\n", fe.slug.c_str(), fe.version.c_str());
                continue;
            }
            FetchedEntry kept;
            const int idx = add_fetched_entry(fe, &kept);
            if (idx >= 0) {
                if (!fe.icon_bytes.empty()) {
                    ec_market_set_entry_icon(idx, fe.icon_bytes.data(), int(fe.icon_bytes.size()));
                }
                cached_entries_.push_back(std::move(kept));
            }
        }
        renew_old_records();
        ec_market_set_state(ember::console::kMarketReady, 0);
        if (!quiet_) {
            std::printf("MARKET REFRESH count=%d latest_rt=%d\n", ec_market_entry_count(), r.latest_runtime);
        }
    }

    void apply_install(const InstallResult& r) {
        if (r.err != 0) {
            ec_market_set_state(ember::console::kMarketError, r.err);
            return;
        }
        ec_market_set_progress(60);
        const int vrc = ec_market_verify_download(
            r.idx, reinterpret_cast<const char*>(r.src_bytes.data()), int(r.src_bytes.size()));
        if (vrc != 0) {
            if (!quiet_) std::fprintf(stderr, "MARKET REJECT idx=%d err=%d\n", r.idx, vrc);
            ec_market_set_state(ember::console::kMarketError, vrc);
            return;
        }
        ec_market_set_progress(85);
        const int kind = ec_market_entry_kind(r.idx);
        const int vc = ec_market_entry_version_code(r.idx);
        const bool is_official = (ec_market_entry_official(r.idx) == 1);
        const std::string slug(ec_market_entry_slug_ptr(r.idx), size_t(ec_market_entry_slug_len(r.idx)));
        const std::string title = (size_t(r.idx) < cached_entries_.size()) ? cached_entries_[size_t(r.idx)].title : slug;
        const std::string ver = (size_t(r.idx) < cached_entries_.size()) ? cached_entries_[size_t(r.idx)].version : "1.0.0";

        const fs::path dest_dir(install_dir_);
        if (kind == 0) {
            if (const int gerr = install_over_record_error(dest_dir, slug, is_official, vc)) {
                if (!quiet_) std::fprintf(stderr, "MARKET REJECT idx=%d err=%d\n", r.idx, gerr);
                ec_market_set_state(ember::console::kMarketError, gerr);
                return;
            }
        }
        // Record, cart, real flag (install_cart_files): the JIT trust rule reads the record, so it must never say official
        // while the new source is absent, nor stay official over community bytes.
        const std::vector<uint8_t> no_icon;
        const std::string icon_sha = (size_t(r.idx) < cached_entries_.size()) ? cached_entries_[size_t(r.idx)].icon_sha256 : std::string("none");
        const bool icon_ok = kind == 0 && market_icon_writable(r.icon_bytes, icon_sha);
        const std::string meta_sig = (is_official && size_t(r.idx) < cached_entries_.size()) ? cached_entries_[size_t(r.idx)].meta_signature : std::string();
        MarketProof proof;
        if (is_official && size_t(r.idx) < cached_entries_.size()) proof = market_proof_of(cached_entries_[size_t(r.idx)]);
        if (!install_cart_files(dest_dir, slug, r.src_bytes, icon_ok ? r.icon_bytes : no_icon, ver, vc, is_official, 0, meta_sig, &proof)) {
            ec_market_set_state(ember::console::kMarketError, ember::console::kMarketErrStorage);
            return;
        }

        if (kind == 1) {
            ec_set_bootloader_version_code(vc);
            bootloader_reload_pending_ = true;
            if (!quiet_) {
                std::printf("MARKET INSTALL_BOOTLOADER slug=%s vc=%d\n", slug.c_str(), vc);
            }
        } else {
            if (use_scripts_dir_) {
                ec_set_scripts_dir(install_dir_.c_str());
            } else {
                const uint8_t* ip = icon_ok ? r.icon_bytes.data() : nullptr;
                const int il = icon_ok ? int(r.icon_bytes.size()) : 0;
                ec_catalog_upsert_cart(slug.c_str(), title.c_str(),
                                       reinterpret_cast<const char*>(r.src_bytes.data()),
                                       int(r.src_bytes.size()), vc, ip, il);
            }
            if (!quiet_) {
                std::printf("MARKET INSTALL slug=%s vc=%d bytes=%zu\n",
                            slug.c_str(), vc, r.src_bytes.size());
            }
        }
        ec_market_set_progress(100);
        ec_market_set_state(ember::console::kMarketReady, 0);
    }
};

}  // namespace ember::linux_market
