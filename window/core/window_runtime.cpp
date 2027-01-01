// window_runtime.cpp - compiling a game, running its three functions, the status of a run. Plan 2.1 (what the console keeps) and 2.2.
#include "window_internal.hpp"

#include "ast_visitor.hpp"
#include "lexer.hpp"
#include "parser.hpp"
#include "sema.hpp"
#include "sema_guard.hpp"   // last: it renames suggest_nearest for everything after it

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <functional>
#include <new>
#include <set>
#include <unordered_set>

namespace ember { extern GlobalsBlock* g_globals_for_codegen; }

namespace ember::window {

#ifdef EW_TEST_FAULTS
Faults g_faults;
#endif
bool ew_test_fault(const char* name, bool on) {
#ifdef EW_TEST_FAULTS
    struct F { const char* n; bool Faults::*p; };
    static const F table[] = {{"no_phase_check", &Faults::no_phase_check}, {"no_list_copy", &Faults::no_list_copy},
                              {"allow_remove_swap", &Faults::allow_remove_swap}, {"shut_put", &Faults::shut_put},
                              {"no_name_scope", &Faults::no_name_scope}, {"no_work_run", &Faults::no_work_run},
                              {"static_leak", &Faults::static_leak}, {"no_repeat_rule", &Faults::no_repeat_rule},
                              {"no_input_check", &Faults::no_input_check}, {"hash_skip_last_field", &Faults::hash_skip_last_field},
                              {"sound_charges", &Faults::sound_charges}, {"no_list_memory", &Faults::no_list_memory},
                              {"no_memory_note", &Faults::no_memory_note}, {"native_no_memory", &Faults::native_no_memory},
                              {"host_exception_traps", &Faults::host_exception_traps}, {"game_stays", &Faults::game_stays},
                              {"game_no_texts", &Faults::game_no_texts}, {"game_fits_all", &Faults::game_fits_all}, {"warnings_stay", &Faults::warnings_stay}, {"views_compare", &Faults::views_compare},
                              {"game_sum_unseen", &Faults::game_sum_unseen}, {"texts_unseen", &Faults::texts_unseen}, {"other_names", &Faults::other_names}, {"long_chains", &Faults::long_chains},
                              {"params_unseen", &Faults::params_unseen}, {"params_shared", &Faults::params_shared}, {"param_anywhere", &Faults::param_anywhere}, {"hash_no_params", &Faults::hash_no_params},
                              {"kept_dirty", &Faults::kept_dirty}, {"kept_any", &Faults::kept_any}, {"kept_for_good", &Faults::kept_for_good}, {"kept_no_spare", &Faults::kept_no_spare}, {"no_air", &Faults::no_air}, {"draw_half_back", &Faults::draw_half_back},
                              {"hash_shallow", &Faults::hash_shallow}};
    for (const F& f : table)
        if (std::strcmp(f.n, name) == 0) { g_faults.*(f.p) = on; forget_readings(true); return true; }      // (some faults are of the reading)
#else
    (void)name; (void)on;
#endif
    return false;
}
void ew_test_fault_clear() {
#ifdef EW_TEST_FAULTS
    g_faults = Faults{};
    forget_readings(true);
#endif
}

// ---- the one static variable of the core that a run's code can reach: who is running ----------------------------------------
static EwRun* g_current = nullptr;
EwRun* current() { return g_current; }
RunScope::RunScope(EwRun* r) : before(g_current) { g_current = r; }
RunScope::~RunScope() { g_current = before; }

void charge(int64_t units) {
    EwRun* r = g_current;
    if (!r || !r->active || units <= 0) return;
    int64_t& b = r->active->budget_remaining;
    b = b > units ? b - units : 0;
}

void* ListMemory::alloc(size_t bytes) {
    void* p = faults().no_list_memory ? nullptr : std::calloc(1, bytes ? bytes : 1);
    if (!p && !faults().no_list_memory && forget_readings(false)) p = std::calloc(1, bytes ? bytes : 1);
    if (!p && !faults().no_memory_note) ran_out = true;
    return p;
}
void ListMemory::release(void* p, size_t) { std::free(p); }

void Diag::add(const char* kind, uint32_t line, uint32_t col, const std::string& msg) {
    if (std::strcmp(kind, "warn") != 0 && std::strcmp(kind, "trap") != 0 && std::strcmp(kind, "draw") != 0) failed = true;
    if (records >= kMaxDiagRecords) {        // full: a warning is left out, and what is no warning takes the place of the last one
        if (std::strcmp(kind, "warn") == 0 || faults().warnings_stay) return;
        const size_t at = text.compare(0, 5, "warn\t") == 0 && text.find("\nwarn\t") == std::string::npos ? 0 : text.rfind("\nwarn\t");
        if (at == std::string::npos) return;
        const size_t from = at == 0 ? 0 : at + 1;
        text.erase(from, text.find('\n', from) + 1 - from);
        --records;
    }
    ++records;
    text += kind; text += '\t'; text += std::to_string(line); text += '\t'; text += std::to_string(col); text += '\t';
    for (char c : msg) text += (c == '\t' || c == '\n' || c == '\r') ? ' ' : c;
    text += '\n';
}

EwRun::EwRun() {
    static const uint32_t pal[16] = {0x0b0e14ff, 0x151b27ff, 0x212a3aff, 0x323e53ff, 0x4b5a70ff, 0x71819aff, 0xa5b2c4ff, 0xdde5eeff,
                                     0x3e1316ff, 0x8e1d19ff, 0xd4401cff, 0xf47b1bff, 0xffb53dff, 0xffe38bff, 0xfff8e7ff, 0x4b9bc9ff};
    std::memcpy(palette, pal, sizeof palette);
}
EwRun::~EwRun() {
#ifdef EW_TEST_FAULTS
    if (faults().kept_dirty && read) const_cast<Reading&>(*read).first.assign(block(*this), block(*this) + store.size());
#endif
    leave_area(*this);
}

// ---- random numbers (the header, "random numbers") -------------------------------------------------------------------------
uint64_t next_rng(uint64_t& s) {
    uint64_t z = (s += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}
int64_t rnd_from(uint64_t& s, int64_t n) {
    if (n <= 0) return 0;
    const uint64_t v = next_rng(s);
    if (uint64_t(n) <= (uint64_t(1) << 32)) return int64_t(((v >> 32) * uint64_t(n)) >> 32);
    return int64_t(v % uint64_t(n));
}

bool limits_ok(const EwLimits& l, const Params& params, std::string* why) {
    auto bad = [&](const char* name) { if (why) *why = std::string("limit '") + name + "' is outside its range"; return false; };
#define L(f) if (l.f < kLeastLimits.f || l.f > kMostLimits.f) return bad(#f);
    L(steps) L(log_bytes) L(work_step) L(work_entry) L(depth) L(work_draw) L(work_run)
#undef L
    if (params.n > kMaxParams) { if (why) *why = std::to_string(params.n) + " params, and a run has at most " + std::to_string(kMaxParams); return false; }
    return true;
}

// ---- compiling ------------------------------------------------------------------------------------------------------------
namespace {

// Count the nodes of the tree that the by-value structs make (plan 2.1; the console's own rule, copied: one source can ask for 2^K of them).
bool struct_tree_too_big(const StructLayoutTable& L) {
    constexpr uint64_t kLimit = 4096;
    constexpr int kMaxDepth = 256;
    int depth = 0;
    std::unordered_map<std::string, uint64_t> memo;
    std::unordered_map<std::string, bool> open;
    std::function<uint64_t(const std::string&)> count = [&](const std::string& name) -> uint64_t {
        const auto mi = memo.find(name);
        if (mi != memo.end()) return mi->second;
        if (open[name]) return 0;
        const auto it = L.find(name);
        if (it == L.end()) return 0;
        if (depth >= kMaxDepth) return kLimit + 1;
        ++depth;
        open[name] = true;
        uint64_t n = 1;
        for (const std::string& f : it->second.field_names) {
            const auto fi = it->second.fields.find(f);
            if (fi == it->second.fields.end() || !fi->second.ty) continue;
            const Type* t = fi->second.ty;
            while ((t->array_len > 0 || t->is_slice) && t->elem) t = t->elem.get();
            if (!t->struct_name.empty()) n = std::min<uint64_t>(kLimit + 1, n + count(t->struct_name));
        }
        open[name] = false;
        --depth;
        memo[name] = n;
        return n;
    };
    for (const auto& kv : L)
        if (count(kv.first) > kLimit) return true;
    return false;
}

constexpr size_t kMaxGameInstrs = size_t(1) << 19;

struct GlobalsGuard { ~GlobalsGuard() { g_globals_for_codegen = nullptr; } };

// Constants the game gets without declaring them: the keys and the others of EW_CONST_LIST.
std::string constants_for(const std::unordered_set<std::string>& used) {
    std::string s;
#define X(n, name, code) if (used.count(name)) s += std::string("const ") + name + ": i64 = " + std::to_string(n) + ";\n";
    EW_KEY_LIST(X)
#undef X
#define X(name, value) if (used.count(name)) s += std::string("const ") + name + ": i64 = " + std::to_string(value) + ";\n";
    EW_CONST_LIST(X)
#undef X
    return s;
}

struct Ann { const char* name; uint32_t bit; };

// The language compares two views (T[]) and two lambdas by the address where they lie; only two texts with == and != are compared by their letters (sema has made a call of
// that: is_overload). An address depends on whatever else is in the memory: a page and a server would play two different games. Not in Ember Window.
void refuse_addresses(const Program& prog, Diag& d) {
    if (faults().views_compare) return;
    AstVisitor look;
    look.ef = [&](const Expr& e) {
        const auto* b = ast_as<const BinExpr*>(&e);
        if (!b || b->is_overload || b->op < BinExpr::Op::Eq || b->op > BinExpr::Op::Ge || !b->lhs || !b->lhs->ty || !(b->lhs->ty->is_slice || b->lhs->ty->is_lambda)) return;
        const bool text = b->lhs->ty->is_slice && b->lhs->ty->elem && b->lhs->ty->elem->prim == Prim::U8;
        d.add("load", e.loc.line, e.loc.col, text ? "two texts can only be compared with == and != in Ember Window: < and > would compare the places in the memory where they lie; compare their letters one by one"
                                                  : "two views or lambdas cannot be compared in Ember Window: it would compare the places in the memory where they lie; compare their elements");
    };
    for (const FuncDecl& fn : prog.funcs) look.block(fn.body);
}

}  // namespace

bool read_source(Reading& r, const uint8_t* src, uint32_t len, Diag& d) {
    if (len > kMaxSourceBytes) {
        d.add("load", 0, 0, "the source is longer than " + std::to_string(kMaxSourceBytes) + " bytes");
        return false;
    }
    r.source.assign(reinterpret_cast<const char*>(src), len);
    sha256(src, len, r.sha);
    LexResult lr = tokenize(r.source, "<game>");
    if (!lr.ok) { d.add("lex", lr.err_line, lr.err_col, lr.error); return false; }
    std::unordered_set<std::string> used;
    for (const Token& t : lr.toks)
        if (t.kind == Tk::Ident) used.insert(t.text);
    ParseResult pr = parse(std::move(lr.toks));
    if (!pr.ok) {
        for (const auto& e : pr.errors) d.add("parse", e.line, e.col, e.msg);
        if (pr.errors.empty()) d.add("parse", pr.err_line, pr.err_col, pr.error);
        return false;
    }
    r.prog = std::move(pr.program);
    if (!r.prog.links.empty()) {
        d.add("load", r.prog.links[0].loc.line, r.prog.links[0].loc.col, "link is not available in Ember Window");
        return false;
    }
    if (r.prog.funcs.empty()) { d.add("load", 1, 1, "no functions in the game"); return false; }

    // The constants (keys and the like): a second small source, its declarations in front of the game's, for the names the game uses and does not declare
    {
        std::set<std::string> own;
        for (const auto& g : r.prog.globals) own.insert(g.name);
        std::unordered_set<std::string> want;
        for (const auto& u : used) if (!own.count(u)) want.insert(u);
        const std::string pre = constants_for(want);
        if (!pre.empty()) {
            LexResult l2 = tokenize(pre, "<constants>");
            ParseResult p2 = parse(std::move(l2.toks));
            if (!l2.ok || !p2.ok) { d.add("internal", 0, 0, "the constants of Ember Window do not parse"); return false; }
            r.prog.globals.insert(r.prog.globals.begin(), std::make_move_iterator(p2.program.globals.begin()), std::make_move_iterator(p2.program.globals.end()));
        }
    }

    // Annotations: @entry the language knows; @on_step and @on_draw are taken out before sema and remembered (plan 2.1)
    static const char* const kKnownOthers[] = {"entry", "on_step", "on_draw"};
    static const char* const kRefused[][2] = {
        {"on_tick", "Ember Window has @on_step (60 a second, the rules) and @on_draw (once a frame, only drawing)"},
        {"on_reload", "Ember Window has no hot reload"},
        {"shader", "Ember Window has no shaders"},
        {"land", "Ember Window has no block world"}, {"far", "Ember Window has no block world"}, {"wake", "Ember Window has no block world"}};
    std::string names[3];
    int counts[3] = {0, 0, 0};
    for (auto& f : r.prog.funcs) {
        for (size_t i = 0; i < f.annotations.size();) {
            const std::string an = f.annotations[i].name;
            bool erase = false;
            bool refused = false;
            for (const auto& rf : kRefused)
                if (an == rf[0]) { d.add("load", f.annotations[i].line, f.annotations[i].col, "@" + an + " is not available: " + rf[1]); refused = true; }
            if (!refused) {
                int k = -1;
                for (int j = 0; j < 3; ++j) if (an == kKnownOthers[j]) k = j;
                if (k >= 0) {
                    ++counts[k];
                    names[k] = f.ns.empty() ? f.name : f.ns + "::" + f.name;
                    if (k > 0) erase = true;
                } else {
                    const std::string near = suggest_nearest(an, std::vector<std::string>{"entry", "on_step", "on_draw"});
                    if (!near.empty()) d.add("load", f.annotations[i].line, f.annotations[i].col, "unknown annotation @" + an + "; did you mean @" + near + "?");
                }
            }
            if (erase) f.annotations.erase(f.annotations.begin() + long(i)); else ++i;
        }
    }
    if (d.failed) return false;
    for (int k = 0; k < 3; ++k)
        if (counts[k] > 1) d.add("load", 1, 1, std::string("more than one @") + kKnownOthers[k] + " function");
    if (counts[1] == 0) d.add("load", 1, 1, "no @on_step function: the rules of a game run in @on_step (60 a second)");
    if (d.failed) return false;

    r.slots = assign_script_slots(r.prog);
    // natives: ext_math, the lists, the window's own
    {
        std::string bad;
        window_natives_of(r.natives, &bad);
        if (!bad.empty()) { d.add("internal", 0, 0, "natives: " + bad); return false; }
    }
    // a function of the game with the name of a native replaces it (so natives added later break no game)
    for (const FuncDecl& fn : r.prog.funcs)
        if (fn.ns.empty() && fn.name.compare(0, 8, "__ember_") != 0) r.natives.erase(fn.name);
    r.layouts = build_struct_layouts(r.prog);
    if (struct_tree_too_big(r.layouts)) { d.add("sema", 1, 1, "struct nesting is too large (expanded field tree over 4096 nodes)"); return false; }
    r.prog.string_xor_key = 0;
    SemaLimits limits;
    limits.share_number_types = true;   // no IR passes run here
    SemaResult sr;
    try {
#ifdef EW_TEST_FAULTS
        if (faults().no_name_scope) sr = sema(r.prog, r.natives, r.slots, 0u, &r.overloads, &r.layouts, nullptr, &limits);
        else
#endif
        {
            NameWorkScope scope;
            sr = sema(r.prog, r.natives, r.slots, 0u, &r.overloads, &r.layouts, nullptr, &limits);
        }
    } catch (const TooManyUnknownNames& e) {
        d.add("sema", 0, 0, "too many unknown names; it stopped at '" + e.name + "'");
        return false;
    }
    for (const auto& w : sr.warnings) d.add("warn", w.line, w.col, w.msg);
    if (!sr.ok) {
        const SemaError* before = nullptr;
        for (const auto& e : sr.errors) {
            if (!before || before->line != e.line || before->col != e.col || before->msg != e.msg) d.add("sema", e.line, e.col, e.msg);
            before = &e;
        }
        if (!d.failed) d.add("sema", 0, 0, "semantic error");
        return false;
    }
    for (const FuncDecl& fn : r.prog.funcs)
        if (fn.is_coroutine) d.add("load", fn.loc.line, fn.loc.col, "yield/coroutines are not available in Ember Window (fn '" + fn.name + "')");
    refuse_addresses(r.prog, d);
    if (d.failed) return false;

    // the three functions, and what the host may call
    int* targets[3] = {&r.entry_slot, &r.step_slot, &r.draw_slot};
    for (int k = 0; k < 3; ++k) {
        if (counts[k] == 0) continue;
        const auto it = r.slots.find(names[k]);
        if (it == r.slots.end()) { d.add("load", 1, 1, std::string("@") + kKnownOthers[k] + " function not found"); continue; }
        const FuncDecl* fd = find_func_by_slot(r.prog, it->second);
        std::string why;
        if (!fd || !host_signature_ok(*fd, HostThunk::Void, &why)) {
            d.add("load", fd ? fd->loc.line : 0, fd ? fd->loc.col : 0, std::string("@") + kKnownOthers[k] + " function '" + names[k] + "' cannot be called by the host: " + why);
            continue;
        }
        *targets[k] = it->second;
    }
    if (d.failed) return false;

    // globals
    HostGlobalsLayout tgl;
    std::string lerr;
    if (!compute_host_globals_layout(r.prog, r.layouts, tgl, &lerr, uint64_t(1) << 40)) { d.add("load", 0, 0, "globals too large or invalid: " + lerr); return false; }
    if (tgl.total_size > uint64_t(kMaxGlobalsBytes)) {
        d.add("load", 0, 0, "globals too large (" + std::to_string(tgl.total_size) + " bytes, at most " + std::to_string(kMaxGlobalsBytes) + ")");
        return false;
    }
    if (!register_host_globals(r.prog, tgl, r.gb, &lerr)) { d.add("load", 0, 0, "globals layout: " + lerr); return false; }
    r.first.assign(size_t(tgl.total_size), 0);
    {
        GlobalInitCtx gic{r.first, r.gb.index, r.gb.types};
        gic.string_alloc_fn = nullptr;
        gic.offsets = &r.gb.offsets;
        gic.sizes = &r.gb.sizes;
        gic.backing_offsets = &tgl.backing_offsets;
        gic.structs = &r.layouts;
        eval_global_initializers(r.prog, gic);
    }
    r.places = list_places(r.prog, r.gb.offsets, r.layouts);
    std::string deepest;
    if (types_too_deep(r, &deepest)) { d.add("load", 0, 0, "the type of the global '" + deepest + "' is nested too deeply"); return false; }
    r.hashing = make_hashing(r);
    return true;
}

bool lower_source(Reading& r, Diag& d) {
    auto code = std::make_unique<Lowered>();
    Lowered& L = *code;
    GlobalsGuard guard;
    g_globals_for_codegen = &r.gb;
    L.thfs.reserve(r.prog.funcs.size());
    L.dispatch.resize(r.prog.funcs.size(), nullptr);
    CodeGenCtx& c = L.cg;
    c.globals_base = 0;
    c.globals_index = &r.gb.index;
    c.globals_types = &r.gb.types;
    c.globals_offsets = &r.gb.offsets;
    c.dispatch_base = 0;
    c.natives = &r.natives;
    c.script_slots = &r.slots;
    c.structs = &r.layouts;
    c.use_context_reg = true;
    c.emit_budget_checks = true;
    c.emit_depth_checks = true;
    c.use_gc_env = false;
    c.gc_frame_head_ptr = nullptr;
    L.allow = build_fn_allowlist(r.slots, int(r.slots.size()));
    c.fn_allowlist_base = int64_t(reinterpret_cast<intptr_t>(L.allow.data()));
    c.fn_slot_count = int64_t(r.slots.size());
    L.fn_layouts = std::make_unique<FnLayoutTable>(r.slots.size());
    c.fn_layouts = L.fn_layouts.get();
    c.fn_layout_base = L.fn_layouts->base();
    size_t instrs = 0;
    for (const FuncDecl& fn : r.prog.funcs) {
        ThinFunction thf = lower_function(fn, c);
        if (thf.blocks.empty()) { d.add("lower", fn.loc.line, fn.loc.col, "cannot lower " + fn.name + ": " + thf.non_serializable_reason); continue; }
        for (const ThinBlock& b : thf.blocks) instrs += b.instrs.size();
        if (instrs > kMaxGameInstrs) {
            d.add("lower", fn.loc.line, fn.loc.col, "the game needs more than " + std::to_string(kMaxGameInstrs) + " IR instructions in all; make it smaller");
            break;
        }
        const size_t idx = L.thfs.size();
        L.thfs.push_back(std::move(thf));
        L.dispatch[size_t(fn.slot)] = &L.thfs[idx];
        L.fn_layouts->set_slot(size_t(fn.slot), L.thfs[idx], &r.layouts);
    }
    if (d.failed) return false;
    L.fn_layouts->freeze();
    // `new` and `delete` lower to calls of natives that nothing here provides: refuse them once per place
    for (const ThinFunction& f : L.thfs) {
        std::set<std::pair<uint32_t, uint32_t>> seen;
        for (const ThinBlock& b : f.blocks)
            for (const ThinInstr& in : b.instrs) {
                if (in.op != ThinOp::CallNative || in.native_fn) continue;
                const std::string& nm = in.meta.native_name;
                if (r.natives.count(nm)) continue;
                if (!seen.insert({in.loc.line, in.loc.col}).second) continue;
                std::string msg;
                if (nm == "__ember_gc_alloc_obj" || nm == "__ember_gc_ref_begin" || nm == "__ember_gc_ref_add" || nm == "__ember_gc_alloc_staged")
                    msg = "`new` is not available in Ember Window: a game has no heap. Use a fixed array of structs as a pool.";
                else if (nm == "__ember_gc_delete_obj")
                    msg = "`delete` is not available in Ember Window: a game has no heap. Use a fixed array of structs as a pool.";
                else
                    msg = "this game calls '" + nm + "', which Ember Window does not provide";
                d.add("load", in.loc.line, in.loc.col, msg);
            }
    }
    if (d.failed) return false;
    r.code = std::move(code);
    return true;
}

void sha_of_source(const uint8_t* src, uint32_t len, uint8_t out[32]) {
    if (const std::shared_ptr<Reading> g = kept_reading(src, len)) std::memcpy(out, g->sha, 32);
    else sha256(src, len, out);
}

bool compile_game(EwRun& r, const uint8_t* src, uint32_t len) {
    std::shared_ptr<Reading> g = kept_reading(src, len);
    const bool fresh = !g;
    if (fresh) {
        room_for_reading(len);
        g = std::make_shared<Reading>();
        if (!read_source(*g, src, len, r.diag)) return false;
        g->diag = r.diag;
    } else {
        r.diag = g->diag;
    }
    // (the hashes in the notes were right, so only a damaged file gets here; a copy of the globals must not go past the area all the same)
    if (r.game && !game_is_of(*r.game, *g)) { r.diag.add("compiled", 0, 0, "this game.wasm is damaged; make it again with ember_window_compile.mjs"); return false; }
    // a game compiled ahead of time has its code in game.wasm; what the lowering refuses was refused when that was made
    if (!r.game && !g->code && !lower_source(*g, r.diag)) return false;
    if (fresh) keep_reading(g);
    r.read = g;
    r.store = g->first;
    r.base = r.game ? game_globals(*r.game) : int64_t(reinterpret_cast<intptr_t>(r.store.data()));
    if (g->code) { r.cg = g->code->cg; r.cg.globals_base = r.base; }
    if (!g->places.empty()) {
        r.quota = std::make_shared<StoreQuota>();
        r.quota->set_mem_limit(uint64_t(kMaxListBytes));
        r.lists = std::make_unique<ListStore>(reinterpret_cast<uint8_t*>(intptr_t(r.base)), r.store.size(), std::vector<ListPlace>(g->places), r.quota, &r.list_memory);
    }
    return true;
}

// ---- calling ----------------------------------------------------------------------------------------------------------------
std::string trap_text(const context_t& ectx, const char* phase) {
    const std::string reason = trap_reason_str(effective_trap(ectx));
    const std::string& last = effective_trap_detail(ectx);
    std::string detail = reason;
    if (!last.empty()) detail = last.compare(0, reason.size(), reason) == 0 ? last : reason + ": " + last;
    return std::string(phase) + ": " + detail;
}

const char* phase_name(uint32_t phase) { return phase == EW_IN_ENTRY ? "@entry" : phase == EW_IN_STEP ? "@on_step" : "@on_draw"; }

static const char kHostException[] = "interpret_thin: host exception: ";      // thin_interp.cpp, host_exception_trap

CallOutcome run_call(EwRun& r, int slot, uint32_t phase, int64_t budget) {
    if (r.game) return run_compiled(r, slot, phase, budget);
    CallOutcome out;
    const InterpDispatch& dispatch = r.read->code->dispatch;
    if (slot < 0 || size_t(slot) >= dispatch.size() || !dispatch[size_t(slot)]) return out;
    context_t ectx;
    ectx.budget_remaining = budget;
    ectx.max_call_depth = int32_t(r.limits.depth);
    ectx.last_trap = TrapReason::None;
    ectx.catch_depth = 0;
    ectx.has_checkpoint = false;
    bool trapped = false;
    const uint32_t before_phase = r.phase;
    context_t* before_active = r.active;
    r.phase = phase;
    r.active = &ectx;
    RunScope scope(&r);
    try {
        StoreContextScope store_scope(&ectx);
        const InterpHold hold(r.read->code->epoch);
        interpret_thin_i64_safe(*dispatch[size_t(slot)], dispatch, r.cg, &ectx, nullptr, 0, &trapped);
    } catch (const std::bad_alloc&) {
        trapped = true;
        ectx.last_trap = TrapReason::BudgetExceeded;
        ectx.last_error = "out of memory";
        out.memory = true;
    } catch (const std::exception& e) {
        trapped = true;
        ectx.last_trap = TrapReason::BudgetExceeded;
        ectx.last_error = std::string("host exception: ") + e.what();
    }
    r.phase = before_phase;
    r.active = before_active;
    const int64_t left = ectx.pending_trap != TrapReason::None ? ectx.pending_budget_left : ectx.budget_remaining;
    out.used = uint64_t(std::max<int64_t>(0, budget - std::max<int64_t>(left, 0)));
    if (trapped) {
        out.trapped = true;
        // (a C++ exception that is no trap, out of a native or the interpreter itself: the engine had no memory for something. It is no verdict on the run)
        out.memory = out.memory || r.list_memory.ran_out || (ectx.last_error.compare(0, sizeof kHostException - 1, kHostException) == 0 && !faults().host_exception_traps);
        out.loc = interp_last_trap_loc();
        out.message = trap_text(ectx, phase_name(phase));
        if (out.memory) out.message = std::string(phase_name(phase)) + ": out of memory";
    }
    return out;
}

void update_status_after_call(EwRun& r) {
    if (r.status == EW_TRAPPED) return;
    if (r.finished) r.status = EW_FINISHED;
    else if (r.steps >= r.limits.steps) r.status = EW_STEP_LIMIT;
    else if (r.units_run >= r.limits.work_run && !faults().no_work_run) r.status = EW_WORK_LIMIT;
    else r.status = EW_RUNNING;
}

void run_entry(EwRun& r) {
    r.status = EW_RUNNING;
    if (r.read->entry_slot >= 0) {
        CallOutcome o = run_call(r, r.read->entry_slot, EW_IN_ENTRY, int64_t(r.limits.work_entry));
        r.units_last = uint32_t(std::min<uint64_t>(o.used, UINT32_MAX));
        r.units_run += o.used;
        if (o.trapped) {
            r.entry_trap = true;
            r.memory_trap = o.memory;
            r.status = EW_TRAPPED;
            r.diag.add(o.memory ? "internal" : "trap", o.loc.line, o.loc.col, o.message);
            return;
        }
    }
    if (r.units_run >= r.limits.work_run && !faults().no_work_run) r.status = EW_WORK_LIMIT;
}

bool input_valid(const EwRun& r, const EwInput& in) {
    if (faults().no_input_check) return true;
    if (in.zero != 0 || in.wheel == -128 || in.mouse_x == -32768 || in.mouse_y == -32768) return false;
    if (in.buttons & ~((1u << EW_BUTTONS) - 1)) return false;
    if (in.flags & ~uint8_t(EW_FLAGS_ALL)) return false;
    for (int w = 0; w < 4; ++w) {
        uint32_t bits = in.keys[w];
        for (int b = 0; bits; ++b, bits >>= 1)
            if ((bits & 1) && !key_known(int64_t(w) * 32 + b)) return false;
    }
    if (r.view_mode == EW_VIEW_FIT) {
        const int64_t lx = int64_t(r.view_w) * 4, ly = int64_t(r.view_h) * 4;
        if (in.mouse_x > lx || in.mouse_x < -lx || in.mouse_y > ly || in.mouse_y < -ly) return false;
    }
    return true;
}

void play_step(EwRun& r) {
    RunScope scope(&r);
    r.in_prev = r.in_now;
    r.in_now = r.in_next;
    ++r.steps;
    sound_begin_step(r);
    if (r.flags & EW_RECORD) log_record_step(r, r.in_now);
    CallOutcome o = run_call(r, r.read->step_slot, EW_IN_STEP, int64_t(r.limits.work_step));
    r.units_last = uint32_t(std::min<uint64_t>(o.used, UINT32_MAX));
    r.units_run += o.used;
    if (o.trapped) {
        r.status = EW_TRAPPED;
        r.memory_trap = o.memory;
        r.diag.add(o.memory ? "internal" : "trap", o.loc.line, o.loc.col, o.message);
        return;
    }
    sound_end_step(r);
    update_status_after_call(r);
}

// ---- starting -----------------------------------------------------------------------------------------------------------------
EwRun* make_run(const uint8_t* src, uint32_t len, uint32_t seed, const EwLimits* limits, uint32_t flags, const Params& params, const EwGame* game) {
    take_air();
    std::unique_ptr<EwRun> r(new (std::nothrow) EwRun);
    if (!r) return nullptr;
    try {
        r->game = game;
        r->limits = limits ? *limits : kDefaultLimits;
        r->flags = flags;
        r->seed = seed;
        r->rng_rules = seed;
        r->rng_draw = uint64_t(seed) ^ kDrawStream;
        std::string why;
        if (!limits_ok(r->limits, params, &why)) { r->diag.add("load", 0, 0, why); return r.release(); }
        r->params.assign(params.p, params.p + params.n);
        sha_of_source(src, len, r->source_sha);
        r->sound_on = (flags & EW_SOUND) != 0;
        RunScope scope(r.get());
        bool ok = false;
        try {
            ok = compile_game(*r, src, len);
        } catch (const std::bad_alloc&) {
            throw;
        } catch (const std::exception& e) {
            g_globals_for_codegen = nullptr;
            r->diag.add("internal", 0, 0, std::string("the compiler stopped: ") + e.what());
        }
        if (!ok) { r->status = EW_NOT_STARTED; return r.release(); }
        run_entry(*r);
        return r.release();
    } catch (const std::bad_alloc&) {
        g_globals_for_codegen = nullptr;
        return nullptr;
    }
}

}  // namespace ember::window
