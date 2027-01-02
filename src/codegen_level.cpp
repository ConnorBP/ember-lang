// codegen_level.cpp - the code generation levels and their option words (docs/planning/plan_ARM_SPEED.md section 4).
#include "codegen.hpp"

#include <cstdlib>

#ifndef EMBER_JIT_LEVEL_DEFAULT
#define EMBER_JIT_LEVEL_DEFAULT 0
#endif
#define EMBER_LEVEL_TEXT_(x) #x
#define EMBER_LEVEL_TEXT(x) EMBER_LEVEL_TEXT_(x)

namespace ember {

namespace {

using Audio = CodeGenCtx::AudioCodegen;

struct Word {
    const char* name;
    const char* alias;           // the long spelling, or null
    bool Audio::*field;
    int level;                   // the lowest level that switches it on
};

// The one table: level N switches on every word whose level is <= N. The words are the ones EMBER_AUDIO_JIT uses.
constexpr Word kWords[] = {
    {"forward", nullptr, &Audio::forward, kCodegenLevelTidy},
    {"operands", nullptr, &Audio::operands, kCodegenLevelTidy},
    {"cmpbr", "cmp_branch", &Audio::cmp_branch, kCodegenLevelTidy},
    {"index", nullptr, &Audio::index, kCodegenLevelTidy},
    {"layout", nullptr, &Audio::layout, kCodegenLevelTidy},
    {"framesp", "frame_sp", &Audio::frame_sp, kCodegenLevelTidy},
    {"divc", nullptr, &Audio::divc, kCodegenLevelLean},
    {"intidx", nullptr, &Audio::intidx, kCodegenLevelLean},
    {"direct", nullptr, &Audio::direct, kCodegenLevelLean},
    {"cold", nullptr, &Audio::cold, kCodegenLevelLean},
    {"nodepth", nullptr, &Audio::nodepth, kCodegenLevelLean},
    {"regs", nullptr, &Audio::regs, kCodegenLevelLean},
    {"consts", nullptr, &Audio::consts, kCodegenLevelLean},
    {"boolbr", nullptr, &Audio::boolbr, kCodegenLevelLean},
    {"mathops", nullptr, &Audio::mathops, kCodegenLevelLean},
    {"norm", nullptr, &Audio::norm, kCodegenLevelLean},
};

// Every generator option, cleared (inline_samples is not one of them).
void clear_options(Audio& a) {
    for (const Word& w : kWords) a.*(w.field) = false;
}

}  // namespace

void set_codegen_level(CodeGenCtx& ctx, int level) {
    if (level < kCodegenLevelPlain || level > kCodegenLevelLean) level = kCodegenLevelPlain;
    clear_options(ctx.audio);
    for (const Word& w : kWords)
        if (w.level <= level) ctx.audio.*(w.field) = true;
}

bool apply_codegen_spec(CodeGenCtx& ctx, const std::string& spec, int* level, std::string* err) {
    auto fail = [&](const std::string& m) {
        if (err) *err = m;
        return false;
    };
    // Trim blanks (an environment variable set as "EMBER_JIT_LEVEL= 2" should not be a surprise).
    size_t b = 0, e = spec.size();
    while (b < e && (spec[b] == ' ' || spec[b] == '\t')) ++b;
    while (e > b && (spec[e - 1] == ' ' || spec[e - 1] == '\t')) --e;
    const std::string s = spec.substr(b, e - b);
    if (s == "0" || s == "1" || s == "2") {
        set_codegen_level(ctx, s[0] - '0');
        if (level) *level = s[0] - '0';
        return true;
    }
    Audio a = ctx.audio;
    clear_options(a);
    size_t pos = 0;
    while (!s.empty() && s != "none" && pos <= s.size()) {
        size_t c = s.find(',', pos);
        if (c == std::string::npos) c = s.size();
        const std::string w = s.substr(pos, c - pos);
        pos = c + 1;
        if (w.empty()) continue;
        bool known = false;
        for (const Word& k : kWords)
            if (w == k.name || (k.alias && w == k.alias)) { a.*(k.field) = true; known = true; break; }
        if (known) continue;
        if (w == "samples" || w == "passes" || w == "regalloc" || w == "inline" || w.rfind("p:", 0) == 0 || w == "default")
            return fail("'" + w + "' is an audio filter option, not a code generation level option");
        return fail("unknown code generation option '" + w + "' (want 0, 1, 2 or a list of: forward, operands, cmpbr, index, layout, framesp, cold, norm, divc, intidx, direct, nodepth, regs, consts, boolbr, mathops)");
    }
    // Which level is it? The same switches as a level is that level; anything else is a custom list.
    CodeGenCtx probe;
    int lv = kCodegenLevelCustom;
    for (int l = kCodegenLevelPlain; l <= kCodegenLevelLean; ++l) {
        set_codegen_level(probe, l);
        bool same = true;
        for (const Word& k : kWords) same = same && (probe.audio.*(k.field) == a.*(k.field));
        if (same) { lv = l; break; }
    }
    const bool keep_samples = ctx.audio.inline_samples;
    ctx.audio = a;
    ctx.audio.inline_samples = keep_samples;
    if (level) *level = lv;
    return true;
}

std::string resolve_codegen_spec(const char* flag) {
    if (flag && *flag) return flag;
    if (const char* env = std::getenv("EMBER_JIT_LEVEL"))
        if (*env) return env;
    // The default is read out of this text, so that it can be read in a finished program too (tools/build_handheld_runtime.sh looks for it).
    static const volatile char mark[] = "ember-jit-level-default=" EMBER_LEVEL_TEXT(EMBER_JIT_LEVEL_DEFAULT);      // (volatile: or the compiler would fold it away)
    return std::string(1, mark[sizeof mark - 2]);
}

const char* codegen_level_name(int level) {
    switch (level) {
        case kCodegenLevelPlain: return "0";
        case kCodegenLevelTidy: return "1";
        case kCodegenLevelLean: return "2";
        default: return "custom";
    }
}

}  // namespace ember
