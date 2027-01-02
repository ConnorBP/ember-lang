// console/native/blob_store.hpp - the host side of the big saves of the block game (plan_BLOCK_GAME_FULL 2.2, 4.4; core side:
// console/core/console_blob.hpp). Files sit beside the cart's .epsav: <stem>.epw<slot>a and <stem>.epw<slot>b, two copies of one slot.
//
//   0..3 "EPW1"  4..5 format 1  6..7 slot  8..11 counter  12..15 length  16..19 CRC-32 of the data  20..23 CRC-32 of bytes 0..19
//   24..31 zero, then the data. All little endian.
//
// A write goes to the copy with the lower counter (a missing or bad copy counts as lowest), through a temporary file, fsync and
// rename, so the newest copy is never touched and a torn write costs at most the last save. (While the game is being closed it may save
// several times: those saves follow one another in one copy, blob_write's leave_from, and the copy from before stays.) Reading takes the
// newest copy that checks out. If copies exist and none checks out the slot is DAMAGED: it is reported as state 4 and every write to it is refused
// (only a save of length 0, the cart's own delete, is let through) so a damaged world is never overwritten. Writes happen on a
// thread of their own; the main thread copies bytes out of the core at poll() and reports done() when the thread has finished.
#pragma once

#include "region_store.hpp"
#include "save_format.hpp"
#include "../core/ember_console.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

