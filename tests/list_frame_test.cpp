// list_frame_test: the frame a function needs for its lists and maps (GA-LANG-14 follow-up).
// Every statement on a list or a map used to keep its own temporaries in the frame of the function; a walk over a text
// map cost 344 bytes, so about 78 of them in one function pushed a cart off the native JIT and about 380 were refused.
// The temporaries of a statement that is over are reused now (src/thin_lower.cpp), never while the statement is running.
// This test lowers programs and measures `frame_size`, and the shape of the slots (no two live temporaries share a slot).
#include "../src/thin_lower.hpp"
#include "../src/thin_ir.hpp"
#include "../src/lexer.hpp"
#include "../src/parser.hpp"
#include "../src/sema.hpp"
#include "../src/codegen.hpp"
#include "../src/list_store.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <string>
#include <unordered_map>
#include <vector>

using namespace ember;

static int g_fail = 0;
static void check(bool cond, const std::string& msg) {
    std::printf("[%s] %s\n", cond ? "PASS" : "FAIL", msg.c_str());
    if (!cond) g_fail = 1;
}

struct Shape { const char* name; std::string globals, pre, body; };
struct Lowered {
    bool ok = false;              // sema and lowering accepted every function
    std::string why;              // the first refusal
    int64_t frame = -1;           // frame_size of `main`
    std::vector<ThinFunction> fns;
};

static Lowered lower(const std::string& src) {
    Lowered r;
    auto lr = tokenize(src, "<list_frame>");
    if (!lr.ok) { r.why = "lex"; return r; }
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) { r.why = "parse"; return r; }
    static std::deque<Program> programs;
    static std::deque<StructLayoutTable> layout_tables;
    Program& prog = programs.emplace_back(std::move(pr.program));
    std::unordered_map<std::string, int> slots;
    int si = 0;
    for (auto& fn : prog.funcs) { slots[fn.name] = si; fn.slot = si; ++si; }
    static std::deque<std::unordered_map<std::string, NativeSig>> native_tables;   // kept: the lowered calls point at their return types
    auto& natives = native_tables.emplace_back();
    register_list_natives(natives);
    OpOverloadTable overloads;
    StructLayoutTable& layouts = layout_tables.emplace_back(build_struct_layouts(prog));
    auto sr = sema(prog, natives, slots, 0, &overloads, &layouts);
    if (!sr.ok) { r.why = sr.errors.empty() ? "sema" : "sema: " + sr.errors[0].msg; return r; }
    GlobalsBlock gb;
    static std::vector<uint8_t> backing(1 << 20, 0);
    gb.base = int64_t(backing.data());
    uint32_t gi = 0, goff = 0;
    for (auto& g : prog.globals) {
        gb.index[g.name] = gi++;
        gb.types[g.name] = g.ty.get();
        gb.offsets[g.name] = goff;
        goff += 64;
    }
    CodeGenCtx ctx;
    ctx.globals_base = gb.base;
    ctx.globals_index = &gb.index;
    ctx.globals_types = &gb.types;
    ctx.globals_offsets = &gb.offsets;
    ctx.natives = &natives;
    ctx.script_slots = &slots;
    ctx.structs = &layouts;
    GlobalsBlock* saved = g_globals_for_codegen;
    g_globals_for_codegen = nullptr;
    r.ok = true;
    for (auto& fn : prog.funcs) {
        ThinFunction thf = lower_function(fn, ctx);
        if (thf.blocks.empty()) { r.ok = false; r.why = thf.non_serializable_reason; break; }
        if (fn.name == "main") r.frame = thf.frame.frame_size;
        r.fns.push_back(std::move(thf));
    }
    g_globals_for_codegen = saved;
    return r;
}

static std::string repeat(const std::string& s, int n) {
    std::string r;
    for (int i = 0; i < n; ++i) r += s;
    return r;
}

// `main` with n copies of `body` after `pre`
static std::string prog(const std::string& globals, const std::string& pre, const std::string& body, int n) {
    return globals + "fn main() -> i64 {\n" + pre + repeat(body, n) + " return tot;\n}\n";
}

