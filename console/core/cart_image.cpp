// cart_image.cpp - see cart_image.hpp.
#include "cart_image.hpp"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <map>

#include "load_workers.hpp"

#if defined(EMBER_CART_IMAGES)
namespace ember::console {
namespace {
constexpr char kMagic[8] = {'E', 'M', 'C', 'A', 'R', 'T', 'I', char('0' + kCartImageFormat)};
// A field that is added to one of these structures must be written and read here, too: the sizes are what the code below was written for (64-bit builds; the 32-bit web build has no store).
static_assert(sizeof(void*) != 8 || sizeof(ThinInstr) == 168, "ThinInstr changed: cart_image.cpp writes and reads each of its fields");
static_assert(sizeof(void*) != 8 || sizeof(ThinTerm) == 40 || sizeof(ThinTerm) == 36, "ThinTerm changed: cart_image.cpp writes and reads each of its fields");
enum : uint32_t {
    kDst = 1u << 0, kSrc1 = 1u << 1, kType = 1u << 2, kCol = 1u << 3, kFrame = 1u << 4, kLine = 1u << 5, kImm = 1u << 6,
    kSrc2 = 1u << 7, kWidth = 1u << 8, kLen = 1u << 9, kBase = 1u << 10, kAddend = 1u << 11, kKinds = 1u << 12, kScope = 1u << 13,
    kField = 1u << 14, kFloat = 1u << 15, kSlot = 1u << 16, kNative = 1u << 17, kArgs = 1u << 18, kArgOffs = 1u << 19, kArgTypes = 1u << 20,
    kRet = 1u << 21, kMod = 1u << 22, kTemp = 1u << 23, kTail = 1u << 24, kAll = (1u << 25) - 1
};
uint64_t f64_bits(double v) { uint64_t b; std::memcpy(&b, &v, 8); return b; }
}  // namespace

// ------------------------------------------------------------------ writing
void ImageWriter::str(const std::string& s) {
    const auto it = string_at_.find(s);
    if (it != string_at_.end()) { num(it->second); return; }
    const uint64_t at = strings_.size();
    string_at_.emplace(s, at);
    strings_.push_back(s);
    num(at);
}
uint64_t ImageWriter::type_index(const Type* t) {
    if (!t) return 0;
    const auto it = type_ptr_.find(t);
    if (it != type_ptr_.end()) { if (it->second == 0) refuse("a type that holds itself"); return it->second; }
    type_ptr_[t] = 0;   // (a mark: it is being written)
    const uint64_t elem = type_index(t->elem.get()), ret = type_index(t->recorded_ret.get());
    std::vector<uint64_t> ps;
    for (const auto& p : t->recorded_params) ps.push_back(type_index(p.get()));
    std::vector<uint8_t> keep;
    keep.swap(out_);
    u8(uint8_t(t->prim));
    num(uint64_t(t->is_slice) | uint64_t(t->is_fn_handle) << 1 | uint64_t(t->has_recorded_sig) << 2 | uint64_t(t->is_cross_module_handle) << 3 | uint64_t(t->is_lambda) << 4 | uint64_t(t->is_gc_ref) << 5 |
        uint64_t(t->is_error) << 6 | uint64_t(t->list_ref) << 7);
    str(t->struct_name); str(t->enum_name);
    num(t->array_len); num(elem); num(ret); num(ps.size());
    for (uint64_t p : ps) num(p);
    keep.swap(out_);
    std::string b(keep.begin(), keep.end());
    const auto had = type_at_.find(b);   // (types that read the same are one: nothing asks which of two equal types it was)
    uint64_t at;
    if (had != type_at_.end()) at = had->second;
    else { types_.push_back(b); at = types_.size(); type_at_.emplace(std::move(b), at); }
    type_ptr_[t] = at;
    return at;
}
void ImageWriter::bytes(const std::vector<uint8_t>& v) {
    num(v.size());
    for (size_t i = 0; i < v.size();) {   // zeros, then bytes as they are, in turn
        size_t z = i;
        while (z < v.size() && v[z] == 0) ++z;
        size_t e = z;
        while (e < v.size()) {   // (a run of zeros under eight is not worth two numbers)
            if (v[e] != 0) { ++e; continue; }
            size_t k = e;
            while (k < v.size() && v[k] == 0 && k - e < 8) ++k;
            if (k - e >= 8 || k == v.size()) break;
            e = k;
        }
        num(z - i); num(e - z);
        out_.insert(out_.end(), v.begin() + std::ptrdiff_t(z), v.begin() + std::ptrdiff_t(e));
        i = e;
    }
}
void ImageWriter::fn(const ThinFunction& f) {
    if (f.non_serializable || f.obf_keyed || !f.abs_fixups.empty() || !f.owned_types.empty() || f.ra.enabled || !f.ra.map.empty() || f.ra.num_regs != 0 || f.declared_max_vreg != 0) refuse("the function " + f.name + " is in a state the image has no words for");
    str(f.name); str(f.display_name); snum(f.slot); type(f.ret_type); bytes(f.rodata);
    const ThinFramePlan& p = f.frame;
    snum(p.frame_size); snum(p.rbx_save_offset); snum(p.struct_ret_ptr_offset); snum(p.arg_temps_base); snum(p.next_local_off); snum(p.spill_base); u8(p.returns_struct_by_ptr);
    snum(p.gc_rec_off); snum(p.gc_rec_base_off); snum(p.gc_rec_map_off);
    num(p.tc_scope_parent.size()); for (uint32_t v : p.tc_scope_parent) num(v);
    num(p.params.size()); for (const auto& q : p.params) { str(q.name); type(q.ty); snum(q.off); snum(q.word0); snum(q.nwords); }
    num(p.native_fixup_names.size()); for (const std::string& s : p.native_fixup_names) str(s);
    num(p.gc_ptr_frame_offs.size()); for (int32_t v : p.gc_ptr_frame_offs) snum(v);
    num(p.agg_exts.size()); for (const auto& e : p.agg_exts) { snum(e.off); snum(e.size); }
    num(f.struct_layouts.size());
    for (const ThinStructLayout& s : f.struct_layouts) { str(s.name); snum(s.size); num(s.alignment); num(s.fields.size()); for (const auto& q : s.fields) { str(q.name); snum(q.offset); type(q.ty); } }
    num(f.blocks.size());
    int64_t v0 = 0, line = 0, col = 0;   // registers and places are written as steps from the last ones
    for (const ThinBlock& b : f.blocks) {
        num(b.id); num(b.instrs.size());
        for (const ThinInstr& in : b.instrs) {
            const ThinMeta& m = in.meta;
            if (in.call_allowlist_base != 0) refuse("a call with an allowlist of its own in " + f.name);
            uint32_t k = 0;
            if (in.dst) k |= kDst;
            if (in.src1) k |= kSrc1;
            if (in.src2) k |= kSrc2;
            if (m.type) k |= kType;
            if (int64_t(in.loc.col) != col) k |= kCol;
            if (int64_t(in.loc.line) != line) k |= kLine;
            if (m.frame_off) k |= kFrame;
            if (in.imm.i) k |= kImm;
            if (f64_bits(in.imm.f)) k |= kFloat;
            if (m.width != 8) k |= kWidth;
            if (m.len) k |= kLen;
            if (m.base_kind != AbsFixup::DispatchTableBase) k |= kBase;
            if (m.addend) k |= kAddend;
            if (m.cmp | m.is_unsigned | m.is_f32 | m.range_check | m.trap_reason) k |= kKinds;
            if (in.tc_scope) k |= kScope;
            if (m.field_off) k |= kField;
            if (m.slot != -1) k |= kSlot;
            if (!m.native_name.empty() || in.native_fn) k |= kNative;
            if (!in.args.empty()) k |= kArgs;
            if (!in.arg_frame_offs.empty()) k |= kArgOffs;
            if (!in.arg_types.empty()) k |= kArgTypes;
            if (in.ret_type) k |= kRet;
            if (m.mod_id != -1 || m.cross_module_target_mode) k |= kMod;
            if (m.data_temp_off) k |= kTemp;
            if (in.is_tail_call) k |= kTail;
            num(uint64_t(in.op)); num(k);
            if (k & kDst) { snum(int64_t(in.dst) - v0); v0 = in.dst; }
            if (k & kSrc1) snum(v0 - int64_t(in.src1));
            if (k & kSrc2) snum(v0 - int64_t(in.src2));
            if (k & kType) type(m.type);
            if (k & kLine) { snum(int64_t(in.loc.line) - line); line = in.loc.line; }
            if (k & kCol) { num(in.loc.col); col = in.loc.col; }
            if (k & kFrame) snum(m.frame_off);
            if (k & kImm) snum(in.imm.i);
            if (k & kFloat) f64(in.imm.f);
            if (k & kWidth) snum(m.width);
            if (k & kLen) snum(m.len);
            if (k & kBase) u8(uint8_t(m.base_kind));
            if (k & kAddend) num(m.addend);
            if (k & kKinds) { num(uint64_t(m.cmp) | uint64_t(m.is_unsigned & 1) << 3 | uint64_t(m.is_f32 & 1) << 4 | uint64_t(m.range_check & 1) << 5 | uint64_t(m.trap_reason) << 6); if (m.cmp > 7 || m.is_unsigned > 1 || m.is_f32 > 1 || m.range_check > 1) refuse("a kind out of its range in " + f.name); }
            if (k & kScope) num(in.tc_scope);
            if (k & kField) snum(m.field_off);
            if (k & kSlot) snum(m.slot);
            if (k & kNative) {
                const auto it = natives_.find(m.native_name.str());
                if (it == natives_.end() || it->second.fn_ptr != in.native_fn || !in.native_fn) refuse("the native '" + m.native_name.str() + "' in " + f.name + " is not the one of that name");
                str(m.native_name.str());
            }
            if (k & kArgs) { num(in.args.size()); for (VReg v : in.args) num(v); }
            if (k & kArgOffs) { num(in.arg_frame_offs.size()); for (int32_t v : in.arg_frame_offs) snum(v); }
            if (k & kArgTypes) { num(in.arg_types.size()); for (const Type* t : in.arg_types) type(t); }
            if (k & kRet) type(in.ret_type);
            if (k & kMod) { snum(m.mod_id); u8(m.cross_module_target_mode); }
            if (k & kTemp) snum(m.data_temp_off);
        }
        const ThinTerm& t = b.term;
        u8(uint8_t(t.kind)); num(t.cond); num(t.target); num(t.false_target); num(t.ret); u8(t.trap_reason); str(trap_text_of(t.trap_text)); num(t.tc_scope); num(t.loc.line); num(t.loc.col);
    }
}
void ImageWriter::fns(const std::vector<ThinFunction>& v) {
    fns_begin();
    for (const ThinFunction& f : v) fns_one(f);
    fns_end();
}
void ImageWriter::fns_begin() { before_.swap(out_); fn_len_.clear(); }
void ImageWriter::fns_one(const ThinFunction& f) { const size_t at = out_.size(); fn(f); fn_len_.push_back(out_.size() - at); }
void ImageWriter::fns_end() {
    before_.swap(out_);   // (`before_` holds the functions now)
    num(fn_len_.size());
    for (size_t n : fn_len_) num(n);   // the lengths first: a reader takes the functions on several threads
    out_.insert(out_.end(), before_.begin(), before_.end());
    std::vector<uint8_t>().swap(before_);
}
void ImageWriter::structs(const StructLayoutTable& t) {
    std::map<std::string, const StructLayout*> in_order;
    for (const auto& kv : t) in_order[kv.first] = &kv.second;
    num(in_order.size());
    for (const auto& kv : in_order) {
        const StructLayout& s = *kv.second;
        str(kv.first); snum(s.size); num(s.alignment);
        num(s.field_names.size()); for (const std::string& n : s.field_names) str(n);
        std::map<std::string, StructFieldLayout> fl(s.fields.begin(), s.fields.end());
        num(fl.size()); for (const auto& f : fl) { str(f.first); type(f.second.ty); snum(f.second.offset); }
        u8(s.is_payload_enum); snum(s.tag_size); u8(uint8_t(s.tag_prim)); snum(s.payload_off);
        num(s.variants.size());
        for (const PayloadVariantLayout& v : s.variants) { str(v.name); snum(v.tag); snum(v.payload_size); num(v.fields.size()); for (const auto& f : v.fields) { str(f.name); type(f.ty); snum(f.rel_offset); } }
    }
}
std::vector<uint8_t> ImageWriter::finish() {
    std::vector<uint8_t> body;
    body.swap(out_);
    for (char c : kMagic) out_.push_back(uint8_t(c));
    num(strings_.size());
    for (const std::string& s : strings_) { num(s.size()); out_.insert(out_.end(), s.begin(), s.end()); }
    num(types_.size());
    for (const std::string& s : types_) out_.insert(out_.end(), s.begin(), s.end());
    out_.insert(out_.end(), body.begin(), body.end());
    return std::move(out_);
}

// ------------------------------------------------------------------ reading
uint64_t ImageReader::num() {
    uint64_t v = 0;
    for (int s = 0; s < 64; s += 7) {
        if (p_ >= end_) { fail(); return 0; }
        const uint8_t b = *p_++;
        if (s == 63 && b > 1) { fail(); return 0; }
        v |= uint64_t(b & 127) << s;
        if (b < 128) return v;
    }
    fail();
    return 0;
}
double ImageReader::f64() { const uint64_t b = u64(); double v; std::memcpy(&v, &b, 8); return v; }
uint64_t ImageReader::u64() {
    if (size_t(end_ - p_) < 8) { fail(); return 0; }
    uint64_t v;
    std::memcpy(&v, p_, 8);
    p_ += 8;
    return v;
}
size_t ImageReader::count(size_t least) {
    const uint64_t n = num();
    if (n > uint64_t(end_ - p_) / least) { fail(); return 0; }
    return size_t(n);
}
const std::string& ImageReader::str() {
    static const std::string none;
    const uint64_t i = num();
    if (bad_ || i >= strings().size()) { fail(); return none; }
    return strings()[size_t(i)];
}
std::shared_ptr<Type> ImageReader::type_ref() {
    const uint64_t i = num();
    if (i == 0 || bad_) return nullptr;
    if (i > types().size()) { fail(); return nullptr; }
    return types()[size_t(i - 1)];
}
const Type* ImageReader::type() {
    const uint64_t i = num();
    if (i == 0 || bad_) return nullptr;
    if (i > types().size()) { fail(); return nullptr; }
    return types()[size_t(i - 1)].get();
}
bool ImageReader::open() {
    if (size_t(end_ - p_) < 8 || std::memcmp(p_, kMagic, 8) != 0) { fail(); return false; }
    p_ += 8;
    const size_t ns = count();
    strings_.reserve(ns);
    for (size_t i = 0; i < ns && !bad_; ++i) {
        const size_t n = count();
        if (bad_) return false;
        strings_.emplace_back(reinterpret_cast<const char*>(p_), n);
        p_ += n;
    }
    const size_t nt = count(8);
    types_.reserve(nt);
    for (size_t i = 0; i < nt && !bad_; ++i) {
        auto t = std::make_shared<Type>();
        const uint8_t prim = u8();
        if (prim > uint8_t(Prim::F64)) fail();
        t->prim = Prim(prim);
        const uint64_t k = num();
        if (k > 255) fail();
        t->is_slice = k & 1; t->is_fn_handle = k & 2; t->has_recorded_sig = k & 4; t->is_cross_module_handle = k & 8; t->is_lambda = k & 16; t->is_gc_ref = k & 32; t->is_error = k & 64; t->list_ref = k & 128;
        t->struct_name = str(); t->enum_name = str();
        t->array_len = u32();
        t->elem = type_ref(); t->recorded_ret = type_ref();   // (only types before this one are in the table: no type can hold itself)
        const size_t np = count();
        for (size_t q = 0; q < np && !bad_; ++q) t->recorded_params.push_back(type_ref());
        types_.push_back(std::move(t));
    }
    return !bad_;
}
void ImageReader::bind(const std::unordered_map<std::string, NativeSig>& natives) {
    native_.assign(strings_.size(), nullptr);
    for (size_t i = 0; i < strings_.size(); ++i) { const auto it = natives.find(strings_[i]); if (it != natives.end()) native_[i] = it->second.fn_ptr; }
}
bool ImageReader::bytes(std::vector<uint8_t>& v, size_t most) {
    const uint64_t n = num();
    if (bad_ || n > most) { fail(); return false; }
    v.assign(size_t(n), 0);
    for (size_t i = 0; i < v.size();) {
        const uint64_t z = num(), e = num();
        if (bad_ || z > v.size() - i || e > v.size() - i - z || e > uint64_t(end_ - p_) || z + e == 0) { fail(); return false; }
        i += size_t(z);
        if (e) std::memcpy(v.data() + i, p_, size_t(e));
        p_ += e;
        i += size_t(e);
    }
    return !bad_;
}
bool ImageReader::fn(ThinFunction& f) {
    f.name = str(); f.display_name = str(); f.slot = i32(); f.ret_type = type();
    if (!bytes(f.rodata, size_t(1) << 26)) return false;
    ThinFramePlan& p = f.frame;
    p.frame_size = i32(); p.rbx_save_offset = i32(); p.struct_ret_ptr_offset = i32(); p.arg_temps_base = i32(); p.next_local_off = i32(); p.spill_base = i32(); p.returns_struct_by_ptr = u8() != 0;
    p.gc_rec_off = i32(); p.gc_rec_base_off = i32(); p.gc_rec_map_off = i32();
    size_t n = count(); p.tc_scope_parent.resize(n); for (uint32_t& v : p.tc_scope_parent) v = u32();
    n = count(5); p.params.resize(n); for (auto& q : p.params) { q.name = str(); q.ty = type(); q.off = i32(); q.word0 = i32(); q.nwords = i32(); }
    n = count(); p.native_fixup_names.resize(n); for (std::string& s : p.native_fixup_names) s = str();
    n = count(); p.gc_ptr_frame_offs.resize(n); for (int32_t& v : p.gc_ptr_frame_offs) v = i32();
    n = count(2); p.agg_exts.resize(n); for (auto& e : p.agg_exts) { e.off = i32(); e.size = i32(); }
    n = count(4); f.struct_layouts.resize(n);
    for (ThinStructLayout& s : f.struct_layouts) { s.name = str(); s.size = i32(); s.alignment = u32(); const size_t m = count(3); s.fields.resize(m); for (auto& q : s.fields) { q.name = str(); q.offset = i32(); q.ty = type(); } if (bad_) return false; }
    n = count(12);
    f.blocks.resize(n);
    int64_t v0 = 0, line = 0, col = 0;
    const auto reg = [&](int64_t v) -> VReg { if (v < 0 || v > int64_t(1) << 24) { fail(); return 0; } return VReg(v); };
    for (ThinBlock& b : f.blocks) {
        b.id = u32();
        const size_t ni = count(2);
        if (bad_) return false;
        b.instrs.resize(ni);
        for (ThinInstr& in : b.instrs) {
            ThinMeta& m = in.meta;
            const uint64_t op = num(), k = num();
            if (op > uint64_t(ThinOp::IntOverflowCheck) || k > kAll) { fail(); return false; }
            in.op = ThinOp(op);
            if (k & kDst) { in.dst = reg(v0 + snum()); v0 = in.dst; }
            if (k & kSrc1) in.src1 = reg(v0 - snum());
            if (k & kSrc2) in.src2 = reg(v0 - snum());
            if (k & kType) m.type = type();
            if (k & kLine) { line += snum(); if (line < 0 || line > UINT32_MAX) { fail(); return false; } }
            if (k & kCol) col = u32();
            in.loc.line = uint32_t(line); in.loc.col = uint32_t(col);
            if (k & kFrame) m.frame_off = i32();
            if (k & kImm) in.imm.i = snum();
            if (k & kFloat) in.imm.f = f64();
            if (k & kWidth) m.width = i32();
            if (k & kLen) m.len = i32();
            if (k & kBase) { const uint8_t v = u8(); if (v > uint8_t(AbsFixup::FunctionRodataBase)) { fail(); return false; } m.base_kind = AbsFixup::Kind(v); }
            if (k & kAddend) m.addend = u32();
            if (k & kKinds) { const uint64_t v = num(); if (v >= uint64_t(1) << 14) { fail(); return false; } m.cmp = uint8_t(v & 7); m.is_unsigned = uint8_t(v >> 3 & 1); m.is_f32 = uint8_t(v >> 4 & 1); m.range_check = uint8_t(v >> 5 & 1); m.trap_reason = uint8_t(v >> 6); }
            if (k & kScope) in.tc_scope = u32();
            if (k & kField) m.field_off = i32();
            if (k & kSlot) m.slot = i32();
            if (k & kNative) {
                const uint64_t i = num();
                if (bad_ || i >= strings().size() || !native_at(size_t(i))) { fail(); return false; }   // (this program has no such native)
                m.native_name = strings()[size_t(i)];
                in.native_fn = native_at(size_t(i));
            }
            if (k & kArgs) { const size_t c = count(); in.args.resize(c); for (size_t q = 0; q < c; ++q) in.args[q] = reg(int64_t(std::min<uint64_t>(num(), uint64_t(1) << 40))); }
            if (k & kArgOffs) { const size_t c = count(); in.arg_frame_offs.resize(c); for (size_t q = 0; q < c; ++q) in.arg_frame_offs[q] = i32(); }
            if (k & kArgTypes) { const size_t c = count(); in.arg_types.resize(c); for (size_t q = 0; q < c; ++q) in.arg_types[q] = type(); }
            if (k & kRet) in.ret_type = type();
            if (k & kMod) { m.mod_id = i32(); m.cross_module_target_mode = u8(); }
            if (k & kTemp) m.data_temp_off = i32();
            if (k & kTail) in.is_tail_call = true;
            if (bad_) return false;
        }
        ThinTerm& t = b.term;
        const uint8_t tk = u8();
        if (tk > uint8_t(TermKind::Trap)) { fail(); return false; }
        t.kind = TermKind(tk); t.cond = reg(int64_t(u32())); t.target = u32(); t.false_target = u32(); t.ret = reg(int64_t(u32())); t.trap_reason = u8();
        const std::string& text = str();
        if (!text.empty()) t.trap_text = intern_trap_text(text);
        t.tc_scope = u32(); t.loc.line = u32(); t.loc.col = u32();
        if (bad_) return false;
    }
    return !bad_ && p_ == end_;
}
bool ImageReader::fns(std::vector<ThinFunction>& v, int threads, size_t most_instrs) {
    const size_t n = count();
    std::vector<size_t> at(n + 1, 0);
    for (size_t i = 0; i < n; ++i) { const size_t len = count(); at[i + 1] = at[i] + len; if (bad_ || at[i + 1] > size_t(end_ - p_)) { fail(); return false; } }
    if (bad_ || at[n] > size_t(end_ - p_)) { fail(); return false; }
    v.clear();
    v.resize(n);
    std::atomic<bool> good{true};
    std::atomic<size_t> instrs{0};
    const uint8_t* base = p_;
    const auto one = [&](size_t i) {
        ImageReader r(*this, base + at[i], base + at[i + 1]);
        if (!r.fn(v[i])) { good.store(false, std::memory_order_relaxed); return; }
        size_t c = 0;
        for (const ThinBlock& b : v[i].blocks) c += b.instrs.size();
        if (instrs.fetch_add(c, std::memory_order_relaxed) + c > most_instrs) good.store(false, std::memory_order_relaxed);
    };
    // the longest first, so that no thread starts a long one when the others are done
    std::vector<uint32_t> order(n);
    for (size_t i = 0; i < n; ++i) order[i] = uint32_t(i);
    std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { const size_t x = at[a + 1] - at[a], y = at[b + 1] - at[b]; return x != y ? x > y : a < b; });
    if (!for_each_on(threads, n, [&](size_t i) { one(order[i]); }) || !good.load()) { fail(); return false; }
    p_ = base + at[n];
    return true;
}
bool ImageReader::structs(StructLayoutTable& t) {
    const size_t n = count(8);
    for (size_t i = 0; i < n && !bad_; ++i) {
        StructLayout& s = t[str()];
        s.size = i32(); s.alignment = u32();
        size_t m = count(); for (size_t k = 0; k < m && !bad_; ++k) s.field_names.push_back(str());
        m = count(3); for (size_t k = 0; k < m && !bad_; ++k) { const std::string& name = str(); const Type* ty = type(); s.fields[name] = StructFieldLayout{ty, i32()}; }
        s.is_payload_enum = u8() != 0; s.tag_size = i32();
        const uint8_t prim = u8();
        if (prim > uint8_t(Prim::F64)) { fail(); break; }
        s.tag_prim = Prim(prim); s.payload_off = i32();
        m = count(4);
        for (size_t k = 0; k < m && !bad_; ++k) {
            PayloadVariantLayout v;
            v.name = str(); v.tag = snum(); v.payload_size = i32();
            const size_t q = count(3);
            for (size_t j = 0; j < q && !bad_; ++j) { PayloadVariantFieldLayout fl; fl.name = str(); fl.ty = type(); fl.rel_offset = i32(); v.fields.push_back(std::move(fl)); }
            s.variants.push_back(std::move(v));
        }
    }
    return !bad_;
}

}  // namespace ember::console
#endif
