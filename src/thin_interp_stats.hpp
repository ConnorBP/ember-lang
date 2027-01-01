// thin_interp_stats.hpp: what the ThinIR interpreter really runs (a counting build only: -DEMBER_INTERP_STATS=1, never in a release).
//
// thin_interp.cpp calls these at each instruction. Counted are the instructions, the pairs and the triples of instructions that follow one
// another inside one call, which ThinIR operation a FALLBACK stood for, and for the calls how much table they clear. tools/perf/interp_stats.py
// runs the carts and makes the table of docs/planning/plan_INTERP_SPEED.md from the text that report() makes.
#pragma once
#if EMBER_INTERP_STATS
#include "thin_interp_bc.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <unordered_map>
#include <vector>
#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#endif

namespace ember {
namespace interp_stats {

constexpr uint32_t kThinOps = uint32_t(ThinOp::IntOverflowCheck) + 1;
constexpr uint32_t kIds = interp_bc::OP_COUNT + kThinOps;   // a FALLBACK counts as OP_COUNT + its ThinOp

inline const char* op_name(uint32_t id) {
    static const char* const bc[] = {
#define EMBER_BC_NAME(n, a, b, c, p) #n,
        EMBER_BC_OPS(EMBER_BC_NAME)
#undef EMBER_BC_NAME
    };
    static const char* const thin[kThinOps] = {
        "ConstInt", "ConstFloat", "ConstBool", "ConstStringRef", "Move", "LoadFrame", "StoreFrame", "LoadGlobal", "StoreGlobal", "CopyBytes",
        "Add", "Sub", "Mul", "Div", "Mod", "And", "Or", "Xor", "Shl", "Shr", "Neg", "Not", "BitNot", "FAdd", "FSub", "FMul", "FDiv", "FMod",
        "Cmp", "LAnd", "LOr", "Cast", "CallNative", "CallScript", "CallIndirect", "CallCrossModule", "FieldAddr", "IndexAddr", "BoundsCheck",
        "DivOverflowCheck", "MakeSlice", "StructLitInit", "ArrayLitInit", "StringDecrypt", "DepthCheck", "BudgetCheck", "CallTargetGuard",
        "StoreAddr", "TryCatch", "CatchCleanup", "CatchEntry", "Throw", "GcDerefCheck", "IntOverflowCheck"};
    return id < interp_bc::OP_COUNT ? bc[id] : thin[id - interp_bc::OP_COUNT];
}

struct Counts {
    std::vector<uint64_t> op = std::vector<uint64_t>(kIds, 0);
    std::vector<uint64_t> pair = std::vector<uint64_t>(size_t(kIds) * kIds, 0);
    std::unordered_map<uint32_t, uint64_t> triple;
    uint64_t calls = 0, call_blocks = 0, call_vregs = 0, call_frame = 0;
    std::string functions;   // "fn NAME FAST|CANONICAL WHY" for every function that was decoded
};
inline Counts& counts() { static Counts* c = new Counts; return *c; }   // (never destroyed: the report is made when the program ends)

// The decoded instructions of a function as text. EMBER_INTERP_DUMP=NAME prints them (and the ThinIR) when that function is decoded.
inline std::string listing(const interp_bc::BcFunction& bc) {
    std::string out = "registers " + std::to_string(bc.n_regs) + ", cleared " + std::to_string(bc.zero_bytes) + " + [" + std::to_string(bc.zero_from) + ", " + std::to_string(bc.zero_to) + ")\n";
    const int32_t regs = int32_t(bc.n_regs) * 8;
    auto loc = [&](int32_t l) {
        if (l >= regs) return "#" + std::to_string(bc.consts[size_t(l - regs) / 8]);
        return l < 0 ? "fp" + std::to_string(l) : l % 8 ? "?" + std::to_string(l) : "r" + std::to_string(l / 8);
    };
    auto field = [&](uint8_t mode, int32_t v) {
        return mode == interp_bc::M_N ? std::string() : " " + (mode == interp_bc::M_W || mode == interp_bc::M_R || mode == interp_bc::M_U ? loc(v) : mode == interp_bc::M_J ? "->" + std::to_string(v) : std::to_string(v));
    };
    for (size_t pc = 0; pc < bc.code.size(); ++pc) {
        const interp_bc::BcInstr& i = bc.code[pc];
        const interp_bc::BcOpInfo& o = interp_bc::kBcOps[i.op];
        out += "  " + std::to_string(pc) + ": " + op_name(i.op) + field(o.a, i.a) + field(o.b, i.b) + field(o.c, i.c);
        if (i.flags) out += " flags=" + std::to_string(i.flags);
        if (i.aux) out += " aux=" + std::to_string(i.aux);
        if (o.p & interp_bc::P_CALL) {
            const interp_bc::BcSite& s = bc.sites[size_t(i.b)];
            out += " (";
            for (uint32_t n = 0; n < s.n; ++n) { const auto& a = bc.args[s.first + n]; out += (n ? ", " : "") + (a.global ? "g" + std::to_string(a.loc) : loc(a.loc)); }
            out += ")";
        }
        if (o.p & interp_bc::P_EXT) { ++pc; out += " x=" + loc(bc.code[pc].a) + " y=" + std::to_string(bc.code[pc].b); }
        const interp_bc::BcSrc& s = bc.src_map[pc];
        out += "   @" + std::to_string(s.block) + (s.instr == interp_bc::kSrcTerm ? std::string(".end") : "." + std::to_string(s.instr)) + "\n";
    }
    return out;
}
inline void decoded(const ThinFunction& f, const interp_bc::BcFunction& bc) {
    if (const char* e = std::getenv("EMBER_INTERP_DUMP"))
        if (f.name == e) std::fprintf(stderr, "%s%s\n", dump(f).c_str(), listing(bc).c_str());
    size_t fb = 0;
    for (const auto& i : bc.code) fb += i.op == interp_bc::OP_FALLBACK;
    counts().functions += "fn " + (f.name.empty() ? std::string("?") : f.name) + (bc.canonical ? " CANONICAL " : " FAST ") + std::to_string(bc.code.size()) + " " + std::to_string(fb) + " " + bc.why + "\n";
}

// One line per row: "op NAME N", "pair A B N", "triple A B C N", "calls N BLOCKS VREGS FRAME_BYTES" (the last three are sums over the calls).
inline std::string report() {
    const Counts& c = counts();
    std::string out;
    char buf[200];
    std::snprintf(buf, sizeof buf, "calls %llu %llu %llu %llu\n", (unsigned long long)c.calls, (unsigned long long)c.call_blocks,
                  (unsigned long long)c.call_vregs, (unsigned long long)c.call_frame);
    out += buf;
    for (uint32_t i = 0; i < kIds; ++i)
        if (c.op[i]) { std::snprintf(buf, sizeof buf, "op %s %llu\n", op_name(i), (unsigned long long)c.op[i]); out += buf; }
    for (uint32_t i = 0; i < kIds; ++i)
        for (uint32_t k = 0; k < kIds; ++k)
            if (const uint64_t n = c.pair[size_t(i) * kIds + k]) {
                std::snprintf(buf, sizeof buf, "pair %s %s %llu\n", op_name(i), op_name(k), (unsigned long long)n); out += buf;
            }
    std::vector<std::pair<uint32_t, uint64_t>> t(c.triple.begin(), c.triple.end());
    std::sort(t.begin(), t.end());
    for (const auto& e : t) {
        std::snprintf(buf, sizeof buf, "triple %s %s %s %llu\n", op_name(e.first >> 16), op_name((e.first >> 8) & 255), op_name(e.first & 255),
                      (unsigned long long)e.second);
        out += buf;
    }
    return out + c.functions;
}
static_assert(kIds <= 256, "a triple is packed into three bytes");

// What the last two instructions of the running call were (one of these lives in every call of the loop).
struct Trail {
    uint32_t a = kIds, b = kIds;
    Trail(size_t blocks, size_t vregs, size_t frame) {
        Counts& c = counts();
        ++c.calls; c.call_blocks += blocks; c.call_vregs += vregs; c.call_frame += frame;
    }
    void see(const interp_bc::BcInstr& ins, const ThinFunction& f) {
        const uint32_t id = ins.op == interp_bc::OP_FALLBACK ? interp_bc::OP_COUNT + uint32_t(f.blocks[size_t(ins.a)].instrs[size_t(ins.b)].op) : ins.op;
        Counts& c = counts();
        ++c.op[id];
        if (b < kIds) ++c.pair[size_t(b) * kIds + id];
        if (a < kIds) ++c.triple[(a << 16) | (b << 8) | id];
        a = b; b = id;
    }
};

#if defined(__EMSCRIPTEN__)
// In the web module the page or the test asks for it: Module.UTF8ToString(Module._ember_interp_stats_report()).
extern "C" EMSCRIPTEN_KEEPALIVE inline const char* ember_interp_stats_report() { static std::string s; s = report(); return s.c_str(); }
#else
// Natively the report goes to the file EMBER_INTERP_STATS_OUT when the program ends.
struct AtExit {
    AtExit() {
        std::atexit([] {
            if (const char* p = std::getenv("EMBER_INTERP_STATS_OUT"))
                if (FILE* f = std::fopen(p, "wb")) { const std::string s = report(); std::fwrite(s.data(), 1, s.size(), f); std::fclose(f); }
        });
    }
};
inline AtExit at_exit_report;
#endif

}  // namespace interp_stats
}  // namespace ember
#endif