// The home of every vreg that lives in the area below the locals: {offset, bytes, vreg, scope of its definition}.
struct Home { int32_t off; int32_t bytes; VReg v; uint32_t scope; int op; };
static std::vector<Home> homes_of(const ThinFunction& f) {
    std::vector<Home> hs;
    for (const auto& b : f.blocks)
        for (const auto& in : b.instrs) {
            if (in.op == ThinOp::LoadFrame && in.src1 == 0) continue;   // a read of a variable (or of a pair home): its "home" is the slot it reads
            if (in.dst == 0 || in.meta.frame_off == 0 || -int64_t(in.meta.frame_off) <= int64_t(f.frame.spill_base)) continue;
            const Type* t = (in.op == ThinOp::CallNative || in.op == ThinOp::CallScript || in.op == ThinOp::CallIndirect ||
                             in.op == ThinOp::CallCrossModule) ? in.ret_type : in.meta.type;
            hs.push_back({in.meta.frame_off, (t && (t->is_slice || t->is_lambda)) ? 16 : 8, in.dst, in.tc_scope, int(in.op)});
        }
    return hs;
}
static bool encloses(const std::vector<uint32_t>& parent, uint32_t outer, uint32_t inner) {
    for (uint32_t s = inner; s != 0 && s < parent.size(); s = parent[s]) if (s == outer) return true;
    return false;
}
// No two live temporaries share a slot: two vregs whose homes overlap in bytes must belong to scopes that are neither the same
// nor nested (a scope that holds a value while its body runs never gives the bytes to the body), and a vreg outside every scope
// overlaps nothing. Returns the number of violations.
static int audit(const std::vector<ThinFunction>& fns) {
    int bad = 0;
    for (const auto& f : fns) {
        auto hs = homes_of(f);
        for (size_t i = 0; i < hs.size(); ++i)
            for (size_t j = i + 1; j < hs.size(); ++j) {
                const Home &a = hs[i], &b = hs[j];
                if (a.v == b.v) continue;
                const bool overlap = a.off < b.off + b.bytes && b.off < a.off + a.bytes;
                if (!overlap) continue;
                const bool ok = a.scope != 0 && b.scope != 0 && a.scope != b.scope &&
                                !encloses(f.frame.tc_scope_parent, a.scope, b.scope) &&
                                !encloses(f.frame.tc_scope_parent, b.scope, a.scope);
                if (!ok) { if (bad < 3) std::printf("  overlap in %s: v%u at %d (%d bytes, scope %u, op %d) and v%u at %d (%d bytes, scope %u, op %d)\n", f.name.c_str(), a.v, a.off, a.bytes, a.scope, a.op, b.v, b.off, b.bytes, b.scope, b.op); ++bad; }
            }
    }
    return bad;
}

static int64_t frame_of(const Shape& s, int n, bool share, std::string* why = nullptr, bool* ok = nullptr) {
    g_thin_lower_no_share = !share;
    Lowered l = lower(prog(s.globals, s.pre, s.body, n));
    g_thin_lower_no_share = false;
    if (ok) *ok = l.ok;
    if (why) *why = l.why;
    return l.frame;
}

