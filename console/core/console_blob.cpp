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
    // One moment for the save: `need` is the moment the newest save waits for (0 none). While it waits, the save before it stays in `old`, so the host can still take that one when its
    // moment is done: a cart that saves faster than the store answers does not put its save off for ever.
    uint64_t need = 0, old_need = 0;
    std::vector<uint8_t> old;
    int old_len = 0, old_counter = 0;
    bool old_on = false, give_old = false;   // `old` holds a save; the one pending() has just offered is that one
    bool unread = false;   // the host handed over a save (or a damaged one) that this run has neither loaded nor replaced
};
Slot g_s[kSlots];
uint64_t (*g_moment_ask)() = nullptr;
uint64_t (*g_moment_done)() = nullptr;
bool g_used = false, g_got = false, g_leaving = false;
unsigned g_kept = 0;   // the slots whose save was kept from a blob_save at leaving (take_kept)
bool g_empty_said = false;
int64_t g_caps = 0;

bool safe_now(uint64_t need) { return need == 0 || !g_moment_done || g_moment_done() >= need; }
void forget(Slot& s) { s.pending = s.old_on = s.give_old = false; s.need = s.old_need = 0; }

}  // namespace

void set_moment_hooks(uint64_t (*ask)(), uint64_t (*done)()) { g_moment_ask = ask; g_moment_done = done; }

void reset() {
    for (Slot& s : g_s) {
        s.len = 0; s.state = 0; s.stored_counter = 0; s.last_counter = 0; s.unread = false; forget(s);
    }
    g_used = g_got = g_empty_said = false;
    g_kept = 0;
    g_leaving = false;
}

int64_t save(const uint8_t* data, int64_t data_len, int64_t arg, int64_t* units) {
    *units = 1;
    const int64_t slot = arg & 15, len = arg >> 4;
    if (slot >= kSlots || arg < 0 || len < 0 || len > kMaxBytes || len > data_len || (len > 0 && !data)) return 0;
    Slot& s = g_s[slot];
    // The game is being closed and this slot holds a save that the run has not loaded: what the game has in its hands now (in its menu: nothing) is not that save's next state.
    if (g_leaving && s.unread) { g_kept |= 1u << slot; return 0; }
    if (s.state != 4 || len == 0) s.unread = false;   // (a damaged save is replaced by nothing but a save of length 0)
    const uint64_t need = g_moment_ask ? g_moment_ask() : 0;   // (the changed regions of an endless world are written now; the bytes go to the host when they are safe)
    if (need == 0) s.old_on = false;
    else if (s.pending && need > s.need && (!s.old_on || safe_now(s.need))) {
        s.bytes.swap(s.old);
        s.old_len = s.len; s.old_counter = s.last_counter; s.old_need = s.need; s.old_on = true;
    }
    s.give_old = false;
    s.need = need;
    if (s.bytes.size() < size_t(kMaxBytes)) s.bytes.resize(size_t(kMaxBytes));
    if (len > 0) std::memcpy(s.bytes.data(), data, size_t(len));
    s.len = int(len);
    s.state = 1;
    s.pending = true;
    if (s.last_counter < INT32_MAX) s.last_counter = s.last_counter + 1;   // (no signed overflow: the counter stops at its largest number)
    g_used = true;
    *units += len >> 3;
    return s.last_counter;
}

int64_t load(uint8_t* dst, int64_t dst_len, int64_t slot, int64_t* units) {
    *units = 1;
    if (slot < 0 || slot >= kSlots) return 0;
    Slot& s = g_s[slot];
    if (s.state != 2 && s.state != 1) return 0;
    if (s.len <= 0 || s.bytes.empty()) return 0;
    if (s.len > dst_len || !dst) return -int64_t(s.len);
    std::memcpy(dst, s.bytes.data(), size_t(s.len));
    s.unread = false;
    g_got = true;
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
    s.unread = s.state != 0;
    forget(s);
}

bool pending(int slot) {   // chooses the save that data(), length(), counter() and taken() speak of: the newest whose moment is done
    if (slot < 0 || slot >= kSlots) return false;
    Slot& s = g_s[slot];
    s.give_old = false;
    if (!s.pending) return false;
    if (safe_now(s.need)) return true;
    s.give_old = s.old_on && safe_now(s.old_need);
    return s.give_old;
}
const uint8_t* data(int slot) {
    if (slot < 0 || slot >= kSlots) return nullptr;
    const std::vector<uint8_t>& b = g_s[slot].give_old ? g_s[slot].old : g_s[slot].bytes;
    return b.empty() ? nullptr : b.data();
}
int length(int slot) { return (slot >= 0 && slot < kSlots) ? (g_s[slot].give_old ? g_s[slot].old_len : g_s[slot].len) : 0; }
int counter(int slot) { return (slot >= 0 && slot < kSlots) ? (g_s[slot].give_old ? g_s[slot].old_counter : g_s[slot].last_counter) : 0; }
void taken(int slot) {
    if (slot < 0 || slot >= kSlots) return;
    Slot& s = g_s[slot];
    if (!s.give_old) s.pending = false;
    s.old_on = s.give_old = false;
}

void done(int slot, int counter, bool ok) {
    if (slot < 0 || slot >= kSlots) return;
    Slot& s = g_s[slot];
    if (counter != s.last_counter || s.pending) return;   // a newer save is waiting or was taken since: its own done() decides
    s.state = ok ? 2 : 3;
    if (ok) s.stored_counter = counter;
}

bool used() { return g_used; }
bool asks() {
    if (g_used || g_got) return true;
    for (const Slot& s : g_s) if (s.state == 2) return false;
    return true;
}
bool first_empty() { const bool first = !g_empty_said; g_empty_said = true; return first; }
int take_kept() {
    for (int s = 0; s < kSlots; ++s) if (g_kept & (1u << s)) { g_kept &= ~(1u << s); return s; }
    return -1;
}
void set_leaving(bool on) { g_leaving = on; }
bool leaving() { return g_leaving; }
void set_pad_caps(int64_t bits) { g_caps = bits; }
int64_t pad_caps() { return g_caps; }

}  // namespace ember::console::blob
