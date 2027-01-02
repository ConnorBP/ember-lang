// cart_store.hpp - the images of unchanged carts on the disk (console/core/cart_image.hpp), beside the saved shader programs: a later start takes the checked form from here instead of
// reading, checking and lowering the text again. Files are kept by the rules of ProgramCache (no link is followed, side name and rename, this user's own folder, a cap).
//
// Nothing that lies on a card is trusted. An image is the lowered program, and the code made from it runs without the checks the front end made, so a checksum is not enough: whoever
// can write a file can write its checksum. Every file carries a keyed checksum (SipHash-2-4, 128 bits). The key is made of 32 random bytes this program drew once (key.bin), of the
// number of this very device, which is not on the games' card, and of this very build of the program: a file that was damaged, made up, written by another version or carried over from
// another device (also together with its key.bin) does not fit and is thrown away, and the cart is compiled from its text as ever. Where no number of the device can be read there is no store.
// A build has no use for the files of another, and every update of the program is another build: their names carry a mark of the build, and the first image a run stores takes the files
// of other builds away. The saves come first: while the card has less than 64 MB free no image is stored.
// What fits is read from memory, never twice from the card, and read as if it were wrong all the same (cart_image.cpp, validate_thin_function).
//
// Switches (environment, read once by the host): EMBER_CART_IMAGES=off none.
#pragma once
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "cart_image.hpp"
#include "console_market.hpp"   // sha256_hex
#include "program_cache.hpp"

#if defined(__linux__)
#include <link.h>
#include <sys/random.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <stdlib.h>
#include <unistd.h>
#include <uuid/uuid.h>
#endif

