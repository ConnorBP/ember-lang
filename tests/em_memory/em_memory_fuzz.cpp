// em_memory_fuzz - the memory check of loaded IR (src/thin_ir_memory.cpp) against changed modules.
//
//   em_memory_fuzz FILE|DIR... [--skip] [--interp] [--load] [--first N] [--count N | --minutes M] [--fault N] [--one N]
//
// Lowers each program, changes one to three things in its IR, sends the module through the same steps as the loader (serialize,
// read back, validate_thin_function, the memory check over all functions) and runs what was accepted on a machine of its own, below,
// which knows for every byte who may touch it. An access outside that, or a slice handed on that reaches outside, is a hole in the
// check: VIOLATION, exit 1. The machine is written from the meaning of the operations and shares no code with the check, the
// interpreter or the code generators. It makes no access for real, so a hole is a finding and not a crash.
//
// The machine keeps registers in three ways: as registers, as the code generators do (in their place in the frame, and after a join
// where the definition written last left them) and as an interpreter may (a result is read back from where it was written). Every
// program is taken twice, as it is lowered and behind the optimisation passes (then only if the check can follow it).
//
// Of a folder the programs that must run are taken (valid*.ember, and every one of this folder's own).
// --skip: a program the check refuses as it stands, or that uses what the machine does not follow, is left out (else an error).
// --interp: what was accepted and ran clean is also written as a .em module, loaded by load_em_bytes_portable and its main run on the
// real interpreter, twice: decoded (thin_interp_bc.hpp) and with the canonical handlers alone. Both must end the same way, with the same
// result and the same globals: DIFFERS, exit 1 (a result that changes with the addresses of a run is not compared). CRASH (also when it does not end), exit 99.
// --load: what ran clean is also written as a .em module, loaded by load_em_bytes and its main run natively, with a budget and a depth
// limit, as a host does. The loader asks more than this test does and may still refuse. A crash: CRASH, exit 99.
// --count 0: only says which programs are left out, and why.
// --one N: only change N, with the changed function printed.
// --fault N: the check is switched off for a part (the control: violations must be found). 1: call arguments are not asked for,
// 2: the check is skipped altogether.
#include "../../src/thin_ir_memory.hpp"
#include "../../src/thin_ir_ser.hpp"
#include "../../src/wasm_build.hpp"
#include "../../src/context.hpp"
#include "../../src/em_loader.hpp"
#include "../../src/em_writer.hpp"
#include "../../src/engine.hpp"
#include "ext_math.hpp"

#include "../../src/thin_interp.hpp"
#include "../../src/thin_interp_bc.hpp"

#include <algorithm>
#include <chrono>
#include <csetjmp>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#ifndef _WIN32
#include <sys/time.h>
#include <unistd.h>
#endif

using namespace ember;

namespace {

using Rng = std::mt19937_64;

// ---------------------------------------------------------------- the machine
struct Violation { std::string what; };
struct Stop {};        // a trap, the end of the steps: nothing wrong
struct Thrown {};      // unwinds to the handler

struct Range { uint64_t lo, hi; };
bool inside(const Range& r, uint64_t a, uint64_t n) { return a >= r.lo && a <= r.hi && n <= r.hi - a; }

struct Area { uint64_t base = 0; std::vector<uint8_t> bytes; bool alive = true; };

class Machine {
public:
    // homes: 0 registers are registers; 1 as the code generators keep them, in their place in the frame unless an instruction writes
    // there; 2 as an interpreter may, which reads a result back from the place it was written to in any case.
    Machine(const std::vector<ThinFunction>& fns, const ThinModuleFacts& facts, const std::vector<uint8_t>& globals, uint64_t seed, int homes)
        : fns_(fns), facts_(facts), r_(seed), homes_(homes) {
        globals_ = add_area(globals.size());
        areas_[globals_].bytes = globals;
        for (const auto& f : fns_) if (f.slot >= 0) by_slot_[f.slot] = &f;
    }
    // Calls `f` with arguments of the kind its parameters name. Throws Violation.
    void start(const ThinFunction& f) {
        try {
            std::vector<uint64_t> words;
            Call c;
            for (const auto& p : f.frame.params) {
                if (!p.ty) continue;
                std::vector<uint8_t> v(std::max<uint64_t>(size_of(f, p.ty), 8));
                for (auto& x : v) x = uint8_t(r_() % 7 ? 0 : r_());
                fill(f, p.ty, v.data(), c.lent);
                c.args.push_back(v);
            }
            if (f.frame.returns_struct_by_ptr) {
                const uint64_t n = size_of(f, f.ret_type);
                const size_t a = add_area(n);
                c.result = areas_[a].base;
                c.lent.push_back({c.result, c.result + n});
            }
            run(f, c);
        } catch (const Stop&) {
        } catch (const Thrown&) {
        }
    }

private:
    struct Call { std::vector<std::vector<uint8_t>> args; std::vector<Range> lent; uint64_t result = 0; };
    struct Result { uint64_t w0 = 0, w1 = 0; };
    struct Left { int64_t at = 0; int how = 0; bool operator==(const Left& o) const { return at == o.at && how == o.how; } };
    struct Joins { std::map<const ThinInstr*, std::vector<std::pair<VReg, Left>>> leaves; std::vector<std::map<VReg, Left>> expected; };
    struct Frame {
        const ThinFunction* f;
        size_t area;
        uint64_t fp;                       // the address the offsets count from
        std::vector<uint64_t> regs, second;    // `second`: the word behind the home of a register that was defined as a pair
        std::vector<int64_t> at;               // how an interpreter reads it back: the place of the result in the frame (0: none)
        std::map<VReg, Left> left;             // where the definition that ran left a register with several of them
        std::vector<Range> lent;           // what it may touch besides its frame and the globals
        std::vector<Range> made;           // the slices it made itself (of rodata)
    };
    const std::vector<ThinFunction>& fns_;
    const ThinModuleFacts& facts_;
    Rng r_;
    const int homes_;
    std::map<const ThinFunction*, Joins> joins_;
    std::vector<Area> areas_;
    size_t globals_ = 0;
    uint64_t next_ = uint64_t(1) << 32;
    std::map<int32_t, const ThinFunction*> by_slot_;
    int steps_ = 6000, depth_ = 0;
    std::map<const ThinFunction*, std::map<VReg, int32_t>> home_;      // the registers that are read back from their place in the frame
    std::map<const ThinFunction*, size_t> rodata_;

    size_t add_area(uint64_t n) {
        Area a;
        a.base = next_;
        next_ += (n + 0x20000) & ~uint64_t(0xffff);
        a.bytes.resize(n);
        for (auto& b : a.bytes) b = uint8_t(r_());
        areas_.push_back(std::move(a));
        return areas_.size() - 1;
    }
    static uint64_t size_of(const ThinFunction& f, const Type* t) {
        if (!t) return 8;
        if (t->is_slice || t->is_lambda) return 16;
        if (t->array_len) return t->array_len * size_of(f, t->elem.get());
        if (t->prim == Prim::Void && !t->struct_name.empty() && !t->is_fn_handle) {
            for (const auto& l : f.struct_layouts) if (l.name == t->struct_name) return uint64_t(std::max(l.size, 0));
            return 8;
        }
        switch (t->prim) {
        case Prim::Bool: case Prim::I8: case Prim::U8: return 1;
        case Prim::I16: case Prim::U16: return 2;
        case Prim::I32: case Prim::U32: case Prim::F32: return 4;
        default: return 8;
        }
    }
    template <class F> void each_slice(const ThinFunction& f, const Type* t, uint64_t at, F&& go) const {
        if (!t) return;
        if (t->is_slice) { go(at, t); return; }
        if (t->array_len) { for (uint32_t k = 0; k < t->array_len; ++k) each_slice(f, t->elem.get(), at + k * size_of(f, t->elem.get()), go); return; }
        if (t->prim == Prim::Void && !t->struct_name.empty())
            for (const auto& l : f.struct_layouts) if (l.name == t->struct_name) for (const auto& x : l.fields) each_slice(f, x.ty, at + uint64_t(x.offset), go);
    }
    // Good slices in a parameter of type t.
    void fill(const ThinFunction& f, const Type* t, uint8_t* p, std::vector<Range>& lent) {
        each_slice(f, t, 0, [&](uint64_t at, const Type* s) {
            const uint64_t n = r_() % 6, bytes = n * size_of(f, s->elem.get());
            const size_t a = add_area(bytes);
            const uint64_t base = areas_[a].base;
            std::memcpy(p + at, &base, 8);
            std::memcpy(p + at + 8, &n, 8);
            lent.push_back({base, base + bytes});
        });
    }

