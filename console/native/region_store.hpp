// console/native/region_store.hpp - the host side of the regions of an endless block world (console/core/console_vox_region.hpp). The core hands over opaque bytes
// for a key (world, rx, rz); files sit beside the cart's .epsav: <stem>.epr<world>_<rx>_<rz>a and ...b, two copies of one region.
//
//   0..3 "EPR1"  4..5 format 1  6..7 zero  8..15 world  16..19 rx  20..23 rz  24..27 counter  28..31 length  32..35 CRC-32 of the data
//   36..39 CRC-32 of bytes 0..35, then the data. All little endian.
//
// The rules are the big saves' (blob_store.hpp): a write goes to the copy with the lower counter (a missing or bad copy counts as lowest), through a temporary file,
// fsync and rename, so the newest copy is never touched and a torn write costs at most the last save. Reading takes the newest copy that checks out and is for this
// key. If copies exist and none checks out the region is DAMAGED (state 4): every write to it is refused, so a damaged region is never overwritten. The world
// number is a number in the name of a file, never text from a cart. Writes, loads and erases happen on a thread of their own, in the order they were asked;
// the main thread only copies bytes at poll().
#pragma once

#include "save_format.hpp"
#include "../core/ember_console.hpp"
#include "../core/console_vox_region.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace ember::linux_save {

inline constexpr size_t kRegHeadBytes = 40;
inline constexpr size_t kRegMaxBytes = 2 * 1024 * 1024;
// The most all the region files of one cart (every world, both copies of every region, the data without the 40 byte head) may take: the number of the core, the same on the web.
inline constexpr int64_t kRegTotalBytes = ember::console::vox::kRegTotalBytes;

inline std::string region_stem(int64_t world) { return ".epr" + std::to_string(world) + "_"; }
inline fs::path region_path(const fs::path& base, int64_t world, int64_t rx, int64_t rz, char copy) {
    fs::path p = base;
    p.replace_extension(region_stem(world) + std::to_string(rx) + "_" + std::to_string(rz) + copy);
    return p;
}

inline void region_encode(int64_t world, int64_t rx, int64_t rz, uint32_t counter, const uint8_t* data, size_t len, std::vector<uint8_t>& out) {
    out.assign(kRegHeadBytes + len, 0);
    out[0] = 'E'; out[1] = 'P'; out[2] = 'R'; out[3] = '1';
    write_u16_le(&out[4], 1);
    write_u32_le(&out[8], uint32_t(uint64_t(world)));
    write_u32_le(&out[12], uint32_t(uint64_t(world) >> 32));
    write_u32_le(&out[16], uint32_t(int32_t(rx)));
    write_u32_le(&out[20], uint32_t(int32_t(rz)));
    write_u32_le(&out[24], counter);
    write_u32_le(&out[28], uint32_t(len));
    if (len > 0) std::memcpy(&out[kRegHeadBytes], data, len);
    write_u32_le(&out[32], crc32_update(0xFFFFFFFFu, data, len) ^ 0xFFFFFFFFu);
    write_u32_le(&out[36], crc32_update(0xFFFFFFFFu, out.data(), 36) ^ 0xFFFFFFFFu);
}
inline bool region_decode(const std::vector<uint8_t>& f, int64_t world, int64_t rx, int64_t rz, uint32_t* counter, std::vector<uint8_t>* data) {
    if (f.size() < kRegHeadBytes || std::memcmp(f.data(), "EPR1", 4) != 0) return false;
    if (read_u16_le(&f[4]) != 1) return false;
    const uint64_t w = uint64_t(read_u32_le(&f[8])) | (uint64_t(read_u32_le(&f[12])) << 32);
    if (int64_t(w) != world || int32_t(read_u32_le(&f[16])) != int32_t(rx) || int32_t(read_u32_le(&f[20])) != int32_t(rz)) return false;
    const uint32_t len = read_u32_le(&f[28]);
    if (len > kRegMaxBytes || f.size() != kRegHeadBytes + size_t(len)) return false;
    if (read_u32_le(&f[36]) != (crc32_update(0xFFFFFFFFu, f.data(), 36) ^ 0xFFFFFFFFu)) return false;
    if (read_u32_le(&f[32]) != (crc32_update(0xFFFFFFFFu, f.data() + kRegHeadBytes, len) ^ 0xFFFFFFFFu)) return false;
    *counter = read_u32_le(&f[24]);
    if (data) data->assign(f.begin() + kRegHeadBytes, f.end());
    return true;
}