namespace ember::pocket {

// SipHash-2-4 with a result of 128 bits (Aumasson and Bernstein; the reference's vectors are in cart_image_test)
class Sip {
public:
    using Key = std::array<uint64_t, 2>;
    using Tag = std::array<uint64_t, 2>;
    explicit Sip(const Key& k) : v0_(0x736f6d6570736575ull ^ k[0]), v1_(0x646f72616e646f6dull ^ k[1] ^ 0xee), v2_(0x6c7967656e657261ull ^ k[0]), v3_(0x7465646279746573ull ^ k[1]) {}
    Sip& add(const void* d, size_t n) {
        const uint8_t* p = static_cast<const uint8_t*>(d);
        len_ += n;
        while (have_ > 0 && have_ < 8 && n > 0) { buf_[have_++] = *p++; --n; if (have_ == 8) { block(load(buf_)); have_ = 0; } }
        for (; n >= 8; n -= 8, p += 8) block(load(p));
        while (n > 0) { buf_[have_++] = *p++; --n; }
        return *this;
    }
    Tag done() {
        uint64_t last = len_ << 56;
        for (size_t i = 0; i < have_; ++i) last |= uint64_t(buf_[i]) << (8 * i);
        block(last);
        Tag t;
        v2_ ^= 0xee; round(); round(); round(); round();
        t[0] = v0_ ^ v1_ ^ v2_ ^ v3_;
        v1_ ^= 0xdd; round(); round(); round(); round();
        t[1] = v0_ ^ v1_ ^ v2_ ^ v3_;
        return t;
    }

private:
    static uint64_t load(const uint8_t* p) { uint64_t v = 0; for (int i = 0; i < 8; ++i) v |= uint64_t(p[i]) << (8 * i); return v; }
    static uint64_t rotl(uint64_t x, int b) { return (x << b) | (x >> (64 - b)); }
    void round() {
        v0_ += v1_; v1_ = rotl(v1_, 13); v1_ ^= v0_; v0_ = rotl(v0_, 32);
        v2_ += v3_; v3_ = rotl(v3_, 16); v3_ ^= v2_;
        v0_ += v3_; v3_ = rotl(v3_, 21); v3_ ^= v0_;
        v2_ += v1_; v1_ = rotl(v1_, 17); v1_ ^= v2_; v2_ = rotl(v2_, 32);
    }
    void block(uint64_t m) { v3_ ^= m; round(); round(); v0_ ^= m; }
    uint64_t v0_, v1_, v2_, v3_, len_ = 0;
    uint8_t buf_[8] = {};
    size_t have_ = 0;
};

// The number of this device as text: what its maker burnt in (the boards of the handhelds), else the number the system drew when it was installed. Empty: none can be read.
inline std::string device_number() {
    const auto text = [](const char* path) { std::ifstream f(path, std::ios::binary); std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()); while (!s.empty() && (s.back() == '\0' || s.back() == '\n' || s.back() == ' ')) s.pop_back(); return s.size() <= 4096 ? s : std::string(); };
    const auto real = [](const std::string& s) { return s.size() >= 8 && s.find_first_not_of(s.substr(0, 1)) != std::string::npos; };   // (a row of noughts is no number)
#if defined(__linux__)
    for (const char* p : {"/sys/firmware/devicetree/base/serial-number", "/etc/machine-id", "/var/lib/dbus/machine-id"}) { const std::string s = text(p); if (real(s)) return std::string(p) + "=" + s; }
#elif defined(__APPLE__)
    (void)text; (void)real;
    uuid_t id;
    const timespec wait = {1, 0};
    if (gethostuuid(id, &wait) == 0) return "host=" + std::string(reinterpret_cast<const char*>(id), sizeof id);
#else
    (void)text; (void)real;
#endif
    return std::string();
}
// The linker's own number of this build of the program (a note in the file that is mapped anyway). Empty: the build has none, and there is no store.
inline std::string program_build() {
    std::string out;
#if defined(__linux__)
    dl_iterate_phdr([](dl_phdr_info* in, size_t, void* to) -> int {   // the first object is the program itself
        for (int i = 0; i < in->dlpi_phnum; ++i) {
            const auto& ph = in->dlpi_phdr[i];
            if (ph.p_type != PT_NOTE) continue;
            const uint8_t* p = reinterpret_cast<const uint8_t*>(in->dlpi_addr + ph.p_vaddr);
            for (size_t at = 0; at + 12 <= ph.p_memsz;) {
                uint32_t h[3];
                std::memcpy(h, p + at, 12);
                const size_t name = at + 12, desc = name + ((size_t(h[0]) + 3) & ~size_t(3)), next = desc + ((size_t(h[1]) + 3) & ~size_t(3));
                if (next > ph.p_memsz || next <= at) break;
                if (h[2] == 3 && h[0] == 4 && std::memcmp(p + name, "GNU", 4) == 0 && h[1] >= 8) { static_cast<std::string*>(to)->assign(reinterpret_cast<const char*>(p + desc), h[1]); return 1; }
                at = next;
            }
        }
        return 1;
    }, &out);
#elif defined(__APPLE__)
    if (const auto* mh = reinterpret_cast<const mach_header_64*>(_dyld_get_image_header(0)); mh && mh->magic == MH_MAGIC_64) {
        const uint8_t* p = reinterpret_cast<const uint8_t*>(mh + 1);
        for (uint32_t i = 0; i < mh->ncmds; ++i) { const auto* lc = reinterpret_cast<const load_command*>(p); if (lc->cmd == LC_UUID) { out.assign(reinterpret_cast<const char*>(reinterpret_cast<const uuid_command*>(lc)->uuid), 16); break; } p += lc->cmdsize; }
    }
#endif
    return out;
}

class CartStore : public ember::console::CartImageStore, private ember::display::ProgramCache {
public:
    static constexpr uint64_t kCap = 32ull << 20;        // of all images together (Cairnlight's, the largest, is two)
    static constexpr uint64_t kMost = 16ull << 20;       // of one
    static constexpr uint64_t kLeastFree = 64ull << 20;  // what stays free beside an image
    struct Stats { int taken = 0, refused = 0, made = 0; };
    using ember::display::ProgramCache::set_cap;         // (tests use a small one)
    std::function<uint64_t(const std::string&)> room = free_room;   // (tests: a card that is nearly full)
    // `dir`: the folder (made when the first image is stored). `device`, `build`: device_number() and program_build(); tests give their own. False: no store.
    bool open(const std::string& dir, const std::string& device, const std::string& build) {
        if (dir.empty() || device.empty() || build.empty()) return false;
        set_dir(dir);
        set_cap(kCap);
        prefix_ = "ci_";
        device_ = device; build_ = build;
        mark_ = ember::console::sha256_hex(reinterpret_cast<const uint8_t*>(build.data()), build.size()).substr(0, 8);
        swept_ = false;
        return true;
    }
    Stats stats() const { std::lock_guard<std::mutex> g(mu_); return stats_; }

