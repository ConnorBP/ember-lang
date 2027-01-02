// cart_image_test.cpp - a cart that is started from its image (console/core/cart_image.hpp, console/native/cart_store.hpp) is the cart its text makes.
//
//   * Every bundled cart and every file named on the command line: compiled from its text and read from its image it gives the same messages, the same lowered program (the digest of its
//     printed form), the same machine code of both emitters at levels 0 and 2, the same numbers for the ticks it runs (units, picture, sound); and the image written from the image is the same to
//     the byte. Two processes write the same bytes too (no address of this one is in them): the test starts itself again and compares.
//   * A hot swap onto a module that came from an image keeps what a hot swap keeps.
//   * The store: a file with any byte changed, cut short, made longer, of another device, another build, another text or other switches, a link, a folder in its place, a file with a right plain
//     checksum but made without the key: none of them is used, the cart is compiled from its text, and the bad file is gone. The control: the untouched file is used.
//   * What the store keeps: a build takes the files of other builds away and nothing else, a new file is never the first to go because the clock stands before the dates of the old ones (the
//     shader programs too), and on a card with less than 64 MB free nothing is stored.
//   * The reader alone, without the key's protection, on thousands of damaged images: it refuses or reads, it never reads outside the bytes and never ends the program (run with a sanitizer, too).
#include "cart_image.hpp"
#include "cart_store.hpp"
#include "ember_console.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <vector>
#if defined(__linux__) || defined(__APPLE__)
#include <unistd.h>
#endif

namespace con = ember::console;
namespace dbg = ember::console::debug;
namespace fs = std::filesystem;
using ember::pocket::CartStore;
using ember::pocket::Sip;