struct RegionRead {
    int state = 0;   // 0 none, 2 stored, 4 damaged
    uint32_t counter = 0;
    std::vector<uint8_t> data;
    bool ok_a = false, ok_b = false;
    uint32_t ctr_a = 0, ctr_b = 0;
};
inline RegionRead region_read_best(const fs::path& base, int64_t world, int64_t rx, int64_t rz) {
    RegionRead r;
    bool any_file = false;
    std::vector<uint8_t> raw, da, db;
    for (int c = 0; c < 2; ++c) {
        const fs::path p = region_path(base, world, rx, rz, c == 0 ? 'a' : 'b');
        std::error_code ec;
        if (fs::exists(p, ec)) any_file = true;
        std::vector<uint8_t>& d = c == 0 ? da : db;
        uint32_t ctr = 0;
        const bool ok = read_bounded_bytes(p, raw, kRegHeadBytes + kRegMaxBytes) && region_decode(raw, world, rx, rz, &ctr, &d);
        (c == 0 ? r.ok_a : r.ok_b) = ok;
        (c == 0 ? r.ctr_a : r.ctr_b) = ctr;
    }
    if (r.ok_a && (!r.ok_b || r.ctr_a >= r.ctr_b)) { r.state = 2; r.counter = r.ctr_a; r.data = std::move(da); }
    else if (r.ok_b) { r.state = 2; r.counter = r.ctr_b; r.data = std::move(db); }
    else r.state = any_file ? 4 : 0;
    return r;
}

// Two places (save_format.hpp): `other` may hold regions of the same game. A region's number goes on over both places, so the higher one is the newer. While the game's folder cannot be
// written, a world that is erased cannot be taken out of it: a marker beside the regions in the saves folder (<stem>.epr<world>_erased) says that the regions of that world in the other
// place count no more, and they are taken out when the folder can be written again (region_settle_erased). The functions ..._places below are all a host needs.
inline fs::path region_erased_marker(const fs::path& base, int64_t world) { fs::path p = base; p.replace_extension(region_stem(world) + "erased"); return p; }
inline bool region_other_counts(const SavePlaces& p, int64_t world) {
    std::error_code ec;
    return !p.other.empty() && !(p.other_fixed && fs::exists(region_erased_marker(p.base, world), ec));
}

// The way bytes reach a file; tests replace it (a kill in the middle of a write, a store that is full).
typedef std::function<bool(const fs::path&, const uint8_t*, size_t)> RegionWriter;
inline bool region_default_writer(const fs::path& p, const uint8_t* d, size_t n) { return atomic_write_file(p, d, n); }

// What the region files of this cart (the files beside the base, all worlds, both copies) hold now, in bytes of data (a file's size without its head). Only plain files with
// exactly the name of a region copy count; a temporary file of a write and anything else does not.
inline int64_t region_total_bytes(const fs::path& base) {
    fs::path probe = base;
    probe.replace_extension(".epr");
    const fs::path dir = probe.has_parent_path() ? probe.parent_path() : fs::path(".");
    const std::string head = probe.filename().string();
    auto digits = [](const std::string& n, size_t* at) {
        size_t i = *at;
        if (i < n.size() && n[i] == '-') ++i;
        const size_t d0 = i;
        while (i < n.size() && n[i] >= '0' && n[i] <= '9') ++i;
        if (i == d0) return false;
        *at = i;
        return true;
    };
    int64_t total = 0;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().string();
        if (name.compare(0, head.size(), head) != 0) continue;
        size_t at = head.size();
        if (!digits(name, &at) || at >= name.size() || name[at] != '_') continue;
        ++at;
        if (!digits(name, &at) || at >= name.size() || name[at] != '_') continue;
        ++at;
        if (!digits(name, &at) || at + 1 != name.size() || (name[at] != 'a' && name[at] != 'b')) continue;
        std::error_code e2;
        if (!fs::is_regular_file(fs::symlink_status(it->path(), e2)) || e2) continue;
        const uintmax_t sz = fs::file_size(it->path(), e2);
        if (!e2 && sz > kRegHeadBytes) total += int64_t(sz - kRegHeadBytes);
    }
    return total;
}