    // Every image of ours goes, one by one, by name (key.bin stays).
    void clear() {
        std::lock_guard<std::mutex> g(mu_);
        forget(false);
    }

    bool get(const std::string& src, const std::string& switches, std::vector<uint8_t>& out) override {
        std::lock_guard<std::mutex> g(mu_);
        if (!make_key(false)) return false;
        const Sip::Tag name = name_tag(src, switches);
        const std::string path = dir() + "/" + file_name(name);
        bool there = false, ok = false;
        {
            Reader r(path, kMost + sizeof(Front));
            there = r.open();
            Front h;
            ok = there && r.size > sizeof h && r.read(&h, sizeof h) && std::memcmp(h.magic, kMagic, 8) == 0 && h.name == name && h.len == r.size - sizeof h;
            if (ok) { out.resize(size_t(h.len)); ok = r.read(out.data(), out.size()); }
            if (ok) { const Sip::Tag t = seal(h, out); ok = ((t[0] ^ h.seal[0]) | (t[1] ^ h.seal[1])) == 0; }
        }
        if (ok) { ++stats_.taken; return true; }
        out.clear();
        if (there) { ++stats_.refused; std::error_code ec; std::filesystem::remove(path, ec); }   // (by its name; a link goes, never what it points to)
        return false;
    }
    void put(const std::string& src, const std::string& switches, std::vector<uint8_t>&& bytes) override {
        std::lock_guard<std::mutex> g(mu_);
        if (bytes.empty() || bytes.size() > kMost || !enabled()) return;
        if (!swept_) { swept_ = true; forget(true); }
        if (room(dir()) < kLeastFree + bytes.size() || !make_key(true)) return;
        if (write(name_tag(src, switches), bytes)) ++stats_.made;
    }

private:
    static constexpr char kMagic[9] = "EMCI0001";
    struct Front { char magic[8]; Sip::Tag name; uint64_t len; Sip::Tag seal; };
    std::string file_name(const Sip::Tag& t) const { char b[64]; std::snprintf(b, sizeof b, "ci_%s_%016llx%016llx.bin", mark_.c_str(), (unsigned long long)t[0], (unsigned long long)t[1]); return b; }
    // A name file_name makes, or the side name of one: "ci_", the build's mark of 8 digits and "_" (the first builds had none), 32 digits, ".bin", ".tmp".
    static bool is_image_name(const std::string& n, std::string* mark) {
        const auto digits = [&](size_t at, size_t count) { if (at + count > n.size()) return false; for (size_t i = at; i < at + count; ++i) if (!((n[i] >= '0' && n[i] <= '9') || (n[i] >= 'a' && n[i] <= 'f'))) return false; return true; };
        size_t at = 3;
        if (n.compare(0, 3, "ci_") != 0) return false;
        mark->clear();
        if (digits(at, 8) && n.size() > at + 8 && n[at + 8] == '_') { *mark = n.substr(at, 8); at += 9; }
        if (!digits(at, 32)) return false;
        const std::string end = n.substr(at + 32);
        return end == ".bin" || end == ".bin.tmp";
    }
    void forget(bool others_only) const {   // the images of other builds, or all of them, one by one
        if (!enabled() || !dir_is_ours(false)) return;
        std::vector<std::string> names;
        std::error_code ec;
        for (std::filesystem::directory_iterator it(dir(), ec), end; !ec && it != end; it.increment(ec)) {
            const std::string n = it->path().filename().string();
            std::string mark;
            std::error_code e;
            if (is_image_name(n, &mark) && !(others_only && mark == mark_) && !std::filesystem::is_directory(it->symlink_status(e))) names.push_back(n);
        }
        for (const std::string& n : names) std::filesystem::remove(dir() + "/" + n, ec);
    }
    // What is free on the card the folder lies on, or will lie on. 0: nobody knows.
    static uint64_t free_room(const std::string& dir) {
        std::error_code ec;
        std::filesystem::path p = dir;
        while (!p.empty() && !std::filesystem::exists(p, ec) && p.parent_path() != p) p = p.parent_path();
        const std::filesystem::space_info s = std::filesystem::space(p.empty() ? std::filesystem::path(".") : p, ec);
        return ec ? 0 : uint64_t(s.available);
    }
    Sip::Tag name_tag(const std::string& src, const std::string& switches) const {
        const uint64_t n[2] = {src.size(), switches.size()};
        return Sip(key_).add("name", 4).add(n, sizeof n).add(src.data(), src.size()).add(switches.data(), switches.size()).done();
    }
    Sip::Tag seal(const Front& h, const std::vector<uint8_t>& b) const { return Sip(key_).add("seal", 4).add(&h, offsetof(Front, seal)).add(b.data(), b.size()).done(); }
    // key.bin: 32 random bytes, drawn when the first image is stored; with the device's number and the program's build they are the key
    bool make_key(bool draw) {
        if (have_key_) return true;
        if (!enabled()) return false;
        uint8_t raw[32];
        const std::string path = dir() + "/key.bin";
        bool ok = false;
        if (dir_is_ours(false)) { Reader r(path, sizeof raw); ok = r.open() && r.size == sizeof raw && r.read(raw, sizeof raw); }
        if (!ok) {
            if (!draw || !random_bytes(raw, sizeof raw)) return false;
            std::error_code ec;
            std::filesystem::create_directories(dir(), ec);
            if (!dir_is_ours(true)) return false;
            Writer w(path);
            if (!w.open() || !w.write(raw, sizeof raw) || !w.close()) { w.abandon(); std::filesystem::remove(path, ec); return false; }
        }
        std::string all = "ember cart image key 1";
        all.push_back('\0'); all.append(reinterpret_cast<const char*>(raw), sizeof raw);
        for (const std::string* s : {&device_, &build_}) { const uint64_t n = s->size(); all.append(reinterpret_cast<const char*>(&n), sizeof n); all += *s; }
        const std::string hex = ember::console::sha256_hex(reinterpret_cast<const uint8_t*>(all.data()), all.size());
        if (hex.size() != 64) return false;
        for (int k = 0; k < 2; ++k) { key_[size_t(k)] = 0; for (int i = 0; i < 16; ++i) { const char c = hex[size_t(k * 16 + i)]; key_[size_t(k)] = key_[size_t(k)] << 4 | uint64_t(c <= '9' ? c - '0' : (c | 32) - 'a' + 10); } }
        have_key_ = true;
        return true;
    }
    static bool random_bytes(uint8_t* p, size_t n) {
#if defined(__linux__)
        return ::getrandom(p, n, 0) == ssize_t(n);
#elif defined(__APPLE__)
        arc4random_buf(p, n);
        return true;
#else
        (void)p; (void)n;
        return false;
#endif
    }
    bool write(const Sip::Tag& name, const std::vector<uint8_t>& b) const {
        std::error_code ec;
        if (!dir_is_ours(true)) return false;
        Front h;
        std::memset(&h, 0, sizeof h);
        std::memcpy(h.magic, kMagic, 8);
        h.name = name; h.len = b.size();
        h.seal = seal(h, b);
        const std::string fin = dir() + "/" + file_name(name), tmp = fin + ".tmp";
        Writer w(tmp);
        if (!w.open()) return false;
        bool ok = w.write(&h, sizeof h) && w.write(b.data(), b.size()) && w.close();
        if (ok) { std::filesystem::rename(tmp, fin, ec); ok = !ec; }
        if (!ok) { w.abandon(); std::filesystem::remove(tmp, ec); return false; }
        trim(file_name(name));
        return true;
    }
    std::string device_, build_, mark_;
    bool swept_ = false;
    Sip::Key key_{};
    bool have_key_ = false;
    Stats stats_;
    mutable std::mutex mu_;   // (an image is written beside the game: the next cart may be asked for meanwhile)
};

}  // namespace ember::pocket