static int g_fail = 0, g_pass = 0;
static void check(bool c, const std::string& m) {
    if (c) { ++g_pass; return; }
    ++g_fail;
    std::fprintf(stderr, "FAIL: %s\n", m.c_str());
}
// A store in memory: it gives what it was handed and keeps what it is given.
struct Mem : con::CartImageStore {
    std::vector<uint8_t> give, kept;
    bool has = false;
    int asked = 0, stored = 0;
    std::mutex mu;   // (after a hot swap the image of the cart before may still be on its way)
    bool get(const std::string&, const std::string&, std::vector<uint8_t>& out) override { std::lock_guard<std::mutex> g(mu); ++asked; if (!has) return false; out = give; return true; }
    void put(const std::string&, const std::string&, std::vector<uint8_t>&& b) override { std::lock_guard<std::mutex> g(mu); ++stored; kept = std::move(b); }
};
static int load(const std::string& src, int flags = 1) {
    char* buf = ec_src_buffer(int(src.size()));
    if (!buf) return -99;
    std::memcpy(buf, src.data(), src.size());
    return ec_load(int(src.size()), flags);
}
struct Seen { int rc = 0; bool image = false; std::string diag, ir, x0, x2, a0, a2, run; };
static std::string differs(const Seen& a, const Seen& b) {
    if (a.rc != b.rc) return "result " + std::to_string(a.rc) + " | " + std::to_string(b.rc);
    if (a.diag != b.diag) return "messages";
    if (a.ir != b.ir) return "lowered program: " + a.ir + " | " + b.ir;
    if (a.x0 != b.x0) return "x64 level 0";
    if (a.x2 != b.x2) return "x64 level 2";
    if (a.a0 != b.a0) return "arm64 level 0";
    if (a.a2 != b.a2) return "arm64 level 2";
    if (a.run != b.run) return "run: " + a.run + " | " + b.run;
    return "";
}
static Seen look(const std::string& src, int ticks) {
    ec_set_backend(0); ec_set_codegen_level(2); ec_set_seed(7);
    std::memset(ec_saves(), 0, size_t(ec_save_count()) * 4);   // (no best score of the run before)
    for (int k = 0; k < 8; ++k) ec_blob_provide(k, 0, 0, 0);
    Seen s;
    s.rc = load(src);
    con::wait_cart_image();
    s.diag = std::string(ec_diag_ptr(), size_t(ec_diag_len()));
    if (s.rc < 0) return s;
    s.image = dbg::loaded_from_image();
    s.ir = dbg::lowered_digest();
    s.x0 = dbg::jit_emit_digest(1, "0"); s.x2 = dbg::jit_emit_digest(1, "2"); s.a0 = dbg::jit_emit_digest(2, "0"); s.a2 = dbg::jit_emit_digest(2, "2");
    int64_t units = 0, audio = 0;
    int rc = 0;
    for (int t = 0; t < ticks && rc == 0; ++t) { rc = ec_tick(t % 50 == 7 ? 16 : 0); units += ec_stat(1); audio += ec_audio_count(); }
    uint64_t h = 14695981039346656037ULL;
    const uint8_t* fb = reinterpret_cast<const uint8_t*>(ec_framebuffer());
    for (int i = 0; i < ec_width() * ec_height(); ++i) { h ^= fb[i]; h *= 1099511628211ULL; }
    for (int k = 0; k < ec_shader_count(); ++k) { const char* g = ec_shader_glsl(k); for (const char* p = g; p && *p; ++p) { h ^= uint8_t(*p); h *= 1099511628211ULL; } for (int w = 0; w < 10; ++w) { h ^= uint64_t(ec_shader_info(k, w)); h *= 1099511628211ULL; } }
    s.run = "rc " + std::to_string(rc) + " units " + std::to_string(units) + " audio " + std::to_string(audio) + " picture and shaders " + std::to_string(h) + " backend " + std::to_string(ec_stat(16)) + " level " + std::to_string(ec_stat(19)) + " shaders " + std::to_string(ec_shader_count()) + " globals " + std::to_string(dbg::mutable_global_count());
    return s;
}
static uint64_t fnv(const std::vector<uint8_t>& b) { uint64_t h = 14695981039346656037ULL; for (uint8_t c : b) { h ^= c; h *= 1099511628211ULL; } return h; }
static std::string read_text(const std::string& path) { std::ifstream f(path, std::ios::binary); return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()); }
static std::vector<uint8_t> read_file(const std::string& path) { const std::string s = read_text(path); return std::vector<uint8_t>(s.begin(), s.end()); }
static void write_file(const std::string& path, const std::vector<uint8_t>& b) { std::ofstream f(path, std::ios::binary | std::ios::trunc); f.write(reinterpret_cast<const char*>(b.data()), std::streamsize(b.size())); }

// the text with enough comment behind it that the loader thinks an image worth while (kImageLeastText)
static std::string filled(const std::string& src) { std::string s = src; if (!s.empty() && s.back() != '\n') s += '\n'; while (s.size() < 40000) s += "// so that the loader keeps an image of this cart\n"; return s; }

static uint64_t g_rng = 88172645463325252ULL;
static uint64_t rnd() { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17; return g_rng; }

