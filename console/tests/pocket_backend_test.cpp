// pocket_backend_test - which backend runs a cart (console/native/pocket_backend.hpp, docs/planning/plan_CONSOLE_JIT.md D1(b)),
// the Market install order the trust rule depends on, and the packaged ANS13 scripts/ layout. SDL-free; runs under QEMU too.
#include "pocket_backend.hpp"
#include "pocket_host.hpp"
#include "pocket_jit_guard.hpp"
#include "market_client.hpp"
#include "ember_console.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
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
        direct.market_record = MarketRecord::Community;   // even a stray record cannot affect a file named on the command line
        check(choose_backend(direct, p).jit, "direct file -> jit");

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

    std::printf("pocket_backend_test: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
