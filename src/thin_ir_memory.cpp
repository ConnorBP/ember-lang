// The memory check of loaded IR: a forward dataflow over the blocks of one function. thin_ir_memory.hpp has the contract.
//
// What is known of a value (Val) and of the eight bytes at a frame offset: that it is a constant, an address inside the frame or the
// globals, the first or second word of a slice, an address inside one element of a slice, the place for the result, or nothing
// ("Any"). A value nobody defined on some path is Any. Only what is proven may be dereferenced.
//
// Two kinds of number tie values together. `vn` names a plain value: two places with the same vn hold the same eight bytes. `sid`
// names a slice: a pointer and a length with the same sid belong together. Both are given out per instruction (and, where two slices
// meet at the head of a block, per block and place), so a loop would give two different values the same number: at the head of a block
// that may have run before, whoever still holds one of its numbers loses it (Fn::forget).
//
// Comparisons are facts about those numbers (`a <u b`), never about registers or slots, so a register or slot that is written anew
// cannot keep a comparison that was made of its old content. A fact holds at the head of a block when it holds at the end of
// every block that leads there.
//
// What a slice leaves to somebody else is proven where it is handed over: an argument, a result, a global, a field. In return every
// function may take its own parameters for good. What is read back out of memory that others can write (the elements of a slice of
// slices, a global that is not used as a slice) is Any.
//
// The code generators decide while they write the code where a register lives: in the place of the definition written last. So a
// register with several definitions is handed from one block to the next only if all of them have one place and one width
// (Fn::split_), and it is either always one word or always the first of two.
//
// The interpreter's decoder (the head of thin_interp_bc.hpp) takes some things for granted that the lowering always does. Of loaded code
// they are asked here:
//   * the number of a block is its place in the function (Fn::prepare): native code jumps by the number, the interpreter by the place;
//   * an address in the frame only goes up from where it was taken (may_touch, add): below it the decoder keeps words in registers;
//   * a number is loaded or stored behind an address with a width of 1, 2, 4 or 8, and an index has a step of at least 1;
//   * a cast names its type;
//   * a result is not read after another instruction has written over its place (native code keeps the value, the interpreter may not);
//   * the second word of a slice that is passed is the register behind the first one, or that one is as good (call).
#include "thin_ir_memory.hpp"

#include "ast.hpp"
#include "context.hpp"
#include "thin_effects.hpp"
#include "thin_ir_ser.hpp"

#include <algorithm>
#include <deque>
#include <set>
#include <unordered_map>
#include <vector>

namespace ember {
namespace {

// Offsets, lengths and products stay far below 2^63: a constant beyond this is no address arithmetic.
constexpr int64_t kFar = int64_t(1) << 40;
bool near(int64_t v) { return v > -kFar && v < kFar; }

enum class Kind : uint8_t {
    Any,
    Const,      // lo
    Frame,      // the frame base plus [lo, hi]
    Global,     // the globals block plus [lo, hi]
    SlicePtr,   // the first word of slice `sid`
    SliceLen,   // the second word of slice `sid`
    Elem,       // an address with `esz` bytes of a slice's element behind it
    Ret,        // the place for the result, plus lo; `esz` bytes of it remain
    Scaled,     // a * lo, for the offset of a part of a slice
    PlusOne,    // a + 1, for a check against a limit that is allowed itself
    SubPtr,     // the first word of slice `sid` moved by `a` elements, a <=u its length
    SubLen,     // b - a, a <=u b
    Cond,       // the outcome of comparing a with b (pred, is_unsigned), or its opposite
};

// Who owns the memory behind a slice, from the longest life to the shortest.
enum class Life : uint8_t { Module, Host, Param, Local };

// What a comparison can be about.
struct Term {
    enum class K : uint8_t { None, Const, Value, Length } k = K::None;
    int64_t v = 0;      // the constant, the vn or the sid
    bool operator==(const Term& o) const { return k == o.k && v == o.v; }
    bool operator!=(const Term& o) const { return !(*this == o); }
    explicit operator bool() const { return k != K::None; }
};

struct Val {
    Kind kind = Kind::Any;
    Life life = Life::Module;
    bool read_only = false;
    bool nonneg = false;      // as a signed number
    bool is_unsigned = false; // Cond
    bool opposite = false;    // Cond
    bool nonneg_b = false;    // Cond: b is not negative
    bool lost = false;        // Any: a result whose place another instruction has written over since; it may not be read any more
    bool paired = false;      // SlicePtr in a register that was defined together with the next one, as two words
    uint8_t cut = 0;          // Any: the number is known to fit this type (cut_code), 0: only 64 bits
    uint8_t pred = 0;         // Cond
    int64_t lo = 0, hi = 0;
    int64_t len = -1;         // SlicePtr: a length it has at least
    uint64_t esz = 0;
    uint32_t vn = 0, sid = 0;
    Term a, b;
    bool operator==(const Val& o) const {
        return kind == o.kind && life == o.life && read_only == o.read_only && nonneg == o.nonneg && is_unsigned == o.is_unsigned &&
               opposite == o.opposite && nonneg_b == o.nonneg_b && lost == o.lost && paired == o.paired && cut == o.cut && pred == o.pred && lo == o.lo && hi == o.hi && len == o.len && esz == o.esz && vn == o.vn &&
               sid == o.sid && a == o.a && b == o.b;
    }
    bool operator!=(const Val& o) const { return !(*this == o); }
    static Val constant(int64_t v) { Val x; x.kind = Kind::Const; x.lo = x.hi = v; x.nonneg = v >= 0; return x; }
    static Val place(Kind k, int64_t lo, int64_t hi) { Val x; x.kind = k; x.lo = lo; x.hi = hi; return x; }
};

struct Fact {
    enum class R : uint8_t { LtU, LeU, LtS } r;
    Term a, b;
    bool operator==(const Fact& o) const { return r == o.r && a == o.a && b == o.b; }
};

// Inside a block `regs` has a place for every register; what one block hands to the next has only Fn::crossing_ of them.
struct State {
    bool reached = false;
    std::vector<Val> regs;
    std::map<int32_t, Val> slots;      // eight bytes at a frame offset; absent: Any
    std::vector<Fact> facts;
    uint64_t ret_written = 0;          // which slice fields of the result are written (bit = index in Fn::ret_slices)
};

constexpr size_t kMaxFacts = 96;
constexpr size_t kMaxSlots = 32768;
constexpr uint64_t kMaxCells = 1 << 20;     // ways between blocks times registers that cross them
constexpr uint32_t kMaxRegs = 65536;
constexpr int kFuel = 2000;                 // steps along the facts for one question
constexpr uint64_t kMaxWork = 200000000;    // values looked at while the states are worked out

bool is_call(ThinOp op) {
    return op == ThinOp::CallNative || op == ThinOp::CallScript || op == ThinOp::CallIndirect || op == ThinOp::CallCrossModule;
}
bool is_pair(const Type* t) { return t && (t->is_slice || t->is_lambda); }
bool is_struct(const Type* t) {
    return t && t->prim == Prim::Void && !t->struct_name.empty() && !t->is_fn_handle && !t->is_slice && !t->is_lambda && t->array_len == 0;
}
bool is_aggregate(const Type* t) { return t && !is_pair(t) && (t->array_len > 0 || is_struct(t)); }

// Does it make two registers? A literal always does, also when it is made into a `string` at once and has that type.
bool makes_two(const ThinInstr& in) {
    if (in.dst == 0 || in.op == ThinOp::CopyBytes || in.op == ThinOp::IndexAddr || in.op == ThinOp::FieldAddr) return false;
    return in.op == ThinOp::MakeSlice || in.op == ThinOp::ConstStringRef || in.op == ThinOp::StringDecrypt || is_pair(is_call(in.op) ? in.ret_type : in.meta.type);
}
// Where an instruction leaves its result in the frame. A literal leaves its slice there, a catch the thrown value.
bool value_home(const ThinInstr& in, int64_t* lo, int64_t* hi) {
    const bool literal = in.op == ThinOp::StringDecrypt || in.op == ThinOp::ConstStringRef;
    if ((literal || in.op == ThinOp::CatchEntry) && in.dst != 0 && in.meta.frame_off != 0) {
        *lo = in.meta.frame_off;
        *hi = *lo + (literal ? 16 : 8);
        return true;
    }
    return thin_value_home(in, lo, hi);
}

// The width and sign a plain number of type `t` is cut to when it is written to a register or a slot: 0 bits = not at all.
struct Cut { int bits = 0; bool is_signed = false; };
Cut cut_of(const Type* t) {
    if (!t || is_pair(t) || is_aggregate(t) || t->is_fn_handle || !t->struct_name.empty()) return {};
    switch (t->prim) {
    case Prim::Bool: case Prim::U8: return {8, false};
    case Prim::I8:  return {8, true};
    case Prim::U16: return {16, false};
    case Prim::I16: return {16, true};
    case Prim::U32: return {32, false};
    case Prim::I32: return {32, true};
    case Prim::F32: case Prim::F64: return {64, false};   // not a number the check follows
    default: return {};
    }
}
uint8_t cut_code(const Cut& c) { return uint8_t(c.bits == 64 ? 0 : c.bits | (c.is_signed ? 1 : 0)); }
int64_t cut_number(int64_t v, const Cut& c) {
    if (c.bits == 0 || c.bits == 64) return v;
    const uint64_t mask = (uint64_t(1) << c.bits) - 1;
    uint64_t x = uint64_t(v) & mask;
    if (c.is_signed && (x >> (c.bits - 1))) x |= ~mask;
    return int64_t(x);
}
Val cut(const Val& v, const Type* t) {
    const Cut c = cut_of(t);
    if (c.bits == 0) return v;
    if (c.bits == 64) return {};
    if (v.kind == Kind::Const) return Val::constant(cut_number(v.lo, c));
    if (v.kind == Kind::Any && v.cut == cut_code(c)) return v;
    Val r;
    r.cut = cut_code(c);
    r.nonneg = !c.is_signed;      // zero extended
    return r;
}

class Fn {
public:
    Fn(const ThinFunction& f, const ThinModuleFacts& facts, uint64_t global_size, bool save_slot_rules)
        : f_(f), mod_(facts), global_size_(global_size), save_rules_(save_slot_rules) {}
    bool run(std::string* err);

private:
    const ThinFunction& f_;
    const ThinModuleFacts& mod_;
    const uint64_t global_size_;
    const bool save_rules_;