static void carts(const std::vector<std::pair<std::string, std::string>>& all, int ticks, std::string* digests) {
    int from = 0, refused = 0;
    size_t text = 0, bytes = 0;
    for (const auto& c : all) {
        const std::string src = filled(c.second);
        Mem m;
        con::set_cart_image_store(&m);
        look(src, ticks);
        const int first = m.stored;
        const Seen a = look(src, ticks);   // (from the text again: what two runs of one cart have in common is what is compared)
        check(m.stored == 2 * first, c.first + ": a cart is stored at every start from its text");
        if (a.rc < 0) { check(m.stored == 0, c.first + ": a cart that does not load has no image"); con::set_cart_image_store(nullptr); continue; }
        if (m.stored == 0) { std::printf("no image of %s\n", c.first.c_str()); ++refused; con::set_cart_image_store(nullptr); continue; }
        check(!a.image, c.first + ": the first start is made from the text");
        const std::vector<uint8_t> image = m.kept;
        m.give = image; m.has = true;
        const Seen b = look(src, ticks);
        check(b.image, c.first + ": the second start is made from the image");
        check(differs(a, b).empty(), c.first + ": the cart from the image differs in " + differs(a, b));
        std::vector<uint8_t> again;
        std::string why;
        check(dbg::cart_image(&again, &why) && again == image, c.first + ": an image written from the image is the same " + why);
        ec_reset();
        const Seen r = look(src, ticks);   // and once more, after a reset of the module that is there
        check(differs(a, r).empty(), c.first + ": the second start from the image differs in " + differs(a, r));
        if (b.image) ++from;
        text += src.size(); bytes += image.size();
        char line[64];
        std::snprintf(line, sizeof line, " %zu %016llx\n", image.size(), (unsigned long long)fnv(image));
        *digests += c.first + line;
        con::set_cart_image_store(nullptr);
    }
    std::printf("%d carts started from their images (%zu bytes of text, %zu of images), %d without one\n", from, text, bytes, refused);
    check(refused == 0, "every cart that loads has an image");
}

static void hot_swap(const std::string& src0) {
    const std::string src = filled(src0), src2 = src + "// changed\n";
    Mem m;
    con::set_cart_image_store(&m);
    const auto run = [&](bool image, int64_t* out) {
        m.has = false;
        load(src);
        con::wait_cart_image();
        m.give = m.kept; m.has = image;
        load(src);
        check(dbg::loaded_from_image() == image, "the cart under a hot swap comes from where it should");
        for (int t = 0; t < 30; ++t) ec_tick(0);
        m.has = false;
        load(src2, 0);
        for (int t = 0; t < 3; ++t) ec_tick(0);
        dbg::read_global_i64("g_n", out);
        return std::string(ec_diag_ptr(), size_t(ec_diag_len())) + std::to_string(ec_stat(4)) + "," + std::to_string(ec_stat(5)) + "," + std::to_string(ec_stat(6));
    };
    int64_t a = 0, b = 0;
    const std::string x = run(false, &a), y = run(true, &b);
    check(x == y && a == b && a == 33, "a hot swap onto a cart from an image keeps the same: " + std::to_string(a) + ", " + std::to_string(b));
    con::set_cart_image_store(nullptr);
}

static void sip() {
    // the vectors of the reference program: key 00 .. 0f, text 00 01 02 ..
    Sip::Key k{0x0706050403020100ull, 0x0f0e0d0c0b0a0908ull};
    uint8_t text[64];
    for (int i = 0; i < 64; ++i) text[i] = uint8_t(i);
    const auto hex = [](const Sip::Tag& t) { std::string s; for (uint64_t v : t) for (int i = 0; i < 8; ++i) { char b[3]; std::snprintf(b, 3, "%02x", unsigned(v >> (8 * i)) & 255u); s += b; } return s; };
    check(hex(Sip(k).done()) == "a3817f04ba25a8e66df67214c7550293", "SipHash of nothing: " + hex(Sip(k).done()));
    check(hex(Sip(k).add(text, 1).done()) == "da87c1d86b99af44347659119b22fc45", "SipHash of one byte");
    check(hex(Sip(k).add(text, 8).done()) == "3b62a9ba6258f5610f83e264f31497b4", "SipHash of eight bytes");   // (these two from another program: openssl mac SIPHASH)
    check(hex(Sip(k).add(text, 17).done()) == "473d06e8738db89854c066c47ae47740", "SipHash of 17 bytes");
    for (size_t n : {size_t(0), size_t(5), size_t(8), size_t(17), size_t(63)})
        for (size_t cut = 0; cut <= n; ++cut) check(Sip(k).add(text, cut).add(text + cut, n - cut).done() == Sip(k).add(text, n).done(), "SipHash in two parts is the whole's");
}

