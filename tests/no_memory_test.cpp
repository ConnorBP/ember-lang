// no_memory_test - what the front end and the lists do when there is no memory left. operator new of this program can be told to fail.
//   1. Taking a program's tree down asks for no memory (a destructor may not fail: it ended the process, and with it an engine in a page).
//   2. A list, a map and a map of texts that cannot note the block they are about to replace refuse the growth, and nothing is lost: the
//      script's trap is "out of memory", every block that was given out is still known, and the list goes on working when there is memory again.
#include "../src/ast.hpp"
#include "../src/context.hpp"
#include "../src/lexer.hpp"
#include "../src/list_store.hpp"
#include "../src/parser.hpp"
#include "../src/store_context.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <set>
#include <string>
#include <vector>

using namespace ember;

static bool g_none = false;      // no memory for operator new
static long g_asked = 0;         // how often it was asked meanwhile
void* operator new(std::size_t n) {
    if (g_none) { ++g_asked; throw std::bad_alloc(); }
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

// Blocks come from malloc, so a growth gets its block and only the note about the old one has no memory.
struct Counting : ListBlockAllocator {
    std::set<void*> live;
    void* alloc(size_t n) override { const bool none = g_none; g_none = false; void* p = std::calloc(1, n ? n : 1); live.insert(p); g_none = none; return p; }
    int told = 0;      // how often the store said that it found no memory itself (Ember Window calls a run false otherwise, when only the engine was full)
    void none_left() override { ++told; }
    void release(void* p, size_t) override { if (!p) return; const bool none = g_none; g_none = false; live.erase(p); g_none = none; std::free(p); }
};

static void trees() {
    std::string many = "fn main() -> i64 { let a: i64 = 1";
    for (int i = 0; i < 20000; ++i) many += i % 3 == 0 ? " + f(a, (a * 2) as i32, -a)" : i % 3 == 1 ? " - xs[a + 1].b[a]" : " + (a > 1 ? a : S { x: a, y: [a, 2] }.x)";
    many += "; return a; }\nfn g() { let t = \"x\"; }\n";
    auto lr = tokenize(many, "<many>");
    auto pr = std::make_unique<ParseResult>(parse(std::move(lr.toks)));
    CHECK(pr->ok);
    g_asked = 0; g_none = true;
    pr.reset();                   // (the old one asked here, in a destructor: std::terminate)
    g_none = false;
    CHECK(g_asked == 0);
    // control: a list of work in a vector, as it was, does ask
    g_asked = 0; g_none = true;
    try { std::vector<ExprPtr> work; work.push_back(nullptr); } catch (const std::bad_alloc&) {}
    g_none = false;
    CHECK(g_asked == 1);
}

static void lists() {
    Counting A;
    {
        std::vector<uint8_t> g(256, 0);
        context_t ctx;
        ctx.budget_remaining = int64_t(1) << 40;
        StoreContextScope scope(&ctx);
        ListStore s(g.data(), g.size(), {{16, 8, 0, "xs"}, {64, 8, 8, "m"}, {128, 8, 16, "t", 1}}, std::make_shared<StoreQuota>(), &A);
        uint8_t *X = g.data() + 16, *M = g.data() + 64, *T = g.data() + 128;
        auto at = [&](size_t off, int64_t i) -> int64_t& { uint64_t p; std::memcpy(&p, g.data() + off, 8); return reinterpret_cast<int64_t*>(p)[i]; };
        const auto key = [](int64_t i) { return "key" + std::to_string(i); };
        auto put = [&](const std::string& k) { return s.text_put(T, 1, reinterpret_cast<const uint8_t*>(k.data()), int64_t(k.size())); };
        int refused = 0;
        for (int64_t i = 0; i < 200; ++i) {
            const std::string k = key(i);
            for (int kind = 0; kind < 3; ++kind) {
                const auto go = [&]() { return kind == 0 ? s.push(X, 1) : kind == 1 ? s.map_put(M, 1, i * 7) : put(k); };
                const size_t blocks = A.live.size();
                g_none = true;
                const int64_t r = go();
                g_none = false;
                if (r < 0) {
                    ++refused;
                    CHECK(A.told == refused);
                    CHECK(ctx.pending_trap == TrapReason::OutOfMemory);
                    CHECK(A.live.size() == blocks);          // no block was taken that nobody knows
                    clear_pending_trap(&ctx);
                    ctx.budget_remaining = int64_t(1) << 40;
                    CHECK(go() == i);                        // and with memory again it goes on where it was
                } else CHECK(r == i);
            }
            at(16, i) = i * 3;
        }
        CHECK(refused >= 6);      // every kind has grown several times after its first block
        for (int64_t i = 0; i < 200; ++i) { const std::string k = key(i); CHECK(at(16, i) == i * 3 && s.map_find(M, 1, i * 7) == i && s.text_find(T, 1, reinterpret_cast<const uint8_t*>(k.data()), int64_t(k.size())) == i); }
    }
    CHECK(A.live.empty());        // the store gives back every block it took
}

int main() {
    trees();
    lists();
    std::printf("no_memory_test: %s\n", fails ? "FAIL" : "ok");
    return fails ? 1 : 0;
}
