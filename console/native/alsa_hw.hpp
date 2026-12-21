// ALSA hardware stream lookup (header only, no SDL). On ALSA, SDL echoes the requested rate (the "plug" layer converts
// silently), so the rate that matters is the one the hardware stream runs at: /proc/asound/card*/pcm*p/sub*/hw_params
// ("rate: 48000 (48000/1)"; "closed" when nothing is open) and .../status ("owner_pid   : 1234").
// The /proc files describe every process's streams. The game's own stream is the one that went from closed to open between
// a snapshot taken before SDL_OpenAudioDevice and one taken after it, or whose owner_pid is this process; only when
// neither identifies one (a dmix another client already holds is open before and after) does the first open stream
// stand in for it, and that is "a hardware stream", which may belong to another process.
#pragma once

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

namespace ember::alsa_hw {

struct Stream {
    std::string id;       // "card0/pcm0p/sub0"
    int rate = 0;         // 0 = closed or unknown
    int owner_pid = 0;    // 0 = unknown
};

// hw_params text -> rate (0 = "closed" or no rate line).
inline int parse_rate(const std::string& text) {
    size_t pos = 0;
    while (pos < text.size()) {
        const size_t nl = text.find('\n', pos);
        const std::string line = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        if (line.rfind("rate:", 0) == 0) {
            const int r = std::atoi(line.c_str() + 5);
            if (r > 0) return r;
        }
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }
    return 0;
}

// status text -> owner_pid (0 = "closed" or no such line).
inline int parse_owner_pid(const std::string& text) {
    size_t pos = 0;
    while (pos < text.size()) {
        const size_t nl = text.find('\n', pos);
        const std::string line = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        if (line.rfind("owner_pid", 0) == 0) {
            const size_t c = line.find(':');
            if (c != std::string::npos) return std::atoi(line.c_str() + c + 1);
        }
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }
    return 0;
}

struct Pick {
    int rate = 0;       // 0 = nothing found
    bool own = false;   // true: identified as this process's stream; false: the first open stream, possibly another process's
};

// before/after: snapshots around the device open. pid: this process.
inline Pick pick(const std::vector<Stream>& before, const std::vector<Stream>& after, int pid) {
    auto was_open = [&](const std::string& id) {
        for (const Stream& b : before) if (b.id == id) return b.rate > 0;
        return false;
    };
    const Stream* opened = nullptr;   // closed before, open now
    for (const Stream& a : after) {
        if (a.rate <= 0 || was_open(a.id)) continue;
        if (a.owner_pid == pid) return {a.rate, true};
        if (!opened) opened = &a;
    }
    if (opened) return {opened->rate, true};
    for (const Stream& a : after) if (a.rate > 0 && pid > 0 && a.owner_pid == pid) return {a.rate, true};
    for (const Stream& a : after) if (a.rate > 0) return {a.rate, false};
    return {};
}

// Every playback substream under `root`, sorted by id.
inline std::vector<Stream> snapshot(const std::string& root = "/proc/asound") {
    namespace fs = std::filesystem;
    std::vector<Stream> out;
    auto slurp = [](const fs::path& p) {
        std::ifstream f(p);
        return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    };
    std::error_code ec;
    for (fs::directory_iterator c(root, ec), end; !ec && c != end; c.increment(ec)) {
        const std::string cn = c->path().filename().string();
        if (cn.rfind("card", 0) != 0) continue;
        std::error_code e2;
        for (fs::directory_iterator p(c->path(), e2), pend; !e2 && p != pend; p.increment(e2)) {
            const std::string pn = p->path().filename().string();
            if (pn.rfind("pcm", 0) != 0 || pn.back() != 'p') continue;
            std::error_code e3;
            for (fs::directory_iterator sd(p->path(), e3), send; !e3 && sd != send; sd.increment(e3)) {
                const std::string sn = sd->path().filename().string();
                if (sn.rfind("sub", 0) != 0) continue;
                Stream s;
                s.id = cn + "/" + pn + "/" + sn;
                s.rate = parse_rate(slurp(sd->path() / "hw_params"));
                if (s.rate > 0) s.owner_pid = parse_owner_pid(slurp(sd->path() / "status"));
                out.push_back(std::move(s));
            }
        }
    }
    std::sort(out.begin(), out.end(), [](const Stream& a, const Stream& b) { return a.id < b.id; });
    return out;
}

}  // namespace ember::alsa_hw
