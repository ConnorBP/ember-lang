// window_compile.cpp - making a game.wasm out of a game's source (ew_compile): the frontend and the lowering are the engine's own, the code comes from the
// language's WebAssembly emitter (src/thin_emit_wasm.cpp), and the notes that tie it to its source and its engine are put behind it. Part of
// ember_window_compile.wasm only, which the developer needs and a page or a server never loads. docs/planning/plan_EMBER_WINDOW_COMPILED.md.
#include "window_internal.hpp"

#include "thin_emit_wasm.hpp"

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
std::string plain_words(const std::string& op, const std::string& said) {
    if (op == "TryCatch" || op == "CatchCleanup" || op == "CatchEntry" || op == "Throw") return "try, catch and throw are not in compiled code";
    if (op == "lambda") return "a lambda (a function written as a value) is not in compiled code; a function with a name and & is";
    if (op == "stack_size") return "the local arrays and structures of the functions that call one another are too large: " + said;
    return said;
}

// The largest amount of the JavaScript engine's own stack that the game can use: its baseline compiler gives every local 8 bytes, its optimising one fewer.
struct Locals { std::vector<uint32_t> bytes; bool ok = false; };
Locals native_frames(const std::vector<uint8_t>& wasm, const std::vector<ThinFunction>& fns) {
    Locals out;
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
            out.bytes.push_back(uint32_t(std::min<uint64_t>(256 + 8 * locals, 1u << 30)));
            in.take(len);
        }
        break;
    }
    out.ok = !in.bad && out.bytes.size() == fns.size();
    return out;
}
uint64_t native_stack(const std::vector<ThinFunction>& fns, const Locals& f, const WasmEmitResult& w) {
    uint32_t most = 0;
    for (uint32_t b : f.bytes) most = std::max(most, b);
    const uint64_t levels = w.depth_elided ? uint64_t(std::max(1, w.min_call_depth - 2)) : uint64_t(kMostLimits.depth);
    uint64_t need = levels * most;
    if (!w.depth_elided || need <= kGameNativeStack) return need;
    // no recursion: the dearest path, function by function (a call through a handle may reach any of them, so then the simple product stands)
    std::unordered_map<int, size_t> at;
    for (size_t i = 0; i < fns.size(); ++i) at[fns[i].slot] = i;
    std::vector<std::set<size_t>> calls(fns.size());
    for (size_t i = 0; i < fns.size(); ++i)
        for (const ThinBlock& b : fns[i].blocks)
            for (const ThinInstr& in : b.instrs) {
                if (in.op == ThinOp::CallIndirect) return need;
                if (in.op == ThinOp::CallScript) { const auto q = at.find(in.meta.slot); if (q != at.end()) calls[i].insert(q->second); }
            }
    std::vector<uint64_t> cost(f.bytes.begin(), f.bytes.end());
    for (uint64_t pass = 0; pass < levels; ++pass)
        for (size_t i = 0; i < fns.size(); ++i)
            for (size_t c : calls[i]) cost[i] = std::max(cost[i], f.bytes[i] + cost[c]);
    need = 0;
    for (uint64_t c : cost) need = std::max(need, c);
    return need;
}
}  // namespace