static void store(const std::string& src0, const std::string& dir) {
    const std::string src = filled(src0), sub = dir + "/cart_images";
    const std::string device = "test device 1", build(20, 'b');
    Seen plain = look(src, 20);
    const auto start = [&](const std::string& dev, const std::string& bld, const std::string& text, CartStore::Stats* st) {
        CartStore s;
        check(s.open(sub, dev, bld), "the store opens");
        con::set_cart_image_store(&s);
        Seen x = look(text, 20);
        con::set_cart_image_store(nullptr);
        *st = s.stats();
        return x;
    };
    const auto file = [&] { std::string f; for (const auto& e : fs::directory_iterator(sub)) if (e.path().filename().string().rfind("ci_", 0) == 0) f = e.path().string(); return f; };
    const auto files = [&] { int n = 0; for (const auto& e : fs::directory_iterator(sub)) n += e.path().filename().string().rfind("ci_", 0) == 0; return n; };
    CartStore::Stats st;
    Seen x = start(device, build, src, &st);
    check(!x.image && st.made == 1 && st.taken == 0 && files() == 1, "the first start stores one image");
    x = start(device, build, src, &st);
    check(x.image && st.taken == 1 && st.refused == 0 && st.made == 0 && differs(plain, x).empty(), "control: the untouched image is used, and the cart is the same");
    const std::string name = file();
    const std::vector<uint8_t> good = read_file(name);
    const auto tried = [&](const std::string& what, const std::vector<uint8_t>& bytes) {
        write_file(name, bytes);
        Seen y = start(device, build, src, &st);
        check(!y.image && st.taken == 0 && differs(plain, y).empty(), what + ": not used, and the cart is compiled from its text");
        check(st.made == 1 && read_file(name) == good, what + ": a good image took its place");
    };
    for (size_t at : {size_t(0), size_t(7), size_t(8), size_t(20), size_t(24), size_t(33), size_t(47), size_t(48), size_t(60), good.size() / 2, good.size() - 1})
        for (int bit : {0, 7}) { std::vector<uint8_t> b = good; b[at] ^= uint8_t(1 << bit); tried("byte " + std::to_string(at) + ", bit " + std::to_string(bit) + " changed", b); }
    for (int k = 0; k < 12; ++k) { std::vector<uint8_t> b = good; for (int n = 0; n < 1 + k; ++n) b[size_t(rnd() % b.size())] ^= uint8_t(1 + rnd() % 255); tried("some bytes changed", b); }
    for (size_t n : {size_t(0), size_t(1), size_t(47), size_t(48), size_t(49), good.size() - 1}) tried("cut to " + std::to_string(n), std::vector<uint8_t>(good.begin(), good.begin() + std::ptrdiff_t(n)));
    { std::vector<uint8_t> b = good; b.push_back(0); tried("a byte longer", b); }
    { std::vector<uint8_t> b(good.size(), 0); tried("noughts (a battery that died while it was written)", b); }
    {   // made by somebody who knows everything but the key: another image under this name, with the seal another key gives
        CartStore other;
        fs::create_directories(dir + "/other");
        check(other.open(dir + "/other", "another device", build), "the other device's store opens");
        con::set_cart_image_store(&other);
        load(src);
        con::set_cart_image_store(nullptr);
        std::string theirs;
        for (const auto& e : fs::directory_iterator(dir + "/other")) if (e.path().filename().string().rfind("ci_", 0) == 0) theirs = e.path().string();
        std::vector<uint8_t> b = read_file(theirs);
        tried("another device's file under this name", b);
        std::copy(good.begin() + 8, good.begin() + 24, b.begin() + 8);   // ... with this file's name inside
        tried("another device's file with this one's name written into it", b);
    }
    // the same folder, key.bin and all, in another device, and with another build of the program
    x = start("test device 2", build, src, &st);
    check(!x.image && st.taken == 0 && differs(plain, x).empty(), "the whole folder in another device: not used");
    x = start(device, std::string(20, 'c'), src, &st);
    check(!x.image && st.taken == 0 && differs(plain, x).empty(), "the whole folder with another build of the program: not used");
    check(fs::exists(sub) && files() == 1, "and it took the images of the build before away");
    x = start(device, build, src, &st);
    check(!x.image && st.made == 1, "the first build again: compiled, and stored");
    start("test device 2", build, src, &st);
    x = start(device, build, src, &st);
    check(x.image, "control: what the first device stored is still good for it after the second one's start");
    // another text, if only by a letter of a comment
    std::string t2 = src; t2.back() = ' ';
    x = start(device, build, t2, &st);
    check(!x.image && st.taken == 0, "another text: not used");
#if defined(__linux__) || defined(__APPLE__)
    {   // a link in its place is not followed
        write_file(dir + "/elsewhere.bin", good);
        fs::remove(name);
        check(symlink((dir + "/elsewhere.bin").c_str(), name.c_str()) == 0, "a link is made");
        x = start(device, build, src, &st);
        check(!x.image && st.taken == 0 && read_file(dir + "/elsewhere.bin") == good, "a link in the place of the file: not followed, what it points to stays");
        fs::remove(name);
        fs::create_directory(name);
        x = start(device, build, src, &st);
        check(!x.image && differs(plain, x).empty(), "a folder in the place of the file: not used");
        fs::remove(name);
    }
#endif
    {   // key.bin lost or damaged: a new key is drawn, the old images are not used
        start(device, build, src, &st);
        const std::vector<uint8_t> key = read_file(sub + "/key.bin");
        check(key.size() == 32, "key.bin holds 32 bytes");
        std::vector<uint8_t> k2 = key; k2[5] ^= 1;
        write_file(sub + "/key.bin", k2);
        x = start(device, build, src, &st);
        check(!x.image && st.taken == 0, "another key.bin: not used");
        write_file(sub + "/key.bin", std::vector<uint8_t>(key.begin(), key.begin() + 9));
        x = start(device, build, src, &st);
        check(!x.image && st.made == 1 && read_file(sub + "/key.bin").size() == 32, "a cut key.bin: a new one is drawn");
        x = start(device, build, src, &st);
        check(x.image, "control: and its image is used");
    }
    {   // after a crash the program forgets them all
        CartStore s;
        check(s.open(sub, device, build) && files() >= 1, "there are images to forget");
        s.clear();
        check(files() == 0 && fs::exists(sub + "/key.bin"), "clear() takes the images and leaves the key");
    }
    {   // no number of the device, no build: no store
        CartStore s;
        check(!s.open(sub, "", build) && !s.open(sub, device, "") && !s.open("", device, build), "without the device's number, the build or a folder there is no store");
    }
}