    // ---- memory ----
    Area& area_at(uint64_t a) {
        for (auto& x : areas_) if (a >= x.base && a <= x.base + x.bytes.size()) return x;
        throw Violation{"address in no area"};
    }
    bool may(const Frame& fr, uint64_t a, uint64_t n) const {
        const int64_t lo = int64_t(a - fr.fp), hi = lo + int64_t(n), save = fr.f->frame.rbx_save_offset;
        if (lo >= -int64_t(fr.f->frame.frame_size) && hi <= 0 && !(lo < save + 8 && save < hi)) return true;
        const Area& g = areas_[globals_];
        if (inside({g.base, g.base + g.bytes.size()}, a, n)) return true;
        for (const auto& r : fr.lent) if (inside(r, a, n)) return true;
        for (const auto& r : fr.made) if (inside(r, a, n)) return true;
        return false;
    }
    void touch(Frame& fr, uint64_t a, uint64_t n, bool write, const char* who) {
        if (n == 0) return;
        if (!may(fr, a, n)) throw Violation{std::string(who) + (write ? " writes " : " reads ") + std::to_string(n) + " bytes at frame offset " + std::to_string(int64_t(a - fr.fp))};
        if (write) {
            for (const auto& x : fr.made) if (a < x.hi && x.lo < a + n) throw Violation{std::string(who) + " writes into a literal"};
            const uint64_t g = areas_[globals_].base;
            if (a >= g && a < g + areas_[globals_].bytes.size())
                for (const auto& h : facts_.slice_globals) if (a < g + uint64_t(h.first) + 16 && g + uint64_t(h.first) < a + n) throw Violation{std::string(who) + " writes over the slice global"};
        }
    }
    uint64_t load(Frame& fr, uint64_t a, uint64_t n, const char* who) {
        touch(fr, a, n, false, who);
        Area& x = area_at(a);
        uint64_t v = 0;
        std::memcpy(&v, x.bytes.data() + (a - x.base), n);
        return v;
    }
    void store(Frame& fr, uint64_t a, uint64_t v, uint64_t n, const char* who) {
        touch(fr, a, n, true, who);
        Area& x = area_at(a);
        std::memcpy(x.bytes.data() + (a - x.base), &v, n);
    }
    // A slice that goes to somebody else, or is used: every byte of it must be one the function may touch.
    void good_slice(Frame& fr, uint64_t p, uint64_t n, const Type* t, const char* who) {
        const uint64_t esz = size_of(*fr.f, t->elem.get());
        if (n > (uint64_t(1) << 40) || (n && !may(fr, p, n * esz))) throw Violation{std::string(who) + " hands on a slice of " + std::to_string(int64_t(n)) + " elements that reaches outside"};
    }

    // ---- registers ----
    uint64_t norm(uint64_t v, const Type* t) const {
        if (!t || t->is_slice || t->is_lambda || t->array_len || !t->struct_name.empty() || t->is_fn_handle) return v;
        switch (t->prim) {
        case Prim::Bool: case Prim::U8: return uint8_t(v);
        case Prim::I8: return uint64_t(int64_t(int8_t(v)));
        case Prim::U16: return uint16_t(v);
        case Prim::I16: return uint64_t(int64_t(int16_t(v)));
        case Prim::U32: return uint32_t(v);
        case Prim::I32: return uint64_t(int64_t(int32_t(v)));
        default: return v;
        }
    }
    static bool is_call(ThinOp op) { return op == ThinOp::CallNative || op == ThinOp::CallScript || op == ThinOp::CallIndirect || op == ThinOp::CallCrossModule; }
    static bool pair(const Type* t) { return t && (t->is_slice || t->is_lambda); }
    // Registers that the code generators read back from their place in the frame: their producer writes them there and no other
    // instruction names these bytes as its target (then they would get a home of their own).
    const std::map<VReg, int32_t>& homes(const ThinFunction& f) {
        auto it = home_.find(&f);
        if (it != home_.end()) return it->second;
        auto& m = home_[&f];
        if (homes_ != 1) return m;
        struct W { int64_t lo, hi; VReg by; };
        std::vector<W> writes;
        std::map<VReg, int> defs;
        auto place = [&](const ThinInstr& in) -> int32_t {      // where a plain number goes that `in` makes
            switch (in.op) {
            case ThinOp::ConstInt: case ThinOp::ConstBool: case ThinOp::Move: case ThinOp::Add: case ThinOp::Sub: case ThinOp::Mul: case ThinOp::And:
            case ThinOp::Or: case ThinOp::Xor: case ThinOp::Shl: case ThinOp::Shr: case ThinOp::Cmp: case ThinOp::Cast: case ThinOp::LoadGlobal:
                return pair(in.meta.type) ? 0 : in.meta.frame_off;
            case ThinOp::LoadFrame: return pair(in.meta.type) ? 0 : in.meta.frame_off;
            default: return 0;
            }
        };
        for (const auto& b : f.blocks) for (const auto& in : b.instrs) {
            if (in.dst && in.op != ThinOp::CopyBytes) ++defs[in.dst];
            const int64_t o = in.meta.frame_off;
            switch (in.op) {
            case ThinOp::StoreFrame: if (!in.src2) writes.push_back({o, o + 16, 0}); break;
            case ThinOp::CopyBytes: if (!in.dst) writes.push_back({o, o + std::max<int64_t>(in.meta.len, 0), 0}); break;
            case ThinOp::StructLitInit: case ThinOp::ArrayLitInit: writes.push_back({o + in.meta.field_off, o + in.meta.field_off + 16, 0}); break;
            case ThinOp::StringDecrypt: writes.push_back({in.meta.data_temp_off, in.meta.data_temp_off + in.meta.len, 0}); writes.push_back({o, o + 16, 0}); break;
            case ThinOp::CatchEntry: writes.push_back({-int64_t(f.frame.frame_size), 0, 0}); break;
            default: break;
            }
            if (is_call(in.op) && !in.arg_frame_offs.empty()) writes.push_back({in.arg_frame_offs[0], in.arg_frame_offs[0] + 4096, 0});
            if (in.dst && o && !(in.op == ThinOp::LoadFrame && !in.src1)) writes.push_back({o, o + 16, in.dst});
        }
        for (const auto& b : f.blocks) for (const auto& in : b.instrs) {
            const int32_t o = place(in);
            if (!in.dst || !o || defs[in.dst] != 1) continue;
            bool own = false;
            for (const auto& w : writes) if (w.lo < o + 8 && o < w.hi && w.by != in.dst) own = true;
            if (!own) m[in.dst] = o;
        }
        return m;
    }
    // Native code looks for a register where the definition written last before this block left it. When another one ran, the value is
    // somewhere else. For every block the registers with several definitions, and the place each of them expects.
    const Joins& joins(const ThinFunction& f) {
        auto it = joins_.find(&f);
        if (it != joins_.end()) return it->second;
        Joins& j = joins_[&f];
        std::map<VReg, int> defs;
        auto each = [&](const ThinInstr& in, auto&& fn) {
            if (!in.dst || in.op == ThinOp::CopyBytes) return;
            const Type* t = is_call(in.op) ? in.ret_type : in.meta.type;
            const bool address = in.op == ThinOp::IndexAddr || in.op == ThinOp::FieldAddr;
            const bool two = in.op == ThinOp::MakeSlice || (!address && pair(t));
            const int64_t o = address || in.op == ThinOp::MakeSlice ? 0 : in.meta.frame_off;
            fn(in.dst, Left{o, two ? -1 : address || !t ? 64 : int(t->prim)});
            if (two) fn(in.dst + 1, Left{o ? o + 8 : int64_t(in.dst), 64});
        };
        for (const auto& b : f.blocks) for (const auto& in : b.instrs) each(in, [&](VReg v, const Left&) { ++defs[v]; });
        std::map<VReg, Left> last;
        for (const auto& b : f.blocks) {
            j.expected.push_back(last);
            for (const auto& in : b.instrs) each(in, [&](VReg v, const Left& l) { if (defs[v] > 1) { last[v] = l; j.leaves[&in].push_back({v, l}); } });
        }
        return j;
    }
    void enter(Frame& fr, size_t b) {      // a block begins
        if (homes_ != 1) return;
        const Joins& j = joins(*fr.f);
        for (auto& x : fr.left) {
            auto it = j.expected[b].find(x.first);
            auto same = [](const Left& p, const Left& q) { return p.at == q.at && (p.how == q.how || ((p.how == 64 || p.how == int(Prim::I64) || p.how == int(Prim::U64)) && (q.how == 64 || q.how == int(Prim::I64) || q.how == int(Prim::U64)))); };
            if (it != j.expected[b].end() && same(it->second, x.second)) continue;
            fr.regs[x.first] = r_(); fr.second[x.first] = r_();
        }
    }
    void leave(Frame& fr, const ThinInstr& in) {
        if (homes_ != 1) return;
        const Joins& j = joins(*fr.f);
        auto it = j.leaves.find(&in);
        if (it != j.leaves.end()) for (const auto& x : it->second) fr.left[x.first] = x.second;
    }
    uint64_t get(Frame& fr, VReg v) {
        if (v == 0) return 0;
        if (homes_ == 2 && fr.at[v]) return at(fr, fr.at[v]);
        if (homes_ == 1) { const auto& m = homes(*fr.f); auto it = m.find(v); if (it != m.end()) { Area& a = areas_[fr.area]; uint64_t x; std::memcpy(&x, a.bytes.data() + (fr.fp + uint64_t(int64_t(it->second)) - a.base), 8); return x; } }
        return fr.regs[v];
    }
    uint64_t at(Frame& fr, int64_t off) { const Area& a = areas_[fr.area]; uint64_t x; std::memcpy(&x, a.bytes.data() + (fr.fp + uint64_t(off) - a.base), 8); return x; }
    static bool writes_pair(ThinOp op) { return op == ThinOp::Move || op == ThinOp::ConstStringRef || op == ThinOp::StringDecrypt || is_call(op); }
    // the second word of the pair in v, as an operand that names only v
    uint64_t get2(Frame& fr, VReg v) {
        if (homes_ == 2 && fr.at[v]) return at(fr, fr.at[v] + 8);
        return homes_ ? fr.second[v] : fr.regs[v + 1];
    }
    void set(Frame& fr, const ThinInstr& in, uint64_t x) {
        if (!in.dst) return;
        x = norm(x, is_call(in.op) ? in.ret_type : in.op == ThinOp::Cmp || in.op == ThinOp::IndexAddr || in.op == ThinOp::FieldAddr ? nullptr : in.meta.type);
        fr.regs[in.dst] = x;
        fr.second[in.dst] = r_();
        const bool named = in.meta.frame_off != 0 && in.op != ThinOp::IndexAddr && !(in.op == ThinOp::LoadFrame && in.src1 == 0);
        if (named) store(fr, fr.fp + uint64_t(int64_t(in.meta.frame_off)), x, 8, "a result");
        fr.at[in.dst] = named && in.op != ThinOp::FieldAddr ? in.meta.frame_off : 0;
    }
    void set2(Frame& fr, const ThinInstr& in, uint64_t p, uint64_t n) {
        if (!in.dst) return;
        fr.regs[in.dst] = p; fr.regs[in.dst + 1] = n; fr.second[in.dst] = n;
        const bool written = writes_pair(in.op) || (in.op != ThinOp::MakeSlice && (homes_ == 2 || r_() % 2));
        fr.at[in.dst] = fr.at[in.dst + 1] = 0;
        if (in.meta.frame_off != 0 && written && !(in.op == ThinOp::LoadFrame && in.src1 == 0)) {
            store(fr, fr.fp + uint64_t(int64_t(in.meta.frame_off)), p, 8, "a result");
            store(fr, fr.fp + uint64_t(int64_t(in.meta.frame_off)) + 8, n, 8, "a result");
            fr.at[in.dst] = in.meta.frame_off; fr.at[in.dst + 1] = in.meta.frame_off + 8;
        }
    }
    static uint64_t width_of(const ThinInstr& in) { const int w = in.meta.width; return w == 1 || w == 2 || w == 4 ? uint64_t(w) : 8; }
    static uint64_t float_width(const Type* t) { return t && t->prim == Prim::F32 ? 4 : 8; }

