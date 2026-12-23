#include "filter_presets.hpp"
#include "fp_fs.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>

#include <filesystem>

namespace fp {

namespace {

constexpr std::uint32_t A(std::uint32_t n) { return slotId(0, n); }
constexpr std::uint32_t B(std::uint32_t n) { return slotId(1, n); }

Preset mk(const char* name, int group, std::vector<PresetValue> v) { Preset p; p.name = name; p.group = group; p.v = std::move(v); return p; }

std::string lower(std::string s) { for (auto& c : s) c = char(std::tolower(static_cast<unsigned char>(c))); return s; }
std::string trim(const std::string& s) {
    std::size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::vector<Preset> buildFactory() {
    std::vector<Preset> v;
    // the four filters in slot A; the numbers are plain values (Hz, percent, dB, list positions)
    const double H = kFilterHowl, C = kFilterCascade, P = kFilterPrism, S = kFilterSquelch;
    // ---- Howl: mode 0 low, 1 high, 2 both; character 0 classic, 1 late
    v.push_back(mk("Vowel Howl", 1, {{A(kFilter), H}, {A(kCutoff), 900}, {A(kReso), 78}, {A(kDrive), 20}, {A(kLevel), -3}, {A(kHowlMode), 0}, {A(kHowlCharacter), 0}}));
    v.push_back(mk("Tin Radio", 1, {{A(kFilter), H}, {A(kCutoff), 1800}, {A(kReso), 55}, {A(kDrive), 40}, {A(kLevel), -3}, {A(kHowlMode), 1}, {A(kHowlCharacter), 0}}));
    v.push_back(mk("Scream Box", 1, {{A(kFilter), H}, {A(kCutoff), 1400}, {A(kReso), 92}, {A(kDrive), 55}, {A(kLevel), -8}, {A(kHowlMode), 0}, {A(kHowlCharacter), 1}}));
    v.push_back(mk("Dusty Window", 1, {{A(kFilter), H}, {A(kCutoff), 3200}, {A(kReso), 35}, {A(kDrive), 10}, {A(kLevel), 0}, {A(kHowlMode), 2}, {A(kHowlCharacter), 0}, {A(kHowlHpCutoff), 220}, {A(kHowlHpPeak), 20}}));
    v.push_back(mk("Late Night Bark", 1, {{A(kFilter), H}, {A(kCutoff), 420}, {A(kReso), 70}, {A(kDrive), 60}, {A(kLevel), -6}, {A(kHowlMode), 0}, {A(kHowlCharacter), 1}}));
    v.push_back(mk("Wah Pedal", 1, {{A(kFilter), H}, {A(kCutoff), 1100}, {A(kReso), 65}, {A(kDrive), 15}, {A(kLevel), -2}, {A(kHowlMode), 2}, {A(kHowlCharacter), 1}, {A(kHowlHpCutoff), 350}, {A(kHowlHpPeak), 60}}));
    // ---- Cascade: mode 0 low 24, 1 low 12, 2 band 12, 3 high 24
    v.push_back(mk("Warm Sweep", 2, {{A(kFilter), C}, {A(kCutoff), 800}, {A(kReso), 40}, {A(kDrive), 15}, {A(kLevel), 0}, {A(kCascadeMode), 0}, {A(kCascadeComp), 40}}));
    v.push_back(mk("Slow Dawn", 2, {{A(kFilter), C}, {A(kCutoff), 2400}, {A(kReso), 20}, {A(kDrive), 0}, {A(kLevel), 0}, {A(kCascadeMode), 0}, {A(kCascadeComp), 20}}));
    v.push_back(mk("Heavy Bass", 2, {{A(kFilter), C}, {A(kCutoff), 180}, {A(kReso), 55}, {A(kDrive), 45}, {A(kLevel), -4}, {A(kCascadeMode), 0}, {A(kCascadeComp), 70}}));
    v.push_back(mk("Thin Air", 2, {{A(kFilter), C}, {A(kCutoff), 3500}, {A(kReso), 25}, {A(kDrive), 0}, {A(kLevel), 0}, {A(kCascadeMode), 3}, {A(kCascadeComp), 30}}));
    v.push_back(mk("Bandstand", 2, {{A(kFilter), C}, {A(kCutoff), 1500}, {A(kReso), 60}, {A(kDrive), 10}, {A(kLevel), -3}, {A(kCascadeMode), 2}, {A(kCascadeComp), 50}}));
    v.push_back(mk("Soft Lid", 2, {{A(kFilter), C}, {A(kCutoff), 5000}, {A(kReso), 10}, {A(kDrive), 0}, {A(kLevel), 0}, {A(kCascadeMode), 1}, {A(kCascadeComp), 0}}));
    // ---- Prism: mode 0 morph, 1 band; morph 0 low .. 100 high
    v.push_back(mk("Glass Dark", 3, {{A(kFilter), P}, {A(kCutoff), 1200}, {A(kReso), 45}, {A(kDrive), 0}, {A(kLevel), 0}, {A(kPrismMode), 0}, {A(kPrismMorph), 0}}));
    v.push_back(mk("Glass Bright", 3, {{A(kFilter), P}, {A(kCutoff), 2500}, {A(kReso), 35}, {A(kDrive), 0}, {A(kLevel), 0}, {A(kPrismMode), 0}, {A(kPrismMorph), 100}}));
    v.push_back(mk("Phase Notch", 3, {{A(kFilter), P}, {A(kCutoff), 1800}, {A(kReso), 50}, {A(kDrive), 0}, {A(kLevel), 0}, {A(kPrismMode), 0}, {A(kPrismMorph), 50}}));
    v.push_back(mk("Pinch Band", 3, {{A(kFilter), P}, {A(kCutoff), 1400}, {A(kReso), 80}, {A(kDrive), 10}, {A(kLevel), 12}, {A(kPrismMode), 1}, {A(kPrismMorph), 0}}));
    v.push_back(mk("Open Door", 3, {{A(kFilter), P}, {A(kCutoff), 7000}, {A(kReso), 30}, {A(kDrive), 0}, {A(kLevel), 0}, {A(kPrismMode), 0}, {A(kPrismMorph), 20}}));
    v.push_back(mk("Hollow Vowel", 3, {{A(kFilter), P}, {A(kCutoff), 700}, {A(kReso), 70}, {A(kDrive), 5}, {A(kLevel), 12}, {A(kPrismMode), 1}, {A(kPrismMorph), 0}}));
    // ---- Squelch
    v.push_back(mk("Rubber Duck", 4, {{A(kFilter), S}, {A(kCutoff), 700}, {A(kReso), 80}, {A(kDrive), 25}, {A(kLevel), 0}, {A(kSquelchComp), 50}, {A(kSquelchThin), 0}}));
    v.push_back(mk("Acid Rain", 4, {{A(kFilter), S}, {A(kCutoff), 1200}, {A(kReso), 90}, {A(kDrive), 45}, {A(kLevel), -10}, {A(kSquelchComp), 50}, {A(kSquelchThin), 20}}));
    v.push_back(mk("Mud Pie", 4, {{A(kFilter), S}, {A(kCutoff), 300}, {A(kReso), 60}, {A(kDrive), 20}, {A(kLevel), 0}, {A(kSquelchComp), 70}, {A(kSquelchThin), 0}}));
    v.push_back(mk("Bright Stab", 4, {{A(kFilter), S}, {A(kCutoff), 2600}, {A(kReso), 85}, {A(kDrive), 30}, {A(kLevel), -12}, {A(kSquelchComp), 40}, {A(kSquelchThin), 60}}));
    v.push_back(mk("Low Wobble", 4, {{A(kFilter), S}, {A(kCutoff), 160}, {A(kReso), 75}, {A(kDrive), 30}, {A(kLevel), 0}, {A(kSquelchComp), 60}, {A(kSquelchThin), 0}}));
    v.push_back(mk("Bubble Pop", 4, {{A(kFilter), S}, {A(kCutoff), 900}, {A(kReso), 95}, {A(kDrive), 60}, {A(kLevel), -12}, {A(kSquelchComp), 50}, {A(kSquelchThin), 30}}));
    // ---- both slots
    v.push_back(mk("Twin Peaks", 5, {{A(kFilter), H}, {A(kCutoff), 2200}, {A(kReso), 55}, {A(kDrive), 10}, {A(kLevel), 0}, {A(kHowlMode), 0}, {A(kHowlCharacter), 0},
                                      {B(kFilter), P}, {B(kCutoff), 900}, {B(kReso), 55}, {B(kDrive), 0}, {B(kLevel), 9}, {B(kPrismMode), 1}}));
    v.push_back(mk("Deep Sweep", 5, {{A(kFilter), C}, {A(kCutoff), 500}, {A(kReso), 40}, {A(kDrive), 10}, {A(kLevel), -2}, {A(kCascadeMode), 0}, {A(kCascadeComp), 40},
                                      {B(kFilter), S}, {B(kCutoff), 1500}, {B(kReso), 55}, {B(kDrive), 10}, {B(kLevel), 9}, {B(kSquelchComp), 50}}));
    return v;
}

} // namespace

bool presetCovers(std::uint32_t id) {
    if (id == kMix || id == kOutput) return true;
    return id >= 1000 && id < 3000;
}

const std::vector<Preset>& factoryPresets() { static const std::vector<Preset> v = buildFactory(); return v; }

const char* presetGroupName(int g) {
    static const char* n[] = {"MINE", "HOWL", "CASCADE", "PRISM", "SQUELCH", "STACKS"};
    return g >= 0 && g <= 5 ? n[g] : "?";
}

std::vector<double> presetPlain(const Preset& p) {
    const auto& l = params();
    std::vector<double> out(l.size(), std::nan(""));
    for (std::size_t i = 0; i < l.size(); ++i) if (presetCovers(l[i].id)) out[i] = l[i].def;
    for (const auto& pv : p.v) {
        const std::size_t i = paramIndex(pv.id);
        if (i < l.size() && presetCovers(pv.id)) out[i] = l[i].clampPlain(pv.plain);
    }
    return out;
}

std::string presetToText(const std::vector<double>& plain, const std::string& name) {
    std::ostringstream o;
    o << "# A Cinderbox preset. Edit it in any text editor: one parameter per line.\n";
    o << "name = " << name << "\n";
    const auto& l = params();
    for (std::size_t i = 0; i < l.size() && i < plain.size(); ++i) {
        if (!presetCovers(l[i].id) || std::isnan(plain[i])) continue;
        const auto& d = l[i];
        // the knobs of a script are only written when they are not at rest, to keep the file short
        o << d.name << " = ";
        const std::string text = d.toString(plain[i]);
        if (d.curve == shell::Curve::Toggle || (d.curve == shell::Curve::List && text != "-")) o << text;      // names where there are names
        else { char b[40]; std::snprintf(b, sizeof b, "%.9g", plain[i]); o << b; }
        o << "\n";
    }
    return o.str();
}

bool presetFromText(const std::string& text, Preset& out, std::string* err) {
    out = Preset();
    out.user = true;
    const auto& l = params();
    std::istringstream in(text);
    std::string line;
    bool haveName = false;
    int lineNo = 0;
    while (std::getline(in, line)) {
        ++lineNo;
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos) { if (err) *err = "line " + std::to_string(lineNo) + ": expected name = value"; return false; }
        const std::string key = lower(trim(line.substr(0, eq))), val = trim(line.substr(eq + 1));
        if (key == "name") { out.name = val.substr(0, 40); haveName = !out.name.empty(); continue; }
        std::size_t idx = l.size();
        for (std::size_t i = 0; i < l.size(); ++i) if (lower(l[i].name) == key) { idx = i; break; }
        if (idx == l.size() || !presetCovers(l[idx].id)) continue;          // unknown or not part of a preset: skipped
        double plain = 0;
        if (!l[idx].fromString(val, plain) || !std::isfinite(plain)) { if (err) *err = "line " + std::to_string(lineNo) + ": cannot read the value of " + l[idx].name; return false; }
        out.v.push_back({l[idx].id, plain});
    }
    if (!haveName) { if (err) *err = "no name line"; return false; }
    out.group = 0;
    return true;
}

namespace {
std::string presetDir(const std::string& folder) { return folder + "/presets"; }
std::string safeFile(const std::string& name) {
    std::string s;
    for (char c : name) s.push_back(std::isalnum(static_cast<unsigned char>(c)) ? c : '_');
    return s.empty() ? "preset" : s;
}
bool fileExists(const std::string& p) { std::ifstream f(pathOf(p)); return bool(f); }
}

std::vector<Preset> loadUserPresets(const std::string& folder) {
    std::vector<Preset> out;
    if (folder.empty()) return out;
    std::error_code ec;
    std::vector<std::filesystem::path> files;
    for (std::filesystem::directory_iterator it(pathOf(presetDir(folder)), ec), end; !ec && it != end; it.increment(ec))
        if (it->path().extension() == ".txt") files.push_back(it->path());
    std::sort(files.begin(), files.end());
    if (files.size() > 500) files.resize(500);
    for (const auto& fp : files) {
        std::ifstream f(fp, std::ios::binary);
        if (!f) continue;
        std::stringstream ss; ss << f.rdbuf();
        if (ss.str().size() > 65536) continue;
        Preset p;
        if (presetFromText(ss.str(), p)) out.push_back(std::move(p));
    }
    std::sort(out.begin(), out.end(), [](const Preset& a, const Preset& b) { return lower(a.name) < lower(b.name); });
    return out;
}

std::string saveUserPreset(const std::string& folder, const std::vector<double>& plain, const std::string& wanted) {
    if (folder.empty()) return {};
    std::error_code ec;
    std::filesystem::create_directories(pathOf(presetDir(folder)), ec);
    if (ec) return {};
    std::string name = trim(wanted);
    if (name.empty()) {
        for (int n = 1; n < 1000; ++n) {
            char b[24]; std::snprintf(b, sizeof b, "MINE %02d", n);
            if (!fileExists(presetDir(folder) + "/" + safeFile(b) + ".txt")) { name = b; break; }
        }
        if (name.empty()) return {};
    }
    name = name.substr(0, 40);
    std::ofstream f(pathOf(presetDir(folder) + "/" + safeFile(name) + ".txt"), std::ios::binary | std::ios::trunc);
    if (!f) return {};
    f << presetToText(plain, name);
    f.flush();
    return f ? name : std::string();
}

bool presetMatches(const std::vector<double>& a, const std::vector<double>& b) {
    const auto& l = params();
    for (std::size_t i = 0; i < l.size() && i < a.size() && i < b.size(); ++i) {
        if (!presetCovers(l[i].id) || std::isnan(a[i])) continue;
        // a knob of a script that the preset does not mention is not "changed"
        if (std::fabs(l[i].toNorm(a[i]) - l[i].toNorm(b[i])) > 0.0015) return false;
    }
    return true;
}

} // namespace fp
