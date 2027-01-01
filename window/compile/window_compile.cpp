// window_compile.cpp - making a game.wasm out of a game's source (ew_compile): the frontend and the lowering are the engine's own, the code comes from the
// language's WebAssembly emitter (src/thin_emit_wasm.cpp), and the notes that tie it to its source and its engine are put behind it. Part of
// ember_window_compile.wasm only, which the developer needs and a page or a server never loads. docs/planning/plan_EMBER_WINDOW_COMPILED.md.
#include "window_internal.hpp"

#include "thin_emit_wasm.hpp"

#include <cctype>
#include <cstdlib>
#include <map>
#include <new>
#include <set>

namespace ember::window {

namespace {

constexpr uint32_t up16(uint32_t v) { return (v + 15u) & ~15u; }

struct In {      // reading a module; `bad` once something does not fit
    const uint8_t* p;
    const uint8_t* end;
    bool bad = false;
    In(const uint8_t* d, size_t n) : p(d), end(d + n) {}
    size_t left() const { return size_t(end - p); }
    const uint8_t* take(size_t n) { if (bad || left() < n) { bad = true; return nullptr; } const uint8_t* q = p; p += n; return q; }
    uint32_t u8() { const uint8_t* q = take(1); return q ? *q : 0; }
    uint32_t leb() { uint32_t v = 0; for (int s = 0; s < 35; s += 7) { const uint32_t b = u8(); v |= (b & 127) << s; if (b < 128) return v; } bad = true; return 0; }
    int64_t sleb() { int64_t v = 0; int s = 0; uint32_t b; do { b = u8(); v |= int64_t(b & 127) << s; s += 7; } while ((b & 128) && s < 35 && !bad); if (b & 64) v |= -(int64_t(1) << s); return v; }
};
struct Out {
    std::vector<uint8_t> b;
    void u8(uint32_t v) { b.push_back(uint8_t(v)); }
    void u16(uint32_t v) { u8(v); u8(v >> 8); }
    void u32(uint32_t v) { u16(v); u16(v >> 16); }
    void leb(uint32_t v) { while (v > 127) { u8(v | 128); v >>= 7; } u8(v); }
    void raw(const void* p, size_t n) { const uint8_t* q = static_cast<const uint8_t*>(p); b.insert(b.end(), q, q + n); }
};

// What the emitter's words mean to whoever wrote the game. Nothing here decides anything: what cannot be compiled is the emitter's to say.
std::string plain_words(const std::string& op, const std::string& said, const std::string& line) {
    auto word = [&](const char* w) {       // stands this word in the line?
        const size_t n = std::strlen(w);
        auto letter = [&](size_t i) { return i < line.size() && (std::isalnum(uint8_t(line[i])) || line[i] == '_'); };
        for (size_t at = line.find(w); at != std::string::npos; at = line.find(w, at + 1)) if (!(at && letter(at - 1)) && !letter(at + n)) return true;
        return false;
    };
    // (a defer whose block calls a function runs also when that function throws: the lowering makes a try of it)
    if ((op == "TryCatch" || op == "CatchCleanup" || op == "CatchEntry") && word("defer") && !word("try")) return "a defer in a block that also calls a function is not in compiled code";
    if (op == "TryCatch" || op == "CatchCleanup" || op == "CatchEntry" || op == "Throw") return "try, catch and throw are not in compiled code";
    if (op == "slot_overlap") return "a variable of it is used as a whole number and as a float at once, which compiled code cannot do (resize() of a bounded list of floats is such a place: clear it and push instead)";
    if (op == "GcDerefCheck") return "a pointer (*T) is not in compiled code";
    if (op == "lambda") return "a lambda (a function written as a value) is not in compiled code; a function with a name and & is";
    if (op == "stack_size") return "the local arrays and structures of the functions that call one another are too large: " + said;
    return said;
}

// ---- how much of the two stacks a game can need: the JavaScript engine's own, and the shadow stack in the area for local arrays and structures. The emitter would
// count the largest frame of all for every level; here a function that cannot call itself counts once.
struct Calls { std::vector<std::vector<size_t>> of; std::vector<uint8_t> circle; };      // whom a function may call; whether it can come back to itself
Calls calls_of(const std::vector<ThinFunction>& fns) {
    const size_t n = fns.size();
    Calls c;
    c.of.resize(n); c.circle.assign(n, 0);
    std::unordered_map<int, size_t> at;
    for (size_t i = 0; i < n; ++i) at[fns[i].slot] = i;
    // through a handle: every function that takes as many words and gives something or nothing as the call does; never fewer than the emitter's own choice
    auto words = [](const ThinFunction& f) { size_t k = 0; for (const auto& p : f.frame.params) k += p.ty && p.ty->is_slice ? 2 : 1; return k; };
    auto nothing = [](const Type* t) { return !t || t->is_void(); };
    for (size_t i = 0; i < n; ++i) {
        std::set<size_t> to;
        for (const ThinBlock& b : fns[i].blocks)
            for (const ThinInstr& in : b.instrs) {
                if (in.op == ThinOp::CallScript) { const auto q = at.find(in.meta.slot); if (q != at.end()) to.insert(q->second); }
                if (in.op == ThinOp::CallIndirect)
                    for (size_t k = 0; k < n; ++k) if (words(fns[k]) == in.args.size() && nothing(fns[k].ret_type) == nothing(in.ret_type)) to.insert(k);
            }
        c.of[i].assign(to.begin(), to.end());
    }
    for (size_t i = 0; i < n; ++i) {
        std::vector<uint8_t> seen(n, 0);
        std::vector<size_t> open = c.of[i];
        while (!open.empty() && !c.circle[i]) {
            const size_t k = open.back(); open.pop_back();
            if (k == i) c.circle[i] = 1;
            if (seen[k]) continue;
            seen[k] = 1;
            open.insert(open.end(), c.of[k].begin(), c.of[k].end());
        }
    }
    return c;
}
// A game that calls `depth` levels deep needs at most path + depth * level.
struct Need { uint64_t path = 0, level = 0; };
Need need_of(const Calls& c, const std::vector<uint64_t>& bytes) {
    const size_t n = bytes.size();
    Need out;
    std::vector<uint64_t> cost(n, 0);
    for (bool more = true; more;) {
        more = false;
        for (size_t i = 0; i < n; ++i) {
            uint64_t below = 0;
            for (size_t k : c.of[i]) below = std::max(below, cost[k]);
            const uint64_t now = below + (c.circle[i] ? 0 : bytes[i]);
            if (now > cost[i]) { cost[i] = now; more = true; }
        }
    }
    for (size_t i = 0; i < n; ++i) {
        out.path = std::max(out.path, cost[i]);
        if (c.circle[i]) out.level = std::max(out.level, bytes[i]);
    }
    return out;
}
// the shadow frame of a function: its local arrays and structures, each with 8 bytes more and at 16 (the emitter leaves out the ones that are not used)
std::vector<uint64_t> shadow_frames(const std::vector<ThinFunction>& fns) {
    std::vector<uint64_t> out;
    for (const ThinFunction& f : fns) {
        uint64_t b = 0;
        for (const auto& e : f.frame.agg_exts) b += (uint64_t(std::max<int64_t>(e.size, 0)) + 8 + 15) & ~uint64_t(15);
        out.push_back(b);
    }
    return out;
}
// the frame on the JavaScript engine's stack: its baseline compiler gives every local 8 bytes, its optimising one far fewer (measured: the plan). Empty: not readable
std::vector<uint64_t> native_frames(const std::vector<uint8_t>& wasm, const std::vector<ThinFunction>& fns) {
    std::vector<uint64_t> out;
    In in(wasm.data(), wasm.size());
    in.take(8);
    while (!in.bad && in.left()) {
        const uint32_t id = in.u8(), n = in.leb();
        if (id != 10) { in.take(n); continue; }
        const uint32_t count = in.leb();
        for (uint32_t i = 0; i < count && i < fns.size() && !in.bad; ++i) {
            const uint32_t len = in.leb();
            In f(in.p, in.bad ? 0 : std::min<size_t>(len, in.left()));
            uint64_t locals = fns[i].frame.params.size() * 2;
            for (uint32_t g = f.leb(); g && !f.bad; --g) { locals += f.leb(); f.u8(); }
            out.push_back(256 + 8 * locals);
            in.take(len);
        }
        break;
    }
    if (in.bad || out.size() != fns.size()) out.clear();
    return out;
}

// ---- the texts of the code. A game may write into a text that stands in its source (`let t: u8[] = "abc"; t[0] = 'x';`), and the interpreter gives it a fresh copy every
// time the line is reached. The emitter leaves the copy out where it sees that nobody writes, but it looks only at texts that are handed on as they are: one inside a
// structure, an enum's value or a list of texts, and the function that takes it writes into the game's own text, for every later call and run. So: which functions may hand a
// text to somebody who writes. It is the emitter's own rule (thin_emit_wasm.cpp, lit_copy) with every type looked into; more than needed costs a small copy.
struct Texts {
    const StructLayoutTable& structs;
    std::unordered_map<std::string, bool> known;      // a structure -> has it a view of bytes somewhere inside?
    bool in(const Type* t) {
        std::set<std::string> seen;                   // (structures may hold views of each other: each is looked into once a question, and only the whole answer is kept)
        return look(t, seen);
    }
    bool look(const Type* t, std::set<std::string>& seen) {
        if (!t) return false;
        if (t->is_slice || t->array_len > 0) return (t->is_slice && t->elem && t->elem->byte_size() == 1) || look(t->elem.get(), seen);
        if (t->struct_name.empty()) return false;
        const auto k = known.find(t->struct_name);
        if (k != known.end()) return k->second;
        if (!seen.insert(t->struct_name).second) return false;
        const bool outermost = seen.size() == 1;
        bool has = false;
        const auto it = structs.find(t->struct_name);
        if (it != structs.end()) {
            for (const auto& f : it->second.fields) has = has || look(f.second.ty, seen);
            for (const auto& v : it->second.variants) for (const auto& f : v.fields) has = has || look(f.ty, seen);
        }
        if (has || outermost || faults().texts_half) known[t->struct_name] = has;
        return has;
    }
};
// Marks them for the emitter: a copy of no bytes through a pointer, for which it makes no code. False: one of them has no place for the mark.
bool copy_texts(const Reading& r, std::vector<ThinFunction>& thfs, const Calls& calls) {
    const size_t n = thfs.size();
    Texts texts{r.layouts, {}};
    std::vector<uint8_t> writes(n, 0), takes(n, 0);
    for (size_t i = 0; i < n; ++i) {
        for (const auto& p : thfs[i].frame.params) if (texts.in(p.ty)) takes[i] = 1;
        for (const ThinBlock& b : thfs[i].blocks)
            for (const ThinInstr& in : b.instrs) {
                if (in.op == ThinOp::StoreAddr || (in.op == ThinOp::StoreFrame && in.src2 != 0) || (in.op == ThinOp::CopyBytes && in.dst != 0)) writes[i] = 1;
                if (in.op != ThinOp::CallNative) continue;
                const auto s = r.natives.find(in.meta.native_name);
                if (s == r.natives.end()) writes[i] = 1;
                else if (!s->second.slice_readonly) for (const Type& p : s->second.params) if (p.is_slice) writes[i] = 1;
            }
    }
    for (bool more = true; more;) {
        more = false;
        for (size_t i = 0; i < n; ++i)
            for (size_t k : calls.of[i]) if (!writes[i] && writes[k] && takes[k]) { writes[i] = 1; more = true; }
    }
    if (faults().texts_unseen) return true;
    for (size_t i = 0; i < n; ++i) {
        ThinFunction& f = thfs[i];
        if (!writes[i] || f.rodata.empty() || f.blocks.empty()) continue;
        std::vector<ThinInstr>& first = f.blocks[0].instrs;
        bool counted = false;                         // (else the emitter works out the function's price from the number of its instructions, and one more would show)
        for (const ThinInstr& in : first) counted = counted || in.op == ThinOp::BudgetCheck;
        if (!counted) return false;
        ThinInstr mark;
        mark.op = ThinOp::CopyBytes;
        mark.dst = 1;
        mark.meta.len = 0;
        first.insert(first.begin(), std::move(mark));
    }
    return true;
}
}  // namespace

// places: ew_game_places of the engine that is to run it.
static bool compile_module(const Reading& r, Lowered& code, Diag& d, std::vector<uint8_t>& module, const uint32_t places[3]) {
    std::vector<ThinFunction>& thfs = code.thfs;
    std::vector<const ThinFunction*> fns;
    for (ThinFunction& f : thfs) {
        fns.push_back(&f);
        if (!faults().other_names) f.display_name = f.name;      // what a trap calls the function: the interpreter takes `name`, the emitter the one for display
    }
    WasmEmitOptions o;
    for (const int slot : {r.entry_slot, r.step_slot, r.draw_slot}) {
        if (slot < 0) continue;
        ThinFunction& f = const_cast<ThinFunction&>(*code.dispatch[size_t(slot)]);
        f.name = "@" + std::to_string(slot);        // what it is exported as. No name of the language: nothing else is called so
        o.exports.push_back(f.name);
    }
    const uint32_t area = places[0];
    o.memory = WasmEmitOptions::Memory::Imported;
    o.budget_addr = places[1];
    o.depth_limit_addr = places[2];
    o.trap_addr = area;
    o.embed_data = true;
    // First with all the room there is, to learn what the game needs; then as it stays. A game without recursion needs no depth checks at any limit from
    // w.min_call_depth up; one with recursion has them, and is made for limits up to `depth`: the most there is, or as many levels as fit on both stacks.
    const uint32_t globals = uint32_t(r.first.size());
    uint32_t texts_bytes = 0;
    for (const ThinFunction& f : thfs) texts_bytes += up16(uint32_t(f.rodata.size()));
    if (uint64_t(kGameTrapBytes) + 32 + texts_bytes + globals > kGameArea) {
        d.add("compiled", 0, 0, "the game needs " + std::to_string(uint64_t(texts_bytes) + globals) + " bytes for its globals and texts, and a compiled game has " + std::to_string(kGameArea) + " with its stack");
        return false;
    }
    const uint32_t room = (kGameArea - kGameTrapBytes - texts_bytes - globals) & ~15u;
    code.cg.max_call_depth = 1;       // (the emitter only works out a stack from it, and that is done below; the limit itself is read from places[2] when the game runs)
    WasmEmitResult w;
    uint32_t stack = room, texts_at = 0, globals_at = 0, depth = kMostLimits.depth;
    auto emit = [&](bool elide) {
        texts_at = kGameTrapBytes + stack;
        globals_at = texts_at + texts_bytes;
        o.stack_base = area + kGameTrapBytes;
        o.stack_size = stack;
        o.rodata_base = area + texts_at;
        o.globals_addr = area + globals_at;
        o.depth_elision = elide;
        w = emit_wasm_module(fns, code.cg, o);
        return w.ok();
    };
    const Calls calls = calls_of(thfs);
    if (!copy_texts(r, thfs, calls)) { d.add("internal", 0, 0, "a function without a price at its start"); return false; }
    bool ok = emit(true);
    if (!ok && w.refused_ops.size() == 1 && w.refused_ops[0] == "stack_size") ok = emit(false);     // its largest frame at every level is too much: count for ourselves
    // without its depth checks a game is good only for limits that its longest chain of calls never reaches: it keeps them when that would be more than the usual limit
    if (ok && w.depth_elided && w.min_call_depth > int32_t(kDefaultLimits.depth) && !faults().long_chains) ok = emit(false);
    if (ok) {
        const std::vector<uint64_t> frames = native_frames(w.bytes, thfs);
        if (frames.empty()) { d.add("internal", 0, 0, "the emitter's module cannot be read"); return false; }
        const std::vector<uint64_t> own = shadow_frames(thfs);
        if (w.max_frame > *std::max_element(own.begin(), own.end())) { d.add("internal", 0, 0, "a frame is larger than it was counted"); return false; }
        const Need engine = need_of(calls, frames), shadow = need_of(calls, own);
        auto levels = [&](const Need& n, uint64_t has) { return n.path > has ? 0 : n.level == 0 ? uint64_t(depth) : std::min<uint64_t>(depth, (has - n.path) / n.level); };
        const uint64_t a = levels(engine, kGameNativeStack), b = levels(shadow, room);
        if (std::min(a, b) < kLeastLimits.depth) {
            const Need& n = a < kLeastLimits.depth ? engine : shadow;
            d.add("compiled", 0, 0, "the functions that call one another could need " + std::to_string(n.path + n.level * kLeastLimits.depth) + " bytes " +
                  (&n == &engine ? "of the JavaScript engine's stack for their variables, and " + std::to_string(kGameNativeStack) : "for their arrays and structures, and " + std::to_string(room)) + " are there");
            return false;
        }
        depth = uint32_t(std::min(a, b));
        stack = up16(w.depth_elided ? w.stack_need : uint32_t(shadow.path + depth * shadow.level)) + 16;
        ok = emit(w.depth_elided);
    }
    if (!ok) {
        std::set<std::pair<uint32_t, std::string>> seen;
        auto text_of_line = [&](uint32_t line) {
            size_t from = 0;
            for (uint32_t k = 1; k < line && from != std::string::npos; ++k) { from = r.source.find('\n', from); if (from != std::string::npos) ++from; }
            return line == 0 || from == std::string::npos ? std::string() : r.source.substr(from, r.source.find('\n', from) - from);
        };
        bool named = false;      // a try, throw or defer is named by its own line: the end of its block says nothing more
        for (size_t q = 0; q < 2 * w.refusals.size(); ++q) {     // "function:line: words"; first what begins something, then the ends of blocks
            const size_t i = q % w.refusals.size();
            const bool ends = q >= w.refusals.size();
            const std::string& s = w.refusals[i];
            const size_t end = s.find(": "), colon = end == std::string::npos ? end : s.rfind(':', end - 1);
            const uint32_t line = colon == std::string::npos ? 0 : uint32_t(std::strtoul(s.c_str() + colon + 1, nullptr, 10));
            const std::string op = i < w.refused_ops.size() ? w.refused_ops[i] : std::string();
            if ((op == "CatchCleanup" || op == "CatchEntry") != ends || (ends && named)) continue;
            named = named || op == "TryCatch" || op == "Throw";
            std::string words = plain_words(op, end == std::string::npos ? s : s.substr(end + 2), text_of_line(line));
            if (line == 0 && end != std::string::npos && s.compare(0, 6, "module") != 0) words = "the function '" + s.substr(0, end) + "': " + words;
            if (seen.insert({line, words}).second) d.add("compiled", line, 0, words);
        }
        return false;
    }
    const uint64_t used = uint64_t(globals_at) + globals;
    if (depth < kDefaultLimits.depth)
        d.add("warn", 0, 0, "compiled, this game allows limits.depth up to " + std::to_string(depth) + ", because functions with many variables call themselves; the default is " + std::to_string(kDefaultLimits.depth));

    // the notes
    Out n;
    n.raw("EWGM", 4); n.u8(kGameVersion); n.u8(0); n.u16(0);
    const volatile uint8_t* eh = ew_engine_hash();
    for (int i = 0; i < 32; ++i) n.u8(eh[i]);
    n.raw(r.sha, 32);
    n.u32(area); n.u32(uint32_t(used)); n.u32(stack);
    n.u32(texts_at); n.u32(globals_at - texts_at); n.u32(globals_at); n.u32(globals);
    n.u32(w.depth_elided ? uint32_t(w.min_call_depth) : 0); n.u32(depth);
    n.u32(uint32_t(r.entry_slot)); n.u32(uint32_t(r.step_slot)); n.u32(uint32_t(r.draw_slot));
    std::map<std::string, uint32_t> number;
    std::vector<const std::string*> words;
    if (!faults().other_names) for (WasmTrapSite& s : w.sites) s.detail.resize(std::strlen(s.detail.c_str()));      // (the interpreter's words end at a \0: an assert's text can have one)
    for (const WasmTrapSite& s : w.sites)
        if (number.emplace(s.detail, uint32_t(words.size())).second) words.push_back(&s.detail);
    if (words.size() > 65535) { d.add("compiled", 0, 0, "the game has more than 65535 different trap messages"); return false; }
    n.u32(uint32_t(words.size()));
    for (const std::string* s : words) { n.u32(uint32_t(s->size())); n.raw(s->data(), s->size()); }
    n.u32(uint32_t(w.sites.size()));
    for (const WasmTrapSite& s : w.sites) { n.u8(s.reason); n.u8(0); n.u16(number[s.detail]); n.u32(s.line); n.u32(s.col); }
    std::vector<uint8_t> texts(globals_at - texts_at, 0);

    // the module as it was made, without the emitter's own notes and without its data: the texts go into the notes, so that starting an instance writes nothing
    Out m;
    In in(w.bytes.data(), w.bytes.size());
    if (const uint8_t* q = in.take(8)) m.raw(q, 8);
    while (!in.bad && in.left()) {
        const uint8_t* const from = in.p;
        const uint32_t id = in.u8(), len = in.leb();
        const uint8_t* const body = in.take(len);
        if (!body || id == 0) continue;
        if (id != 11) { m.raw(from, size_t(in.p - from)); continue; }
        In s(body, len);
        for (uint32_t k = s.leb(); k && !s.bad; --k) {
            s.u8(); s.u8();                                       // an active segment, i32.const
            const uint32_t to = uint32_t(s.sleb()); s.u8();       // its address, end
            const uint32_t bytes = s.leb();
            const uint8_t* q = s.take(bytes);
            if (!q || to < area + texts_at || uint64_t(to) + bytes > uint64_t(area) + globals_at) { in.bad = true; break; }
            std::memcpy(texts.data() + (to - area - texts_at), q, bytes);
        }
        in.bad = in.bad || s.bad;
    }
    if (in.bad) { d.add("internal", 0, 0, "the emitter's module cannot be read"); return false; }
    n.raw(texts.data(), texts.size());
    uint8_t sum[32];
    sha256(n.b.data(), n.b.size(), sum);
    n.raw(sum, 32);
    const std::string name = EW_GAME_SECTION;
    m.u8(0);
    Out head; head.leb(uint32_t(name.size())); head.raw(name.data(), name.size());
    m.leb(uint32_t(head.b.size() + n.b.size())); m.raw(head.b.data(), head.b.size()); m.raw(n.b.data(), n.b.size());
    module = std::move(m.b);
    return true;
}

}  // namespace ember::window

using namespace ember::window;

EW_COMPILER_API EwRun* ew_compile(const uint8_t* src, uint32_t len, const uint32_t places[3]) {
    take_air();
    try {
        std::unique_ptr<EwRun> r(new EwRun);
        Reading g;       // (its own: the code is changed below, so it is never kept)
        r->limits = kDefaultLimits;
        RunScope scope(r.get());
        try {
            if (read_source(g, src, len, r->diag) && lower_source(g, r->diag)) compile_module(g, *g.code, r->diag, r->module, places);
        } catch (const std::bad_alloc&) {
            throw;
        } catch (const std::exception& e) {
            r->module.clear();
            r->diag.add("internal", 0, 0, std::string("the compiler stopped: ") + e.what());
        }
        r->status = EW_NOT_STARTED;
        return r.release();
    } catch (...) {
        return nullptr;
    }
}
EW_COMPILER_API const uint8_t* ew_module(EwRun* run, uint32_t* len) {
    const bool has = run && !run->module.empty();
    if (len) *len = has ? uint32_t(run->module.size()) : 0;
    return has ? run->module.data() : nullptr;
}
