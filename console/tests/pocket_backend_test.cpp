// pocket_backend_test - which backend runs a cart (console/native/pocket_backend.hpp, docs/planning/plan_CONSOLE_JIT.md D1(b)),
// the Market install order the trust rule depends on, and the packaged ANS13 scripts/ layout. SDL-free; runs under QEMU too.
#include "pocket_backend.hpp"
#include "pocket_host.hpp"
#include "pocket_jit_guard.hpp"
#include "market_client.hpp"
#include "blob_store.hpp"
#include "console_blob.hpp"
#include "ember_console.hpp"
#include "console_market.hpp"
#include "ed25519_ember.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <fcntl.h>
#include <string>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

using namespace ember::pocket;
namespace fs = std::filesystem;

static int g_fail = 0, g_checks = 0;
static void check(bool ok, const std::string& what) {
    ++g_checks;
    if (!ok) { ++g_fail; std::printf("FAIL %s\n", what.c_str()); }
}

// The status bar's worker test (console/tests/pocket_status_tests.hpp, which expects these four names from its includer).
static void report(const std::string& what, const std::string& got, const std::string& want) { check(false, what + ": got " + got + ", expected " + want); }
static void check_true(const std::string& what, bool ok) { check(ok, what); }
static void check_int(const std::string& what, long long got, long long want) { check(got == want, what + ": got " + std::to_string(got) + ", expected " + std::to_string(want)); }
#if defined(__unix__)
#include "pocket_status_tests.hpp"
#endif

// A temp dir whose files are removed one by one (no recursive delete), then the directories deepest first.
struct Tmp {
    std::string root;
    std::vector<std::string> files, dirs;
    Tmp() {
        const char* base = std::getenv("TMPDIR");
        std::string tmpl = std::string(base && *base ? base : "/tmp") + "/pocket_backend_test.XXXXXX";
        std::vector<char> buf(tmpl.begin(), tmpl.end());
        buf.push_back(0);
        if (!mkdtemp(buf.data())) { std::printf("FAIL mkdtemp\n"); std::exit(2); }
        root = buf.data();
        dirs.push_back(root);
    }
    std::string mkdir(const std::string& rel) {
        const std::string p = root + "/" + rel;
        ::mkdir(p.c_str(), 0755);
        dirs.push_back(p);
        return p;
    }
    std::string put(const std::string& rel, const std::string& text) {
        const std::string p = root + "/" + rel;
        std::ofstream f(p, std::ios::binary | std::ios::trunc);
        f << text;
        files.push_back(p);
        return p;
    }
    ~Tmp() {
        for (const std::string& f : files) std::remove(f.c_str());
        for (const char* ext : {".tmp"})
            for (const std::string& f : files) std::remove((f + ext).c_str());
        for (auto it = dirs.rbegin(); it != dirs.rend(); ++it) ::rmdir(it->c_str());
    }
};


// ---- signed installs: the test makes its own key (never a real one) and names it the test key of the console ----
namespace tk {
static ember::ed25519::PubKey g_pub{};
static ember::ed25519::PrivKey g_priv{};
static std::string hex(const uint8_t* d, size_t n) { static const char* h = "0123456789abcdef"; std::string o; for (size_t i = 0; i < n; ++i) { o.push_back(h[d[i] >> 4]); o.push_back(h[d[i] & 15]); } return o; }
static void init() {
    std::array<uint8_t, 32> seed{};
    for (size_t i = 0; i < seed.size(); ++i) seed[i] = uint8_t(7 * i + 3);
    ember::ed25519::keypair_from_seed(seed, g_pub, g_priv);
    ec_market_set_dev_pubkey(g_pub.data());
}
static std::string sign(const std::string& payload) {
    ember::ed25519::Sig sig{};
    if (!ember::ed25519::sign(reinterpret_cast<const uint8_t*>(payload.data()), payload.size(), g_pub, g_priv, sig)) return std::string(128, '0');
    return hex(sig.data(), 64);
}
static std::string quote(const std::string& s) { std::string o = "\""; for (char c : s) { if (c == '"' || c == '\\') o.push_back('\\'); o.push_back(c); } return o + "\""; }
struct Words { std::string title = "Game", author = "Ember Team", tag = "ARCADE", summary = "A summary", changelog = "First release", shell = "pocket"; };
// the proof and second signature of a release of `src`, as the Market would hand them over
static ember::linux_market::MarketProof proof_of(const std::string& slug, const std::string& ver, int vc, const std::string& src, const Words& w, std::string* meta_sig) {
    ember::linux_market::MarketProof p;
    p.sha256 = ember::console::sha256_hex(reinterpret_cast<const uint8_t*>(src.data()), src.size());
    p.pubkey = hex(g_pub.data(), 32);
    const std::string first = ember::console::market_canonical_payload(0, slug, ver, vc, 10000, p.sha256, "none");
    p.signature = sign(first);
    p.title = w.title; p.author = w.author; p.tag = w.tag; p.summary = w.summary; p.changelog = w.changelog; p.shell = w.shell;
    *meta_sig = sign("ember-market-meta-v1\n" + first + "title:" + quote(w.title) + "\nauthor:" + quote(w.author) + "\ntag:" + quote(w.tag) + "\nsummary:" + quote(w.summary) +
                     "\nchangelog:" + quote(w.changelog) + "\nshell:" + w.shell + "\n");
    return p;
}
}  // namespace tk
// An official install of `src` under `slug`, the record with its proof (fail_after as install_cart_files).
static bool signed_install(const std::string& dir, const std::string& slug, const std::vector<uint8_t>& src, const std::vector<uint8_t>& icon, const std::string& ver, int vc,
                           int fail_after = 0, const tk::Words& w = tk::Words()) {
    std::string ms;
    const ember::linux_market::MarketProof p = tk::proof_of(slug, ver, vc, std::string(src.begin(), src.end()), w, &ms);
    return ember::linux_market::install_cart_files(dir, slug, src, icon, ver, vc, true, fail_after, ms, &p);
}
static std::vector<uint8_t> bytes_of(const std::string& s) { return std::vector<uint8_t>(s.begin(), s.end()); }

static const char* kHelloSrc = "@on_tick\nfn tick() { cls(1); }\n";

static CartSource disk_cart(const std::string& dir, const std::string& name) {
    CartSource c;
    if (!find_scripts_dir_file(dir, name, c)) std::printf("FAIL cannot find %s in %s\n", name.c_str(), dir.c_str());
    return c;
}

// ---- a Market on loopback that answers as the test says (nothing leaves this machine) ----
#if defined(__unix__)
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <atomic>
#include <chrono>
#include <thread>