// places: ew_game_places of the engine that is to run it.
static bool compile_module(EwRun& r, const uint32_t places[3]) {
    Diag& d = r.diag;
    std::vector<const ThinFunction*> fns;
    for (ThinFunction& f : r.thfs) fns.push_back(&f);
    WasmEmitOptions o;
    for (const int slot : {r.entry_slot, r.step_slot, r.draw_slot}) {
        if (slot < 0) continue;
        ThinFunction& f = const_cast<ThinFunction&>(*r.dispatch[size_t(slot)]);
        f.name = "@" + std::to_string(slot);        // no name of the language: nothing else is called so
        o.exports.push_back(f.name);
    }
    const uint32_t area = places[0];
    o.memory = WasmEmitOptions::Memory::Imported;
    o.budget_addr = places[1];
    o.depth_limit_addr = places[2];
    o.trap_addr = area;
    o.embed_data = true;
    r.cg.max_call_depth = int(kMostLimits.depth);
    const uint32_t globals = uint32_t(r.store.size());

    // once with all the room there is, to learn how much the shadow stack needs; then as it stays
    WasmEmitResult w;
    uint32_t stack = up16(kGameArea - kGameTrapBytes - 16), texts_at = 0, globals_at = 0;
    for (int pass = 0; pass < 2; ++pass) {
        texts_at = kGameTrapBytes + stack;
        uint32_t texts = 0;
        for (const ThinFunction& f : r.thfs) texts += up16(uint32_t(f.rodata.size()));
        globals_at = texts_at + texts;
        o.stack_base = area + kGameTrapBytes;
        o.stack_size = stack;
        o.rodata_base = area + texts_at;
        o.globals_addr = area + globals_at;
        w = emit_wasm_module(fns, r.cg, o);
        if (!w.ok()) {
            std::set<std::pair<uint32_t, std::string>> seen;
            for (size_t i = 0; i < w.refusals.size(); ++i) {     // "function:line: words"
                const std::string& s = w.refusals[i];
                const size_t end = s.find(": "), colon = end == std::string::npos ? end : s.rfind(':', end - 1);
                const uint32_t line = colon == std::string::npos ? 0 : uint32_t(std::strtoul(s.c_str() + colon + 1, nullptr, 10));
                const std::string words = plain_words(i < w.refused_ops.size() ? w.refused_ops[i] : std::string(), end == std::string::npos ? s : s.substr(end + 2));
                if (seen.insert({line, words}).second) d.add("compiled", line, 0, words);
            }
            return false;
        }
        if (pass == 0) stack = up16(w.stack_need) + 16;
    }
    const uint64_t used = uint64_t(globals_at) + globals;
    if (used > kGameArea) {
        d.add("compiled", 0, 0, "the game needs " + std::to_string(used) + " bytes for its globals, texts and local arrays, and a compiled game has " + std::to_string(kGameArea));
        return false;
    }
    const Locals frames = native_frames(w.bytes, r.thfs);
    const uint64_t own = frames.ok ? native_stack(r.thfs, frames, w) : UINT64_MAX;
    if (own > kGameNativeStack) {
        d.add("compiled", 0, 0, std::string(w.depth_elided ? "the functions that call one another" : "a function that calls itself, or functions that call one another in a circle,") +
              " could need " + std::to_string(own) + " bytes of the JavaScript engine's stack, and " + std::to_string(kGameNativeStack) + " are allowed; fewer variables in them would do it");
        return false;
    }

    // the notes
    Out n;
    n.raw("EWGM", 4); n.u8(kGameVersion); n.u8(0); n.u16(0);
    const volatile uint8_t* eh = ew_engine_hash();
    for (int i = 0; i < 32; ++i) n.u8(eh[i]);
    n.raw(r.source_sha, 32);
    n.u32(area); n.u32(uint32_t(used)); n.u32(stack);
    n.u32(texts_at); n.u32(globals_at - texts_at); n.u32(globals_at); n.u32(globals);
    n.u32(w.depth_elided ? uint32_t(w.min_call_depth) : 0);
    n.u32(uint32_t(r.entry_slot)); n.u32(uint32_t(r.step_slot)); n.u32(uint32_t(r.draw_slot));
    std::map<std::string, uint32_t> number;
    std::vector<const std::string*> words;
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
    const std::string name = EW_GAME_SECTION;
    m.u8(0);
    Out head; head.leb(uint32_t(name.size())); head.raw(name.data(), name.size());
    m.leb(uint32_t(head.b.size() + n.b.size())); m.raw(head.b.data(), head.b.size()); m.raw(n.b.data(), n.b.size());
    r.module = std::move(m.b);
    return true;
}

}  // namespace ember::window

using namespace ember::window;

EW_COMPILER_API EwRun* ew_compile(const uint8_t* src, uint32_t len, const uint32_t places[3]) {
    try {
        std::unique_ptr<EwRun> r(new EwRun);
        r->source.assign(reinterpret_cast<const char*>(src), len);
        sha256(src, len, r->source_sha);
        r->limits = kDefaultLimits;
        RunScope scope(r.get());
        try {
            if (compile_game(*r)) compile_module(*r, places);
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
