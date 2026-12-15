// Module search path for bare-name `link "foo" as foo;` (ROADMAP Tier 6).
//
// Resolution order (see resolve()):
//   1. an already-registered module (caller checks the ModuleRegistry first --
//      exact v0.5 behaviour, unchanged);
//   2. the configured directories, in order, for `<dir>/foo.em`.
// The resolved path is then loaded through the normal hardened .em loader
// (link_em_file + EmLoadPolicy); this header only does name vetting + lookup.
//
// Header-only and dependency-free so tests and hosts can use it directly.
#pragma once
#include <filesystem>
#include <set>
#include <string>
#include <system_error>
#include <vector>

namespace ember {

class ModuleSearchPath {
public:
    // Explicit API only (no env var): least surprise for a sandbox.
    void add_module_path(const std::string& dir) { if (!dir.empty()) dirs_.push_back(dir); }
    void clear_module_paths() { dirs_.clear(); }
    const std::vector<std::string>& module_paths() const { return dirs_; }

    // A bare module name must be non-empty, <= 128 chars and match
    // [A-Za-z0-9_-]+ (so no '/', '\\', "..", '.', ':', NUL, spaces).
    static bool valid_bare_name(const std::string& n, std::string* err = nullptr) {
        auto bad = [&](const char* m) { if (err) *err = m; return false; };
        if (n.empty()) return bad("empty module name");
        if (n.size() > 128) return bad("module name too long");
        for (unsigned char c : n) {
            bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                      (c >= '0' && c <= '9') || c == '_' || c == '-';
            if (!ok) return bad("invalid module name (only [A-Za-z0-9_-] allowed; "
                                "no path separators, '..', ':' or NUL)");
        }
        return true;
    }

    // Find `<dir>/<name>.em` in the search path. Returns true + *out on
    // success. Fails closed (with *err) on an invalid name, an in-progress
    // (circular) name, no configured path, or a miss. The result must be a
    // regular file whose canonical path stays inside the search dir.
    bool resolve(const std::string& name, std::string& out, std::string* err) {
        if (!valid_bare_name(name, err)) return false;
        if (in_progress_.count(name)) {
            if (err) *err = "circular link of module '" + name + "'";
            return false;
        }
        if (dirs_.empty()) {
            if (err) *err = "module '" + name + "' is not registered and no module path is configured";
            return false;
        }
        for (const auto& d : dirs_) {
            std::error_code ec;
            std::filesystem::path base = std::filesystem::weakly_canonical(d, ec);
            if (ec) continue;
            std::filesystem::path cand = std::filesystem::weakly_canonical(base / (name + ".em"), ec);
            if (ec) continue;
            auto rel = cand.lexically_relative(base);
            if (rel.empty() || rel.is_absolute() || *rel.begin() == "..") continue;
            if (!std::filesystem::is_regular_file(cand, ec) || ec) continue;
            out = cand.string();
            return true;
        }
        if (err) *err = "module '" + name + "' not found in module path";
        return false;
    }

    // RAII marker for cyclic-link detection around a load.
    class Guard {
    public:
        Guard(ModuleSearchPath& p, const std::string& n) : p_(p), n_(n), ok_(p.in_progress_.insert(n).second) {}
        ~Guard() { if (ok_) p_.in_progress_.erase(n_); }
        bool ok() const { return ok_; }
    private:
        ModuleSearchPath& p_; std::string n_; bool ok_;
    };

private:
    std::vector<std::string> dirs_;
    std::set<std::string> in_progress_;
};

}  // namespace ember
