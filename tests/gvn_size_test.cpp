// gvn_size_test: the memory and time of the gvn pass on a function of many plain ifs (a chain of 2,000 diamonds, 4,000 blocks). The pass used to keep a copy of
// its tables for every block of the dominator chain, so its memory grew with the square of the number of blocks (hundreds of MB here). Now a function above
// a size the pass can afford is left as it is (the pass declines), and the biggest function it still works on stays small.
// CONTROL: a function of 100 ifs is still optimised (the redundant constant of its blocks is merged), so the limit is not "never".
#include "../src/ember_pass.hpp"
#include "../src/ember_pass_registry.hpp"
#include "../src/thin_ir.hpp"
#include "../src/codegen.hpp"
#include "../src/ast.hpp"
#include "../extensions/opt/ext_opt.hpp"
#if defined(__unix__) || defined(__APPLE__)
#include <sys/resource.h>
#define GVN_SIZE_HAS_RSS 1
#endif
#if defined(__SANITIZE_ADDRESS__)
#define GVN_SIZE_SANITIZED 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define GVN_SIZE_SANITIZED 1
#endif
#endif
#include <cstdio>
#include <memory>
#include <string>
using namespace ember;

static int g_fail = 0;
static void ok(bool c, const std::string& what) { if (!c) { std::printf("FAIL %s\n", what.c_str()); ++g_fail; } }
// The largest size of the process so far in KB; -1 where it cannot be asked (Windows) or says nothing (an address sanitizer build keeps freed
// memory): the memory check is then left out and the other two still run.
static long max_rss_kb() {
#if defined(GVN_SIZE_HAS_RSS) && !defined(GVN_SIZE_SANITIZED)
    struct rusage r; getrusage(RUSAGE_SELF, &r);
#if defined(__APPLE__)
    return long(r.ru_maxrss / 1024);   // bytes there
#else
    return r.ru_maxrss;
#endif
#else
    return -1;
#endif
}

// k diamonds: block 2i tests a flag, 2i+1 is the arm, the next header is the join. Every block computes the same constant twice.
static ThinFunction diamonds(int k) {
    ThinFunction f;
    f.name = "d";
    f.ret_type = &type_i64();
    VReg v = 1;
    auto konst = [&](int64_t c) { ThinInstr in; in.op = ThinOp::ConstInt; in.dst = v++; in.imm.i = c; in.meta.type = &type_i64(); in.meta.width = 8; return in; };
    auto add = [&](VReg a, VReg b) { ThinInstr in; in.op = ThinOp::Add; in.dst = v++; in.src1 = a; in.src2 = b; in.meta.type = &type_i64(); in.meta.width = 8; return in; };
    for (int i = 0; i < k; ++i) {
        ThinBlock h, arm;
        h.id = uint32_t(2 * i);
        arm.id = uint32_t(2 * i + 1);
        h.instrs.push_back(konst(7));
        const VReg c1 = v - 1;
        h.instrs.push_back(konst(1));
        const VReg flag = v - 1;
        h.instrs.push_back(add(c1, flag));
        h.instrs.push_back(add(c1, flag));   // the same sum again: redundant
        h.term.kind = TermKind::Branch; h.term.cond = flag; h.term.target = arm.id; h.term.false_target = uint32_t(2 * i + 2);
        arm.instrs.push_back(add(c1, flag));
        arm.term.kind = TermKind::Jmp; arm.term.target = uint32_t(2 * i + 2);
        f.blocks.push_back(h);
        f.blocks.push_back(arm);
    }
    ThinBlock last;
    last.id = uint32_t(2 * k);
    last.instrs.push_back(konst(5));
    last.term.kind = TermKind::Return; last.term.ret = v - 1;
    f.blocks.push_back(last);
    return f;
}
static size_t count_adds(const ThinFunction& f) {
    size_t n = 0;
    for (const ThinBlock& b : f.blocks) for (const ThinInstr& in : b.instrs) n += in.op == ThinOp::Add;
    return n;
}
static void run_gvn(ThinFunction& f) {
    auto reg = std::make_unique<EmberPassRegistry>();
    ext_opt::register_passes(*reg);
    EmberPassManager pm;
    pm.add_pass_concept(reg->create("gvn"));
    EmberAnalysisManager am;
    pm.run_checked(f, am);
}
int main() {
    {   // control: a small function is optimised
        ThinFunction f = diamonds(100);
        const size_t before = count_adds(f);
        run_gvn(f);
        ok(count_adds(f) < before, "a function of 100 ifs is still optimised (adds " + std::to_string(before) + " -> " + std::to_string(count_adds(f)) + ")");
    }
    {   // the big one: bounded memory
        ThinFunction f = diamonds(2000);
        const long before = max_rss_kb();
        run_gvn(f);
        if (before >= 0) {
            const long grew_mb = (max_rss_kb() - before) / 1024;
            std::printf("2,000 ifs: the pass grew the process by %ld MB\n", grew_mb);
            ok(grew_mb < 120, "gvn on 2,000 ifs stays under 120 MB (grew " + std::to_string(grew_mb) + " MB)");
        } else {
            std::printf("2,000 ifs: the size of the process is not measured in this build\n");
        }
    }
    {   // over 10,000 blocks the pass leaves the function as it is (its tables are a byte for each pair of blocks)
        ThinFunction f = diamonds(5100);
        const size_t before = count_adds(f);
        run_gvn(f);
        ok(count_adds(f) == before, "a function of more than 10,000 blocks is left as it is");
    }
    std::printf("gvn_size_test: %s\n", g_fail ? "FAIL" : "PASS");
    return g_fail ? 1 : 0;
}
