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

MarketRecord market_record_for(const fs::path& dir, const std::string& slug) {
    if (dir.empty() || slug.empty()) return MarketRecord::None;
    const fs::path meta_path = dir / ".market_meta.json";
    std::error_code mec;
    // A folder whose record file was damaged keeps its games without a record on the interpreter (ember::linux_market::move_damaged_record_aside).
    const bool marked = fs::exists(ember::linux_market::market_damage_marker(dir), mec) && !mec;
    std::ifstream in(meta_path, std::ios::binary);
    if (!in) {
        // Only a file that is absent means "no record"; one that exists but cannot be opened (EACCES, EIO) fails closed.
        std::error_code ec;
        const bool exists = fs::exists(meta_path, ec);
        if (!ec && !exists) return marked ? MarketRecord::Community : MarketRecord::None;
        return MarketRecord::Unreadable;
    }
    const std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    ember::linux_market::JsonVal root;
    if (!ember::linux_market::JsonParser(raw).parse(root) || root.type != ember::linux_market::JsonVal::Obj)
        return MarketRecord::Unreadable;
    const ember::linux_market::JsonVal* rec = root.get(slug);
    if (!rec) return marked ? MarketRecord::Community : MarketRecord::None;
    if (rec->type != ember::linux_market::JsonVal::Obj) return MarketRecord::Unreadable;
    if (!rec->bool_or("official", false)) return MarketRecord::Community;
    // "Official" is a signature check made again on every read: both the record and the file on disk must be what the Market signed.
    const ember::linux_market::MarketMetaRecord mr = ember::linux_market::market_record_from_json(*rec);
    if (!mr.proof.present()) {
        say_once("old:" + dir.string() + "/" + slug, "MARKET RECORD slug=" + slug + ": an older record without its proof is a community record (interpreter) until the Market catalog is read again and renews it");
        return MarketRecord::Community;
    }
    std::string have;
    if (!ember::linux_market::market_file_sha256(dir / (slug + ".ember"), &have)) return MarketRecord::Community;
    ember::console::MarketRecordClaim claim;
    claim.kind = mr.proof.kind;
    claim.slug = slug;
    claim.version = mr.version;
    claim.version_code = mr.version_code;
    claim.min_runtime_version = mr.proof.min_runtime_version;
    claim.icon_sha256_hex = mr.proof.icon_sha256;
    claim.pubkey_hex = mr.proof.pubkey;
    claim.sig_hex = mr.proof.signature;
    if (have != mr.proof.sha256 || !ember::console::market_record_signature_ok(claim, have)) {
        say_once("bad:" + dir.string() + "/" + slug + ":" + have, "MARKET RECORD slug=" + slug + ": the record or the file does not match the signature; the game runs as a community game (interpreter)");
        return MarketRecord::Community;
    }
    return MarketRecord::Official;
}

MarketRecordWords market_record_words(const fs::path& dir, const std::string& slug) {
    MarketRecordWords out;
    ember::linux_market::MarketMetaRecord mr;
    if (!ember::linux_market::market_read_record(dir, slug, &mr) || !mr.official || !mr.proof.present() || mr.meta_signature.empty()) return out;
    if (market_record_for(dir, slug) != MarketRecord::Official) return out;
    ember::console::MarketRecordClaim claim;
    claim.kind = mr.proof.kind; claim.slug = slug; claim.version = mr.version; claim.version_code = mr.version_code;
    claim.min_runtime_version = mr.proof.min_runtime_version; claim.icon_sha256_hex = mr.proof.icon_sha256;
    claim.pubkey_hex = mr.proof.pubkey; claim.sig_hex = mr.proof.signature;
    ember::console::MarketRecordWords w;
    w.title = mr.proof.title; w.author = mr.proof.author; w.tag = mr.proof.tag; w.summary = mr.proof.summary;
    w.changelog = mr.proof.changelog; w.shell = mr.proof.shell; w.meta_sig_hex = mr.meta_signature;
    if (!ember::console::market_record_words_ok(claim, mr.proof.sha256, w)) {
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