    Result run(const ThinFunction& f, const Call& c);
    Result call(Frame& fr, const ThinInstr& in);
    bool step(Frame& fr, const ThinInstr& in);
};

Machine::Result Machine::call(Frame& fr, const ThinInstr& in) {
    auto it = by_slot_.find(in.meta.slot);
    if (in.op != ThinOp::CallScript || it == by_slot_.end()) throw Stop{};
    const ThinFunction& g = *it->second;
    Call c;
    const bool agg = g.frame.returns_struct_by_ptr;
    // everything lent to this function before may be lent on through a global or an argument
    auto lend = [&](uint64_t p, uint64_t n, const Type* t) { good_slice(fr, p, n, t, "a call"); const uint64_t b = n * size_of(*fr.f, t->elem.get()); if (b) c.lent.push_back({p, p + b}); };
    for (size_t k = agg ? 1 : 0; k < in.args.size(); ++k) {
        const VReg v = in.args[k];
        const Type* t = k < in.arg_types.size() ? in.arg_types[k] : nullptr;
        const int32_t at = k < in.arg_frame_offs.size() ? in.arg_frame_offs[k] : -1;
        std::vector<uint8_t> w;
        if (v == 0 && at != -1) {
            const uint64_t n = size_of(*fr.f, t), a = fr.fp + uint64_t(int64_t(at));
            touch(fr, a, n, false, "a struct argument");
            w.resize(std::max<uint64_t>(n, 8));
            for (uint64_t i = 0; i < n; ++i) w[i] = uint8_t(load(fr, a + i, 1, "a struct argument"));
            each_slice(*fr.f, t, 0, [&](uint64_t o, const Type* s) { uint64_t p, m; std::memcpy(&p, &w[o], 8); std::memcpy(&m, &w[o + 8], 8); lend(p, m, s); });
        } else if (pair(t)) {
            const VReg v2 = k + 1 < in.args.size() ? in.args[k + 1] : v + 1;
            uint64_t x[2] = {get(fr, v), v2 == v + 1 ? get2(fr, v) : get(fr, v2)};
            ++k;
            if (t->is_slice) lend(x[0], x[1], t);
            w.resize(16);
            std::memcpy(w.data(), x, 16);
        } else {
            const uint64_t x = get(fr, v);
            w.resize(8);
            std::memcpy(w.data(), &x, 8);
        }
        c.args.push_back(std::move(w));
    }
    if (agg) {
        const uint64_t n = size_of(*fr.f, in.ret_type);
        const VReg v = in.args.empty() ? 0 : in.args[0];
        c.result = v ? get(fr, v) : fr.fp + uint64_t(int64_t(in.arg_frame_offs.empty() ? 0 : in.arg_frame_offs[0]));
        touch(fr, c.result, n, true, "the place for a result");
        c.lent.push_back({c.result, c.result + n});
    }
    const Result r = run(g, c);
    // the slices in the result must be ones this function may touch
    if (agg) each_slice(*fr.f, in.ret_type, c.result, [&](uint64_t a, const Type* s) { good_slice(fr, load(fr, a, 8, "a result"), load(fr, a + 8, 8, "a result"), s, "a returned struct"); });
    else if (in.ret_type && in.ret_type->is_slice) good_slice(fr, r.w0, r.w1, in.ret_type, "a return");
    return r;
}

bool Machine::step(Frame& fr, const ThinInstr& in) {
    if (--steps_ < 0) throw Stop{};
    const Type* t = in.meta.type;
    const uint64_t fo = fr.fp + uint64_t(int64_t(in.meta.frame_off));
    Area& gl = areas_[globals_];
    const uint64_t g = gl.base + in.meta.addend;
    auto b = [&] { return in.src2 ? get(fr, in.src2) : uint64_t(in.imm.i); };
    auto f2 = [&] { return in.src1 + 1 < fr.regs.size() ? get2(fr, in.src1) : 0; };
    const bool flt = t && t->is_float() && !pair(t);
    switch (in.op) {
    case ThinOp::ConstInt:
        set(fr, in, uint64_t(in.imm.i));
        if (in.dst && in.meta.frame_off == 0) fr.regs[in.dst] = uint64_t(in.imm.i);      // cut to its type only on its way into the frame
        return true;
    case ThinOp::ConstBool: set(fr, in, in.imm.i ? 1 : 0); return true;
    case ThinOp::ConstStringRef: {
        auto it = rodata_.find(fr.f);
        if (it == rodata_.end()) { it = rodata_.emplace(fr.f, add_area(fr.f->rodata.size())).first; }
        const uint64_t p = areas_[it->second].base + in.meta.addend, n = uint64_t(in.meta.len);
        if (in.meta.addend + n <= fr.f->rodata.size()) fr.made.push_back({p, p + n});
        set2(fr, in, p, n);
        return true;
    }
    case ThinOp::StringDecrypt: {
        const uint64_t p = fr.fp + uint64_t(int64_t(in.meta.data_temp_off ? in.meta.data_temp_off : in.meta.frame_off));
        for (int64_t k = 0; k < in.meta.len; ++k) store(fr, p + uint64_t(k), r_(), 1, "StringDecrypt");
        ThinInstr x = in;
        if (!in.meta.data_temp_off) x.meta.frame_off = 0;
        set2(fr, x, p, uint64_t(in.meta.len));
        return true;
    }
    case ThinOp::Move: if (pair(t)) set2(fr, in, get(fr, in.src1), f2()); else set(fr, in, get(fr, in.src1)); return true;
    case ThinOp::LoadFrame: {
        const uint64_t a = in.src1 ? get(fr, in.src1) + uint64_t(int64_t(in.meta.field_off)) : fo;
        if (pair(t)) { touch(fr, a, 16, false, "LoadFrame"); set2(fr, in, load(fr, a, 8, "LoadFrame"), load(fr, a + 8, 8, "LoadFrame")); return true; }
        // a narrow local is read as eight bytes and cut: only its own bytes count
        const uint64_t n = flt ? float_width(t) : in.src1 ? width_of(in) : std::min<uint64_t>(8, std::max<uint64_t>(size_of(*fr.f, t), 1));
        uint64_t v = load(fr, a, n, "LoadFrame");
        if (n < 8 && t && t->is_int() && !t->is_uint()) v = uint64_t(int64_t(v << (64 - 8 * n)) >> (64 - 8 * n));
        set(fr, in, v);
        return true;
    }
    case ThinOp::StoreFrame: case ThinOp::StoreAddr: {
        const bool direct = in.op == ThinOp::StoreFrame && !in.src2;
        const uint64_t a = direct ? fo : get(fr, in.src2) + uint64_t(int64_t(in.meta.frame_off));
        if (pair(t)) { touch(fr, a, 16, true, "a store"); const uint64_t w0 = get(fr, in.src1), w1 = f2(); store(fr, a, w0, 8, "a store"); store(fr, a + 8, w1, 8, "a store"); return true; }
        const uint64_t n = flt ? float_width(t) : direct ? (in.meta.field_off ? width_of(in) : 8) : width_of(in);
        store(fr, a, norm(get(fr, in.src1), t), n, "a store");
        return true;
    }
    case ThinOp::StructLitInit: case ThinOp::ArrayLitInit: {
        const uint64_t a = fo + uint64_t(int64_t(in.meta.field_off));
        if (pair(t)) { const uint64_t w0 = get(fr, in.src1), w1 = f2(); store(fr, a, w0, 8, "a field"); store(fr, a + 8, w1, 8, "a field"); return true; }
        store(fr, a, get(fr, in.src1), flt ? float_width(t) : std::min<uint64_t>(8, size_of(*fr.f, t)), "a field");
        return true;
    }
    case ThinOp::CopyBytes: {
        const bool global = in.meta.base_kind == AbsFixup::GlobalsBase;
        const uint64_t n = uint64_t(std::max<int64_t>(in.meta.len, 0));
        const uint64_t dst = in.dst ? get(fr, in.dst) : (global && in.src1 ? gl.base : fr.fp) + uint64_t(int64_t(in.meta.frame_off));
        const uint64_t src = (global && (in.dst || !in.src1) ? gl.base : fr.fp) + uint64_t(int64_t(in.meta.field_off));
        touch(fr, src, n, false, "CopyBytes"); touch(fr, dst, n, true, "CopyBytes");
        for (uint64_t k = 0; k < n; ++k) store(fr, dst + k, load(fr, src + k, 1, "CopyBytes"), 1, "CopyBytes");
        return true;
    }
    case ThinOp::LoadGlobal:
        if (pair(t)) {
            uint64_t p = load(fr, g, 8, "LoadGlobal");
            if (t->is_slice) p += gl.base;
            const uint64_t n = load(fr, g + 8, 8, "LoadGlobal");
            if (t->is_slice) good_slice(fr, p, n, t, "a global");
            set2(fr, in, p, n);
        } else set(fr, in, load(fr, g, flt ? float_width(t) : std::min<uint64_t>(8, size_of(*fr.f, t)), "LoadGlobal"));
        return true;
    case ThinOp::StoreGlobal:
        if (pair(t)) {
            const uint64_t w[2] = {get(fr, in.src1) - (t->is_slice ? gl.base : 0), f2()};
            if (t->is_slice) {      // it outlives the function: only the globals do so here
                const uint64_t n = w[1] * size_of(*fr.f, t->elem.get());
                if (w[1] > gl.bytes.size() || (n && !inside({0, gl.bytes.size()}, w[0], n))) throw Violation{"StoreGlobal of a slice that does not lie in the globals"};
            }
            touch(fr, g, 16, false, "StoreGlobal");
            std::memcpy(gl.bytes.data() + in.meta.addend, w, 16);
        } else store(fr, g, get(fr, in.src1), flt ? float_width(t) : std::min<uint64_t>(8, size_of(*fr.f, t)), "StoreGlobal");
        return true;
    case ThinOp::Add: set(fr, in, get(fr, in.src1) + b()); return true;
    case ThinOp::Sub: set(fr, in, get(fr, in.src1) - b()); return true;
    case ThinOp::Mul: set(fr, in, get(fr, in.src1) * b()); return true;
    case ThinOp::And: set(fr, in, get(fr, in.src1) & b()); return true;
    case ThinOp::Or: set(fr, in, get(fr, in.src1) | b()); return true;
    case ThinOp::Xor: set(fr, in, get(fr, in.src1) ^ b()); return true;
    case ThinOp::Shl: set(fr, in, get(fr, in.src1) << (b() & 63)); return true;
    case ThinOp::Shr: { const uint64_t x = get(fr, in.src1); set(fr, in, in.meta.is_unsigned ? x >> (b() & 63) : uint64_t(int64_t(x) >> (b() & 63))); return true; }
    case ThinOp::Div: case ThinOp::Mod: {
        const uint64_t x = get(fr, in.src1), y = b();
        if (y == 0 || (!in.meta.is_unsigned && y == ~uint64_t(0) && x == uint64_t(1) << 63)) throw Stop{};
        if (in.meta.is_unsigned) set(fr, in, in.op == ThinOp::Div ? x / y : x % y);
        else set(fr, in, uint64_t(in.op == ThinOp::Div ? int64_t(x) / int64_t(y) : int64_t(x) % int64_t(y)));
        return true;
    }
    case ThinOp::Neg: set(fr, in, 0 - get(fr, in.src1)); return true;
    case ThinOp::BitNot: set(fr, in, ~get(fr, in.src1)); return true;
    case ThinOp::Not: set(fr, in, get(fr, in.src1) ? 0 : 1); return true;
    case ThinOp::Cmp: {
        if (flt || in.meta.is_f32) { set(fr, in, r_() & 1); return true; }
        const uint64_t x = get(fr, in.src1), y = b();
        const bool lt = in.meta.is_unsigned ? x < y : int64_t(x) < int64_t(y);
        const bool v[6] = {x == y, x != y, lt, lt || x == y, !lt && x != y, !lt};
        set(fr, in, in.meta.cmp < 6 && v[in.meta.cmp]);
        return true;
    }
    case ThinOp::Cast: {
        set(fr, in, r_() % 8 || !flt ? get(fr, in.src1) : r_());
        return true;
    }
    case ThinOp::FieldAddr: set(fr, in, fo + uint64_t(int64_t(in.meta.field_off))); return true;
    case ThinOp::IndexAddr: {
        const uint64_t w = in.meta.width > 1 ? uint64_t(in.meta.width) : 1;
        const uint64_t base = in.src1 ? get(fr, in.src1) : in.meta.base_kind == AbsFixup::GlobalsBase ? g : fo;
        set(fr, in, base + b() * w);
        return true;
    }
    case ThinOp::MakeSlice: set2(fr, in, in.meta.base_kind == AbsFixup::GlobalsBase ? g : fo, uint64_t(in.meta.len)); return true;
    case ThinOp::BoundsCheck: if (in.src1 && get(fr, in.src1) >= b()) throw Stop{}; return true;
    case ThinOp::CallScript: case ThinOp::CallNative: case ThinOp::CallIndirect: case ThinOp::CallCrossModule: {
        const Result r = call(fr, in);
        if (fr.f->frame.returns_struct_by_ptr && in.dst == 0 && !in.ret_type) return true;
        if (pair(in.ret_type)) set2(fr, in, r.w0, r.w1); else if (in.dst) set(fr, in, r.w0);
        return true;
    }
    case ThinOp::GcDerefCheck: touch(fr, get(fr, in.src1) - 8, 4, false, "GcDerefCheck"); return true;
    case ThinOp::Throw: {
        const uint64_t n = in.meta.len > 0 ? uint64_t(in.meta.len) : 8 + r_() % (context_t::MAX_THROWN_PAYLOAD_BYTES + 1);
        if (in.meta.frame_off) touch(fr, fo, n, false, "Throw");
        throw Thrown{};
    }
    case ThinOp::CatchEntry:
        if (in.meta.frame_off) store(fr, fo, r_(), 8, "CatchEntry");
        if (in.dst) { fr.regs[in.dst] = r_(); fr.at[in.dst] = in.meta.frame_off; }
        if (in.meta.field_off) store(fr, fr.fp + uint64_t(int64_t(in.meta.field_off)), r_(), 8, "CatchEntry");
        if (in.meta.data_temp_off)
            for (uint64_t k = r_() % (context_t::MAX_THROWN_PAYLOAD_BYTES + 1) + 8; k > 0; --k)
                store(fr, fr.fp + uint64_t(int64_t(in.meta.data_temp_off)) + k - 1, r_(), 1, "CatchEntry");
        return true;
    case ThinOp::DepthCheck: case ThinOp::BudgetCheck: case ThinOp::CallTargetGuard: case ThinOp::TryCatch: case ThinOp::CatchCleanup:
    case ThinOp::DivOverflowCheck: case ThinOp::IntOverflowCheck:
        return true;
    default: set(fr, in, r_()); return true;
    }
}

Machine::Result Machine::run(const ThinFunction& f, const Call& c) {
    if (++depth_ > 24) { depth_ = 0; throw Stop{}; }
    Frame fr;
    fr.f = &f;
    fr.area = add_area(uint64_t(f.frame.frame_size) + 64);
    fr.fp = areas_[fr.area].base + uint64_t(f.frame.frame_size);
    uint32_t n = 2;
    for (const auto& b : f.blocks) {
        for (const auto& in : b.instrs) { for (VReg v : {in.dst, in.src1, in.src2}) n = std::max(n, v + 2); for (VReg v : in.args) n = std::max(n, v + 2); }
        n = std::max({n, b.term.cond + 2, b.term.ret + 2});
    }
    fr.regs.resize(n); fr.second.resize(n); fr.at.assign(n, 0);
    for (auto& x : fr.regs) x = r_();
    for (auto& x : fr.second) x = r_();
    fr.lent = c.lent;
    size_t k = 0;
    for (const auto& p : f.frame.params) {
        if (!p.ty) continue;
        if (k >= c.args.size()) break;
        const auto& w = c.args[k++];
        const int64_t at = p.off;
        if (at < -int64_t(f.frame.frame_size) || at + int64_t(w.size()) > 0) throw Stop{};      // validate_thin_function's business
        std::memcpy(areas_[fr.area].bytes.data() + (f.frame.frame_size + at), w.data(), w.size());
    }
    if (f.frame.returns_struct_by_ptr && f.frame.struct_ret_ptr_offset < 0 && f.frame.struct_ret_ptr_offset >= -f.frame.frame_size)
        std::memcpy(areas_[fr.area].bytes.data() + (f.frame.frame_size + f.frame.struct_ret_ptr_offset), &c.result, 8);
    std::map<uint32_t, size_t> index;
    for (size_t b = 0; b < f.blocks.size(); ++b) index[f.blocks[b].id] = b;
    std::vector<size_t> handlers;
    size_t b = 0;
    Result r;
    for (;;) {
        const ThinBlock& blk = f.blocks[b];
        bool landed = false;
        enter(fr, b);
        try {
            for (const auto& in : blk.instrs) {
                if (in.op == ThinOp::TryCatch && in.meta.slot >= 0 && index.count(uint32_t(in.meta.slot))) handlers.push_back(index[uint32_t(in.meta.slot)]);
                if (in.op == ThinOp::CatchCleanup && !handlers.empty()) handlers.pop_back();
                step(fr, in);
                leave(fr, in);
            }
        } catch (const Thrown&) {
            if (handlers.empty()) { --depth_; areas_[fr.area].bytes.clear(); throw; }
            b = handlers.back();
            handlers.pop_back();
            landed = true;
        }
        if (landed) continue;
        if (--steps_ < 0) throw Stop{};
        const ThinTerm& t = blk.term;
        if (t.kind == TermKind::Jmp) { b = index[t.target]; continue; }
        if (t.kind == TermKind::Branch) { b = index[get(fr, t.cond) ? t.target : t.false_target]; continue; }
        if (t.kind != TermKind::Return) throw Stop{};
        if (f.frame.returns_struct_by_ptr) {
            each_slice(f, f.ret_type, c.result, [&](uint64_t a, const Type* s) {
                const uint64_t p = load(fr, a, 8, "the result"), m = load(fr, a + 8, 8, "the result");
                good_slice(fr, p, m, s, "the result");
            });
        } else if (t.ret) {
            r.w0 = get(fr, t.ret);
            if (pair(f.ret_type)) r.w1 = get2(fr, t.ret);
        }
        break;
    }
    --depth_;
    areas_[fr.area].bytes.clear();      // the frame is gone: whoever still holds a part of it reaches outside
    return r;
}

// ---------------------------------------------------------------- the changes
int64_t odd(Rng& r) {
    static const int64_t v[] = {0, 1, -1, 2, 3, 7, 8, 15, 16, 17, 24, 32, 64, 127, 128, 255, 256, 4096, 65536, -8, -16, -24, -32, -64, -256, -4096,
                                INT32_MAX, INT32_MIN, INT64_MAX, INT64_MIN, int64_t(1) << 32, -(int64_t(1) << 32), 0x7ffffff8};
    return v[r() % (sizeof v / sizeof *v)];
}
// a call, whose arguments belong to its callee
bool is_call_op(ThinOp op) { return op == ThinOp::CallNative || op == ThinOp::CallScript || op == ThinOp::CallIndirect || op == ThinOp::CallCrossModule; }

std::string change(ThinFunction& f, Rng& r) {
    std::vector<std::pair<size_t, size_t>> all;
    std::vector<VReg> regs;
    std::vector<int32_t> places;
    for (size_t b = 0; b < f.blocks.size(); ++b) for (size_t i = 0; i < f.blocks[b].instrs.size(); ++i) {
        all.push_back({b, i});
        const ThinInstr& x = f.blocks[b].instrs[i];
        if (x.dst) { regs.push_back(x.dst); regs.push_back(x.dst + 1); }
        if (x.meta.frame_off < 0) places.push_back(x.meta.frame_off);
    }
    if (all.empty()) return "";
    auto rn = [&](uint64_t n) { return n ? r() % n : 0; };
    const auto at = all[rn(all.size())];
    auto& I = f.blocks[at.first].instrs;
    ThinInstr& in = I[at.second];
    const auto oa = all[rn(all.size())];
    const ThinInstr o = f.blocks[oa.first].instrs[oa.second];
    auto any = [&] { return regs.empty() ? VReg(0) : regs[rn(regs.size())]; };
    auto place = [&] { return places.empty() || rn(4) == 0 ? int32_t(odd(r)) : places[rn(places.size())] + int32_t(rn(5)) * 8 - 16; };
    const int w = int(rn(32));
    const std::string what = f.name + " b" + std::to_string(f.blocks[at.first].id) + " i" + std::to_string(at.second) + " op" + std::to_string(int(in.op)) + " change" + std::to_string(w);
    switch (w) {
    case 0: in.src1 = rn(4) ? any() : 0; break;
    case 1: in.src2 = rn(4) ? any() : 0; break;
    case 2: in.imm.i = rn(2) ? odd(r) : in.imm.i + int64_t(rn(65)) - 32; break;
    case 3: in.meta.frame_off = place(); break;
    case 4: in.meta.field_off = rn(2) ? int32_t(odd(r)) : in.meta.field_off + int32_t(rn(49)) * 4 - 96; break;
    case 5: in.meta.width = int32_t(rn(3) ? (1 << rn(5)) : odd(r)); break;
    case 6: in.meta.len = int32_t(rn(2) ? odd(r) : in.meta.len + int64_t(rn(33)) - 8); break;
    case 7: in.meta.addend = uint32_t(rn(2) ? odd(r) : int64_t(in.meta.addend) + int64_t(rn(17)) * 8 - 64); break;
    case 8: I.erase(I.begin() + long(at.second)); break;
    case 9: I.insert(I.begin() + long(at.second), o); break;
    case 10: in.meta.type = o.meta.type; break;
    case 11: in.op = o.op; break;
    case 12: in.meta.is_unsigned ^= 1; break;
    case 13: in.meta.cmp = uint8_t(rn(6)); break;
    case 14: in.dst = any(); break;
    case 15: f.blocks[rn(f.blocks.size())].term.target = f.blocks[rn(f.blocks.size())].id; break;
    case 16: { auto& t = f.blocks[rn(f.blocks.size())].term; std::swap(t.target, t.false_target); break; }
    case 17: in.meta.base_kind = o.meta.base_kind; break;
    case 18: if (!in.args.empty()) in.args[rn(in.args.size())] = any(); break;
    case 19: if (!in.arg_frame_offs.empty()) in.arg_frame_offs[rn(in.arg_frame_offs.size())] = rn(5) ? place() : -1; break;
    case 20: {      // a number written over some place of the frame, or through a pointer
        ThinInstr c;
        c.op = ThinOp::ConstInt; c.dst = any(); c.imm.i = odd(r); c.meta.type = &type_i64(); c.meta.width = 8;
        ThinInstr s;
        s.op = rn(3) ? ThinOp::StoreFrame : ThinOp::StoreAddr;
        s.src1 = c.dst; s.src2 = s.op == ThinOp::StoreAddr ? any() : 0; s.meta.type = &type_i64(); s.meta.width = 8;
        s.meta.frame_off = s.src2 ? int32_t(rn(3)) * 8 : place();
        I.insert(I.begin() + long(at.second), s);
        I.insert(I.begin() + long(at.second), c);
        break;
    }
    case 21: {      // one place copied to another
        ThinInstr c;
        c.op = ThinOp::CopyBytes; c.meta.frame_off = place(); c.meta.field_off = place(); c.meta.len = int32_t(8 * (1 + rn(4))); c.meta.width = 8;
        I.insert(I.begin() + long(at.second), c);
        break;
    }
    case 22: in.meta = o.meta; break;
    case 23: case 24: {      // a register defined once more, in some other block and with a place of its own or none
        ThinInstr c = o;
        if (!c.dst || c.op == ThinOp::CopyBytes || is_call_op(c.op)) { c = ThinInstr{}; c.op = ThinOp::ConstInt; c.dst = any(); c.imm.i = odd(r); c.meta.type = &type_i64(); c.meta.width = 8; }
        if (rn(3)) c.dst = any();
        if (c.op != ThinOp::LoadFrame || c.src1) c.meta.frame_off = rn(3) ? place() : 0;
        auto& J = f.blocks[rn(f.blocks.size())].instrs;
        J.insert(J.begin() + long(rn(J.size() + 1)), c);
        break;
    }
    case 25: case 26: {      // what a block begins with is made at the end of every block that leads to it, in one place or in several
        std::vector<size_t> joins;
        auto leads = [&](size_t a, size_t to) { const auto& t = f.blocks[a].term; const uint32_t id = f.blocks[to].id; return (t.kind == TermKind::Jmp && t.target == id) || (t.kind == TermKind::Branch && (t.target == id || t.false_target == id)); };
        for (size_t k = 0; k < f.blocks.size(); ++k) { size_t n = 0; for (size_t a = 0; a < f.blocks.size(); ++a) n += leads(a, k); if (n > 1) joins.push_back(k); }
        if (joins.empty()) break;
        const size_t to = joins[rn(joins.size())];
        std::vector<size_t> can;
        auto& T = f.blocks[to].instrs;
        for (size_t k = 0; k < T.size(); ++k) if (T[k].dst && (T[k].op == ThinOp::ConstInt || (T[k].op == ThinOp::LoadFrame && !T[k].src1) || T[k].op == ThinOp::IndexAddr)) can.push_back(k);
        if (can.empty()) break;
        const size_t at = can[rn(can.size())];
        const ThinInstr c = T[at];
        T.erase(T.begin() + long(at));
        const bool apart = rn(3) != 0;
        for (size_t a = 0; a < f.blocks.size(); ++a) if (leads(a, to)) {
            f.blocks[a].instrs.push_back(c);
            if (apart && c.op == ThinOp::ConstInt) f.blocks[a].instrs.back().meta.frame_off = rn(4) ? place() : 0;
        }
        break;
    }
    case 27:      // two blocks change places and keep their numbers
        if (f.blocks.size() > 2) std::swap(f.blocks[1 + rn(f.blocks.size() - 1)], f.blocks[1 + rn(f.blocks.size() - 1)]);
        break;
    case 28: {      // an address is moved on by some words, up or down
        std::vector<size_t> can;
        for (size_t n = 0; n < I.size(); ++n) if (I[n].dst && (I[n].op == ThinOp::IndexAddr || I[n].op == ThinOp::FieldAddr)) can.push_back(n);
        if (can.empty()) break;
        const size_t at = can[rn(can.size())];
        ThinInstr c;
        c.op = ThinOp::Add; c.dst = c.src1 = I[at].dst; c.imm.i = (int64_t(rn(9)) - 5) * 8; c.meta.type = &type_i64(); c.meta.width = 8;
        I.insert(I.begin() + long(at) + 1, c);
        break;
    }
    case 29: in.meta.type = nullptr; break;
    case 30: in.meta.width = 0; break;
    default: { auto& t = f.blocks[rn(f.blocks.size())].term; if (rn(2)) t.ret = any(); else t.cond = any(); break; }
    }
    return what;
}

struct Module {
    std::string file;
    std::unique_ptr<WasmBuildOutput> built;
};

// What the loader does with the IR functions of a module (em_loader.cpp), without what this test never makes (natives, other modules).
bool take(const std::vector<ThinFunction>& in, std::vector<ThinFunction>& out, ThinModuleFacts& facts, const std::vector<uint8_t>& globals, int fault, std::string* err) {
    const uint64_t gsz = globals.size();
    out.assign(in.size(), {});
    for (size_t i = 0; i < in.size(); ++i) {
        std::vector<uint8_t> blob;
        if (!serialize_thin_function(in[i], blob, err)) return false;
        const uint8_t* c = blob.data();
        if (!deserialize_thin_function(c, blob.data() + blob.size(), in[i].name, in[i].slot, out[i], err)) return false;
        out[i].slot = in[i].slot;
        for (const auto& b : out[i].blocks) for (const auto& x : b.instrs)
            if (x.op == ThinOp::CallNative || x.op == ThinOp::CallIndirect || x.op == ThinOp::CallCrossModule) { *err = "a call this test does not follow"; return false; }
        if (!validate_thin_function(out[i], err, uint32_t(in.size()), 0, nullptr, false, gsz)) return false;
        if (!add_module_facts(out[i], facts, err)) return false;
    }
    // every call passes what its callee takes (em_loader's call_site_matches)
    auto same = [](const Type* a, const Type* b) { return a == b || (a && b && a->same(*b)); };
    for (const auto& f : out) for (const auto& b : f.blocks) for (const auto& x : b.instrs) {
        if (x.op != ThinOp::CallScript) continue;
        const ThinFunction* g = nullptr;
        for (const auto& h : out) if (h.slot == x.meta.slot) g = &h;
        if (!g) { *err = "no such function"; return false; }
        const bool agg = g->frame.returns_struct_by_ptr;
        const bool site_agg = x.ret_type && !x.ret_type->is_slice && !x.ret_type->is_lambda && (x.ret_type->array_len || (x.ret_type->prim == Prim::Void && !x.ret_type->struct_name.empty()));
        if (agg != site_agg || (agg && x.args.empty())) { *err = "call and callee differ"; return false; }
        if (!same(x.ret_type, g->ret_type) && !(!g->ret_type || (g->ret_type->is_void() && !x.ret_type))) { *err = "call and callee differ"; return false; }
        size_t k = agg ? 1 : 0;
        for (const auto& p : g->frame.params) {
            if (!p.ty) continue;
            if (k >= x.args.size() || k >= x.arg_types.size() || !same(x.arg_types[k], p.ty)) { *err = "call and callee differ"; return false; }
            k += p.ty->is_slice || p.ty->is_lambda ? 2 : 1;
        }
        if (k != x.args.size()) { *err = "call and callee differ"; return false; }
    }
    // the slices the globals start with (em_loader's validate_global_pair_headers)
    for (const auto& h : facts.slice_globals) {
        uint64_t w0 = 0, w1 = 0;
        if (uint64_t(h.first) + 16 > globals.size()) { *err = "slice global outside"; return false; }
        std::memcpy(&w0, &globals[size_t(h.first)], 8);
        std::memcpy(&w1, &globals[size_t(h.first) + 8], 8);
        if (w0 == 0 && w1 == 0) continue;
        if (h.second == 0 || w0 > globals.size() || w1 > (globals.size() - w0) / h.second) { *err = "a slice global starts outside"; return false; }
        for (const auto& o : facts.slice_globals) if (w1 && w0 < uint64_t(o.first) + 16 && uint64_t(o.first) < w0 + w1 * h.second) { *err = "a slice global over a slice global"; return false; }
    }
    if (fault == 2) return true;
    if (fault == 1) {      // the check sees no call
        std::vector<ThinFunction> cut;
        for (const auto& f : out) {
            std::vector<uint8_t> blob;
            std::string e;
            serialize_thin_function(f, blob, &e);
            const uint8_t* c = blob.data();
            cut.emplace_back();
            deserialize_thin_function(c, blob.data() + blob.size(), f.name, f.slot, cut.back(), &e);
            for (auto& b : cut.back().blocks) for (auto& x : b.instrs) if (x.op == ThinOp::CallScript) for (auto& t : x.arg_types) t = &type_i64();
        }
        for (const auto& f : cut) if (!verify_thin_ir_memory(f, facts, err, gsz)) return false;
        return true;
    }
    for (const auto& f : out) if (!verify_thin_ir_memory(f, facts, err, gsz)) return false;
    return true;
}

std::vector<ThinFunction> copy(const std::vector<ThinFunction>& v) {      // ThinFunction owns types by pointer: by way of its bytes
    std::vector<ThinFunction> r(v.size());
    std::string e;
    for (size_t i = 0; i < v.size(); ++i) {
        std::vector<uint8_t> blob;
        if (!serialize_thin_function(v[i], blob, &e)) throw std::runtime_error(e);
        const uint8_t* c = blob.data();
        if (!deserialize_thin_function(c, blob.data() + blob.size(), v[i].name, v[i].slot, r[i], &e)) throw std::runtime_error(e);
        r[i].slot = v[i].slot;
    }
    return r;
}

// Runs every function a few times, with registers that live in registers and with registers that live in the frame.
bool clean(const std::vector<ThinFunction>& fns, const ThinModuleFacts& facts, const std::vector<uint8_t>& globals, uint64_t seed, std::string& why) {
    for (size_t i = 0; i < fns.size(); ++i)
        for (int k = 0; k < 6; ++k) {
            Machine m(fns, facts, globals, seed * 16 + i * 6 + uint64_t(k), k % 3);
            try { m.start(fns[i]); }
            catch (const Violation& v) { why = fns[i].name + (k % 3 == 2 ? " (results read back): " : k % 3 ? " (registers in the frame): " : ": ") + v.what; return false; }
        }
    return true;
}

#ifndef _WIN32
char g_now[400];
sigjmp_buf g_late;
void on_crash(int sig) {
    char b[480];
    const int n = std::snprintf(b, sizeof b, "CRASH signal %d %s\n", sig, g_now);
    (void)!write(1, b, size_t(n));
    _exit(99);
}
bool g_interpreting = false;
void on_late(int) {      // (the loader puts back the budget checks that a change has taken out of a loop, so nothing should run that long)
    if (!g_interpreting) siglongjmp(g_late, 1);
    char b[480];
    const int n = std::snprintf(b, sizeof b, "CRASH endless in the interpreter: %s\n", g_now);
    (void)!write(1, b, size_t(n));
    _exit(99);
}
void guard(uint64_t k, const std::string& file) {
    std::snprintf(g_now, sizeof g_now, "%.300s change %llu", file.c_str(), (unsigned long long)k);
    static bool set = false;
    if (set) return;
    set = true;
    static char stack[1 << 16];      // a stack of its own: the code's may be what is broken
    stack_t st{};
    st.ss_sp = stack; st.ss_size = sizeof stack;
    sigaltstack(&st, nullptr);
    struct sigaction sa{};
    sa.sa_handler = on_crash; sa.sa_flags = SA_ONSTACK;
    for (int s : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT}) sigaction(s, &sa, nullptr);
    std::signal(SIGALRM, on_late);
}
void clock_on(int seconds) {
    const itimerval t{{0, 0}, {seconds, 0}};
    setitimer(ITIMER_REAL, &t, nullptr);
}
// The module as a file, for a host with native code or for the interpreter.
bool module_bytes(const std::vector<ThinFunction>& fns, const WasmBuildOutput& bo, bool portable, std::vector<uint8_t>& bytes, std::string& err) {
    EmModule mod;
    mod.globals = bo.globals_image;
    mod.portable_ir = portable;
    for (const auto& f : fns) {
        EmFunctionRecord rec;
        rec.name = f.name;
        rec.slot_index = uint32_t(f.slot);
        if (f.ret_type) rec.signature.ret = *f.ret_type; else rec.signature.ret.prim = Prim::Void;
        for (const auto& p : f.frame.params) if (p.ty) rec.signature.params.push_back(*p.ty);
        if (!serialize_thin_function(f, rec.ir_blob, &err)) return false;
        mod.functions.push_back(std::move(rec));
        if (f.name != "main") continue;
        if (f.frame.returns_struct_by_ptr || !mod.functions.back().signature.params.empty()) { err = "main takes or returns more than a number"; return false; }
        mod.name_table.push_back({f.name, uint32_t(f.slot)});
    }
    return write_em_bytes_v5(mod, bytes, &err);
}
struct Outcome {
    bool loaded = false, trapped = false;
    TrapReason why = TrapReason::None;
    int64_t value = 0;
    std::vector<uint8_t> globals;
    std::string err;
    bool operator==(const Outcome& o) const { return trapped == o.trapped && why == o.why && (trapped || value == o.value) && globals == o.globals; }
    std::string text() const { return trapped ? "trap " + std::to_string(int(why)) : "result " + std::to_string(value); }
};
// main on the real interpreter, by way of the loader (which also puts back the budget checks a change has taken away: every run ends).
Outcome interpret(const std::vector<uint8_t>& bytes, bool canonical) {
    Outcome o;
    EmLoadPolicy policy;
    policy.allow_unsigned_ir = true;
    LoadedPortableModule lm;
    if (!load_em_bytes_portable(bytes.data(), bytes.size(), lm, &o.err, nullptr, nullptr, nullptr, &policy)) return o;
    const ThinFunction* const entry = lm.entry_fn_by_name("main");
    if (!entry) { o.err = "no main"; return o; }
    o.loaded = true;
    CodeGenCtx ctx;
    lm.fill_interp_ctx(ctx);
    auto ectx = std::make_unique<context_t>();
    ectx->budget_remaining = 20000;
    ectx->max_call_depth = 64;
    interp_bc::g_bc_fault = canonical ? interp_bc::BF_Canonical : interp_bc::BF_None;
    g_interpreting = true;
    clock_on(10);
    o.value = interpret_thin_i64_safe(*entry, lm.dispatch, ctx, ectx.get(), nullptr, 0, &o.trapped);
    clock_on(0);
    g_interpreting = false;
    interp_bc::g_bc_fault = interp_bc::BF_None;
    o.why = o.trapped ? ectx->last_trap : TrapReason::None;
    o.globals = lm.globals;
    return o;
}
enum class Interp { Refused, Same, Address, Differs };
Interp interpret_twice(const std::vector<ThinFunction>& fns, const WasmBuildOutput& bo, uint64_t k, const std::string& file, std::string& err) {
    std::vector<uint8_t> bytes;
    if (!module_bytes(fns, bo, true, bytes, err)) return Interp::Refused;
    guard(k, file);
    const Outcome decoded = interpret(bytes, false);
    if (!decoded.loaded) { err = decoded.err; return Interp::Refused; }
    const Outcome canonical = interpret(bytes, true);
    if (decoded == canonical) return Interp::Same;
    // Some times more, each in a thread of its own behind other blocks of memory: every frame and every text lies at another address. (Several
    // times: a result that keeps only a few bits of an address is the same now and then.)
    for (size_t n = 1; n <= 12; ++n) {
        Outcome elsewhere;
        std::thread([&] {
            std::vector<std::unique_ptr<char[]>> before;
            for (size_t size = 16; size <= 4096; size *= 2) for (size_t m = 0; m < n * 3 + size % 7; ++m) before.emplace_back(new char[size + n * 16]);
            elsewhere = interpret(bytes, true);
        }).join();
        if (!(canonical == elsewhere)) return Interp::Address;
    }
    err = "decoded: " + decoded.text() + ", canonical: " + canonical.text() + (decoded.globals != canonical.globals ? ", other globals" : "");
    return Interp::Differs;
}
extern "C" void on_trap(context_t* ctx, int reason, const char* detail) {
    ctx->last_trap = static_cast<TrapReason>(reason);
    ctx->last_error = detail ? detail : "";
    if (ctx->has_checkpoint) EMBER_LONGJMP(ctx->checkpoint, 1);
    std::abort();
}
enum class Loaded { Refused, Ran, Trapped, Late };
// The whole way of a module: written, loaded, main called natively.
Loaded load_and_run(const std::vector<ThinFunction>& fns, const WasmBuildOutput& bo, uint64_t k, const std::string& file, std::string& err) {
    std::vector<uint8_t> bytes;
    if (!module_bytes(fns, bo, false, bytes, err)) return Loaded::Refused;
    EmLoadPolicy policy;
    policy.allow_unsigned_ir = true;
    policy.context_reg_guards = true;
    policy.trap_stub = reinterpret_cast<void*>(&on_trap);
    static std::unique_ptr<LoadedModule> lm;      // static, as the rest: a jump out of the code must not skip a destructor
    lm = std::make_unique<LoadedModule>();
    if (!load_em_bytes(bytes.data(), bytes.size(), *lm, &err, nullptr, nullptr, nullptr, &policy)) return Loaded::Refused;
    static void* entry;
    entry = lm->entry_by_name("main");
    if (!entry) { err = "no main"; return Loaded::Refused; }
    guard(k, file);
    static std::unique_ptr<context_t> ectx;
    ectx = std::make_unique<context_t>();
    ectx->budget_remaining = 20000;
    ectx->max_call_depth = 64;
    static Loaded result;
    result = Loaded::Ran;
    if (sigsetjmp(g_late, 1)) return Loaded::Late;
    clock_on(1);
    ectx->has_checkpoint = true;
    if (EMBER_SETJMP(ectx->checkpoint)) result = Loaded::Trapped;
    else ember_call_void(entry, ectx.get());
    ectx->has_checkpoint = false;
    clock_on(0);
    return result;
}
#else
enum class Interp { Refused, Same, Address, Differs };
Interp interpret_twice(const std::vector<ThinFunction>&, const WasmBuildOutput&, uint64_t, const std::string&, std::string&) { return Interp::Refused; }
enum class Loaded { Refused, Ran, Trapped, Late };
Loaded load_and_run(const std::vector<ThinFunction>&, const WasmBuildOutput&, uint64_t, const std::string&, std::string&) { return Loaded::Refused; }
#endif

} // namespace