    std::string why_;                  // the first refusal
    bool check_ = false;               // the last walk: refuse what is not proven (before it only the states are worked out)
    uint32_t regs_n_ = 1;
    std::unordered_map<std::string, const ThinStructLayout*> layouts_;
    std::unordered_map<uint32_t, size_t> index_;            // block id -> index
    std::vector<std::vector<size_t>> succs_;
    std::vector<uint8_t> in_cycle_, catches_;
    std::set<VReg> split_;                                  // registers whose definitions do not all leave the value in one place
    std::set<VReg> heads_;                                  // registers that hold the first word of two
    bool displaced_ = false;                                // a block whose number is not its place
    bool mixed_ = false;                                    // one of them is a single word here and the first of two there
    std::vector<VReg> crossing_;                            // the registers a block may read from another one, in order
    std::vector<uint32_t> visits_;                          // how often a block's head was joined
    bool tired_ = false;
    mutable int fuel_ = 0;
    std::vector<uint32_t> first_id_;                        // the numbers of a block's instructions start here, eight for each
    uint32_t next_id_ = 1;
    std::map<std::pair<size_t, int64_t>, uint32_t> met_;    // (block, place) -> the sid of slices that meet there
    struct Home { int64_t lo, hi; VReg v; bool written; };   // written: by the instruction that makes it (else: the variable it was read from)
    std::vector<Home> homes_;                               // where registers live in the frame, by lo
    std::vector<std::pair<int64_t, int64_t>> lent_;         // frame ranges somebody may write through a slice
    bool lent_more_ = false;
    std::vector<std::pair<int64_t, const Type*>> ret_slices_;   // the slice fields of a result that is returned in place
    State entry_;

    bool no(const std::string& msg) { if (check_ && why_.empty()) why_ = msg; return !check_; }

    // ---- types ----
    uint64_t size_of(const Type* t, int depth = 0) const {
        if (!t || depth > 32) return 0;
        if (is_pair(t)) return 16;
        if (t->array_len > 0) {
            const uint64_t e = size_of(t->elem.get(), depth + 1);
            return e > uint64_t(kFar) / t->array_len ? 0 : e * t->array_len;
        }
        if (is_struct(t)) { auto it = layouts_.find(t->struct_name); return it != layouts_.end() && it->second->size > 0 ? uint64_t(it->second->size) : 0; }
        switch (t->prim) {
        case Prim::Bool: case Prim::I8: case Prim::U8: return 1;
        case Prim::I16: case Prim::U16: return 2;
        case Prim::I32: case Prim::U32: case Prim::F32: return 4;
        case Prim::I64: case Prim::U64: case Prim::F64: return 8;
        default: return 0;
        }
    }
    bool empty_struct(const Type* t) const { return is_struct(t) && size_of(t) == 0 && layouts_.count(t->struct_name) != 0; }
    // The slices (and lambdas) inside a value of type `t` at `at`. False: too many, or a type that is not known.
    bool pairs_in(const Type* t, int64_t at, std::vector<std::pair<int64_t, const Type*>>& out, int depth = 0) const {
        if (!t) return true;
        if (depth > 16 || out.size() > 64) return false;
        if (is_pair(t)) { out.push_back({at, t}); return true; }
        if (t->array_len > 0) {
            const uint64_t e = size_of(t->elem.get());
            std::vector<std::pair<int64_t, const Type*>> one;
            if (!pairs_in(t->elem.get(), 0, one, depth + 1)) return false;
            if (one.empty()) return true;
            if (e == 0 || uint64_t(t->array_len) * one.size() > 64) return false;
            for (uint32_t k = 0; k < t->array_len; ++k)
                for (const auto& p : one) out.push_back({at + int64_t(k * e) + p.first, p.second});
            return true;
        }
        if (is_struct(t)) {
            auto it = layouts_.find(t->struct_name);
            if (it == layouts_.end()) return false;
            for (const auto& fl : it->second->fields) if (!pairs_in(fl.ty, at + fl.offset, out, depth + 1)) return false;
        }
        return out.size() <= 64;
    }

    // ---- ranges ----
    bool frame_ok(int64_t lo, int64_t hi) const {
        if (lo < -int64_t(f_.frame.frame_size) || hi > 0 || hi < lo) return false;
        const int64_t save = f_.frame.rbx_save_offset;
        return !(save_rules_ && lo < save + 8 && save < hi);
    }
    bool global_ok(int64_t lo, int64_t hi) const {
        return lo >= 0 && hi >= lo && (global_size_ == IR_GLOBALS_UNCHECKED || uint64_t(hi) <= global_size_);
    }
    bool over_slice_global(int64_t lo, int64_t hi) const {
        auto it = mod_.slice_globals.lower_bound(lo - 15);
        return it != mod_.slice_globals.end() && it->first < hi;
    }
    void lend(int64_t lo, int64_t hi) {
        if (hi <= lo) return;
        for (const auto& r : lent_) if (r.first <= lo && hi <= r.second) return;
        lent_.push_back({lo, hi});
        lent_more_ = true;
    }

    // ---- numbers ----
    uint32_t id(size_t b, size_t i, int k = 0) const { return first_id_[b] + uint32_t(i) * 8 + uint32_t(k); }
    static Term term(const Val& v) {
        if (v.kind == Kind::Const) return {Term::K::Const, v.lo};
        if (v.kind == Kind::SliceLen) return {Term::K::Length, v.sid};
        if (v.vn) return {Term::K::Value, v.vn};
        return {};
    }
    // Does it hang on one of the numbers [n, end)?
    static bool names(const Term& t, uint32_t n, uint32_t end) { return t.k >= Term::K::Value && t.v >= int64_t(n) && t.v < int64_t(end); }
    static bool names(const Val& v, uint32_t n, uint32_t end) {
        return (v.vn >= n && v.vn < end) || (v.sid >= n && v.sid < end) || names(v.a, n, end) || names(v.b, n, end);
    }
    static void forget_facts(State& s, uint32_t n, uint32_t end) {
        s.facts.erase(std::remove_if(s.facts.begin(), s.facts.end(), [&](const Fact& x) { return names(x.a, n, end) || names(x.b, n, end); }), s.facts.end());
    }
    // At the head of a block that may have run before: its numbers are about to be given to new values.
    void forget(State& s, size_t b) const {
        const uint32_t n = first_id_[b], end = n + uint32_t(f_.blocks[b].instrs.size()) * 8;
        auto rest = [](const Val& v) { Val r; if (v.kind == Kind::Any) { r = v; r.vn = 0; } return r; };
        for (Val& v : s.regs) if (names(v, n, end)) v = rest(v);
        for (auto it = s.slots.begin(); it != s.slots.end();) {
            if (names(it->second, n, end)) it->second = rest(it->second);
            it = it->second == Val{} ? s.slots.erase(it) : std::next(it);
        }
        forget_facts(s, n, end);
    }

    // ---- facts ----
    void learn(State& s, Fact::R r, const Term& a, const Term& b) const {
        if (!a || !b || a == b) return;
        const Fact x{r, a, b};
        if (std::find(s.facts.begin(), s.facts.end(), x) != s.facts.end()) return;
        if (s.facts.size() >= kMaxFacts) s.facts.erase(s.facts.begin());
        s.facts.push_back(x);
    }
    // Is a <u b (strict) or a <=u b, by the facts in up to six steps?
    bool below(const State& s, const Term& a, const Term& b, bool strict) const {
        fuel_ = kFuel;
        if (below(s, a, b, strict, 0)) return true;
        if (b.k != Term::K::Const) return false;
        const int64_t c = limit(s, a);      // a <u c
        return c >= 0 && (strict ? c <= b.v : c - 1 <= b.v);
    }
    bool below(const State& s, const Term& a, const Term& b, bool strict, int depth) const {
        if (!a || !b || depth > 6 || --fuel_ < 0) return false;
        if (a == b) return !strict;
        if (a.k == Term::K::Const && b.k == Term::K::Const) return a.v >= 0 && b.v >= 0 && (strict ? a.v < b.v : a.v <= b.v);
        for (const Fact& x : s.facts) {
            if (x.r == Fact::R::LtS) continue;
            const bool from = x.a == a || (a.k == Term::K::Const && x.a.k == Term::K::Const && a.v >= 0 && a.v <= x.a.v);
            if (from && below(s, x.b, b, strict && x.r != Fact::R::LtU, depth + 1)) return true;
        }
        return false;
    }
    // The least constant c with a <u c that the facts give, or -1.
    int64_t limit(const State& s, const Term& a) const { fuel_ = kFuel; return limit(s, a, 0); }
    int64_t limit(const State& s, const Term& a, int depth) const {
        if (!a || depth > 6 || --fuel_ < 0) return -1;
        if (a.k == Term::K::Const) return a.v >= 0 && near(a.v) ? a.v + 1 : -1;
        int64_t best = -1;
        for (const Fact& x : s.facts) {
            if (x.r == Fact::R::LtS || x.a != a) continue;
            int64_t c = limit(s, x.b, depth + 1);      // x.b <u c
            if (c < 0) continue;
            if (x.r == Fact::R::LtU) c = c > 0 ? c - 1 : 0;
            if (best < 0 || c < best) best = c;
        }
        return best;
    }

    // ---- places ----
    static Val slot(const State& s, int64_t at) { auto it = s.slots.find(int32_t(at)); return it == s.slots.end() ? Val{} : it->second; }
    Val reg(const State& s, VReg v) const { return v && v < s.regs.size() ? s.regs[v] : Val{}; }
    void set_reg(State& s, VReg v, const Val& x) const { if (v && v < s.regs.size()) s.regs[v] = x; }
    void clear_slots(State& s, int64_t lo, int64_t hi) const {
        if (hi <= lo) return;
        for (auto it = s.slots.lower_bound(int32_t(std::max<int64_t>(lo - 7, INT32_MIN))); it != s.slots.end() && it->first < hi;) it = s.slots.erase(it);
    }
    void set_slot(State& s, int64_t at, const Val& x) {
        clear_slots(s, at, at + 8);
        if (x == Val{}) return;
        if (s.slots.size() >= kMaxSlots) { why_ = "too many frame slots to follow"; check_ = true; return; }
        s.slots[int32_t(at)] = x;
    }
    // Bytes written through a pointer: the slots there, and every register that lives there.
    void clobber(State& s, int64_t lo, int64_t hi) const { overwrite(s, lo, hi, 0, false, false); }
    // Bytes an instruction names as its target, for the value of `self` (and the register behind it, if it makes two words). A register read from a variable keeps its
    // value when the variable is written (every back end sees to that). One that was written to a place of its own may be read back
    // from there, by the interpreter at least.
    void name(State& s, int64_t lo, int64_t hi, VReg self = 0, bool two = false) const { overwrite(s, lo, hi, self, two, true); }
    void overwrite(State& s, int64_t lo, int64_t hi, VReg self, bool two, bool named) const {
        if (hi <= lo) return;
        clear_slots(s, lo, hi);
        for (auto it = std::lower_bound(homes_.begin(), homes_.end(), lo - 15, [](const Home& h, int64_t v) { return h.lo < v; });
             it != homes_.end() && it->lo < hi; ++it)
            if (lo < it->hi && !(named && (!it->written || it->v == self || (two && it->v == self + 1)))) {
                Val gone;
                gone.lost = named;
                set_reg(s, it->v, gone);
            }
    }
    // Somebody who holds a slice of the frame may have written it.
    void clobber_lent(State& s) const { for (const auto& r : lent_) clobber(s, r.first, r.second); }

