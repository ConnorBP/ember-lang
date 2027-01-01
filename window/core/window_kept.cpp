// window_kept.cpp - the sources that were read last. A server reads the same source for every run it checks, and what comes out of it (Reading, window_internal.hpp) is the same each
// time and const for the runs that hold it. So a few are kept between the runs. What makes it a thing that no run can notice:
//   - a source is taken for the same only when it is, byte for byte;
//   - a run gets copies of whatever it can write (its globals, its lists, texts), never the kept thing itself;
//   - the memory is lent: whoever finds none left (new, a list, ew_alloc) takes it from here first, so a run never ends for the sake of what is kept;
//   - what would be too much goes before a source is read, so that reading never needs more memory than it did without this;
//   - giving one back works when there is no memory at all: the tree of a source is taken apart with a list of the nodes still to go (src/ast.hpp, teardown), a list that
//     grows with the longest expression (60,000 numbers in a constant), and that from a destructor, where no memory is the end of the whole instance. So each has room for
//     that list beside it, which is let go first.
#include "window_internal.hpp"

#include "ast_visitor.hpp"

#include <new>

namespace ember::window {

namespace {
constexpr size_t kKept = 4;                // sources
constexpr size_t kKeptText = 262144;       // bytes of text in all of them together; one that is longer is kept alone
std::shared_ptr<Reading> g_kept[kKept];    // the one used last first; no holes. (no list that could ask for memory while `new` is looking for some)

// `new` calls this when it finds no memory, and tries again when it returns. With nothing left to give it says no, and lets the air go: on the way out of a start or a step there are
// destructors that ask for memory too (the tree of a source that was half read), and words to be written down about it.
constexpr size_t kAir = 65536;
void* g_air = nullptr;
void no_memory() {
    if (forget_readings(false)) return;
    std::free(g_air);
    g_air = nullptr;
    throw std::bad_alloc();
}
[[maybe_unused]] const bool g_asked = (std::set_new_handler(&no_memory), true);

// Bytes enough for that list: the nodes of the largest expression (or the arms of the longest chain of else if), and as it doubles when it is full, the old ones, the new
// ones and the holes of those before: four times as much.
size_t room_for_the_end(const Program& prog) {
    size_t nodes = 0, most = 0, ifs = 0;
    AstVisitor look;
    auto next = [&] { most = std::max(most, nodes); nodes = 0; };      // (what follows is another expression's)
    look.sf = [&](const Stmt& s) {
        next();
        if (ast_as<const IfStmt*>(&s)) ++ifs;
        else if (const auto* a = ast_as<const StaticAssertStmt*>(&s)) look.opt(a->cond);      // (the visitor passes by these, and by two of the expressions below)
    };
    look.ef = [&](const Expr& e) {
        ++nodes;
        if (const auto* c = ast_as<const CallExpr*>(&e)) look.opt(c->tc_lowered);
        else if (const auto* x = ast_as<const IndexExpr*>(&e)) look.opt(x->tc_lowered);
    };
    for (const FuncDecl& f : prog.funcs) look.block(f.body);
    for (const GlobalDecl& g : prog.globals) { next(); look.opt(g.init); }
    for (const StaticAssertStmt& a : prog.static_asserts) { next(); look.opt(a.cond); }
    for (const EnumDecl& e : prog.enums) for (const EnumVariant& v : e.variants) { next(); look.opt(v.explicit_value); }
    next();
    return 4096 + 4 * sizeof(ExprPtr) * std::max(most, ifs);
}

void drop(size_t i) {
    std::shared_ptr<Reading> gone = std::move(g_kept[i]);      // (its end comes when the row is in order again)
    for (; i + 1 < kKept; ++i) g_kept[i] = std::move(g_kept[i + 1]);
}
}  // namespace

std::shared_ptr<Reading> kept_reading(const uint8_t* src, uint32_t len) {
    for (size_t i = 0; i < kKept && g_kept[i]; ++i) {
        const Reading& g = *g_kept[i];
        if (!faults().kept_any && (g.source.size() != len || (len && std::memcmp(g.source.data(), src, len) != 0))) continue;
        for (; i > 0; --i) std::swap(g_kept[i], g_kept[i - 1]);
        return g_kept[0];
    }
    return nullptr;
}

void room_for_reading(uint32_t len) {
    size_t text = len, n = 0;
    while (n + 1 < kKept && g_kept[n] && text + g_kept[n]->source.size() <= kKeptText) text += g_kept[n++]->source.size();
    while (g_kept[n]) drop(n);
}

void keep_reading(const std::shared_ptr<Reading>& g) {
    if (!faults().kept_no_spare) {
        try { g->spare = std::malloc(room_for_the_end(g->prog)); } catch (const std::bad_alloc&) {}
        if (!g->spare) return;         // no memory for it: then this source is its run's alone
    }
    if (g_kept[kKept - 1]) drop(kKept - 1);
    for (size_t i = kKept - 1; i > 0; --i) g_kept[i] = std::move(g_kept[i - 1]);
    g_kept[0] = g;
}

void take_air() { if (!g_air && !faults().no_air) g_air = std::malloc(kAir); }

size_t kept_readings(size_t* text) {
    size_t n = 0, sum = 0;
    for (; n < kKept && g_kept[n]; ++n) sum += g_kept[n]->source.size();
    if (text) *text = sum;
    return n;
}

bool forget_readings(bool all) {
    if (faults().kept_for_good && !all) return false;
    bool some = false;
    for (size_t i = kKept; i-- > 0;)
        if (g_kept[i] && (all || g_kept[i].use_count() == 1)) { drop(i); some = true; }
    return some;
}

}  // namespace ember::window
