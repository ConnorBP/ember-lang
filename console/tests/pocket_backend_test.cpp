// pocket_backend_test - which backend runs a cart (console/native/pocket_backend.hpp, docs/planning/plan_CONSOLE_JIT.md D1(b)),
// the Market install order the trust rule depends on, and the packaged ANS13 scripts/ layout. SDL-free; runs under QEMU too.
#include "pocket_backend.hpp"
#include "pocket_host.hpp"
#include "pocket_jit_guard.hpp"
#include "market_client.hpp"
#include "blob_store.hpp"
#include "console_blob.hpp"
#include "ember_console.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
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
#if defined(__unix__)
    status_tests::check_worker();   // the handheld status bar's worker, one pass at a time
#endif
    // ---- each kind of cart ----
    {
        Tmp t;
        const std::string scripts = t.mkdir("scripts");
        t.put("scripts/plain.ember", kHelloSrc);                 // no record at all
        t.put("scripts/offi.ember", kHelloSrc);
        t.put("scripts/comm.ember", kHelloSrc);
        t.put("scripts/last_ember.ember", kHelloSrc);            // same name as an embedded cart
        t.put("scripts/launcher.ember", kHelloSrc);              // a bootloader override
        t.put("scripts/.market_meta.json",
              "{\"offi\":{\"version\":\"1.0.0\",\"version_code\":1,\"official\":true},"
              "\"comm\":{\"version\":\"1.0.0\",\"version_code\":1,\"official\":false},"
              "\"last_ember\":{\"version\":\"1.0.0\",\"version_code\":1,\"official\":false}}");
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
        check(market_record_for(scripts, "a") == MarketRecord::Official, "market_record_for: official true");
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
        t.put("scripts/comm.ember", kHelloSrc);
        t.put("scripts/offi.ember", kHelloSrc);
        t.put("scripts/.market_meta.json",
              "{\"comm\":{\"version\":\"1.0.0\",\"version_code\":1,\"official\":false},"
              "\"offi\":{\"version\":\"1.0.0\",\"version_code\":1,\"official\":true}}");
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
        check(!ember::linux_market::install_cart_files(dir, slug, new_src, icon, "1.0.0", 1, true, 1), "fail_after=1 reports the failure");
        check(market_record_for(dir, slug) == MarketRecord::Community && !fs::exists(cart),
              "crash after the provisional record: community, and no cart on disk");
        check(!ember::linux_market::install_cart_files(dir, slug, new_src, icon, "1.0.0", 1, true, 2), "fail_after=2 reports the failure");
        check(market_record_for(dir, slug) == MarketRecord::Community && read_cart() == "new\n",
              "crash after the cart is written: the record is still community (never official before the flag step)");
        check(ember::linux_market::install_cart_files(dir, slug, new_src, icon, "1.0.0", 1, true), "a complete install succeeds");
        check(market_record_for(dir, slug) == MarketRecord::Official && read_cart() == "new\n", "complete: official record and the new bytes");

        // community -> official upgrade over old community source, interrupted at each step
        const std::vector<uint8_t> comm_src = {'o', 'l', 'd', '\n'};
        (void)ember::linux_market::install_cart_files(dir, slug, comm_src, icon, "0.9.0", 1, false);
        check(market_record_for(dir, slug) == MarketRecord::Community && read_cart() == "old\n", "community install: community record, old bytes");
        (void)ember::linux_market::install_cart_files(dir, slug, new_src, icon, "1.0.0", 2, true, 1);
        check(market_record_for(dir, slug) == MarketRecord::Community && read_cart() == "old\n",
              "upgrade interrupted after step 1: still community over the old community bytes");
        (void)ember::linux_market::install_cart_files(dir, slug, new_src, icon, "1.0.0", 2, true, 2);
        check(market_record_for(dir, slug) == MarketRecord::Community && read_cart() == "new\n",
              "upgrade interrupted after step 2: new bytes, still community");
        // official -> community replacement interrupted after the record: never official over community bytes
        (void)ember::linux_market::install_cart_files(dir, slug, new_src, icon, "1.0.0", 2, true);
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
        (void)lm::install_cart_files(dir, "offi", src, icon, "1.0.0", 5, true);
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
        // a record file that does not parse is left alone: no install rebuilds it, the directory stays fail-closed
        for (const char* damage : {"", "{ not json", "[1]", "{\"bad\": 5}", "{\"a\":{\"official\":false},\"b\":7}"}) {
            Tmp t;
            const std::string dir = t.mkdir("market");
            t.files.push_back(dir + "/other.ember");
            t.files.push_back(dir + "/comm.ember");
            t.put("market/.market_meta.json", damage);
            check(!lm::install_cart_files(dir, "other", src, icon, "1.0.0", 1, true),
                  std::string("install over an unreadable record file is refused (") + damage + ")");
            check(slurp(dir + "/.market_meta.json") == damage, "the unreadable record file is left untouched");
            check(!fs::exists(dir + "/other.ember"), "no cart is written when the record file is unreadable");
            BackendPolicy p;
            p.scripts_dir = dir;
            t.put("market/comm.ember", kHelloSrc);
            CartSource cs = disk_cart(dir, "comm");
            if (std::string(damage).find("\"bad\"") == std::string::npos && std::string(damage).find("\"b\"") == std::string::npos)
                check(!choose_backend(cs, p).jit, std::string("a file that does not parse keeps the directory on the interpreter (") + damage + ")");
        }
        // the sequence from the review: community, a version that used to break the file, then another install
        {
            Tmp t;
            const std::string dir = t.mkdir("market");
            for (const char* n : {"older", "comm", "third"}) t.files.push_back(dir + "/" + n + ".ember");
            t.files.push_back(dir + "/.market_meta.json");
            check(lm::install_cart_files(dir, "older", src, icon, "0.1.0", 1, false), "older installs");
            check(!lm::install_cart_files(dir, "comm", src, icon, "1\"", 1, false), "comm with version 1\" is refused");
            check(lm::install_cart_files(dir, "third", src, icon, "1.0.0", 1, true), "third installs");
            check(market_record_for(dir, "older") == MarketRecord::Community, "older keeps its community record");
            check(market_record_for(dir, "third") == MarketRecord::Official, "third is official");
        }
        // a provisional record that cannot be written aborts the install before the cart write
        {
            Tmp t;
            const std::string dir = t.mkdir("market");
            t.files.push_back(dir + "/game.ember");
            t.files.push_back(dir + "/.market_meta.json");
            check(lm::install_cart_files(dir, "game", src, icon, "1.0.0", 1, true), "official install");
            const std::string blocker = t.mkdir("market/.market_meta.json.tmp");
            (void)blocker;
            const std::vector<uint8_t> comm = {'c', 'o', 'm', 'm', '\n'};
            check(!lm::install_cart_files(dir, "game", comm, icon, "0.9.0", 2, false), "install fails when the provisional record cannot be written");
            check(slurp(dir + "/game.ember") == "x\n", "the cart bytes are untouched when the provisional record failed");
            check(market_record_for(dir, "game") == MarketRecord::Official, "and the record still describes those bytes");
        }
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
#endif

    std::printf("pocket_backend_test: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