    // ---- slices ----
    struct Pair { Val ptr, len; bool ok = false; };
    // Two words as a slice of `t`: is the memory for `len` elements behind `ptr` proven? n: the number the slice gets if it is a
    // new one (a part of another, or made of an address and a constant).
    Pair prove(State& s, const Val& p, const Val& n, const Type* t, uint32_t sid) {
        // the second word of a lambda is the address of what it captured: not followed
        return t && t->is_slice ? prove(s, p, n, size_of(t->elem.get()), sid) : Pair{};
    }
    Pair prove(State& s, const Val& p, const Val& n, uint64_t esz, uint32_t sid) {
        Pair r;
        if (esz == 0) return r;
        const Term nt = term(n);
        // a number of elements small enough that its bytes can be counted
        const bool few = n.kind == Kind::Const && n.lo > 0 && n.lo <= INT32_MAX && esz <= uint64_t(INT32_MAX);
        Val ptr;
        ptr.kind = Kind::SlicePtr; ptr.sid = sid; ptr.esz = esz; ptr.read_only = p.read_only; ptr.life = p.life;
        if (n.kind == Kind::Const && n.lo == 0) {         // nothing can be reached through it
            ptr.len = 0; ptr.life = Life::Module;
        } else if (p.kind == Kind::SlicePtr) {
            if (esz > p.esz) return r;
            const Term all{Term::K::Length, p.sid};
            if ((n.kind == Kind::SliceLen && n.sid == p.sid) || (n.kind == Kind::Const && n.lo >= 0 && n.lo <= p.len)) {
                r.ptr = p; r.len = n; r.ok = true;
                if (esz < p.esz) r.ptr.esz = esz;
                if (n.kind == Kind::Const && n.lo != p.len) { r.ptr.sid = sid; r.ptr.len = n.lo; }
                return r;
            }
            const bool part = below(s, nt, all, false) || (p.len >= 0 && below(s, nt, {Term::K::Const, p.len}, false)) ||
                              (n.kind == Kind::SubLen && n.a == Term{Term::K::Const, 0} &&
                               (below(s, n.b, all, false) || (p.len >= 0 && below(s, n.b, {Term::K::Const, p.len}, false))));
            if (!part) return r;
        } else if (p.kind == Kind::SubPtr) {
            if (esz > p.esz) return r;
            const Term all = p.len >= 0 ? Term{Term::K::Const, p.len} : Term{Term::K::Length, p.sid};
            const bool a_const = p.a.k == Term::K::Const;
            const bool part = (n.kind == Kind::SubLen && n.a == p.a && below(s, n.b, all, false)) ||
                              (n.kind == Kind::Const && n.lo >= 0 && a_const && p.len >= 0 && n.lo <= p.len && p.a.v <= p.len - n.lo);
            if (!part) return r;
        } else if (p.kind == Kind::Frame && few) {
            const int64_t hi = p.hi + n.lo * int64_t(esz);      // wherever in [lo, hi] it begins
            if (!near(hi) || !frame_ok(p.lo, hi)) return r;
            lend(p.lo, hi);
            ptr.life = Life::Local;
        } else if (p.kind == Kind::Global && few) {
            const int64_t hi = p.hi + n.lo * int64_t(esz);
            if (!near(hi) || !global_ok(p.lo, hi) || over_slice_global(p.lo, hi)) return r;
            ptr.life = Life::Module;
        } else if (p.kind == Kind::Elem && few) {
            if (uint64_t(n.lo) * esz > p.esz) return r;
        } else {
            return r;
        }
        if (n.kind == Kind::Const) ptr.len = n.lo;
        r.ptr = ptr;
        r.len = n.kind == Kind::Const ? n : Val{};
        if (n.kind != Kind::Const) { r.len.kind = Kind::SliceLen; r.len.sid = sid; r.len.nonneg = true; }
        r.ok = true;
        return r;
    }
    // A slice operand in registers. The code generators read the second word behind the first one's home when it is the next
    // register, so the two must have been defined together.
    Pair prove_regs(State& s, VReg v, VReg second, const Type* t, uint32_t sid) {
        const Val p = reg(s, v);
        // (two words that were not made as one: some read the registers, some the sixteen bytes where the first one lies)
        if (v != 0 && !heads_.count(v)) { no("a slice in registers that were not made as one"); return {}; }
        return second == v + 1 && !p.paired ? Pair{} : prove(s, p, reg(s, second), t, sid);
    }
    // The second register of a slice gets a value of its own. The lowering only ever loads the same length once more. Another value would
    // be the slice's length for some (the decoder of the interpreter takes the register) and not for others (native code and the canonical
    // handlers take the word that came with the first one), so it is refused.
    // (Every result of one word comes through here.)
    void one_word(State& s, VReg d, const Val& v) {
        if (d == 0) return;
        if (!heads_.count(d - 1)) { set_reg(s, d, v); return; }
        const bool known = reg(s, d - 1).paired;
        const Val was = reg(s, d);
        const bool same = known && v.kind == was.kind && ((v.kind == Kind::SliceLen && v.sid == was.sid) || (v.kind == Kind::Const && v.lo == was.lo) || (v.vn != 0 && v.vn == was.vn));
        if (!same) no("the second register of a slice gets another value");
        set_reg(s, d, v);
    }
    // Two words that were stored one after the other and make a part of a slice: from now on a slice of its own.
    void join_words(State& s, int64_t at, uint32_t sid) {
        const Val p = slot(s, at), n = slot(s, at + 8);
        if ((p.kind != Kind::SubPtr && p.kind != Kind::SlicePtr) || n == Val{} || pair_known(p, n)) return;
        const Pair q = prove(s, p, n, p.esz, sid);
        if (q.ok) set_slots(s, at, q);
    }
    // A slice nothing more is known of than that it is good.
    Pair given(uint32_t sid, const Type* t, Life life) const {
        Pair r;
        if (!t->is_slice) return r;
        r.ptr.kind = Kind::SlicePtr; r.ptr.sid = sid; r.ptr.esz = size_of(t->elem.get()); r.ptr.life = life;
        r.len.kind = Kind::SliceLen; r.len.sid = sid; r.len.nonneg = true;
        r.ok = true;
        return r;
    }
    void set_slots(State& s, int64_t at, const Pair& p) {
        Val first = p.ok ? p.ptr : Val{};
        first.paired = false;
        set_slot(s, at, first);
        set_slot(s, at + 8, p.ok ? p.len : Val{});
    }

    // ---- accesses ----
    bool may_touch(State& s, const Val& p, int64_t disp, int64_t span, bool write, const Type* as, const char* who) {
        const std::string w = who;
        if (!near(disp) || !near(span)) return no(w + " displacement overflow");
        switch (p.kind) {
        case Kind::Frame:
            if (disp < 0) return no(w + " goes below the place its address was taken from");
            if (!frame_ok(p.lo + disp, p.hi + disp + span))
                return no(w + " frame access [" + std::to_string(p.lo + disp) + ", " + std::to_string(p.hi + disp + span) + ") outside frame [-" +
                          std::to_string(f_.frame.frame_size) + ", 0) or overlaps saved register slot (RV10)");
            return true;
        case Kind::Global:
            if (!global_ok(p.lo + disp, p.hi + disp + span)) return no(w + " global access outside globals block");
            if (write && over_slice_global(p.lo + disp, p.hi + disp + span)) return no(w + " writes over a global that is used as a slice");
            return true;
        case Kind::Elem:
            if (write && p.read_only) return no(w + " writes through read-only slice element");
            if (disp < 0 || uint64_t(disp + span) > p.esz) return no(w + " displacement exceeds slice element size");
            return true;
        case Kind::Ret: {
            if (disp < 0 || uint64_t(disp + span) > p.esz) return no(w + " displacement exceeds struct return size");
            if (!write) return true;
            const int64_t lo = p.lo + disp, hi = lo + span;
            for (size_t k = 0; k < ret_slices_.size(); ++k) {
                const int64_t at = ret_slices_[k].first;
                if (lo >= at + 16 || at >= hi) continue;
                // a slice field of the result: only a whole proven slice of its type, one field at a time
                if (as && is_pair(as) && lo == at && size_of(as->elem.get()) >= size_of(ret_slices_[k].second->elem.get())) s.ret_written |= uint64_t(1) << k;
                else return no(w + " writes over a slice field of the result");
            }
            return true;
        }
        case Kind::SlicePtr:
            return no(w + " dereferences unchecked slice base directly (requires IndexAddr)");
        default:
            return no(w + " base pointer has no valid provenance");
        }
    }
    int64_t span_of(const ThinInstr& in, bool load) const {
        const Type* t = in.meta.type;
        if (is_pair(t)) return 16;
        if (!t) return load ? 8 : 16;
        if (t->is_float()) return t->prim == Prim::F32 && (load || in.meta.is_f32) ? 4 : 8;
        const int w = in.meta.width;
        return w == 1 || w == 2 || w == 4 || w == 8 ? w : 8;
    }

    int64_t global_span(const ThinInstr& in) const {
        const Type* t = in.meta.type;
        return !t || is_pair(t) || size_of(t) == 0 ? 16 : std::max<int64_t>(int64_t(size_of(t)), in.meta.width);
    }

