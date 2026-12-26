// console/native/pocket_backend.hpp - which backend runs a cart (docs/planning/plan_CONSOLE_JIT.md D1(b), 4.8).
//
// User decision 2026-12-20: "They NEED TO USE JIT". Native frontends run every cart on the JIT except
//   * community Market carts (unsigned third-party source; D1(b)) and carts whose Market record cannot be read,
//   * a cart the JIT quarantine holds (pocket_jit_guard.hpp), and
//   * everything when --interp / EMBER_POCKET_INTERP=1 is given.
// The choice is made per load at one choke point (load_cart_into_core), because ec_set_backend is sticky. SDL-free.
#pragma once

#include "pocket_host.hpp"

#include <filesystem>
#include <string>

namespace ember::pocket {

class JitGuard;

// What <dir>/.market_meta.json says about `slug`. No file, or no record for the slug: None. A file that does not parse
// as a JSON object, or a record that is not an object: Unreadable (fail closed). `official: true`: Official only when the record
// carries its proof and both the record and the file on disk check against the pinned (or test) key; any other record: Community. A folder with a
// damage marker: Community for a game without a record.
// Two files are read: this client's own .market_meta.json and .market_meta.export.json, which an export made by the page brings (unpacking an export never replaces
// the first). A record in either that proves official makes the game Official; either file unreadable: Unreadable.
MarketRecord market_record_for(const std::filesystem::path& dir, const std::string& slug);

// Whether a game of the Market under a built-in game's name uses that game's save slot: its record says official and `checked` (market_record_for of the same game) is
// Official, or the record was made before it kept a proof (an older install keeps its saves where they are). A record whose proof does not check out does not.
bool market_shares_builtin_save(const std::filesystem::path& dir, const std::string& slug, MarketRecord checked);

// The words of an installed official game as its record keeps them: shown only when the second signature covers exactly them (and the first signature of the record checks out);
// otherwise `shown` is false and every word is empty.
struct MarketRecordWords {
    bool shown = false;
    std::string title, author, tag, summary, changelog;
};
MarketRecordWords market_record_words(const std::filesystem::path& dir, const std::string& slug);

struct BackendPolicy {
    bool force_interp = false;
    std::string force_reason;       // "--interp" or "EMBER_POCKET_INTERP=1"
    bool jit_retry = false;         // --jit-retry: ignore the quarantine
    std::string jit_level_spec = "0";   // the code generation level a JIT load is made at (codegen.hpp: 0, 1, 2 or option words): --jit-level,
                                        // else EMBER_JIT_LEVEL, else the build's default; pocket_main resolves it. See level_spec below.
    std::string scripts_dir;        // for catalog carts, which carry no record of their own
    std::string market_install_dir;
    JitGuard* guard = nullptr;
};

struct BackendChoice {
    bool jit = false;
    std::string reason;             // why the interpreter (empty on the JIT)
    std::string level_spec = "0";   // on the JIT: the level to make the load at. The policy's, except "0" for a cart a crash above level 0
                                    // moved to level 0 (JitGuard::level0_only), whatever --jit-level says (not with --jit-retry)
};
// The level number a spec stands for, for the guard's marker: 0 for "0", 1 for "1", 2 for "2", 3 for a list of option words.
int jit_level_of_spec(const std::string& spec);

// The order (first match wins): force_interp; embedded (our own binary); a file named on the command line; a Community or
// Unreadable record (the cart's own, or for a catalog cart the one in scripts_dir / market_install_dir); the quarantine
// unless jit_retry; otherwise the JIT (official Market carts, disk carts with no record, the bootloader override).
BackendChoice choose_backend(const CartSource& cart, const BackendPolicy& p);
// The same with the process-wide policy pocket_main fills in.
BackendChoice choose_backend(const CartSource& cart);
// Step 4 of the order: the cart's record is Community or Unreadable.
bool is_community_market_cart(const CartSource& cart, const BackendPolicy& p);

BackendPolicy& backend_policy();   // the process-wide policy (g_policy)
JitGuard& jit_guard();             // the process-wide quarantine guard pocket_main initialises

}  // namespace ember::pocket