namespace ember::linux_save {

inline constexpr size_t kBlobHeadBytes = 32;
inline constexpr size_t kBlobMaxBytes = 131072;
inline constexpr int kBlobSlots = 16;
// A counter this high cannot come from a cart that saves a few times a second for years: a copy above it is treated as damaged. A slot whose
// newest copy stands in the upper half of the range starts counting from 1 again when it is loaded (blob_counter_to_continue; one run cannot
// count through the other half), and a write whose counter is not above the stored one replaces both copies (blob_write), so every later
// save is still the one that loads.
inline constexpr uint32_t kBlobMaxCounter = 1u << 30;
inline uint32_t blob_counter_to_continue(uint32_t stored) { return stored >= kBlobMaxCounter / 2 ? 0 : stored; }

inline fs::path blob_path(const fs::path& base, int slot, char copy) {
    fs::path p = base;
    p.replace_extension(".epw" + std::to_string(slot) + copy);
    return p;
}

inline void blob_encode(int slot, uint32_t counter, const uint8_t* data, size_t len, std::vector<uint8_t>& out) {
    out.assign(kBlobHeadBytes + len, 0);
    out[0] = 'E'; out[1] = 'P'; out[2] = 'W'; out[3] = '1';
    write_u16_le(&out[4], 1);
    write_u16_le(&out[6], uint16_t(slot));
    write_u32_le(&out[8], counter);
    write_u32_le(&out[12], uint32_t(len));
    if (len > 0) std::memcpy(&out[kBlobHeadBytes], data, len);
    write_u32_le(&out[16], crc32_update(0xFFFFFFFFu, data, len) ^ 0xFFFFFFFFu);
    write_u32_le(&out[20], crc32_update(0xFFFFFFFFu, out.data(), 20) ^ 0xFFFFFFFFu);
}

// Checks one copy. Returns true and the counter and bytes when it is whole and for this slot.
inline bool blob_decode(const std::vector<uint8_t>& f, int slot, uint32_t* counter, std::vector<uint8_t>* data) {
    if (f.size() < kBlobHeadBytes || std::memcmp(f.data(), "EPW1", 4) != 0) return false;
    if (read_u16_le(&f[4]) != 1 || read_u16_le(&f[6]) != uint16_t(slot)) return false;
    const uint32_t len = read_u32_le(&f[12]);
    if (len > kBlobMaxBytes || f.size() != kBlobHeadBytes + size_t(len)) return false;
    if (read_u32_le(&f[20]) != (crc32_update(0xFFFFFFFFu, f.data(), 20) ^ 0xFFFFFFFFu)) return false;
    if (read_u32_le(&f[16]) != (crc32_update(0xFFFFFFFFu, f.data() + kBlobHeadBytes, len) ^ 0xFFFFFFFFu)) return false;
    if (read_u32_le(&f[8]) > kBlobMaxCounter) return false;
    *counter = read_u32_le(&f[8]);
    if (data) data->assign(f.begin() + kBlobHeadBytes, f.end());
    return true;
}

struct BlobRead {
    int state = 0;                // 0 none, 2 stored, 4 damaged
    uint32_t counter = 0;
    std::vector<uint8_t> data;
    bool ok_a = false, ok_b = false;
    uint32_t ctr_a = 0, ctr_b = 0;
};

inline BlobRead blob_read_best(const fs::path& base, int slot) {
    BlobRead r;
    bool any_file = false;
    std::vector<uint8_t> raw, da, db;
    for (int c = 0; c < 2; ++c) {
        const fs::path p = blob_path(base, slot, c == 0 ? 'a' : 'b');
        std::error_code ec;
        if (fs::exists(p, ec)) any_file = true;
        std::vector<uint8_t>& d = c == 0 ? da : db;
        uint32_t ctr = 0;
        const bool ok = read_bounded_bytes(p, raw, kBlobHeadBytes + kBlobMaxBytes) && blob_decode(raw, slot, &ctr, &d);
        (c == 0 ? r.ok_a : r.ok_b) = ok;
        (c == 0 ? r.ctr_a : r.ctr_b) = ctr;
    }
    if (r.ok_a && (!r.ok_b || r.ctr_a >= r.ctr_b)) { r.state = 2; r.counter = r.ctr_a; r.data = std::move(da); }
    else if (r.ok_b) { r.state = 2; r.counter = r.ctr_b; r.data = std::move(db); }
    else r.state = any_file ? 4 : 0;
    return r;
}

// The same slot in two places (save_format.hpp, two places): the save with the higher number, of whichever place.
inline BlobRead blob_read_places(const SavePlaces& p, int slot) {
    BlobRead r = blob_read_best(p.base, slot);
    if (p.other.empty()) return r;
    BlobRead o = blob_read_best(p.other, slot);
    return (o.state == 2 && (r.state != 2 || o.counter > r.counter)) || (r.state == 0 && o.state == 4) ? o : r;
}

using BlobWriter = std::function<bool(const fs::path&, const uint8_t*, size_t)>;   // tests only: stands in for atomic_write_file
// Writes the bytes as save `counter` over the older copy. False if they could not be stored.
// leave_from: the first number of the saves made while the game is being closed (0: this is no such save). When the newest copy is one of those already, this save takes its place:
// a game that is closed saves in each of its last ticks, and the copy from before the closing stays whole.
inline bool blob_write(const fs::path& base, int slot, uint32_t counter, const std::vector<uint8_t>& data, bool* damaged, uint32_t leave_from = 0, const BlobWriter& writer = nullptr) {
    auto put = [&](char copy, const std::vector<uint8_t>& f) { const fs::path p = blob_path(base, slot, copy); return writer ? writer(p, f.data(), f.size()) : atomic_write_file(p, f.data(), f.size()); };
    const BlobRead cur = blob_read_best(base, slot);
    if (cur.state == 4 && !data.empty()) { if (damaged) *damaged = true; return false; }   // never overwrite a damaged world
    // the older copy: a bad one first, else the lower counter, ties go to b
    char target = 'a';
    if (!cur.ok_a) target = 'a';
    else if (!cur.ok_b) target = 'b';
    else target = (cur.ctr_a < cur.ctr_b) != (leave_from > 0 && cur.counter >= leave_from && cur.counter < counter) ? 'a' : 'b';
    if (cur.state == 4) {   // an explicit delete of a damaged slot: both copies are replaced by empty ones
        std::vector<uint8_t> e;
        blob_encode(slot, counter, nullptr, 0, e);
        return put('a', e) && put('b', e);
    }
    std::vector<uint8_t> file;
    blob_encode(slot, counter, data.data(), data.size(), file);
    if (!put(target, file)) return false;
    // the counting started again below the stored copy: that copy would still load first, so it is replaced as well
    if (cur.state == 2 && counter <= cur.counter) return put(target == 'a' ? 'b' : 'a', file);
    return true;
}

// The host: one per process.
class BlobHost {
public:
    ~BlobHost() { stop(); }