    bool step(State& s, size_t b, size_t i, const ThinInstr& in);
    bool call(State& s, size_t b, size_t i, const ThinInstr& in);
    Val index(State& s, const ThinInstr& in, bool& ok);
    Val add(State& s, const Val& x, const Val& y, const Type* t);
    bool leave(State& s, const ThinTerm& t);
    void branch(State& s, const Val& c, bool taken) const;
    void define(State& s, size_t b, size_t i, const ThinInstr& in, Val v);
    void define_pair(State& s, const ThinInstr& in, const Pair& p, Val first = {}, Val second = {});
    void meet(State& into, const State& from, size_t block);
    Val meet(const Val& x, const Val& y) const;
    bool pair_known(const Val& p, const Val& n) const {
        return p.kind == Kind::SlicePtr && ((n.kind == Kind::SliceLen && n.sid == p.sid) || (n.kind == Kind::Const && n.lo >= 0 && n.lo <= p.len));
    }
    void prepare();
    bool solve(std::vector<State>& in);
    State pack(const State& s) const;
    State unpack(const State& s) const;
};

// A plain result: cut to its type, with a number of its own if it has none, and written to its home in the frame.
void Fn::define(State& s, size_t b, size_t i, const ThinInstr& in, Val v) {
    if (in.dst == 0) return;
    const Type* t = is_call(in.op) ? in.ret_type : in.meta.type;
    // One word with the type of two: the code generators would not agree on where it is written. An address names the type behind it.
    if (is_pair(t) && in.op != ThinOp::IndexAddr && in.op != ThinOp::FieldAddr) { no("one word with the type of a slice"); return; }
    v = cut(v, t);
    v.paired = false;
    const bool number = !(t && t->is_float());
    const bool plain = v.kind == Kind::Any || v.kind == Kind::Scaled || v.kind == Kind::PlusOne || v.kind == Kind::SubLen || v.kind == Kind::Cond;
    if (plain && v.vn == 0 && number) v.vn = id(b, i);
    one_word(s, in.dst, v);
    int64_t lo = 0, hi = 0;
    if (value_home(in, &lo, &hi) && !(in.op == ThinOp::LoadFrame && in.src1 == 0)) {
        if (!frame_ok(lo, hi)) no("a result is written outside frame or over saved register slot");      // eight bytes, whatever its type
        name(s, lo, hi, in.dst);
        if (number) set_slot(s, lo, v);
    } else if (in.meta.frame_off != 0 && !is_call(in.op) && in.op != ThinOp::LoadFrame && in.op != ThinOp::IndexAddr) {
        name(s, in.meta.frame_off, int64_t(in.meta.frame_off) + 16, in.dst);
    }
}
// Two words: a proven slice, or else what is known of each.
void Fn::define_pair(State& s, const ThinInstr& in, const Pair& p, Val first, Val second) {
    if (in.dst == 0) return;
    first.paired = second.paired = false;
    set_reg(s, in.dst, p.ok ? p.ptr : first);
    set_reg(s, in.dst + 1, p.ok ? p.len : second);
    if (in.dst < s.regs.size()) s.regs[in.dst].paired = true;
    // the place named for the result: only some operations are sure to write both words there, the others leave it open
    const int64_t fo = in.meta.frame_off;
    if (fo == 0 || in.op == ThinOp::MakeSlice || (in.op == ThinOp::LoadFrame && in.src1 == 0)) return;
    const bool written = in.op == ThinOp::Move || in.op == ThinOp::ConstStringRef || (in.op == ThinOp::StringDecrypt && in.meta.data_temp_off != 0) || is_call(in.op);
    if (!frame_ok(fo, fo + 16)) no("a result is written outside frame or over saved register slot");
    name(s, fo, fo + 16, in.dst, true);
    if (written && p.ok) set_slots(s, fo, p);
    else if (written) { set_slot(s, fo, first); set_slot(s, fo + 8, second); }
}

Val Fn::add(State& s, const Val& x, const Val& y, const Type* t) {
    const Cut c = cut_of(t);
    Val r;
    if (x.kind == Kind::Const && y.kind == Kind::Const) return Val::constant(int64_t(uint64_t(x.lo) + uint64_t(y.lo)));
    if (x.kind == Kind::Const) return add(s, y, x, t);
    const bool k = y.kind == Kind::Const && near(y.lo);
    if (x.kind == Kind::Frame && k && y.lo < 0) return r;      // (addresses in the frame only go up)
    if ((x.kind == Kind::Frame || x.kind == Kind::Global) && k && near(x.lo + y.lo) && near(x.hi + y.lo)) {
        r = Val::place(x.kind, x.lo + y.lo, x.hi + y.lo);
        return r;
    }
    if (x.kind == Kind::Ret && k && y.lo >= 0 && uint64_t(y.lo) <= x.esz) { r = x; r.lo += y.lo; r.esz -= uint64_t(y.lo); return r; }
    if (x.kind == Kind::Elem && k && y.lo >= 0 && uint64_t(y.lo) <= x.esz) { r = x; r.esz -= uint64_t(y.lo); return r; }
    if (x.kind == Kind::SlicePtr) {
        if (k && y.lo == 0) return x;
        Term by;
        if (k && x.esz > 0 && y.lo > 0 && uint64_t(y.lo) % x.esz == 0) by = {Term::K::Const, int64_t(uint64_t(y.lo) / x.esz)};
        else if (y.kind == Kind::Scaled && uint64_t(y.lo) == x.esz) by = y.a;
        else if (x.esz == 1) by = term(y);
        const Term all{Term::K::Length, x.sid};
        if (by && (below(s, by, all, false) || (x.len >= 0 && below(s, by, {Term::K::Const, x.len}, false)))) {
            r = x; r.kind = Kind::SubPtr; r.a = by;
        }
        return r;
    }
    // one more than a number that is below another one cannot wrap
    if (k && y.lo == 1 && x.nonneg && c.bits != 64 && term(x)) {
        const Term tx = term(x);
        const int64_t top = limit(s, tx);      // x < top, so x + 1 <= top
        if (c.bits == 0) {
            r.nonneg = top >= 0;
            for (const Fact& q : s.facts) if (q.a == tx && (q.r == Fact::R::LtS || (q.r == Fact::R::LtU && q.b.k == Term::K::Length))) r.nonneg = true;
        } else if (c.is_signed) {
            r.nonneg = top >= 0 && top < (int64_t(1) << (c.bits - 1));
        }
    }
    if (k && y.lo == 1 && c.bits == 0 && term(x)) { r.kind = Kind::PlusOne; r.a = term(x); }
    return r;
}

// The address of element `index` of the base: what is behind it.
Val Fn::index(State& s, const ThinInstr& in, bool& ok) {
    Val base;
    if (in.src1 != 0) base = reg(s, in.src1);
    else if (in.meta.base_kind == AbsFixup::GlobalsBase) base = Val::place(Kind::Global, in.meta.addend, in.meta.addend);
    else base = Val::place(Kind::Frame, in.meta.frame_off, in.meta.frame_off);
    ok = false;
    if (in.meta.width < 1) { no("IndexAddr without a step"); return {}; }
    const int64_t stride = in.meta.width;
    const uint64_t named = size_of(in.meta.type);
    const int64_t esz = named > 0 ? int64_t(named) : stride;
    const Val at = in.src2 ? reg(s, in.src2) : Val::constant(in.imm.i);
    const Term t = term(at);
    Val r;
    ok = false;
    if (base.kind == Kind::SlicePtr) {
        if (base.esz == 0 || uint64_t(esz) > base.esz || uint64_t(stride) > base.esz) { no("IndexAddr stride or element exceeds slice element size"); return r; }
        const int64_t top = limit(s, t);
        if (!below(s, t, {Term::K::Length, base.sid}, true) && !(base.len >= 0 && top >= 0 && top <= base.len)) { no("IndexAddr on slice lacks dominating BoundsCheck"); return r; }
        r.kind = Kind::Elem; r.esz = uint64_t(esz); r.read_only = base.read_only; r.life = base.life;
        ok = true;
        return r;
    }
    if (base.kind != Kind::Frame && base.kind != Kind::Global && base.kind != Kind::Elem) { no("IndexAddr base has no valid provenance"); return r; }
    int64_t first = 0, last = 0;
    if (at.kind == Kind::Const) {
        if (at.lo < 0) { no("IndexAddr negative constant index"); return r; }
        first = last = at.lo;
    } else {
        last = limit(s, t) - 1;
        if (last < -1 || (last == -1 && limit(s, t) < 0)) { no("IndexAddr dynamic index lacks dominating constant BoundsCheck"); return r; }
        last = std::max<int64_t>(last, 0);
    }
    if (last > kFar / stride) { no("IndexAddr offset overflow"); return r; }
    first *= stride; last *= stride;
    if (base.kind == Kind::Elem) {
        if (uint64_t(last + esz) > base.esz) { no("IndexAddr nested index exceeds slice element size"); return r; }
        r = base; r.esz = uint64_t(esz);
        ok = true;
        return r;
    }
    const int64_t lo = base.lo + first, hi = base.hi + last;
    const bool in_range = base.kind == Kind::Frame ? frame_ok(lo, hi + esz) : global_ok(lo, hi + esz);
    if (!in_range) { no(std::string("IndexAddr ") + (base.kind == Kind::Frame ? "range outside frame or overlaps saved register slot (RV10)" : "range outside globals block")); return r; }
    r = Val::place(base.kind, lo, hi);
    r.esz = uint64_t(esz);
    ok = true;
    return r;
}

bool Fn::call(State& s, size_t b, size_t i, const ThinInstr& in) {
    const bool native = in.op == ThinOp::CallNative;
    if (in.op == ThinOp::CallCrossModule) return no("a call into another module, whose parameters are not known here");
    const bool ret_agg = is_aggregate(in.ret_type);
    const bool reads_only = native && mod_.native_reads_only && mod_.native_reads_only(in.meta.native_name);
    Life life = Life::Host;
    // the arguments, as the code generators place them (build_call_args)
    const bool logical = native && !ret_agg && in.arg_types.size() != in.args.size();
    size_t ti = 0;
    for (size_t k = ret_agg ? 1 : 0; k < in.args.size(); ++k) {
        const VReg v = in.args[k];
        const Type* t = logical ? (ti < in.arg_types.size() ? in.arg_types[ti] : nullptr) : (k < in.arg_types.size() ? in.arg_types[k] : nullptr);
        ++ti;
        const int32_t at = k < in.arg_frame_offs.size() ? in.arg_frame_offs[k] : -1;
        if (v == 0 && at != -1) {
            const uint64_t size = size_of(t);
            if (empty_struct(t)) continue;
            if (size == 0 || !frame_ok(at, int64_t(at) + int64_t(size))) return no("call argument outside frame");
            std::vector<std::pair<int64_t, const Type*>> in_it;
            if (!pairs_in(t, at, in_it)) return no("call argument of a type that cannot be followed");
            for (const auto& q : in_it) {
                const Pair p = prove(s, slot(s, q.first), slot(s, q.first + 8), q.second, id(b, i, 4));
                if (!p.ok || (p.ptr.read_only && !reads_only)) return no("call argument holds a slice that is not proven");
                life = std::max(life, p.ptr.life);
            }
            continue;
        }
        if (native && t && t->is_fn_handle) {      // nothing looks at its signature when the native calls it
            const Val h = reg(s, v);
            if (h.kind != Kind::Const || !mod_.plain_functions.count(h.lo)) return no("a native is given a function to call whose parameters are not plain numbers, or that is not known here");
        }
        if (is_aggregate(t)) return no("call argument of an aggregate type without a place in the frame");
        if (!is_pair(t)) continue;
        const VReg second = k + 1 < in.args.size() ? in.args[k + 1] : VReg(v + 1);
        ++k;
        const Pair p = prove_regs(s, v, second, t, id(b, i, 4));
        if (!p.ok || (second != v + 1 && !prove_regs(s, v, v + 1, t, id(b, i, 5)).ok)) return no("call argument is a slice that is not proven");
        if (p.ptr.read_only && !reads_only) return no("call argument is a read-only slice and the callee may write it");
        if (native && t->elem && size_of(t->elem.get()) > 0) {
            std::vector<std::pair<int64_t, const Type*>> inner;
            if (!pairs_in(t->elem.get(), 0, inner) || !inner.empty()) return no("call argument is a slice of slices for a native");
        }
        life = std::max(life, p.ptr.life);
    }
    // the place for an aggregate result
    std::vector<std::pair<int64_t, const Type*>> made;
    int64_t made_at = 0;
    bool made_in_frame = false;
    if (ret_agg) {
        const uint64_t size = size_of(in.ret_type);
        if ((size == 0 && !empty_struct(in.ret_type)) || !pairs_in(in.ret_type, 0, made)) return no("call result of a type that cannot be followed");
        const int32_t at = in.arg_frame_offs.empty() ? -1 : in.arg_frame_offs[0];
        const VReg v = in.args.empty() ? 0 : in.args[0];
        if (v == 0) {
            if (size > 0 && (at == -1 || !frame_ok(at, int64_t(at) + int64_t(size)))) return no("call result outside frame");
            made_at = at; made_in_frame = true;
        } else {
            const Val p = reg(s, v);
            if (p.kind == Kind::Ret && p.lo == 0 && p.esz == size && life <= Life::Param) s.ret_written = ~uint64_t(0);      // passed on whole
            else if (!made.empty() && p.kind == Kind::Ret) return no("call result with slices inside the function's own result");
            else if (!may_touch(s, p, 0, int64_t(size), true, nullptr, "call result")) return false;
            if (p.kind == Kind::Frame) clobber(s, p.lo, p.hi + int64_t(size));
        }
    }
    clobber_lent(s);      // what was lent now or before may be written by now
    if (made_in_frame) {
        name(s, made_at, made_at + int64_t(size_of(in.ret_type)));
        uint32_t k = 0;
        for (const auto& q : made) {
            if (k < 3) set_slots(s, made_at + q.first, given(id(b, i, 5 + int(k)), q.second, life));      // more than three: not followed
            ++k;
        }
    }
    if (in.dst == 0 || ret_agg) { one_word(s, in.dst, {}); return true; }
    if (is_pair(in.ret_type)) define_pair(s, in, given(id(b, i), in.ret_type, life));
    else define(s, b, i, in, {});
    return true;
}

bool Fn::step(State& s, size_t b, size_t i, const ThinInstr& in) {
    const Type* t = in.meta.type;
    const int64_t fo = in.meta.frame_off;
    bool lost = reg(s, thin_src1_use(in)).lost || reg(s, in.src2).lost || (in.op == ThinOp::CopyBytes && reg(s, in.dst).lost);
    for (VReg v : in.args) lost |= reg(s, v).lost;
    if (lost) return no("reads a result whose place was written over");
    // One word with the type of a struct or an array: the code generators need not agree on how many of its bytes are meant. Addresses
    // name the type behind them, calls and copies have their own rules.
    if (is_aggregate(in.meta.type) && !empty_struct(in.meta.type) && in.op != ThinOp::IndexAddr && in.op != ThinOp::FieldAddr && in.op != ThinOp::CopyBytes && !is_call(in.op))
        return no("one word with the type of a struct or an array");
    // The same for a handle that is not eight bytes wide: a load takes its bytes, a result is not cut to them.
    const bool behind = (in.op == ThinOp::LoadFrame && in.src1 != 0) || (in.op == ThinOp::StoreFrame && in.src2 != 0) || in.op == ThinOp::StoreAddr;
    if (behind && !is_pair(t) && !(t && t->is_float()) && in.meta.width != 1 && in.meta.width != 2 && in.meta.width != 4 && in.meta.width != 8)
        return no("a number of no width behind an address");
    const Type* const held = is_call(in.op) ? in.ret_type : in.meta.type;
    if (held && !is_pair(held) && !is_aggregate(held) && (held->is_fn_handle || !held->struct_name.empty()) && size_of(held) != 8)
        return no("a handle that is not eight bytes wide");
    switch (in.op) {
    case ThinOp::ConstInt:
        // one that does not fit its type is cut only on its way into the frame: which of the two a reader gets is open
        define(s, b, i, in, cut_number(in.imm.i, cut_of(t)) == in.imm.i ? Val::constant(in.imm.i) : Val{});
        return true;
    case ThinOp::ConstBool:
        define(s, b, i, in, Val::constant(in.imm.i ? 1 : 0));
        return true;
    case ThinOp::ConstStringRef: case ThinOp::StringDecrypt: {
        Pair p;
        p.ptr.kind = Kind::SlicePtr; p.ptr.sid = id(b, i); p.ptr.esz = 1; p.ptr.len = std::max<int64_t>(in.meta.len, 0);
        p.len = Val::constant(in.meta.len);
        p.ok = in.meta.len >= 0;
        if (in.op == ThinOp::ConstStringRef) {
            p.ptr.read_only = true;
        } else {
            const int64_t at = in.meta.data_temp_off != 0 ? in.meta.data_temp_off : in.meta.frame_off;
            if (!frame_ok(at, at + p.ptr.len)) return no("StringDecrypt buffer outside frame");
            name(s, at, at + std::max<int64_t>(p.ptr.len, in.meta.data_temp_off == 0 ? 16 : 0));
            lend(at, at + p.ptr.len);
            p.ptr.life = Life::Local;
        }
        // (of a literal with another type than a slice's the code generators list only the first word as written)
        if (!is_pair(t) && fo != 0 && frame_ok(fo, fo + 16)) clobber(s, fo, fo + 16);
        define_pair(s, in, p);
        return true;
    }
    case ThinOp::Move: {
        const Val v = reg(s, in.src1);
        if (is_pair(t) || (!t && v.kind == Kind::SlicePtr)) {
            Pair p;
            if (t) p = prove_regs(s, in.src1, in.src1 + 1, t, id(b, i));      // without a type: one word or two, so nothing is known
            define_pair(s, in, p, t ? v : Val{}, t ? reg(s, in.src1 + 1) : Val{});
        } else {
            define(s, b, i, in, v);
        }
        return true;
    }
    case ThinOp::LoadFrame: {
        Val from;
        int64_t disp = 0;
        if (in.src1 != 0) {
            from = reg(s, in.src1);
            disp = in.meta.field_off;
            if (!may_touch(s, from, disp, span_of(in, true), false, t, "LoadFrame")) return false;
        } else {
            from = Val::place(Kind::Frame, fo, fo);
        }
        const bool exact = from.kind == Kind::Frame && from.lo == from.hi;
        const int64_t at = from.lo + disp;
        // A place nothing is known of holds the same number until somebody writes it. A field of a packed struct shares its eight bytes
        // with its neighbours: then only the register gets the number.
        auto numbered = [&](int64_t where, Val v, int k) {
            if (v.kind != Kind::Any || v.vn != 0) return v;
            auto near_by = s.slots.lower_bound(int32_t(where) - 7);
            while (near_by != s.slots.end() && near_by->first == int32_t(where)) ++near_by;
            if (near_by == s.slots.end() || near_by->first >= where + 8) { v.vn = id(b, i, k); set_slot(s, where, v); }
            return v;
        };
        if (is_pair(t)) {
            Pair p;
            if (exact) {
                p = prove(s, slot(s, at), slot(s, at + 8), t, id(b, i));
                if (p.ok) set_slots(s, at, p);
                else { define_pair(s, in, p, numbered(at, slot(s, at), 2), numbered(at + 8, slot(s, at + 8), 3)); return true; }
            } else if (from.kind == Kind::Frame && from.esz >= 16 && (from.hi - from.lo) / int64_t(from.esz) <= 256) {
                // one of an array of slices in the frame: good if each of them is
                Val all;
                bool good = t->is_slice;
                for (int64_t k = at; good && k <= from.hi + disp; k += int64_t(from.esz)) {
                    const Pair q = prove(s, slot(s, k), slot(s, k + 8), t, id(b, i, 1));
                    good = q.ok;
                    if (!good) break;
                    if (k == at) all = q.ptr;
                    all.esz = std::min(all.esz, q.ptr.esz); all.len = std::min(all.len, q.ptr.len);
                    all.read_only |= q.ptr.read_only; all.life = std::max(all.life, q.ptr.life);
                }
                if (good) { p = given(id(b, i), t, all.life); p.ptr.read_only = all.read_only; p.ptr.esz = all.esz; }
            }
            define_pair(s, in, p);
            return true;
        }
        // A plain number. A local lives in eight bytes, cut to its type when it was stored; anything narrower read through a pointer
        // is known only when the whole eight bytes are.
        Val v;
        const Cut c = cut_of(t);
        if (exact && c.bits != 64 && (in.src1 == 0 || span_of(in, true) == 8 || slot(s, at).kind == Kind::Const)) {
            v = slot(s, at);
            if (in.src1 != 0 && span_of(in, true) < 8) v = Val::constant(cut_number(v.lo, Cut{int(span_of(in, true)) * 8, false}));      // only its low bytes are read
            if (v.kind == Kind::Any && c.bits != 0 && v.cut != cut_code(c)) {
                v = {};      // the eight bytes may hold more than this type: what is read is another number than the place
            } else {
                v = numbered(at, v, 0);
            }
        }
        define(s, b, i, in, v);
        return true;
    }
    case ThinOp::StoreFrame: {
        if (in.src2 != 0) {
            const Val to = reg(s, in.src2);
            const int64_t span = span_of(in, false);
            Pair p;
            if (is_pair(t)) p = prove_regs(s, in.src1, in.src1 + 1, t, id(b, i));
            if (!may_touch(s, to, fo, span, true, p.ok && !p.ptr.read_only && p.ptr.life <= Life::Param ? t : nullptr, "StoreFrame")) return false;
            if (to.kind == Kind::Frame) {
                clobber(s, to.lo + fo, to.hi + fo + span);
                if (to.lo == to.hi && p.ok) set_slots(s, to.lo + fo, p);
            } else if (to.kind == Kind::Elem) clobber_lent(s);
            return true;
        }
        const Val v = reg(s, in.src1);
        if (is_pair(t) || (!t && v.kind == Kind::SlicePtr)) {
            Pair p;
            if (t) p = prove_regs(s, in.src1, in.src1 + 1, t, id(b, i));      // without a type: one word or two, so nothing is known
            name(s, fo, fo + 16);
            set_slots(s, fo, p);
            return true;
        }
        // a part of a struct is written at its own width, everything else in eight bytes
        const int w = in.meta.width;
        if (in.meta.field_off != 0 && size_of(t) != 0 && uint64_t(w) != size_of(t)) return no("a part of a struct stored at another width than its own");
        const int64_t width = in.meta.field_off != 0 && !(t && t->is_float()) && (w == 1 || w == 2 || w == 4) ? w : 8;
        const Val x = cut(v, t);
        name(s, fo, fo + width);
        if (width != 8 || (t && t->is_float())) return true;
        set_slot(s, fo, x);
        join_words(s, fo - 8, id(b, i, 2));
        join_words(s, fo, id(b, i, 3));
        return true;
    }
    case ThinOp::StoreAddr: {
        const Val to = reg(s, in.src2);
        const int64_t span = span_of(in, false);
        Pair p;
        if (is_pair(t)) p = prove_regs(s, in.src1, in.src1 + 1, t, id(b, i));
        if (!may_touch(s, to, fo, span, true, p.ok && !p.ptr.read_only && p.ptr.life <= Life::Param ? t : nullptr, "StoreAddr")) return false;
        if (to.kind == Kind::Frame) {
            clobber(s, to.lo + fo, to.hi + fo + span);
            if (to.lo == to.hi) {
                if (p.ok) set_slots(s, to.lo + fo, p);
                else if (span == 8 && !(t && t->is_float())) set_slot(s, to.lo + fo, cut(reg(s, in.src1), t));
            }
        } else if (to.kind == Kind::Elem) clobber_lent(s);
        return true;
    }
    case ThinOp::CopyBytes: {
        const int64_t len = std::max<int64_t>(in.meta.len, 0);
        const bool global = in.meta.base_kind == AbsFixup::GlobalsBase;
        const bool from_global = global && (in.dst != 0 || in.src1 == 0);
        const int64_t src = in.meta.field_off;
        if (len > 0 && !(from_global ? global_ok(src, src + len) : frame_ok(src, src + len))) return no("CopyBytes source outside frame or globals block");
        if (in.dst == 0 && global && in.src1 != 0) {      // into a global
            if (len > 0 && (!global_ok(fo, fo + len) || over_slice_global(fo, fo + len))) return no("CopyBytes writes outside globals block or over a global that is used as a slice");
            return true;
        }
        std::vector<std::pair<int64_t, Val>> moved;
        if (!from_global)
            for (auto it = s.slots.lower_bound(int32_t(src)); it != s.slots.end() && it->first + 8 <= src + len; ++it) moved.push_back({it->first - src, it->second});
        int64_t to = fo;
        if (in.dst != 0) {
            const Val p = reg(s, in.dst);
            if (p.kind == Kind::Ret && !ret_slices_.empty()) {
                // a whole struct into the result: its slice fields must be proven where they come from
                if (len <= 0 || uint64_t(len) > p.esz) return no("CopyBytes displacement exceeds struct return size");
                for (size_t k = 0; k < ret_slices_.size(); ++k) {
                    const int64_t at = ret_slices_[k].first;
                    if (at + 16 <= p.lo || p.lo + len <= at) continue;
                    if (from_global || at < p.lo || at + 16 > p.lo + len) return no("CopyBytes writes over a slice field of the result");
                    const Pair q = prove(s, slot(s, src + at - p.lo), slot(s, src + at - p.lo + 8), ret_slices_[k].second, id(b, i));
                    if (!q.ok || q.ptr.life > Life::Param || q.ptr.read_only) return no("CopyBytes returns a slice that is not proven or does not outlive the function");
                    s.ret_written |= uint64_t(1) << k;
                }
                return true;
            }
            if (!may_touch(s, p, 0, len, true, nullptr, "CopyBytes")) return false;
            if (p.kind == Kind::Elem) { clobber_lent(s); return true; }
            if (p.kind != Kind::Frame) return true;
            clobber(s, p.lo, p.hi + len);
            if (p.lo != p.hi) return true;
            to = p.lo;
        } else {
            if (len > 0 && !frame_ok(to, to + len)) return no("CopyBytes writes outside frame or over saved register slot");
            name(s, to, to + len);
        }
        if (to < src + len && src < to + len) return true;      // the two places overlap: what arrives is no copy of what was there
        for (const auto& m : moved) set_slot(s, to + m.first, m.second);
        return true;
    }
    case ThinOp::LoadGlobal:
        if (!global_ok(in.meta.addend, int64_t(in.meta.addend) + global_span(in))) return no("LoadGlobal outside globals block");
        if (t && t->is_slice) {
            Pair p = given(id(b, i), t, Life::Host);
            auto it = mod_.slice_globals.find(in.meta.addend);
            if (it == mod_.slice_globals.end()) return no("LoadGlobal of a slice the module does not declare");
            define_pair(s, in, p);
        } else if (is_pair(t)) define_pair(s, in, {});
        else define(s, b, i, in, {});
        return true;
    case ThinOp::StoreGlobal: {
        const int64_t at = in.meta.addend;
        if (!global_ok(at, at + global_span(in))) return no("StoreGlobal outside globals block");
        if (t && t->is_slice) {
            const Pair p = prove_regs(s, in.src1, in.src1 + 1, t, id(b, i));
            if (!p.ok) return no("StoreGlobal of a slice that is not proven");
            if (p.ptr.life > Life::Host) return no("StoreGlobal of a slice that does not outlive the function");
            if (p.ptr.read_only) return no("StoreGlobal of a read-only slice");
            return true;
        }
        if (over_slice_global(at, at + global_span(in))) return no("StoreGlobal writes over a global that is used as a slice");
        return true;
    }
    case ThinOp::FieldAddr: {
        const int64_t at = fo + in.meta.field_off;
        if (!frame_ok(at, at + 1)) return no("FieldAddr target offset " + std::to_string(at) + " outside frame or overlaps saved register slot (RV10)");
        if (fo != 0) name(s, fo, fo + 8, in.dst);
        define(s, b, i, in, Val::place(Kind::Frame, at, at));
        return true;
    }
    case ThinOp::MakeSlice: {
        const bool global = in.meta.base_kind == AbsFixup::GlobalsBase;
        const int64_t at = global ? int64_t(in.meta.addend) : fo;
        const Pair p = prove(s, Val::place(global ? Kind::Global : Kind::Frame, at, at), Val::constant(in.meta.len), t, id(b, i));
        if (!p.ok) return no("MakeSlice range outside frame or globals block, or over a global that is used as a slice");
        define_pair(s, in, p);
        return true;
    }
    case ThinOp::IndexAddr: {
        bool ok = false;
        const Val v = index(s, in, ok);
        if (!ok && check_) return false;
        one_word(s, in.dst, v);
        return true;
    }
    case ThinOp::BoundsCheck: {
        if (in.src1 == 0) return true;
        const Val v = reg(s, in.src1), n = in.src2 ? reg(s, in.src2) : Val::constant(in.imm.i);
        if (n.kind == Kind::PlusOne) learn(s, Fact::R::LeU, term(v), n.a);
        else learn(s, Fact::R::LtU, term(v), term(n));
        return true;
    }
    case ThinOp::Cmp: {
        Val v;
        if (!in.meta.is_f32 && !(t && t->is_float())) {
            const Val x = reg(s, in.src1), y = in.src2 ? reg(s, in.src2) : Val::constant(in.imm.i);
            if (x.kind == Kind::Cond && y.kind == Kind::Const && y.lo == 0 && in.meta.cmp <= 1) {      // `c == 0`: its opposite
                v = x;
                if (in.meta.cmp == 0) v.opposite = !v.opposite;
            } else if (term(x) && term(y)) {
                v.kind = Kind::Cond; v.pred = in.meta.cmp; v.is_unsigned = in.meta.is_unsigned != 0;
                v.a = term(x); v.b = term(y);
                v.nonneg = x.nonneg; v.nonneg_b = y.nonneg;
            }
        }
        if (in.dst) {
            if (v.kind == Kind::Any) v.vn = id(b, i);
            one_word(s, in.dst, v);
            int64_t lo = 0, hi = 0;
            if (thin_value_home(in, &lo, &hi)) {
                if (!frame_ok(lo, hi)) return no("a result is written outside frame or over saved register slot");
                name(s, lo, hi, in.dst);
                set_slot(s, lo, v);
            }
        }
        return true;
    }
    case ThinOp::Not: {
        Val v = reg(s, in.src1);
        if (v.kind == Kind::Cond) { v.opposite = !v.opposite; v.vn = id(b, i); one_word(s, in.dst, v); if (fo != 0) name(s, fo, fo + 8, in.dst); }
        else define(s, b, i, in, {});
        return true;
    }
    case ThinOp::Add: {
        const Val y = in.src2 ? reg(s, in.src2) : Val::constant(in.imm.i);
        Val v = add(s, reg(s, in.src1), y, t);
        if (v.nonneg && v.kind == Kind::Any && cut_of(t).bits != 64) v.cut = cut_code(cut_of(t));      // it did not wrap
        define(s, b, i, in, v);
        return true;
    }
    case ThinOp::Sub: {
        const Val x = reg(s, in.src1), y = in.src2 ? reg(s, in.src2) : Val::constant(in.imm.i);
        Val v;
        if (x.kind == Kind::Const && y.kind == Kind::Const) v = Val::constant(int64_t(uint64_t(x.lo) - uint64_t(y.lo)));
        else if ((x.kind == Kind::Frame || x.kind == Kind::Global) && y.kind == Kind::Const && near(y.lo)) v = add(s, x, Val::constant(-y.lo), t);
        else if (cut_of(t).bits == 0 && below(s, term(y), term(x), false)) { v.kind = Kind::SubLen; v.a = term(y); v.b = term(x); v.nonneg = false; }
        define(s, b, i, in, v);
        return true;
    }
    case ThinOp::Mul: {
        const Val x = reg(s, in.src1), y = in.src2 ? reg(s, in.src2) : Val::constant(in.imm.i);
        Val v;
        if (x.kind == Kind::Const && y.kind == Kind::Const) v = Val::constant(int64_t(uint64_t(x.lo) * uint64_t(y.lo)));
        else if (cut_of(t).bits == 0 && y.kind == Kind::Const && y.lo > 0 && term(x)) { v.kind = Kind::Scaled; v.a = term(x); v.lo = y.lo; }
        else if (cut_of(t).bits == 0 && x.kind == Kind::Const && x.lo > 0 && term(y)) { v.kind = Kind::Scaled; v.a = term(y); v.lo = x.lo; }
        define(s, b, i, in, v);
        return true;
    }
    case ThinOp::Cast: {
        if (!t) return no("a cast without a type");
        const Val x = reg(s, in.src1);
        Val v;
        // a whole number to a type at least as wide keeps its value when it is not negative
        if (x.kind == Kind::Const) v = x;
        else if (x.kind == Kind::Any && t && t->is_int() && cut_of(t).bits == 0) { v = x; v.cut = 0; }      // the register already holds all 64 bits
        if (x.kind == Kind::SliceLen && t && t->is_int() && cut_of(t).bits == 0) v = x;
        define(s, b, i, in, v);
        return true;
    }
    case ThinOp::StructLitInit: case ThinOp::ArrayLitInit: {
        const int64_t at = fo + in.meta.field_off;
        if (is_pair(t)) {
            const Pair p = prove_regs(s, in.src1, in.src1 + 1, t, id(b, i));
            name(s, at, at + 16);
            set_slots(s, at, p);
            return true;
        }
        if (empty_struct(t)) return true;
        const int64_t width = size_of(t) > 0 ? std::min<int64_t>(int64_t(size_of(t)), 8) : 8;
        const Val v = reg(s, in.src1);
        name(s, at, at + width);
        if (width == 8 && !(t && t->is_float())) set_slot(s, at, v);
        return true;
    }
    case ThinOp::GcDerefCheck:
        return no("a pointer of the collector");      // it reads the word before the object
    case ThinOp::CallNative: case ThinOp::CallScript: case ThinOp::CallIndirect: case ThinOp::CallCrossModule:
        return call(s, b, i, in);
    case ThinOp::CatchEntry: case ThinOp::Throw: {
        // The thrown value, its type and its payload: up to MAX_THROWN_PAYLOAD_BYTES behind a word with their number.
        constexpr int64_t kPayload = 8 + int64_t(context_t::MAX_THROWN_PAYLOAD_BYTES);
        auto spot = [&](int64_t at, int64_t n) {
            if (at == 0) return true;
            if (!frame_ok(at, at + n)) return no("a thrown value outside frame or over saved register slot");
            if (in.op == ThinOp::CatchEntry) name(s, at, at + n);
            return true;
        };
        if (in.op == ThinOp::CatchEntry) one_word(s, in.dst, {});
        if (in.op == ThinOp::CatchEntry) return spot(fo, 8) && spot(in.meta.field_off, 8) && spot(in.meta.data_temp_off, kPayload);
        return spot(fo, in.meta.len > 0 ? int64_t(in.meta.len) : kPayload);
    }
    default: {
        std::vector<ThinFrameWrite> writes;
        thin_frame_writes(in, writes);
        for (const auto& w : writes) name(s, w.lo, w.hi, w.by);
        define(s, b, i, in, {});
        return true;
    }
    }
}

// What the end of a block hands on: a returned slice has to be proven and to outlive the function.
bool Fn::leave(State& s, const ThinTerm& t) {
    if (t.kind != TermKind::Return || !f_.ret_type) return true;
    if (f_.frame.returns_struct_by_ptr) {
        const uint64_t all = ret_slices_.size() >= 64 ? ~uint64_t(0) : (uint64_t(1) << ret_slices_.size()) - 1;
        if ((s.ret_written & all) != all) return no("a slice field of the result is not written on every path");
        return true;
    }
    if (!is_pair(f_.ret_type)) return true;
    const Pair p = prove_regs(s, t.ret, t.ret + 1, f_.ret_type, 0);
    if (!p.ok) return no("returns a slice that is not proven");
    if (p.ptr.life > Life::Param) return no("returns a slice of its own frame");
    if (p.ptr.read_only) return no("returns a read-only slice");
    return true;
}

// What the two ways out of a branch say about the numbers compared.
void Fn::branch(State& s, const Val& c, bool taken) const {
    if (c.kind != Kind::Cond) return;
    const bool yes = taken != c.opposite;
    Term a = c.a, b = c.b;
    uint8_t p = c.pred;      // 0 ==, 1 !=, 2 <, 3 <=, 4 >, 5 >=
    if (!yes) { static const uint8_t other[] = {1, 0, 5, 4, 3, 2}; if (p > 5) return; p = other[p]; }
    if (p == 4 || p == 5) { std::swap(a, b); p = p == 4 ? 2 : 3; }
    if (p == 0) { learn(s, Fact::R::LeU, a, b); learn(s, Fact::R::LeU, b, a); return; }
    if (p != 2 && p != 3) return;
    if (c.is_unsigned) { learn(s, p == 2 ? Fact::R::LtU : Fact::R::LeU, a, b); return; }
    // signed: the smaller side must not be negative
    const bool first = a == c.a;
    const bool nonneg = a.k == Term::K::Const ? a.v >= 0 : a.k == Term::K::Length || (first ? c.nonneg : c.nonneg_b);
    if (nonneg) learn(s, p == 2 ? Fact::R::LtU : Fact::R::LeU, a, b);
    if (p == 2) learn(s, Fact::R::LtS, a, b);
}

Val Fn::meet(const Val& x, const Val& y) const {
    if (x == y) return x;
    Val r;
    if (x.lost || y.lost) { r.lost = true; return r; }
    r.nonneg = x.nonneg && y.nonneg;
    if (x.vn == y.vn) r.vn = x.vn;
    auto fits = [](const Val& v, uint8_t code) {
        return v.cut == code || (v.kind == Kind::Const && code && cut_number(v.lo, Cut{code & ~1, (code & 1) != 0}) == v.lo);
    };
    const uint8_t code = x.cut ? x.cut : y.cut;
    if (code && fits(x, code) && fits(y, code)) r.cut = code;
    if (x.kind != y.kind || tired_) return r;
    switch (x.kind) {
    case Kind::Frame: case Kind::Global:
        r = Val::place(x.kind, std::min(x.lo, y.lo), std::max(x.hi, y.hi));
        r.esz = x.esz == y.esz ? x.esz : 0;
        return r;
    case Kind::Elem:
        r = x; r.esz = std::min(x.esz, y.esz); r.read_only |= y.read_only; r.life = std::max(x.life, y.life);
        return r;
    default:
        return r;
    }
}
// Joins what one more way into `block` brings (only crossing registers on both sides).
void Fn::meet(State& into, const State& from, size_t block) {
    std::vector<uint32_t> made;
    auto two = [&](const Val& p0, const Val& n0, const Val& p1, const Val& n1, int64_t place, Pair& out) {
        if (!pair_known(p0, n0) || !pair_known(p1, n1) || (p0 == p1 && n0 == n1)) return false;
        auto key = std::make_pair(block, place);
        auto it = met_.find(key);
        if (it == met_.end()) it = met_.emplace(key, next_id_++).first;
        const uint32_t sid = it->second;
        out.ptr = p0;
        out.ptr.sid = sid;
        out.ptr.esz = std::min(p0.esz, p1.esz);
        out.ptr.len = p0.len < 0 || p1.len < 0 || (tired_ && p0.len != p1.len) ? -1 : std::min(p0.len, p1.len);
        out.ptr.read_only = p0.read_only || p1.read_only;
        out.ptr.life = std::max(p0.life, p1.life);
        out.ptr.paired = p0.paired && p1.paired;
        out.len = {};
        out.len.kind = Kind::SliceLen; out.len.sid = sid; out.len.nonneg = true;
        out.ok = true;
        made.push_back(sid);
        return true;
    };
    for (size_t k = 0; k < crossing_.size(); ++k) {
        Pair p;
        if (k + 1 < crossing_.size() && crossing_[k + 1] == crossing_[k] + 1 &&
            two(into.regs[k], into.regs[k + 1], from.regs[k], from.regs[k + 1], int64_t(crossing_[k]), p)) {
            into.regs[k] = p.ptr; into.regs[k + 1] = p.len;
            ++k;
            continue;
        }
        into.regs[k] = meet(into.regs[k], from.regs[k]);
    }
    for (auto it = into.slots.begin(); it != into.slots.end();) {
        const int32_t at = it->first;
        Pair p;
        if (two(it->second, slot(into, at + 8), slot(from, at), slot(from, at + 8), -1 - int64_t(at), p)) {
            it->second = p.ptr;
            into.slots[at + 8] = p.len;
            it = std::next(into.slots.find(at + 8));
            continue;
        }
        it->second = meet(it->second, slot(from, at));
        it = it->second == Val{} ? into.slots.erase(it) : std::next(it);
    }
    into.facts.erase(std::remove_if(into.facts.begin(), into.facts.end(), [&](const Fact& x) {
        return std::find(from.facts.begin(), from.facts.end(), x) == from.facts.end(); }), into.facts.end());
    into.ret_written &= from.ret_written;
    // Two slices met and got the number of this place. A number of this place from an earlier time round, still held elsewhere, is not it.
    for (uint32_t sid : made) {
        auto is_home = [&](const Val& v, int64_t place) {
            auto it = met_.find(std::make_pair(block, place));
            return v.sid == sid && it != met_.end() && it->second == sid;
        };
        for (size_t k = 0; k < crossing_.size(); ++k)
            if (names(into.regs[k], sid, sid + 1) && !is_home(into.regs[k], crossing_[k]) && !(k > 0 && is_home(into.regs[k], int64_t(crossing_[k]) - 1))) into.regs[k] = {};
        for (auto it = into.slots.begin(); it != into.slots.end();) {
            const int64_t place = -1 - int64_t(it->first);
            it = names(it->second, sid, sid + 1) && !is_home(it->second, place) && !is_home(it->second, place + 8) ? into.slots.erase(it) : std::next(it);
        }
        forget_facts(into, sid, sid + 1);
    }
}
State Fn::pack(const State& s) const {
    State r;
    r.reached = true; r.slots = s.slots; r.facts = s.facts; r.ret_written = s.ret_written;
    r.regs.reserve(crossing_.size());
    for (VReg v : crossing_) r.regs.push_back(split_.count(v) ? Val{} : s.regs[v]);
    return r;
}
State Fn::unpack(const State& s) const {
    State r;
    r.reached = true; r.slots = s.slots; r.facts = s.facts; r.ret_written = s.ret_written;
    r.regs.assign(regs_n_, {});
    for (size_t k = 0; k < crossing_.size(); ++k) r.regs[crossing_[k]] = s.regs[k];
    return r;
}

void Fn::prepare() {
    for (const auto& l : f_.struct_layouts) layouts_[l.name] = &l;
    const size_t n = f_.blocks.size();
    first_id_.resize(n); succs_.resize(n); in_cycle_.assign(n, 0); catches_.assign(n, 0);
    for (size_t b = 0; b < n; ++b) { index_[f_.blocks[b].id] = b; displaced_ |= f_.blocks[b].id != b; }
    for (size_t b = 0; b < n; ++b) {
        const ThinBlock& blk = f_.blocks[b];
        first_id_[b] = next_id_;
        next_id_ += uint32_t(blk.instrs.size()) * 8;
        for (const auto& in : blk.instrs) {
            if (in.op == ThinOp::TryCatch && in.meta.slot >= 0) { auto it = index_.find(uint32_t(in.meta.slot)); if (it != index_.end()) succs_[b].push_back(it->second); }
            if (in.op == ThinOp::CatchEntry) catches_[b] = 1;
            int64_t lo = 0, hi = 0;
            const bool written = !(in.op == ThinOp::LoadFrame && in.src1 == 0);
            if (value_home(in, &lo, &hi)) homes_.push_back({lo, hi, in.dst, written});
            if (makes_two(in) && in.op != ThinOp::MakeSlice && in.meta.frame_off != 0)
                homes_.push_back({in.meta.frame_off + 8, in.meta.frame_off + 16, in.dst + 1, written});
        }
        if (blk.term.kind == TermKind::Jmp) succs_[b].push_back(index_[blk.term.target]);
        if (blk.term.kind == TermKind::Branch) { succs_[b].push_back(index_[blk.term.target]); succs_[b].push_back(index_[blk.term.false_target]); }
    }
    // where each definition leaves its register: the place in the frame (or none), the bytes and the sign it is read back with
    struct Left { bool head; int64_t at; int width; bool operator!=(const Left& o) const { return head != o.head || at != o.at || width != o.width; } };
    std::unordered_map<VReg, Left> left;
    auto leaves = [&](VReg v, const Left& l) {
        auto it = left.emplace(v, l).first;
        if (it->second != l) { split_.insert(v); mixed_ |= it->second.head != l.head; }
    };
    for (const ThinBlock& blk : f_.blocks) for (const auto& in : blk.instrs) {
        if (in.dst == 0 || in.op == ThinOp::CopyBytes) continue;
        const Type* t = is_call(in.op) ? in.ret_type : in.meta.type;
        const bool address = in.op == ThinOp::IndexAddr || in.op == ThinOp::FieldAddr;
        const bool two = makes_two(in);
        int64_t lo = 0, hi = 0;
        if (!value_home(in, &lo, &hi)) lo = 0;
        const int width = two || address || !t ? 0 : int(size_of(t)) * 4 + (t->is_float() ? 2 : 0) + (cut_of(t).is_signed ? 1 : 0);
        leaves(in.dst, {two, lo, width == 8 * 4 ? 0 : width});
        if (two) heads_.insert(in.dst);
        if (two) leaves(in.dst + 1, {false, lo != 0 ? lo + 8 : int64_t(in.dst) + 1, 0});
    }
    std::set<VReg> crossing;
    for (const ThinBlock& blk : f_.blocks) {
        std::set<VReg> here;
        auto use = [&](VReg v, bool two) { for (VReg w : {v, two ? VReg(v + 1) : VReg(0)}) if (v && w && !here.count(w)) crossing.insert(w); };
        for (const auto& in : blk.instrs) {
            use(thin_src1_use(in), !in.meta.type || is_pair(in.meta.type)); use(in.src2, false);
            for (size_t k = 0; k < in.args.size(); ++k) use(in.args[k], k < in.arg_types.size() && is_pair(in.arg_types[k]));
            if (in.op == ThinOp::CopyBytes) { use(in.dst, false); continue; }
            if (in.dst) here.insert(in.dst);
            if (makes_two(in)) here.insert(in.dst + 1);
        }
        use(blk.term.cond, false); use(blk.term.ret, is_pair(f_.ret_type));
    }
    for (VReg v : crossing) if (v < regs_n_) crossing_.push_back(v);
    std::sort(homes_.begin(), homes_.end(), [](const Home& x, const Home& y) { return x.lo < y.lo; });
    // blocks that can come round again
    std::vector<size_t> todo;
    {   // an edge back to a block the depth-first walk is still in closes a loop over every block on a way between the two
        std::vector<std::vector<size_t>> preds(n);
        for (size_t b = 0; b < n; ++b) for (size_t t : succs_[b]) preds[t].push_back(b);
        std::vector<uint8_t> state(n, 0);
        std::vector<std::pair<size_t, size_t>> st{{0, 0}};
        state[0] = 1;
        std::vector<std::pair<size_t, size_t>> back;
        while (!st.empty()) {
            auto& top = st.back();
            if (top.second < succs_[top.first].size()) {
                const size_t t = succs_[top.first][top.second++];
                if (state[t] == 1) back.push_back({top.first, t});
                else if (state[t] == 0) { state[t] = 1; st.push_back({t, 0}); }
            } else { state[top.first] = 2; st.pop_back(); }
        }
        for (const auto& e : back) {      // the blocks that reach the end of the edge without its head
            std::vector<uint8_t> seen(n, 0);
            seen[e.second] = 1; in_cycle_[e.second] = 1;
            todo.assign(1, e.first);
            if (!seen[e.first]) { seen[e.first] = 1; in_cycle_[e.first] = 1; } else todo.clear();
            while (!todo.empty()) {
                const size_t b = todo.back();
                todo.pop_back();
                for (size_t p : preds[b]) if (!seen[p]) { seen[p] = 1; in_cycle_[p] = 1; todo.push_back(p); }
            }
        }
    }
    if (f_.frame.returns_struct_by_ptr) pairs_in(f_.ret_type, 0, ret_slices_);
}

// The states at the head of every block, for the ranges lent so far.
bool Fn::solve(std::vector<State>& in) {
    const size_t n = f_.blocks.size();
    in.assign(n, {});
    visits_.assign(n, 0);
    in[0] = entry_;
    in[0].reached = true;
    // where a throw lands nothing is known but the parameters no instruction writes
    State landed;
    landed.reached = true;
    landed.regs.assign(regs_n_, {});
    landed.slots = entry_.slots;
    std::vector<ThinFrameWrite> writes;
    for (const auto& blk : f_.blocks) for (const auto& x : blk.instrs) {
        writes.clear();
        thin_frame_writes(x, writes);
        for (const auto& w : writes) clear_slots(landed, w.lo, w.hi);
        if (is_call(x.op) && is_aggregate(x.ret_type) && !x.arg_frame_offs.empty() && x.arg_frame_offs[0] != -1)
            clear_slots(landed, x.arg_frame_offs[0], x.arg_frame_offs[0] + int64_t(std::max<uint64_t>(size_of(x.ret_type), 8)));
        if (x.op == ThinOp::FieldAddr || (x.op == ThinOp::IndexAddr && x.src1 == 0 && x.meta.base_kind != AbsFixup::GlobalsBase))
            clear_slots(landed, int64_t(x.meta.frame_off) + (x.op == ThinOp::FieldAddr ? x.meta.field_off : 0), 0);
    }
    for (const auto& r : lent_) clear_slots(landed, r.first, r.second);

    for (State* x : {&in[0], &landed}) *x = pack(*x);
    // what each way into a block brings, by where it comes from
    std::vector<std::map<size_t, State>> ways(n);
    std::deque<size_t> work{0};
    std::vector<uint8_t> queued(n, 0);
    queued[0] = 1;
    uint64_t done = 0;
    while (!work.empty()) {
        const size_t b = work.front();
        work.pop_front();
        queued[b] = 0;
        State s = unpack(in[b]);
        if (in_cycle_[b]) forget(s, b);
        const ThinBlock& blk = f_.blocks[b];
        done += regs_n_ + blk.instrs.size();
        if (done > kMaxWork) { why_ = "the function is too large to check"; return false; }
        auto hand_on = [&](size_t t, size_t way, State out) {
            State head;
            if (catches_[t]) {
                if (in[t].reached) return;
                head = landed;
            } else {
                auto& w = ways[t];
                done += (out.slots.size() + out.regs.size() + out.facts.size()) * (w.size() + 1);
                w[b * 4 + way] = std::move(out);
                if (t == 0) { head = in[0]; for (const auto& x : w) meet(head, x.second, t); }
                else {
                    tired_ = ++visits_[t] > 8 + 4 * w.size();      // a range that still grows, a length that still shrinks: give it up
                    for (const auto& x : w) { if (!head.reached) head = x.second; else meet(head, x.second, t); }
                }
                tired_ = false;
            }
            if (in[t].reached && in[t].regs == head.regs && in[t].slots == head.slots && in[t].facts == head.facts && in[t].ret_written == head.ret_written) return;
            if (visits_[t] > 200) { why_ = "the states of a loop do not settle"; return; }
            in[t] = std::move(head);
            if (!queued[t]) { queued[t] = 1; work.push_back(t); }
        };
        for (size_t i = 0; i < blk.instrs.size(); ++i) {
            const ThinInstr& x = blk.instrs[i];
            if (x.op == ThinOp::TryCatch && x.meta.slot >= 0) { auto it = index_.find(uint32_t(x.meta.slot)); if (it != index_.end()) hand_on(it->second, 2, landed); }
            step(s, b, i, x);
            if (!why_.empty()) return false;
        }
        if (blk.term.kind == TermKind::Jmp) hand_on(index_[blk.term.target], 0, pack(s));
        if (blk.term.kind == TermKind::Branch) {
            State no_way = pack(s);
            branch(no_way, reg(s, blk.term.cond), false);
            State yes_way = pack(s);
            branch(yes_way, reg(s, blk.term.cond), true);
            hand_on(index_[blk.term.target], 0, std::move(yes_way));
            hand_on(index_[blk.term.false_target], 1, std::move(no_way));
        }
        if (!why_.empty()) return false;
    }
    return true;
}

bool Fn::run(std::string* err) {
    auto refuse = [&](const std::string& m) { if (err) *err = "thin_ir_ser: provenance: " + m; return false; };
    if (f_.blocks.empty()) return true;
    for (const auto& blk : f_.blocks) {
        for (const auto& in : blk.instrs) {
            for (VReg v : {in.dst, in.src1, in.src2}) regs_n_ = std::max(regs_n_, v + 2);
            for (VReg v : in.args) regs_n_ = std::max(regs_n_, v + 2);
            if (regs_n_ > kMaxRegs) return refuse("vreg index exceeds verifier limit");
        }
        regs_n_ = std::max({regs_n_, blk.term.cond + 2, blk.term.ret + 2});
        if (blk.term.kind == TermKind::None) return refuse("a block without an end");
    }
    if (regs_n_ > kMaxRegs) return refuse("vreg index exceeds verifier limit");
    prepare();
    if (displaced_) return refuse("a block whose number is not its place");
    if (mixed_) return refuse("a register that is one word here and the first of two there");
    if (uint64_t(f_.blocks.size()) * 2 * crossing_.size() > kMaxCells) return refuse("state size exceeds verifier limit");

    // the parameters, which every caller had to prove
    entry_.regs.assign(regs_n_, {});
    for (const auto& p : f_.frame.params) {
        if (!p.ty) continue;
        std::vector<std::pair<int64_t, const Type*>> in_it;
        if (!pairs_in(p.ty, p.off, in_it)) return refuse("parameter of a type that cannot be followed");
        for (const auto& q : in_it)
            if (frame_ok(q.first, q.first + 16)) set_slots(entry_, q.first, given(next_id_++, q.second, Life::Param));
    }
    if (f_.frame.returns_struct_by_ptr) {
        Val r;
        r.kind = Kind::Ret; r.esz = size_of(f_.ret_type);
        set_slot(entry_, f_.frame.struct_ret_ptr_offset, r);
    }

    // First the states, again whenever another part of the frame turned out to be lent, then the walk that refuses.
    std::vector<State> in;
    for (int round = 0;; ++round) {
        if (round > 16) return refuse("the frame is lent in too many pieces");
        lent_more_ = false;
        if (!solve(in)) return refuse(why_);
        if (!lent_more_) break;
    }
    check_ = true;
    for (size_t b = 0; b < f_.blocks.size(); ++b) {
        if (!in[b].reached) continue;
        State s = unpack(in[b]);
        if (in_cycle_[b]) forget(s, b);
        for (size_t i = 0; i < f_.blocks[b].instrs.size(); ++i)
            if (!step(s, b, i, f_.blocks[b].instrs[i]) || !why_.empty())
                return refuse((why_.empty() ? std::string("refused") : why_) + " (block " + std::to_string(f_.blocks[b].id) + ", instruction " + std::to_string(i) + ")");
        const ThinTerm& end = f_.blocks[b].term;
        if ((end.kind == TermKind::Branch && reg(s, end.cond).lost) || (end.kind == TermKind::Return && !f_.frame.returns_struct_by_ptr && f_.ret_type && !f_.ret_type->is_void() && reg(s, end.ret).lost))
            return refuse("reads a result whose place was written over");
        if (!leave(s, f_.blocks[b].term)) return refuse(why_);
    }
    return true;
}

} // namespace

bool add_module_facts(const ThinFunction& f, ThinModuleFacts& facts, std::string* err) {
    bool plain = !is_pair(f.ret_type) && !is_aggregate(f.ret_type) && !f.frame.returns_struct_by_ptr;
    for (const auto& p : f.frame.params) plain = plain && p.ty && !is_pair(p.ty) && !is_aggregate(p.ty);
    if (plain) facts.plain_functions.insert(f.slot);
    for (const auto& blk : f.blocks) for (const auto& in : blk.instrs) {
        if ((in.op != ThinOp::LoadGlobal && in.op != ThinOp::StoreGlobal) || !in.meta.type || !in.meta.type->is_slice) continue;
        uint64_t esz = ir_canonical_value_bytes(in.meta.type->elem.get());
        if (esz == 0 && in.meta.type->elem)
            for (const auto& l : f.struct_layouts) if (l.name == in.meta.type->elem->struct_name) esz = uint64_t(std::max(l.size, 0));
        const int64_t at = in.meta.addend;
        auto it = facts.slice_globals.lower_bound(at - 15);
        bool same = false;
        for (; it != facts.slice_globals.end() && it->first < at + 16; ++it) {
            if (it->first == at && it->second == esz) { same = true; continue; }
            if (err) *err = "thin_ir_ser: provenance: one global is used as two different slices";
            return false;
        }
        if (!same) facts.slice_globals[at] = esz;
    }
    return true;
}

bool verify_thin_ir_memory(const ThinFunction& f, const ThinModuleFacts& facts, std::string* err, uint64_t global_size, bool save_slot_rules) {
    return Fn(f, facts, global_size, save_slot_rules).run(err);
}

} // namespace ember