int main(int argc, char** argv) {
    std::vector<std::string> files;
    uint64_t first = 1, count = 2000;
    double minutes = 0;
    int fault = 0;
    bool skip = false, interp = false, load = false;
    std::setvbuf(stdout, nullptr, _IOLBF, 0);      // what was found stays readable when the run is ended from outside
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto num = [&] { return i + 1 < argc ? std::atof(argv[++i]) : 0; };
        auto whole = [&] { return i + 1 < argc ? uint64_t(std::strtoull(argv[++i], nullptr, 10)) : 0; };
        if (a == "--first") first = whole();
        else if (a == "--count") count = whole();
        else if (a == "--minutes") minutes = num();
        else if (a == "--skip") skip = true;
        else if (a == "--interp") interp = true;
        else if (a == "--load") load = true;
        else if (a == "--fault") fault = int(num());
        else if (a == "--one") { first = whole(); count = 1; }
        else if (std::filesystem::is_directory(a)) {
            const size_t n = files.size();
            for (const auto& f : std::filesystem::directory_iterator(a)) {
                const std::string name = f.path().filename().string();
                if (f.path().extension() == ".ember" && (name.rfind("valid", 0) == 0 || a.find("em_memory") != std::string::npos)) files.push_back(f.path().string());
            }
            std::sort(files.begin() + long(n), files.end());
        } else files.push_back(a);
    }
    std::unordered_map<std::string, NativeSig> natives;
    ext_math::register_natives(natives);
    std::vector<Module> mods;
    // every program as it is lowered and once more behind the passes, which hand registers from one block to the next
    for (const auto& f : files) for (const char* passes : {"none", "default"}) {
        if (*passes == 'd' && (mods.empty() || mods.back().file != f)) continue;      // left out as it is
        WasmBuildInput bi;
        std::ifstream in(f, std::ios::binary);
        std::stringstream ss;
        ss << in.rdbuf();
        bi.source = ss.str(); bi.path = f; bi.passes = passes; bi.allow_imports = false; bi.natives = &natives;
        Module m;
        m.file = f + (*passes == 'd' ? " (passes)" : "");
        m.built = std::make_unique<WasmBuildOutput>();
        build_wasm_module(bi, *m.built);
        if (!m.built->error.empty()) { if (skip) continue; std::printf("em_memory_fuzz: %s: %s\n", f.c_str(), m.built->error.c_str()); return 2; }
        size_t size = 0;      // a large program is slow to change and run: many small ones find more
        for (const auto& t : m.built->thfs) { for (const auto& b : t.blocks) size += b.instrs.size(); size += size_t(t.frame.frame_size) / 32; }
        if (skip && size > 1500) continue;
        std::vector<ThinFunction> out;
        ThinModuleFacts facts;
        std::string err, why;
        if (!take(m.built->thfs, out, facts, m.built->globals_image, 0, &err)) { if (count == 0) std::printf("left out: %s: %s\n", m.file.c_str(), err.c_str()); if (skip || *passes == 'd') continue; std::printf("em_memory_fuzz: %s is refused unchanged: %s\n", f.c_str(), err.c_str()); return 2; }
        if (!clean(out, facts, m.built->globals_image, 1, why)) { std::printf("em_memory_fuzz: %s, unchanged: %s\n", f.c_str(), why.c_str()); return 2; }
        mods.push_back(std::move(m));
    }
    if (mods.empty()) { std::printf("usage: em_memory_fuzz FILE|DIR... [--skip] [--interp] [--load] [--first N] [--count N | --minutes M] [--fault N] [--one N]\n"); return 2; }
    std::printf("em_memory_fuzz: %zu modules of %zu programs\n", mods.size(), files.size());

    const auto t0 = std::chrono::steady_clock::now();
    uint64_t accepted = 0, refused = 0, found = 0, k = first, native[4] = {}, decoded[4] = {};
    std::map<std::string, uint64_t> why_not;      // what the loader said to modules this test lets through
    for (;; ++k) {
        if (minutes > 0 ? std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() > minutes * 60 : k >= first + count) break;
        Rng r(k * 7919 + 13);
        const Module& m = mods[r() % mods.size()];
        std::vector<ThinFunction> fns = copy(m.built->thfs), out;
        std::string what, err, why;
        for (uint64_t n = 1 + (r() % 3 == 0) + (r() % 8 == 0); n > 0; --n) what += change(fns[r() % fns.size()], r) + "; ";
        ThinModuleFacts facts;
        if (!take(fns, out, facts, m.built->globals_image, fault, &err)) { ++refused; if (count == 1) std::printf("refused: %s (%s)\n", err.c_str(), what.c_str()); continue; }
        ++accepted;
        if (count == 1) {
            std::printf("accepted: %s\n", what.c_str());
            for (const auto& f : out) if (what.find(f.name + " b") != std::string::npos) std::printf("%s\n", dump(f).c_str());
            std::fflush(stdout);
        }
        if (clean(out, facts, m.built->globals_image, k, why)) {
            if (interp) {
                const Interp w = interpret_twice(out, *m.built, k, m.file, err);
                ++decoded[int(w)];
                if (w == Interp::Refused) ++why_not[err.substr(0, err.find_first_of("(\"", 20))];
                if (count == 1) std::printf("interpreted: %s\n", w == Interp::Same ? "the same both ways" : w == Interp::Address ? "changes with the addresses" : err.c_str());
                if (w == Interp::Differs) {
                    ++found;
                    std::printf("DIFFERS %s change %llu (%s)\n   %s\n", m.file.c_str(), (unsigned long long)k, what.c_str(), err.c_str());
                    if (found >= 20) break;
                }
            }
            if (load) {
                const Loaded l = load_and_run(out, *m.built, k, m.file, err);
                ++native[int(l)];
                if (l == Loaded::Refused) ++why_not[err.substr(0, err.find_first_of("(\"", 20))];
                if (count == 1) std::printf("loaded: %s\n", l == Loaded::Refused ? err.c_str() : l == Loaded::Ran ? "ran to its end" : l == Loaded::Trapped ? "trapped" : "stopped after a second");
            }
            continue;
        }
        ++found;
        std::printf("VIOLATION %s change %llu (%s)\n   %s\n", m.file.c_str(), (unsigned long long)k, what.c_str(), why.c_str());
        std::fflush(stdout);
        if (found >= 20) break;
    }
    std::printf("em_memory_fuzz: %llu changed modules, %llu accepted, %llu refused, %llu violations or differences\n", (unsigned long long)(accepted + refused),
                (unsigned long long)accepted, (unsigned long long)refused, (unsigned long long)found);
    if (interp) std::printf("em_memory_fuzz: interpreted: %llu the same both ways, %llu that change with the addresses; %llu refused by the loader\n",
                            (unsigned long long)decoded[1], (unsigned long long)decoded[2], (unsigned long long)decoded[0]);
    if (load) std::printf("em_memory_fuzz: loaded and run natively: %llu to the end, %llu trapped, %llu stopped after a second; %llu refused by the loader\n",
                          (unsigned long long)native[1], (unsigned long long)native[2], (unsigned long long)native[3], (unsigned long long)native[0]);
    for (const auto& w : why_not) std::printf("   %llu x %s\n", (unsigned long long)w.second, w.first.c_str());
    return found ? 1 : accepted ? 0 : 2;
}