// Writes the bytes over the older copy. Returns the core's status: 1 safe, 0 failed, 3 refused (damaged), 6 refused (the cart's total, `cap`, would be passed: a region that
// is not stored yet is not stored, one that is stored may not grow past it; what is stored is never touched).
// above: the number this region has in another place (0: none); the new one is higher than both.
inline int region_write(const fs::path& base, int64_t world, int64_t rx, int64_t rz, const std::vector<uint8_t>& data, const RegionWriter& w, int64_t cap = kRegTotalBytes, uint32_t above = 0) {
    const RegionRead cur = region_read_best(base, world, rx, rz);
    if (cur.state == 4) return 3;   // never overwrite a damaged region
    char target = 'a';
    if (!cur.ok_a) target = 'a';
    else if (!cur.ok_b) target = 'b';
    else target = cur.ctr_a < cur.ctr_b ? 'a' : 'b';
    const fs::path tp = region_path(base, world, rx, rz, target);
    int64_t replaced = 0;
    { std::error_code e; const uintmax_t sz = fs::is_regular_file(fs::symlink_status(tp, e)) && !e ? fs::file_size(tp, e) : 0; if (!e && sz > kRegHeadBytes) replaced = int64_t(sz - kRegHeadBytes); }
    if (int64_t(data.size()) > replaced && region_total_bytes(base) - replaced + int64_t(data.size()) > cap) return 6;
    const uint32_t counter = std::max(cur.state == 2 ? cur.counter : 0u, above) + 1;
    std::vector<uint8_t> file;
    region_encode(world, rx, rz, counter, data.data(), data.size(), file);
    return w(tp, file.data(), file.size()) ? 1 : 0;
}

// Removes the files of one world (its regions and the temporary files of a write): the entries of the folder that are plain files and have exactly the name of a
// region of this world. Nothing is removed by a wildcard and nothing behind a link.
inline bool region_erase_world(const fs::path& base, int64_t world) {
    fs::path probe = base;
    probe.replace_extension(region_stem(world) + "0_0a");
    const fs::path dir = probe.has_parent_path() ? probe.parent_path() : fs::path(".");
    std::string head = probe.filename().string();
    head = head.substr(0, head.size() - 4);   // "<stem>.epr<world>_"
    auto digits = [](const std::string& s, size_t* at) {
        size_t i = *at;
        if (i < s.size() && s[i] == '-') ++i;
        const size_t d0 = i;
        while (i < s.size() && s[i] >= '0' && s[i] <= '9') ++i;
        if (i == d0) return false;
        *at = i;
        return true;
    };
    std::error_code ec;
    std::vector<fs::path> victims;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().string();
        if (name.compare(0, head.size(), head) != 0) continue;
        size_t at = head.size();
        if (!digits(name, &at) || at >= name.size() || name[at] != '_') continue;
        ++at;
        if (!digits(name, &at) || at >= name.size() || (name[at] != 'a' && name[at] != 'b')) continue;
        ++at;
        if (name.compare(at, std::string::npos, "") != 0 && name.compare(at, std::string::npos, ".tmp") != 0) continue;
        std::error_code e2;
        if (!fs::is_regular_file(fs::symlink_status(it->path(), e2)) || e2) continue;
        victims.push_back(it->path());
    }
    bool ok = !ec;
    for (const fs::path& v : victims) { std::error_code e3; fs::remove(v, e3); ok = ok && !e3; }
    return ok;
}