struct FakeMarket {
    int lfd = -1, port = 0;
    bool stall_icons = false;
    std::atomic<bool> stop{false};
    std::atomic<int> icon_requests{0};
    std::vector<int> held;
    std::thread th;
    explicit FakeMarket(bool stall) : stall_icons(stall) {
        lfd = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        a.sin_port = 0;
        if (bind(lfd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 || listen(lfd, 16) != 0) { std::printf("FAIL fake market cannot listen\n"); std::exit(2); }
        socklen_t l = sizeof a;
        getsockname(lfd, reinterpret_cast<sockaddr*>(&a), &l);
        port = ntohs(a.sin_port);
        th = std::thread([this] { run(); });
    }
    ~FakeMarket() {
        stop = true;
        th.join();
        for (int fd : held) close(fd);
        close(lfd);
    }
    void run() {
        while (!stop) {
            pollfd p{lfd, POLLIN, 0};
            if (::poll(&p, 1, 50) <= 0) continue;
            const int fd = accept(lfd, nullptr, nullptr);
            if (fd < 0) continue;
            std::string req;
            char buf[1024];
            for (int i = 0; i < 100 && req.find("\r\n\r\n") == std::string::npos; ++i) {
                pollfd q{fd, POLLIN, 0};
                if (::poll(&q, 1, 50) <= 0) continue;
                const ssize_t n = recv(fd, buf, sizeof buf, 0);
                if (n <= 0) break;
                req.append(buf, size_t(n));
            }
            std::string body, status = "200 OK";
            if (req.find("GET /index.json") == 0) {
                body = "{\"latest_runtime\":{\"version_code\":10000},\"carts\":[";
                for (int i = 0; i < 6; ++i)
                    body += std::string(i ? "," : "") + "{\"slug\":\"cart" + std::to_string(i) + "\",\"kind\":\"game\",\"title\":\"T\",\"version\":\"1.0.0\",\"version_code\":1,\"has_icon\":true}";
                body += "]}";
            } else if (req.find("/icon.bmp") != std::string::npos) {
                ++icon_requests;
                if (stall_icons) { held.push_back(fd); continue; }   // no answer, and the connection stays open
                status = "404 Not Found";
                body = "no";
            } else { status = "404 Not Found"; body = "no"; }
            const std::string resp = "HTTP/1.1 " + status + "\r\nContent-Length: " + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
            (void)!send(fd, resp.data(), resp.size(), MSG_NOSIGNAL);
            close(fd);
        }
    }
};

static double since_ms(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}
#endif

int main() {
    tk::init();
#if defined(__unix__)
    status_tests::check_worker();   // the handheld status bar's worker, one pass at a time
#endif
    // ---- each kind of cart ----
    {
        Tmp t;
        const std::string scripts = t.mkdir("scripts");
        t.put("scripts/plain.ember", kHelloSrc);                 // no record at all
        t.put("scripts/launcher.ember", kHelloSrc);              // a bootloader override
        for (const char* n : {"offi", "comm", "last_ember", ".market_meta.json"}) t.files.push_back(scripts + "/" + n + (n[0] == '.' ? "" : ".ember"));
        check(signed_install(scripts, "offi", bytes_of(kHelloSrc), {}, "1.0.0", 1), "an official install with its proof");
        check(ember::linux_market::install_cart_files(scripts, "comm", bytes_of(kHelloSrc), {}, "1.0.0", 1, false), "a community install");
        check(ember::linux_market::install_cart_files(scripts, "last_ember", bytes_of(kHelloSrc), {}, "1.0.0", 1, false), "a community install named as an embedded cart");   // same name as an embedded cart
        BackendPolicy p;
        p.scripts_dir = scripts;

        CartSource emb;
        check(find_embedded_cart("last_ember", emb), "the embedded last_ember cart exists");
        BackendChoice c = choose_backend(emb, p);
        check(c.jit && c.reason.empty(), "embedded -> jit");
        c = choose_backend(emb, [&] { BackendPolicy q = p; return q; }());
        check(c.jit, "embedded with a community record of the same name in scripts_dir -> jit (checked before any record)");

        CartSource direct;
        direct.id = "comm";
        direct.src = kHelloSrc;
        direct.from_direct_file = true;
        check(choose_backend(direct, p).jit, "direct file without a record beside it -> jit");
        direct.market_record = MarketRecord::Official;
        check(choose_backend(direct, p).jit, "direct file with an official record beside it -> jit");
        direct.market_record = MarketRecord::Community;   // a file named on the command line is judged by the record beside it, like a cart picked from the menu
        c = choose_backend(direct, p);
        check(!c.jit && c.reason == "community market cart", "direct file with a community record beside it -> interpreter");
        {
            CartSource viaReq;
            check(resolve_cart_request(scripts + "/comm.ember", scripts, "", viaReq, true) && viaReq.from_direct_file && viaReq.market_record == MarketRecord::Community,
                  "--cart FILE in the games folder takes the record of that folder");
            check(!choose_backend(viaReq, p).jit, "and runs on the interpreter");
            const std::string link = (fs::path(scripts).parent_path() / "link_to_comm.ember").string();
            std::error_code lec;
            fs::remove(link, lec);
            fs::create_symlink(scripts + "/comm.ember", link, lec);
            CartSource viaLink;
            if (!lec) check(resolve_cart_request(link, scripts, "", viaLink, true) && !choose_backend(viaLink, p).jit, "a link to that file from another folder takes the same record");
            CartSource viaPlain;
            check(resolve_cart_request(scripts + "/plain.ember", scripts, "", viaPlain, true) && choose_backend(viaPlain, p).jit, "a file without a record runs on the JIT");
        }

        check(choose_backend(disk_cart(scripts, "plain"), p).jit, "scripts-dir cart without a record -> jit");
        check(disk_cart(scripts, "plain").market_record == MarketRecord::None, "a cart without a record has MarketRecord::None");
        check(choose_backend(disk_cart(scripts, "offi"), p).jit, "official record -> jit");
        c = choose_backend(disk_cart(scripts, "comm"), p);
        check(!c.jit && c.reason == "community market cart", "community record -> interpreter 'community market cart' (got '" + c.reason + "')");
        check(is_community_market_cart(disk_cart(scripts, "comm"), p) && !is_community_market_cart(disk_cart(scripts, "offi"), p) &&
                  !is_community_market_cart(disk_cart(scripts, "plain"), p),
              "is_community_market_cart: community yes, official and no-record no");
        check(choose_backend(disk_cart(scripts, "launcher"), p).jit, "bootloader override without a record -> jit");

        // A catalog cart has no record of its own: it is looked up by id in scripts_dir / market_install_dir.
        CartSource cat;
        cat.id = "comm";
        cat.src = kHelloSrc;
        c = choose_backend(cat, p);
        check(!c.jit && c.reason == "community market cart", "catalog cart with a community record in scripts_dir -> interpreter");
        const std::string mdir = t.mkdir("market");
        t.put("market/viacat.ember", kHelloSrc);
        t.put("market/.market_meta.json", "{\"viacat\":{\"version\":\"1.0.0\",\"version_code\":2,\"official\":false}}");
        BackendPolicy pm = p;
        pm.market_install_dir = mdir;
        cat.id = "viacat";
        c = choose_backend(cat, pm);
        check(!c.jit && c.reason == "community market cart", "catalog cart with a community record in market_install_dir -> interpreter");
        CartSource cat_plain;
        cat_plain.id = "nothing";
        cat_plain.src = kHelloSrc;
        check(choose_backend(cat_plain, pm).jit, "a catalog cart with no record anywhere -> jit");

        // Corrupt meta: fail closed.
        t.put("scripts/bad.ember", kHelloSrc);
        t.put("scripts/.market_meta.json", "{ this is not json");
        c = choose_backend(disk_cart(scripts, "bad"), p);
        check(!c.jit && c.reason == "market record unreadable", "corrupt meta -> interpreter 'market record unreadable' (got '" + c.reason + "')");
        check(is_community_market_cart(disk_cart(scripts, "bad"), p), "an unreadable record counts as community");
        t.put("scripts/.market_meta.json", "{\"bad\": 5}");
        c = choose_backend(disk_cart(scripts, "bad"), p);
        check(!c.jit && c.reason == "market record unreadable", "a record that is not an object -> unreadable");
        t.put("scripts/.market_meta.json", "[1,2]");
        check(!choose_backend(disk_cart(scripts, "bad"), p).jit, "a meta file that is not an object -> interpreter");

        // A record file that exists but cannot be opened is unreadable, not absent (skipped as root, which opens anything).
        if (::geteuid() != 0) {
            const std::string meta = t.put("scripts/.market_meta.json", "{\"bad\":{\"version\":\"1.0.0\",\"version_code\":1,\"official\":false}}");
            check(market_record_for(scripts, "bad") == MarketRecord::Community, "a readable community record is Community");
            ::chmod(meta.c_str(), 0);
            check(market_record_for(scripts, "bad") == MarketRecord::Unreadable, "a record file that cannot be opened is Unreadable");
            c = choose_backend(disk_cart(scripts, "bad"), p);
            check(!c.jit, "an unopenable record file -> interpreter");
            ::chmod(meta.c_str(), 0644);
        }
        check(market_record_for(t.root + "/nonexistent_dir", "bad") == MarketRecord::None, "a missing record file is None");

        // A bootloader override with a community launcher record is refused the JIT.
        t.put("scripts/.market_meta.json", "{\"launcher\":{\"version\":\"1.0.0\",\"version_code\":3,\"official\":false}}");
        c = choose_backend(disk_cart(scripts, "launcher"), p);
        check(!c.jit && c.reason == "community market cart", "bootloader override with a community launcher record -> interpreter");

        // force_interp beats everything.
        BackendPolicy f = p;
        f.force_interp = true;
        f.force_reason = "--interp";
        c = choose_backend(emb, f);
        check(!c.jit && c.reason == "--interp", "force_interp beats an embedded cart");
        f.force_reason = "EMBER_POCKET_INTERP=1";
        check(choose_backend(direct, f).reason == "EMBER_POCKET_INTERP=1", "force_interp reports the environment switch");
        check(!choose_backend(disk_cart(scripts, "plain"), f).jit, "force_interp beats a plain disk cart");

        // market_record_for directly.
        t.put("scripts/.market_meta.json", "{\"a\":{\"official\":true},\"b\":{\"version\":\"1\"}}");
        check(market_record_for(scripts, "a") == MarketRecord::Community, "market_record_for: official true without its proof is community");
        check(market_record_for(scripts, "b") == MarketRecord::Community, "market_record_for: a record without official is community");
        check(market_record_for(scripts, "zzz") == MarketRecord::None, "market_record_for: no record for the slug");
        check(market_record_for(t.root + "/nowhere", "a") == MarketRecord::None, "market_record_for: no meta file");
    }

    // ---- the packaged ANS13 layout through resolve_cart_request ----
    {
        Tmp t;
        const std::string scripts = t.mkdir("scripts");
        const char* games[] = {"ridge_run", "cinder_run", "last_ember", "launcher"};
        for (const char* g : games) {
            CartSource e;
            if (!find_embedded_cart(g, e)) { check(false, std::string("embedded cart ") + g); continue; }
            t.put(std::string("scripts/") + g + ".ember", e.src);
        }
        for (const char* n : {"comm.ember", "offi.ember", ".market_meta.json"}) t.files.push_back(scripts + "/" + n);
        check(ember::linux_market::install_cart_files(scripts, "comm", bytes_of(kHelloSrc), {}, "1.0.0", 1, false), "packaged: a community install");
        check(signed_install(scripts, "offi", bytes_of(kHelloSrc), {}, "1.0.0", 1), "packaged: an official install");
        BackendPolicy p;
        p.scripts_dir = scripts;
        for (const char* g : {"ridge_run", "cinder_run", "last_ember", "launcher", "offi"}) {
            CartSource c;
            const bool ok = resolve_cart_request(g, scripts, scripts, c, true);
            check(ok && !c.from_embedded && choose_backend(c, p).jit, std::string("packaged scripts/: ") + g + " -> jit");
        }
        CartSource comm;
        const bool ok = resolve_cart_request("comm", scripts, scripts, comm, true);
        const BackendChoice cc = choose_backend(comm, p);
        check(ok && !cc.jit && cc.reason == "community market cart", "packaged scripts/: comm -> interpreter");
    }

    // ---- the Market install order: the record never says official while the new bytes are absent ----
    {
        Tmp t;
        const std::string dir = t.mkdir("market");
        const std::vector<uint8_t> new_src = {'n', 'e', 'w', '\n'}, icon;
        const std::string slug = "game";
        const std::string cart = dir + "/" + slug + ".ember";
        t.files.push_back(cart);
        t.files.push_back(dir + "/.market_meta.json");
        auto read_cart = [&]() {
            std::ifstream f(cart, std::ios::binary);
            return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        };
        // fresh official install, interrupted after step 1, then after step 2, then complete
        check(!signed_install(dir, slug, new_src, icon, "1.0.0", 1, 1), "fail_after=1 reports the failure");
        check(market_record_for(dir, slug) == MarketRecord::Community && !fs::exists(cart),
              "crash after the provisional record: community, and no cart on disk");
        check(!signed_install(dir, slug, new_src, icon, "1.0.0", 1, 2), "fail_after=2 reports the failure");
        check(market_record_for(dir, slug) == MarketRecord::Community && read_cart() == "new\n",
              "crash after the cart is written: the record is still community (never official before the flag step)");
        check(signed_install(dir, slug, new_src, icon, "1.0.0", 1), "a complete install succeeds");
        check(market_record_for(dir, slug) == MarketRecord::Official && read_cart() == "new\n", "complete: official record and the new bytes");

        // community -> official upgrade over old community source, interrupted at each step
        const std::vector<uint8_t> comm_src = {'o', 'l', 'd', '\n'};
        (void)ember::linux_market::install_cart_files(dir, slug, comm_src, icon, "0.9.0", 1, false);
        check(market_record_for(dir, slug) == MarketRecord::Community && read_cart() == "old\n", "community install: community record, old bytes");
        (void)signed_install(dir, slug, new_src, icon, "1.0.0", 2, 1);
        check(market_record_for(dir, slug) == MarketRecord::Community && read_cart() == "old\n",
              "upgrade interrupted after step 1: still community over the old community bytes");
        (void)signed_install(dir, slug, new_src, icon, "1.0.0", 2, 2);
        check(market_record_for(dir, slug) == MarketRecord::Community && read_cart() == "new\n",
              "upgrade interrupted after step 2: new bytes, still community");
        // official -> community replacement interrupted after the record: never official over community bytes
        (void)signed_install(dir, slug, new_src, icon, "1.0.0", 2);
        (void)ember::linux_market::install_cart_files(dir, slug, comm_src, icon, "0.9.0", 3, false, 1);
        check(market_record_for(dir, slug) != MarketRecord::Official, "a community replacement interrupted early never leaves an official record");
        (void)ember::linux_market::install_cart_files(dir, slug, comm_src, icon, "0.9.0", 3, false, 2);
        check(market_record_for(dir, slug) == MarketRecord::Community && read_cart() == "old\n",
              "community bytes on disk never sit under an official record");
    }

    // ---- an official install is replaced only by an official, newer entry (the default install folder, which the catalog does not scan) ----
    {
        namespace lm = ember::linux_market;
        namespace ec = ember::console;
        Tmp t;
        const std::string dir = t.mkdir("market_guard");
        const std::vector<uint8_t> src = {'x', '\n'}, icon;
        t.files.push_back(dir + "/offi.ember");
        t.files.push_back(dir + "/comm.ember");
        t.files.push_back(dir + "/.market_meta.json");
        check(lm::install_over_record_error(dir, "offi", false, 900) == 0, "no record file: a first install may go on");
        (void)signed_install(dir, "offi", src, icon, "1.0.0", 5);
        (void)lm::install_cart_files(dir, "comm", src, icon, "1.0.0", 5, false);
        check(lm::install_over_record_error(dir, "offi", false, 900) == ec::kMarketErrBadSig,
              "an unsigned entry may not replace an official install, whatever its version");
        check(lm::install_over_record_error(dir, "offi", true, 5) == ec::kMarketErrAntiRollback &&
              lm::install_over_record_error(dir, "offi", true, 4) == ec::kMarketErrAntiRollback,
              "an official entry that is not newer may not replace an official install");
        check(lm::install_over_record_error(dir, "offi", true, 6) == 0, "a newer official entry may replace an official install");
        check(lm::install_over_record_error(dir, "comm", false, 6) == 0 && lm::install_over_record_error(dir, "comm", true, 1) == 0,
              "a community install can be updated by a community or an official entry");
        check(lm::install_over_record_error(dir, "other", false, 1) == 0, "a cart with no record may be installed");
    }

    // ---- the record file cannot be forged or erased through a catalog string or a damaged file ----
    {
        namespace lm = ember::linux_market;
        const std::vector<uint8_t> src = {'x', '\n'}, icon;
        auto slurp = [](const std::string& p) {
            std::ifstream f(p, std::ios::binary);
            return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        };
        // a hostile version string: refused at install, nothing written (no record, no cart)
        {
            Tmp t;
            const std::string dir = t.mkdir("market");
            t.files.push_back(dir + "/comm.ember");
            t.files.push_back(dir + "/.market_meta.json");
            const std::string hostile = "1\", \"official\": true }, \"zz\": { \"version\": \"1";
            check(!lm::install_cart_files(dir, "comm", src, icon, hostile, 1, false), "a version with quotes is refused at install");
            check(market_record_for(dir, "comm") == MarketRecord::None && !fs::exists(dir + "/comm.ember"),
                  "a refused version writes neither a record nor the cart");
            for (const char* bad : {"", "1.0.0 ", "1\"", "a\\b", "1.0.0.0.0.0.0.0.0.0", "v\n1", "\xc3\xa9"})
                check(!lm::is_valid_record_version(bad), std::string("is_valid_record_version rejects '") + bad + "'");
            for (const char* good : {"1.0.0", "2.1.3-rc1+b5", "0.9"})
                check(lm::is_valid_record_version(good), std::string("is_valid_record_version accepts ") + good);
            // the writer escapes whatever it is given (defence in depth: an old record may carry anything)
            check(lm::json_escape("a\"b\\c\n") == "a\\\"b\\\\c\\u000a", "json_escape: quote, backslash, control");
            // a hostile string already on disk is rewritten escaped, never reinterpreted as a second record
            t.put("market/.market_meta.json", "{\"old\": {\"version\": \"1\\\", \\\"official\\\": true }, \\\"zz\\\": { \\\"version\\\": \\\"1\", \"version_code\": 1, \"official\": false}}");
            check(lm::install_cart_files(dir, "comm", src, icon, "1.0.0", 1, false), "a community install beside a hostile old record");
            check(market_record_for(dir, "old") == MarketRecord::Community && market_record_for(dir, "zz") == MarketRecord::None &&
                      market_record_for(dir, "comm") == MarketRecord::Community,
                  "a quote in an old record's version stays inside its string after the rewrite");
        }
        // a record file that does not parse is moved aside under a number; the folder's games without a record stay on the interpreter until they are installed again
        for (const char* damage : {"", "{ not json", "[1]", "{\"bad\": 5}", "{\"a\":{\"official\":false},\"b\":7}"}) {
            Tmp t;
            const std::string dir = t.mkdir("market");
            for (const char* n : {"other.ember", "comm.ember", "mine.ember", ".market_meta.json", ".market_meta.json.bad1", ".market_meta.json.bad2", ".market_meta.damaged"}) t.files.push_back(dir + "/" + n);
            t.put("market/.market_meta.json", damage);
            t.put("market/comm.ember", "x\n");   // installed by the Market before the file was damaged: its record is gone
            t.put("market/mine.ember", "x\n");
            BackendPolicy p;
            p.scripts_dir = dir;
            if (std::string(damage).find(':') == std::string::npos)   // a file that does not parse at all (the others fail closed only for the slug they name)
              check(!choose_backend(disk_cart(dir, "comm"), p).jit,
                  std::string("a damaged record file keeps the folder on the interpreter before anything is moved (") + damage + ")");
            check(signed_install(dir, "other", src, icon, "1.0.0", 1), std::string("install over a damaged record file goes on (") + damage + ")");
            check(slurp(dir + "/.market_meta.json.bad1") == damage, "the damaged file is kept aside, as it was, under a number");
            check(fs::exists(dir + "/.market_meta.damaged"), "a marker is written");
            check(market_record_for(dir, "other") == MarketRecord::Official, "the game installed again is official again");
            check(market_record_for(dir, "comm") == MarketRecord::Community && !choose_backend(disk_cart(dir, "comm"), p).jit,
                  "a game of the folder without a record stays on the interpreter");
            check(market_record_for(dir, "mine") == MarketRecord::Community, "so does every other game of that folder");
            // a second damage gets the next number
            t.put("market/.market_meta.json", "{ again");
            check(signed_install(dir, "other", src, icon, "1.0.1", 2), "a second damage is moved aside as well");
            check(slurp(dir + "/.market_meta.json.bad2") == "{ again" && slurp(dir + "/.market_meta.json.bad1") == damage, "under the next number; the first stays");
            check(market_record_for(dir, "other") == MarketRecord::Official, "and the game is official after the new install");
        }
        // the sequence from the review: community, a version that used to break the file, then another install
        {
            Tmp t;
            const std::string dir = t.mkdir("market");
            for (const char* n : {"older", "comm", "third"}) t.files.push_back(dir + "/" + n + ".ember");
            t.files.push_back(dir + "/.market_meta.json");
            check(lm::install_cart_files(dir, "older", src, icon, "0.1.0", 1, false), "older installs");
            check(!lm::install_cart_files(dir, "comm", src, icon, "1\"", 1, false), "comm with version 1\" is refused");
            check(signed_install(dir, "third", src, icon, "1.0.0", 1), "third installs");
            check(market_record_for(dir, "older") == MarketRecord::Community, "older keeps its community record");
            check(market_record_for(dir, "third") == MarketRecord::Official, "third is official");
        }
        // a provisional record that cannot be written aborts the install before the cart write
        {
            Tmp t;
            const std::string dir = t.mkdir("market");
            t.files.push_back(dir + "/game.ember");
            t.files.push_back(dir + "/.market_meta.json");
            check(signed_install(dir, "game", src, icon, "1.0.0", 1), "official install");
            const std::string blocker = t.mkdir("market/.market_meta.json.tmp");
            (void)blocker;
            const std::vector<uint8_t> comm = {'c', 'o', 'm', 'm', '\n'};
            check(!lm::install_cart_files(dir, "game", comm, icon, "0.9.0", 2, false), "install fails when the provisional record cannot be written");
            check(slurp(dir + "/game.ember") == "x\n", "the cart bytes are untouched when the provisional record failed");
            check(market_record_for(dir, "game") == MarketRecord::Official, "and the record still describes those bytes");
        }
    }

    // ---- the record proves itself at every read: the file's bytes, the record's words, an old record, the words kept with it ----
    {
        namespace lm = ember::linux_market;
        Tmp t;
        const std::string dir = t.mkdir("proof");
        for (const char* n : {"game.ember", "sib.ember", ".market_meta.json"}) t.files.push_back(dir + "/" + n);
        const std::string src = "@on_tick\nfn tick() { cls(2); }\n";
        auto slurp = [](const std::string& p) { std::ifstream f(p, std::ios::binary); return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()); };
        auto spit = [](const std::string& p, const std::string& text) { std::ofstream f(p, std::ios::binary | std::ios::trunc); f << text; };
        auto replace_once = [](std::string s, const std::string& a, const std::string& b) { const size_t at = s.find(a); if (at != std::string::npos) s.replace(at, a.size(), b); return s; };
        check(signed_install(dir, "game", bytes_of(src), {}, "1.0.0", 3), "official install with proof");
        check(signed_install(dir, "sib", bytes_of(src), {}, "1.0.0", 3), "a second official install in the same file");
        check(market_record_for(dir, "game") == MarketRecord::Official, "a signed game with an unchanged record and file is official");
        const std::string good_record = slurp(dir + "/.market_meta.json");
        check(good_record.find("\"signature\"") != std::string::npos && good_record.find("\"pubkey\"") != std::string::npos && good_record.find("\"sha256\"") != std::string::npos,
              "the record keeps the hash, the key and the signature");
        // asking again does not check again
        const int before = ember::console::market_record_checks_made();
        for (int i = 0; i < 5; ++i) (void)market_record_for(dir, "game");
        check(ember::console::market_record_checks_made() == before, "the same file and record are checked once");
        // one byte of the game changed
        spit(dir + "/game.ember", replace_once(src, "cls(2)", "cls(3)"));
        check(market_record_for(dir, "game") == MarketRecord::Community, "one byte of an official game changed: community");
        check(market_record_for(dir, "sib") == MarketRecord::Official, "the other game of the file is not touched");
        BackendPolicy p;
        p.scripts_dir = dir;
        check(!choose_backend(disk_cart(dir, "game"), p).jit, "a changed game runs on the interpreter");
        spit(dir + "/game.ember", src);
        check(market_record_for(dir, "game") == MarketRecord::Official, "the same bytes again: official again");
        // one word of the record changed: the version, the version code, the key, the signature, the hash, the picture's hash
        const std::string vc_word = "\"version_code\": 3";
        for (const std::pair<std::string, std::string>& ch : {std::make_pair<std::string, std::string>("\"version\": \"1.0.0\"", "\"version\": \"1.0.1\""), std::make_pair<std::string, std::string>("\"version_code\": 3", "\"version_code\": 4"),
                                                               std::make_pair<std::string, std::string>("\"min_runtime_version\": 10000", "\"min_runtime_version\": 10001"),
                                                               std::make_pair<std::string, std::string>("\"icon_sha256\": \"none\"", "\"icon_sha256\": \"" + std::string(64, 'a') + "\"")}) {
            spit(dir + "/.market_meta.json", replace_once(good_record, ch.first, ch.second));
            check(market_record_for(dir, "game") == MarketRecord::Community, std::string("a record with one word changed (") + ch.first + ") is community");
        }
        (void)vc_word;
        {   // a signature of another key
            std::string m = good_record;
            const size_t at = m.find("\"signature\": \"") + 14;
            m[at] = m[at] == 'a' ? 'b' : 'a';
            spit(dir + "/.market_meta.json", m);
            check(market_record_for(dir, "game") == MarketRecord::Community, "a signature with one digit changed is community");
        }
        {   // the same record with `official` forced to true over community bytes: the hash the record names is not the file's
            spit(dir + "/.market_meta.json", good_record);
            spit(dir + "/game.ember", src + "\n");
            check(market_record_for(dir, "game") == MarketRecord::Community, "a file longer by one byte: community");
            spit(dir + "/game.ember", src);
        }
        // without the test key the same record is no official one (the pinned key signed nothing here)
        spit(dir + "/.market_meta.json", good_record);
        ec_market_set_dev_pubkey(nullptr);
        check(market_record_for(dir, "game") == MarketRecord::Community, "a record signed by a key the console does not know is community");
        tk::init();
        check(market_record_for(dir, "game") == MarketRecord::Official, "with the test key set again it is official again (the memory of checks does not keep the old answer)");
        // an older record: official without a proof
        spit(dir + "/.market_meta.json", "{\n  \"game\": { \"version\": \"1.0.0\", \"version_code\": 3, \"official\": true }\n}\n");
        check(market_record_for(dir, "game") == MarketRecord::Community, "an older record without its proof is community");
        check(!choose_backend(disk_cart(dir, "game"), p).jit, "and runs on the interpreter");
        // the catalog is read again: the record is renewed when the file is the signed one, with no download
        {
            lm::FetchedEntry fe;
            fe.slug = "game"; fe.version = "1.0.0"; fe.version_code = 3;
            std::string ms;
            const lm::MarketProof pr = tk::proof_of("game", "1.0.0", 3, src, tk::Words(), &ms);
            fe.sha256 = pr.sha256; fe.pubkey = pr.pubkey; fe.signature = pr.signature; fe.title = pr.title; fe.author = pr.author; fe.tag = pr.tag; fe.summary = pr.summary;
            fe.changelog = pr.changelog; fe.shell = pr.shell; fe.meta_signature = ms; fe.icon_sha256 = "none";
            lm::FetchedEntry other = fe;
            other.version_code = 4;
            check(!lm::market_renew_record(dir, other), "an entry of another version does not renew the record");
            spit(dir + "/game.ember", src + " ");
            check(!lm::market_renew_record(dir, fe), "a file that is not the signed one is not renewed");
            check(market_record_for(dir, "game") == MarketRecord::Community, "and stays community");
            spit(dir + "/game.ember", src);
            check(lm::market_renew_record(dir, fe), "the signed file under an old record is renewed");
            check(market_record_for(dir, "game") == MarketRecord::Official, "the renewed record is official");
            check(!lm::market_renew_record(dir, fe), "a record that has its proof is not written again");
        }
        // the words kept with the record: shown when they are the signed ones, else the game shows without them
        {
            const MarketRecordWords w = market_record_words(dir, "game");
            check(w.shown && w.author == "Ember Team" && w.summary == "A summary" && w.changelog == "First release" && w.title == "Game" && w.tag == "ARCADE", "the signed words are shown");
            const std::string rec = slurp(dir + "/.market_meta.json");
            for (const char* word : {"Ember Team", "ARCADE", "A summary", "First release", "\"title\": \"Game\""}) {
                spit(dir + "/.market_meta.json", replace_once(rec, word, std::string(word) == "\"title\": \"Game\"" ? "\"title\": \"Gamf\"" : "Someone Else"));
                const MarketRecordWords x = market_record_words(dir, "game");
                check(!x.shown && x.author.empty() && x.summary.empty() && x.title.empty(), std::string("a changed word (") + word + ") shows the game without its words");
                check(market_record_for(dir, "game") == MarketRecord::Official, "the first signature does not cover the words: the game stays official");
            }
            spit(dir + "/.market_meta.json", rec);
            check(market_record_words(dir, "game").shown, "the record as it was shows its words again");
            check(!market_record_words(dir, "nosuch").shown, "a game without a record has no words");
        }
    }