// What the store keeps and what it takes away. The bytes are any bytes here: only the files matter.
static void keeping(const std::string& dir) {
    const std::string sub = dir + "/keeping", device = "test device 1", old_build(20, 'b'), build(20, 'c');
    const auto text = [](int k) { return "game " + std::to_string(k); };
    const auto put = [&](CartStore& s, int k, size_t n) { s.put(text(k), "", std::vector<uint8_t>(n, uint8_t(k))); };
    const auto found = [&](CartStore& s, int from, int to) { int n = 0; for (int k = from; k < to; ++k) { std::vector<uint8_t> b; n += s.get(text(k), "", b); } return n; };
    const auto names = [&](const std::string& head) { std::vector<std::string> v; for (const auto& e : fs::directory_iterator(sub)) { const std::string n = e.path().filename().string(); if (n.rfind(head, 0) == 0) v.push_back(n); } return v; };
    const auto years_ahead = [&] { for (const std::string& n : names("")) fs::last_write_time(sub + "/" + n, fs::file_time_type::clock::now() + std::chrono::hours(24 * 365 * 3)); };   // the clock stands before every date here
    const size_t size = 100 * 1000;
    {   // ten games of the build before, then an update while the clock is behind
        CartStore s;
        check(s.open(sub, device, old_build), "the store of the old build opens");
        for (int k = 0; k < 10; ++k) put(s, k, size);
        check(s.stats().made == 10 && found(s, 0, 10) == 10, "control: the old build finds its ten images");
    }
    const std::string digits = "0123456789abcdef0123456789abcdef";
    const std::vector<std::string> old_form = {"ci_" + digits + ".bin", "ci_" + digits + ".bin.tmp", "ci_01234567_" + digits + ".bin.tmp"};
    std::vector<std::string> not_ours = {"ci_notes.txt", "ci_" + digits + ".bin.old", "ci_" + digits + "0.bin", "ci_0123456_" + digits + ".bin", "ci_01234567-" + digits + ".bin", "my_ci_" + digits + ".bin", "sp_" + digits + ".bin"};
    if (const std::string upper = "CI_" + digits + ".bin"; true) {   // a name in capitals is another file, but not where the disk takes both for one (macOS, Windows)
        write_file(sub + "/case_probe", {1});
        if (!fs::exists(sub + "/CASE_PROBE")) not_ours.push_back(upper);
        fs::remove(sub + "/case_probe");
    }
    for (const auto& l : {old_form, not_ours}) for (const std::string& n : l) write_file(sub + "/" + n, {1, 2, 3});
    const std::string folder = "ci_76543210_" + digits + ".bin";
    fs::create_directory(sub + "/" + folder);
    years_ahead();
    {
        CartStore s;
        check(s.open(sub, device, build), "the store of the new build opens");
        s.set_cap(1300 * 1000);   // room for the ten of one build, not for those of two
        check(found(s, 0, 10) == 0 && names("ci_").size() > 15, "the new build finds none, and looking takes nothing away");
        put(s, 0, size);
        bool gone = true, stay = fs::is_directory(sub + "/" + folder);
        for (const std::string& n : old_form) gone = gone && !fs::exists(sub + "/" + n);
        for (const std::string& n : not_ours) stay = stay && fs::exists(sub + "/" + n);
        check(gone && found(s, 0, 1) == 1, "its first image takes the files of the builds before away, also those without a mark");
        check(stay && fs::exists(sub + "/key.bin"), "and nothing else: names we do not make, a folder and the key stay");
        for (int k = 1; k < 10; ++k) put(s, k, size);
    }
    {
        CartStore s;
        s.open(sub, device, build);
        check(found(s, 0, 10) == 10, "the next start finds all ten");
    }
    years_ahead();
    {   // the same build, more games than the cap has room for, the clock behind: the oldest go, never the newest
        CartStore s;
        s.open(sub, device, build);
        s.set_cap(1300 * 1000);
        for (int k = 10; k < 16; ++k) put(s, k, size);
        check(found(s, 10, 16) == 6, "six more with the clock before all dates: each of the six stays (" + std::to_string(found(s, 10, 16)) + ")");
        const int old_ones = found(s, 0, 10);
        check(old_ones >= 4 && old_ones < 10, "and old ones went for them (" + std::to_string(old_ones) + " are left)");
    }
    {   // the card is nearly full: the saves come first
        CartStore s;
        s.open(sub, device, build);
        uint64_t left = (64ull << 20) + size - 1;
        s.room = [&](const std::string&) { return left; };
        put(s, 20, size);
        check(s.stats().made == 0 && found(s, 20, 21) == 0, "no image is stored when less than 64 MB would stay free");
        check(found(s, 10, 16) == 6, "what is stored is read all the same");
        ++left;
        put(s, 20, size);
        check(s.stats().made == 1 && found(s, 20, 21) == 1, "control: with a byte more it is");
        left = 0;
        put(s, 21, 1);
        check(s.stats().made == 1, "nor when nobody knows how much is free");
        CartStore t;
        t.open(dir + "/never/made", device, build);
        t.room = s.room;
        t.put("a", "", {1});
        check(!fs::exists(dir + "/never"), "and then no folder is made either");
        CartStore real;
        check(real.room(dir + "/never/made") > 0, "the room is that of the card the folder will lie on");
        check(real.room("no_such_folder_here") > 0, "also for a folder named from here");
    }
    {   // the shader programs are kept by the same rules (their names have no build: a program's text and the driver make them)
        ember::display::ProgramCache pc;
        pc.set_dir(dir + "/programs");
        const auto key = [](int k) { return ember::display::ProgramCache::KeyBuilder().add("text " + std::to_string(k)).done(); };
        const std::vector<uint8_t> code(1000, 7);
        for (int k = 0; k < 10; ++k) pc.store(key(k), "driver", 1, code.data(), code.size());
        for (const auto& e : fs::directory_iterator(dir + "/programs")) fs::last_write_time(e.path(), fs::file_time_type::clock::now() + std::chrono::hours(24 * 365 * 3));
        pc.set_cap(11 * 1000);
        for (int k = 10; k < 15; ++k) pc.store(key(k), "driver", 1, code.data(), code.size());
        int have = 0;
        for (int k = 10; k < 15; ++k) { uint32_t f = 0; std::vector<uint8_t> b; have += pc.load(key(k), "driver", f, b); }
        check(have == 5, "five shader programs stored with the clock before all dates: each stays (" + std::to_string(have) + ")");
    }
}

