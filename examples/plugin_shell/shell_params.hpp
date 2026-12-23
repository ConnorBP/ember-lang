// shell_params.hpp - a plugin's parameter list as data: one ParamDef per parameter, with the maps between the
// host's 0..1 value and the plain value, the text shown to the player, and the state chunks. Shared by every
// plugin built on the shell; the plugin supplies the list.
//
// Rules for a released list (a test pins them): an id never changes its meaning, range, curve or step count.
// New parameters go at the end. A removed one stays and does nothing.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace shell {

enum class Curve { Linear, Log, List, Toggle };

struct ParamDef {
    std::uint32_t id {0};
    std::string name;            // as the host shows it, e.g. "A Cutoff"
    std::string units;           // "Hz", "dB", "%" or ""
    Curve curve {Curve::Linear};
    double lo {0}, hi {1}, def {0};
    int steps {0};               // 0 = continuous. List: entries - 1. Toggle: 1.
    std::vector<std::string> names;   // list entries (positions past the end read "-")
    bool bypass {false};         // the host's bypass flag
    bool hidden {false};         // for automation only
    std::string group;           // the host may group by it

    double clampPlain(double p) const {
        if (curve == Curve::List || curve == Curve::Toggle) return std::min(std::max(std::round(p), lo), hi);
        return std::min(std::max(p, lo), hi);
    }
    double toNorm(double plain) const {
        plain = clampPlain(plain);
        if (hi <= lo) return 0.0;
        if (curve == Curve::Log) return std::log(plain / lo) / std::log(hi / lo);
        return (plain - lo) / (hi - lo);
    }
    double toPlain(double norm) const {
        norm = std::min(std::max(norm, 0.0), 1.0);
        if (curve == Curve::Log) return lo * std::pow(hi / lo, norm);
        const double p = lo + norm * (hi - lo);
        if (curve == Curve::List || curve == Curve::Toggle) return std::round(p);
        return p;
    }
    double defNorm() const { return toNorm(def); }

    std::string toString(double plain) const {
        char b[64];
        plain = clampPlain(plain);
        switch (curve) {
        case Curve::List: {
            const int i = int(plain);
            if (i >= 0 && std::size_t(i) < names.size()) return names[std::size_t(i)];
            return "-";
        }
        case Curve::Toggle: return plain >= 0.5 ? "On" : "Off";
        default: break;
        }
        if (units == "Hz") {
            if (plain >= 999.5) std::snprintf(b, sizeof b, "%.2f kHz", plain / 1000.0);
            else std::snprintf(b, sizeof b, "%.1f Hz", plain);
        } else if (units == "dB") {
            std::snprintf(b, sizeof b, "%+.1f dB", plain);
        } else if (units == "%") {
            std::snprintf(b, sizeof b, "%.0f %%", plain);
        } else {
            std::snprintf(b, sizeof b, "%.3f", plain);
        }
        return std::string(b);
    }
    // Parses what a player might type: "440", "1.5k", "1.5 kHz", "-6", "35%", a list name, "on".
    bool fromString(const std::string& text, double& plain) const {
        if (curve == Curve::List || curve == Curve::Toggle) {
            auto lower = [](std::string s) { for (auto& c : s) c = char(std::tolower(static_cast<unsigned char>(c))); return s; };
            const std::string t = lower(text);
            if (curve == Curve::Toggle) {
                if (t == "on" || t == "1" || t == "yes") { plain = 1; return true; }
                if (t == "off" || t == "0" || t == "no") { plain = 0; return true; }
            }
            for (std::size_t i = 0; i < names.size(); ++i) if (lower(names[i]) == t) { plain = double(i); return true; }
        }
        char* end = nullptr;
        double v = std::strtod(text.c_str(), &end);
        if (end == text.c_str()) return false;
        while (*end == ' ') ++end;
        if ((*end == 'k' || *end == 'K') && units == "Hz") v *= 1000.0;
        plain = clampPlain(v);
        return true;
    }
};

// The list plus a lookup from id to index.
class ParamList {
public:
    void add(ParamDef d) { defs_.push_back(std::move(d)); }
    void finish() {
        index_.clear();
        for (std::size_t i = 0; i < defs_.size(); ++i) index_.push_back({defs_[i].id, i});
        std::sort(index_.begin(), index_.end());
    }
    std::size_t size() const { return defs_.size(); }
    const ParamDef& operator[](std::size_t i) const { return defs_[i]; }
    // index of an id, or size() when unknown
    std::size_t find(std::uint32_t id) const {
        auto it = std::lower_bound(index_.begin(), index_.end(), std::make_pair(id, std::size_t(0)));
        return (it != index_.end() && it->first == id) ? it->second : defs_.size();
    }
    const std::vector<ParamDef>& all() const { return defs_; }
private:
    std::vector<ParamDef> defs_;
    std::vector<std::pair<std::uint32_t, std::size_t>> index_;
};

} // namespace shell
