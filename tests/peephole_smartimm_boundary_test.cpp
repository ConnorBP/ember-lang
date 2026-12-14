// peephole_smartimm_boundary_test — the Stage-1 SmartImm peephole must only
// rewrite `mov r64, imm64` at real instruction boundaries.
//
// Regression for F87: SmartImmPass scanned the final code buffer byte by byte
// and rewrote any `48|49 B8..BF` pair whose next 8 bytes fit 32 bits, even
// when the pair sat inside another instruction's disp32/imm32/rel32 field.
// `mov [rbp-0x47B8], rax` (48 89 85 48 B8 FF FF) followed by `mov rax, 0`
// was rewritten into an out-of-frame store + `mov eax, 0x90909090`.
// With the emitter-recorded boundary list (PeepholeCtx::literal_imm64_sites)
// only the real literal site may change. Also pins: REX.B (r8..r15) never
// takes the REX-less `B8 imm32` form (that would retarget the write to eax),
// and a guarded (relocatable) imm64 is never touched.
//
// Self-contained: links only src/peephole.cpp.

#include "../src/peephole.hpp"

#include <cstdint>
#include <cstdio>
#include <unordered_map>
#include <vector>

using namespace ember;

static int g_fail = 0;
static void ck(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_fail;
}

static bool run_smartimm(std::vector<uint8_t>& code, const std::vector<uint32_t>* sites,
                         PeepholeGuardedRegions guarded = {}) {
    static const std::unordered_map<uint32_t, uint32_t> no_labels;
    PeepholeCtx ctx{ code, no_labels, std::move(guarded) };
    ctx.literal_imm64_sites = sites;
    SmartImmPass p;
    bool any = false;
    while (p.run(ctx)) any = true;
    return any;
}

int main() {
    // 1. Misaligned `48 B8` inside a disp32 must not be rewritten.
    {
        const std::vector<uint8_t> orig = {
            0x48, 0x89, 0x85, 0x48, 0xB8, 0xFF, 0xFF,             // mov [rbp-0x47B8], rax
            0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0,                   // mov rax, 0   (site 7)
            0xC3 };
        std::vector<uint8_t> code = orig;
        const std::vector<uint32_t> sites = {7};
        run_smartimm(code, &sites);
        bool store_intact = true;
        for (size_t i = 0; i < 7; ++i) store_intact &= (code[i] == orig[i]);
        ck(store_intact, "[1] disp32 bytes of the preceding store are unchanged");
        const std::vector<uint8_t> want_mov = {0xB8, 0, 0, 0, 0, 0x90, 0x90, 0x90, 0x90, 0x90};
        bool mov_ok = true;
        for (size_t i = 0; i < want_mov.size(); ++i) mov_ok &= (code[7 + i] == want_mov[i]);
        ck(mov_ok, "[1] the real literal site shrinks to `mov eax, 0` + NOP pad");
        ck(code.back() == 0xC3, "[1] trailing ret intact");
    }
    // 2. REX.B literal (mov r8, 5) takes the sign-extended REX.W C7 form.
    {
        std::vector<uint8_t> code = {0x49, 0xB8, 5, 0, 0, 0, 0, 0, 0, 0};
        const std::vector<uint32_t> sites = {0};
        run_smartimm(code, &sites);
        const std::vector<uint8_t> want = {0x49, 0xC7, 0xC0, 5, 0, 0, 0, 0x90, 0x90, 0x90};
        ck(code == want, "[2] mov r8, 5 -> 49 C7 C0 imm32 (never REX-less B8 = mov eax)");
    }
    // 3. A guarded (relocatable) imm64 is never touched, even at a site.
    {
        std::vector<uint8_t> code = {0x48, 0xB8, 1, 0, 0, 0, 0, 0, 0, 0};
        const std::vector<uint8_t> orig = code;
        const std::vector<uint32_t> sites = {0};
        PeepholeGuardedRegions g; g.imm64_offsets.insert(2);
        run_smartimm(code, &sites, std::move(g));
        ck(code == orig, "[3] guarded imm64 left as a 10-byte mov");
    }
    // 4. A literal too wide for imm32 is left alone.
    {
        std::vector<uint8_t> code = {0x48, 0xB8, 0xF0, 0xDE, 0xBC, 0x9A, 0x78, 0x56, 0x34, 0x12};
        const std::vector<uint8_t> orig = code;
        const std::vector<uint32_t> sites = {0};
        ck(!run_smartimm(code, &sites) && code == orig, "[4] 64-bit literal unchanged");
    }
    // 5. An empty boundary list rewrites nothing (no byte scan).
    {
        std::vector<uint8_t> code = {0x48, 0xB8, 7, 0, 0, 0, 0, 0, 0, 0};
        const std::vector<uint8_t> orig = code;
        const std::vector<uint32_t> sites;
        ck(!run_smartimm(code, &sites) && code == orig, "[5] no recorded sites -> no rewrite");
    }
    std::printf("%s (%d failure%s)\n", g_fail ? "FAILED" : "PASSED", g_fail, g_fail == 1 ? "" : "s");
    return g_fail ? 1 : 0;
}
