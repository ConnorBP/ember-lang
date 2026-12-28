// console_blob.cpp - see console_blob.hpp.
#include "console_blob.hpp"

#include <cstdint>
#include <cstring>
#include <vector>

namespace ember::console::blob {

namespace {

struct Slot {
    std::vector<uint8_t> bytes;
    int len = 0, state = 0, stored_counter = 0, last_counter = 0;
    bool pending = false;
};
Slot g_s[kSlots];
void (*g_moment_begin)() = nullptr;
bool (*g_moment_waiting)() = nullptr;
bool g_used = false, g_leaving = false;
int64_t g_caps = 0;

}  // namespace

void set_moment_hooks(void (*begin)(), bool (*waiting)()) { g_moment_begin = begin; g_moment_waiting = waiting; }

void reset() {
    for (Slot& s : g_s) {
        s.len = 0; s.state = 0; s.stored_counter = 0; s.last_counter = 0; s.pending = false;
    }
    g_used = false;
    g_leaving = false;
}

int64_t save(const uint8_t* data, int64_t data_len, int64_t arg, int64_t* units) {
    *units = 1;
    const int64_t slot = arg & 15, len = arg >> 4;
    if (slot >= kSlots || arg < 0 || len < 0 || len > kMaxBytes || len > data_len || (len > 0 && !data)) return 0;
    Slot& s = g_s[slot];
    if (s.bytes.size() < size_t(kMaxBytes)) s.bytes.resize(size_t(kMaxBytes));
    if (len > 0) std::memcpy(s.bytes.data(), data, size_t(len));
    s.len = int(len);
    s.state = 1;
    s.pending = true;
    if (s.last_counter < INT32_MAX) s.last_counter = s.last_counter + 1;   // (no signed overflow: the counter stops at its largest number)
    g_used = true;
    if (g_moment_begin) g_moment_begin();   // (the regions of this moment are written now; the bytes go to the host when they are safe)
    *units += len >> 3;
    return s.last_counter;
}

int64_t load(uint8_t* dst, int64_t dst_len, int64_t slot, int64_t* units) {
    *units = 1;
    if (slot < 0 || slot >= kSlots) return 0;
    const Slot& s = g_s[slot];
    if (s.state != 2 && s.state != 1) return 0;
    if (s.len <= 0 || s.bytes.empty()) return 0;
    if (s.len > dst_len || !dst) return -int64_t(s.len);
    std::memcpy(dst, s.bytes.data(), size_t(s.len));
    *units += s.len >> 3;
    return s.len;
}

int64_t info(int64_t slot, int64_t what) {
    if (slot < 0 || slot >= kSlots) return 0;
    const Slot& s = g_s[slot];
    switch (what) {
        case 0: return s.state;
        case 1: return s.len;
        case 2: return s.stored_counter;
        default: return 0;
    }
}

uint8_t* buffer(int slot) {
    if (slot < 0 || slot >= kSlots) return nullptr;
    Slot& s = g_s[slot];
    if (s.bytes.size() < size_t(kMaxBytes)) s.bytes.resize(size_t(kMaxBytes));
    return s.bytes.data();
}

void provide(int slot, int len, int state, int counter) {
    if (slot < 0 || slot >= kSlots) return;
    Slot& s = g_s[slot];
    s.len = (len < 0 || len > kMaxBytes) ? 0 : len;
    s.state = (state == 2 && s.len > 0) ? 2 : (state == 4 ? 4 : 0);
    s.stored_counter = s.last_counter = counter < 0 ? 0 : counter;
    s.pending = false;
}

bool pending(int slot) { return slot >= 0 && slot < kSlots && g_s[slot].pending && !(g_moment_waiting && g_moment_waiting()); }
const uint8_t* data(int slot) { return (slot >= 0 && slot < kSlots && !g_s[slot].bytes.empty()) ? g_s[slot].bytes.data() : nullptr; }
int length(int slot) { return (slot >= 0 && slot < kSlots) ? g_s[slot].len : 0; }
int counter(int slot) { return (slot >= 0 && slot < kSlots) ? g_s[slot].last_counter : 0; }
void taken(int slot) { if (slot >= 0 && slot < kSlots) g_s[slot].pending = false; }

void done(int slot, int counter, bool ok) {
    if (slot < 0 || slot >= kSlots) return;
    Slot& s = g_s[slot];
    if (counter != s.last_counter || s.pending) return;   // a newer save is waiting or was taken since: its own done() decides
    s.state = ok ? 2 : 3;
    if (ok) s.stored_counter = counter;
}

bool used() { return g_used; }
void set_leaving(bool on) { g_leaving = on; }
bool leaving() { return g_leaving; }
void set_pad_caps(int64_t bits) { g_caps = bits; }
int64_t pad_caps() { return g_caps; }

}  // namespace ember::console::blob