// The numbers of the worlds this cart has stored (at most kWorldsMax): the plain files of the folder that have exactly the name of a region file
// (`<stem>.epr<world>_<rx>_<rz>` and `a` or `b`; not the temporary ones). The result is sorted, no number twice.
inline bool region_list_worlds(const fs::path& base, std::vector<int64_t>* out) {
    out->clear();
    fs::path probe = base;
    probe.replace_extension(".epr");
    const fs::path dir = probe.has_parent_path() ? probe.parent_path() : fs::path(".");
    const std::string head = probe.filename().string();   // "<stem>.epr"
    auto num = [](const std::string& n, size_t* at, int64_t* v) {
        size_t i = *at;
        const bool neg = i < n.size() && n[i] == '-';
        if (neg) ++i;
        const size_t d0 = i;
        uint64_t acc = 0;
        while (i < n.size() && n[i] >= '0' && n[i] <= '9') {
            if (i - d0 >= 19) return false;
            acc = acc * 10 + uint64_t(n[i] - '0');
            ++i;
        }
        if (i == d0) return false;
        if (acc > (neg ? uint64_t(1) << 63 : (uint64_t(1) << 63) - 1)) return false;
        *v = neg ? int64_t(0 - acc) : int64_t(acc);
        *at = i;
        return true;
    };
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().string();
        if (name.compare(0, head.size(), head) != 0) continue;
        size_t at = head.size();
        int64_t w = 0, a = 0, b = 0;
        if (!num(name, &at, &w) || at >= name.size() || name[at] != '_') continue;
        ++at;
        if (!num(name, &at, &a) || at >= name.size() || name[at] != '_') continue;
        ++at;
        if (!num(name, &at, &b) || at + 1 != name.size() || (name[at] != 'a' && name[at] != 'b')) continue;
        std::error_code e2;
        if (!fs::is_regular_file(fs::symlink_status(it->path(), e2)) || e2) continue;
        out->push_back(w);
    }
    if (ec) return false;
    std::sort(out->begin(), out->end());
    out->erase(std::unique(out->begin(), out->end()), out->end());
    if (out->size() > size_t(ember::console::vox::kWorldsMax)) out->resize(size_t(ember::console::vox::kWorldsMax));
    return true;
}

typedef std::function<RegionRead(const fs::path&, int64_t, int64_t, int64_t)> RegionReader;
inline RegionRead region_read_places(const SavePlaces& p, int64_t world, int64_t rx, int64_t rz, const RegionReader& reader = region_read_best) {
    RegionRead r = reader(p.base, world, rx, rz);
    if (!region_other_counts(p, world)) return r;
    RegionRead o = reader(p.other, world, rx, rz);
    return (o.state == 2 && (r.state != 2 || o.counter > r.counter)) || (r.state == 0 && o.state == 4) ? o : r;
}
inline int region_write_places(const SavePlaces& p, int64_t world, int64_t rx, int64_t rz, const std::vector<uint8_t>& data, const RegionWriter& w, int64_t cap = kRegTotalBytes) {
    uint32_t above = 0;
    if (region_other_counts(p, world)) { const RegionRead o = region_read_best(p.other, world, rx, rz); if (o.state == 2) above = o.counter; }
    return region_write(p.base, world, rx, rz, data, w, cap, above);
}
inline bool region_erase_places(const SavePlaces& p, int64_t world) {
    if (p.other.empty()) return region_erase_world(p.base, world);
    if (!p.other_fixed) return region_erase_world(p.base, world) && region_erase_world(p.other, world);
    const uint8_t one = 1;   // (the marker first: a program that ends here finds the regions of this place still there, or none)
    return atomic_write_file(region_erased_marker(p.base, world), &one, 1) && region_erase_world(p.base, world);
}
inline bool region_list_places(const SavePlaces& p, std::vector<int64_t>* out) {
    std::vector<int64_t> o;
    if (!region_list_worlds(p.base, out)) return false;
    if (p.other.empty() || !region_list_worlds(p.other, &o)) return true;
    for (int64_t w : o) if (region_other_counts(p, w)) out->push_back(w);
    std::sort(out->begin(), out->end());
    out->erase(std::unique(out->begin(), out->end()), out->end());
    if (out->size() > size_t(ember::console::vox::kWorldsMax)) out->resize(size_t(ember::console::vox::kWorldsMax));
    return true;
}
// The game's folder can be written again: the worlds that were erased while it could not are taken out of it. p.other is the saves folder, which has the markers.
inline void region_settle_erased(const SavePlaces& p) {
    if (p.other.empty() || p.other_fixed) return;
    fs::path probe = p.other;
    probe.replace_extension(".epr");
    const fs::path dir = probe.has_parent_path() ? probe.parent_path() : fs::path(".");
    const std::string head = probe.filename().string(), tail = "_erased";
    std::vector<int64_t> worlds;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().string();
        if (name.size() <= head.size() + tail.size() || name.compare(0, head.size(), head) != 0 || name.compare(name.size() - tail.size(), tail.size(), tail) != 0) continue;
        const std::string num = name.substr(head.size(), name.size() - head.size() - tail.size());
        errno = 0;
        const long long w = std::strtoll(num.c_str(), nullptr, 10);
        if (errno == 0 && std::to_string(w) == num) worlds.push_back(int64_t(w));
    }
    for (int64_t w : worlds) if (region_erase_world(p.base, w)) { std::error_code e2; fs::remove(region_erased_marker(p.other, w), e2); }
}