    // A cart was loaded: forget the old one's pending work (it is finished first) and hand over the stored slots.
    // knows_saves: the cart's text names blob_save, so leave() may ask it to save although it has not done so in this run.
    void bind(const SaveTarget& target, bool knows_saves = false) {
        wait_idle(8000);
        drain_done();
        regions.wait_idle(8000);
        regions.drain_done();
        std::lock_guard<std::mutex> lk(m_);
        base_ = resolve_save_paths(target).primary;
        knows_saves_ = knows_saves;
        const SavePlaces places = save_places(target);
        // whoever writes into the saves folder because the game's own cannot be written leaves the note that says whose saves they are
        note_ = !places.other_fixed || places.other.empty() ? std::function<void()>() : [target] { note_saves_folder(target); };
        regions.bind(places, note_);   // the regions of an endless block world are stored beside the save
        for (int s = 0; s < kBlobSlots; ++s) {
            BlobRead r;
            if (!base_.empty()) r = blob_read_places(places, s);
            uint8_t* buf = ec_blob_buffer(s);
            const int len = (r.state == 2 && buf) ? int(r.data.size()) : 0;
            if (len > 0) std::memcpy(buf, r.data.data(), size_t(len));
            ec_blob_provide(s, len, len > 0 ? 2 : (r.state == 4 ? 4 : 0), int(blob_counter_to_continue(r.counter)));
            damaged_[s] = r.state == 4;
        }
    }

    // A cart failed to start: nothing it leaves waiting may be written under the name of the cart that was bound before it.
    void unbind() {
        wait_idle(8000);
        drain_done();
        std::lock_guard<std::mutex> lk(m_);
        base_.clear();
        note_ = nullptr;
        knows_saves_ = false;
        regions.unbind();
    }

    // After each tick: take what the cart saved, report what the thread has finished.
    void poll() {
        regions.poll();
        for (int s = 0; s < kBlobSlots; ++s) {
            if (!ec_blob_pending(s)) continue;
            Job j;
            j.slot = s;
            j.counter = uint32_t(ec_blob_counter(s));
            j.leave_from = j.counter >= leave_from_[s] ? leave_from_[s] : 0;
            const uint8_t* d = ec_blob_data(s);
            const int n = ec_blob_len(s);
            if (d && n >= 0) j.data.assign(d, d + n);
            ec_blob_taken(s);
            std::lock_guard<std::mutex> lk(m_);
            j.base = base_;
            j.note = note_;
            // at most one waiting write per slot: a newer save takes the place of one that has not started (done() ignores the old counter)
            bool merged = false;
            for (Job& w : q_)
                if (w.slot == j.slot && w.base == j.base) { w = std::move(j); merged = true; break; }
            if (merged) continue;
            q_.push_back(std::move(j));
            ++outstanding_;
            ensure_thread();
            cv_.notify_one();
        }
        drain_done();
    }

    // The program pauses or goes to the background: the changes of an endless block world are written now (the screen waits, the game does not end).
    void save_now() {
        poll();
        regions.flush();
        poll();   // (a save that waited for the regions of its moment may go now; no tick comes that would ask for it)
        hurry();
    }
    RegionHost regions;

