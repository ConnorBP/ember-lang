// market_words_test - the native Market client and the second signature of a release (the one over its title, author, tag, summary, changelog and shell):
// console/native/market_client.hpp (fetched_entry_from_json, add_fetched_entry, the record in .market_meta.json) with the console's own check (console/core/console_market.cpp).
// The catalog is console/tests/market_words_fixture.cjs (node makes a key on the spot, never the real one, and signs every case); console/tests/market_words_test.cjs is the web twin and
// reads the same catalog. Right: official as today. Missing (an older entry): official as today. Present but wrong: not official, a line on stderr, the record says so.
// Environment: MARKET_WORDS_NODE (the node program) and MARKET_WORDS_REPO (the repository); without them the test says it is skipped.
#include "pocket_backend.hpp"
#include "market_client.hpp"
#include "console_catalog.hpp"
#include "ember_console.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>
#include <sys/stat.h>
#include <unistd.h>

using namespace ember::linux_market;
namespace fs = std::filesystem;

static int g_fail = 0, g_checks = 0;
static void check(bool ok, const std::string& what) { ++g_checks; if (!ok) { ++g_fail; std::printf("FAIL %s\n", what.c_str()); } }
static void control(bool caught, const std::string& what) { ++g_checks; if (caught) std::printf("control %s: caught\n", what.c_str()); else { ++g_fail; std::printf("FAIL control not caught: %s\n", what.c_str()); } }

static std::string slurp(const fs::path& p) { std::ifstream f(p, std::ios::binary); return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()); }
static bool parse(const std::string& text, JsonVal& out) { return JsonParser(text).parse(out) && out.type == JsonVal::Obj; }
static bool has_sig(const std::string& text) { return text.find("meta_signature") != std::string::npos; }
static std::vector<fs::path> g_made;
static std::string mkdtemp_dir(const char* what) {
    std::string t = std::string("/tmp/market_words_") + what + ".XXXXXX";
    std::vector<char> b(t.begin(), t.end()); b.push_back(0);
    if (!mkdtemp(b.data())) { std::printf("FAIL mkdtemp\n"); std::exit(2); }
    return b.data();
}