int main(int argc, char** argv) {
    const bool report = argc > 1;   // list_frame_test report: print the numbers only
    const std::string tot = "global tot: i64;\n";
    std::vector<Shape> shapes = {
        {"walk_text",   tot + "global ages: map[string]i64;\n", " ages[\"a\"] = 1;\n", " for (k in ages) { tot += ages[k]; }\n"},
        {"walk_number", tot + "global ages: map[u32]i64;\n", " ages[1] = 1;\n", " for (k in ages) { tot += ages[k]; }\n"},
        {"walk_list",   tot + "global xs: i64[..];\n", " push(xs, 1);\n", " for (x in xs) { tot += x; }\n"},
        {"put_text",    tot + "global ages: map[string]i64;\n", "", " ages[\"abc\"] = tot;\n"},
        {"push_list",   tot + "global xs: i64[..];\n", "", " push(xs, tot);\n"},
        {"copy_list",   tot + "global xs: i64[..];\nglobal ys: i64[..];\n", " push(xs, 1);\n", " ys = xs;\n"},
    };
    if (report) {
        for (auto& s : shapes)
            for (int n : {1, 2, 10, 78, 400}) {
                for (int share = 0; share < 2; ++share) {
                    std::string why; bool ok = false;
                    int64_t fr = frame_of(s, n, share != 0, &why, &ok);
                    std::printf("%-12s n=%-4d %-6s %s frame=%lld %s\n", s.name, n, share ? "shared" : "before", ok ? "ok " : "REF", (long long)fr, ok ? "" : why.substr(0, 60).c_str());
                }
            }
        return 0;
    }

    // 1. the numbers: before (no sharing) and after, 78 and 400 statements in one function
    for (auto& s : shapes) {
        bool ok78b = false, ok78a = false, ok400b = false, ok400a = false;
        std::string why400b;
        const int64_t b78 = frame_of(s, 78, false, nullptr, &ok78b);
        const int64_t a78 = frame_of(s, 78, true, nullptr, &ok78a);
        const int64_t a10 = frame_of(s, 10, true);
        frame_of(s, 400, false, &why400b, &ok400b);
        bool ok400s = false;
        const int64_t a400 = frame_of(s, 400, true, nullptr, &ok400s);
        std::printf("      %-12s 78 statements: %lld before, %lld after; 400: %s before, %lld after\n", s.name,
                    (long long)b78, (long long)a78, ok400b ? "ok" : "refused", (long long)a400);
        check(ok78b && ok78a, std::string(s.name) + ": 78 statements lower with and without sharing");
        check(a78 * 4 <= b78, std::string(s.name) + ": 78 statements need at most a quarter of the frame");
        check(ok400s && a400 <= 16384, std::string(s.name) + ": 400 statements lower in at most 16 KiB");
        check((a78 - a10) / 68 <= 24, std::string(s.name) + ": at most 24 bytes more per extra statement");
        if (std::string(s.name) == "walk_text") {
            check(!ok400b && why400b.find("exceeds") != std::string::npos, "walk_text: 400 walks are refused without sharing (the frame limit)");
            check(b78 > 30000 && a78 < 2048, "walk_text: 78 walks 33 KB before, under 2 KiB after");
        }
    }

    // 2. no two live temporaries share a slot: nested walks, a walk in an if in a walk, a copy in a loop, break and return
    const std::string nested = tot + "global a: map[u32]i64;\nglobal t: map[string]i64;\nglobal xs: i64[..];\nglobal ys: i64[..];\n"
        "fn f(n: i64) -> i64 {\n"
        " for (k in a) { for (j in a) { for (x in xs) { tot += a[k] * a[j] + x; } } }\n"
        " for (k in t) { if (t[k] > 1) { for (j in a) { if (a[j] > 2) { for (w in t) { tot += t[w] + a[j]; } } } } }\n"
        " let mut i: i64 = 0;\n"
        " while (i < 3) { ys = xs; for (x in ys) { if (x == 2) { break; } tot += x; } for (w in t) { if (t[w] == 5) { return tot; } } i += 1; }\n"
        " for (k in a) { tot += a[k]; }\n"
        " return tot;\n}\n"
        "fn main() -> i64 { return f(1); }\n";
    {
        Lowered l = lower(nested);
        check(l.ok, "nested shapes lower: " + l.why);
        int scoped = 0;
        for (const auto& f : l.fns) for (const auto& h : homes_of(f)) if (h.scope != 0) ++scoped;
        check(scoped > 20, "the nested program has homes inside scopes (" + std::to_string(scoped) + ")");
        check(audit(l.fns) == 0, "audit: no two live temporaries share a slot (nested walks, walk in if in walk, copy in a loop, break, return)");
        // every frame byte an instruction names lies inside the frame the function reserves (the stack rule of a host counts frame_size)
        int outside = 0;
        for (const auto& f : l.fns)
            for (const auto& b : f.blocks)
                for (const auto& in : b.instrs) {
                    if (in.meta.frame_off == 0) continue;
                    const Type* t = (in.op == ThinOp::CallNative || in.op == ThinOp::CallScript || in.op == ThinOp::CallIndirect ||
                                     in.op == ThinOp::CallCrossModule) ? in.ret_type : in.meta.type;
                    const int32_t bytes = (t && (t->is_slice || t->is_lambda)) ? 16 : 8;
                    if (in.meta.frame_off > -bytes || -int64_t(in.meta.frame_off) > int64_t(f.frame.frame_size)) ++outside;
                }
        check(outside == 0, "every home and slot lies inside frame_size (" + std::to_string(outside) + " outside)");
        // control: a nested scope that may take its parent's slots must be caught by the same audit
        g_thin_lower_fault = 1;
        Lowered lf = lower(nested);
        g_thin_lower_fault = 0;
        check(lf.ok && audit(lf.fns) > 0, "control: with fault 1 (nested scope takes its parent's slots) the audit finds the overlap");
    }
    // 2b. control 3 (the poison the random programs of tests/hostile/gen_scope.py run with): when a scope closes, every home of its
    //     vregs is written over, so a value read after its statement cannot go unseen
    {
        Lowered plain = lower(nested);
        g_thin_lower_fault = 3;
        Lowered lp = lower(nested);
        g_thin_lower_fault = 0;
        check(plain.ok && lp.ok, "the nested program lowers with the poison control");
        size_t homes = 0, poisoned = 0;
        for (size_t fi = 0; fi < lp.fns.size() && fi < plain.fns.size(); ++fi) {
            std::vector<int32_t> offs;
            for (const auto& h : homes_of(lp.fns[fi])) if (h.scope != 0) { offs.push_back(h.off); if (h.bytes == 16) offs.push_back(h.off + 8); }
            std::sort(offs.begin(), offs.end());
            offs.erase(std::unique(offs.begin(), offs.end()), offs.end());
            homes += offs.size();
            std::vector<VReg> pv;
            std::vector<int32_t> hit;
            for (const auto& b : lp.fns[fi].blocks)
                for (const auto& in : b.instrs) {
                    if (in.op == ThinOp::ConstInt && uint64_t(in.imm.i) == 0x5A5A5A5A5A5A5A5Aull) pv.push_back(in.dst);
                    if (in.op == ThinOp::StoreFrame && std::find(pv.begin(), pv.end(), in.src1) != pv.end()) hit.push_back(in.meta.frame_off);
                }
            for (int32_t o : offs) if (std::find(hit.begin(), hit.end(), o) != hit.end()) ++poisoned;
        }
        check(homes > 20 && poisoned == homes, "control 3 writes over every home of a closed scope (" + std::to_string(poisoned) + " of " + std::to_string(homes) + ")");
    }
    // 3. the retry: when the sharing check refuses a layout, the function is lowered again with every temporary on its own bytes
    {
        const Shape& s = shapes[0];
        const int64_t before = frame_of(s, 20, false);
        g_thin_lower_fault = 2;
        const int64_t retried = frame_of(s, 20, true);
        g_thin_lower_fault = 0;
        check(retried == before && before > 0, "a refused layout is lowered again as it was before sharing (" + std::to_string(retried) + " == " + std::to_string(before) + ")");
        // 3b. a deferred_size width mismatch on a scoped vreg also refuses the shared layout and retries without sharing
        const uint64_t r0 = g_thin_lower_retried_fns.load();
        g_thin_lower_fault = 4;
        const int64_t mismatch_retried = frame_of(s, 20, true);
        g_thin_lower_fault = 0;
        check(mismatch_retried == before && g_thin_lower_retried_fns.load() == r0 + 1,
              "a deferred_size width mismatch retries without sharing (" + std::to_string(mismatch_retried) + " == " + std::to_string(before) + ")");
    }
    return g_fail;
}