    // ---- a second record file, the one an export brings: it never replaces the handheld's own file, and both are read ----
    {
        namespace lm = ember::linux_market;
        Tmp t;
        const std::string dir = t.mkdir("two_files");
        for (const char* n : {"mine_h.ember", "from_page.ember", "offi_page.ember", "both.ember", "plain.ember", ".market_meta.json", ".market_meta.export.json"}) t.files.push_back(dir + "/" + n);
        const std::string src = "@on_tick\nfn tick() { cls(4); }\n";
        auto spit = [](const std::string& p, const std::string& text) { std::ofstream f(p, std::ios::binary | std::ios::trunc); f << text; };
        auto record = [&](const std::string& slug, const std::string& text) {   // one official record with its proof, as text
            std::string ms;
            lm::MarketMetaRecord r;
            r.version = "1.0.0"; r.version_code = 3; r.official = true;
            r.proof = tk::proof_of(slug, "1.0.0", 3, text, tk::Words(), &ms);
            r.meta_signature = ms;
            return lm::market_record_to_json(slug, r);
        };
        // the handheld's own file: one community game installed there, and a community record for a game the page later brings as an official one
        check(lm::install_cart_files(dir, "mine_h", bytes_of(src), {}, "1.0.0", 1, false) && lm::install_cart_files(dir, "both", bytes_of(src), {}, "1.0.0", 1, false), "two community installs on the handheld");
        const std::string own_before = [&] { std::ifstream f(dir + "/.market_meta.json", std::ios::binary); return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()); }();
        // what unpacking an export adds: games and the export's record file
        for (const char* n : {"from_page", "offi_page", "both", "plain"}) spit(dir + "/" + n + ".ember", src);
        spit(dir + "/.market_meta.export.json", "{\n  \"from_page\": { \"version\": \"1.0.0\", \"version_code\": 2, \"official\": false },\n" + record("offi_page", src) + ",\n" + record("both", src) + "\n}\n");
        check(market_record_for(dir, "mine_h") == MarketRecord::Community, "a community game installed on the handheld keeps its record beside an export's record file");
        check(market_record_for(dir, "from_page") == MarketRecord::Community, "a community record in the export's file is read");
        check(market_record_for(dir, "offi_page") == MarketRecord::Official && market_record_words(dir, "offi_page").shown, "an official record in the export's file proves itself, words too");
        check(market_record_for(dir, "both") == MarketRecord::Official, "a record in either file that proves the bytes on disk makes the game official");
        check(market_record_for(dir, "plain") == MarketRecord::None, "a game in neither file has no record");
        BackendPolicy p;
        p.scripts_dir = dir;
        check(!choose_backend(disk_cart(dir, "mine_h"), p).jit && !choose_backend(disk_cart(dir, "from_page"), p).jit && choose_backend(disk_cart(dir, "offi_page"), p).jit,
              "the backend follows: interpreter, interpreter, JIT");
        spit(dir + "/both.ember", src + "// changed\n");
        check(market_record_for(dir, "both") == MarketRecord::Community, "the bytes changed: no record proves them, community");
        spit(dir + "/offi_page.ember", src + "// changed\n");
        check(market_record_for(dir, "offi_page") == MarketRecord::Community && !market_record_words(dir, "offi_page").shown, "one byte of a game from an export changed: community, no words");
        // an install on the handheld writes only its own file
        check(lm::install_cart_files(dir, "mine_h", bytes_of(src), {}, "1.0.1", 2, false), "a later install on the handheld");
        {
            std::ifstream f(dir + "/.market_meta.export.json", std::ios::binary);
            const std::string ex((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            check(ex.find("from_page") != std::string::npos && ex.find("mine_h") == std::string::npos, "an install on the handheld leaves the export's file alone");
        }
        // an export's file that is damaged fails closed for the folder, like the handheld's own
        spit(dir + "/.market_meta.export.json", "{ not json");
        check(market_record_for(dir, "mine_h") == MarketRecord::Unreadable && market_record_for(dir, "plain") == MarketRecord::Unreadable && !choose_backend(disk_cart(dir, "plain"), p).jit,
              "a damaged export record file: every game of the folder on the interpreter");
        (void)own_before;
    }

    // ---- the save slot of a built-in game is shared only with an official release that proves itself ----
    {
        namespace lm = ember::linux_market;
        Tmp t;
        const std::string dir = t.mkdir("slot");
        for (const char* n : {"game.ember", "older.ember", "comm.ember", ".market_meta.json"}) t.files.push_back(dir + "/" + n);
        const std::string src = "@on_tick\nfn tick() { cls(5); }\n";
        auto spit = [](const std::string& p, const std::string& text) { std::ofstream f(p, std::ios::binary | std::ios::trunc); f << text; };
        check(signed_install(dir, "game", bytes_of(src), {}, "1.0.0", 3), "official install with proof");
        check(lm::install_cart_files(dir, "older", bytes_of(src), {}, "1.0.0", 3, true), "an official install as an older client wrote it (no proof)");
        check(lm::install_cart_files(dir, "comm", bytes_of(src), {}, "1.0.0", 3, false), "a community install");
        check(disk_cart(dir, "game").is_official_market, "a proven official release may share the built-in game's save slot");
        check(!disk_cart(dir, "older").is_official_market && disk_cart(dir, "older").market_record == MarketRecord::Community, "a record that says official without a proof does not share it (and runs on the interpreter)");
        {   // the same in the file an export brings
            Tmp t2;
            const std::string d2 = t2.mkdir("slot_export");
            for (const char* n : {"claims.ember", ".market_meta.export.json"}) t2.files.push_back(d2 + "/" + n);
            spit(d2 + "/claims.ember", src);
            spit(d2 + "/.market_meta.export.json", "{\n  \"claims\": { \"version\": \"1.0.0\", \"version_code\": 3, \"official\": true }\n}\n");
            check(!disk_cart(d2, "claims").is_official_market && disk_cart(d2, "claims").market_record == MarketRecord::Community, "nor does such a record in an export's file");
        }
        check(!disk_cart(dir, "comm").is_official_market, "a community game never shares it");
        spit(dir + "/game.ember", src + "// changed\n");
        check(disk_cart(dir, "game").market_record == MarketRecord::Community && !disk_cart(dir, "game").is_official_market,
              "one byte of the official game changed: it no longer reads or writes the built-in game's saves");
    }

    // ---- big saves: a cart that saves every tick holds at most one waiting write per slot, and the pause between two writes of a slot ----
    {
        Tmp t;
        const std::string dir = t.mkdir("saves");
        ember::linux_save::BlobHost h;
        h.min_gap_ms = 60000;   // nothing after the first write starts by itself during this test
        ember::linux_save::SaveTarget target;
        target.cart_id = "often";
        target.script_path = dir + "/often.ember";
        h.bind(target);
        const fs::path base = ember::linux_save::resolve_save_paths(target).primary;
        std::vector<uint8_t> bytes(60000, 7);
        size_t most_waiting = 0;
        const int rounds = 300;
        for (int i = 1; i <= rounds; ++i) {
            bytes[0] = uint8_t(i); bytes[1] = uint8_t(i >> 8);
            int64_t units = 0;
            const int64_t n = ember::console::blob::save(bytes.data(), int64_t(bytes.size()), 0 + 16 * int64_t(bytes.size()), &units);
            check(n == i, "save " + std::to_string(i) + " is numbered");
            h.poll();
            most_waiting = std::max(most_waiting, h.waiting());
        }
        check(most_waiting <= 1, "300 saves of one slot leave at most one write waiting (most: " + std::to_string(most_waiting) + ")");
        const ember::linux_save::BlobRead mid = ember::linux_save::blob_read_best(base, 0);
        check(mid.counter < 50, "the card does not see a write for every save (counter on the card: " + std::to_string(mid.counter) + ")");
        check(h.wait_idle(20000), "the waiting write goes at once when the program has to leave");
        h.drain_done();
        const ember::linux_save::BlobRead end = ember::linux_save::blob_read_best(base, 0);
        check(end.state == 2 && end.counter == uint32_t(rounds) && end.data.size() == bytes.size() && end.data[0] == uint8_t(rounds & 255),
              "the last save is the one on the card");
        check(ember::console::blob::info(0, 0) == 2 && ember::console::blob::info(0, 2) == rounds, "and the cart is told it is stored");
        t.files.push_back(ember::linux_save::blob_path(base, 0, 'a').string());
        t.files.push_back(ember::linux_save::blob_path(base, 0, 'b').string());
        t.files.push_back(ember::linux_save::blob_path(base, 0, 'a').string() + ".tmp");
        t.files.push_back(ember::linux_save::blob_path(base, 0, 'b').string() + ".tmp");
    }

    // ---- the small saves: written at most once a second, at once when the program has to leave ----
    {
        SaveThrottle th;
        int writes = 0;
        for (int tick = 0; tick < 600; ++tick) writes += th.take(true, false, int64_t(tick) * 16) ? 1 : 0;   // a cart that saves every tick for ten seconds
        check(writes >= 9 && writes <= 11, "a cart that saves every tick has about one write a second (" + std::to_string(writes) + " in ten seconds)");
        { SaveThrottle quiet; check(!quiet.take(false, false, 100000) && !quiet.take(false, true, 100001), "nothing is written when nothing changed, not even when the program leaves"); }
        SaveThrottle t2;
        check(t2.take(true, false, 5000), "the first save goes at once");
        check(!t2.take(true, false, 5100), "a second one 100 ms later waits");
        check(!t2.take(false, false, 5200), "and keeps waiting while nothing new comes");
        check(t2.take(false, true, 5300), "but is written when the program has to leave, though nothing new came");
        check(!t2.take(false, true, 5400), "and only once");
        check(t2.take(true, false, 5300 + kSaveGapMs), "after the pause the next save goes");
    }

    // ---- the log: a cart may write about 1 MB per run, a stopped cart is reported once ----
    {
        console_log_reset();
        size_t sent = 0;
        for (int i = 0; i < 100000; ++i) sent += console_log_allow(480);   // 48 MB of text
        check(sent == kConsoleLogBudgetBytes, "a run passes on exactly the log budget (" + std::to_string(sent) + ")");
        check(console_log_allow(1) == 0, "and nothing after it");
        console_log_reset();
        check(console_log_allow(100) == 100, "a new run starts again");
        check(trap_report_due("division by zero") && !trap_report_due("division by zero") && trap_report_due("out of range") && trap_report_due("division by zero"),
              "a trap message is reported when it changes, not every tick");
        console_log_reset();
        check(trap_report_due("division by zero"), "a new run reports it again");
        // a game's own starts of games are taken at most once in sixty ticks; the launcher's are taken at once
        int taken = 0;
        for (int64_t tick = 100000; tick < 100600; ++tick) taken += cart_launch_due(false, tick) ? 1 : 0;   // ten seconds of asking in every tick
        check(taken == 10, "a game that asks to start a game in every tick is heard once in sixty ticks (" + std::to_string(taken) + " in six hundred)");
        check(cart_launch_due(true, 100601) && cart_launch_due(true, 100602), "the launcher's starts never wait");
        cart_launch_over();
    }

    // ---- the Market client: a slow server holds up neither the exit nor the next request; a picture that is not the signed one is not written ----
#if defined(__unix__)
    {
        Tmp t;
        const std::string dir = t.mkdir("scripts");
        ec_set_bootloader_mode(1);
        // pictures that never come: leaving the program does not wait for each of them (their own limit is 8 seconds each)
        {
            FakeMarket srv(true);
            auto host = std::make_unique<ember::linux_market::MarketHost>();
            check(host->init("http://127.0.0.1:" + std::to_string(srv.port), "", dir, false, true), "the Market client starts against the local server");
            check(ember::console::market_request_refresh() == 1, "a refresh is asked for");
            host->poll();
            const auto t0 = std::chrono::steady_clock::now();
            while (srv.icon_requests.load() < 1 && since_ms(t0) < 5000) { std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
            check(srv.icon_requests.load() >= 1 && host->busy(), "the refresh is waiting for a picture");
            const auto t1 = std::chrono::steady_clock::now();
            host.reset();
            const double ms = since_ms(t1);
            check(ms < 2000, "leaving does not wait for the picture that never comes (" + std::to_string(int(ms)) + " ms)");
        }
        // pictures that are refused: the refresh stops asking after two
        {
            FakeMarket srv(false);
            ember::linux_market::MarketHost host;
            check(host.init("http://127.0.0.1:" + std::to_string(srv.port), "", dir, false, true), "the Market client starts again");
            check(ember::console::market_request_refresh() == 1, "another refresh is asked for");
            host.poll();
            const auto t0 = std::chrono::steady_clock::now();
            while (host.busy() && since_ms(t0) < 8000) std::this_thread::sleep_for(std::chrono::milliseconds(10));
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            check(!host.busy() && srv.icon_requests.load() == 2, "six pictures that are refused: the refresh asked for " + std::to_string(srv.icon_requests.load()) + " (two)");
            host.poll();
        }
        ec_set_bootloader_mode(0);
        std::vector<uint8_t> bmp(54 + 72 * 24, 0);
        bmp[0] = 'B'; bmp[1] = 'M';
        const uint32_t total = uint32_t(bmp.size()), off = 54, hdr = 40, wh = 24, planes = 1, bpp = 24;
        std::memcpy(&bmp[2], &total, 4); std::memcpy(&bmp[10], &off, 4); std::memcpy(&bmp[14], &hdr, 4);
        std::memcpy(&bmp[18], &wh, 4); std::memcpy(&bmp[22], &wh, 4); std::memcpy(&bmp[26], &planes, 2); std::memcpy(&bmp[28], &bpp, 2);
        for (size_t i = 54; i < bmp.size(); ++i) bmp[i] = uint8_t(i * 7);
        const std::string good = ember::console::sha256_hex(bmp.data(), bmp.size());
        check(ember::linux_market::market_icon_writable(bmp, good), "a picture with the signed checksum is written");
        check(!ember::linux_market::market_icon_writable(bmp, std::string(64, 'a')), "a picture with another checksum is not");
        check(!ember::linux_market::market_icon_writable(bmp, "none"), "a picture without a signed checksum is not");
        std::vector<uint8_t> junk(300, 'x');
        check(!ember::linux_market::market_icon_writable(junk, ember::console::sha256_hex(junk.data(), junk.size())), "bytes that are no picture are not, whatever their checksum");
    }
    // a post to a curl that is not there does not end the program, however much is written to it
    {
        const char* old = std::getenv("PATH");
        const std::string saved = old ? old : "";
        Tmp t;
        const std::string empty = t.mkdir("nopath");
        setenv("PATH", empty.c_str(), 1);
        ember::linux_market::MarketUrl u;
        check(ember::linux_market::parse_market_base_url("https://example.invalid/api", u), "a https address parses");
        std::vector<uint8_t> out;
        const std::string body(400000, 'q');
        check(!ember::linux_market::http_post_json_https_curl(u, "/x", body, 1000, out), "a post with no curl fails");
        setenv("PATH", saved.c_str(), 1);
        int fds[2] = {-1, -1};
        check(ember::linux_market::pipe_cloexec(fds) == 0 && (fcntl(fds[0], F_GETFD) & FD_CLOEXEC) && (fcntl(fds[1], F_GETFD) & FD_CLOEXEC),
              "the pipes of the curl helpers do not pass to other programs");
        close(fds[0]); close(fds[1]);
    }

    // ---- HttpTransport abstraction: deterministic mock transport for refresh, install, and leaderboard ----
    {
        namespace lm = ember::linux_market;
        namespace ec = ember::console;
        struct RecordedReq {
            std::string method;
            std::string base;
            std::string path;
            std::string body;
            size_t max_bytes = 0;
        };
        struct MockTransport : lm::HttpTransport {
            std::mutex mtx;
            std::map<std::string, std::vector<uint8_t>> get_map;
            std::map<std::string, std::vector<uint8_t>> post_map;
            std::vector<RecordedReq> calls;
            bool fail_get = false;
            bool fail_post = false;
            bool get(const lm::MarketUrl& base, const std::string& rel_path,
                     size_t max_bytes, std::vector<uint8_t>& out) override {
                std::lock_guard<std::mutex> lk(mtx);
                calls.push_back({"GET", base.raw_base, rel_path, "", max_bytes});
                if (fail_get) { out.clear(); return false; }
                auto it = get_map.find(rel_path);
                if (it == get_map.end() || it->second.size() > max_bytes) { out.clear(); return false; }
                out = it->second;
                return true;
            }
            bool post_json(const lm::MarketUrl& base, const std::string& rel_path,
                           const std::string& json_body, size_t max_bytes,
                           std::vector<uint8_t>& out) override {
                std::lock_guard<std::mutex> lk(mtx);
                calls.push_back({"POST", base.raw_base, rel_path, json_body, max_bytes});
                if (fail_post) { out.clear(); return false; }
                auto it = post_map.find(rel_path);
                if (it == post_map.end() || it->second.size() > max_bytes) { out.clear(); return false; }
                out = it->second;
                return true;
            }
        };

        check(lm::default_http_transport() != nullptr, "default_http_transport returns a transport");
        {
            lm::LoopbackHttpTransport lb;
            lm::MarketUrl https_u;
            std::vector<uint8_t> out;
            check(lm::parse_market_base_url("https://example.invalid/api", https_u) &&
                  !lb.get(https_u, "/index.json", 1024, out) &&
                  !lb.post_json(https_u, "/leaderboards/g", "{}", 1024, out),
                  "LoopbackHttpTransport refuses https:// URLs");
        }

        auto make_bmp = [] {
            std::vector<uint8_t> bmp(54 + 72 * 24, 0);
            bmp[0] = 'B'; bmp[1] = 'M';
            const uint32_t total = uint32_t(bmp.size()), off = 54, hdr = 40, wh = 24, planes = 1, bpp = 24;
            std::memcpy(&bmp[2], &total, 4); std::memcpy(&bmp[10], &off, 4); std::memcpy(&bmp[14], &hdr, 4);
            std::memcpy(&bmp[18], &wh, 4); std::memcpy(&bmp[22], &wh, 4); std::memcpy(&bmp[26], &planes, 2); std::memcpy(&bmp[28], &bpp, 2);
            for (size_t i = 54; i < bmp.size(); ++i) bmp[i] = uint8_t(i * 5 + 1);
            return bmp;
        };

        Tmp t;
        const std::string dir = t.mkdir("mock_market");
        t.files.push_back(dir + "/good_game.ember");
        t.files.push_back(dir + "/good_game.bmp");
        t.files.push_back(dir + "/.market_meta.json");

        const std::string src = kHelloSrc;
        const std::string src_sha = ec::sha256_hex(reinterpret_cast<const uint8_t*>(src.data()), src.size());
        const std::vector<uint8_t> icon = make_bmp();
        const std::string icon_sha = ec::sha256_hex(icon.data(), icon.size());
        const std::string pub_hex = tk::hex(tk::g_pub.data(), 32);
        const std::string sig_payload = ec::market_canonical_payload(0, "good_game", "1.0.0", 2, 10000, src_sha, icon_sha);
        const std::string sig_hex = tk::sign(sig_payload);
        const std::string index_json =
            std::string("{\"latest_runtime\":{\"version_code\":10000},\"carts\":[") +
            "{\"slug\":\"good_game\",\"kind\":\"game\",\"title\":\"Good Game\",\"author\":\"Tester\","
            "\"tag\":\"ARCADE\",\"version\":\"1.0.0\",\"version_code\":2,\"min_runtime_version\":10000,"
            "\"size_bytes\":" + std::to_string(src.size()) + ",\"sha256\":\"" + src_sha + "\","
            "\"icon_sha256\":\"" + icon_sha + "\",\"pubkey\":\"" + pub_hex + "\","
            "\"signature\":\"" + sig_hex + "\",\"has_icon\":true},"
            "{\"slug\":\"comm_game\",\"kind\":\"game\",\"title\":\"Comm\",\"version\":\"1.0.0\","
            "\"version_code\":1,\"size_bytes\":" + std::to_string(src.size()) + ",\"sha256\":\"" + src_sha + "\",\"has_icon\":false}"
            "]}";

        auto mock = std::make_shared<MockTransport>();
        mock->get_map["/index.json"] = bytes_of(index_json);
        mock->get_map["/carts/good_game/icon.bmp"] = icon;
        mock->get_map["/carts/good_game/cart.ember"] = bytes_of(src);
        mock->get_map["/leaderboards/good_game?board=main&limit=20"] =
            bytes_of("{\"ok\":true,\"entries\":[{\"rank\":1,\"tag\":\"ACE\",\"score\":900},{\"rank\":2,\"tag\":\"bob\",\"score\":500}]}");
        mock->post_map["/leaderboards/good_game"] =
            bytes_of("{\"ok\":true,\"rank\":1,\"entries\":[{\"rank\":1,\"tag\":\"ZED\",\"score\":1234}]}");

        // Refresh + icon fetch through injected transport (uses https:// URL to prove curl is never invoked)
        ec_set_bootloader_mode(1);
        lm::MarketHost host(mock);
        check(host.init("https://market.example.invalid/api/v1", pub_hex, dir, /*sync_mode=*/true, /*quiet=*/true),
              "mock MarketHost init succeeds");
        check(ec::market_request_refresh() == 1, "mock refresh requested");
        host.poll();
        check(ec::market_get_state() == ec::kMarketReady && ec::market_entry_count() == 2,
              "mock refresh ready with 2 entries");
        check(ec::market_entry_at(0) && ec::market_entry_at(0)->official_verified && ec::market_entry_at(0)->has_icon,
              "mock refresh verified official entry and decoded icon");
        check(ec::market_entry_at(1) && !ec::market_entry_at(1)->official_verified,
              "mock refresh kept community entry unverified");
        check(mock->calls.size() == 2 &&
              mock->calls[0].method == "GET" && mock->calls[0].path == "/index.json" &&
              mock->calls[0].base == "https://market.example.invalid/api/v1" &&
              mock->calls[1].method == "GET" && mock->calls[1].path == "/carts/good_game/icon.bmp",
              "mock refresh routed /index.json and icon.bmp through HttpTransport");

        // Install cart + optional icon through injected transport
        mock->calls.clear();
        check(ec::market_request_install(0) == 1, "mock install requested");
        host.poll();
        check(ec::market_get_state() == ec::kMarketReady, "mock install succeeded");
        check(mock->calls.size() == 2 &&
              mock->calls[0].method == "GET" && mock->calls[0].path == "/carts/good_game/cart.ember" &&
              mock->calls[1].method == "GET" && mock->calls[1].path == "/carts/good_game/icon.bmp",
              "mock install routed cart.ember and icon.bmp through HttpTransport");
        check(market_record_for(dir, "good_game") == MarketRecord::Official &&
              fs::exists(dir + "/good_game.ember") && fs::exists(dir + "/good_game.bmp"),
              "mock install wrote official cart, icon, and record");

        // Refresh and install network failure handling
        mock->fail_get = true;
        mock->calls.clear();
        check(ec::market_request_refresh() == 1, "mock failing refresh requested");
        host.poll();
        check(ec::market_get_state() == ec::kMarketError && ec::market_get_last_error() == ec::kMarketErrNetwork,
              "mock refresh network failure reports kMarketErrNetwork");
        check(mock->calls.size() == 1 && mock->calls[0].path == "/index.json",
              "mock failing refresh stopped after /index.json failure");
        check(ec::market_request_install(1) == 1, "mock failing install requested");
        host.poll();
        check(ec::market_get_state() == ec::kMarketError && ec::market_get_last_error() == ec::kMarketErrNetwork,
              "mock install network failure reports kMarketErrNetwork");
        check(mock->calls.size() == 2 && mock->calls[1].path == "/carts/comm_game/cart.ember",
              "mock failing install routed cart.ember through HttpTransport");
        mock->fail_get = false;

        // Leaderboard GET and POST JSON through injected transport (+ error handling)
        ec_set_bootloader_mode(0);
        check(ec::lb_set_cart("good_game", src_sha.c_str(), 2) == 1, "mock lb cart linked");
        mock->calls.clear();
        check(ec::lb_request_fetch("main", 4) == 1, "mock lb fetch requested");
        host.poll();
        check(ec::lb_get_status() == ec::kLbStatusReady && ec::lb_entry_count() == 2 &&
              ec::lb_entry_at(0)->tag == "ACE" && ec::lb_entry_at(0)->score == 900 &&
              ec::lb_entry_at(1)->tag == "BOB" && ec::lb_entry_at(1)->score == 500,
              "mock lb fetch populated entries");
        check(mock->calls.size() == 1 && mock->calls[0].method == "GET" &&
              mock->calls[0].path == "/leaderboards/good_game?board=main&limit=20",
              "mock lb fetch routed GET /leaderboards/<slug>?board=...&limit=20");

        mock->calls.clear();
        check(ec::lb_request_submit("zed", 3, 1234) == 1, "mock lb submit requested");
        host.poll();
        check(ec::lb_get_status() == ec::kLbStatusReady && ec::lb_get_my_rank() == 1 &&
              ec::lb_entry_count() == 1 && ec::lb_entry_at(0)->tag == "ZED",
              "mock lb submit updated rank and entries");
        const std::string want_payload =
            "{\"tag\":\"ZED\",\"score\":1234,\"board\":\"main\",\"cart_sha256\":\"" + src_sha + "\",\"version_code\":2}";
        check(mock->calls.size() == 1 && mock->calls[0].method == "POST" &&
              mock->calls[0].path == "/leaderboards/good_game" &&
              mock->calls[0].body == want_payload,
              "mock lb submit routed POST JSON with expected payload");

        mock->fail_get = true;
        check(ec::lb_request_fetch("main", 4) == 1, "mock failing lb fetch requested");
        host.poll();
        check(ec::lb_get_status() == ec::kLbStatusError, "mock lb fetch failure sets kLbStatusError");
        mock->fail_get = false;

        mock->fail_post = true;
        check(ec::lb_request_submit("zed", 3, 1234) == 1, "mock failing lb submit requested");
        host.poll();
        check(ec::lb_get_status() == ec::kLbStatusError, "mock lb submit failure sets kLbStatusError");
        mock->fail_post = false;

        // set_http_transport swap + async worker capture safety
        auto failing_mock = std::make_shared<MockTransport>();
        failing_mock->fail_get = true;
        lm::MarketHost async_host;
        async_host.set_http_transport(failing_mock);
        ec_set_bootloader_mode(1);
        check(async_host.init("https://market.example.invalid/api/v1", pub_hex, dir, /*sync_mode=*/false, /*quiet=*/true),
              "async mock MarketHost init succeeds");
        check(ec::market_request_refresh() == 1, "async failing refresh requested");
        async_host.poll();
        {
            const auto t0 = std::chrono::steady_clock::now();
            while (async_host.busy() && since_ms(t0) < 5000) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        async_host.poll();
        check(ec::market_get_state() == ec::kMarketError && ec::market_get_last_error() == ec::kMarketErrNetwork,
              "async refresh via set_http_transport(failing_mock) fails cleanly");
        async_host.set_http_transport(mock);
        check(ec::market_request_refresh() == 1, "async succeeding refresh requested after swap");
        async_host.poll();
        {
            const auto t0 = std::chrono::steady_clock::now();
            while (async_host.busy() && since_ms(t0) < 5000) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        async_host.poll();
        check(ec::market_get_state() == ec::kMarketReady && ec::market_entry_count() == 2,
              "async refresh succeeds after swapping HttpTransport");

        ec_lb_reset();
        ec_market_clear_entries();
        ec_set_bootloader_mode(0);
    }
#endif

    // ---- EP-16+ console shell selection precedence: CLI > EMBER_POCKET_CONSOLE > // @cart.shell: > Pocket ----
    {
        using ember::shell::Border;
        using ember::shell::ShellKind;
        using ember::shell::WindowSize;

        ShellKind k = ShellKind::Plus;
        check(parse_shell_kind("pocket", k) && k == ShellKind::Pocket, "parse_shell_kind pocket");
        check(parse_shell_kind("plus", k) && k == ShellKind::Plus, "parse_shell_kind plus");
        check(!parse_shell_kind("bogus", k) && !parse_shell_kind("", k) && !parse_shell_kind("PLUS", k),
              "parse_shell_kind rejects invalid values");
        check(std::strcmp(shell_kind_name(ShellKind::Pocket), "pocket") == 0, "shell_kind_name pocket");
        check(std::strcmp(shell_kind_name(ShellKind::Plus), "plus") == 0, "shell_kind_name plus");

        // Precedence matrix for resolve_shell_kind
        check(resolve_shell_kind(false, ShellKind::Pocket, nullptr, "") == ShellKind::Pocket, "default shell is pocket");
        check(resolve_shell_kind(false, ShellKind::Pocket, nullptr, "plus") == ShellKind::Plus, "cart header plus selects plus");
        check(resolve_shell_kind(false, ShellKind::Pocket, nullptr, "pocket") == ShellKind::Pocket, "cart header pocket selects pocket");
        check(resolve_shell_kind(false, ShellKind::Pocket, "invalid", "plus") == ShellKind::Plus, "invalid env ignored, falls back to cart header");
        check(resolve_shell_kind(false, ShellKind::Pocket, "invalid", "") == ShellKind::Pocket, "invalid env ignored, falls back to pocket");
        check(resolve_shell_kind(false, ShellKind::Pocket, "pocket", "plus") == ShellKind::Pocket, "env pocket beats cart header plus");
        check(resolve_shell_kind(false, ShellKind::Pocket, "plus", "pocket") == ShellKind::Plus, "env plus beats cart header pocket");
        check(resolve_shell_kind(true, ShellKind::Pocket, "plus", "plus") == ShellKind::Pocket, "CLI pocket beats env plus and cart header plus");
        check(resolve_shell_kind(true, ShellKind::Plus, "pocket", "pocket") == ShellKind::Plus, "CLI plus beats env pocket and cart header pocket");

        // active_shell_for_cart parsing // @cart.shell: from cart source
        CartSource cart_plus;
        cart_plus.src = "// @cart.shell: plus\n@on_tick\nfn tick() { cls(0); }\n";
        CartSource cart_plus_caps;
        cart_plus_caps.src = "// @cart.shell: PLUS\n@on_tick\nfn tick() { cls(0); }\n";
        CartSource cart_pocket;
        cart_pocket.src = "// @cart.shell: pocket\n@on_tick\nfn tick() { cls(0); }\n";
        CartSource cart_plain;
        cart_plain.src = "@on_tick\nfn tick() { cls(0); }\n";

        check(cart_preferred_shell(cart_plus) == "plus", "cart_preferred_shell parses plus");
        check(cart_preferred_shell(cart_plus_caps) == "plus", "cart_preferred_shell parses PLUS case-insensitively");
        check(cart_preferred_shell(cart_pocket) == "pocket", "cart_preferred_shell parses pocket");
        check(cart_preferred_shell(cart_plain).empty(), "cart_preferred_shell empty when omitted");

        Options opt_auto;
        check(active_shell_for_cart(opt_auto, cart_plus) == ShellKind::Plus, "auto mode honors // @cart.shell: plus");
        check(active_shell_for_cart(opt_auto, cart_plus_caps) == ShellKind::Plus, "auto mode honors // @cart.shell: PLUS");
        check(active_shell_for_cart(opt_auto, cart_pocket) == ShellKind::Pocket, "auto mode honors // @cart.shell: pocket");
        check(active_shell_for_cart(opt_auto, cart_plain) == ShellKind::Pocket, "auto mode defaults to pocket");

        Options opt_env_plus;
        opt_env_plus.console_shell = ShellKind::Plus;
        opt_env_plus.console_shell_env = true;
        check(active_shell_for_cart(opt_env_plus, cart_pocket) == ShellKind::Plus, "env plus overrides cart pocket");

        Options opt_cli_pocket;
        opt_cli_pocket.console_shell = ShellKind::Pocket;
        opt_cli_pocket.console_shell_explicit = true;
        opt_cli_pocket.console_shell_env = true;
        check(active_shell_for_cart(opt_cli_pocket, cart_plus) == ShellKind::Pocket, "CLI pocket overrides env and cart plus");

        // initial_window_size honors console_shell for full border
        Options sz_pocket;
        sz_pocket.border = Border::Full;
        sz_pocket.console_shell = ShellKind::Pocket;
        Options sz_plus = sz_pocket;
        sz_plus.console_shell = ShellKind::Plus;
        const WindowSize wp = initial_window_size(sz_pocket, 3);
        const WindowSize wpl = initial_window_size(sz_plus, 3);
        const WindowSize exp_p = ember::shell::full_window_for_scale(3, ShellKind::Pocket);
        const WindowSize exp_pl = ember::shell::full_window_for_scale(3, ShellKind::Plus);
        check(wp.w == exp_p.w && wp.h == exp_p.h, "initial_window_size pocket matches full_window_for_scale(3, Pocket)");
        check(wpl.w == exp_pl.w && wpl.h == exp_pl.h, "initial_window_size plus matches full_window_for_scale(3, Plus)");
        check(wpl.w != wp.w || wpl.h != wp.h, "plus full window dimensions differ from pocket");
    }

    // ---- GA-POCKET-02 Paths interface: overrides, pref_path_fn injection, writable sibling fallback ----
    {
        // Save/restore XDG/HOME env vars around the pure path resolution checks
        auto getenv_str = [](const char* k) -> std::pair<bool, std::string> {
            const char* v = std::getenv(k);
            return v ? std::make_pair(true, std::string(v)) : std::make_pair(false, std::string());
        };
        auto restore_env = [](const char* k, const std::pair<bool, std::string>& old) {
#if defined(_WIN32)
            _putenv_s(k, old.first ? old.second.c_str() : "");
#else
            if (old.first) ::setenv(k, old.second.c_str(), 1);
            else ::unsetenv(k);
#endif
        };
        auto set_env = [](const char* k, const char* v) {
#if defined(_WIN32)
            _putenv_s(k, v ? v : "");
#else
            if (v) ::setenv(k, v, 1);
            else ::unsetenv(k);
#endif
        };

        const auto old_xdg = getenv_str("XDG_DATA_HOME");
        const auto old_xdg_cache = getenv_str("XDG_CACHE_HOME");
        const auto old_home = getenv_str("HOME");

        set_env("XDG_DATA_HOME", "/tmp/xdg_data_test");
        set_env("XDG_CACHE_HOME", "/tmp/xdg_cache_test");
        set_env("HOME", "/tmp/home_test");

        // Explicit overrides beat pref_path_fn and XDG/HOME
        {
            int pref_calls = 0;
            Paths p = posix_default_paths("/tmp/ov_saves", "/tmp/ov_scripts", "/tmp/ov_cache",
                                          [&]() -> std::string { ++pref_calls; return "/tmp/pref_root"; });
            check(p.saves_dir() == "/tmp/ov_saves", "Paths explicit saves_override wins");
            check(p.cache_dir() == "/tmp/ov_cache", "Paths explicit cache_override wins");
            check(p.scripts_dir() == "/tmp/ov_scripts", "Paths explicit scripts_override wins");
            check(pref_calls == 0, "Paths explicit overrides skip pref_path_fn");
        }
        // saves_override alone anchors cache_dir at parent_path() (preserving --saves-dir test isolation)
        {
            Paths p = posix_default_paths("/tmp/iso/saves", "", "",
                                          []() -> std::string { return "/tmp/pref_root"; });
            check(p.saves_dir() == "/tmp/iso/saves", "Paths saves_override kept verbatim");
            check(p.cache_dir() == "/tmp/iso", "Paths cache_dir derives from saves_override parent_path");
            Paths p_bare = posix_default_paths("saves");
            check(p_bare.cache_dir() == ".", "Paths cache_dir uses '.' when saves_override has no parent");
        }
        // pref_path_fn injection beats XDG/HOME
        {
            Paths p = posix_default_paths("", "", "", []() -> std::string { return "/tmp/pref_root"; });
            check(p.saves_dir() == "/tmp/pref_root/saves", "Paths pref_path_fn drives saves_dir");
            check(p.cache_dir() == "/tmp/pref_root", "Paths pref_path_fn drives cache_dir");
        }
        // pref_path_fn returning empty falls back to XDG_DATA_HOME / XDG_CACHE_HOME
        {
            Paths p = posix_default_paths("", "", "", []() -> std::string { return {}; });
            check(p.saves_dir() == "/tmp/xdg_data_test/ember-pocket/saves", "Paths empty pref_path_fn falls back to XDG_DATA_HOME");
            check(p.cache_dir() == "/tmp/xdg_cache_test/ember-pocket", "Paths empty pref_path_fn falls back to XDG_CACHE_HOME");
        }
        // Without XDG vars, falls back to HOME/.local/share/ember-pocket, then ./saves
        {
            set_env("XDG_DATA_HOME", nullptr);
            set_env("XDG_CACHE_HOME", nullptr);
            Paths p = posix_default_paths();
            check(p.saves_dir() == "/tmp/home_test/.local/share/ember-pocket/saves", "Paths falls back to HOME/.local/share/ember-pocket/saves");
            check(p.cache_dir() == "/tmp/home_test/.local/share/ember-pocket", "Paths cache falls back to HOME/.local/share/ember-pocket");

            set_env("HOME", nullptr);
            Paths p_min = posix_default_paths();
            check(p_min.saves_dir() == "./saves", "Paths without env falls back to ./saves");
            check(p_min.cache_dir() == ".", "Paths without env cache falls back to '.'");
        }

        restore_env("XDG_DATA_HOME", old_xdg);
        restore_env("XDG_CACHE_HOME", old_xdg_cache);
        restore_env("HOME", old_home);

        // Writable directory permits sibling .epsav; read-only directory falls back to saves_dir()
        Tmp t;
        const std::string rw_dir = t.mkdir("rw_scripts");
        const std::string saves = t.mkdir("fallback_saves");
        const std::string rw_cart = t.put("rw_scripts/my_game.ember", kHelloSrc);
        t.files.push_back(rw_dir + "/my_game.epsav");
        const Paths paths = posix_default_paths(saves, rw_dir);

        check(paths.sibling_save_path("").empty(), "sibling_save_path empty for empty cart path");
        const std::string rw_sib = paths.sibling_save_path(rw_cart);
        check(rw_sib == (fs::path(rw_dir) / "my_game.epsav").string(), "sibling_save_path returns .epsav in writable dir");
        const auto rw_target = paths.make_save_target("my_game", rw_cart, false, false, true);
        check(rw_target.prefer_sibling, "writable cart target prefers sibling");
        check(ember::linux_save::resolve_save_paths(rw_target).primary == fs::path(rw_sib),
              "writable cart resolves primary to sibling .epsav");

#if defined(__unix__)
        if (::geteuid() != 0) {
            const std::string ro_dir = t.mkdir("ro_scripts");
            const std::string ro_cart = t.put("ro_scripts/ro_game.ember", kHelloSrc);
            const std::string ro_sib = t.put("ro_scripts/ro_game.epsav", "");
            t.files.push_back(saves + "/ro_game.epsav");
            // Seed a readable sibling .epsav before making the directory read-only
            {
                int32_t seed_slots[64] = {};
                seed_slots[0] = 777;
                check(ember::linux_save::write_epsav_file(ro_sib, seed_slots, 64), "seed sibling .epsav before chmod 0555");
            }
            ::chmod(ro_dir.c_str(), 0555);

            check(paths.sibling_save_path(ro_cart).empty(), "sibling_save_path empty for read-only dir");
            const auto ro_target = paths.make_save_target("ro_game", ro_cart, false, false, true);
            check(!ro_target.prefer_sibling, "read-only cart target sets prefer_sibling=false");
            const auto ro_paths = ember::linux_save::resolve_save_paths(ro_target);
            const fs::path expected_fallback = fs::path(saves) / "ro_game.epsav";
            check(ro_paths.primary == expected_fallback, "read-only cart primary falls back to saves_dir/<id>.epsav");
            check(ro_paths.secondary_epsav == fs::path(ro_sib), "read-only cart still reads existing sibling .epsav as secondary");

            int32_t read_slots[64] = {};
            check(ember::linux_save::load_save_slots(ro_target, read_slots, 64) && read_slots[0] == 777,
                  "read-only cart loads pre-existing sibling .epsav");
            read_slots[0] = 888;
            check(ember::linux_save::save_save_slots(ro_target, read_slots, 64),
                  "read-only cart writes cleanly to fallback saves_dir()");
            int32_t reload_slots[64] = {};
            check(ember::linux_save::load_save_slots(ro_target, reload_slots, 64) && reload_slots[0] == 888,
                  "read-only cart reloads updated save from fallback saves_dir()");

            ::chmod(ro_dir.c_str(), 0755);
        }
#endif
    }

    std::printf("pocket_backend_test: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
