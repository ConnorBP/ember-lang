// console/tests/blob_store_test.cpp - the big-save files of the native host (console/native/blob_store.hpp): two copies, checksums, the older
// copy is always the one overwritten, a damaged slot is never overwritten, and a process killed at 200 random moments of a run of saves
// leaves a world that loads (one of the last two saves). POSIX only for the kill part. Plan: plan_BLOCK_GAME_FULL 6.4.
#include "../native/blob_store.hpp"

#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <vector>
#if defined(__unix__) || defined(__APPLE__)
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace ls = ember::linux_save;
namespace fs = std::filesystem;
static int g_checks = 0, g_fail = 0;
static void check(bool c, const std::string& m) {
    ++g_checks;
    if (!c) { ++g_fail; std::fprintf(stderr, "FAIL: %s\n", m.c_str()); }
}
// the bytes of save number n: a length and content that depend on n
static std::vector<uint8_t> payload(uint32_t n) {
    std::vector<uint8_t> d(1000 + (n * 7919u) % 90000u);
    uint32_t x = n * 2654435761u + 1;
    for (uint8_t& b : d) { x = x * 1664525u + 1013904223u; b = uint8_t(x >> 24); }
    return d;
}

int main() {
    char tmpl[] = "/tmp/blob_store_test.XXXXXX";
    const char* dir = mkdtemp(tmpl);
    if (!dir) { std::fprintf(stderr, "no temp dir\n"); return 2; }
    const fs::path base = fs::path(dir) / "world.epsav";
    bool damaged = false;
    // the sixteen slots: a world of a cart kept apart from the old four (slots 4 to 15 are the Long Land's worlds); each is its own pair of files and never reads another's
    {
        bool dmg = false;
        check(ls::kBlobSlots == 16, "the host has sixteen big-save slots");
        for (int s = 4; s < ls::kBlobSlots; ++s) check(ls::blob_write(base, s, uint32_t(s), payload(uint32_t(100 + s)), &dmg), "write slot " + std::to_string(s));
        bool same = true;
        for (int s = 4; s < ls::kBlobSlots; ++s) { const ls::BlobRead r = ls::blob_read_best(base, s); same = same && r.state == 2 && r.counter == uint32_t(s) && r.data == payload(uint32_t(100 + s)); }
        check(same, "each of the slots 4 to 15 reads back its own bytes");
        check(ls::blob_read_best(base, 3).state == 0, "the slots 0 to 3 are untouched by writes to 4 to 15");
        std::vector<uint8_t> raw5;
        ls::read_bounded_bytes(ls::blob_path(base, 5, 'a'), raw5, 1 << 20);
        uint32_t c = 0; std::vector<uint8_t> d;
        check(!raw5.empty() && ls::blob_decode(raw5, 5, &c, &d) && !ls::blob_decode(raw5, 6, &c, &d), "a copy of slot 5's file is not taken for slot 6 (a world is never another world's)");
    }
    // a fresh slot
    check(ls::blob_read_best(base, 1).state == 0, "a slot with no files is state 0");
    check(ls::blob_write(base, 1, 1, payload(1), &damaged) && ls::blob_read_best(base, 1).state == 2, "a first write reads back");
    // alternate copies: after n writes the two copies hold the last two saves
    for (uint32_t n = 2; n <= 7; ++n) check(ls::blob_write(base, 1, n, payload(n), &damaged), "write " + std::to_string(n));
    {
        const ls::BlobRead r = ls::blob_read_best(base, 1);
        check(r.state == 2 && r.counter == 7 && r.data == payload(7), "the newest save loads");
        check(r.ok_a && r.ok_b && std::abs(int(r.ctr_a) - int(r.ctr_b)) == 1, "the two copies hold the last two saves");
    }
    // damage the newest copy (flip a byte, cut it, empty it): the older one loads
    const fs::path newest = ls::blob_read_best(base, 1).ctr_a > ls::blob_read_best(base, 1).ctr_b ? ls::blob_path(base, 1, 'a') : ls::blob_path(base, 1, 'b');
    std::vector<uint8_t> raw;
    ls::read_bounded_bytes(newest, raw, 1 << 20);
    long bad = 0;
    for (int mode = 0; mode < 4; ++mode) {
        std::vector<uint8_t> d = raw;
        if (mode == 0) d[d.size() / 2] ^= 0x40;
        else if (mode == 1) d.resize(d.size() - 3);
        else if (mode == 2) d.resize(10);
        else d.clear();
        ls::atomic_write_file(newest, d.data(), d.size());
        const ls::BlobRead r = ls::blob_read_best(base, 1);
        bad += !(r.state == 2 && r.counter == 6 && r.data == payload(6));
        ls::atomic_write_file(newest, raw.data(), raw.size());
    }
    check(bad == 0, "a damaged newest copy (flipped byte, cut, stub, empty) falls back to the older save");
    // a write after damage goes to the bad copy, not the good one
    {
        std::vector<uint8_t> d = raw;
        d[40] ^= 1;
        ls::atomic_write_file(newest, d.data(), d.size());
        check(ls::blob_write(base, 1, 8, payload(8), &damaged), "write after damage");
        const ls::BlobRead r = ls::blob_read_best(base, 1);
        check(r.counter == 8 && r.ok_a && r.ok_b, "a write after damage replaces the bad copy and both copies are whole again");
    }
    // both copies bad: damaged, never overwritten, but an explicit delete (length 0) is let through
    for (char c : {'a', 'b'}) {
        std::vector<uint8_t> d = {'x', 'y', 'z'};
        ls::atomic_write_file(ls::blob_path(base, 1, c), d.data(), d.size());
    }
    check(ls::blob_read_best(base, 1).state == 4, "both copies bad: the slot is damaged (state 4)");
    damaged = false;
    check(!ls::blob_write(base, 1, 9, payload(9), &damaged) && damaged, "a damaged slot is never overwritten");
    std::vector<uint8_t> raw_a;
    ls::read_bounded_bytes(ls::blob_path(base, 1, 'a'), raw_a, 100);
    check(raw_a.size() == 3 && raw_a[0] == 'x', "the damaged files are as they were");
    check(ls::blob_write(base, 1, 10, std::vector<uint8_t>(), &damaged) && ls::blob_read_best(base, 1).state == 2 && ls::blob_read_best(base, 1).data.empty(), "a delete clears a damaged slot");
    // a counter above the limit does not hold the slot: that copy counts as bad, the other one loads
    {
        const fs::path hb = fs::path(dir) / "high.epsav";
        check(ls::blob_write(hb, 2, 5, payload(5), &damaged) && ls::blob_write(hb, 2, 6, payload(6), &damaged), "two saves before the high counter");
        std::vector<uint8_t> hi;
        ls::blob_encode(2, 0xFFFFFFFFu, payload(1).data(), payload(1).size(), hi);
        const fs::path older = ls::blob_read_best(hb, 2).ctr_a < ls::blob_read_best(hb, 2).ctr_b ? ls::blob_path(hb, 2, 'a') : ls::blob_path(hb, 2, 'b');
        ls::atomic_write_file(older, hi.data(), hi.size());
        const ls::BlobRead r = ls::blob_read_best(hb, 2);
        check(r.state == 2 && r.counter == 6 && r.data == payload(6), "a copy with a counter of 2^32-1 does not win over the real newest save");
        check(ls::blob_write(hb, 2, 7, payload(7), &damaged) && ls::blob_read_best(hb, 2).counter == 7, "a later save is the newest again");
        // a slot that stands exactly at the limit: the counting starts again and the next saves are the ones that load
        const fs::path eb = fs::path(dir) / "edge.epsav";
        check(ls::blob_write(eb, 2, ls::kBlobMaxCounter - 1, payload(8), &damaged) && ls::blob_write(eb, 2, ls::kBlobMaxCounter, payload(9), &damaged) &&
              ls::blob_read_best(eb, 2).data == payload(9), "a save with the counter at the limit loads");
        uint32_t next = ls::blob_counter_to_continue(ls::blob_read_best(eb, 2).counter);
        for (int i = 0; i < 3; ++i) {
            ++next;
            check(ls::blob_write(eb, 2, next, payload(20 + uint32_t(i)), &damaged) && ls::blob_read_best(eb, 2).state == 2 && ls::blob_read_best(eb, 2).data == payload(20 + uint32_t(i)),
                  "save " + std::to_string(i + 1) + " after the limit is the one that loads");
        }
        check(next == 3 && ls::blob_read_best(eb, 2).counter == 3, "and the counting went on from 1");
    }
    // another slot, another cart: untouched
    const fs::path other = fs::path(dir) / "other.epsav";
    check(ls::blob_read_best(other, 1).state == 0 && ls::blob_read_best(base, 2).state == 0, "other slots and other carts' saves are not touched");
#if defined(__unix__) || defined(__APPLE__)
    // kill a process at 200 random moments of a run of saves
    std::mt19937 rng(12345);
    long killed_bad = 0, loaded_newer = 0;
    const fs::path kb = fs::path(dir) / "kill.epsav";
    uint32_t last_done = 0;
    for (int round = 0; round < 200; ++round) {
        int pfd[2];
        if (pipe(pfd) != 0) return 2;
        const pid_t pid = fork();
        if (pid == 0) {
            close(pfd[0]);
            const uint32_t start = last_done + 1;
            for (uint32_t n = start;; ++n) {
                bool dm = false;
                if (!ls::blob_write(kb, 0, n, payload(n), &dm)) _exit(3);
                if (write(pfd[1], &n, sizeof n) != ssize_t(sizeof n)) _exit(4);
            }
        }
        close(pfd[1]);
        usleep(useconds_t(200 + rng() % 9000));
        kill(pid, SIGKILL);
        int st = 0;
        waitpid(pid, &st, 0);
        uint32_t n = 0, got = 0;
        while (read(pfd[0], &n, sizeof n) == ssize_t(sizeof n)) got = n;
        close(pfd[0]);
        if (got == 0) got = last_done;   // killed before its first save finished
        const ls::BlobRead r = ls::blob_read_best(kb, 0);
        // the stored save is the last one reported, or the one being written when the kill came: never older than the one before
        const bool nothing_yet = r.state == 0 && got == 0 && last_done == 0;   // killed before the very first save was whole: there is nothing to load, and nothing damaged (a slow disk does this)
        const bool ok = nothing_yet || (r.state == 2 && r.counter >= got && r.counter <= got + 1 && r.data == payload(r.counter));
        killed_bad += !ok;
        loaded_newer += r.counter > got;
        last_done = r.counter;
    }
    check(killed_bad == 0, "killed at 200 random moments of a run of saves, the next start loads a whole save, the last one reported or the one in flight (" + std::to_string(loaded_newer) + " rounds had the in-flight one)");
#endif
    std::printf("blob_store_test: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