    bool idle() {
        std::lock_guard<std::mutex> lk(m_);
        return outstanding_ == 0;
    }
    // Writes that wait for their turn (tests).
    size_t waiting() {
        std::lock_guard<std::mutex> lk(m_);
        return q_.size();
    }
    // Writes that wait out their pause between two writes of a slot go now.
    void hurry() {
        std::lock_guard<std::mutex> lk(m_);
        if (outstanding_ > 0) hurry_ = true;
        cv_.notify_all();
    }
    // The least time between the starts of two writes of one slot (a cart that saves every tick wears the card by this, not by its own pace).
    int min_gap_ms = 1000;
    bool wait_idle(int ms) {
        hurry();
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        while (!idle()) {
            if (std::chrono::steady_clock::now() > end) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return true;
    }
    // Reports finished writes to the core (main thread only).
    void drain_done() {
        std::deque<Done> d;
        { std::lock_guard<std::mutex> lk(m_); d.swap(done_); }
        for (const Done& x : d) ec_blob_done(x.slot, int(x.counter), x.ok ? 1 : 0);
    }
    // The host cannot close the cart before its big saves are safe: it sets leaving(), lets the cart run a few more ticks (the cart
    // saves, and says so), then waits for the thread. `tick` runs one cart tick.
    // A cart that knows blob_save is asked also when it has not saved yet in this run, once it has run for a second (kLeaveAskTicks): the
    // blocks of an endless world are written below, and its satchel and place have to go with them (Cairnlight left within half a minute
    // kept the blocks and not the satchel). Not when a save is stored for it and it has loaded none (ec_blob_asks): a game that is closed in its
    // menu has nothing in its hands, and would save that over the stored one.
    static constexpr int kLeaveAskTicks = 60;
    bool asks_on_leave() {
        if (ec_blob_used()) return true;
        std::lock_guard<std::mutex> lk(m_);
        return knows_saves_ && !base_.empty() && ec_stat(0) >= kLeaveAskTicks && ec_blob_asks();
    }
    template <class Tick>
    void leave(Tick tick) {
        const bool asks = asks_on_leave();   // (before the ticks of leaving count)
        regions.flush();   // the changes of an endless block world, whatever the cart did with blobs
        if (!asks) return;
        for (int s = 0; s < kBlobSlots; ++s) leave_from_[s] = uint32_t(ec_blob_counter(s)) + 1;   // every save of a slot from here on is one of this closing
        ec_set_leaving(1);
        for (int i = 0; i < 30; ++i) {
            tick();
            bool saved = false;
            for (int s = 0; s < kBlobSlots; ++s) saved = ec_blob_pending(s) || saved;
            // The blocks first, then the save that speaks of them: what the cart changed up to its tick of leaving is stored before the save that speaks of it.
            if (saved) regions.flush();
            poll();
            wait_idle(200);
            drain_done();
            if (i >= 1 && idle()) break;   // the cart has had a tick to save and every write has gone through
        }
        wait_idle(8000);
        drain_done();
        ec_set_leaving(0);
        for (uint32_t& f : leave_from_) f = 0;
    }
    BlobWriter writer;   // tests only

private:
    struct Job { int slot = 0; uint32_t counter = 0, leave_from = 0; std::vector<uint8_t> data; fs::path base; std::function<void()> note; };
    struct Done { int slot; uint32_t counter; bool ok; };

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
                for (;;) {
                    cv_.wait(lk, [&] { return stop_ || !q_.empty(); });
                    if (q_.empty()) return;
                    const auto now = std::chrono::steady_clock::now();
                    auto it = q_.end();
                    auto soonest = std::chrono::steady_clock::time_point::max();
                    for (auto k = q_.begin(); k != q_.end(); ++k) {
                        const auto due = last_write_[k->slot] + std::chrono::milliseconds(min_gap_ms);
                        if (hurry_ || stop_ || due <= now) { it = k; break; }
                        soonest = std::min(soonest, due);
                    }
                    if (it != q_.end()) {
                        j = std::move(*it);
                        q_.erase(it);
                        last_write_[j.slot] = now;
                        break;
                    }
                    cv_.wait_until(lk, soonest, [&] { return stop_ || hurry_; });
                }
            }
            bool damaged = false;
            const bool ok = !j.base.empty() && blob_write(j.base, j.slot, j.counter, j.data, &damaged, j.leave_from, writer);
            if (ok && j.note) j.note();
            {
                std::lock_guard<std::mutex> lk(m_);
                done_.push_back(Done{j.slot, j.counter, ok});
                --outstanding_;
                if (q_.empty()) hurry_ = false;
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
    bool stop_ = false, hurry_ = false;
    int outstanding_ = 0;
    std::chrono::steady_clock::time_point last_write_[kBlobSlots] = {};
    fs::path base_;
    std::function<void()> note_;
    bool damaged_[kBlobSlots] = {};
    bool knows_saves_ = false;
    uint32_t leave_from_[kBlobSlots] = {};   // while leave() runs: the number of the first save of this closing, for each slot
};

inline BlobHost& blob_host() {
    static BlobHost h;
    return h;
}

}  // namespace ember::linux_save