// The reader alone: the image is changed and handed over as if the store had vouched for it. What comes out may be refused or read; the module is not run.
static void hostile_reader(const std::string& src0, int rounds) {
    const std::string src = filled(src0);
    Mem m;
    con::set_cart_image_store(&m);
    load(src);
    con::wait_cart_image();
    const std::vector<uint8_t> good = m.kept;
    check(dbg::image_readable(src, good), "control: the image as it is can be read");
    int read = 0;
    for (int k = 0; k < rounds; ++k) {
        std::vector<uint8_t> b = good;
        const int how = int(rnd() % 6);
        if (how == 0) b.resize(size_t(rnd() % b.size()));
        else if (how == 1) { const size_t a = size_t(rnd() % b.size()), n = std::min<size_t>(size_t(1 + rnd() % 64), b.size() - a); b.erase(b.begin() + std::ptrdiff_t(a), b.begin() + std::ptrdiff_t(a + n)); }
        else if (how == 2) { const size_t a = size_t(rnd() % b.size()); std::vector<uint8_t> in(size_t(1 + rnd() % 32)); for (uint8_t& c : in) c = uint8_t(rnd() % 3 == 0 ? 255 : rnd()); b.insert(b.begin() + std::ptrdiff_t(a), in.begin(), in.end()); }
        else for (int n = 0, e = 1 + int(rnd() % 4); n < e; ++n) { uint8_t& c = b[size_t(rnd() % b.size())]; c = how == 3 ? uint8_t(rnd()) : uint8_t(c ^ (1 << (rnd() % 8))); }
        ec_set_backend(k % 2 ? 1 : 0);
        read += dbg::image_readable(src, b);   // (nothing of a changed image is run: what keeps it from being run is the key, not the reader)
    }
    ec_set_backend(0);
    con::set_cart_image_store(nullptr);
    std::printf("%d changed images: %d refused by the reader or its checks, %d read\n", rounds, rounds - read, read);
    check(read < rounds, "the reader refuses some");
}

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    std::string self = argv[0], out;
    int ticks = 60, rounds = 3000;
    bool again = false, only_carts = false, bundle = true;
    std::vector<std::pair<std::string, std::string>> all;
    std::vector<std::string> pass;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--digests" && i + 1 < argc) { out = argv[++i]; again = true; continue; }
        pass.push_back(a);
        if (a == "--ticks" && i + 1 < argc) { ticks = std::atoi(argv[++i]); pass.push_back(argv[i]); }
        else if (a == "--rounds" && i + 1 < argc) { rounds = std::atoi(argv[++i]); pass.push_back(argv[i]); }
        else if (a == "--only-carts") only_carts = true;
        else if (a == "--no-bundle") bundle = false;
        else all.push_back({a, read_text(a)});
    }
    for (int k = 0; bundle && k < ec_cart_count(); ++k) all.push_back({std::string(ec_cart_name_ptr(k), size_t(ec_cart_name_len(k))), std::string(ec_cart_src_ptr(k), size_t(ec_cart_src_len(k)))});
    if (again) {   // the second process: only the bytes it writes
        std::string d;
        for (const auto& c : all) { Mem m; con::set_cart_image_store(&m); load(filled(c.second)); con::wait_cart_image(); if (m.stored) { char line[64]; std::snprintf(line, sizeof line, " %zu %016llx\n", m.kept.size(), (unsigned long long)fnv(m.kept)); d += c.first + line; } con::set_cart_image_store(nullptr); }
        write_file(out, std::vector<uint8_t>(d.begin(), d.end()));
        return 0;
    }
    char tmpl[] = "/tmp/cart_image_test.XXXXXX";
    const char* env = std::getenv("TMPDIR");
    std::string t = env && *env ? std::string(env) + "/cart_image_test.XXXXXX" : tmpl;
    if (!mkdtemp(&t[0])) { std::fprintf(stderr, "no folder for the test\n"); return 2; }
    std::string digests;
    carts(all, ticks, &digests);
    {
        std::string cmd = "'" + self + "' --digests '" + t + "/digests.txt'";
        for (const std::string& a : pass) cmd += " '" + a + "'";
        const int rc = std::system(cmd.c_str());
        const int code = rc > 255 ? rc >> 8 : rc;
        if (code == 126 || code == 127 || (code == 255 && !std::filesystem::exists(t + "/digests.txt"))) std::printf("the second process is skipped: this program cannot start itself here (an emulator)\n");   // 126, 127: the shell could not; 255: qemu-aarch64 found no loader for it, nothing was written
        else check(rc == 0 && read_text(t + "/digests.txt") == digests, "another process writes the same images");
    }
    if (!only_carts) {
        const std::string small = "struct Dot { x: i64; y: f32; name: i64; }\nglobal g_n: i64 = 0; global g_list: i64[..]; global g_dots: Dot[9]; global g_words: i64[5] = [3, 1, 4, 1, 5]; const K: i64 = 7;\n"
            "fn twice(f: fn(i64) -> i64, v: i64) -> i64 { return f(f(v)); }\nfn up(v: i64) -> i64 { return v + K; }\nfn safe(v: i64) -> i64 { try { if (v % 3 == 0) { throw v; } return v; } catch (e) { return 0 - e; } }\n"
            "@shader\nfn sky(x: f32, y: f32) -> i64 { let q: i64 = x as i64 + g_n; return lit(1 + q % 9, 60); }\n"
            "@on_tick\nfn tick() { cls(0); g_n += 1; push(g_list, g_n); g_dots[g_n % 9].x = twice(&up, g_n) + safe(g_n) + g_words[g_n % 5]; shade(sky); color(3); cursor(2, 2); text(\"N\"); rect(g_dots[g_n % 9].x % 100, 20, 9, 9); }\n";
        std::printf("the small cart: %s\n", load(small) < 0 ? ec_diag_ptr() : "loads");
        carts({{"the small cart", small}}, 60, &digests);
        hot_swap(small);
        sip();
        store(small, t);
        keeping(t);
        hostile_reader(small, rounds);
        int big = 0;
        for (const auto& c : all) if (c.second.size() > 100000 && c.second.size() < 400000 && big < 2) { ++big; hostile_reader(c.second, rounds / 20); }
    }
    for (fs::recursive_directory_iterator it(t, fs::directory_options::none), end; it != end; ++it) if (!it->is_directory()) { std::error_code ec; fs::remove(it->path(), ec); }
    std::printf("cart_image_test: %s (%d checks, %d failed)\n", g_fail ? "FAIL" : "PASS", g_pass + g_fail, g_fail);
    return g_fail ? 1 : 0;
}
