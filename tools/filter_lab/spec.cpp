// filter_lab spec (.flab) parser and runner.
#include "lab.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace flab {

std::string Directive::get(const std::string& k, const std::string& dflt) const {
    for (auto& e : kv) if (e.key == k) return e.val;
    return dflt;
}
bool Directive::has(const std::string& k) const {
    for (auto& e : kv) if (e.key == k) return true;
    return false;
}

bool parse_spec_file(const std::string& path, std::vector<Directive>& out, std::string& err) {
    std::ifstream in(path);
    if (!in) { err = "cannot open spec: " + path; return false; }
    std::string line;
    int n = 0;
    while (std::getline(in, line)) {
        ++n;
        // `#` starts a comment at the start of a line or after whitespace (`slope#2` in `expect` is not one)
        for (std::size_t q = 0; q < line.size(); ++q)
            if (line[q] == '#' && (q == 0 || std::isspace(static_cast<unsigned char>(line[q - 1])))) { line.resize(q); break; }
        std::istringstream ss(line);
        std::vector<std::string> tok;
        std::string t;
        while (ss >> t) tok.push_back(t);
        if (tok.empty()) continue;
        Directive d;
        d.line = n;
        d.file = path;
        std::size_t i = 0;
        if (tok[0] == "[quick]" || tok[0] == "[full]") { d.tier = tok[0].substr(1, tok[0].size() - 2); i = 1; }
        if (i >= tok.size()) { err = fmt("%s:%d: tier prefix without a directive", path.c_str(), n); return false; }
        d.verb = tok[i++];
        for (; i < tok.size(); ++i) {
            auto eq = tok[i].find('=');
            // `set` and `check` keys may be parameter titles; positional words never contain '='
            if (eq != std::string::npos && eq > 0) d.kv.push_back({tok[i].substr(0, eq), tok[i].substr(eq + 1)});
            else d.pos.push_back(tok[i]);
        }
        out.push_back(d);
    }
    return true;
}

static std::string dir_of(const std::string& p) {
    auto s = p.find_last_of('/');
    return s == std::string::npos ? std::string(".") : p.substr(0, s);
}
static std::string join(const std::string& dir, const std::string& p) {
    return (!p.empty() && p[0] == '/') ? p : dir + "/" + p;
}

int run_spec(const std::string& path, SpecCtx ctx, std::vector<CheckResult>& all, std::string& err,
             const std::vector<std::string>& only) {
    std::vector<Directive> ds;
    if (!parse_spec_file(path, ds, err)) return 2;
    const SpecCtx proto = ctx;
    ctx.dir = dir_of(path);
    // expectations: name -> (index or 0) -> PASS|FAIL
    std::map<std::string, std::map<int, std::string>> expects;
    for (auto& d : ds) {
        if (d.verb != "expect") continue;
        if (d.pos.size() != 2 || (d.pos[1] != "PASS" && d.pos[1] != "FAIL")) {
            err = fmt("%s:%d: expect <check>[#n] PASS|FAIL", path.c_str(), d.line);
            return 2;
        }
        std::string nm = d.pos[0];
        int idx = 0;
        auto hh = nm.find('#');
        if (hh != std::string::npos) { idx = std::atoi(nm.c_str() + hh + 1); nm = nm.substr(0, hh); }
        expects[nm][idx] = d.pos[1];
    }
    std::map<std::string, int> counts;
    bool have_filter = false;
    for (auto& d : ds) {
        if (!d.tier.empty() && d.tier != ctx.tier) continue;
        const std::string where = fmt("%s:%d: ", path.c_str(), d.line);
        if (d.verb == "expect") continue;
        if (d.verb == "include") {
            if (d.pos.size() != 1) { err = where + "include <spec>"; return 2; }
            int rc = run_spec(join(ctx.dir, d.pos[0]), proto, all, err, only);
            if (rc) return rc;
        } else if (d.verb == "filter") {
            if (d.pos.size() != 1) { err = where + "filter <script.ember>"; return 2; }
            std::string e;
            if (!ctx.filter.load(join(ctx.dir, d.pos[0]), e)) { err = where + e; return 3; }
            have_filter = true;
        } else if (d.verb == "rates") {
            ctx.rates.clear();
            for (auto& w : d.pos) ctx.rates.push_back(std::atoll(w.c_str()));
            if (ctx.tier == "quick" && ctx.rates.size() > 2) ctx.rates = {ctx.rates[1], ctx.rates.back()};
            if (ctx.rates.empty()) { err = where + "rates <hz>..."; return 2; }
        } else if (d.verb == "blocks") {
            ctx.blocks.clear();
            for (auto& w : d.pos) ctx.blocks.push_back(std::atoll(w.c_str()));
        } else if (d.verb == "channels") {
            ctx.channels = d.pos.empty() ? 2 : std::atoll(d.pos[0].c_str());
        } else if (d.verb == "set") {
            for (auto& e : d.kv) {
                double v;
                if (!parse_double(e.val, v)) { err = where + "bad number in set: " + e.val; return 2; }
                ctx.base[norm_key(e.key)] = v;
            }
        } else if (d.verb == "model") {
            if (d.pos.size() != 1) { err = where + "model <name>"; return 2; }
            ctx.model_spec = d.pos[0];
        } else if (d.verb == "signal") {
            if (d.pos.size() != 2) { err = where + "signal <id> <kind> key=value..."; return 2; }
            ctx.signal_defs[d.pos[0]] = d;
        } else if (d.verb == "render") {
            // listening renders need the score renderer (stage F1); accepted and ignored here
        } else if (d.verb == "check") {
            if (d.pos.empty()) { err = where + "check <name> key=value..."; return 2; }
            const std::string name = d.pos[0];
            auto it = check_table().find(name);
            if (it == check_table().end()) {
                err = where + "check '" + name + "' is not implemented in this build (selfosc, nonosc, compress, contrast and "
                      "alias need the real filters and come with stage F1)";
                return 2;
            }
            if (!have_filter) { err = where + "no `filter` before the first check"; return 2; }
            const int idx = ++counts[name];
            if (!only.empty() && std::find(only.begin(), only.end(), name) == only.end()) continue;
            CheckResult r;
            r.name = name; r.index = idx; r.line = d.line; r.file = path;
            r.expect = "PASS";
            auto ei = expects.find(name);
            if (ei != expects.end()) {
                if (ei->second.count(idx)) r.expect = ei->second[idx];
                else if (ei->second.count(0)) r.expect = ei->second[0];
            }
            std::fprintf(stderr, "  running %s (%s:%d)\n", name.c_str(), path.c_str(), d.line);
            it->second(ctx, d, r);
            if (r.points.empty() && r.pass) { r.pass = false; r.note = "check produced no points"; }
            all.push_back(std::move(r));
        } else {
            err = where + "unknown directive '" + d.verb + "'";
            return 2;
        }
    }
    return 0;
}

} // namespace flab
