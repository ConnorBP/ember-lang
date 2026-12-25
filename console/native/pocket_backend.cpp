// console/native/pocket_backend.cpp - see pocket_backend.hpp.
#include "pocket_backend.hpp"

#include "market_client.hpp"
#include "pocket_jit_guard.hpp"

#include <fstream>
#include <iterator>

namespace fs = std::filesystem;

namespace ember::pocket {

MarketRecord market_record_for(const fs::path& dir, const std::string& slug) {
    if (dir.empty() || slug.empty()) return MarketRecord::None;
    const fs::path meta_path = dir / ".market_meta.json";
    std::ifstream in(meta_path, std::ios::binary);
    if (!in) {
        // Only a file that is absent means "no record"; one that exists but cannot be opened (EACCES, EIO) fails closed.
        std::error_code ec;
        const bool exists = fs::exists(meta_path, ec);
        return (!ec && !exists) ? MarketRecord::None : MarketRecord::Unreadable;
    }
    const std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    ember::linux_market::JsonVal root;
    if (!ember::linux_market::JsonParser(raw).parse(root) || root.type != ember::linux_market::JsonVal::Obj)
        return MarketRecord::Unreadable;
    const ember::linux_market::JsonVal* rec = root.get(slug);
    if (!rec) return MarketRecord::None;
    if (rec->type != ember::linux_market::JsonVal::Obj) return MarketRecord::Unreadable;
    return rec->bool_or("official", false) ? MarketRecord::Official : MarketRecord::Community;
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