int main() {
    const char* node = std::getenv("MARKET_WORDS_NODE");
    const char* repo = std::getenv("MARKET_WORDS_REPO");
    if (!node || !*node || !repo || !*repo) { std::printf("market_words_test: skipped (no node program: MARKET_WORDS_NODE and MARKET_WORDS_REPO are not set)\nmarket_words_test: PASS (0 checks)\n"); return 0; }
    const std::string out = mkdtemp_dir("fixture");
    const std::string cmd = std::string("'") + node + "' '" + repo + "/console/tests/market_words_fixture.cjs' '" + out + "'";
    if (std::system(cmd.c_str()) != 0) { std::printf("FAIL the fixture could not be made\n"); return 1; }
    JsonVal index, expect;
    check(parse(slurp(out + "/index.json"), index) && parse(slurp(out + "/expect.json"), expect), "the catalog and the expectations parse");
    const std::string pubkey = slurp(out + "/pubkey.txt");
    uint8_t key[32];
    check(pubkey.size() == 64, "the test key is 64 hex digits");
    for (int i = 0; i < 32 && pubkey.size() == 64; ++i) key[i] = uint8_t(std::stoi(pubkey.substr(size_t(i) * 2, 2), nullptr, 16));
    const std::string cart = slurp(out + "/cart.ember");

    const JsonVal* arr = index.get("carts");
    check(arr && arr->type == JsonVal::Arr && !arr->aval.empty(), "the catalog has releases");
    if (!arr) return 1;
    const std::string dir = mkdtemp_dir("record");
    // an older record, made before the second signature existed: kept as it was by every later write
    {
        std::ofstream f(dir + "/.market_meta.json", std::ios::binary);
        f << "{\n  \"old_cart\": { \"version\": \"1.0.0\", \"version_code\": 3, \"official\": true }\n}\n";
    }
    for (int pass = 0; pass < 2; ++pass) {   // pass 1: no test key (the control: the first signature alone decides what is official; the words are not looked at)
        ec_market_clear_entries();
        ec_market_set_dev_pubkey(pass == 0 ? key : nullptr);
        int right = 0, none = 0, wrong = 0;
        for (const JsonVal& item : arr->aval) {
            const FetchedEntry fe = fetched_entry_from_json(item);
            const JsonVal* want = expect.get(fe.slug);
            if (!want) { check(false, fe.slug + ": has an expectation"); continue; }
            FetchedEntry kept;
            const int idx = add_fetched_entry(fe, &kept);
            check(idx >= 0, fe.slug + ": listed");
            if (idx < 0) continue;
            const bool official = ec_market_entry_official(idx) == 1;
            if (pass == 1) { control(!official && kept.meta_signature.empty(), fe.slug + ": without the test key it is not official and keeps nothing"); continue; }
            const bool want_official = want->bool_or("official", false), want_kept = want->bool_or("kept", false);
            check(official == want_official, fe.slug + ": official is " + (want_official ? "yes" : "no"));
            check(kept.meta_signature == (want_kept ? fe.meta_signature : std::string()), fe.slug + ": the second signature is " + (want_kept ? "kept" : "not kept"));
            if (want_kept) ++right; else if (want_official) ++none; else ++wrong;
            // the record of an install: the second signature only for an official release whose second signature checked out; the readers of the file all still read it
            const std::vector<uint8_t> src(cart.begin(), cart.end()), no_icon;
            const std::string slug = fe.slug;
            const MarketProof proof = market_proof_of(kept);
            check(install_cart_files(dir, slug, src, no_icon, fe.version, fe.version_code, official, 0, kept.meta_signature, &proof), fe.slug + ": the record is written");
            const std::string text = slurp(dir + "/.market_meta.json");
            JsonVal rec_root;
            check(parse(text, rec_root), fe.slug + ": the record file is JSON");
            const JsonVal* rec = rec_root.get(slug);
            check(rec && rec->type == JsonVal::Obj && rec->bool_or("official", false) == official, fe.slug + ": the record says official " + (official ? "yes" : "no"));
            check(rec && rec->str_or("meta_signature", "") == (want_kept ? fe.meta_signature : std::string()), fe.slug + ": the record " + (want_kept ? "keeps" : "has no") + " second signature");
            check(ember::pocket::market_record_for(dir, slug) == (official ? ember::pocket::MarketRecord::Official : ember::pocket::MarketRecord::Community), fe.slug + ": the JIT trust rule reads the record the same way");
            check(is_market_cart_official(dir, slug) == official, fe.slug + ": is_market_cart_official agrees");
            // the words kept with the record are shown only when the second signature covers them (an entry whose words had no signature has none to show)
            check(ember::pocket::market_record_words(dir, slug).shown == want_kept, fe.slug + ": the words of the record are " + (want_kept ? "shown" : "not shown"));
        }
        if (pass == 0) {
            check(right >= 2 && none >= 2 && wrong >= 8, "the catalog has right, missing and wrong second signatures (" + std::to_string(right) + ", " + std::to_string(none) + ", " + std::to_string(wrong) + ")");
            // the older record is still there, and every reader still reads the file with the new key in it
            const std::string text = slurp(dir + "/.market_meta.json");
            check(text.find("\"old_cart\": { \"version\": \"1.0.0\", \"version_code\": 3, \"official\": true }") != std::string::npos && !has_sig(text.substr(0, text.find("\"words_"))), "an older record without the key is written back as it was");
            check(ember::pocket::market_record_for(dir, "old_cart") == ember::pocket::MarketRecord::Community, "the JIT trust rule reads an older record (no proof) as a community record");
            // the console's own reader of the file (the catalog of the games folder: plain text walk): a record with the key in it and one without
            ember::console::catalog_set_scripts_dir(dir.c_str());
            int found = 0;
            for (const char* slug : {"words_ok", "words_none", "words_title"}) {
                const int ci = ember::console::catalog_find_by_name(slug, std::strlen(slug));
                const ember::console::CatalogEntry* ce = ci >= 0 ? ember::console::catalog_at(ci) : nullptr;
                const bool want_official = std::strcmp(slug, "words_title") != 0;
                if (ce && ce->market_record && ce->market_official == want_official) ++found;
            }
            check(found == 3, "the catalog reads the records that carry the second signature (and one that does not) as official or not (" + std::to_string(found) + " of 3)");
        }
    }
    ec_market_clear_entries();
    ec_market_set_dev_pubkey(nullptr);
    if (g_fail) { std::printf("market_words_test: FAIL (%d of %d checks)\n", g_fail, g_checks); return 1; }
    std::printf("market_words_test: PASS (%d checks)\n", g_checks);
    return 0;
}
