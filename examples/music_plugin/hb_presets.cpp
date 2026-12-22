#include "hb_presets.hpp"

#include "hb_params.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#endif

namespace hb {

namespace {

// short names for the numbers of a part's sound
constexpr std::uint32_t L(std::uint32_t off) { return partId(kLead, off); }
constexpr std::uint32_t B(std::uint32_t off) { return partId(kBass, off); }
constexpr std::uint32_t A(std::uint32_t off) { return partId(kArp, off); }
constexpr std::uint32_t C(std::uint32_t off) { return partId(kChords, off); }
constexpr std::uint32_t D(std::uint32_t off) { return partId(kDrums, off); }

enum Wave { wTune = 0, wSquare = 1, wPulse = 2, wTri = 3, wSaw = 4 };
enum Filt { fNone = 0, fHowl = 1, fCascade = 2, fPrism = 3, fSquelch = 4 };

Preset consoleOne(const char* name, int key, int mode, int mood, int tps, int bars, bool drums, bool arp) {
    Preset p;
    p.name = name; p.group = 0;
    p.recipe.mood = mood; p.recipe.key = key; p.recipe.mode = mode; p.recipe.tps = tps; p.recipe.bars = bars;
    p.recipe.drums = drums; p.recipe.arp = arp; p.recipe.seed = 1; p.recipe.slides = 0; p.recipe.vary = false;
    std::snprintf(p.recipe.name, sizeof p.recipe.name, "%s", slugOf(name).c_str());
    p.v = {{kSound, kSoundConsole}};
    return p;
}

Preset studio(const char* name, int mood, int key, int mode, int tps, int bars, bool drums, bool arp, int seed, int slides, bool vary, std::vector<PresetValue> v) {
    Preset p;
    p.name = name; p.group = 1;
    p.recipe.mood = mood; p.recipe.key = key; p.recipe.mode = mode; p.recipe.tps = tps; p.recipe.bars = bars;
    p.recipe.drums = drums; p.recipe.arp = arp; p.recipe.seed = seed; p.recipe.slides = slides; p.recipe.vary = vary;
    std::snprintf(p.recipe.name, sizeof p.recipe.name, "%s", slugOf(name).c_str());
    p.v = std::move(v);
    p.v.insert(p.v.begin(), {kSound, kSoundStudio});
    return p;
}

std::vector<Preset> buildFactory() {
    std::vector<Preset> v;
    // the Music tool's six (plan_MUSIC_KIT 2.10): seed 1, the tune's own sound, no slides, no vary
    v.push_back(consoleOne("Hearth", 5, 6, 0, 10, 4, false, true));
    v.push_back(consoleOne("Night Walk", 2, 1, 3, 10, 4, true, true));
    v.push_back(consoleOne("Trailhead", 7, 4, 2, 6, 4, true, true));
    v.push_back(consoleOne("Danger", 4, 2, 1, 7, 4, true, false));
    v.push_back(consoleOne("Deep Cave", 9, 5, 3, 9, 8, false, true));
    v.push_back(consoleOne("Title Screen", 0, 0, 2, 7, 8, true, true));
    // Studio: a level, a wave, a filter or two. The chords are off by default (-60 dB): the presets that want them say so.
    // mood: 0 calm, 1 tense, 2 upbeat, 3 wistful. Filters cost: at most two in any preset.
    v.push_back(studio("Amber Keys", 0, 9, 7, 10, 4, false, true, 14, 1, true,
        {{L(pWave), wTri}, {L(pVoices), 2}, {L(pDetune), 12}, {L(pSub), 20}, {L(pLevel), -3}, {C(pLevel), -14}, {A(pLevel), -9}, {A(pWave), wPulse}, {A(pPan), 35},
         {L(pFilter), fHowl}, {L(pCutoff), 3200}, {L(pReso), 18}, {B(pWave), wTri}, {B(pSub), 30}}));
    v.push_back(studio("Slow Embers", 3, 2, 1, 10, 8, true, true, 231, 2, true,
        {{L(pWave), wPulse}, {L(pVoices), 2}, {L(pDetune), 9}, {L(pLevel), -2}, {B(pWave), wSaw}, {B(pSub), 45}, {B(pLevel), -3}, {B(pFilter), fCascade}, {B(pCutoff), 420}, {B(pReso), 30},
         {B(pEnv), 1.5}, {B(pEnvDecay), 380}, {C(pLevel), -12}, {A(pLevel), -10}, {A(pPan), -30}, {D(pLevel), -6}, {kHat, -8}}));
    v.push_back(studio("Paper Lantern", 2, 0, 0, 6, 4, true, true, 7, 1, true,
        {{L(pWave), wSquare}, {L(pLevel), -4}, {L(pVoices), 1}, {A(pWave), wTri}, {A(pLevel), -8}, {A(pPan), 40}, {B(pWave), wTri}, {B(pLevel), -2}, {B(pLength), 70},
         {C(pLevel), -16}, {kKit, 1}, {D(pLevel), -3}, {kSnare, 2}}));
    v.push_back(studio("Iron Veil", 1, 4, 2, 7, 4, true, false, 90210, 0, true,
        {{L(pWave), wSaw}, {L(pVoices), 3}, {L(pDetune), 22}, {L(pLevel), -5}, {L(pFilter), fCascade}, {L(pCutoff), 1800}, {L(pReso), 45}, {L(pEnv), 2}, {L(pEnvDecay), 260},
         {C(pLevel), -11}, {B(pWave), wSaw}, {B(pSub), 60}, {B(pLevel), -1}, {B(pFilter), fSquelch}, {B(pCutoff), 340}, {B(pReso), 55}, {B(pDrive), 25}, {kKit, 2}, {D(pLevel), -2}, {kKick, 3}}));
    v.push_back(studio("Coal Seam", 1, 9, 5, 7, 8, true, true, 4412, 1, true,
        {{L(pWave), wPulse}, {L(pLevel), -6}, {L(pFilter), fHowl}, {L(pCutoff), 1100}, {L(pReso), 62}, {L(pDrive), 20}, {L(pEnv), 1}, {L(pEnvDecay), 180},
         {B(pWave), wSquare}, {B(pOctave), -1}, {B(pLevel), -2}, {A(pWave), wSaw}, {A(pLevel), -12}, {C(pLevel), -10}, {kKit, 2}, {kHat, -4}}));
    v.push_back(studio("Glass Tide", 3, 7, 4, 10, 4, false, true, 55, 2, true,
        {{L(pWave), wPulse}, {L(pVoices), 3}, {L(pDetune), 20}, {L(pLevel), -3}, {L(pPan), -15}, {A(pWave), wTri}, {A(pLevel), -6}, {A(pPan), 45},
         {A(pFilter), fPrism}, {A(pCutoff), 2400}, {A(pReso), 40}, {A(pEnv), -1}, {A(pEnvDecay), 120}, {B(pWave), wTri}, {B(pLevel), -4}, {C(pLevel), -8}}));
    v.push_back(studio("Sunrise Loop", 2, 7, 3, 6, 8, true, true, 1999, 1, true,
        {{L(pWave), wSquare}, {L(pVoices), 2}, {L(pDetune), 7}, {L(pLevel), -3}, {L(pOctave), 1}, {B(pWave), wTri}, {B(pLevel), -2}, {A(pWave), wSquare}, {A(pLevel), -11},
         {A(pPan), -35}, {C(pLevel), -13}, {kKit, 1}, {kKick, 1}, {kHat, -6}}));
    v.push_back(studio("Hollow Hall", 0, 0, 3, 10, 4, false, true, 303, 0, true,
        {{L(pWave), wTri}, {L(pLevel), -6}, {L(pVoices), 2}, {L(pDetune), 6}, {C(pLevel), -3}, {C(pPan), 0}, {C(pFilter), fHowl}, {C(pCutoff), 1500}, {C(pReso), 25},
         {A(pWave), wTri}, {A(pLevel), -13}, {A(pOctave), 1}, {B(pWave), wTri}, {B(pLevel), -6}, {B(pSub), 25}}));
    v.push_back(studio("Rusty Parade", 2, 9, 4, 6, 4, true, false, 641, 1, true,
        {{L(pWave), wPulse}, {L(pLevel), -3}, {L(pFilter), fSquelch}, {L(pCutoff), 2200}, {L(pReso), 50}, {L(pDrive), 15}, {B(pWave), wSaw}, {B(pLevel), -3}, {B(pLength), 60},
         {C(pLevel), -12}, {kKit, 1}, {D(pLevel), -2}, {kSnare, 3}, {kKick, 2}}));
    v.push_back(studio("Night Shift", 1, 6, 5, 8, 8, true, true, 8821, 2, true,
        {{L(pWave), wSaw}, {L(pLevel), -6}, {L(pVoices), 2}, {L(pDetune), 14}, {L(pFilter), fCascade}, {L(pCutoff), 2600}, {L(pReso), 30}, {L(pEnv), 1}, {L(pEnvDecay), 300},
         {B(pWave), wTri}, {B(pSub), 50}, {B(pOctave), -1}, {B(pLevel), 0}, {A(pWave), wPulse}, {A(pLevel), -10}, {A(pPan), 30}, {C(pLevel), -12}, {kKit, 2}, {D(pLevel), -3}}));
    v.push_back(studio("Tin Bird", 0, 4, 6, 10, 4, true, true, 20, 2, true,
        {{L(pWave), wPulse}, {L(pVoices), 1}, {L(pLevel), -4}, {L(pPan), 15}, {L(pFilter), fHowl}, {L(pCutoff), 2900}, {L(pReso), 55}, {L(pDrive), 10}, {L(pEnv), 1.5}, {L(pEnvDecay), 140},
         {A(pWave), wSquare}, {A(pLevel), -10}, {A(pPan), -30}, {B(pWave), wTri}, {B(pLevel), -3}, {C(pLevel), -15}, {kKit, 1}, {D(pLevel), -7}, {kHat, -9}}));
    v.push_back(studio("Moss Garden", 3, 11, 1, 10, 8, false, true, 3142, 1, true,
        {{L(pWave), wTri}, {L(pLevel), -3}, {L(pVoices), 2}, {L(pDetune), 10}, {L(pSub), 15}, {A(pWave), wPulse}, {A(pLevel), -8}, {A(pPan), 25}, {A(pFilter), fPrism},
         {A(pCutoff), 3000}, {A(pReso), 30}, {B(pWave), wTri}, {B(pLevel), -3}, {C(pLevel), -9}, {C(pPan), -10}}));
    return v;
}

std::string lower(std::string s) { for (auto& c : s) c = char(std::tolower(static_cast<unsigned char>(c))); return s; }
std::string trim(const std::string& s) {
    std::size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}
std::string safeFile(const std::string& name) {
    std::string r;
    for (char c : name) r.push_back(std::isalnum(static_cast<unsigned char>(c)) || c == ' ' || c == '-' || c == '_' ? c : '_');
    return r.empty() ? "preset" : r;
}
std::string presetDir(const std::string& folder) { return folder + "/presets"; }
void makeDir(const std::string& d) {
#if defined(_WIN32)
    CreateDirectoryA(d.c_str(), nullptr);
#else
    mkdir(d.c_str(), 0755);
#endif
}
bool fileExists(const std::string& p) { FILE* f = std::fopen(p.c_str(), "rb"); if (f) std::fclose(f); return f != nullptr; }
std::vector<std::string> listTxt(const std::string& dir) {
    std::vector<std::string> out;
#if defined(_WIN32)
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((dir + "/*.txt").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;
    do { out.push_back(fd.cFileName); } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    DIR* d = opendir(dir.c_str());
    if (!d) return out;
    while (dirent* e = readdir(d)) { const std::string n = e->d_name; if (n.size() > 4 && n.compare(n.size() - 4, 4, ".txt") == 0) out.push_back(n); }
    closedir(d);
#endif
    std::sort(out.begin(), out.end());
    return out;
}
} // namespace

std::string slugOf(const std::string& name) {
    std::string s;
    for (char c : name) {
        if (std::isalnum(static_cast<unsigned char>(c))) s.push_back(char(std::tolower(static_cast<unsigned char>(c))));
        else if (!s.empty() && s.back() != '_') s.push_back('_');
    }
    while (!s.empty() && s.back() == '_') s.pop_back();
    if (s.empty() || !(s[0] >= 'a' && s[0] <= 'z')) s = "t" + s;
    return s.substr(0, 23);
}

bool presetCovers(std::uint32_t id) {
    if (id == kSound || id == kLeadGlide || (id >= kKit && id <= kHat)) return true;
    if (id < 1000 || id >= 6000) return false;
    const std::uint32_t off = id % 1000;
    return off != pMute && off != pSolo && off != pAttack && off != pVibrato;
}

const std::vector<Preset>& factoryPresets() { static const std::vector<Preset> f = buildFactory(); return f; }
const char* presetGroupName(int g) { return g == 0 ? "CONSOLE" : g == 1 ? "STUDIO" : "MINE"; }

std::string presetToText(const Preset& p) {
    std::string s = "hearthbox preset\nname = " + p.name + "\n";
    const Recipe& r = p.recipe;
    char b[256];
    std::snprintf(b, sizeof b, "mood = %d\nkey = %d\nmode = %d\ntps = %d\nbars = %d\ndrums = %d\narp = %d\nseed = %d\nslides = %d\nvary = %d\n", r.mood, r.key, r.mode, r.tps, r.bars, r.drums ? 1 : 0, r.arp ? 1 : 0, r.seed, r.slides, r.vary ? 1 : 0);
    s += b;
    for (const auto& pv : p.v) {
        const std::size_t i = paramIndex(pv.id);
        if (i >= params().size()) continue;
        const auto& d = params()[i];
        std::string val;
        if (d.curve == shell::Curve::List) val = d.toString(pv.plain);
        else { std::snprintf(b, sizeof b, "%.4f", pv.plain); val = b; }
        s += d.name + " = " + val + "\n";
    }
    if (!p.text.empty()) { s += "tune\n"; s += p.text; if (s.back() != '\n') s += "\n"; }
    return s;
}

bool presetFromText(const std::string& text, Preset& out, std::string* error) {
    out = Preset{};
    out.user = true; out.group = 2;
    std::size_t at = 0;
    bool head = false, sawName = false;
    while (at < text.size()) {
        std::size_t e = text.find('\n', at);
        if (e == std::string::npos) e = text.size();
        std::string line = trim(text.substr(at, e - at));
        const std::size_t next = e + 1;
        at = next;
        if (line.empty() || line[0] == '#') continue;
        if (!head) { if (lower(line) != "hearthbox preset") { if (error) *error = "not a Hearthbox preset"; return false; } head = true; continue; }
        if (lower(line) == "tune") { out.text = text.substr(std::min(next, text.size())); break; }
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos) { if (error) *error = "no '=' in: " + line; return false; }
        const std::string key = trim(line.substr(0, eq)), val = trim(line.substr(eq + 1));
        const std::string lk = lower(key);
        auto num = [&](double& d) { char* end = nullptr; d = std::strtod(val.c_str(), &end); return end != val.c_str(); };
        double d = 0;
        Recipe& r = out.recipe;
        if (lk == "name") { out.name = val.substr(0, 40); sawName = true; }
        else if (lk == "mood" && num(d)) r.mood = std::min(3, std::max(0, int(d)));
        else if (lk == "key" && num(d)) r.key = std::min(11, std::max(0, int(d)));
        else if (lk == "mode" && num(d)) r.mode = std::min(7, std::max(0, int(d)));
        else if (lk == "tps" && num(d)) r.tps = std::min(30, std::max(2, int(d)));
        else if (lk == "bars" && num(d)) r.bars = std::min(8, std::max(1, int(d)));
        else if (lk == "drums" && num(d)) r.drums = d != 0;
        else if (lk == "arp" && num(d)) r.arp = d != 0;
        else if (lk == "seed" && num(d)) r.seed = std::min(999999, std::max(0, int(d)));
        else if (lk == "slides" && num(d)) r.slides = std::min(2, std::max(0, int(d)));
        else if (lk == "vary" && num(d)) r.vary = d != 0;
        else {
            bool found = false;
            for (const auto& pd : params().all()) {
                if (lower(pd.name) != lk) continue;
                double plain = 0;
                if (!pd.fromString(val, plain)) { if (error) *error = "cannot read " + key + " = " + val; return false; }
                if (presetCovers(pd.id)) out.v.push_back({pd.id, plain});
                found = true;
                break;
            }
            (void)found;          // a name this version does not know is skipped, so a newer file still loads
        }
    }
    if (!head || !sawName || out.name.empty()) { if (error && error->empty()) *error = "no name"; return false; }
    std::snprintf(out.recipe.name, sizeof out.recipe.name, "%s", slugOf(out.name).c_str());
    return true;
}

std::vector<Preset> loadUserPresets(const std::string& folder) {
    std::vector<Preset> out;
    if (folder.empty()) return out;
    const std::string dir = presetDir(folder);
    int n = 0;
    for (const std::string& f : listTxt(dir)) {
        if (++n > 500) break;
        FILE* fp = std::fopen((dir + "/" + f).c_str(), "rb");
        if (!fp) continue;
        std::string s;
        char buf[4096];
        std::size_t got;
        while ((got = std::fread(buf, 1, sizeof buf, fp)) > 0 && s.size() < 70000) s.append(buf, got);
        std::fclose(fp);
        if (s.size() > 65536) continue;
        s.erase(std::remove(s.begin(), s.end(), '\r'), s.end());
        Preset p;
        if (presetFromText(s, p)) out.push_back(std::move(p));
    }
    std::sort(out.begin(), out.end(), [](const Preset& a, const Preset& b) { return lower(a.name) < lower(b.name); });
    return out;
}

std::string saveUserPreset(const std::string& folder, const Preset& src, const std::string& wanted) {
    if (folder.empty()) return {};
    makeDir(folder);
    makeDir(presetDir(folder));
    std::string name = trim(wanted);
    if (name.empty()) {
        for (int n = 1; n < 1000; ++n) {
            char b[24]; std::snprintf(b, sizeof b, "MINE %02d", n);
            if (!fileExists(presetDir(folder) + "/" + safeFile(b) + ".txt")) { name = b; break; }
        }
        if (name.empty()) return {};
    }
    name = name.substr(0, 40);
    Preset p = src;
    p.name = name;
    const std::string body = presetToText(p);
    FILE* f = std::fopen((presetDir(folder) + "/" + safeFile(name) + ".txt").c_str(), "wb");
    if (!f) return {};
    const bool ok = std::fwrite(body.data(), 1, body.size(), f) == body.size();
    std::fclose(f);
    return ok ? name : std::string();
}

} // namespace hb
