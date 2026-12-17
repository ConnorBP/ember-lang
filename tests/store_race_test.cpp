// store_race_test.cpp - copy-out accessors vs concurrent store growth (F-5).
// One thread allocates in a loop (forcing the entry vector to grow and
// reallocate); another reads existing entries through ext_string::copy /
// ext_array::copy_bytes. The old slot()/get_bytes() accessors returned raw
// pointers into the vector and raced this.
#include "ext_array.hpp"
#include "ext_string.hpp"
#include "sema.hpp"
#include <atomic>
#include <cstdio>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

static std::atomic<int> g_bad{0};
static std::atomic<bool> g_stop{false};
static constexpr int ITERS = 100000;

static std::string content(int i) { return "string-number-" + std::to_string(i) + std::string(size_t(i % 40), 'x'); }

static void string_case() {
    using namespace ember;
    ext_string::reset();
    std::unordered_map<std::string, NativeSig> nat;
    ext_string::register_natives(nat);
    using F_slice = int64_t (*)(uint8_t*, int64_t);
    auto from_slice = reinterpret_cast<F_slice>(nat.at("string_from_slice").fn_ptr);
    // Seed a few entries the reader will keep re-reading.
    std::vector<std::pair<int64_t, std::string>> seed;
    for (int i = 0; i < 64; ++i) {
        std::string s = content(i);
        int64_t h = ext_string::alloc(s);
        if (h == 0) { g_bad++; return; }
        seed.emplace_back(h, s);
    }
    std::thread reader([&] {
        size_t k = 0;
        while (!g_stop.load()) {
            auto& [h, s] = seed[k++ % seed.size()];
            auto c = ext_string::copy(h);
            if (!c || *c != s) g_bad++;
        }
    });
    std::thread writer([&] {
        for (int i = 0; i < ITERS; ++i) {
            std::string s = content(i + 1000);
            int64_t h = from_slice(reinterpret_cast<uint8_t*>(s.data()), int64_t(s.size()));
            if (h == 0) { g_bad++; continue; }
            if (i % 997 == 0) {
                auto c = ext_string::copy(h);
                if (!c || *c != s) g_bad++;
            }
        }
        g_stop = true;
    });
    writer.join();
    reader.join();
    if (ext_string::copy(0)) g_bad++;
    if (ext_string::copy(-5)) g_bad++;
}

static void array_case() {
    using namespace ember;
    ext_array::reset();
    g_stop = false;
    std::vector<std::pair<int64_t, std::vector<uint8_t>>> seed;
    for (int i = 0; i < 64; ++i) {
        std::vector<uint8_t> b(size_t(16 + i));
        for (size_t j = 0; j < b.size(); ++j) b[j] = uint8_t(i * 7 + int(j));
        int64_t h = ext_array::alloc_bytes(b.data(), int64_t(b.size()));
        if (h == 0) { g_bad++; return; }
        seed.emplace_back(h, b);
    }
    std::thread reader([&] {
        size_t k = 0;
        std::vector<uint8_t> out;
        while (!g_stop.load()) {
            auto& [h, b] = seed[k++ % seed.size()];
            if (!ext_array::copy_bytes(h, out) || out != b) g_bad++;
        }
    });
    std::thread writer([&] {
        std::vector<uint8_t> b(48, 0xAB);
        for (int i = 0; i < ITERS; ++i) {
            if (ext_array::alloc_bytes(b.data(), int64_t(b.size())) == 0) g_bad++;
        }
        g_stop = true;
    });
    writer.join();
    reader.join();
    std::vector<uint8_t> o;
    if (ext_array::copy_bytes(0, o)) g_bad++;
}

int main() {
    string_case();
    array_case();
    if (g_bad.load()) { std::printf("store_race_test: %d failure(s)\n", g_bad.load()); return 1; }
    std::printf("store_race_test: all passed\n");
    return 0;
}