// The host: one per process (owned by BlobHost).
class RegionHost {
public:
    ~RegionHost() { stop(); }

    RegionWriter writer = region_default_writer;
    int64_t total_cap = kRegTotalBytes;   // (tests use a small one)
    RegionReader reader = region_read_best;   // (tests replace it)
    std::function<int(int kind, int64_t rx, int64_t rz)> fault;   // tests: a status to answer instead of working (0 means: work)

    void bind(const fs::path& base) { bind(SavePlaces{base, {}, false}); }
    void bind(const SavePlaces& places, std::function<void()> note = nullptr) {   // note: called after each write (BlobHost::bind)
        wait_idle(8000);
        drain_done();
        region_settle_erased(places);
        { std::lock_guard<std::mutex> lk(m_); at_ = places; note_ = std::move(note); }
        ec_reg_attach(places.base.empty() ? 0 : 1);
    }
    void unbind() {
        wait_idle(8000);
        drain_done();
        std::lock_guard<std::mutex> lk(m_);
        at_ = SavePlaces();
        note_ = nullptr;
        ec_reg_attach(0);
    }
    // After each tick: take what the core asks, report what the thread has finished.
    void poll() {
        int out[6];
        for (int guard = 0; guard < 64; ++guard) {
            const int kind = ec_reg_next(out);
            if (kind == 0) break;
            Job j;
            j.kind = kind;
            j.world = int64_t(uint64_t(uint32_t(out[0])) | (uint64_t(uint32_t(out[1])) << 32));
            j.rx = out[2]; j.rz = out[3]; j.counter = out[4];
            if (kind == 2) { const uint8_t* d = ec_reg_data(); if (d && out[5] > 0) j.data.assign(d, d + out[5]); }
            std::lock_guard<std::mutex> lk(m_);
            j.at = at_; j.note = note_;
            q_.push_back(std::move(j));
            ++outstanding_;
            ensure_thread();
            cv_.notify_one();
        }
        drain_done();
    }
    bool idle() { std::lock_guard<std::mutex> lk(m_); return outstanding_ == 0; }
    bool wait_idle(int ms) {
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        while (!idle()) {
            if (std::chrono::steady_clock::now() > end) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return true;
    }
    void drain_done() {
        std::deque<Done> d;
        { std::lock_guard<std::mutex> lk(m_); d.swap(done_); }
        for (Done& x : d) {
            const int lo = int(uint32_t(uint64_t(x.world))), hi = int(uint32_t(uint64_t(x.world) >> 32));
            if (x.kind == 1) {
                int len = 0;
                uint8_t* dst = ec_reg_buffer();
                if (dst && x.status == 1 && !x.data.empty() && x.data.size() <= kRegMaxBytes) {
                    std::memcpy(dst, x.data.data(), x.data.size());
                    len = int(x.data.size());
                }
                ec_reg_loaded(lo, hi, int(x.rx), int(x.rz), len > 0 || x.status != 1 ? x.status : 2, len);
            } else if (x.kind == 4) {
                int n = 0;
                uint8_t* dst = ec_reg_buffer();
                if (dst && x.status == 1 && x.data.size() <= size_t(ember::console::vox::kWorldsMax) * 8) { std::memcpy(dst, x.data.data(), x.data.size()); n = int(x.data.size() / 8); }
                ec_reg_listed(x.status == 1 ? 1 : 0, n);
            } else if (x.kind == 2) ec_reg_written(lo, hi, int(x.rx), int(x.rz), int(x.counter), x.status);
            else ec_reg_erased(lo, hi, x.status);
        }
    }
    // The program is stopping, pausing, or going to the background (or a cart is leaving): the core is asked to write every region that changed, and this waits until the
    // host has done it (a few rounds: a write that finishes while the player still builds leaves the region changed again).
    void flush(int rounds = 8) {
        for (int i = 0; i < rounds; ++i) {
            ec_reg_flush();
            poll();
            wait_idle(8000);
            drain_done();
            if (!ec_reg_busy()) break;
        }
    }

private:
    struct Job { int kind = 0; int64_t world = 0, rx = 0, rz = 0, counter = 0; std::vector<uint8_t> data; SavePlaces at; std::function<void()> note; };
    struct Done { int kind; int64_t world, rx, rz, counter; int status; std::vector<uint8_t> data; };

    void ensure_thread() {   // m_ held
        if (th_.joinable()) return;
        stop_ = false;
        th_ = std::thread([this] { run(); });
    }
    void run() {
        for (;;) {
            Job j;
            {
                std::unique_lock<std::mutex> lk(m_);
                cv_.wait(lk, [&] { return stop_ || !q_.empty(); });
                if (q_.empty()) return;
                j = std::move(q_.front());
                q_.pop_front();
            }
            Done d{j.kind, j.world, j.rx, j.rz, j.counter, 0, {}};
            const int forced = fault ? fault(j.kind, j.rx, j.rz) : 0;
            if (j.at.base.empty()) d.status = j.kind == 1 ? 3 : 0;
            else if (j.kind == 4) {   // the list of the worlds
                std::vector<int64_t> ws;
                d.status = region_list_places(j.at, &ws) ? 1 : 0;
                for (int64_t w : ws) for (int b = 0; b < 8; ++b) d.data.push_back(uint8_t(uint64_t(w) >> (8 * b)));
            }
            else if (forced) d.status = forced;
            else if (j.kind == 1) {
                RegionRead r = region_read_places(j.at, j.world, j.rx, j.rz, reader);
                d.status = r.state == 2 ? 1 : (r.state == 4 ? 2 : 0);
                d.data = std::move(r.data);
            } else if (j.kind == 2) d.status = region_write_places(j.at, j.world, j.rx, j.rz, j.data, writer, total_cap);
            else d.status = region_erase_places(j.at, j.world) ? 1 : 0;
            if (j.note && d.status == 1 && (j.kind == 2 || j.kind == 3)) j.note();
            {
                std::lock_guard<std::mutex> lk(m_);
                done_.push_back(std::move(d));
                --outstanding_;
            }
        }
    }
    void stop() {
        {
            std::lock_guard<std::mutex> lk(m_);
            stop_ = true;
            cv_.notify_all();
        }
        if (th_.joinable()) th_.join();
    }

    std::mutex m_;
    std::condition_variable cv_;
    std::deque<Job> q_;
    std::deque<Done> done_;
    std::thread th_;
    bool stop_ = false;
    int outstanding_ = 0;
    SavePlaces at_;
    std::function<void()> note_;
};

}  // namespace ember::linux_save
