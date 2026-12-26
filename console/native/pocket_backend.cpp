// console/native/pocket_backend.cpp - see pocket_backend.hpp.
#include "pocket_backend.hpp"

#include "console_market.hpp"
#include "market_client.hpp"
#include "pocket_jit_guard.hpp"

#include <cstdio>
#include <fstream>
#include <iterator>
#include <mutex>
#include <set>

namespace fs = std::filesystem;

namespace ember::pocket {

namespace {
// One line on stderr per slug and reason (a start asks again for every cart of the folder).
void say_once(const std::string& key, const std::string& line) {
    static std::mutex mtx;
    static std::set<std::string> seen;
    std::lock_guard<std::mutex> lk(mtx);
    if (seen.insert(key).second) std::fprintf(stderr, "%s\n", line.c_str());
}
}  // namespace

namespace {
using ember::linux_market::MarketMetaRecord;
using ember::linux_market::RecordLookup;

ember::console::MarketRecordClaim claim_of(const std::string& slug, const MarketMetaRecord& mr) {
    ember::console::MarketRecordClaim claim;
    claim.kind = mr.proof.kind;
    claim.slug = slug;
    claim.version = mr.version;
    claim.version_code = mr.version_code;
    claim.min_runtime_version = mr.proof.min_runtime_version;
    claim.icon_sha256_hex = mr.proof.icon_sha256;
    claim.pubkey_hex = mr.proof.pubkey;
    claim.sig_hex = mr.proof.signature;
    return claim;
}

// One record that says official: true when it carries its proof and both the record and the file on disk are what the Market signed. `have` is the hash of the file
// (computed once per call of market_record_for, on the first record that needs it; empty: not read yet, "-": the file cannot be read).
bool record_proves_official(const fs::path& dir, const std::string& slug, const MarketMetaRecord& mr, std::string* have) {
    if (!mr.official) return false;
    if (!mr.proof.present()) {
        say_once("old:" + dir.string() + "/" + slug, "MARKET RECORD slug=" + slug + ": an older record without its proof is a community record (interpreter) until the Market catalog is read again and renews it");
        return false;
    }
    if (have->empty() && !ember::linux_market::market_file_sha256(dir / (slug + ".ember"), have)) *have = "-";
    if (*have == "-") return false;
    if (*have != mr.proof.sha256 || !ember::console::market_record_signature_ok(claim_of(slug, mr), *have)) {
        say_once("bad:" + dir.string() + "/" + slug + ":" + *have, "MARKET RECORD slug=" + slug + ": the record or the file does not match the signature; the game runs as a community game (interpreter)");
        return false;
    }
    return true;
}

// What the record files of `dir` say about `slug`: the verdict and, when it is Official, the record that proved it.
MarketRecord read_records(const fs::path& dir, const std::string& slug, MarketMetaRecord* proved) {
    if (dir.empty() || slug.empty()) return MarketRecord::None;
    MarketMetaRecord recs[2];
    bool found[2] = {false, false};
    for (int i = 0; i < 2; ++i) {
        const RecordLookup l = ember::linux_market::market_lookup_record(dir / ember::linux_market::kMarketRecordFiles[i], slug, &recs[i]);
        if (l == RecordLookup::Unreadable) return MarketRecord::Unreadable;   // either file: fail closed for the whole folder
        found[i] = l == RecordLookup::Found;
    }
    // "Official" is a signature check made again on every read. A record that proves it speaks for the bytes on disk whichever file it is in; any other record makes the
    // game a community game.
    std::string have;
    for (int i = 0; i < 2; ++i) {
        if (found[i] && record_proves_official(dir, slug, recs[i], &have)) {
            if (proved) *proved = recs[i];
            return MarketRecord::Official;
        }
    }
    if (found[0] || found[1]) return MarketRecord::Community;
    // A folder whose record file was damaged keeps its games without a record on the interpreter (ember::linux_market::move_damaged_record_aside).
    std::error_code mec;
    const bool marked = fs::exists(ember::linux_market::market_damage_marker(dir), mec) && !mec;
    return marked ? MarketRecord::Community : MarketRecord::None;
}
}  // namespace

MarketRecord market_record_for(const fs::path& dir, const std::string& slug) {
    return read_records(dir, slug, nullptr);
}

bool market_shares_builtin_save(const fs::path& dir, const std::string& slug, MarketRecord checked) {
    if (dir.empty() || slug.empty()) return false;
    for (const char* file : ember::linux_market::kMarketRecordFiles) {
        MarketMetaRecord mr;
        if (ember::linux_market::market_lookup_record(dir / file, slug, &mr) != RecordLookup::Found || !mr.official) continue;
        if (checked == MarketRecord::Official || !mr.proof.present()) return true;
    }
    return false;
}

MarketRecordWords market_record_words(const fs::path& dir, const std::string& slug) {
    MarketRecordWords out;
    MarketMetaRecord mr;
    if (read_records(dir, slug, &mr) != MarketRecord::Official || mr.meta_signature.empty()) return out;
    ember::console::MarketRecordWords w;
    w.title = mr.proof.title; w.author = mr.proof.author; w.tag = mr.proof.tag; w.summary = mr.proof.summary;
    w.changelog = mr.proof.changelog; w.shell = mr.proof.shell; w.meta_sig_hex = mr.meta_signature;
    if (!ember::console::market_record_words_ok(claim_of(slug, mr), mr.proof.sha256, w)) {
        say_once("words:" + dir.string() + "/" + slug, "MARKET RECORD slug=" + slug + ": the words of the record do not match their signature; the game is shown without them");
        return out;
    }
    out.shown = true;
    out.title = mr.proof.title; out.author = mr.proof.author; out.tag = mr.proof.tag; out.summary = mr.proof.summary; out.changelog = mr.proof.changelog;
    return out;
}

BackendPolicy& backend_policy() {
    static BackendPolicy g_policy;
    return g_policy;
}

JitGuard& jit_guard() {
    static JitGuard g_guard;
    return g_guard;
}

namespace {

// The record that applies to `cart`: its own, or (a catalog cart has none) the one under its id in the cart directories.
MarketRecord effective_record(const CartSource& cart, const BackendPolicy& p) {
    if (cart.market_record != MarketRecord::None) return cart.market_record;
    if (cart.from_embedded || cart.from_direct_file || cart.id.empty()) return MarketRecord::None;
    MarketRecord worst = MarketRecord::None;
    for (const std::string* dir : {&p.scripts_dir, &p.market_install_dir}) {
        if (dir->empty()) continue;
        const MarketRecord r = market_record_for(fs::path(*dir), cart.id);
        if (r == MarketRecord::Unreadable) return r;
        if (r == MarketRecord::Community) worst = r;
        else if (r == MarketRecord::Official && worst == MarketRecord::None) worst = r;
    }
    return worst;
}

}  // namespace

bool is_community_market_cart(const CartSource& cart, const BackendPolicy& p) {
    const MarketRecord r = effective_record(cart, p);
    return r == MarketRecord::Community || r == MarketRecord::Unreadable;
}

namespace {
// A load that runs on the JIT, and the level it is made at.
BackendChoice jit_choice(const CartSource& cart, const BackendPolicy& p) {
    BackendChoice c;
    c.jit = true;
    c.level_spec = p.jit_level_spec;
    if (p.guard && !p.jit_retry && p.guard->level0_only(jit_key(cart.id, cart.src))) c.level_spec = "0";
    return c;
}
}  // namespace

BackendChoice choose_backend(const CartSource& cart, const BackendPolicy& p) {
    BackendChoice c;
    if (p.force_interp) { c.reason = p.force_reason.empty() ? "--interp" : p.force_reason; return c; }
    if (cart.from_embedded) return jit_choice(cart, p);            // our own binary: checked before any record
    // a file the user named on the command line: the record beside it (resolve_cart_request) is the only one that counts
    const MarketRecord r = cart.from_direct_file ? cart.market_record : effective_record(cart, p);
    if (cart.from_direct_file && r != MarketRecord::Community && r != MarketRecord::Unreadable) return jit_choice(cart, p);
    if (r == MarketRecord::Community) { c.reason = "community market cart"; return c; }
    if (r == MarketRecord::Unreadable) { c.reason = "market record unreadable"; return c; }
    if (p.guard && !p.jit_retry) {
        std::string why;
        if (p.guard->quarantined(jit_key(cart.id, cart.src), &why)) { c.reason = why; return c; }
    }
    return jit_choice(cart, p);
}

int jit_level_of_spec(const std::string& spec) {
    if (spec == "0" || spec == "1" || spec == "2") return spec[0] - '0';
    return spec.empty() || spec == "none" ? 0 : 3;
}

BackendChoice choose_backend(const CartSource& cart) { return choose_backend(cart, backend_policy()); }

}  // namespace ember::pocket
