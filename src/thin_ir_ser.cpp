// thin_ir_ser.cpp — Stage B c1b: the ThinFunction serializer/deserializer.
// See thin_ir_ser.hpp for the ir_blob format + the serialization boundary
// contract + the safety-by-construction principles.

#include "thin_ir_ser.hpp"

#include "context.hpp"            // TRAP_REASON_LAST
#include "thin_ir_mutation.hpp"   // compute_central_max_vreg (single source of truth)

#include <algorithm>
#include <cstdint>  // int64_t for overflow-safe span arithmetic
#include <cstring>   // memcpy for f64 raw bytes
#include <deque>
#include <functional>
#include <limits>
#include <map>
#include <sstream>   // put_type bridges emit_type(ostream&) -> bytes
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ember {

namespace {

// ─── writer-side little-endian emitters (into a vector<uint8_t>) ───

void put_u8(std::vector<uint8_t>& o, uint8_t v) { o.push_back(v); }
void put_u16(std::vector<uint8_t>& o, uint16_t v) {
    o.push_back(static_cast<uint8_t>(v & 0xFFu));
    o.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
}
void put_u32(std::vector<uint8_t>& o, uint32_t v) {
    o.push_back(static_cast<uint8_t>(v & 0xFFu));
    o.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    o.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    o.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}
void put_i32(std::vector<uint8_t>& o, int32_t v) { put_u32(o, static_cast<uint32_t>(v)); }
void put_u64(std::vector<uint8_t>& o, uint64_t v) {
    for (int i = 0; i < 8; ++i)
        o.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFFu));
}
void put_i64(std::vector<uint8_t>& o, int64_t v) { put_u64(o, static_cast<uint64_t>(v)); }
void put_f64(std::vector<uint8_t>& o, double v) {
    uint64_t raw;
    std::memcpy(&raw, &v, sizeof(raw));
    put_u64(o, raw);
}
void put_str(std::vector<uint8_t>& o, const std::string& s) {
    // Caller ensures s.size() <= MAX (checked at the call site).
    o.insert(o.end(), s.begin(), s.end());
}

// A sub-stream for the canonical-type encoding: emit_type writes to an
// ostream, so we bridge through a std::string-backed stringstream, then copy
// the bytes. (em_type_codec's emit_type takes std::ostream&.) This keeps the
// codec the single source of truth for the Type encoding.
void put_type(std::vector<uint8_t>& o, const Type* t) {
    // has_type byte (0 = nullptr, 1 = type follows) is written by the caller.
    if (!t) return;
    std::ostringstream ss;
    emit_type(ss, *t);
    if (ss.fail()) {
        // emit_type refuses a type it cannot encode (a lambda, CX-25) and
        // writes nothing. serialize_thin_function refuses lambda-typed
        // functions first (fn_has_lambda_type); should one get here anyway,
        // write a type header parse_type deterministically rejects (prim
        // 0xFF is out of range) instead of leaving has_type=1 with no type
        // bytes for the reader to misparse.
        const uint8_t bad[8] = {0xFF, 0, 0, 0, 0, 0, 0, 0};
        o.insert(o.end(), bad, bad + 8);
        return;
    }
    std::string s = ss.str();
    o.insert(o.end(), s.begin(), s.end());
}

// ─── reader-side cursor helpers (match em_type_codec.cpp's shape) ───

bool take(const uint8_t*& cur, const uint8_t* end, uint64_t n,
          const uint8_t*& out) {
    uint64_t avail = static_cast<uint64_t>(end - cur);
    if (n > avail) return false;
    out = cur;
    cur += n;
    return true;
}
bool read_u8(const uint8_t*& cur, const uint8_t* end, uint8_t& v) {
    const uint8_t* p = nullptr;
    if (!take(cur, end, 1, p)) return false;
    v = p[0];
    return true;
}
bool read_u16(const uint8_t*& cur, const uint8_t* end, uint16_t& v) {
    const uint8_t* p = nullptr;
    if (!take(cur, end, 2, p)) return false;
    v = static_cast<uint16_t>(p[0]) | static_cast<uint16_t>(p[1]) << 8;
    return true;
}
bool read_u32(const uint8_t*& cur, const uint8_t* end, uint32_t& v) {
    const uint8_t* p = nullptr;
    if (!take(cur, end, 4, p)) return false;
    v = static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 |
        static_cast<uint32_t>(p[2]) << 16 | static_cast<uint32_t>(p[3]) << 24;
    return true;
}
bool read_i32(const uint8_t*& cur, const uint8_t* end, int32_t& v) {
    uint32_t u = 0;
    if (!read_u32(cur, end, u)) return false;
    v = static_cast<int32_t>(u);
    return true;
}
bool read_u64(const uint8_t*& cur, const uint8_t* end, uint64_t& v) {
    const uint8_t* p = nullptr;
    if (!take(cur, end, 8, p)) return false;
    v = 0;
    for (int i = 0; i < 8; ++i)
        v |= static_cast<uint64_t>(p[i]) << (8 * i);
    return true;
}
bool read_i64(const uint8_t*& cur, const uint8_t* end, int64_t& v) {
    uint64_t u = 0;
    if (!read_u64(cur, end, u)) return false;
    v = static_cast<int64_t>(u);
    return true;
}
bool read_f64(const uint8_t*& cur, const uint8_t* end, double& v) {
    uint64_t raw = 0;
    if (!read_u64(cur, end, raw)) return false;
    std::memcpy(&v, &raw, sizeof(v));
    return true;
}

// Read a name: u16 length (checked <= MAX_NAME_SIZE) + bytes. The cursor-based
// parse_type from em_type_codec reads the name internally; this is for the
// non-type names (param names, native_name, native_fixup_names).
bool read_name(const uint8_t*& cur, const uint8_t* end, std::string& out,
               uint32_t max_len, std::string* err, const char* field) {
    uint16_t len = 0;
    if (!read_u16(cur, end, len)) {
        if (err) *err = std::string("thin_ir_ser: truncated ") + field + " length";
        return false;
    }
    if (len > max_len) {
        if (err) *err = std::string("thin_ir_ser: limit: ") + field + " exceeds max length";
        return false;
    }
    const uint8_t* p = nullptr;
    if (!take(cur, end, len, p)) {
        if (err) *err = std::string("thin_ir_ser: truncated ") + field;
        return false;
    }
    out.assign(reinterpret_cast<const char*>(p), len);
    return true;
}

// Read a type: has_type:u8, then parse_type (via em_type_codec) if has_type.
// On success, pushes the reconstructed Type into `owned` and sets `*out_ptr`
// to point at it. Returns false on any parse failure (parse_type already
// validates the canonical-type shape + nesting depth).
bool read_type(const uint8_t*& cur, const uint8_t* end,
               std::vector<std::shared_ptr<Type>>& owned,
               const Type*& out_ptr, std::string* err, const char* field) {
    uint8_t has = 0;
    if (!read_u8(cur, end, has)) {
        if (err) *err = std::string("thin_ir_ser: truncated ") + field + " has_type";
        return false;
    }
    if (has == 0) { out_ptr = nullptr; return true; }
    if (has != 1) {
        if (err) *err = std::string("thin_ir_ser: invalid ") + field + " has_type (must be 0 or 1)";
        return false;
    }
    auto sp = std::make_shared<Type>();
    if (!parse_type(cur, end, *sp, 0, err)) {
        if (err) *err = std::string("thin_ir_ser: ") + *err;
        return false;
    }
    out_ptr = sp.get();
    owned.push_back(std::move(sp));
    return true;
}

// ─── enum range helpers ───

// ThinOp is append-only on disk; keep the deserializer ceiling at the actual
// final enumerator. StoreAddr was appended after CallTargetGuard; the Tier 4
// try/catch ops (TryCatch/CatchCleanup/CatchEntry/Throw) were appended after
// StoreAddr.
constexpr uint16_t THIN_OP_LAST = static_cast<uint16_t>(ThinOp::IntOverflowCheck);
constexpr uint8_t  TERM_KIND_LAST = static_cast<uint8_t>(TermKind::Trap);
constexpr uint8_t  BASE_KIND_LAST = static_cast<uint8_t>(AbsFixup::FunctionRodataBase);

bool valid_width(int32_t w) {
    return w == 0 || w == 1 || w == 2 || w == 4 || w == 8;
}

// IndexAddr's meta.width is the element STRIDE (value_bytes of the element:
// 16 for a slice/lambda element, a struct's layout size, N*elem for a nested
// fixed array), not a load/store width. Both emitters scale the index by any
// positive stride (x86 imul; AArch64 lsl for a power of two, else mul), so an
// honest array of slices or of 12/16/24-byte structs must deserialize. The cap
// keeps the stride far below the int32 range the emitters materialize.
constexpr int32_t IR_MAX_INDEX_STRIDE = int32_t(1) << 24;
bool valid_index_stride(int32_t w) {
    return w >= 0 && w <= IR_MAX_INDEX_STRIDE;
}

// ─── serialize helpers ───

bool ser_name(std::vector<uint8_t>& o, const std::string& s,
              std::string* err, const char* field) {
    if (s.size() > MAX_NAME_SIZE) {
        if (err) *err = std::string("thin_ir_ser: limit: ") + field + " exceeds MAX_NAME_SIZE";
        return false;
    }
    put_u16(o, static_cast<uint16_t>(s.size()));
    put_str(o, s);
    return true;
}

void ser_type(std::vector<uint8_t>& o, const Type* t) {
    put_u8(o, t ? 1u : 0u);
    put_type(o, t);
}

// FX25(b) (round 3): the canonical type codec (em_type_codec) has no lambda
// encoding. A lambda type carries a recorded signature but is not a fn
// handle, so emit_type wrote has_recorded_sig without is_fn_handle and the
// reader rejected the blob ("inconsistent canonical type: recorded
// signature requires function handle"). One such function made the whole v5
// trial load of `ember emit-em` fail, so every function of the module
// shipped as raw native v3 code. Lambda values are not portable in a .em
// (their env is a frame-local allocation), so refuse the FUNCTION here with a
// clear reason instead: emit-em keeps just that function as raw code and the
// rest of the module ships as (metered) IR. This covers lambda-typed IR
// VALUES only (RV-arm64loader-6, round 3b): a function whose DECLARED
// signature has a lambda parameter / return still fails em_writer's
// validate_signature (the codec now says "lambda types are not
// serializable", CX-25), so emit-em of such a module fails as a whole.
bool type_has_lambda(const Type* t, int depth = 0) {
    if (!t || depth > 64) return false;
    if (t->is_lambda) return true;
    if (type_has_lambda(t->elem.get(), depth + 1)) return true;
    if (type_has_lambda(t->recorded_ret.get(), depth + 1)) return true;
    for (const auto& p : t->recorded_params)
        if (type_has_lambda(p.get(), depth + 1)) return true;
    return false;
}
bool fn_has_lambda_type(const ThinFunction& thf) {
    if (type_has_lambda(thf.ret_type)) return true;
    for (const auto& p : thf.frame.params)
        if (type_has_lambda(p.ty)) return true;
    for (const auto& sl : thf.struct_layouts)
        for (const auto& fld : sl.fields)
            if (type_has_lambda(fld.ty)) return true;
    for (const auto& b : thf.blocks)
        for (const auto& in : b.instrs) {
            if (type_has_lambda(in.meta.type) || type_has_lambda(in.ret_type)) return true;
            for (const Type* at : in.arg_types)
                if (type_has_lambda(at)) return true;
        }
    return false;
}

// Compute max_vreg via the CENTRAL enumeration (compute_central_max_vreg in
// thin_ir_mutation.cpp), which includes implicit dst+1 slice/lambda pair
// results, call args, and terminator cond/ret. The serializer declares this
// up front so the deserializer can check every VReg reference in O(1) without
// a pre-scan. The central enumeration is the single source of truth shared
// with ThinIRMutation (fresh-VReg allocation) — the serializer no longer
// carries a private explicit-field-only scanner.
// (Forward-declared via thin_ir_mutation.hpp; defined here as a thin alias.)

} // namespace

// ─── serialize ───

bool serialize_thin_function(const ThinFunction& thf, std::vector<uint8_t>& out,
                             std::string* err) {
    out.clear();
    if (fn_has_lambda_type(thf)) {
        if (err) *err = "thin_ir_ser: a lambda-typed value is not portable in a .em module "
                        "(the canonical type codec has no lambda encoding)";
        return false;
    }

    // Header
    put_u32(out, IR_BLOB_MAGIC);
    put_u16(out, IR_BLOB_VERSION);
    put_i32(out, thf.slot);
    uint32_t max_vreg = compute_central_max_vreg(thf);
    if (max_vreg > IR_MAX_VREGS) {
        if (err) *err = "thin_ir_ser: limit: max_vreg exceeds IR_MAX_VREGS";
        return false;
    }
    put_u32(out, max_vreg);
    if (thf.blocks.size() > IR_MAX_BLOCKS) {
        if (err) *err = "thin_ir_ser: limit: block count exceeds IR_MAX_BLOCKS";
        return false;
    }
    put_u16(out, static_cast<uint16_t>(thf.blocks.size()));
    // ret_type
    ser_type(out, thf.ret_type);

    // Frame plan
    put_i32(out, thf.frame.frame_size);
    put_i32(out, thf.frame.rbx_save_offset);
    put_i32(out, thf.frame.struct_ret_ptr_offset);
    put_i32(out, thf.frame.arg_temps_base);
    put_i32(out, thf.frame.next_local_off);
    put_u8(out, thf.frame.returns_struct_by_ptr ? 1u : 0u);
    if (thf.frame.params.size() > IR_MAX_PARAMS) {
        if (err) *err = "thin_ir_ser: limit: param count exceeds IR_MAX_PARAMS";
        return false;
    }
    put_u16(out, static_cast<uint16_t>(thf.frame.params.size()));
    for (const auto& p : thf.frame.params) {
        if (!ser_name(out, p.name, err, "param name")) return false;
        ser_type(out, p.ty);
        put_i32(out, p.off);
        put_i32(out, p.word0);
        put_i32(out, p.nwords);
    }
    if (thf.frame.native_fixup_names.size() > IR_MAX_NFIXUPS) {
        if (err) *err = "thin_ir_ser: limit: native_fixup_names count exceeds IR_MAX_NFIXUPS";
        return false;
    }
    put_u16(out, static_cast<uint16_t>(thf.frame.native_fixup_names.size()));
    for (const auto& nm : thf.frame.native_fixup_names)
        if (!ser_name(out, nm, err, "native_fixup_name")) return false;

    // v3: precise-GC frame-plan fields — the GC-pointer frame-slot offsets
    // (gc_ptr_frame_offs) + the 24-byte GcFrameRecord region offsets. Stable
    // frame-layout data; the deserializer reconstructs them and the JIT re-
    // derives the runtime GcFrameMap at load time.
    if (thf.frame.gc_ptr_frame_offs.size() > IR_MAX_GC_OFFS) {
        if (err) *err = "thin_ir_ser: limit: gc_ptr_frame_offs count exceeds IR_MAX_GC_OFFS";
        return false;
    }
    put_u32(out, static_cast<uint32_t>(thf.frame.gc_ptr_frame_offs.size()));
    for (int32_t o : thf.frame.gc_ptr_frame_offs) put_i32(out, o);
    put_i32(out, thf.frame.gc_rec_off);
    put_i32(out, thf.frame.gc_rec_base_off);
    put_i32(out, thf.frame.gc_rec_map_off);

    // v4: ABI-complete by-value struct layouts referenced by this function.
    if (thf.struct_layouts.size() > IR_MAX_STRUCT_LAYOUTS) {
        if (err) *err = "thin_ir_ser: limit: struct_layouts count exceeds IR_MAX_STRUCT_LAYOUTS";
        return false;
    }
    put_u16(out, static_cast<uint16_t>(thf.struct_layouts.size()));
    for (const auto& sl : thf.struct_layouts) {
        if (!ser_name(out, sl.name, err, "struct layout name")) return false;
        put_i32(out, sl.size);
        put_u32(out, sl.alignment);
        if (sl.fields.size() > IR_MAX_STRUCT_FIELDS) {
            if (err) *err = "thin_ir_ser: limit: struct field count exceeds IR_MAX_STRUCT_FIELDS";
            return false;
        }
        put_u16(out, static_cast<uint16_t>(sl.fields.size()));
        for (const auto& fld : sl.fields) {
            if (!ser_name(out, fld.name, err, "struct field name")) return false;
            put_i32(out, fld.offset);
            ser_type(out, fld.ty);
        }
    }

    // Rodata
    put_u32(out, static_cast<uint32_t>(thf.rodata.size()));
    out.insert(out.end(), thf.rodata.begin(), thf.rodata.end());

    // Blocks
    for (const auto& blk : thf.blocks) {
        put_u32(out, blk.id);
        if (blk.instrs.size() > IR_MAX_INSTRS) {
            if (err) *err = "thin_ir_ser: limit: instr count exceeds IR_MAX_INSTRS";
            return false;
        }
        put_u16(out, static_cast<uint16_t>(blk.instrs.size()));
        for (const auto& in : blk.instrs) {
            put_u16(out, static_cast<uint16_t>(in.op));
            put_u32(out, in.dst);
            put_u32(out, in.src1);
            put_u32(out, in.src2);
            put_i64(out, in.imm.i);
            put_f64(out, in.imm.f);
            // meta
            put_i32(out, in.meta.frame_off);
            put_i32(out, in.meta.width);
            put_i32(out, in.meta.len);
            put_i32(out, in.meta.slot);
            put_i32(out, in.meta.mod_id);
            put_i32(out, in.meta.field_off);
            put_i32(out, in.meta.data_temp_off);  // v2: StringDecrypt data buffer
            put_u8(out, static_cast<uint8_t>(in.meta.base_kind));
            put_u32(out, in.meta.addend);
            if (!ser_name(out, in.meta.native_name, err, "native_name")) return false;
            ser_type(out, in.meta.type);
            put_u8(out, in.meta.cmp);
            put_u8(out, in.meta.is_unsigned);
            put_u8(out, in.meta.is_f32);
            put_u8(out, in.meta.trap_reason);
            // args
            if (in.args.size() > IR_MAX_ARGS) {
                if (err) *err = "thin_ir_ser: limit: args count exceeds IR_MAX_ARGS";
                return false;
            }
            put_u8(out, static_cast<uint8_t>(in.args.size()));
            for (uint32_t a : in.args) put_u32(out, a);
            // arg_frame_offs
            if (in.arg_frame_offs.size() > IR_MAX_ARGS) {
                if (err) *err = "thin_ir_ser: limit: arg_frame_offs count exceeds IR_MAX_ARGS";
                return false;
            }
            put_u8(out, static_cast<uint8_t>(in.arg_frame_offs.size()));
            for (int32_t o : in.arg_frame_offs) put_i32(out, o);
            // arg_types
            if (in.arg_types.size() > IR_MAX_ARGS) {
                if (err) *err = "thin_ir_ser: limit: arg_types count exceeds IR_MAX_ARGS";
                return false;
            }
            put_u8(out, static_cast<uint8_t>(in.arg_types.size()));
            for (const Type* at : in.arg_types) ser_type(out, at);
            // ret_type
            ser_type(out, in.ret_type);
            // loc
            put_u32(out, in.loc.line);
            put_u32(out, in.loc.col);
        }
        // terminator
        put_u8(out, static_cast<uint8_t>(blk.term.kind));
        put_u32(out, blk.term.cond);
        put_u32(out, blk.term.target);
        put_u32(out, blk.term.false_target);
        put_u32(out, blk.term.ret);
        put_u8(out, blk.term.trap_reason);
    }
    return true;
}

// ─── deserialize ───

// F188: minimum on-disk sizes used to bound counts against the bytes left
// before any reserve(). Conservative floors (the real encodings are larger):
//   block : id u32 + num_instrs u16 + terminator (kind u8 + 4 x u32 + u8) = 24
//   instr : the fixed, version-independent prefix every instruction starts
//           with: op u16 + 3 x u32 + imm_i 8 + imm_f 8 + 6 x i32 meta = 54.
//           (A complete v1 instruction is >= 78 bytes; using the prefix keeps
//           a blob truncated INSIDE its last instruction reporting the exact
//           missing field, e.g. "truncated meta.data_temp_off".)
//   param : name len u16 + has_type u8 + 3 x i32 = 15
constexpr uint64_t IR_MIN_BLOCK_BYTES = 24u;
constexpr uint64_t IR_MIN_INSTR_BYTES = 54u;
constexpr uint64_t IR_MIN_PARAM_BYTES = 15u;

static bool count_fits(const uint8_t* cur, const uint8_t* end, uint64_t count, uint64_t min_bytes) {
    const uint64_t avail = (cur <= end) ? uint64_t(end - cur) : 0u;
    if (count == 0) return true;
    if (min_bytes != 0 && count > ~uint64_t(0) / min_bytes) return false;
    return count * min_bytes <= avail;
}

bool deserialize_thin_function(const uint8_t*& cur, const uint8_t* end,
                               const std::string& name, int32_t slot,
                               ThinFunction& out, std::string* err) {
    // Header
    uint32_t magic = 0;
    if (!read_u32(cur, end, magic)) {
        if (err) *err = "thin_ir_ser: truncated header (magic)";
        return false;
    }
    if (magic != IR_BLOB_MAGIC) {
        if (err) *err = "thin_ir_ser: bad IR blob magic";
        return false;
    }
    uint16_t version = 0;
    if (!read_u16(cur, end, version)) {
        if (err) *err = "thin_ir_ser: truncated header (version)";
        return false;
    }
    // Accept v1 (legacy: no data_temp_off), v2 (data_temp_off; no precise-GC
    // frame-plan fields), v3 (+ precise-GC frame-plan fields), and v4 (current:
    // + struct_layouts). Unknown future versions are rejected (fail-closed).
    if (version != 1 && version != 2 && version != 3 && version != IR_BLOB_VERSION) {
        if (err) *err = "thin_ir_ser: unsupported IR blob version " + std::to_string(version);
        return false;
    }
    int32_t ser_slot = 0;
    if (!read_i32(cur, end, ser_slot)) {
        if (err) *err = "thin_ir_ser: truncated header (slot)";
        return false;
    }
    // The .em container supplies the authoritative slot; the blob's slot is
    // informational. (Semantic validation can cross-check them.)
    uint32_t max_vreg = 0;
    if (!read_u32(cur, end, max_vreg)) {
        if (err) *err = "thin_ir_ser: truncated header (max_vreg)";
        return false;
    }
    if (max_vreg > IR_MAX_VREGS) {
        if (err) *err = "thin_ir_ser: limit: max_vreg exceeds IR_MAX_VREGS";
        return false;
    }
    out.declared_max_vreg = max_vreg;  // stored for validate_thin_function
    uint16_t num_blocks = 0;
    if (!read_u16(cur, end, num_blocks)) {
        if (err) *err = "thin_ir_ser: truncated header (num_blocks)";
        return false;
    }
    if (num_blocks > IR_MAX_BLOCKS) {
        if (err) *err = "thin_ir_ser: limit: num_blocks exceeds IR_MAX_BLOCKS";
        return false;
    }
    if (num_blocks == 0) {
        if (err) *err = "thin_ir_ser: invalid: zero blocks (entry block required)";
        return false;
    }
    // F188: every block occupies >= IR_MIN_BLOCK_BYTES on disk, so a count
    // the remaining blob cannot back is rejected BEFORE reserve() (a 2-byte
    // count would otherwise reserve 65535 * sizeof(ThinBlock)).
    if (!count_fits(cur, end, num_blocks, IR_MIN_BLOCK_BYTES)) {
        if (err) *err = "thin_ir_ser: limit: num_blocks block records cannot fit in blob";
        return false;
    }

    out.name = name;
    out.slot = slot;  // authoritative from the .em container
    out.blocks.clear();
    out.blocks.reserve(num_blocks);
    out.owned_types.clear();

    // ret_type
    if (!read_type(cur, end, out.owned_types, out.ret_type, err, "function ret_type"))
        return false;

    // Frame plan
    if (!read_i32(cur, end, out.frame.frame_size)) { if (err) *err = "thin_ir_ser: truncated frame_size"; return false; }
    if (!read_i32(cur, end, out.frame.rbx_save_offset)) { if (err) *err = "thin_ir_ser: truncated rbx_save_offset"; return false; }
    if (!read_i32(cur, end, out.frame.struct_ret_ptr_offset)) { if (err) *err = "thin_ir_ser: truncated struct_ret_ptr_offset"; return false; }
    if (!read_i32(cur, end, out.frame.arg_temps_base)) { if (err) *err = "thin_ir_ser: truncated arg_temps_base"; return false; }
    if (!read_i32(cur, end, out.frame.next_local_off)) { if (err) *err = "thin_ir_ser: truncated next_local_off"; return false; }
    uint8_t ret_struct_ptr = 0;
    if (!read_u8(cur, end, ret_struct_ptr)) { if (err) *err = "thin_ir_ser: truncated returns_struct_by_ptr"; return false; }
    out.frame.returns_struct_by_ptr = ret_struct_ptr != 0;
    uint16_t num_params = 0;
    if (!read_u16(cur, end, num_params)) { if (err) *err = "thin_ir_ser: truncated num_params"; return false; }
    if (num_params > IR_MAX_PARAMS) { if (err) *err = "thin_ir_ser: limit: num_params exceeds IR_MAX_PARAMS"; return false; }
    if (!count_fits(cur, end, num_params, IR_MIN_PARAM_BYTES)) { if (err) *err = "thin_ir_ser: limit: num_params records cannot fit in blob"; return false; }
    out.frame.params.clear();
    out.frame.params.reserve(num_params);
    for (uint16_t i = 0; i < num_params; ++i) {
        ThinFramePlan::ParamSpill p;
        if (!read_name(cur, end, p.name, MAX_NAME_SIZE, err, "param name")) return false;
        if (!read_type(cur, end, out.owned_types, p.ty, err, "param type")) return false;
        if (!read_i32(cur, end, p.off)) { if (err) *err = "thin_ir_ser: truncated param off"; return false; }
        if (!read_i32(cur, end, p.word0)) { if (err) *err = "thin_ir_ser: truncated param word0"; return false; }
        if (!read_i32(cur, end, p.nwords)) { if (err) *err = "thin_ir_ser: truncated param nwords"; return false; }
        out.frame.params.push_back(std::move(p));
    }
    uint16_t num_nfixups = 0;
    if (!read_u16(cur, end, num_nfixups)) { if (err) *err = "thin_ir_ser: truncated num_native_fixup_names"; return false; }
    if (num_nfixups > IR_MAX_NFIXUPS) { if (err) *err = "thin_ir_ser: limit: num_native_fixup_names exceeds IR_MAX_NFIXUPS"; return false; }
    if (!count_fits(cur, end, num_nfixups, 2u)) { if (err) *err = "thin_ir_ser: limit: native_fixup_names cannot fit in blob"; return false; }
    out.frame.native_fixup_names.clear();
    out.frame.native_fixup_names.reserve(num_nfixups);
    for (uint16_t i = 0; i < num_nfixups; ++i) {
        std::string nm;
        if (!read_name(cur, end, nm, MAX_NAME_SIZE, err, "native_fixup_name")) return false;
        out.frame.native_fixup_names.push_back(std::move(nm));
    }

    // v3: precise-GC frame-plan fields. v1/v2 blobs do NOT carry these — they
    // default to empty/0 (the pre-v3 behavior: no precise GC root scanning).
    if (version >= 3) {
        uint32_t num_gc_offs = 0;
        if (!read_u32(cur, end, num_gc_offs)) { if (err) *err = "thin_ir_ser: truncated num_gc_ptr_frame_offs"; return false; }
        if (num_gc_offs > IR_MAX_GC_OFFS) { if (err) *err = "thin_ir_ser: limit: num_gc_ptr_frame_offs exceeds IR_MAX_GC_OFFS"; return false; }
        if (!count_fits(cur, end, num_gc_offs, 4u)) { if (err) *err = "thin_ir_ser: limit: gc_ptr_frame_offs cannot fit in blob"; return false; }
        out.frame.gc_ptr_frame_offs.clear();
        out.frame.gc_ptr_frame_offs.reserve(num_gc_offs);
        for (uint32_t i = 0; i < num_gc_offs; ++i) {
            int32_t o;
            if (!read_i32(cur, end, o)) { if (err) *err = "thin_ir_ser: truncated gc_ptr_frame_off"; return false; }
            out.frame.gc_ptr_frame_offs.push_back(o);
        }
        if (!read_i32(cur, end, out.frame.gc_rec_off)) { if (err) *err = "thin_ir_ser: truncated gc_rec_off"; return false; }
        if (!read_i32(cur, end, out.frame.gc_rec_base_off)) { if (err) *err = "thin_ir_ser: truncated gc_rec_base_off"; return false; }
        if (!read_i32(cur, end, out.frame.gc_rec_map_off)) { if (err) *err = "thin_ir_ser: truncated gc_rec_map_off"; return false; }
    } else {
        out.frame.gc_ptr_frame_offs.clear();
        out.frame.gc_rec_off = 0;
        out.frame.gc_rec_base_off = 0;
        out.frame.gc_rec_map_off = 0;
    }

    // v4: ABI-complete by-value struct layouts. Legacy v1/v2/v3 blobs carry none.
    out.struct_layouts.clear();
    if (version >= 4) {
        uint16_t num_structs = 0;
        if (!read_u16(cur, end, num_structs)) {
            if (err) *err = "thin_ir_ser: truncated num_struct_layouts";
            return false;
        }
        if (num_structs > IR_MAX_STRUCT_LAYOUTS) {
            if (err) *err = "thin_ir_ser: limit: num_struct_layouts exceeds IR_MAX_STRUCT_LAYOUTS";
            return false;
        }
        if (!count_fits(cur, end, num_structs, 12u)) {
            if (err) *err = "thin_ir_ser: limit: struct_layouts cannot fit in blob";
            return false;
        }
        out.struct_layouts.reserve(num_structs);
        for (uint16_t si = 0; si < num_structs; ++si) {
            ThinStructLayout sl;
            if (!read_name(cur, end, sl.name, MAX_NAME_SIZE, err, "struct layout name")) return false;
            if (!read_i32(cur, end, sl.size)) { if (err) *err = "thin_ir_ser: truncated struct size"; return false; }
            if (!read_u32(cur, end, sl.alignment)) { if (err) *err = "thin_ir_ser: truncated struct alignment"; return false; }
            uint16_t num_fields = 0;
            if (!read_u16(cur, end, num_fields)) { if (err) *err = "thin_ir_ser: truncated struct num_fields"; return false; }
            if (num_fields > IR_MAX_STRUCT_FIELDS) {
                if (err) *err = "thin_ir_ser: limit: struct field count exceeds IR_MAX_STRUCT_FIELDS";
                return false;
            }
            if (!count_fits(cur, end, num_fields, 7u)) {
                if (err) *err = "thin_ir_ser: limit: struct fields cannot fit in blob";
                return false;
            }
            sl.fields.reserve(num_fields);
            for (uint16_t fi = 0; fi < num_fields; ++fi) {
                ThinStructField fld;
                if (!read_name(cur, end, fld.name, MAX_NAME_SIZE, err, "struct field name")) return false;
                if (!read_i32(cur, end, fld.offset)) { if (err) *err = "thin_ir_ser: truncated struct field offset"; return false; }
                if (!read_type(cur, end, out.owned_types, fld.ty, err, "struct field type")) return false;
                sl.fields.push_back(std::move(fld));
            }
            out.struct_layouts.push_back(std::move(sl));
        }
    }

    // Rodata
    uint32_t rodata_len = 0;
    if (!read_u32(cur, end, rodata_len)) { if (err) *err = "thin_ir_ser: truncated rodata_len"; return false; }
    {
        const uint8_t* p = nullptr;
        if (!take(cur, end, rodata_len, p)) {
            if (err) *err = "thin_ir_ser: truncated rodata (rodata_len exceeds remaining blob)";
            return false;
        }
        out.rodata.assign(p, p + rodata_len);
    }

    // Blocks
    for (uint16_t bi = 0; bi < num_blocks; ++bi) {
        ThinBlock blk;
        if (!read_u32(cur, end, blk.id)) { if (err) *err = "thin_ir_ser: truncated block id"; return false; }
        uint16_t num_instrs = 0;
        if (!read_u16(cur, end, num_instrs)) { if (err) *err = "thin_ir_ser: truncated num_instrs"; return false; }
        if (num_instrs > IR_MAX_INSTRS) { if (err) *err = "thin_ir_ser: limit: num_instrs exceeds IR_MAX_INSTRS"; return false; }
        // F188: see num_blocks above (65535 * sizeof(ThinInstr) ~= 14 MB).
        if (!count_fits(cur, end, num_instrs, IR_MIN_INSTR_BYTES)) { if (err) *err = "thin_ir_ser: limit: num_instrs instruction records cannot fit in blob"; return false; }
        blk.instrs.clear();
        blk.instrs.reserve(num_instrs);
        for (uint16_t ii = 0; ii < num_instrs; ++ii) {
            ThinInstr in;
            uint16_t op_raw = 0;
            if (!read_u16(cur, end, op_raw)) { if (err) *err = "thin_ir_ser: truncated instr op"; return false; }
            if (op_raw > THIN_OP_LAST) {
                if (err) *err = "thin_ir_ser: invalid ThinOp ordinal " + std::to_string(op_raw);
                return false;
            }
            in.op = static_cast<ThinOp>(op_raw);
            if (!read_u32(cur, end, in.dst)) { if (err) *err = "thin_ir_ser: truncated instr dst"; return false; }
            if (!read_u32(cur, end, in.src1)) { if (err) *err = "thin_ir_ser: truncated instr src1"; return false; }
            if (!read_u32(cur, end, in.src2)) { if (err) *err = "thin_ir_ser: truncated instr src2"; return false; }
            if (!read_i64(cur, end, in.imm.i)) { if (err) *err = "thin_ir_ser: truncated imm_i"; return false; }
            if (!read_f64(cur, end, in.imm.f)) { if (err) *err = "thin_ir_ser: truncated imm_f"; return false; }
            // meta
            if (!read_i32(cur, end, in.meta.frame_off)) { if (err) *err = "thin_ir_ser: truncated meta.frame_off"; return false; }
            if (!read_i32(cur, end, in.meta.width)) { if (err) *err = "thin_ir_ser: truncated meta.width"; return false; }
            if (in.op == ThinOp::IndexAddr) {
                if (!valid_index_stride(in.meta.width)) { if (err) *err = "thin_ir_ser: invalid IndexAddr stride (meta.width must be 0..2^24)"; return false; }
            } else if (!valid_width(in.meta.width)) { if (err) *err = "thin_ir_ser: invalid meta.width (must be 0/1/2/4/8)"; return false; }
            if (!read_i32(cur, end, in.meta.len)) { if (err) *err = "thin_ir_ser: truncated meta.len"; return false; }
            if (!read_i32(cur, end, in.meta.slot)) { if (err) *err = "thin_ir_ser: truncated meta.slot"; return false; }
            if (!read_i32(cur, end, in.meta.mod_id)) { if (err) *err = "thin_ir_ser: truncated meta.mod_id"; return false; }
            if (!read_i32(cur, end, in.meta.field_off)) { if (err) *err = "thin_ir_ser: truncated meta.field_off"; return false; }
            // v2 adds meta.data_temp_off at this fixed versioned location
            // (the StringDecrypt decrypted-data buffer offset). v1 blobs do
            // NOT carry this field — it defaults to 0 (the pre-v2 behavior).
            if (version >= 2) {
                if (!read_i32(cur, end, in.meta.data_temp_off)) { if (err) *err = "thin_ir_ser: truncated meta.data_temp_off"; return false; }
            } else {
                in.meta.data_temp_off = 0;  // v1: no data_temp_off field
            }
            uint8_t base_kind_raw = 0;
            if (!read_u8(cur, end, base_kind_raw)) { if (err) *err = "thin_ir_ser: truncated meta.base_kind"; return false; }
            if (base_kind_raw > BASE_KIND_LAST) { if (err) *err = "thin_ir_ser: invalid meta.base_kind ordinal"; return false; }
            in.meta.base_kind = static_cast<AbsFixup::Kind>(base_kind_raw);
            if (!read_u32(cur, end, in.meta.addend)) { if (err) *err = "thin_ir_ser: truncated meta.addend"; return false; }
            std::string native_name;
            if (!read_name(cur, end, native_name, MAX_NAME_SIZE, err, "native_name")) return false;
            in.meta.native_name = native_name;
            if (!read_type(cur, end, out.owned_types, in.meta.type, err, "meta.type")) return false;
            if (!read_u8(cur, end, in.meta.cmp)) { if (err) *err = "thin_ir_ser: truncated meta.cmp"; return false; }
            if (!read_u8(cur, end, in.meta.is_unsigned)) { if (err) *err = "thin_ir_ser: truncated meta.is_unsigned"; return false; }
            if (!read_u8(cur, end, in.meta.is_f32)) { if (err) *err = "thin_ir_ser: truncated meta.is_f32"; return false; }
            if (!read_u8(cur, end, in.meta.trap_reason)) { if (err) *err = "thin_ir_ser: truncated meta.trap_reason"; return false; }
            if (in.meta.trap_reason > TRAP_REASON_LAST) { if (err) *err = "thin_ir_ser: invalid trap_reason ordinal"; return false; }
            // args
            uint8_t num_args = 0;
            if (!read_u8(cur, end, num_args)) { if (err) *err = "thin_ir_ser: truncated num_args"; return false; }
            in.args.clear(); in.args.reserve(num_args);
            for (uint8_t ai = 0; ai < num_args; ++ai) {
                uint32_t a = 0;
                if (!read_u32(cur, end, a)) { if (err) *err = "thin_ir_ser: truncated args entry"; return false; }
                in.args.push_back(a);
            }
            // arg_frame_offs
            uint8_t num_afo = 0;
            if (!read_u8(cur, end, num_afo)) { if (err) *err = "thin_ir_ser: truncated num_arg_frame_offs"; return false; }
            in.arg_frame_offs.clear(); in.arg_frame_offs.reserve(num_afo);
            for (uint8_t ai = 0; ai < num_afo; ++ai) {
                int32_t o = 0;
                if (!read_i32(cur, end, o)) { if (err) *err = "thin_ir_ser: truncated arg_frame_offs entry"; return false; }
                in.arg_frame_offs.push_back(o);
            }
            // arg_types
            uint8_t num_at = 0;
            if (!read_u8(cur, end, num_at)) { if (err) *err = "thin_ir_ser: truncated num_arg_types"; return false; }
            in.arg_types.clear(); in.arg_types.reserve(num_at);
            for (uint8_t ai = 0; ai < num_at; ++ai) {
                const Type* at = nullptr;
                if (!read_type(cur, end, out.owned_types, at, err, "arg_type")) return false;
                in.arg_types.push_back(at);
            }
            // ret_type
            if (!read_type(cur, end, out.owned_types, in.ret_type, err, "instr ret_type")) return false;
            // loc
            if (!read_u32(cur, end, in.loc.line)) { if (err) *err = "thin_ir_ser: truncated loc.line"; return false; }
            if (!read_u32(cur, end, in.loc.col)) { if (err) *err = "thin_ir_ser: truncated loc.col"; return false; }
            blk.instrs.push_back(std::move(in));
        }
        // terminator
        uint8_t term_kind_raw = 0;
        if (!read_u8(cur, end, term_kind_raw)) { if (err) *err = "thin_ir_ser: truncated term_kind"; return false; }
        if (term_kind_raw > TERM_KIND_LAST) { if (err) *err = "thin_ir_ser: invalid TermKind ordinal"; return false; }
        blk.term.kind = static_cast<TermKind>(term_kind_raw);
        if (!read_u32(cur, end, blk.term.cond)) { if (err) *err = "thin_ir_ser: truncated term.cond"; return false; }
        if (!read_u32(cur, end, blk.term.target)) { if (err) *err = "thin_ir_ser: truncated term.target"; return false; }
        if (!read_u32(cur, end, blk.term.false_target)) { if (err) *err = "thin_ir_ser: truncated term.false_target"; return false; }
        if (!read_u32(cur, end, blk.term.ret)) { if (err) *err = "thin_ir_ser: truncated term.ret"; return false; }
        if (!read_u8(cur, end, blk.term.trap_reason)) { if (err) *err = "thin_ir_ser: truncated term.trap_reason"; return false; }
        if (blk.term.trap_reason > TRAP_REASON_LAST) { if (err) *err = "thin_ir_ser: invalid trap_reason ordinal"; return false; }
        out.blocks.push_back(std::move(blk));
    }

    // non_serializable stays false (the serializer is only called on
    // serializable functions; non-serializable fns ship raw-x86 via is_ir=0).
    out.non_serializable = false;
    out.non_serializable_reason.clear();
    out.abs_fixups.clear();  // populated by emit_x64 at load time

    // ─── v1 compatibility safety rule ───
    // A v1 blob does not carry meta.data_temp_off; it defaults to 0. The
    // emit fallback (data_temp_off != 0 ? data_temp_off : frame_off) then uses
    // frame_off as the decrypted-data buffer, which OVERLAPS the slice result
    // slot (also at frame_off). The XOR loop writes len bytes to frame_off,
    // then the slice result {ptr,len} overwrites the first 16 bytes of that
    // buffer — the decrypted data is corrupted and the slice ptr points into
    // the corrupted region. This is ALWAYS unsafe for a v1 StringDecrypt
    // (the data and slice regions can never be proven nonoverlapping when
    // data_temp_off defaults to 0). Reject such blobs with a format
    // diagnostic rather than allowing them through to emit (plan §7.7: "a
    // v1 StringDecrypt whose buffer/result layout cannot be proven
    // nonoverlapping is rejected with a format diagnostic rather than emitted").
    if (version == 1) {
        for (const auto& blk : out.blocks) {
            for (const auto& in : blk.instrs) {
                if (in.op == ThinOp::StringDecrypt) {
                    if (err) *err = "thin_ir_ser: incompatible v1 blob: StringDecrypt "
                                   "requires data_temp_off (added in v2) for a safe "
                                   "nonoverlapping data/slice layout; v1 default "
                                   "data_temp_off=0 overlaps the slice result slot";
                    return false;
                }
            }
        }
    }

    return true;
}

// ─── frame-plan full-span validation (Finding C, EM_FORMAT_RED_TEAM 2026-07-11) ───
//
// emit_x64's prologue + param-spill write to [rbp + off] using three frame-plan
// offsets the deserialized ThinFunction carries verbatim:
//   - frame.rbx_save_offset       (prologue: store rbx; an 8-byte spill)
//   - frame.struct_ret_ptr_offset  (param-spill: store the hidden return pointer
//                                   rcx; an 8-byte spill, gated on
//                                   returns_struct_by_ptr && off != 0)
//   - frame.params[].off           (param-spill: store the caller-supplied
//                                   argument registers rcx/rdx/r8/r9; a
//                                   multi-word spill spanning [off, off+nwords*8))
// The Finding A fix range-checked instr.meta.frame_off but NOT these frame-plan
// offsets. A hand-crafted v5 IR module (is_ir=1, accepted in dev mode) can set
// params[0].off = +8 so emit_param_spills writes rcx (the caller-controlled
// first argument) to [rbp+8] = the return address — the same return-address-
// overwrite primitive as Finding A, via a sibling unvalidated offset. This
// helper closes it by requiring the FULL write span to stay within the stack
// frame and strictly below rbp.
//
// The frame occupies [rbp - frame_size, rbp); in offset terms [-frame_size, 0).
// [rbp+0] = saved rbp, [rbp+8] = the return address (the prologue always does
// `push rbp; mov rbp, rsp` regardless of frame_size, so those slots always
// exist). Any byte of the write span reaching offset >= 0 overwrites saved
// rbp / the return address. The span [off, off+span) must therefore satisfy:
//   - off < 0            (a non-negative off is the Finding C exploit: a
//                         positive off spills an argument register into the
//                         saved-rbp / return-address slots)
//   - off + span <= 0    (the FULL multi-word span stays strictly below rbp — a
//                         base-offset-only check would miss a short-negative
//                         base whose multi-word extent reaches the return
//                         address, e.g. a 2-word slice spill at off=-8 spans
//                         [-8, +8) and overwrites [rbp+0] and [rbp+8])
//   - off >= -frame_size (the span low end is within the allocated frame — a
//                         write below the frame is a below-rsp write into
//                         unallocated stack, a DoS.) frame_size == 0 is the
//                         hand-crafted leaf-with-no-frame case pinned by
//                         thin_ir_ser_test case A3: it still carries the
//                         rbx/x20 save slot, which the emitters place in the
//                         first 16-byte frame unit (emit_arm64's plan_frame
//                         grows frame_total to round16(-rbx_save_offset)).
//                         For frame_size == 0 the low end is therefore
//                         -16, not unbounded (RC51 / RX2(a), round 3: the old
//                         rule skipped the bound and accepted rbx_save_offset
//                         -1048576 with frame_size 0, i.e. a callee-saved
//                         register spill 1 MiB below the stack pointer).
// All arithmetic is done in int64_t so an attacker-controlled offset/span
// cannot overflow int32 and bypass the bounds (the MAINTENANCE_LOG's
// "overflow-safe offset/span helpers" requirement).
//
// Only rbx_save_offset uses this helper (it is the one frame-plan write a
// frame_size == 0 leaf legitimately carries). struct_ret_ptr_offset and
// params[].off use the always-bounded instr_frame_span_ok below: a param
// spill needs an allocated frame.
static bool frame_plan_span_ok(int64_t off, int64_t span, int32_t frame_size) {
    if (off >= 0) return false;            // off must be rbp-negative
    int64_t end = off + span;              // overflow-safe in int64
    if (end > 0) return false;             // full span must stay below rbp
    // within frame; a frameless leaf (frame_size 0) gets one 16-byte unit.
    const int64_t low = (frame_size > 0) ? int64_t(frame_size) : int64_t(16);
    if (off < -low) return false;
    return true;
}

// RC51 / RV10 / RX2(b), round 3: the prologue spills a callee-saved register
// (rbx on x86-64, x20 on AArch64) to [fp + rbx_save_offset, +8) and the
// epilogue (and the x86 catch path) reloads it from there. That slot lies
// INSIDE [-frame_size, 0), so the span checks alone accepted an IR data
// access to it: a StoreFrame / def spill / CopyBytes / param spill at
// rbx_save_offset made the epilogue hand a script-chosen value back to the
// caller as its callee-saved register (an x20 = 0x4141414141414141 host
// return was demonstrated through `ember_cli run --load-em`), and a load
// from it leaked the caller's register. Lowered IR always reserves the slot
// first (thin_lower: rbx_save_offset = -8, every local / param / GC record
// below it) and thin_ir_mutation treats it as a barrier region, so no
// honest access overlaps it. Every frame access the validator models must
// therefore stay disjoint from [rbx_save_offset, rbx_save_offset + 8).
// A zero-length span touches nothing.
static bool overlaps_save_slot(int64_t off, int64_t span, int64_t save_off) {
    if (span <= 0) return false;
    return off < save_off + 8 && save_off < off + span;  // int64: no overflow
}

// ─── instr-level rbp-relative full-span validation (Finding C residual) ───
//
// Finding A range-checked instr.meta.frame_off's BASE offset (off in
// [-frame_size, 0)) but NOT the actual read/write SPAN emit_x64 performs at
// [rbp + off]. A producing op with frame_off = -1 writes 8 bytes to
// [rbp-1, rbp+7) and overwrites saved rbp / the return address even though
// the base offset -1 is in range. The same short-negative-base primitive
// applies to every rbp-relative access: slice stores (16 bytes), F32 stores
// (4 bytes), CopyBytes (len bytes), StringDecrypt's data buffer (len bytes)
// and slice-result slot (16 bytes), and the struct-by-value call-arg /
// struct-return-dest frame offsets in ThinInstr::arg_frame_offs.
//
// This helper is the instr-level analogue of frame_plan_span_ok with ONE
// difference: the low-end bound (off >= -frame_size) is ALWAYS applied, even
// when frame_size == 0. A non-zero instr frame_off with no allocated frame
// (frame_size == 0) is always malformed — unlike the frame-plan offsets
// (rbx_save=-8 etc., which every leaf function carries and which case A3
// pins as legitimate), an instr frame_off is a per-instruction slot that a
// leaf-with-no-frame must not have. So when frame_size == 0 the low-end bound
// becomes `off >= 0`, which (combined with `off < 0`) rejects every non-zero
// off — exactly Finding A's cases A1 (+8) and A2 (-8).
//
// Rule: the FULL span [off, off+span) must lie within [-frame_size, 0):
//   - off < 0            (a non-negative off overwrites saved rbp / return addr)
//   - off + span <= 0    (the full multi-byte span stays strictly below rbp —
//                         catches a short-negative base whose extent reaches
//                         [rbp+0]/[rbp+8], e.g. an 8-byte store at off=-1
//                         spans [-1, +7); a 16-byte slice store at off=-8
//                         spans [-8, +8))
//   - off >= -frame_size (the low end is within the allocated frame — a write
//                         below the frame is a below-rsp write, DoS. ALWAYS
//                         applied; when frame_size == 0 this rejects every
//                         non-zero off.)
// All arithmetic in int64_t (no int32 overflow on attacker-controlled spans).
// validate_thin_function never calls this directly: its frame_ok lambda adds
// the rbx/x20 save-slot rule (overlaps_save_slot) on top.
static bool instr_frame_span_ok(int64_t off, int64_t span, int32_t frame_size) {
    if (off >= 0) return false;            // off must be rbp-negative
    int64_t end = off + span;              // overflow-safe in int64
    if (end > 0) return false;             // full span must stay below rbp
    if (off < -int64_t(frame_size)) return false;  // within frame (always)
    return true;
}

// ─── save-slot spans (RC51 / RX2(b), round 3) ───
//
// The save-slot rule needs the bytes an access really WRITES, or really lets
// the program OBSERVE, because honest lowering packs narrow data right under
// the slot (a 1-byte struct at -9, a 12-byte struct param at -20, ...). The
// frame-bound spans above are deliberately conservative upper bounds (an
// int LoadFrame is 8 bytes, a param is max(type, nwords*8)); used for the
// slot they would reject honest modules. Two refinements, both mirroring
// what BOTH JIT emitters do for loaded IR (re-emitted with an EMPTY struct
// layout table):
//
// (1) A LoadFrame from the frame (src1 == 0) of an integer type loads a
//     qword and then normalizes it by meta.type (normalize_rax /
//     normalize_x9): a plain bool keeps 1 byte, an iN/uN keeps N/8 bytes.
//     The LOAD itself discards the other bytes of the qword. Floats load
//     exactly 4/8, pairs 16. A type the emitters do not normalize (null, fn
//     handle, struct-named handle, anything else) exposes all 8 bytes.
//     CAVEAT (RV-arm64loader-5, round 3b): both emitters home the loaded
//     VReg AT frame_off, so the narrowing holds only while every later
//     reload of that home respects the recorded type. load_int_vreg
//     re-normalizes; the raw float / pair-word reloads did not, so a bool
//     at -9 reused as an f64 or a pair's second word read 7 bytes of the
//     saved rbx/x20. Both emitters now fail such a raw reload closed:
//     emit_arm64 checks each word's home type (require_raw_home_bytes);
//     emit_x64 checks the home type and that the bytes it reads (a pair's
//     second word at head + 8, an explicit two-word call operand) stay
//     clear of the save slots and [rbp+0] (require_no_saved_reg_bytes).
static int64_t frame_load_observed_span(const Type* ty) {
    if (!ty) return 8;
    if (ty->is_slice || ty->is_lambda) return 16;
    if (ty->is_float()) return ty->prim == Prim::F32 ? 4 : 8;
    if (ty->array_len != 0 || !ty->struct_name.empty() || ty->is_fn_handle) return 8;
    if (ty->prim == Prim::Bool) return 1;
    if (!ty->is_int()) return 8;
    switch (ty->prim) {
    case Prim::I8: case Prim::U8: return 1;
    case Prim::I16: case Prim::U16: return 2;
    case Prim::I32: case Prim::U32: return 4;
    default: return 8;
    }
}
// (2) A parameter spill at load time: with no struct layouts a by-value
//     struct is not a registered struct on either emitter, so it spills as
//     ONE 8-byte GP word (exactly like an int); a slice/lambda spills 16; a
//     fixed array spills its byte size on AArch64 (AAPCS64 composite / HFA
//     members / indirect copy, sizes from an empty layout table: an unknown
//     struct element counts 8) and one 8-byte word on x86-64. p.nwords plays
//     no part in the load-time spill. Saturates (a huge array then simply
//     overlaps and is rejected).
static int64_t load_time_value_bytes(const Type* t, int depth = 0) {
    if (!t || depth > 64) return 8;
    if (t->is_slice || t->is_lambda) return 16;
    if (t->array_len > 0) {
        const int64_t e = load_time_value_bytes(t->elem.get(), depth + 1);
        const int64_t cap = int64_t(1) << 40;
        if (e > 0 && int64_t(t->array_len) > cap / e) return cap;
        return int64_t(t->array_len) * e;
    }
    switch (t->prim) {
    case Prim::Bool: case Prim::I8: case Prim::U8: return 1;
    case Prim::I16: case Prim::U16: return 2;
    case Prim::I32: case Prim::U32: case Prim::F32: return 4;
    default: return 8;   // i64/u64/f64, handles, an unknown (layout-less) struct
    }
}
static int64_t load_time_param_spill_span(const Type* t) {
    if (t && (t->is_slice || t->is_lambda)) return 16;
    if (t && t->array_len > 0) {
        const int64_t b = load_time_value_bytes(t);
        return b > 8 ? b : 8;
    }
    return 8;
}

// The byte span of a producing op's dst spill / a StoreFrame's stored value /
// a LoadFrame's loaded value at [rbp + frame_off], derived from the exact
// emit behavior in src/thin_emit.cpp:
//   - slice type (ConstStringRef / StringDecrypt result / Move / StoreFrame /
//     LoadFrame / call slice result): store_reg_mem(rbp, off, rax) +
//     store_reg_mem(rbp, off+8, rdx) = 16 bytes ({ptr, len}).
//   - float: both emitters pick the store/load width from the TYPE
//     (store_xmm0_to_rbp / pin_float_dst: F64 -> 8 bytes, F32 -> 4), while
//     ConstFloat materializes its immediate by meta.is_f32. The span is 4
//     only when both say F32, else 8 (round 3: an F64 def with is_f32 = 1
//     at frame_off -4 was validated as [-4, 0) but stored 8 bytes,
//     reaching the saved frame pointer on x86-64).
//   - lambda: a {fn, env} pair, 16 bytes like a slice.
//   - int/bool: store_rax_to_rbp / pin_int_dst = mov [rbp+off], rax = 8 bytes
//     (a full qword store; narrow int values are normalized then stored as a
//     full qword, EXCEPT StoreFrame's packed-field path which stores `width`
//     bytes — handled by the caller via the narrow_field flag).
// `narrow_field` selects the StoreFrame packed-field span (meta.width bytes)
// instead of the default 8-byte int store.
static int64_t dst_spill_span(const Type* ty, uint8_t is_f32, bool narrow_field,
                              int32_t width) {
    if (ty && (ty->is_slice || ty->is_lambda)) return 16;
    if (ty && ty->is_float()) return (is_f32 != 0 && ty->prim == Prim::F32) ? 4 : 8;
    if (narrow_field) return (width > 0 && width <= 8) ? int64_t(width) : 8;
    return 8;  // int/bool default: full qword store
}

// StructLitInit / ArrayLitInit int path (R3-2, round-3 repair): both
// emitters ignore meta.width there and store w = value_bytes(meta.type)
// bytes (thin_emit_arm64.cpp store_x9_elem(.., w < 8 ? w : 8);
// thin_emit.cpp store_rax_elem(.., w) for w < 8, a qword otherwise). The
// load-time re-emit has no struct layouts, so w is load_time_value_bytes,
// and x86's store_rax_elem falls back to a FULL qword for any width other
// than 1/2/4 (a [u8;3] field stores 8 bytes). A null type is 8. Under the
// JIT's real layouts a registered struct field is at most 8 bytes too, so 8
// bounds every case except an exact 1/2/4 primitive.
static int64_t lit_init_int_store_span(const Type* ty) {
    const int64_t b = load_time_value_bytes(ty);
    return (b == 1 || b == 2 || b == 4) ? b : 8;
}

// ─── globals-block displacement validation (F119 / K2 loader side) ───
//
// LoadGlobal / StoreGlobal (always globals-relative), and CopyBytes /
// IndexAddr / MakeSlice carrying base_kind == GlobalsBase, address
// [globals_base + displacement]. Both emitters take the u32 displacement
// verbatim and sign-convert it to int32, so an unchecked addend reads/writes
// host memory within +/-2 GiB of the globals block. The access SPAN used here
// is the maximum either emitter performs for the op:
//   - slice / lambda pair             : 16 bytes
//   - float                           : 4 (F32) / 8 (F64)
//   - integer                         : meta.width when 1/2/4 (both emitters
//                                       honor a narrow meta.width), else 8
//   - StoreGlobal with no meta.type   : REJECTED (K2-STOREGLOBAL-NULLTYPE /
//                                       RC42). The emitters fall back to the
//                                       source VReg's type; for a slice/lambda
//                                       pair the base-relative rebase of word0
//                                       is then ambiguous (the interpreter
//                                       stores it absolute, a typed LoadGlobal
//                                       adds globals_base back). The lowering
//                                       sets meta.type on every StoreGlobal, so
//                                       loaded IR must too.
//   - CopyBytes global side           : meta.len (must be >= 0)
//   - IndexAddr base                  : the base itself must lie inside the
//                                       block (the index is BoundsCheck's job)
//   - MakeSlice                       : addend + len * elem_size (elem_size
//                                       is the canonical element size, or 1
//                                       when the element is a struct whose
//                                       layout the loader does not have)
// Every displacement must be < 2^31 (the emitters' int32 view) and the span
// [off, off + span) must lie within [0, global_size). A module with no globals
// block (global_size == 0) admits no GlobalsBase access at all.

// Canonical byte size of a value of type `t` without a struct layout table;
// 0 = unknown (a by-value struct, or an array of one).
uint64_t ir_canonical_value_bytes(const Type* t) {
    if (!t) return 0;
    if (t->is_slice || t->is_lambda) return 16;
    if (t->array_len > 0) {
        const uint64_t e = ir_canonical_value_bytes(t->elem.get());
        if (e == 0) return 0;
        // Saturate (a nested array of arrays can exceed 64 bits); a saturated
        // size never fits a globals block, so the range checks fail closed.
        if (e > ~uint64_t(0) / uint64_t(t->array_len)) return ~uint64_t(0);
        return uint64_t(t->array_len) * e;
    }
    if (!t->struct_name.empty() && !t->is_fn_handle) {
        // Opaque word-sized handle types (e.g. `string`) carry a scalar prim;
        // a registered by-value struct carries Prim::Void (unknown layout).
        if (t->prim == Prim::Void) return 0;
    }
    switch (t->prim) {
    case Prim::Bool: case Prim::I8: case Prim::U8: return 1;
    case Prim::I16: case Prim::U16: return 2;
    case Prim::I32: case Prim::U32: case Prim::F32: return 4;
    case Prim::I64: case Prim::U64: case Prim::F64: return 8;
    default: return 0;
    }
}

static bool global_span_ok(uint64_t off, uint64_t span, uint64_t global_size) {
    if (global_size == 0) return false;              // no block: nothing is addressable
    if (off >= (uint64_t(1) << 31)) return false;    // emitters sign-convert to int32
    if (span > global_size) return false;
    return off <= global_size - span;                // off + span <= global_size, no wrap
}

static int64_t global_scalar_span(const Type* ty, int32_t width) {
    if (ty && (ty->is_slice || ty->is_lambda)) return 16;
    if (ty && ty->is_float()) return ty->prim == Prim::F32 ? 4 : 8;
    if (width == 1 || width == 2 || width == 4) return width;
    return 8;
}

static bool validate_global_access(const ThinInstr& in, uint64_t global_size, std::string* err) {
    const bool gb = in.meta.base_kind == AbsFixup::GlobalsBase;
    switch (in.op) {
    case ThinOp::LoadGlobal:
    case ThinOp::StoreGlobal: {
        // RC42 (K2-STOREGLOBAL-NULLTYPE): a StoreGlobal must say what it
        // stores. Without meta.type the store's width and whether a pair's
        // word0 is rebased against globals_base come from the source VReg's
        // inferred type, so an image could store an ABSOLUTE slice pointer
        // that a slice-typed LoadGlobal later turns into ptr + globals_base
        // (a wild pointer with a valid length). Both JIT emitters refuse that
        // shape too; reject it here, before any executable page.
        if (in.op == ThinOp::StoreGlobal && !in.meta.type) {
            if (err) *err = "thin_ir_ser: validate: StoreGlobal with no meta.type (the stored "
                           "width and the slice base-relative rebase would be inferred from the "
                           "source VReg; loaded IR must type every global store)";
            return false;
        }
        const int64_t span = global_scalar_span(in.meta.type, in.meta.width);
        if (!global_span_ok(in.meta.addend, uint64_t(span), global_size)) {
            if (err) *err = std::string("thin_ir_ser: validate: ") +
                           (in.op == ThinOp::LoadGlobal ? "LoadGlobal" : "StoreGlobal") +
                           " displacement " + std::to_string(in.meta.addend) + " (+" +
                           std::to_string(span) + ") outside the " +
                           std::to_string(global_size) + "-byte globals block";
            return false;
        }
        return true;
    }
    case ThinOp::CopyBytes: {
        if (!gb) return true;
        // Same side derivation as both emitters (thin_emit / thin_emit_arm64).
        const bool dst_is_vreg = in.dst != 0;
        const bool src_is_global = dst_is_vreg || in.src1 == 0;
        const int64_t off = src_is_global ? int64_t(in.meta.field_off) : int64_t(in.meta.frame_off);
        if (in.meta.len < 0 || off < 0 ||
            !global_span_ok(uint64_t(off), uint64_t(in.meta.len), global_size)) {
            if (err) *err = "thin_ir_ser: validate: CopyBytes globals-side range [" +
                           std::to_string(off) + ", +" + std::to_string(in.meta.len) +
                           ") outside the " + std::to_string(global_size) + "-byte globals block";
            return false;
        }
        return true;
    }
    case ThinOp::IndexAddr:
        if (!gb) return true;
        // The element base must start inside the block (BoundsCheck bounds the
        // index; a zero-length tail array is not addressable).
        if (!global_span_ok(in.meta.addend, 1, global_size)) {
            if (err) *err = "thin_ir_ser: validate: IndexAddr globals base " +
                           std::to_string(in.meta.addend) + " outside the " +
                           std::to_string(global_size) + "-byte globals block";
            return false;
        }
        return true;
    case ThinOp::MakeSlice: {
        if (!gb) return true;
        uint64_t esz = 1;
        if (in.meta.type && in.meta.type->elem) {
            const uint64_t e = ir_canonical_value_bytes(in.meta.type->elem.get());
            if (e != 0) esz = e;
        }
        bool ok = in.meta.len >= 0;
        uint64_t bytes = 0;
        if (ok) {
            const uint64_t n = uint64_t(in.meta.len);
            ok = n <= ~uint64_t(0) / esz;
            if (ok) bytes = n * esz;
        }
        ok = ok && global_span_ok(in.meta.addend, bytes, global_size);
        if (!ok) {
            if (err) *err = "thin_ir_ser: validate: MakeSlice over globals [" +
                           std::to_string(in.meta.addend) + ", len " + std::to_string(in.meta.len) +
                           ") outside the " + std::to_string(global_size) + "-byte globals block";
            return false;
        }
        return true;
    }
    default:
        break;
    }
    // Any other op that names the globals block as a base is not a
    // globals-relative access in either emitter; nothing to range-check.
    return true;
}

// ─── semantic validation ───

bool validate_thin_function(const ThinFunction& thf, std::string* err,
                            uint32_t dispatch_size,
                            uint32_t registry_size,
                            const int64_t* cross_module_slot_counts,
                            bool skip_cross_module_range,
                            uint64_t global_size,
                            bool save_slot_rules) {
    const uint32_t num_blocks = static_cast<uint32_t>(thf.blocks.size());
    if (num_blocks == 0) {
        if (err) *err = "thin_ir_ser: validate: zero blocks";
        return false;
    }
    // Block 0 is entry.
    if (thf.blocks[0].id != 0) {
        if (err) *err = "thin_ir_ser: validate: entry block id != 0";
        return false;
    }
    // F-struct (blob v4): validate carried by-value struct layouts BEFORE any
    // frame-span check uses them. Enforce unique names, bounded size/alignment,
    // acyclic nested struct graph, and every field fitting within [0, size].
    std::unordered_map<std::string, const ThinStructLayout*> sl_map;
    if (!thf.struct_layouts.empty()) {
        if (thf.struct_layouts.size() > IR_MAX_STRUCT_LAYOUTS) {
            if (err) *err = "thin_ir_ser: validate: too many struct_layouts";
            return false;
        }
        sl_map.reserve(thf.struct_layouts.size());
        for (const auto& sl : thf.struct_layouts) {
            if (sl.name.empty()) {
                if (err) *err = "thin_ir_ser: validate: struct_layout has empty name";
                return false;
            }
            if (!sl_map.emplace(sl.name, &sl).second) {
                if (err) *err = "thin_ir_ser: validate: duplicate struct_layout '" + sl.name + "'";
                return false;
            }
            if (sl.size < 0 || sl.size > int32_t(1u << 17)) {
                if (err) *err = "thin_ir_ser: validate: struct_layout '" + sl.name + "' size out of range";
                return false;
            }
            if (sl.alignment < 1u || sl.alignment > 64u || (sl.alignment & (sl.alignment - 1u)) != 0u) {
                if (err) *err = "thin_ir_ser: validate: struct_layout '" + sl.name + "' alignment invalid";
                return false;
            }
            if (sl.size % int32_t(sl.alignment) != 0) {
                if (err) *err = "thin_ir_ser: validate: struct_layout '" + sl.name + "' size not a multiple of alignment";
                return false;
            }
            if (sl.fields.size() > IR_MAX_STRUCT_FIELDS) {
                if (err) *err = "thin_ir_ser: validate: struct_layout '" + sl.name + "' too many fields";
                return false;
            }
            std::unordered_set<std::string> seen_fields;
            for (const auto& fld : sl.fields) {
                if (fld.name.empty() || !seen_fields.insert(fld.name).second) {
                    if (err) *err = "thin_ir_ser: validate: struct_layout '" + sl.name + "' has empty/duplicate field name";
                    return false;
                }
                if (!fld.ty) {
                    if (err) *err = "thin_ir_ser: validate: struct_layout '" + sl.name + "' field '" + fld.name + "' has null type";
                    return false;
                }
                if (fld.offset < 0) {
                    if (err) *err = "thin_ir_ser: validate: struct_layout '" + sl.name + "' field '" + fld.name + "' has negative offset";
                    return false;
                }
            }
        }
        // Acyclic check across nested by-value struct fields / fixed arrays.
        std::unordered_map<std::string, uint8_t> color; // 1=visiting, 2=done
        auto is_byval_st = [](const Type* t) -> bool {
            return t && t->prim == Prim::Void && !t->struct_name.empty() &&
                   !t->is_slice && !t->is_lambda && !t->is_fn_handle && t->array_len == 0;
        };
        std::function<bool(const Type*, int)> check_ty_acyclic;
        std::function<bool(const std::string&)> check_struct_acyclic;
        check_ty_acyclic = [&](const Type* t, int depth) -> bool {
            if (!t) return true;
            if (depth > 64) {
                if (err) *err = "thin_ir_ser: validate: struct field type nesting exceeds depth limit";
                return false;
            }
            if (t->array_len > 0) return check_ty_acyclic(t->elem.get(), depth + 1);
            if (is_byval_st(t)) return check_struct_acyclic(t->struct_name);
            return true;
        };
        check_struct_acyclic = [&](const std::string& sname) -> bool {
            auto it = sl_map.find(sname);
            if (it == sl_map.end()) {
                if (err) *err = "thin_ir_ser: validate: struct field references undeclared struct '" + sname + "'";
                return false;
            }
            uint8_t& c = color[sname];
            if (c == 2) return true;
            if (c == 1) {
                if (err) *err = "thin_ir_ser: validate: cyclic struct_layout '" + sname + "'";
                return false;
            }
            c = 1;
            for (const auto& fld : it->second->fields) {
                if (!check_ty_acyclic(fld.ty, 0)) return false;
            }
            c = 2;
            return true;
        };
        for (const auto& sl : thf.struct_layouts) {
            if (!check_struct_acyclic(sl.name)) return false;
        }
        // Check every field fits within [0, sl.size].
        std::function<int64_t(const Type*, int)> field_bytes = [&](const Type* t, int depth) -> int64_t {
            if (!t || depth > 64) return 8;
            if (t->is_slice || t->is_lambda) return 16;
            if (t->array_len > 0) {
                const int64_t e = field_bytes(t->elem.get(), depth + 1);
                const int64_t cap = int64_t(1) << 40;
                if (e > 0 && int64_t(t->array_len) > cap / e) return cap;
                return int64_t(t->array_len) * e;
            }
            if (is_byval_st(t)) {
                auto it = sl_map.find(t->struct_name);
                if (it != sl_map.end()) return int64_t(it->second->size);
            }
            switch (t->prim) {
            case Prim::Bool: case Prim::I8: case Prim::U8: return 1;
            case Prim::I16: case Prim::U16: return 2;
            case Prim::I32: case Prim::U32: case Prim::F32: return 4;
            default: return 8;
            }
        };
        for (const auto& sl : thf.struct_layouts) {
            for (const auto& fld : sl.fields) {
                const int64_t fsz = field_bytes(fld.ty, 0);
                if (int64_t(fld.offset) + fsz > int64_t(sl.size)) {
                    if (err) *err = "thin_ir_ser: validate: struct_layout '" + sl.name + "' field '" +
                                   fld.name + "' extends past struct size";
                    return false;
                }
            }
        }
    }
    auto lookup_struct_size = [&](const Type* t, int64_t& out_sz) -> bool {
        if (!t || t->prim != Prim::Void || t->struct_name.empty() ||
            t->is_slice || t->is_lambda || t->is_fn_handle || t->array_len != 0)
            return false;
        auto it = sl_map.find(t->struct_name);
        if (it == sl_map.end()) return false;
        out_sz = int64_t(it->second->size);
        return true;
    };
    std::function<int64_t(const Type*, int)> struct_aware_value_bytes = [&](const Type* t, int depth) -> int64_t {
        if (!t || depth > 64) return 8;
        if (t->is_slice || t->is_lambda) return 16;
        if (t->array_len > 0) {
            const int64_t e = struct_aware_value_bytes(t->elem.get(), depth + 1);
            const int64_t cap = int64_t(1) << 40;
            if (e > 0 && int64_t(t->array_len) > cap / e) return cap;
            return int64_t(t->array_len) * e;
        }
        int64_t ssz = 0;
        if (lookup_struct_size(t, ssz)) return ssz;
        return load_time_value_bytes(t, depth);
    };
    auto lookup_agg_size = [&](const Type* t, int64_t& out_sz) -> bool {
        if (lookup_struct_size(t, out_sz)) return true;
        if (t && t->array_len > 0 && !t->is_slice && !t->is_lambda && !t->is_fn_handle) {
            out_sz = struct_aware_value_bytes(t, 0);
            return out_sz >= 0;
        }
        return false;
    };
    // Frame plan sanity (P7) + full-span validation (Finding C,
    // EM_FORMAT_RED_TEAM_2026-07-11). frame_size in a reasonable range; every
    // rbp-relative frame-plan write offset's FULL span stays within the frame
    // and strictly below rbp, so no rbx-save / struct-ret-ptr / param spill
    // can reach the saved rbp at [rbp+0] or the return address at [rbp+8].
    // See frame_plan_span_ok above for the threat model + the rule.
    if (thf.frame.frame_size < 0 || thf.frame.frame_size > int32_t(1u << 20)) {
        if (err) *err = "thin_ir_ser: validate: frame_size out of range";
        return false;
    }
    // rbx_save_offset: the prologue unconditionally spills rbx (x86-64) / x20
    // (AArch64) to [fp+off] — an 8-byte fp-relative write. Range-check its
    // full 8-byte span (subsumes the prior sign-only check): inside
    // [-frame_size, 0), or [-16, 0) for a frameless leaf (RC51 / RX2(a)).
    // The 1MB cap is kept as a belt-and-braces bound.
    if (!frame_plan_span_ok(int64_t(thf.frame.rbx_save_offset), 8,
                            thf.frame.frame_size) ||
        thf.frame.rbx_save_offset < -(1 << 20)) {
        if (err) *err = "thin_ir_ser: validate: rbx_save_offset out of range";
        return false;
    }
    // Every frame access checked below goes through frame_ok(off, span
    // [, slot_span]): [off, off+span) must lie in [-frame_size, 0)
    // (instr_frame_span_ok) and, under the loaded-IR rules
    // (save_slot_rules), [off, off+slot_span) must stay off the save slot
    // [rbx_save_offset, +8) (overlaps_save_slot, RC51 / RX2(b)). slot_span
    // defaults to span; it is narrower only where the bound span is a
    // conservative over-approximation (LoadFrame reads, param spills; see
    // frame_load_observed_span / load_time_param_spill_span). save_hit
    // records that an access failed ONLY for the slot, and save_note()
    // names it in the error.
    const int64_t save_off = int64_t(thf.frame.rbx_save_offset);
    bool save_hit = false;
    auto frame_ok = [&](int64_t off, int64_t span, int64_t slot_span = -1) -> bool {
        if (!instr_frame_span_ok(off, span, thf.frame.frame_size)) return false;
        if (save_slot_rules &&
            overlaps_save_slot(off, slot_span < 0 ? span : slot_span, save_off)) {
            save_hit = true;
            return false;
        }
        return true;
    };
    auto save_note = [&]() -> std::string {
        if (!save_hit) return std::string();
        return " (overlaps the callee-saved rbx/x20 save slot at rbx_save_offset " +
               std::to_string(save_off) + ")";
    };
    // struct_ret_ptr_offset: emit_param_spills spills the caller-supplied hidden
    // return pointer (rcx) to [rbp+off] when returns_struct_by_ptr && off != 0.
    // A positive off overwrites the return address with a caller-controlled
    // buffer address — the Finding C primitive.
    //
    // off == 0 is NOT a "no spill" sentinel once returns_struct_by_ptr is
    // set (round 3b, RC-18 class): the spill is gated on off != 0, but
    // emit_x64's emit_return reloads the hidden pointer from
    // [rbp + struct_ret_ptr_offset] UNCONDITIONALLY, so off == 0 returned
    // the saved rbp (a stack address) as the struct pointer. The lowering
    // always gives a struct-returning function a negative slot
    // (thin_lower: next_local_off += 8), so the offset is validated whenever
    // the function returns through a hidden pointer.
    //
    // Unlike rbx_save_offset, the struct-ret and param spills use the
    // ALWAYS-bounded instr_frame_span_ok: they must lie inside the allocated
    // frame [-frame_size, 0). With frame_size == 0 the frame_plan_span_ok
    // low-end bound was skipped, so an arbitrarily negative offset (e.g.
    // -0x7FFFFFF0) passed and emit_param_spills wrote a caller-controlled
    // register far below rsp. A function that spills params always has a
    // frame (the lowering's frame_size covers every spill slot).
    if (thf.frame.returns_struct_by_ptr) {
        if (!frame_ok(int64_t(thf.frame.struct_ret_ptr_offset), 8)) {
            if (err) *err = "thin_ir_ser: validate: struct_ret_ptr_offset out of range" + save_note();
            return false;
        }
    }
    // params[].off: emit_param_spills spills the caller-supplied argument
    // registers to [rbp + p.off + byte_pos] across the param's full word span.
    // A scalar/float param spills 1 word (8 bytes); a slice param spills 2
    // words (16 bytes, [off, off+16)); a struct param's word count is
    // words_for_type — BUT struct-by-value params are non_serializable ->
    // is_ir=0 raw-x86 fallback and never reach this validator at load time, and
    // the load-time re-emit uses an empty StructLayoutTable so a struct-typed
    // param in an is_ir=1 function is treated as a 1-word scalar spill. The
    // live load-time span is therefore 8 bytes unless p.ty is a slice (16).
    // Validate the FULL span = max(type-derived load-time span, p.nwords*8) —
    // exact for the load-time attack surface, conservative (defense-in-depth)
    // against an inflated p.nwords. Skip the __struct_ret_ptr sentinel
    // (p.ty == nullptr), which is spilled via struct_ret_ptr_offset above.
    for (size_t i = 0; i < thf.frame.params.size(); ++i) {
        const auto& p = thf.frame.params[i];
        if (p.ty == nullptr) continue;  // __struct_ret_ptr sentinel
        int64_t ssz = 0;
        if (lookup_agg_size(p.ty, ssz)) {
            // Blob v4 struct-by-value param: emit_param_spills writes exact
            // `ssz` bytes at [p.off, p.off + ssz) (last word byte-trimmed).
            if (ssz == 0) {
                if (p.nwords != 0 || p.off >= 0 || p.off < -thf.frame.frame_size) {
                    if (err) *err = "thin_ir_ser: validate: empty struct param " + std::to_string(i) +
                                   " out of range";
                    return false;
                }
                continue;
            }
            const int64_t nwords_span = int64_t(p.nwords) * 8;
            const int64_t bound_span = (nwords_span > ssz) ? nwords_span : ssz;
            if (!frame_ok(int64_t(p.off), bound_span, ssz)) {
                if (err) *err = "thin_ir_ser: validate: struct param " + std::to_string(i) +
                               " offset out of range (off=" + std::to_string(p.off) +
                               ", size=" + std::to_string(ssz) + ")" + save_note();
                return false;
            }
            continue;
        }
        int64_t type_span = (p.ty->is_slice) ? int64_t(16) : int64_t(8);
        int64_t nwords_span = int64_t(p.nwords) * 8;  // overflow-safe (int32*8)
        int64_t span = (nwords_span > type_span) ? nwords_span : type_span;
        // Save slot (RC51): the bytes the load-time spill really writes
        // (one GP word for a layout-less struct; see
        // load_time_param_spill_span), not the conservative nwords bound.
        if (!frame_ok(int64_t(p.off), span, load_time_param_spill_span(p.ty))) {
            if (err) *err = "thin_ir_ser: validate: param " + std::to_string(i) +
                           " offset out of range (off=" + std::to_string(p.off) +
                           ", span=" + std::to_string(span) + ")" + save_note();
            return false;
        }
    }

    // Precise-GC frame-plan fields (blob v3). When the GC record region is
    // reserved (gc_rec_off != 0) the prologue/epilogue store the record words
    // to [rbp + gc_rec_off / gc_rec_base_off / gc_rec_map_off] and the
    // collector reads/updates each [frame_base + gc_ptr_frame_offs[i]] slot.
    // All are 8-byte rbp-relative accesses: each must lie inside the frame
    // [-frame_size, 0). Non-zero record offsets and every GC slot offset are
    // validated regardless of gc_rec_off so a dormant field cannot carry an
    // out-of-frame value (legit lowering emits all-zero / empty when GC is off).
    {
        const int32_t fsz = thf.frame.frame_size;
        const int32_t rec_offs[3] = {thf.frame.gc_rec_off, thf.frame.gc_rec_base_off,
                                     thf.frame.gc_rec_map_off};
        const char* rec_names[3] = {"gc_rec_off", "gc_rec_base_off", "gc_rec_map_off"};
        for (int k = 0; k < 3; ++k) {
            if (thf.frame.gc_rec_off == 0 && rec_offs[k] == 0) continue;
            if (!frame_ok(int64_t(rec_offs[k]), 8)) {
                if (err) *err = std::string("thin_ir_ser: validate: ") + rec_names[k] +
                               " out of frame bounds" + save_note();
                return false;
            }
        }
        for (size_t i = 0; i < thf.frame.gc_ptr_frame_offs.size(); ++i) {
            if (!frame_ok(int64_t(thf.frame.gc_ptr_frame_offs[i]), 8)) {
                if (err) *err = "thin_ir_ser: validate: gc_ptr_frame_off " + std::to_string(i) +
                               " out of frame bounds" + save_note();
                return false;
            }
        }
    }

    // P1 fix: use the DECLARED max_vreg from the blob header (stored in
    // thf.declared_max_vreg by the deserializer) rather than recomputing it.
    // Recomputing from the function's own VRefs is tautological (every VReg is
    // < recomputed_max by construction). The declared bound is an independent
    // ceiling the attacker cannot inflate — if a VReg reference exceeds it,
    // the blob is malformed. For JIT-lowered functions (declared_max_vreg==0),
    // fall back to the recomputed value.
    uint32_t max_vreg = thf.declared_max_vreg != 0
                        ? thf.declared_max_vreg
                        : compute_central_max_vreg(thf);

    auto check_vreg = [&](uint32_t v, const char* field) -> bool {
        if (v != 0 && v >= max_vreg) {
            if (err) *err = std::string("thin_ir_ser: validate: VReg out of range in ") + field;
            return false;
        }
        return true;
    };

    std::unordered_set<uint32_t> seen_ids;
    for (uint32_t bi = 0; bi < num_blocks; ++bi) {
        const auto& blk = thf.blocks[bi];
        // C1 fix: block.id must be < num_blocks (emit_x64 uses it as a vector
        // index into block_labels). An out-of-range id is a heap OOB.
        if (blk.id >= num_blocks) {
            if (err) *err = "thin_ir_ser: validate: block " + std::to_string(bi) +
                           " id out of range (" + std::to_string(blk.id) + " >= " +
                           std::to_string(num_blocks) + ")";
            return false;
        }
        // Sec-6 fix: reject duplicate block IDs. Two blocks sharing an id cause
        // block_labels[id] to be bound twice (second wins), so a Jmp/Branch to
        // that id lands in the wrong block.
        if (!seen_ids.insert(blk.id).second) {
            if (err) *err = "thin_ir_ser: validate: duplicate block id " +
                           std::to_string(blk.id) + " (block " + std::to_string(bi) + ")";
            return false;
        }
        // Every block has a terminator.
        if (blk.term.kind == TermKind::None) {
            if (err) *err = "thin_ir_ser: validate: block " + std::to_string(bi) + " has no terminator";
            return false;
        }
        for (const auto& in : blk.instrs) {
            if (!check_vreg(in.dst, "instr dst")) return false;
            if (!check_vreg(in.src1, "instr src1")) return false;
            if (!check_vreg(in.src2, "instr src2")) return false;
            for (uint32_t a : in.args)
                if (!check_vreg(a, "instr args")) return false;
            // Implicit dst+1 for slice/lambda pair results: the second word
            // (len / env_ptr) occupies dst+1 even when no explicit instruction
            // references it. The central enumeration (compute_central_max_vreg)
            // counts this; the validator must check it too so a malformed
            // declared_max_vreg that is too small for the implicit pair word
            // is rejected (e.g. a slice with dst = N-1 has implicit dst+1 = N
            // which is NOT < N). This consumes the same central enumeration /
            // implicit-use logic the serializer uses for the ir_blob header.
            if (in.dst != 0 && in.meta.type &&
                (in.meta.type->is_slice || in.meta.type->is_lambda)) {
                if (!check_vreg(in.dst + 1, "implicit slice/lambda dst+1"))
                    return false;
            }
            // A call returning a slice also occupies dst+1 implicitly (the
            // emitter stores the len word at frame_off+8 and records dst+1).
            if (in.dst != 0 && in.ret_type &&
                (in.ret_type->is_slice || in.ret_type->is_lambda)) {
                if (!check_vreg(in.dst + 1, "implicit call slice/lambda dst+1"))
                    return false;
            }
            // C2 fix: CallNative must have a non-empty native_name (the rebind
            // gate relies on this; an empty name bypasses the rebind and
            // produces a null call target).
            if (in.op == ThinOp::CallNative && in.meta.native_name.empty()) {
                if (err) *err = "thin_ir_ser: validate: CallNative with empty native_name";
                return false;
            }
            // Item 11 fix: len must be >= 0 for ConstStringRef/StringDecrypt
            // (a negative len sign-extends to a huge uint64 in the bounds
            // check below, which can wrap and bypass it).
            if ((in.op == ThinOp::ConstStringRef || in.op == ThinOp::StringDecrypt) &&
                in.meta.len < 0) {
                if (err) *err = "thin_ir_ser: validate: negative len for rodata instr";
                return false;
            }
            // P2 fix: ConstStringRef AND StringDecrypt rodata bounds.
            if (in.op == ThinOp::ConstStringRef || in.op == ThinOp::StringDecrypt) {
                uint64_t end_off = uint64_t(in.meta.addend) + uint64_t(in.meta.len);
                if (end_off > thf.rodata.size()) {
                    if (err) *err = "thin_ir_ser: validate: rodata reference out of bounds";
                    return false;
                }
            }
            // Item 12h fix: BoundsCheck len must be >= 0 (a negative len
            // disables the bounds check — the emitted `cmp rcx, len; jae
            // trap` with a negative len (huge unsigned) never traps).
            if (in.op == ThinOp::BoundsCheck && in.meta.len < 0) {
                if (err) *err = "thin_ir_ser: validate: negative len for BoundsCheck";
                return false;
            }
            // D2: IntOverflowCheck shape. cmp is a checked::Op (0..3), src1 is the
            // lhs/operand, the width is a signed int width, and a Neg has no rhs.
            if (in.op == ThinOp::IntOverflowCheck) {
                if (in.meta.cmp > 3 || in.src1 == 0 || in.dst != 0 ||
                    !(in.meta.width == 1 || in.meta.width == 2 || in.meta.width == 4 ||
                      in.meta.width == 8) ||
                    (in.meta.cmp == 3 && in.src2 != 0)) {
                    if (err) *err = "thin_ir_ser: validate: malformed IntOverflowCheck";
                    return false;
                }
            }
            // Item 12a fix (extended) + Finding A fix + Finding C residual
            // (EM_FORMAT_RED_TEAM 2026-07-11): every rbp-relative frame access
            // instr.meta.frame_off makes must keep its FULL read/write span
            // within [-frame_size, 0). The original Finding A check validated
            // only the BASE offset (off in [-frame_size, 0)), so a short-
            // negative base whose multi-byte extent reaches [rbp+0]/[rbp+8]
            // (e.g. an 8-byte store at off=-1 spans [-1,+7); a 16-byte slice
            // store at off=-8 spans [-8,+8)) overwrote saved rbp / the return
            // address. The full-span check (instr_frame_span_ok) closes that.
            //
            // Spans are derived from the EXACT emit behavior in thin_emit.cpp:
            //   - producing ops (ConstInt/Bool, ConstFloat, ConstStringRef,
            //     Move, Add..BitNot, FAdd..FMod, Cmp, LAnd, LOr, Cast, calls):
            //     the dst spill via record_dst/pin_int_dst/store_xmm0_to_rbp —
            //     16 (slice), 4 (F32), 8 (F64/int). See dst_spill_span.
            //     Round-3 repair (R3-1): the span is what the EMITTER stores,
            //     not what meta.type claims. ConstStringRef always pins a
            //     {ptr,len} pair (16); an untyped Move takes the source
            //     VReg's type (16 for a pair source); only the float-pinning
            //     ops (ConstFloat, FAdd..FMod, typed Move, LoadGlobal, calls
            //     by ret_type) store 4 for an F32 — every other op pins a
            //     full qword through pin_int_dst whatever meta.type says.
            //   - StoreFrame (src2==0): the stored value — 16 (slice), 4/8
            //     (float), `width` (int packed-field when field_off!=0), 8 (int
            //     default). StoreFrame with src2!=0 writes [src2(computed)+
            //     frame_off] — frame_off is a computed displacement, NOT rbp-
            //     relative, so it is EXCLUDED (the computed-address
            //     distinction the task requires).
            //   - LoadFrame: frame_off is the rbp-relative read source
            //     (src1==0) or the spill slot (src1!=0); either way rbp-
            //     relative, span 16/4/8. When src1!=0 the LOAD displacement is
            //     meta.field_off (computed) — NOT validated as rbp-relative.
            //   - CopyBytes: frame_off is the rbp-relative DEST (span = len)
            //     when dst==0 && base_kind != GlobalsBase; field_off is the
            //     rbp-relative SOURCE (span = len) when the source side is not
            //     the globals block. Globals-sided offsets are NOT rbp-relative.
            //   - StringDecrypt: meta.data_temp_off is the decrypted-data
            //     buffer (span = len, rbp-relative write); frame_off is the
            //     slice RESULT slot (span = 16, rbp-relative write).
            //   - StructLitInit/ArrayLitInit: write at [rbp + frame_off +
            //     field_off], span = the field element width. For an int
            //     field both emitters IGNORE meta.width and store
            //     value_bytes(meta.type) bytes (R3-2), and x86's
            //     store_rax_elem stores a full qword for any width other
            //     than 1/2/4; the span is the larger of that and meta.width.
            //   - FieldAddr: frame_off is the spill of the computed address
            //     (8 bytes); frame_off+field_off is an address COMPUTATION
            //     (lea), not an access.
            //   - StoreAddr, IndexAddr, MakeSlice: frame_off is a COMPUTED
            //     address base/displacement (lea or [src2+frame_off]), NOT an
            //     rbp-relative access — EXCLUDED.
            // arg_frame_offs (struct-by-value call args + struct-return hidden
            // dest) and data_temp_off are validated separately below.
            //
            // Offset 0 (round 3b, RC-16 / RC-17 / RC-18): [fp + 0] is the
            // saved frame pointer and [fp + 8] the return address, so 0 is
            // never a legal frame ACCESS. Each offset below is in one of two
            // classes, decided per op by what BOTH emitters do with it:
            //   (A) ALWAYS ACCESSED — the emitter reads/writes [fp + off]
            //       whatever off is. Checked unconditionally, so 0 is
            //       rejected (frame_ok requires off < 0):
            //         LoadFrame src1 == 0 (the read), StoreFrame src2 == 0
            //         (the write), CopyBytes' frame-sided dest (frame_off)
            //         and frame-sided source (field_off), StringDecrypt's
            //         data buffer (data_temp_off, or frame_off in the legacy
            //         form; written for len > 0, and emit_x64 throws on
            //         data_off >= 0 even for len 0), StructLitInit /
            //         ArrayLitInit's frame_off + field_off.
            //   (B) OPTIONAL HOME — 0 is an explicit "no frame operand"
            //       sentinel because EVERY emitter path gates the access on
            //       off != 0 (and then uses a register / an emitter-owned
            //       home): the dst spill of the producing ops (x86
            //       pin_int_dst / record_dst / home_pair_dst(lowering_off 0)
            //       / `frame_off != 0` store gates; arm64 pin_int_dst /
            //       pin_float_dst / pin_slice_dst fall back to
            //       ext_home_for(dst)), LoadFrame src1 != 0's result home,
            //       FieldAddr's address spill, CatchEntry's catch-name slot
            //       (both emitters: `if (frame_off != 0)`), and
            //       StringDecrypt's slice slot when data_temp_off != 0 (x86
            //       slice_off 0 -> pair home; arm64 pin_slice_dst ->
            //       ext_home_for). A non-zero value is checked like (A).
            // The lowering never emits a non-negative offset for class (A)
            // (thin_lower validate_lowered_ir), and
            // verify_thin_function_for_codegen runs this same validator on
            // every JIT function, so honest IR is unaffected. arg_frame_offs
            // (below) only uses -1 as its sentinel; 0 is checked too.
            // Address-producing ops (FieldAddr's frame_off + field_off,
            // frame-based IndexAddr / MakeSlice) are NOT accesses and stay
            // excluded: with base 0 they yield a pointer to the saved fp,
            // the documented RV10 residual (see KNOWN GAP below).
            // When frame_size == 0, instr_frame_span_ok rejects every
            // offset (Finding A cases A1/A2): a leaf with no allocated frame
            // must not carry an instr frame slot.
            //
            // Every span checked here must also stay off the rbx/x20 save
            // slot (RC51 / RX2(b), see overlaps_save_slot). The EXCLUDED
            // computed-address ops above are the known residual: a FieldAddr
            // (lea fp + frame_off + field_off) or frame-based IndexAddr can
            // still yield a pointer to the slot for a later StoreAddr. That
            // needs a typed provenance verifier for loaded IR, which is an
            // open design decision, not a span check.
            {
                int64_t fo = int64_t(in.meta.frame_off);
                int32_t fsz = thf.frame.frame_size;
                bool fo_ok = true;
                const Type* mt = in.meta.type;
                switch (in.op) {
                case ThinOp::StoreAddr:
                    // [src2(computed) + frame_off]: computed, NOT rbp-relative.
                    break;
                case ThinOp::IndexAddr:
                case ThinOp::MakeSlice:
                    // frame_off is a lea address base — no memory access.
                    break;
                case ThinOp::LoadFrame: {
                    // frame_off is rbp-relative (read src1==0 / spill src1!=0).
                    // field_off is the computed displacement when src1!=0 — not
                    // validated here. Span: slice 16 / float 4|8 / int 8.
                    // A src1==0 READ is checked against the save slot with
                    // the bytes the program can observe after the emitters'
                    // type normalization (a bool at -9 loads a qword and
                    // keeps its low byte; see frame_load_observed_span for
                    // the raw-reload caveat); a src1!=0 spill is a full write.
                    int64_t sp = dst_spill_span(mt, in.meta.is_f32, false, 0);
                    if (in.src1 == 0) {
                        // (A) ordinary load: both emitters ALWAYS read
                        // [fp + frame_off] (x86 load_rbp_to_rax / movsd /
                        // the {rax,rdx} pair load; arm64 frame_load*). A
                        // slice LoadFrame at 0 handed the script {saved rbp,
                        // return address} (RC-18).
                        fo_ok = frame_ok(fo, sp, frame_load_observed_span(mt));
                    } else if (fo != 0) {
                        // (B) computed load: frame_off is the optional result
                        // home (pin_*_dst / home_pair_dst; 0 = none).
                        fo_ok = frame_ok(fo, sp);
                    }
                    break;
                }
                case ThinOp::StoreFrame: {
                    if (in.src2 != 0) break;  // computed store — NOT rbp-relative
                    // (A) both emitters ALWAYS write [fp + frame_off] (x86
                    // store_rax_to_rbp / store_rax_elem / store_xmm0_to_rbp /
                    // the pair store; arm64 frame_store* / store_x9_elem). A
                    // StoreFrame at 0 overwrote the saved rbp (RC-18).
                    {
                        // int packed-field store (field_off != 0): width bytes;
                        // else the default dst_spill_span.
                        bool narrow = (mt == nullptr || (!mt->is_slice && !mt->is_float()))
                                      && in.meta.field_off != 0;
                        int64_t sp = dst_spill_span(mt, in.meta.is_f32, narrow,
                                                    in.meta.width);
                        // Untyped StoreFrame (round 3): both emitters then
                        // take the SOURCE VReg's type (vreg_type(src1)), so a
                        // pair source stores 16 bytes and an F64 source 8
                        // whatever meta.width / field_off say. Bound it by
                        // the widest store any source type can produce.
                        if (mt == nullptr) sp = 16;
                        fo_ok = frame_ok(fo, sp);
                    }
                    break;
                }
                case ThinOp::CopyBytes: {
                    // frame_off = DEST (span = len) when dst==0 && not globals-dest.
                    // field_off = SOURCE (span = len) when not globals-src.
                    // (A) Both frame sides are ALWAYS accessed (copy_bytes with
                    // base rbp / x29): a frame dest at 0 copied script bytes
                    // over the saved rbp and return address, a frame source
                    // at 0 copied them into a script slot (RC-18). The
                    // emitters' sentinel is the side's KIND (vreg / globals
                    // dest, globals source), never the offset value.
                    bool global = (in.meta.base_kind == AbsFixup::GlobalsBase);
                    bool dst_is_vreg = (in.dst != 0);
                    bool dst_is_global = global && !dst_is_vreg && in.src1 != 0;
                    bool src_is_global = global && (dst_is_vreg || in.src1 == 0);
                    int64_t len = int64_t(in.meta.len);
                    if (len < 0) len = 0;  // P2/Item 11 reject negative len elsewhere
                    if (!dst_is_vreg && !dst_is_global) {
                        if (!frame_ok(fo, len)) fo_ok = false;
                    }
                    if (!src_is_global) {
                        if (!frame_ok(int64_t(in.meta.field_off), len))
                            fo_ok = false;
                    }
                    break;
                }
                case ThinOp::StringDecrypt: {
                    // data_temp_off: decrypted-data buffer (span = len).
                    // frame_off: slice result slot (span = 16).
                    int64_t len = int64_t(in.meta.len);
                    if (len < 0) len = 0;
                    int64_t data_off = (in.meta.data_temp_off != 0)
                                       ? int64_t(in.meta.data_temp_off) : fo;
                    // (A) the data buffer is ALWAYS materialized (x10 / r10 =
                    // fp + data_off) and XOR-written for len > 0; emit_x64
                    // throws on data_off >= 0 even for len 0. A legacy form
                    // with frame_off == data_temp_off == 0 decrypted
                    // module-chosen bytes over the saved x29/x30 pair, i.e.
                    // a return to a module-chosen PC on AArch64 (RC-16).
                    if (!frame_ok(data_off, len)) fo_ok = false;
                    if (fo != 0 && in.meta.data_temp_off != 0) {
                        // (B) slice result slot distinct from the data buffer
                        // (0 = the emitters' own pair home).
                        if (!frame_ok(fo, 16)) fo_ok = false;
                    }
                    if (in.meta.data_temp_off == 0 && in.dst != 0) {
                        // Legacy form (data_temp_off == 0): emit_arm64 still
                        // pins the 16-byte {ptr,len} result at frame_off
                        // (pin_slice_dst), over the data buffer, so a
                        // buffer shorter than 16 bytes is not the whole
                        // write (R3-1 sibling; emit_x64 homes it privately).
                        // frame_off is the data buffer here, so it is never
                        // 0 at this point (checked above).
                        if (!frame_ok(fo, 16)) fo_ok = false;
                    }
                    break;
                }
                case ThinOp::StructLitInit:
                case ThinOp::ArrayLitInit: {
                    // write at [rbp + frame_off + field_off], span = elem width.
                    // (A) both emitters ALWAYS store there (no sentinel); an
                    // address of 0 stored the script value over the saved
                    // rbp on x86-64 (RC-17).
                    int64_t addr = int64_t(in.meta.frame_off) + int64_t(in.meta.field_off);
                    {
                        int64_t sp = dst_spill_span(mt, in.meta.is_f32, true,
                                                    in.meta.width);
                        // slice field is 16 (dst_spill_span covers it); the
                        // narrow_field path only applies to non-slice/non-float.
                        if (mt && (mt->is_slice || mt->is_lambda)) sp = 16;
                        else if (mt && mt->is_float())
                            sp = (in.meta.is_f32 && mt->prim == Prim::F32) ? 4 : 8;
                        else
                            sp = std::max(sp, lit_init_int_store_span(mt));
                        fo_ok = frame_ok(addr, sp);
                    }
                    break;
                }
                case ThinOp::FieldAddr:
                    // frame_off is the 8-byte spill of the computed address:
                    // (B) optional home (x86 `frame_off != 0 && dst != 0`;
                    // arm64 pin_int_dst -> ext home). frame_off + field_off
                    // is the lea operand, not an access (RV10 residual).
                    if (fo != 0) fo_ok = frame_ok(fo, 8);
                    break;
                case ThinOp::Throw: {
                    if (fo != 0) {
                        if (in.meta.len < 0 || in.meta.len > context_t::MAX_THROWN_PAYLOAD_BYTES) {
                            fo_ok = false;
                            break;
                        }
                        const int64_t sp = (in.meta.len > 0)
                            ? int64_t(in.meta.len)
                            : int64_t(8 + context_t::MAX_THROWN_PAYLOAD_BYTES);
                        fo_ok = frame_ok(fo, sp);
                    }
                    break;
                }
                default:
                    // producing ops: ConstInt/Bool/Float/StringRef, Move,
                    // Add..BitNot, FAdd..FMod, Cmp, LAnd, LOr, Cast, calls,
                    // CatchEntry. (B) frame_off is the optional dst home:
                    // every emitter store is gated on frame_off != 0 (see
                    // the class list above), so 0 = no frame operand.
                    if (fo != 0) {
                        const bool call = in.op == ThinOp::CallNative || in.op == ThinOp::CallScript ||
                                          in.op == ThinOp::CallIndirect || in.op == ThinOp::CallCrossModule;
                        const Type* rt = call ? in.ret_type : mt;  // call result type drives the spill span
                        int64_t sp = dst_spill_span(rt, in.meta.is_f32, false, 0);
                        // Size by what the emitters STORE at frame_off (R3-1):
                        switch (in.op) {
                        case ThinOp::ConstStringRef:
                            // always pins the {ptr,len} pair (pin_slice_dst /
                            // home_pair_dst with frame_off), whatever meta.type.
                            sp = 16;
                            break;
                        case ThinOp::Move:
                            // untyped: both emitters take vreg_type(src1), so a
                            // slice/lambda source stores a 16-byte pair.
                            if (mt == nullptr) sp = 16;
                            break;
                        case ThinOp::ConstFloat:
                        case ThinOp::FAdd: case ThinOp::FSub: case ThinOp::FMul:
                        case ThinOp::FDiv: case ThinOp::FMod:
                        case ThinOp::LoadGlobal:
                            // float results are stored by TYPE (F32 -> 4);
                            // dst_spill_span already models that.
                            break;
                        default:
                            // Every other non-call op pins its result through
                            // pin_int_dst (a full qword) or a pair — never a
                            // 4-byte float store, even with an F32 meta.type
                            // (a same-type Cast int-pins; CatchEntry stores the
                            // thrown i64). Calls float-pin by ret_type.
                            if (!call) sp = std::max<int64_t>(sp, 8);
                            break;
                        }
                        fo_ok = frame_ok(fo, sp);
                    }
                    if (fo_ok && in.op == ThinOp::CatchEntry && in.meta.field_off != 0)
                        fo_ok = frame_ok(in.meta.field_off, 8);
                    if (fo_ok && in.op == ThinOp::CatchEntry && in.meta.data_temp_off != 0)
                        fo_ok = frame_ok(in.meta.data_temp_off, 8 + context_t::MAX_THROWN_PAYLOAD_BYTES);
                    break;
                }
                if (!fo_ok) {
                    if (err) *err = "thin_ir_ser: validate: frame_off out of frame bounds" + save_note();
                    return false;
                }
            }
            // StringDecrypt data_temp_off: validated above in the StringDecrypt
            // case (span = len). For other ops data_temp_off is unused (0).
            //
            // ThinInstr::arg_frame_offs (Finding C residual): each entry != -1
            // is an rbp-relative frame access. emit_call_arg_stash READS a
            // struct-by-value arg from [rbp + afo] (copy_bytes src = rbp + afo,
            // span = words_for_type*8 at load time = 8, or 16 for a slice-
            // tagged entry). For a struct-return call (ret_type is a registered
            // struct), arg_frame_offs[0] with args[0]==0 is the hidden DEST —
            // the callee writes the returned struct to [rbp + afo0] (span = 8
            // at load time). A positive afo reads/writes saved rbp / the return
            // address (info-leak for the read; return-address overwrite for the
            // dest). Validate the full span within [-frame_size, 0). -1 entries
            // (plain vreg args / slice two-vreg args) are skipped.
            //
            // Round 3b (RC-18 class): -1 is the ONLY sentinel. Both emitters
            // treat `args[i] == 0 && arg_frame_offs[i] != -1` as a frame
            // aggregate (x86 build_call_args / emit_call; arm64
            // marshal_call_args), so an entry of 0 is [fp + 0], the saved
            // frame pointer — it was skipped as "unused". The lowering never
            // emits a non-negative entry (validate_lowered_ir), so 0 is
            // checked (and rejected) like any other offset.
            // Span: a fixed-array entry is a composite on AArch64 at load
            // time (marshal_struct_arg reads its full byte size: GP words,
            // HFA members, or the indirect pointer the callee copies through),
            // and a fixed-array RETURN is a hidden-pointer return there (the
            // callee writes value_bytes(ret_type) bytes at [x29 + afo0]); the
            // entry's span is the load-time value size (an unknown struct
            // element counts 8), never less than one word. A slice / lambda
            // entry is 16, anything else 8.
            for (size_t ai = 0; ai < in.arg_frame_offs.size(); ++ai) {
                int32_t afo = in.arg_frame_offs[ai];
                if (afo == -1) continue;  // -1 = not a frame arg
                const Type* aty = (ai < in.arg_types.size()) ? in.arg_types[ai] : nullptr;
                int64_t ssz = 0;
                const bool is_sret_slot = (ai == 0 && (in.args.empty() || in.args[0] == 0) &&
                                           in.ret_type != nullptr);
                if (is_sret_slot && lookup_agg_size(in.ret_type, ssz)) {
                    if (ssz == 0) {
                        if (afo >= 0 || afo < -thf.frame.frame_size) {
                            if (err) *err = "thin_ir_ser: validate: arg_frame_off 0 out of frame bounds";
                            return false;
                        }
                        continue;
                    }
                    if (!frame_ok(int64_t(afo), ssz, ssz)) {
                        if (err) *err = "thin_ir_ser: validate: arg_frame_off 0 out of frame bounds" + save_note();
                        return false;
                    }
                    continue;
                }
                if (lookup_agg_size(aty, ssz)) {
                    if (ssz == 0) {
                        if (afo >= 0 || afo < -thf.frame.frame_size) {
                            if (err) *err = "thin_ir_ser: validate: arg_frame_off " +
                                           std::to_string(ai) + " out of frame bounds";
                            return false;
                        }
                        continue;
                    }
                    if (!frame_ok(int64_t(afo), ssz, ssz)) {
                        if (err) *err = "thin_ir_ser: validate: arg_frame_off " +
                                       std::to_string(ai) + " out of frame bounds" + save_note();
                        return false;
                    }
                    continue;
                }
                int64_t sp = (aty && aty->array_len > 0)
                    ? std::max<int64_t>(struct_aware_value_bytes(aty, 0), 8)
                    : load_time_param_spill_span(aty);
                if (is_sret_slot && in.ret_type->array_len > 0)
                    sp = std::max(sp, std::max<int64_t>(struct_aware_value_bytes(in.ret_type, 0), 8));
                if (!frame_ok(int64_t(afo), sp)) {
                    if (err) *err = "thin_ir_ser: validate: arg_frame_off " +
                                   std::to_string(ai) + " out of frame bounds" + save_note();
                    return false;
                }
            }
            // F119 / K2: every globals-relative displacement stays inside the
            // module's globals block (skipped only for the JIT-side verifier,
            // which has no fixed block in view).
            if (global_size != IR_GLOBALS_UNCHECKED &&
                !validate_global_access(in, global_size, err))
                return false;
            // P3 fix: CallScript slot < dispatch_size.
            if (in.op == ThinOp::CallScript && dispatch_size > 0 &&
                uint32_t(in.meta.slot) >= dispatch_size) {
                if (err) *err = "thin_ir_ser: validate: CallScript slot out of range";
                return false;
            }
            // A cross-module call indexes the TARGET module's dispatch table
            // directly in thin_emit (emit_cross_module_call: `mov r11,[r11+
            // slot*8]` after the registry hop). Validate both attacker-
            // controlled indices against the REAL host tables before any
            // executable page is emitted.
            //
            // X1 redesign (SANDBOX_REVALIDATION_2026-07-12_ROUND2 /
            // EM_FORMAT_RED_TEAM_2026-07-11): `meta.slot` is an int32 read
            // straight from the attacker-controlled v5 ir_blob. The prior check
            // range-checked it only against an arbitrary 10000 ceiling, so a
            // registry whose target module published a one-slot dispatch table
            // still accepted slots 1..9999 -> emit_cross_module_call read
            // dispatch[slot] out of bounds -> wild call. The real bound is the
            // TARGET module's actual dispatch-table slot count, which the loader
            // threads in via cross_module_slot_counts (length registry_size;
            // cross_module_slot_counts[mod_id] = the target's dispatch size).
            // Fail closed: negative slot never valid; with no per-module counts
            // the slot cannot be range-checked against the real target, so a
            // non-negative slot is rejected (the 10000 ceiling was not
            // conservative — it was the bug); a target that published a 0
            // dispatch size rejects every slot (it opted out of being a
            // cross-module dispatch target).
            if (in.op == ThinOp::CallCrossModule) {
                if (skip_cross_module_range) {
                    // Red 7: the codegen verifier (verify_thin_function_for_codegen)
                    // has no registry view (registry_size == 0), so it SKIPS the
                    // CallCrossModule mod_id/slot range check — the JIT emit
                    // handles a bad mod_id/slot at runtime (the keyed resolver
                    // returns null -> trap; the legacy registry-hop reads a null
                    // table base -> the host's trap stub fires). The LOAD-time
                    // validator (em_loader) passes skip_cross_module_range=false
                    // so it fails closed on an out-of-range mod_id/slot (V5 X1).
                    // This does NOT weaken V5: the load path is unchanged.
                } else if (registry_size == 0 || in.meta.mod_id < 0 ||
                    uint32_t(in.meta.mod_id) >= registry_size) {
                    if (err) *err = "thin_ir_ser: validate: CallCrossModule mod_id out of range";
                    return false;
                } else if (in.meta.slot < 0) {
                    if (err) *err = "thin_ir_ser: validate: CallCrossModule slot out of range";
                    return false;
                } else if (cross_module_slot_counts == nullptr) {
                    if (err) *err = "thin_ir_ser: validate: CallCrossModule slot out of range "
                                   "(no per-module dispatch size to validate against)";
                    return false;
                } else {
                    const int64_t target_slot_count =
                        cross_module_slot_counts[uint32_t(in.meta.mod_id)];
                    if (in.meta.slot >= target_slot_count) {
                        if (err) *err = "thin_ir_ser: validate: CallCrossModule slot out of range "
                                       "(>= target module dispatch size)";
                        return false;
                    }
                }
            }
            // P4 fix: Cmp predicate in [0,5] (Eq..Ge).
            if (in.op == ThinOp::Cmp && in.meta.cmp > 5) {
                if (err) *err = "thin_ir_ser: validate: Cmp predicate out of range";
                return false;
            }
            // Tier 4: TryCatch's meta.slot is a block-id reference (the catch
            // block whose entry rip the inline setjmp saves into
            // context_t::catch_bufs). It MUST be a valid, in-range block id —
            // a stale slot (a pass that renumbered blocks without remapping
            // it) would make the Throw longjmp land at the wrong block (a
            // silent miscompile / infinite loop). canonicalize_block_ids
            // remaps it; this validator is the defense-in-depth gate that
            // rejects a corrupt or hand-rolled blob.
            if (in.op == ThinOp::TryCatch) {
                if (in.meta.slot < 0 ||
                    uint32_t(in.meta.slot) >= num_blocks) {
                    if (err) *err = "thin_ir_ser: validate: TryCatch catch-block slot out of bounds";
                    return false;
                }
            }
        }
        // Block-target bounds (Jmp/Branch).
        if (blk.term.kind == TermKind::Jmp) {
            if (blk.term.target >= num_blocks) {
                if (err) *err = "thin_ir_ser: validate: Jmp target out of bounds";
                return false;
            }
        } else if (blk.term.kind == TermKind::Branch) {
            if (blk.term.target >= num_blocks || blk.term.false_target >= num_blocks) {
                if (err) *err = "thin_ir_ser: validate: Branch target out of bounds";
                return false;
            }
            if (!check_vreg(blk.term.cond, "term.cond")) return false;
        } else if (blk.term.kind == TermKind::Return) {
            if (!check_vreg(blk.term.ret, "term.ret")) return false;
        }
        // Trap: no successor checks (dead end); trap_reason is range-checked
        // against TRAP_REASON_LAST at read time (a TrapReason ordinal used only
        // if the host installs a trap stub).
    }
    // Catch landing pads (defence in depth; the same rule ember_pass.cpp's
    // bad_catch_slot regression check applies to pass output). Block ids are a
    // permutation of [0, num_blocks) by now. A TryCatch must name a block
    // whose FIRST instruction is CatchEntry (the throw's longjmp lands on that
    // block's label with the catching frame's registers restored), and no
    // Jmp/Branch may enter a landing block (it is reached only by a throw).
    {
        std::vector<uint8_t> is_catch(num_blocks, 0);
        for (const auto& blk : thf.blocks)
            if (!blk.instrs.empty() && blk.instrs.front().op == ThinOp::CatchEntry)
                is_catch[blk.id] = 1;
        for (const auto& blk : thf.blocks) {
            for (const auto& in : blk.instrs) {
                if (in.op == ThinOp::TryCatch && !is_catch[uint32_t(in.meta.slot)]) {
                    if (err) *err = "thin_ir_ser: validate: TryCatch catch-block " +
                                   std::to_string(in.meta.slot) +
                                   " does not start with CatchEntry";
                    return false;
                }
            }
            const ThinTerm& t = blk.term;
            const bool bad = (t.kind == TermKind::Jmp && is_catch[t.target]) ||
                             (t.kind == TermKind::Branch &&
                              (is_catch[t.target] || is_catch[t.false_target]));
            if (bad) {
                if (err) *err = "thin_ir_ser: validate: block " + std::to_string(blk.id) +
                               " jumps into a catch landing block";
                return false;
            }
        }
    }
    return true;
}

// ─── Typed provenance, displacement-bounds & BoundsCheck dominance verifier ───
//
// Closes GA-SAFE-07 / D1 / KNOWN GAP RV10 for loaded v5/v6 IR functions.
// Runs in em_loader after validate_thin_function (so block IDs are a
// permutation of [0, num_blocks), VRegs < max_vreg, frame_size >= 0,
// rbx_save_offset valid, struct_layouts validated and acyclic).

namespace {

bool safe_add_i64(int64_t a, int64_t b, int64_t& out) {
    return !__builtin_add_overflow(a, b, &out);
}
bool safe_sub_i64(int64_t a, int64_t b, int64_t& out) {
    return !__builtin_sub_overflow(a, b, &out);
}
bool safe_mul_u64(uint64_t a, uint64_t b, uint64_t& out) {
    return !__builtin_mul_overflow(a, b, &out);
}

// Compute a struct-aware byte size for `t` using validated `sl_map`.
// Returns 0 if unknown (a by-value struct not in `sl_map` or void).
uint64_t prov_type_bytes(const Type* t,
                         const std::unordered_map<std::string, int64_t>& sl_sizes,
                         int depth = 0) {
    if (!t || depth > 64) return 0;
    if (t->is_slice || t->is_lambda) return 16;
    if (t->array_len > 0) {
        const uint64_t e = prov_type_bytes(t->elem.get(), sl_sizes, depth + 1);
        if (e == 0) return 0;
        uint64_t total = 0;
        if (!safe_mul_u64(uint64_t(t->array_len), e, total)) return 0;
        return total;
    }
    if (!t->struct_name.empty() && !t->is_fn_handle && t->prim == Prim::Void) {
        auto it = sl_sizes.find(t->struct_name);
        if (it != sl_sizes.end() && it->second >= 0) return uint64_t(it->second);
        return 0;
    }
    switch (t->prim) {
    case Prim::Bool: case Prim::I8: case Prim::U8: return 1;
    case Prim::I16: case Prim::U16: return 2;
    case Prim::I32: case Prim::U32: case Prim::F32: return 4;
    case Prim::I64: case Prim::U64: case Prim::F64: return 8;
    default: return 0;
    }
}

uint64_t prov_access_span(const ThinInstr& in, bool is_load) {
    const Type* mt = in.meta.type;
    if (mt && (mt->is_slice || mt->is_lambda)) return 16;
    if (mt && mt->is_float()) {
        if (is_load) return mt->prim == Prim::F32 ? 4 : 8;
        return (in.meta.is_f32 != 0 && mt->prim == Prim::F32) ? 4 : 8;
    }
    if (mt == nullptr) return is_load ? 8 : 16; // untyped StoreAddr/StoreFrame may store a pair
    if (in.meta.width == 1 || in.meta.width == 2 || in.meta.width == 4 || in.meta.width == 8)
        return uint64_t(in.meta.width);
    return 8;
}

bool prov_frame_range_ok(int64_t lo, int64_t hi_excl,
                         int32_t frame_size, int64_t save_off,
                         bool save_slot_rules) {
    if (lo < -int64_t(frame_size)) return false;
    if (lo >= 0) return false;
    if (hi_excl > 0) return false;
    if (hi_excl < lo) return false;
    if (save_slot_rules && overlaps_save_slot(lo, hi_excl - lo, save_off))
        return false;
    return true;
}

bool prov_global_range_ok(int64_t lo, int64_t hi_excl, uint64_t global_size) {
    if (global_size == IR_GLOBALS_UNCHECKED) return lo >= 0 && hi_excl >= lo;
    if (global_size == 0) return false;
    if (lo < 0 || hi_excl < lo) return false;
    if (uint64_t(hi_excl) > global_size) return false;
    return true;
}

// Abstract provenance value for a VReg or 8-byte frame slot.
struct Prov {
    enum class Kind : uint8_t {
        Bottom = 0,     // unreachable / uninitialized (identity for join)
        Top,            // arbitrary int / conflicting provenances (NOT dereferenceable)
        ConstInt,       // exact constant integer `imm`
        FrameAddr,      // fp + [lo, hi] (inclusive offset range of base pointer)
                        //   elem_sz > 0: known backing/element size at each base offset
        GlobalAddr,     // globals_base + [lo, hi] (inclusive offset range)
        SlicePtr,       // valid slice pointer word (mutable or readonly)
        SliceElem,      // pointer returned by a checked IndexAddr on a SlicePtr
        SliceLen,       // length word of a slice identified by `slice_id`
        StructRetPtr,   // hidden struct return pointer from frame.struct_ret_ptr_offset
        SubSlicePtr,    // np = base_ptr + lo * esz for a bounded sub-slice
        SubSliceLen,    // nl = hi - lo for a bounded sub-slice
    };

    Kind kind = Kind::Bottom;
    int64_t lo = 0;           // ConstInt: value; Frame/GlobalAddr: min off; SlicePtr(frame/global): backing base
    int64_t hi = 0;           // Frame/GlobalAddr: max off; SlicePtr(frame/global): backing end (excl)
    uint64_t elem_sz = 0;     // element/pointee size (0 = unknown)
    uint32_t slice_id = 0;    // origin slice id (SlicePtr, SliceLen, SubSlicePtr)
    int32_t len_slot = 0;     // negative frame slot holding slice len (0 = none)
    uint32_t len_vreg = 0;    // vreg holding slice len (0 = none)
    int64_t len_const = -1;   // >= 0 if slice length is statically known
    bool readonly = false;    // true for ConstStringRef / StringDecrypt
    bool has_backing = false; // SlicePtr: lo/hi holds backing frame or global range
    bool backing_is_global = false;
    bool backing_is_frame = false;
    // SubSlice tracking: binds (np, nl) written to {tmp, tmp+8}
    uint32_t sub_lo_v = 0;
    uint32_t sub_hi_v = 0;
    int64_t sub_lo_c = -1;
    int64_t sub_hi_c = -1;
    int32_t sub_lo_slot = 0;
    int32_t sub_hi_slot = 0;
    int64_t parent_len_c = -1;
    uint32_t parent_len_v = 0;
    int32_t parent_len_slot = 0;

    bool operator==(const Prov& o) const {
        if (kind != o.kind) return false;
        switch (kind) {
        case Kind::Bottom:
        case Kind::Top:
            return true;
        case Kind::ConstInt:
            return lo == o.lo;
        case Kind::FrameAddr:
        case Kind::GlobalAddr:
            return lo == o.lo && hi == o.hi && elem_sz == o.elem_sz;
        case Kind::SlicePtr:
            return elem_sz == o.elem_sz && slice_id == o.slice_id &&
                   len_slot == o.len_slot && len_vreg == o.len_vreg &&
                   len_const == o.len_const && readonly == o.readonly &&
                   has_backing == o.has_backing &&
                   backing_is_global == o.backing_is_global &&
                   backing_is_frame == o.backing_is_frame &&
                   lo == o.lo && hi == o.hi;
        case Kind::SliceElem:
            return elem_sz == o.elem_sz && readonly == o.readonly;
        case Kind::SliceLen:
            return slice_id == o.slice_id;
        case Kind::StructRetPtr:
            return elem_sz == o.elem_sz;
        case Kind::SubSlicePtr:
            return slice_id == o.slice_id && elem_sz == o.elem_sz &&
                   readonly == o.readonly && sub_lo_v == o.sub_lo_v &&
                   sub_hi_v == o.sub_hi_v && sub_lo_c == o.sub_lo_c &&
                   sub_hi_c == o.sub_hi_c && sub_lo_slot == o.sub_lo_slot &&
                   sub_hi_slot == o.sub_hi_slot &&
                   parent_len_c == o.parent_len_c &&
                   parent_len_v == o.parent_len_v &&
                   parent_len_slot == o.parent_len_slot;
        case Kind::SubSliceLen:
            return sub_lo_v == o.sub_lo_v && sub_hi_v == o.sub_hi_v &&
                   sub_lo_c == o.sub_lo_c && sub_hi_c == o.sub_hi_c &&
                   sub_lo_slot == o.sub_lo_slot && sub_hi_slot == o.sub_hi_slot;
        }
        return true;
    }
    bool operator!=(const Prov& o) const { return !(*this == o); }

    static Prov bottom() { return Prov{}; }
    static Prov top() { Prov p; p.kind = Kind::Top; return p; }
    static Prov constant(int64_t v) { Prov p; p.kind = Kind::ConstInt; p.lo = v; return p; }
    static Prov frame_addr(int64_t lo_, int64_t hi_, uint64_t esz = 0) {
        Prov p; p.kind = Kind::FrameAddr; p.lo = lo_; p.hi = hi_; p.elem_sz = esz; return p;
    }
    static Prov global_addr(int64_t lo_, int64_t hi_, uint64_t esz = 0) {
        Prov p; p.kind = Kind::GlobalAddr; p.lo = lo_; p.hi = hi_; p.elem_sz = esz; return p;
    }
};

Prov join_prov(const Prov& a, const Prov& b) {
    if (a.kind == Prov::Kind::Bottom) return b;
    if (b.kind == Prov::Kind::Bottom) return a;
    if (a.kind == Prov::Kind::Top || b.kind == Prov::Kind::Top) return Prov::top();
    if (a.kind != b.kind) return Prov::top();
    if (a == b) return a;
    switch (a.kind) {
    case Prov::Kind::ConstInt:
        return a.lo == b.lo ? a : Prov::top();
    case Prov::Kind::FrameAddr:
    case Prov::Kind::GlobalAddr: {
        Prov r = a;
        r.lo = std::min(a.lo, b.lo);
        r.hi = std::max(a.hi, b.hi);
        r.elem_sz = (a.elem_sz == b.elem_sz) ? a.elem_sz :
                    (a.elem_sz > 0 && b.elem_sz > 0 ? std::min(a.elem_sz, b.elem_sz) : 0);
        return r;
    }
    case Prov::Kind::SlicePtr: {
        Prov r;
        r.kind = Prov::Kind::SlicePtr;
        r.readonly = a.readonly || b.readonly;
        r.elem_sz = (a.elem_sz == b.elem_sz) ? a.elem_sz : 0;
        r.slice_id = (a.slice_id == b.slice_id) ? a.slice_id : 0;
        r.len_slot = (a.len_slot == b.len_slot) ? a.len_slot : 0;
        r.len_vreg = (a.len_vreg == b.len_vreg) ? a.len_vreg : 0;
        r.len_const = (a.len_const == b.len_const) ? a.len_const : -1;
        if (a.has_backing && b.has_backing &&
            a.backing_is_frame == b.backing_is_frame &&
            a.backing_is_global == b.backing_is_global) {
            r.has_backing = true;
            r.backing_is_frame = a.backing_is_frame;
            r.backing_is_global = a.backing_is_global;
            r.lo = std::min(a.lo, b.lo);
            r.hi = std::max(a.hi, b.hi);
        }
        return r;
    }
    case Prov::Kind::SliceElem: {
        Prov r;
        r.kind = Prov::Kind::SliceElem;
        r.readonly = a.readonly || b.readonly;
        r.elem_sz = (a.elem_sz == b.elem_sz) ? a.elem_sz :
                    (a.elem_sz > 0 && b.elem_sz > 0 ? std::min(a.elem_sz, b.elem_sz) : 0);
        return r;
    }
    case Prov::Kind::SliceLen:
        return a.slice_id == b.slice_id ? a : Prov::top();
    case Prov::Kind::StructRetPtr: {
        Prov r;
        r.kind = Prov::Kind::StructRetPtr;
        r.elem_sz = (a.elem_sz == b.elem_sz) ? a.elem_sz : 0;
        return r;
    }
    case Prov::Kind::SubSlicePtr:
    case Prov::Kind::SubSliceLen:
        return Prov::top();
    default:
        return Prov::top();
    }
}

struct ProvState {
    std::vector<Prov> vregs;
    std::map<int32_t, Prov> slots;

    Prov get_vreg(uint32_t v) const {
        if (v == 0 || v >= vregs.size()) return Prov::bottom();
        return vregs[v];
    }
    void set_vreg(uint32_t v, const Prov& p) {
        if (v == 0 || v >= vregs.size()) return;
        vregs[v] = p;
    }
    Prov get_slot(int32_t off) const {
        auto it = slots.find(off);
        return it == slots.end() ? Prov::bottom() : it->second;
    }
    void set_slot(int32_t off, const Prov& p) {
        if (p.kind == Prov::Kind::Bottom) { slots.erase(off); return; }
        slots[off] = p;
    }
    void kill_overlapping_slots(int64_t lo, int64_t hi_excl) {
        for (auto it = slots.begin(); it != slots.end(); ) {
            const int64_t slo = int64_t(it->first);
            const int64_t shi = slo + 8;
            if (slo < hi_excl && lo < shi) {
                it = slots.erase(it);
            } else {
                ++it;
            }
        }
    }
    bool join_from(const ProvState& other,
                   std::vector<uint8_t>& vreg_widen,
                   std::map<int32_t, uint8_t>& slot_widen) {
        bool changed = false;
        const size_t nv = std::min(vregs.size(), other.vregs.size());
        for (size_t i = 1; i < nv; ++i) {
            if (other.vregs[i].kind == Prov::Kind::Bottom) continue;
            Prov j = join_prov(vregs[i], other.vregs[i]);
            if (j != vregs[i]) {
                if (vregs[i].kind != Prov::Kind::Bottom && ++vreg_widen[i] > 4)
                    j = Prov::top();
                if (j != vregs[i]) {
                    vregs[i] = j;
                    changed = true;
                }
            }
        }
        // Any slot present in one state and absent (Bottom = uninit/killed) in
        // the other becomes Top only if it was already initialized differently;
        // killing absent slots keeps the lattice finite and conservative.
        for (auto it = slots.begin(); it != slots.end(); ) {
            auto oit = other.slots.find(it->first);
            if (oit == other.slots.end()) {
                it = slots.erase(it);
                changed = true;
            } else {
                Prov j = join_prov(it->second, oit->second);
                if (j != it->second) {
                    if (++slot_widen[it->first] > 4) j = Prov::top();
                    if (j.kind == Prov::Kind::Top) {
                        it = slots.erase(it);
                        changed = true;
                    } else {
                        it->second = j;
                        changed = true;
                        ++it;
                    }
                } else {
                    ++it;
                }
            }
        }
        return changed;
    }
};

// A dominating unsigned strict upper-bound fact: `lhs <u rhs` (i.e. 0 <= lhs < rhs).
// Represents either a VReg (`slot == 0`) or a frame slot (`slot != 0`), paired
// with either a constant limit (`rhs_is_const == true`) or a VReg / frame slot /
// slice id.
struct BoundTerm {
    uint32_t vreg = 0;
    int32_t slot = 0;      // negative frame offset if backed by a slot
    int64_t imm = -1;      // >= 0 when constant
    uint32_t slice_id = 0; // non-zero if this term equals slice.len
    bool is_const = false;
    bool matches_idx(uint32_t idx_v, int32_t idx_slot) const {
        if (is_const) return false;
        if (idx_v != 0 && vreg == idx_v) return true;
        if (idx_slot != 0 && slot == idx_slot) return true;
        return false;
    }
};

struct BoundFact {
    BoundTerm lhs;
    BoundTerm rhs;
    bool inclusive = false; // false: lhs <u rhs; true: lhs <=u rhs (from BoundsCheck(lhs, rhs+1))
};

struct DomInfo {
    std::vector<int32_t> idom;        // block index -> idom index (-1 for unreachable/entry)
    std::vector<std::vector<size_t>> children;
    std::vector<uint32_t> tin, tout;
    std::vector<uint8_t> reachable;
    bool dominates(size_t a, size_t b) const {
        if (a >= reachable.size() || b >= reachable.size()) return false;
        if (!reachable[a] || !reachable[b]) return false;
        return tin[a] <= tin[b] && tout[b] <= tout[a];
    }
};

DomInfo compute_dominators(size_t n,
                           const std::vector<std::vector<size_t>>& preds,
                           const std::vector<std::vector<size_t>>& succs) {
    DomInfo d;
    d.idom.assign(n, -1);
    d.reachable.assign(n, 0);
    d.children.resize(n);
    d.tin.assign(n, 0);
    d.tout.assign(n, 0);
    if (n == 0) return d;

    // RPO from entry block 0.
    std::vector<size_t> postorder;
    std::vector<uint8_t> seen(n, 0);
    // Iterative RPO DFS to avoid overflowing host stack on 65k blocks.
    {
        struct Frame { size_t u; size_t si; };
        std::vector<Frame> st;
        seen[0] = 1;
        d.reachable[0] = 1;
        st.push_back({0, 0});
        while (!st.empty()) {
            Frame& top = st.back();
            if (top.si < succs[top.u].size()) {
                size_t v = succs[top.u][top.si++];
                if (!seen[v]) {
                    seen[v] = 1;
                    d.reachable[v] = 1;
                    st.push_back({v, 0});
                }
            } else {
                postorder.push_back(top.u);
                st.pop_back();
            }
        }
    }
    std::vector<int32_t> rpo_num(n, -1);
    std::vector<size_t> rpo;
    rpo.reserve(postorder.size());
    for (size_t i = postorder.size(); i-- > 0;) {
        rpo_num[postorder[i]] = int32_t(rpo.size());
        rpo.push_back(postorder[i]);
    }

    auto intersect = [&](int32_t b1, int32_t b2) -> int32_t {
        while (b1 != b2) {
            while (rpo_num[b1] > rpo_num[b2]) b1 = d.idom[b1];
            while (rpo_num[b2] > rpo_num[b1]) b2 = d.idom[b2];
        }
        return b1;
    };

    d.idom[0] = 0;
    bool changed = true;
    while (changed) {
        changed = false;
        for (size_t idx = 1; idx < rpo.size(); ++idx) {
            size_t b = rpo[idx];
            int32_t new_idom = -1;
            for (size_t p : preds[b]) {
                if (!d.reachable[p] || d.idom[p] == -1) continue;
                if (new_idom == -1) new_idom = int32_t(p);
                else new_idom = intersect(int32_t(p), new_idom);
            }
            if (new_idom != -1 && new_idom != d.idom[b]) {
                d.idom[b] = new_idom;
                changed = true;
            }
        }
    }
    for (size_t i = 1; i < n; ++i) {
        if (d.reachable[i] && d.idom[i] >= 0 && size_t(d.idom[i]) != i)
            d.children[size_t(d.idom[i])].push_back(i);
    }
    // Iterative Euler tour for O(1) dominance queries.
    uint32_t timer = 0;
    struct DFrame { size_t u; size_t ci; };
    std::vector<DFrame> dt;
    dt.push_back({0, 0});
    d.tin[0] = timer++;
    while (!dt.empty()) {
        DFrame& top = dt.back();
        if (top.ci < d.children[top.u].size()) {
            size_t c = d.children[top.u][top.ci++];
            d.tin[c] = timer++;
            dt.push_back({c, 0});
        } else {
            d.tout[top.u] = timer++;
            dt.pop_back();
        }
    }
    return d;
}

// Track VReg -> originating frame slot (when loaded via LoadFrame(src1==0)) and
// copy/Move equivalence within a block, plus simple scaled/sub arithmetic.
struct SymInfo {
    int32_t slot = 0;        // negative frame slot this VReg was loaded from (0 = none)
    uint32_t slice_id = 0;   // slice_id if this VReg holds a slice's len
    // For sub-slice offset: off = lo_v * esz (or lo_v when esz == 1)
    uint32_t scale_src = 0;
    uint64_t scale_factor = 0;
    // For sub-slice len: nl = hi - lo
    uint32_t sub_hi = 0;
    uint32_t sub_lo = 0;
    // For BoundsCheck(idx, lp1) where lp1 = lim + 1 (sub-slice range check)
    uint32_t plus1_src = 0;
    int32_t plus1_slot = 0;
    bool is_plus1 = false;
    // Non-negative tracking for signed loop compares (bounds-elim)
    bool nonneg = false;
};

} // namespace

bool verify_thin_ir_provenance(const ThinFunction& thf, std::string* err,
                               uint64_t global_size, bool save_slot_rules) {
    const size_t nblocks = thf.blocks.size();
    if (nblocks == 0) return true;

    const int32_t frame_size = thf.frame.frame_size;
    const int64_t save_off = int64_t(thf.frame.rbx_save_offset);
    // Size provenance vectors from the actually referenced VRegs rather than
    // the attacker-controlled declared_max_vreg header field (which can be up
    // to IR_MAX_VREGS = 16M on a tiny blob). Also bound max_vreg and
    // nblocks * max_vreg so sizeof(Prov) (~112 B) * 2 vectors stays well under
    // libFuzzer's RSS limit on fuzzed/pathological CFGs.
    constexpr uint32_t kMaxProvVRegs = 65536u;
    uint32_t max_vreg = 1;
    bool vreg_overflow = false;
    auto bump_vreg = [&](uint32_t v) {
        if (v >= kMaxProvVRegs) { vreg_overflow = true; return; }
        if (v >= max_vreg) max_vreg = v + 1;
    };
    for (const auto& blk : thf.blocks) {
        for (const auto& in : blk.instrs) {
            bump_vreg(in.dst); bump_vreg(in.src1); bump_vreg(in.src2);
            if (in.dst != 0 && in.meta.type &&
                (in.meta.type->is_slice || in.meta.type->is_lambda))
                bump_vreg(in.dst + 1);
            for (uint32_t a : in.args) bump_vreg(a);
        }
        bump_vreg(blk.term.cond);
        bump_vreg(blk.term.ret);
    }
    if (vreg_overflow || max_vreg > kMaxProvVRegs) {
        if (err) *err = "thin_ir_ser: provenance: vreg index exceeds verifier limit";
        return false;
    }
    constexpr uint64_t kMaxProvStateCells = 262144ull;
    if (uint64_t(nblocks) > kMaxProvStateCells / uint64_t(max_vreg)) {
        if (err) *err = "thin_ir_ser: provenance: state size exceeds verifier limit";
        return false;
    }

    // Precompute validated struct layout sizes and lookup map.
    std::unordered_map<std::string, int64_t> sl_sizes;
    std::unordered_map<std::string, const ThinStructLayout*> sl_map;
    sl_sizes.reserve(thf.struct_layouts.size());
    sl_map.reserve(thf.struct_layouts.size());
    for (const auto& sl : thf.struct_layouts) {
        sl_sizes.emplace(sl.name, int64_t(sl.size));
        sl_map.emplace(sl.name, &sl);
    }

    // Build block-id -> block-index map + CFG edges.
    std::vector<size_t> id_to_idx(nblocks, 0);
    for (size_t i = 0; i < nblocks; ++i) id_to_idx[thf.blocks[i].id] = i;

    std::vector<std::vector<size_t>> succs(nblocks), preds(nblocks);
    auto add_edge = [&](size_t u, size_t v) {
        for (size_t ex : succs[u]) if (ex == v) return;
        succs[u].push_back(v);
        preds[v].push_back(u);
    };
    for (size_t bi = 0; bi < nblocks; ++bi) {
        const ThinBlock& blk = thf.blocks[bi];
        for (const auto& in : blk.instrs) {
            if (in.op == ThinOp::TryCatch && in.meta.slot >= 0 &&
                size_t(in.meta.slot) < nblocks) {
                add_edge(bi, id_to_idx[size_t(in.meta.slot)]);
            }
        }
        if (blk.term.kind == TermKind::Jmp) {
            add_edge(bi, id_to_idx[blk.term.target]);
        } else if (blk.term.kind == TermKind::Branch) {
            add_edge(bi, id_to_idx[blk.term.target]);
            add_edge(bi, id_to_idx[blk.term.false_target]);
        }
    }

    const DomInfo dom = compute_dominators(nblocks, preds, succs);

    // Assign deterministic slice IDs to each slice-producing site.
    uint32_t next_slice_id = 1;
    std::vector<uint32_t> param_slice_ids(thf.frame.params.size(), 0);
    for (size_t i = 0; i < thf.frame.params.size(); ++i) {
        if (thf.frame.params[i].ty && thf.frame.params[i].ty->is_slice)
            param_slice_ids[i] = next_slice_id++;
    }
    std::vector<std::vector<uint32_t>> instr_slice_ids(nblocks);
    for (size_t bi = 0; bi < nblocks; ++bi) {
        const auto& ins = thf.blocks[bi].instrs;
        instr_slice_ids[bi].assign(ins.size(), 0);
        for (size_t ii = 0; ii < ins.size(); ++ii) {
            const ThinInstr& in = ins[ii];
            const bool call = in.op == ThinOp::CallNative || in.op == ThinOp::CallScript ||
                              in.op == ThinOp::CallIndirect || in.op == ThinOp::CallCrossModule;
            if (in.op == ThinOp::MakeSlice ||
                in.op == ThinOp::ConstStringRef ||
                in.op == ThinOp::StringDecrypt ||
                (in.op == ThinOp::LoadGlobal && in.meta.type && in.meta.type->is_slice) ||
                (call && in.ret_type && in.ret_type->is_slice)) {
                instr_slice_ids[bi][ii] = next_slice_id++;
            }
        }
    }

    // Recursively seed slice fields inside a validated by-value struct/array
    // slot (used for incoming struct params and hidden struct-return slots).
    std::function<void(ProvState&, int32_t, const Type*, int)> seed_aggregate_slices;
    seed_aggregate_slices = [&](ProvState& st, int32_t base_off, const Type* t, int depth) {
        if (!t || depth > 32) return;
        if (t->is_slice) {
            Prov sp;
            sp.kind = Prov::Kind::SlicePtr;
            sp.elem_sz = prov_type_bytes(t->elem.get(), sl_sizes);
            sp.slice_id = next_slice_id++;
            sp.len_slot = base_off + 8;
            st.set_slot(base_off, sp);
            Prov sl;
            sl.kind = Prov::Kind::SliceLen;
            sl.slice_id = sp.slice_id;
            st.set_slot(base_off + 8, sl);
            return;
        }
        if (t->array_len > 0 && t->elem) {
            // Only recurse when the element type could contain a slice.
            if (t->elem->is_slice || (!t->elem->struct_name.empty() && t->elem->prim == Prim::Void)) {
                const uint64_t esz = prov_type_bytes(t->elem.get(), sl_sizes);
                if (esz > 0 && t->array_len <= 1024) {
                    for (uint32_t k = 0; k < t->array_len; ++k) {
                        int64_t off = 0;
                        if (!safe_add_i64(int64_t(base_off), int64_t(k) * int64_t(esz), off)) break;
                        if (off < -int64_t(frame_size) || off >= 0) break;
                        seed_aggregate_slices(st, int32_t(off), t->elem.get(), depth + 1);
                    }
                }
            }
            return;
        }
        if (t->prim == Prim::Void && !t->struct_name.empty() && !t->is_fn_handle && !t->is_lambda) {
            auto it = sl_map.find(t->struct_name);
            if (it == sl_map.end()) return;
            for (const auto& fld : it->second->fields) {
                int64_t off = 0;
                if (!safe_add_i64(int64_t(base_off), int64_t(fld.offset), off)) continue;
                if (off < -int64_t(frame_size) || off >= 0) continue;
                seed_aggregate_slices(st, int32_t(off), fld.ty, depth + 1);
            }
        }
    };

    // Build initial entry state from frame plan.
    ProvState entry;
    entry.vregs.assign(max_vreg, Prov::bottom());
    for (size_t i = 0; i < thf.frame.params.size(); ++i) {
        const auto& p = thf.frame.params[i];
        if (!p.ty) continue;
        if (p.ty->is_slice) {
            Prov sp;
            sp.kind = Prov::Kind::SlicePtr;
            sp.elem_sz = prov_type_bytes(p.ty->elem.get(), sl_sizes);
            sp.slice_id = param_slice_ids[i];
            sp.len_slot = p.off + 8;
            entry.set_slot(p.off, sp);
            Prov sl;
            sl.kind = Prov::Kind::SliceLen;
            sl.slice_id = param_slice_ids[i];
            entry.set_slot(p.off + 8, sl);
        } else if (p.ty->prim == Prim::Void && !p.ty->struct_name.empty() && !p.ty->is_fn_handle) {
            seed_aggregate_slices(entry, p.off, p.ty, 0);
        } else if (p.ty->array_len > 0) {
            seed_aggregate_slices(entry, p.off, p.ty, 0);
        }
    }
    if (thf.frame.returns_struct_by_ptr) {
        Prov sr;
        sr.kind = Prov::Kind::StructRetPtr;
        sr.elem_sz = prov_type_bytes(thf.ret_type, sl_sizes);
        entry.set_slot(thf.frame.struct_ret_ptr_offset, sr);
    }

    // Identify non-negative frame slots (simple loop induction proof for
    // bounds-elim: initialized to ConstInt >= 0, every StoreFrame is either
    // ConstInt >= 0 or load(slot) + ConstInt >= 0 with no aliasing write).
    std::unordered_set<int32_t> nonneg_slots;
    {
        std::unordered_map<int32_t, bool> ok;
        std::unordered_set<int32_t> seen_init;
        auto is_nonneg_expr = [&](size_t bi, size_t ii, uint32_t v, int32_t target_slot) -> bool {
            if (v == 0) return false;
            const auto& ins = thf.blocks[bi].instrs;
            for (size_t k = ii; k-- > 0;) {
                const ThinInstr& d = ins[k];
                if (d.dst != v) continue;
                if (d.op == ThinOp::ConstInt) return d.imm.i >= 0;
                if (d.op == ThinOp::Add) {
                    int64_t step = -1;
                    uint32_t base_v = 0;
                    if (d.src1 != 0 && d.src2 == 0) { base_v = d.src1; step = d.imm.i; }
                    else if (d.src1 != 0 && d.src2 != 0) {
                        for (size_t m = k; m-- > 0;) {
                            if (ins[m].dst == d.src2 && ins[m].op == ThinOp::ConstInt) {
                                step = ins[m].imm.i; base_v = d.src1; break;
                            }
                            if (ins[m].dst == d.src1 && ins[m].op == ThinOp::ConstInt) {
                                step = ins[m].imm.i; base_v = d.src2; break;
                            }
                        }
                    }
                    if (step < 0 || step > 16 || base_v == 0) return false;
                    for (size_t m = k; m-- > 0;) {
                        if (ins[m].dst == base_v)
                            return ins[m].op == ThinOp::LoadFrame && ins[m].src1 == 0 &&
                                   ins[m].meta.frame_off == target_slot;
                    }
                }
                return false;
            }
            return false;
        };
        for (size_t bi = 0; bi < nblocks; ++bi) {
            if (!dom.reachable[bi]) continue;
            const auto& ins = thf.blocks[bi].instrs;
            for (size_t ii = 0; ii < ins.size(); ++ii) {
                const ThinInstr& in = ins[ii];
                if (in.op == ThinOp::StoreFrame && in.src2 == 0 && in.meta.field_off == 0) {
                    int32_t so = in.meta.frame_off;
                    if (!seen_init.count(so)) { seen_init.insert(so); ok[so] = true; }
                    if (!is_nonneg_expr(bi, ii, in.src1, so)) ok[so] = false;
                } else if (in.op == ThinOp::CopyBytes && in.dst == 0 &&
                           !(in.meta.base_kind == AbsFixup::GlobalsBase && in.src1 != 0)) {
                    int64_t lo = int64_t(in.meta.frame_off);
                    int64_t hi = lo + std::max<int64_t>(in.meta.len, 0);
                    for (auto& kv : ok)
                        if (int64_t(kv.first) < hi && lo < int64_t(kv.first) + 8)
                            kv.second = false;
                } else if (in.dst != 0 && in.meta.frame_off != 0 &&
                           in.op != ThinOp::IndexAddr && in.op != ThinOp::MakeSlice) {
                    // Implicit spill write to a local slot invalidates nonneg proof
                    int64_t lo = int64_t(in.meta.frame_off);
                    int64_t hi = lo + 16;
                    for (auto& kv : ok)
                        if (int64_t(kv.first) < hi && lo < int64_t(kv.first) + 8)
                            kv.second = false;
                }
            }
        }
        // Only treat a slot as proven non-negative if it's a pure induction
        // slot (no indirect StoreAddr/StoreFrame(src2!=0) in the same function).
        bool has_indirect_write = false;
        for (size_t bi = 0; bi < nblocks && !has_indirect_write; ++bi) {
            if (!dom.reachable[bi]) continue;
            for (const auto& in : thf.blocks[bi].instrs) {
                if (in.op == ThinOp::StoreAddr ||
                    (in.op == ThinOp::StoreFrame && in.src2 != 0) ||
                    (in.op == ThinOp::CopyBytes && in.dst != 0)) {
                    has_indirect_write = true;
                    break;
                }
            }
        }
        if (!has_indirect_write) {
            for (const auto& kv : ok)
                if (kv.second) nonneg_slots.insert(kv.first);
        }
    }

    auto fail = [&](const std::string& msg) -> bool {
        if (err) *err = "thin_ir_ser: provenance: " + msg;
        return false;
    };

    // Helper: check a bounds fact list for whether `(idx_v, idx_slot)` has a
    // dominating strict upper bound `idx <u limit`. Returns true if found,
    // filling `out_const_lim` (>= 0) when a constant upper bound is known,
    // and checking `req_slice_id` / `req_len_slot` / `req_len_vreg` / `req_len_const`
    // when indexing a SlicePtr.
    auto check_bound_facts = [&](const std::vector<BoundFact>& facts,
                                 uint32_t idx_v, int32_t idx_slot,
                                 const std::vector<SymInfo>& syms,
                                 const ProvState& st,
                                 bool need_slice_match,
                                 const Prov& base_prov,
                                 int64_t& out_const_lim) -> bool {
        out_const_lim = -1;
        // Direct upper-bound resolution with transitive chain depth <= 6
        // (handles view-index fast path: hi <u N+1, i <u hi => i <u N).
        // Returns the EXCLUSIVE upper bound `ub` such that `t <u ub`.
        // Therefore, for any `x <u t` where `t` is non-constant, `t <= ub - 1`,
        // so `x <u ub - 1` (exact off-by-one tightening!).
        std::function<int64_t(const BoundTerm&, int)> resolve_const_ub =
            [&](const BoundTerm& t, int depth) -> int64_t {
                if (t.is_const) return t.imm;
                if (depth > 6) return -1;
                if (t.vreg != 0) {
                    Prov pv = st.get_vreg(t.vreg);
                    if (pv.kind == Prov::Kind::ConstInt && pv.lo >= 0) return pv.lo;
                }
                if (t.slot != 0) {
                    Prov ps = st.get_slot(t.slot);
                    if (ps.kind == Prov::Kind::ConstInt && ps.lo >= 0) return ps.lo;
                }
                int64_t best = -1;
                for (const auto& f : facts) {
                    if ((t.vreg != 0 && f.lhs.vreg == t.vreg) ||
                        (t.slot != 0 && f.lhs.slot == t.slot)) {
                        int64_t ub = -1;
                        if (f.rhs.is_const) {
                            ub = f.inclusive ? (f.rhs.imm < INT64_MAX ? f.rhs.imm + 1 : -1) : f.rhs.imm;
                        } else {
                            int64_t r = resolve_const_ub(f.rhs, depth + 1);
                            if (f.inclusive) ub = r;          // t <= f.rhs <u r => t <u r
                            else if (r > 0) ub = r - 1;       // t < f.rhs <u r => t <u r - 1
                            else if (r == 0) ub = 0;
                        }
                        if (ub >= 0 && (best < 0 || ub < best)) best = ub;
                    }
                }
                return best;
            };
        (void)syms;

        bool matched = false;
        for (const auto& f : facts) {
            if (!f.lhs.matches_idx(idx_v, idx_slot)) continue;
            // Constant exclusive upper bound for idx:
            int64_t cub = -1;
            if (f.rhs.is_const) {
                cub = f.inclusive ? (f.rhs.imm < INT64_MAX ? f.rhs.imm + 1 : -1) : f.rhs.imm;
            } else {
                int64_t r = resolve_const_ub(f.rhs, 0);
                if (f.inclusive) cub = r;
                else if (r > 0) cub = r - 1;
                else if (r == 0) cub = 0;
            }
            if (cub >= 0 && (out_const_lim < 0 || cub < out_const_lim))
                out_const_lim = cub;

            if (!need_slice_match) {
                if (cub >= 0) matched = true;
                continue;
            }
            // Slice indexing requires STRICT `idx <u len`!
            if (base_prov.len_const >= 0 && cub >= 0 && cub <= base_prov.len_const) {
                matched = true;
                continue;
            }
            if (!f.inclusive) {
                if (base_prov.slice_id != 0 && f.rhs.slice_id == base_prov.slice_id) {
                    matched = true;
                    continue;
                }
                if (base_prov.len_vreg != 0 && f.rhs.vreg == base_prov.len_vreg) {
                    matched = true;
                    continue;
                }
                if (base_prov.len_slot != 0 && f.rhs.slot == base_prov.len_slot) {
                    matched = true;
                    continue;
                }
            }
        }
        return matched;
    };

    // Helper: check if `(v, slot)` has `<= limit` proof (i.e. `< limit + 1`),
    // transitively up to depth 6 (handles `lo <= hi && hi <= base.len` for
    // `s[lo..hi]` and `pool[f()]` which lowers to `items[f()..len][0]`).
    auto check_le_facts = [&](const std::vector<BoundFact>& facts,
                              uint32_t v, int32_t slot,
                              uint32_t lim_v, int32_t lim_slot,
                              uint32_t lim_slice_id, int64_t lim_const) -> bool {
        if (v == 0 && slot == 0) return false;
        std::function<bool(uint32_t, int32_t, int)> dfs =
            [&](uint32_t cv, int32_t cs, int depth) -> bool {
                if (depth > 6) return false;
                for (const auto& f : facts) {
                    if (!f.lhs.matches_idx(cv, cs)) continue;
                    if (lim_const >= 0 && f.rhs.is_const &&
                        f.rhs.imm <= (f.inclusive ? lim_const : lim_const + 1))
                        return true;
                    if (lim_v != 0 && f.rhs.vreg == lim_v) return true;
                    if (lim_slot != 0 && f.rhs.slot == lim_slot) return true;
                    if (lim_slice_id != 0 && f.rhs.slice_id == lim_slice_id) return true;
                    if (!f.rhs.is_const && (f.rhs.vreg != 0 || f.rhs.slot != 0)) {
                        if (dfs(f.rhs.vreg, f.rhs.slot, depth + 1)) return true;
                    }
                }
                return false;
            };
        return dfs(v, slot, 0);
    };

    // Helper: check a computed memory access `[base + disp, +span)`.
    auto check_deref = [&](const ThinInstr& in, const Prov& bp,
                           int64_t disp, uint64_t span,
                           bool is_write, const char* opname) -> bool {
        int64_t lo = 0, hi = 0;
        switch (bp.kind) {
        case Prov::Kind::FrameAddr: {
            if (!safe_add_i64(bp.lo, disp, lo))
                return fail(std::string(opname) + " frame offset overflow");
            if (!safe_add_i64(bp.hi, disp, hi) || !safe_add_i64(hi, int64_t(span), hi))
                return fail(std::string(opname) + " frame end offset overflow");
            if (!prov_frame_range_ok(lo, hi, frame_size, save_off, save_slot_rules))
                return fail(std::string(opname) + " frame access [" + std::to_string(lo) +
                            ", " + std::to_string(hi) + ") outside frame [-" +
                            std::to_string(frame_size) + ", 0) or overlaps saved register slot");
            return true;
        }
        case Prov::Kind::GlobalAddr: {
            if (!safe_add_i64(bp.lo, disp, lo))
                return fail(std::string(opname) + " global offset overflow");
            if (!safe_add_i64(bp.hi, disp, hi) || !safe_add_i64(hi, int64_t(span), hi))
                return fail(std::string(opname) + " global end offset overflow");
            if (!prov_global_range_ok(lo, hi, global_size))
                return fail(std::string(opname) + " global access [" + std::to_string(lo) +
                            ", " + std::to_string(hi) + ") outside globals block");
            return true;
        }
        case Prov::Kind::SliceElem: {
            if (is_write && bp.readonly)
                return fail(std::string(opname) + " writes through read-only slice element");
            if (disp < 0)
                return fail(std::string(opname) + " negative displacement on slice element");
            uint64_t end = 0;
            if (!safe_add_i64(disp, int64_t(span), hi) || hi < 0)
                return fail(std::string(opname) + " slice element displacement overflow");
            end = uint64_t(hi);
            if (bp.elem_sz > 0) {
                if (end > bp.elem_sz)
                    return fail(std::string(opname) + " displacement " + std::to_string(disp) +
                                " (+" + std::to_string(span) + ") exceeds slice element size " +
                                std::to_string(bp.elem_sz));
            } else if (disp != 0) {
                return fail(std::string(opname) + " non-zero displacement on unsized slice element");
            }
            return true;
        }
        case Prov::Kind::StructRetPtr: {
            if (disp < 0)
                return fail(std::string(opname) + " negative displacement on struct return pointer");
            if (!safe_add_i64(disp, int64_t(span), hi) || hi < 0)
                return fail(std::string(opname) + " struct return pointer displacement overflow");
            if (bp.elem_sz > 0 && uint64_t(hi) > bp.elem_sz)
                return fail(std::string(opname) + " displacement exceeds struct return size");
            return true;
        }
        case Prov::Kind::SlicePtr: {
            if (is_write && bp.readonly)
                return fail(std::string(opname) + " writes through read-only slice pointer");
            // Direct access at offset 0 on a slice base is rejected unless
            // proven inside element/backing size (use IndexAddr).
            if (bp.has_backing && bp.backing_is_frame) {
                if (!safe_add_i64(bp.lo, disp, lo) || !safe_add_i64(lo, int64_t(span), hi))
                    return fail(std::string(opname) + " frame slice offset overflow");
                if (lo < bp.lo || hi > bp.hi ||
                    !prov_frame_range_ok(lo, hi, frame_size, save_off, save_slot_rules))
                    return fail(std::string(opname) + " access outside backing frame slice");
                return true;
            }
            if (bp.has_backing && bp.backing_is_global) {
                if (!safe_add_i64(bp.lo, disp, lo) || !safe_add_i64(lo, int64_t(span), hi))
                    return fail(std::string(opname) + " global slice offset overflow");
                if (lo < bp.lo || hi > bp.hi || !prov_global_range_ok(lo, hi, global_size))
                    return fail(std::string(opname) + " access outside backing global slice");
                return true;
            }
            return fail(std::string(opname) + " dereferences unchecked slice base directly (requires IndexAddr)");
        }
        default:
            (void)in;
            return fail(std::string(opname) + " base pointer has no valid provenance");
        }
    };

    // Helper: transfer one instruction over `st`, `syms`, and `facts`.
    // When `verify_ops == true`, enforces every provenance/bounds/dominance rule.
    auto transfer_instr = [&](size_t bi, size_t ii, const ThinInstr& in,
                              ProvState& st,
                              std::vector<SymInfo>& syms,
                              std::vector<BoundFact>& facts,
                              bool verify_ops) -> bool {
        auto kill_vreg_facts = [&](uint32_t v) {
            if (v == 0) return;
            for (auto it = facts.begin(); it != facts.end(); ) {
                if (it->lhs.vreg == v || it->rhs.vreg == v) it = facts.erase(it);
                else ++it;
            }
            if (v < syms.size()) syms[v] = SymInfo{};
        };
        auto kill_slot_facts = [&](int64_t lo, int64_t hi_excl) {
            for (auto it = facts.begin(); it != facts.end(); ) {
                if (it->lhs.slot != 0 && int64_t(it->lhs.slot) < hi_excl && lo < int64_t(it->lhs.slot) + 8)
                    it->lhs.slot = 0;
                if (it->rhs.slot != 0 && int64_t(it->rhs.slot) < hi_excl && lo < int64_t(it->rhs.slot) + 8)
                    it->rhs.slot = 0;
                if ((it->lhs.vreg == 0 && it->lhs.slot == 0 && !it->lhs.is_const) ||
                    (it->rhs.vreg == 0 && it->rhs.slot == 0 && !it->rhs.is_const && it->rhs.slice_id == 0)) {
                    it = facts.erase(it);
                } else {
                    ++it;
                }
            }
        };
        auto is_pair_def = [&](const ThinInstr& x) -> bool {
            if (x.meta.type && (x.meta.type->is_slice || x.meta.type->is_lambda)) return true;
            if (x.ret_type && (x.ret_type->is_slice || x.ret_type->is_lambda)) return true;
            return x.op == ThinOp::ConstStringRef || x.op == ThinOp::StringDecrypt ||
                   x.op == ThinOp::MakeSlice;
        };

        // Pre-record implicit frame spill home overwrite (optional home for dst).
        auto apply_dst_home_kill = [&](int32_t fo, uint64_t span) {
            if (fo == 0) return;
            st.kill_overlapping_slots(int64_t(fo), int64_t(fo) + int64_t(span));
            kill_slot_facts(int64_t(fo), int64_t(fo) + int64_t(span));
        };

        switch (in.op) {
        case ThinOp::ConstInt:
        case ThinOp::ConstBool: {
            apply_dst_home_kill(in.meta.frame_off, 8);
            kill_vreg_facts(in.dst);
            st.set_vreg(in.dst, Prov::constant(in.imm.i));
            if (in.meta.frame_off != 0)
                st.set_slot(in.meta.frame_off, Prov::constant(in.imm.i));
            return true;
        }
        case ThinOp::ConstFloat: {
            apply_dst_home_kill(in.meta.frame_off, 8);
            kill_vreg_facts(in.dst);
            st.set_vreg(in.dst, Prov::top());
            return true;
        }
        case ThinOp::ConstStringRef:
        case ThinOp::StringDecrypt: {
            const bool is_decrypt = (in.op == ThinOp::StringDecrypt);
            int64_t data_off = 0;
            if (is_decrypt) {
                int64_t len = std::max<int64_t>(in.meta.len, 0);
                data_off = (in.meta.data_temp_off != 0) ? int64_t(in.meta.data_temp_off) : int64_t(in.meta.frame_off);
                st.kill_overlapping_slots(data_off, data_off + len);
                kill_slot_facts(data_off, data_off + len);
            }
            apply_dst_home_kill(in.meta.frame_off, 16);
            kill_vreg_facts(in.dst);
            kill_vreg_facts(in.dst + 1);
            Prov sp;
            sp.kind = Prov::Kind::SlicePtr;
            // StringDecrypt copies bytes into a writable per-call frame buffer
            // (Ember string-literal slices are mutable copies). Only
            // ConstStringRef points into shared read-only rodata.
            sp.readonly = !is_decrypt;
            if (is_decrypt) {
                sp.has_backing = true;
                sp.backing_is_frame = true;
                sp.lo = data_off;
                sp.hi = data_off + std::max<int64_t>(in.meta.len, 0);
            }
            sp.elem_sz = 1;
            sp.len_const = in.meta.len;
            sp.slice_id = instr_slice_ids[bi][ii];
            sp.len_vreg = in.dst + 1;
            if (in.meta.frame_off != 0 &&
                (in.op == ThinOp::ConstStringRef || in.meta.data_temp_off != 0)) {
                sp.len_slot = in.meta.frame_off + 8;
                st.set_slot(in.meta.frame_off, sp);
                st.set_slot(in.meta.frame_off + 8, Prov::constant(in.meta.len));
            }
            st.set_vreg(in.dst, sp);
            st.set_vreg(in.dst + 1, Prov::constant(in.meta.len));
            return true;
        }
        case ThinOp::Move: {
            const bool pair = is_pair_def(in) ||
                              (in.meta.type == nullptr && st.get_vreg(in.src1).kind == Prov::Kind::SlicePtr);
            Prov p0 = st.get_vreg(in.src1);
            Prov p1 = pair ? st.get_vreg(in.src1 + 1) : Prov::bottom();
            SymInfo s0 = (in.src1 < syms.size()) ? syms[in.src1] : SymInfo{};
            SymInfo s1 = (pair && in.src1 + 1 < syms.size()) ? syms[in.src1 + 1] : SymInfo{};
            apply_dst_home_kill(in.meta.frame_off, pair ? 16 : 8);
            kill_vreg_facts(in.dst);
            if (pair) kill_vreg_facts(in.dst + 1);
            if (in.dst != 0) {
                st.set_vreg(in.dst, p0);
                if (in.dst < syms.size()) syms[in.dst] = s0;
                if (pair && in.dst + 1 < max_vreg) {
                    st.set_vreg(in.dst + 1, p1);
                    if (in.dst + 1 < syms.size()) syms[in.dst + 1] = s1;
                    // Propagate len_vreg when moving a slice pair
                    if (p0.kind == Prov::Kind::SlicePtr && p0.len_vreg == in.src1 + 1) {
                        p0.len_vreg = in.dst + 1;
                        st.set_vreg(in.dst, p0);
                    }
                }
                if (in.meta.frame_off != 0) {
                    if (pair) {
                        if (p0.kind == Prov::Kind::SlicePtr) p0.len_slot = in.meta.frame_off + 8;
                        st.set_slot(in.meta.frame_off, p0);
                        st.set_slot(in.meta.frame_off + 8, p1);
                    } else {
                        st.set_slot(in.meta.frame_off, p0);
                    }
                }
            }
            return true;
        }
        case ThinOp::LoadFrame: {
            const bool pair = in.meta.type && (in.meta.type->is_slice || in.meta.type->is_lambda);
            if (in.src1 == 0) {
                Prov p0 = st.get_slot(in.meta.frame_off);
                Prov p1 = pair ? st.get_slot(in.meta.frame_off + 8) : Prov::bottom();
                kill_vreg_facts(in.dst);
                if (pair) kill_vreg_facts(in.dst + 1);
                if (in.dst != 0) {
                    if (pair) {
                        // A slice loaded from {slot, slot+8}: bind len_vreg and len_slot
                        if (p0.kind == Prov::Kind::SlicePtr) {
                            p0.len_slot = in.meta.frame_off + 8;
                            p0.len_vreg = in.dst + 1;
                        }
                        st.set_vreg(in.dst, p0);
                        st.set_vreg(in.dst + 1, p1);
                        if (in.dst + 1 < syms.size()) {
                            syms[in.dst + 1].slot = in.meta.frame_off + 8;
                            if (p0.kind == Prov::Kind::SlicePtr)
                                syms[in.dst + 1].slice_id = p0.slice_id;
                        }
                    } else {
                        st.set_vreg(in.dst, p0);
                        if (in.dst < syms.size()) {
                            syms[in.dst].slot = in.meta.frame_off;
                            if (p0.kind == Prov::Kind::SliceLen)
                                syms[in.dst].slice_id = p0.slice_id;
                        }
                    }
                }
                return true;
            }
            // Computed LoadFrame: [src1 + field_off]
            const Prov bp = st.get_vreg(in.src1);
            if (verify_ops) {
                const uint64_t span = prov_access_span(in, /*is_load=*/true);
                if (!check_deref(in, bp, int64_t(in.meta.field_off), span,
                                 /*is_write=*/false, "LoadFrame"))
                    return false;
            }
            Prov res0 = Prov::top();
            Prov res1 = Prov::top();
            int32_t exact_slot = 0;
            if (bp.kind == Prov::Kind::FrameAddr) {
                int64_t slo = 0, shi = 0;
                if (safe_add_i64(bp.lo, int64_t(in.meta.field_off), slo) &&
                    safe_add_i64(bp.hi, int64_t(in.meta.field_off), shi)) {
                    if (slo == shi && slo >= -int64_t(frame_size) && slo < 0) {
                        exact_slot = int32_t(slo);
                        res0 = st.get_slot(exact_slot);
                        if (pair) res1 = st.get_slot(exact_slot + 8);
                    } else if (pair && bp.elem_sz >= 16 && (shi - slo) <= 4096) {
                        // Local fixed array of slices indexed dynamically: join
                        // over aligned element slots in [slo, shi].
                        Prov j0 = Prov::bottom();
                        Prov j1 = Prov::bottom();
                        for (int64_t off = slo; off <= shi; off += int64_t(bp.elem_sz)) {
                            if (off < -int64_t(frame_size) || off >= 0) { j0 = Prov::top(); break; }
                            j0 = join_prov(j0, st.get_slot(int32_t(off)));
                            j1 = join_prov(j1, st.get_slot(int32_t(off + 8)));
                        }
                        if (j0.kind != Prov::Kind::Bottom) res0 = j0;
                        if (j1.kind != Prov::Kind::Bottom) res1 = j1;
                    }
                }
            }
            apply_dst_home_kill(in.meta.frame_off, pair ? 16 : 8);
            kill_vreg_facts(in.dst);
            if (pair) kill_vreg_facts(in.dst + 1);
            if (in.dst != 0) {
                if (pair && res0.kind == Prov::Kind::SlicePtr) {
                    res0.len_vreg = in.dst + 1;
                    if (exact_slot != 0) res0.len_slot = exact_slot + 8;
                    if (in.meta.frame_off != 0) res0.len_slot = in.meta.frame_off + 8;
                }
                st.set_vreg(in.dst, res0.kind == Prov::Kind::Bottom ? Prov::top() : res0);
                if (pair) {
                    st.set_vreg(in.dst + 1, res1.kind == Prov::Kind::Bottom ? Prov::top() : res1);
                    if (in.dst + 1 < syms.size()) {
                        if (exact_slot != 0) syms[in.dst + 1].slot = exact_slot + 8;
                        if (res0.kind == Prov::Kind::SlicePtr) syms[in.dst + 1].slice_id = res0.slice_id;
                    }
                }
                if (in.meta.frame_off != 0) {
                    if (pair && res0.kind == Prov::Kind::SlicePtr) {
                        st.set_slot(in.meta.frame_off, res0);
                        st.set_slot(in.meta.frame_off + 8, res1.kind == Prov::Kind::Bottom ? Prov::top() : res1);
                    } else if (res0.kind != Prov::Kind::Bottom) {
                        st.set_slot(in.meta.frame_off, res0);
                    }
                }
            }
            return true;
        }
        case ThinOp::StoreFrame: {
            if (in.src2 != 0) {
                // Computed StoreFrame: [src2 + frame_off] = src1
                const Prov bp = st.get_vreg(in.src2);
                const uint64_t span = prov_access_span(in, /*is_load=*/false);
                if (verify_ops) {
                    if (!check_deref(in, bp, int64_t(in.meta.frame_off), span,
                                     /*is_write=*/true, "StoreFrame"))
                        return false;
                }
                if (bp.kind == Prov::Kind::FrameAddr) {
                    int64_t lo = 0, hi = 0;
                    if (safe_add_i64(bp.lo, int64_t(in.meta.frame_off), lo) &&
                        safe_add_i64(bp.hi, int64_t(in.meta.frame_off), hi) &&
                        safe_add_i64(hi, int64_t(span), hi)) {
                        st.kill_overlapping_slots(lo, hi);
                        kill_slot_facts(lo, hi);
                    }
                }
                return true;
            }
            // Direct StoreFrame: [fp + frame_off] = src1
            const bool pair = (in.meta.type && (in.meta.type->is_slice || in.meta.type->is_lambda)) ||
                              (in.meta.type == nullptr && st.get_vreg(in.src1).kind == Prov::Kind::SlicePtr);
            const uint64_t span = pair ? 16 : prov_access_span(in, /*is_load=*/false);
            const int64_t lo = int64_t(in.meta.frame_off);
            const int64_t hi = lo + int64_t(span);
            Prov p0 = st.get_vreg(in.src1);
            Prov p1 = pair ? st.get_vreg(in.src1 + 1) : Prov::bottom();
            // Detect sub-slice pair assembly:
            //   StoreFrame(np: SubSlicePtr, tmp)
            //   StoreFrame(nl: SubSliceLen, tmp + 8)
            // Or backing array slice assembly:
            //   StoreFrame(pv: FrameAddr/GlobalAddr/SliceElem, tmp)
            //   StoreFrame(len: ConstInt(n), tmp + 8)
            Prov prev_word = st.get_slot(in.meta.frame_off - 8);
            st.kill_overlapping_slots(lo, hi);
            kill_slot_facts(lo, hi);
            if (pair) {
                if (p0.kind == Prov::Kind::SlicePtr) {
                    p0.len_slot = in.meta.frame_off + 8;
                    st.set_slot(in.meta.frame_off, p0);
                    if (p1.kind == Prov::Kind::ConstInt)
                        st.set_slot(in.meta.frame_off + 8, p1);
                    else {
                        Prov sl;
                        sl.kind = Prov::Kind::SliceLen;
                        sl.slice_id = p0.slice_id;
                        st.set_slot(in.meta.frame_off + 8, sl);
                    }
                }
            } else if (in.meta.field_off == 0) {
                // Helper: check if `hi` (either vreg/slot or constant) is <= parent len.
                auto sub_hi_ok = [&](const Prov& sp_sub, const Prov& len_p) -> bool {
                    if (len_p.kind == Prov::Kind::ConstInt) {
                        if (len_p.lo < 0) return false;
                        const int64_t lo_c = sp_sub.sub_lo_c >= 0 ? sp_sub.sub_lo_c : 0;
                        if (sp_sub.parent_len_c >= 0 && lo_c + len_p.lo <= sp_sub.parent_len_c)
                            return true;
                        return false;
                    }
                    if (len_p.kind == Prov::Kind::SubSliceLen) {
                        const bool lo_match =
                            (sp_sub.sub_lo_v != 0 && (sp_sub.sub_lo_v == len_p.sub_lo_v ||
                             (sp_sub.sub_lo_slot != 0 && sp_sub.sub_lo_slot == len_p.sub_lo_slot))) ||
                            (sp_sub.sub_lo_c >= 0 && sp_sub.sub_lo_c == len_p.sub_lo_c);
                        if (!lo_match) return false;
                        // hi <= parent_len?
                        if (len_p.sub_hi_c >= 0 && sp_sub.parent_len_c >= 0 &&
                            len_p.sub_hi_c <= sp_sub.parent_len_c)
                            return true;
                        if (sp_sub.parent_len_v != 0 && len_p.sub_hi_v == sp_sub.parent_len_v)
                            return true;
                        if (sp_sub.parent_len_slot != 0 && len_p.sub_hi_slot == sp_sub.parent_len_slot)
                            return true;
                        if (len_p.sub_hi_v != 0 &&
                            check_le_facts(facts, len_p.sub_hi_v, len_p.sub_hi_slot,
                                           sp_sub.parent_len_v, sp_sub.parent_len_slot,
                                           sp_sub.slice_id, sp_sub.parent_len_c))
                            return true;
                        return false;
                    }
                    return false;
                };
                // Single-word store at tmp+8 completing a SubSlicePtr or backing SlicePtr?
                if (prev_word.kind == Prov::Kind::SubSlicePtr && sub_hi_ok(prev_word, p0)) {
                    Prov sp;
                    sp.kind = Prov::Kind::SlicePtr;
                    sp.slice_id = prev_word.slice_id;
                    sp.elem_sz = prev_word.elem_sz;
                    sp.readonly = prev_word.readonly;
                    sp.len_slot = in.meta.frame_off;
                    if (p0.kind == Prov::Kind::ConstInt)
                        sp.len_const = p0.lo;
                    else if (p0.sub_lo_c >= 0 && p0.sub_hi_c >= p0.sub_lo_c)
                        sp.len_const = p0.sub_hi_c - p0.sub_lo_c;
                    st.set_slot(in.meta.frame_off - 8, sp);
                    if (p0.kind == Prov::Kind::ConstInt) {
                        st.set_slot(in.meta.frame_off, p0);
                    } else {
                        Prov sl;
                        sl.kind = Prov::Kind::SliceLen;
                        sl.slice_id = sp.slice_id;
                        st.set_slot(in.meta.frame_off, sl);
                    }
                } else if (prev_word.kind == Prov::Kind::SlicePtr &&
                           ((p0.kind == Prov::Kind::ConstInt && p0.lo >= 0 &&
                             prev_word.len_const >= 0 && p0.lo <= prev_word.len_const) ||
                            (p0.kind == Prov::Kind::SubSliceLen && p0.sub_lo_c == 0 &&
                             ((p0.sub_hi_c >= 0 && prev_word.len_const >= 0 && p0.sub_hi_c <= prev_word.len_const) ||
                              (prev_word.len_vreg != 0 && p0.sub_hi_v == prev_word.len_vreg) ||
                              (prev_word.len_slot != 0 && p0.sub_hi_slot == prev_word.len_slot) ||
                              (p0.sub_hi_v != 0 && check_le_facts(facts, p0.sub_hi_v, p0.sub_hi_slot,
                                                                  prev_word.len_vreg, prev_word.len_slot,
                                                                  prev_word.slice_id, prev_word.len_const)))))) {
                    // `s[..hi]` / `a[..hi]`: same base pointer, shortened length <= parent len.
                    Prov sp = prev_word;
                    sp.len_slot = in.meta.frame_off;
                    if (p0.kind == Prov::Kind::ConstInt)
                        sp.len_const = p0.lo;
                    else if (p0.sub_hi_c >= 0)
                        sp.len_const = p0.sub_hi_c;
                    else
                        sp.len_const = -1;
                    st.set_slot(in.meta.frame_off - 8, sp);
                    if (p0.kind == Prov::Kind::ConstInt) {
                        st.set_slot(in.meta.frame_off, p0);
                    } else {
                        Prov sl;
                        sl.kind = Prov::Kind::SliceLen;
                        sl.slice_id = sp.slice_id;
                        st.set_slot(in.meta.frame_off, sl);
                    }
                } else if (prev_word.kind == Prov::Kind::FrameAddr &&
                           p0.kind == Prov::Kind::ConstInt && p0.lo >= 0 &&
                           prev_word.elem_sz > 0) {
                    // Check backing array slice [prev_word.lo, prev_word.hi + n*esz)
                    uint64_t bytes = 0;
                    int64_t end = 0;
                    if (safe_mul_u64(uint64_t(p0.lo), prev_word.elem_sz, bytes) &&
                        safe_add_i64(prev_word.lo, int64_t(bytes), end) &&
                        prov_frame_range_ok(prev_word.lo, end, frame_size, save_off, save_slot_rules)) {
                        Prov sp;
                        sp.kind = Prov::Kind::SlicePtr;
                        sp.slice_id = 0x80000000u | uint32_t(bi * 256 + ii);
                        sp.elem_sz = prev_word.elem_sz;
                        sp.len_const = p0.lo;
                        sp.len_slot = in.meta.frame_off;
                        sp.has_backing = true;
                        sp.backing_is_frame = true;
                        sp.lo = prev_word.lo;
                        sp.hi = end;
                        st.set_slot(in.meta.frame_off - 8, sp);
                        st.set_slot(in.meta.frame_off, p0);
                    } else {
                        st.set_slot(in.meta.frame_off, p0);
                    }
                } else if (prev_word.kind == Prov::Kind::GlobalAddr &&
                           p0.kind == Prov::Kind::ConstInt && p0.lo >= 0 &&
                           prev_word.elem_sz > 0) {
                    uint64_t bytes = 0;
                    int64_t end = 0;
                    if (safe_mul_u64(uint64_t(p0.lo), prev_word.elem_sz, bytes) &&
                        safe_add_i64(prev_word.lo, int64_t(bytes), end) &&
                        prov_global_range_ok(prev_word.lo, end, global_size)) {
                        Prov sp;
                        sp.kind = Prov::Kind::SlicePtr;
                        sp.slice_id = 0x80000000u | uint32_t(bi * 256 + ii);
                        sp.elem_sz = prev_word.elem_sz;
                        sp.len_const = p0.lo;
                        sp.len_slot = in.meta.frame_off;
                        sp.has_backing = true;
                        sp.backing_is_global = true;
                        sp.lo = prev_word.lo;
                        sp.hi = end;
                        st.set_slot(in.meta.frame_off - 8, sp);
                        st.set_slot(in.meta.frame_off, p0);
                    } else {
                        st.set_slot(in.meta.frame_off, p0);
                    }
                } else if (prev_word.kind == Prov::Kind::SliceElem &&
                           p0.kind == Prov::Kind::ConstInt && p0.lo >= 0 &&
                           prev_word.elem_sz > 0) {
                    // Fixed-array field inside a slice element: [ptr, N]
                    // Safe only if N == array_len (i.e. element byte size >= N * elem_sz,
                    // wait: StoreFrame doesn't carry the element type here, so if
                    // we know prev_word came from a fixed-array field we already
                    // checked its offset; require byte span <= elem_sz when typed).
                    st.set_slot(in.meta.frame_off, p0);
                } else {
                    st.set_slot(in.meta.frame_off, p0);
                }
            }
            return true;
        }
        case ThinOp::StoreAddr: {
            const Prov bp = st.get_vreg(in.src2);
            const uint64_t span = prov_access_span(in, /*is_load=*/false);
            if (verify_ops) {
                if (!check_deref(in, bp, int64_t(in.meta.frame_off), span,
                                 /*is_write=*/true, "StoreAddr"))
                    return false;
            }
            if (bp.kind == Prov::Kind::FrameAddr) {
                int64_t lo = 0, hi = 0;
                if (safe_add_i64(bp.lo, int64_t(in.meta.frame_off), lo) &&
                    safe_add_i64(bp.hi, int64_t(in.meta.frame_off), hi) &&
                    safe_add_i64(hi, int64_t(span), hi)) {
                    st.kill_overlapping_slots(lo, hi);
                    kill_slot_facts(lo, hi);
                }
            }
            return true;
        }
        case ThinOp::CopyBytes: {
            const int64_t len = std::max<int64_t>(in.meta.len, 0);
            if (in.dst != 0) {
                const Prov bp = st.get_vreg(in.dst);
                if (verify_ops && len > 0) {
                    if (!check_deref(in, bp, 0, uint64_t(len),
                                     /*is_write=*/true, "CopyBytes"))
                        return false;
                } else if (verify_ops &&
                           bp.kind != Prov::Kind::FrameAddr &&
                           bp.kind != Prov::Kind::GlobalAddr &&
                           bp.kind != Prov::Kind::SliceElem &&
                           bp.kind != Prov::Kind::StructRetPtr) {
                    return fail("CopyBytes dst pointer has no valid provenance");
                }
                if (bp.kind == Prov::Kind::FrameAddr && len > 0) {
                    int64_t hi = 0;
                    if (safe_add_i64(bp.hi, len, hi)) {
                        st.kill_overlapping_slots(bp.lo, hi);
                        kill_slot_facts(bp.lo, hi);
                    }
                }
            } else if (!(in.meta.base_kind == AbsFixup::GlobalsBase && in.src1 != 0)) {
                const int64_t dst_lo = int64_t(in.meta.frame_off);
                const bool src_is_frame = (in.meta.base_kind != AbsFixup::GlobalsBase);
                std::vector<std::pair<int32_t, Prov>> copied;
                if (src_is_frame && len > 0) {
                    const int64_t src_lo = int64_t(in.meta.field_off);
                    const int64_t src_hi = src_lo + len;
                    const int64_t delta = dst_lo - src_lo;
                    for (const auto& kv : st.slots) {
                        const int64_t so = int64_t(kv.first);
                        if (so >= src_lo && so + 8 <= src_hi) {
                            Prov p = kv.second;
                            if (p.kind == Prov::Kind::SlicePtr && p.len_slot != 0 &&
                                int64_t(p.len_slot) >= src_lo && int64_t(p.len_slot) + 8 <= src_hi) {
                                p.len_slot = int32_t(int64_t(p.len_slot) + delta);
                            }
                            copied.push_back({int32_t(so + delta), p});
                        }
                    }
                }
                st.kill_overlapping_slots(dst_lo, dst_lo + len);
                kill_slot_facts(dst_lo, dst_lo + len);
                for (const auto& cp : copied) st.set_slot(cp.first, cp.second);
            }
            return true;
        }
        case ThinOp::LoadGlobal: {
            const bool pair = in.meta.type && (in.meta.type->is_slice || in.meta.type->is_lambda);
            apply_dst_home_kill(in.meta.frame_off, pair ? 16 : 8);
            kill_vreg_facts(in.dst);
            if (pair) kill_vreg_facts(in.dst + 1);
            if (in.meta.type && in.meta.type->is_slice && in.dst != 0) {
                Prov sp;
                sp.kind = Prov::Kind::SlicePtr;
                sp.elem_sz = prov_type_bytes(in.meta.type->elem.get(), sl_sizes);
                sp.slice_id = instr_slice_ids[bi][ii];
                sp.len_vreg = in.dst + 1;
                if (in.meta.frame_off != 0) sp.len_slot = in.meta.frame_off + 8;
                st.set_vreg(in.dst, sp);
                Prov sl;
                sl.kind = Prov::Kind::SliceLen;
                sl.slice_id = sp.slice_id;
                st.set_vreg(in.dst + 1, sl);
                if (in.dst + 1 < syms.size()) syms[in.dst + 1].slice_id = sp.slice_id;
                if (in.meta.frame_off != 0) {
                    st.set_slot(in.meta.frame_off, sp);
                    st.set_slot(in.meta.frame_off + 8, sl);
                }
            } else {
                st.set_vreg(in.dst, Prov::top());
            }
            return true;
        }
        case ThinOp::FieldAddr: {
            int64_t addr = 0;
            if (!safe_add_i64(int64_t(in.meta.frame_off), int64_t(in.meta.field_off), addr))
                return fail("FieldAddr offset overflow");
            if (verify_ops) {
                if (!prov_frame_range_ok(addr, addr + 1, frame_size, save_off, save_slot_rules))
                    return fail("FieldAddr target offset " + std::to_string(addr) +
                                " outside frame [-" + std::to_string(frame_size) +
                                ", 0) or overlaps saved register slot (RV10)");
            }
            apply_dst_home_kill(in.meta.frame_off, 8);
            kill_vreg_facts(in.dst);
            Prov fp = Prov::frame_addr(addr, addr, 0);
            st.set_vreg(in.dst, fp);
            if (in.meta.frame_off != 0) st.set_slot(in.meta.frame_off, fp);
            return true;
        }
        case ThinOp::MakeSlice: {
            if (in.meta.len < 0)
                return fail("MakeSlice negative length");
            const uint64_t esz = (in.meta.type && in.meta.type->elem)
                                     ? prov_type_bytes(in.meta.type->elem.get(), sl_sizes)
                                     : 1;
            const uint64_t effective_esz = esz > 0 ? esz : 1;
            uint64_t bytes = 0;
            if (!safe_mul_u64(uint64_t(in.meta.len), effective_esz, bytes))
                return fail("MakeSlice byte size overflow");
            Prov sp;
            sp.kind = Prov::Kind::SlicePtr;
            sp.slice_id = instr_slice_ids[bi][ii];
            sp.elem_sz = esz;
            sp.len_const = in.meta.len;
            sp.len_vreg = in.dst + 1;
            sp.has_backing = true;
            if (in.meta.base_kind == AbsFixup::GlobalsBase) {
                sp.backing_is_global = true;
                sp.lo = int64_t(in.meta.addend);
                int64_t end = 0;
                if (!safe_add_i64(sp.lo, int64_t(bytes), end))
                    return fail("MakeSlice global range overflow");
                sp.hi = end;
                if (verify_ops && bytes > 0 && !prov_global_range_ok(sp.lo, sp.hi, global_size))
                    return fail("MakeSlice global range outside globals block");
            } else {
                sp.backing_is_frame = true;
                sp.lo = int64_t(in.meta.frame_off);
                int64_t end = 0;
                if (!safe_add_i64(sp.lo, int64_t(bytes), end))
                    return fail("MakeSlice frame range overflow");
                sp.hi = end;
                if (verify_ops) {
                    if (bytes > 0) {
                        if (!prov_frame_range_ok(sp.lo, sp.hi, frame_size, save_off, save_slot_rules))
                            return fail("MakeSlice frame range [" + std::to_string(sp.lo) +
                                        ", " + std::to_string(sp.hi) + ") outside frame [-" +
                                        std::to_string(frame_size) + ", 0) or overlaps saved register slot");
                    } else if (sp.lo < -int64_t(frame_size) || sp.lo > 0) {
                        return fail("MakeSlice empty frame base outside frame");
                    }
                }
            }
            kill_vreg_facts(in.dst);
            kill_vreg_facts(in.dst + 1);
            st.set_vreg(in.dst, sp);
            st.set_vreg(in.dst + 1, Prov::constant(in.meta.len));
            return true;
        }
        case ThinOp::BoundsCheck: {
            if (in.src1 == 0) return true;
            BoundTerm lhs;
            lhs.vreg = in.src1;
            if (in.src1 < syms.size()) {
                lhs.slot = syms[in.src1].slot;
                lhs.slice_id = syms[in.src1].slice_id;
            }
            BoundTerm rhs;
            if (in.src2 != 0) {
                rhs.vreg = in.src2;
                if (in.src2 < syms.size()) {
                    rhs.slot = syms[in.src2].slot;
                    rhs.slice_id = syms[in.src2].slice_id;
                }
                Prov rp = st.get_vreg(in.src2);
                if (rp.kind == Prov::Kind::ConstInt && rp.lo >= 0) {
                    rhs.is_const = true;
                    rhs.imm = rp.lo;
                }
                // Sub-slice / range check compares against `lim + 1` (NOTE:
                // meta.range_check is not serialized in ir_blob, so recognize
                // the structural `Add(lim, 1)` shape directly!).
                // Mathematically, `lhs <u lim + 1` implies `lhs <=u lim`
                // whenever execution continues past the BoundsCheck (and if
                // `lim == UINT64_MAX`, `lim + 1 == 0` traps every `lhs`).
                if (in.src2 < syms.size() && syms[in.src2].is_plus1) {
                    // Record that lhs <=u lim (inclusive=true so IndexAddr
                    // never mistakes `lhs <=u len` for `lhs <u len`!).
                    BoundTerm er = rhs;
                    er.vreg = syms[in.src2].plus1_src;
                    er.slot = syms[in.src2].plus1_slot;
                    er.slice_id = (er.vreg < syms.size()) ? syms[er.vreg].slice_id : 0;
                    facts.push_back({lhs, er, /*inclusive=*/true});
                    return true;
                }
            } else {
                rhs.is_const = true;
                rhs.imm = in.imm.i;
            }
            facts.push_back({lhs, rhs});
            return true;
        }
        case ThinOp::IndexAddr: {
            // Determine base provenance.
            Prov bp;
            if (in.src1 != 0) {
                bp = st.get_vreg(in.src1);
            } else if (in.meta.base_kind == AbsFixup::GlobalsBase) {
                bp = Prov::global_addr(int64_t(in.meta.addend), int64_t(in.meta.addend), 0);
            } else {
                bp = Prov::frame_addr(int64_t(in.meta.frame_off), int64_t(in.meta.frame_off), 0);
            }
            if (verify_ops) {
                if (bp.kind != Prov::Kind::SlicePtr &&
                    bp.kind != Prov::Kind::FrameAddr &&
                    bp.kind != Prov::Kind::GlobalAddr &&
                    bp.kind != Prov::Kind::SliceElem) {
                    return fail("IndexAddr base has no valid provenance");
                }
            }

            const uint64_t stride = in.meta.width > 0 ? uint64_t(in.meta.width) : 0;
            const uint64_t ty_bytes = in.meta.type ? prov_type_bytes(in.meta.type, sl_sizes) : 0;
            const uint64_t elem_sz = ty_bytes > 0 ? ty_bytes : (stride > 0 ? stride : 1);

            // Check index bounds (static constant OR dominating BoundsCheck / Branch).
            bool idx_is_const = false;
            int64_t idx_c = 0;
            if (in.src2 == 0) {
                idx_is_const = true;
                idx_c = in.imm.i;
            } else {
                Prov ip = st.get_vreg(in.src2);
                if (ip.kind == Prov::Kind::ConstInt) {
                    idx_is_const = true;
                    idx_c = ip.lo;
                }
            }
            const int32_t idx_slot = (in.src2 != 0 && in.src2 < syms.size()) ? syms[in.src2].slot : 0;

            Prov res = Prov::top();
            if (idx_is_const) {
                if (verify_ops && idx_c < 0)
                    return fail("IndexAddr negative constant index");
                uint64_t disp = 0;
                if (verify_ops && !safe_mul_u64(uint64_t(idx_c), stride, disp))
                    return fail("IndexAddr offset overflow");
                if (bp.kind == Prov::Kind::FrameAddr) {
                    int64_t lo = 0, hi = 0, end = 0;
                    if (!safe_add_i64(bp.lo, int64_t(disp), lo) ||
                        !safe_add_i64(bp.hi, int64_t(disp), hi) ||
                        !safe_add_i64(hi, int64_t(elem_sz), end)) {
                        if (verify_ops) return fail("IndexAddr frame offset overflow");
                    } else if (verify_ops && !prov_frame_range_ok(lo, end, frame_size, save_off, save_slot_rules)) {
                        return fail("IndexAddr constant frame index [" + std::to_string(lo) +
                                    ", " + std::to_string(end) + ") outside frame [-" +
                                    std::to_string(frame_size) + ", 0) or overlaps saved register slot");
                    } else {
                        res = Prov::frame_addr(lo, hi, elem_sz);
                    }
                } else if (bp.kind == Prov::Kind::GlobalAddr) {
                    int64_t lo = 0, hi = 0, end = 0;
                    if (!safe_add_i64(bp.lo, int64_t(disp), lo) ||
                        !safe_add_i64(bp.hi, int64_t(disp), hi) ||
                        !safe_add_i64(hi, int64_t(elem_sz), end)) {
                        if (verify_ops) return fail("IndexAddr global offset overflow");
                    } else if (verify_ops && !prov_global_range_ok(lo, end, global_size)) {
                        return fail("IndexAddr constant global index outside globals block");
                    } else {
                        res = Prov::global_addr(lo, hi, elem_sz);
                    }
                } else if (bp.kind == Prov::Kind::SlicePtr) {
                    if (verify_ops) {
                        if (bp.elem_sz > 0 && stride > bp.elem_sz)
                            return fail("IndexAddr stride exceeds slice element size");
                        int64_t dummy_lim = -1;
                        const bool const_in_slice = bp.len_const >= 0 && idx_c < bp.len_const;
                        if (!const_in_slice &&
                            !check_bound_facts(facts, in.src2, idx_slot, syms, st,
                                               /*need_slice_match=*/true, bp, dummy_lim)) {
                            return fail("IndexAddr on slice lacks dominating BoundsCheck");
                        }
                    }
                    res.kind = Prov::Kind::SliceElem;
                    res.elem_sz = elem_sz;
                    res.readonly = bp.readonly;
                } else if (bp.kind == Prov::Kind::SliceElem) {
                    int64_t end_i64 = 0;
                    if (verify_ops &&
                        (bp.elem_sz == 0 || !safe_add_i64(int64_t(disp), int64_t(elem_sz), end_i64) ||
                         end_i64 < 0 || uint64_t(end_i64) > bp.elem_sz)) {
                        return fail("IndexAddr nested index exceeds slice element size");
                    }
                    res.kind = Prov::Kind::SliceElem;
                    res.elem_sz = elem_sz;
                    res.readonly = bp.readonly;
                }
            } else {
                // Dynamic index: MUST be dominated by a matching BoundsCheck (or bounds Branch).
                int64_t const_lim = -1;
                if (bp.kind == Prov::Kind::FrameAddr || bp.kind == Prov::Kind::GlobalAddr ||
                    bp.kind == Prov::Kind::SliceElem) {
                    const bool ok = check_bound_facts(facts, in.src2, idx_slot, syms, st,
                                                      /*need_slice_match=*/false, bp, const_lim);
                    if (verify_ops && (!ok || const_lim < 0))
                        return fail("IndexAddr dynamic index on " +
                                    std::string(bp.kind == Prov::Kind::FrameAddr ? "frame" :
                                                bp.kind == Prov::Kind::GlobalAddr ? "global" : "slice-element") +
                                    " array lacks dominating constant BoundsCheck");
                    if (const_lim == 0) {
                        // Dead path (0 <=u idx < 0 is impossible).
                        res = (bp.kind == Prov::Kind::FrameAddr) ? Prov::frame_addr(bp.lo, bp.hi, elem_sz)
                            : (bp.kind == Prov::Kind::GlobalAddr) ? Prov::global_addr(bp.lo, bp.hi, elem_sz)
                            : bp;
                    } else if (const_lim > 0) {
                        uint64_t max_disp = 0;
                        if (!safe_mul_u64(uint64_t(const_lim - 1), stride, max_disp)) {
                            if (verify_ops) return fail("IndexAddr scaled bound overflow");
                        } else if (bp.kind == Prov::Kind::FrameAddr) {
                            int64_t hi = 0, end = 0;
                            if (!safe_add_i64(bp.hi, int64_t(max_disp), hi) ||
                                !safe_add_i64(hi, int64_t(elem_sz), end)) {
                                if (verify_ops) return fail("IndexAddr frame bound overflow");
                            } else if (verify_ops && !prov_frame_range_ok(bp.lo, end, frame_size, save_off, save_slot_rules)) {
                                return fail("IndexAddr bounded frame range [" + std::to_string(bp.lo) +
                                            ", " + std::to_string(end) + ") outside frame [-" +
                                            std::to_string(frame_size) + ", 0) or overlaps saved register slot");
                            } else {
                                res = Prov::frame_addr(bp.lo, hi, elem_sz);
                            }
                        } else if (bp.kind == Prov::Kind::GlobalAddr) {
                            int64_t hi = 0, end = 0;
                            if (!safe_add_i64(bp.hi, int64_t(max_disp), hi) ||
                                !safe_add_i64(hi, int64_t(elem_sz), end)) {
                                if (verify_ops) return fail("IndexAddr global bound overflow");
                            } else if (verify_ops && !prov_global_range_ok(bp.lo, end, global_size)) {
                                return fail("IndexAddr bounded global range outside globals block");
                            } else {
                                res = Prov::global_addr(bp.lo, hi, elem_sz);
                            }
                        } else {
                            // SliceElem nested dynamic index
                            int64_t end_i64 = 0;
                            if (verify_ops && (bp.elem_sz == 0 || !safe_add_i64(int64_t(max_disp), int64_t(elem_sz), end_i64) ||
                                               end_i64 < 0 || uint64_t(end_i64) > bp.elem_sz))
                                return fail("IndexAddr bounded nested index exceeds slice element size");
                            res.kind = Prov::Kind::SliceElem;
                            res.elem_sz = elem_sz;
                            res.readonly = bp.readonly;
                        }
                    }
                } else if (bp.kind == Prov::Kind::SlicePtr) {
                    const bool ok = check_bound_facts(facts, in.src2, idx_slot, syms, st,
                                                      /*need_slice_match=*/true, bp, const_lim);
                    if (verify_ops) {
                        if (bp.elem_sz > 0 && stride > bp.elem_sz)
                            return fail("IndexAddr stride exceeds slice element size");
                        if (!ok)
                            return fail("IndexAddr on slice lacks dominating BoundsCheck");
                    }
                    res.kind = Prov::Kind::SliceElem;
                    res.elem_sz = elem_sz;
                    res.readonly = bp.readonly;
                }
            }
            kill_vreg_facts(in.dst);
            st.set_vreg(in.dst, res);
            return true;
        }
        case ThinOp::Add: {
            Prov p1 = st.get_vreg(in.src1);
            int64_t c2 = 0;
            bool has_c2 = false;
            if (in.src2 == 0) { has_c2 = true; c2 = in.imm.i; }
            else {
                Prov p2 = st.get_vreg(in.src2);
                if (p2.kind == Prov::Kind::ConstInt) { has_c2 = true; c2 = p2.lo; }
            }
            SymInfo new_sym;
            if (has_c2 && c2 == 1 && in.src1 != 0) {
                new_sym.is_plus1 = true;
                new_sym.plus1_src = in.src1;
                if (in.src1 < syms.size()) new_sym.plus1_slot = syms[in.src1].slot;
            }
            Prov res = Prov::top();
            if (p1.kind == Prov::Kind::ConstInt && has_c2) {
                int64_t sum = 0;
                if (safe_add_i64(p1.lo, c2, sum)) res = Prov::constant(sum);
            } else if (p1.kind == Prov::Kind::FrameAddr && has_c2) {
                int64_t lo = 0, hi = 0;
                if (safe_add_i64(p1.lo, c2, lo) && safe_add_i64(p1.hi, c2, hi))
                    res = Prov::frame_addr(lo, hi, 0);
            } else if (p1.kind == Prov::Kind::GlobalAddr && has_c2) {
                int64_t lo = 0, hi = 0;
                if (safe_add_i64(p1.lo, c2, lo) && safe_add_i64(p1.hi, c2, hi))
                    res = Prov::global_addr(lo, hi, 0);
            } else if (p1.kind == Prov::Kind::SlicePtr) {
                if (has_c2 && c2 == 0) {
                    // Preserve as SubSlicePtr(lo=0) so `s[..hi]` and `a[..hi]`
                    // can shorten tmp+8 with `nl = Sub(hi, 0)` or `hi` directly,
                    // while keeping `SlicePtr` usable if never shortened.
                    res = p1;
                } else {
                    // Check for sub-slice pattern: np = Add(base_ptr, lo * esz)
                    uint32_t lo_v = in.src2;
                    uint64_t scale = 1;
                    if (in.src2 != 0 && in.src2 < syms.size() && syms[in.src2].scale_src != 0) {
                        lo_v = syms[in.src2].scale_src;
                        scale = syms[in.src2].scale_factor;
                    }
                    const int32_t lo_slot = (lo_v != 0 && lo_v < syms.size()) ? syms[lo_v].slot : 0;
                    const bool scale_ok = (p1.elem_sz == 0) ? (scale == 1) : (scale == p1.elem_sz);
                    if (scale_ok && has_c2 && p1.len_const >= 0 && p1.elem_sz > 0 && c2 >= 0 &&
                        uint64_t(c2) % p1.elem_sz == 0 &&
                        int64_t(uint64_t(c2) / p1.elem_sz) <= p1.len_const) {
                        res.kind = Prov::Kind::SubSlicePtr;
                        res.slice_id = p1.slice_id;
                        res.elem_sz = p1.elem_sz;
                        res.readonly = p1.readonly;
                        res.sub_lo_c = int64_t(uint64_t(c2) / p1.elem_sz);
                        res.parent_len_c = p1.len_const;
                        res.parent_len_v = p1.len_vreg;
                        res.parent_len_slot = p1.len_slot;
                    } else if (scale_ok && has_c2 && p1.elem_sz > 0 && c2 >= 0 &&
                               uint64_t(c2) % p1.elem_sz == 0 &&
                               lo_v != 0 &&
                               check_le_facts(facts, lo_v, lo_slot, p1.len_vreg, p1.len_slot,
                                              p1.slice_id, p1.len_const)) {
                        res.kind = Prov::Kind::SubSlicePtr;
                        res.slice_id = p1.slice_id;
                        res.elem_sz = p1.elem_sz;
                        res.readonly = p1.readonly;
                        res.sub_lo_c = int64_t(uint64_t(c2) / p1.elem_sz);
                        res.parent_len_c = p1.len_const;
                        res.parent_len_v = p1.len_vreg;
                        res.parent_len_slot = p1.len_slot;
                    } else if (scale_ok && has_c2 && p1.elem_sz > 0 && c2 >= 0 &&
                               uint64_t(c2) % p1.elem_sz == 0 &&
                               in.src2 != 0 &&
                               check_le_facts(facts, in.src2, 0, p1.len_vreg, p1.len_slot,
                                              p1.slice_id, p1.len_const)) {
                        res.kind = Prov::Kind::SubSlicePtr;
                        res.slice_id = p1.slice_id;
                        res.elem_sz = p1.elem_sz;
                        res.readonly = p1.readonly;
                        res.sub_lo_c = int64_t(uint64_t(c2) / p1.elem_sz);
                        res.parent_len_c = p1.len_const;
                        res.parent_len_v = p1.len_vreg;
                        res.parent_len_slot = p1.len_slot;
                    } else if (scale_ok && lo_v != 0 &&
                               check_le_facts(facts, lo_v, lo_slot, p1.len_vreg, p1.len_slot,
                                              p1.slice_id, p1.len_const)) {
                        res.kind = Prov::Kind::SubSlicePtr;
                        res.slice_id = p1.slice_id;
                        res.elem_sz = p1.elem_sz;
                        res.readonly = p1.readonly;
                        res.sub_lo_v = lo_v;
                        res.sub_lo_slot = lo_slot;
                        res.parent_len_c = p1.len_const;
                        res.parent_len_v = p1.len_vreg;
                        res.parent_len_slot = p1.len_slot;
                    }
                }
            } else if (p1.kind == Prov::Kind::SliceElem && has_c2 && c2 == 0) {
                res = p1;
            }
            apply_dst_home_kill(in.meta.frame_off, 8);
            kill_vreg_facts(in.dst);
            st.set_vreg(in.dst, res);
            if (in.dst < syms.size()) syms[in.dst] = new_sym;
            return true;
        }
        case ThinOp::Sub: {
            Prov p1 = st.get_vreg(in.src1);
            int64_t c2 = 0;
            bool has_c2 = false;
            if (in.src2 == 0) { has_c2 = true; c2 = in.imm.i; }
            else {
                Prov p2 = st.get_vreg(in.src2);
                if (p2.kind == Prov::Kind::ConstInt) { has_c2 = true; c2 = p2.lo; }
            }
            Prov res = Prov::top();
            if (p1.kind == Prov::Kind::ConstInt && has_c2) {
                int64_t diff = 0;
                if (safe_sub_i64(p1.lo, c2, diff)) res = Prov::constant(diff);
            } else if (p1.kind == Prov::Kind::FrameAddr && has_c2) {
                int64_t lo = 0, hi = 0;
                if (safe_sub_i64(p1.lo, c2, lo) && safe_sub_i64(p1.hi, c2, hi))
                    res = Prov::frame_addr(lo, hi, 0);
            } else if (p1.kind == Prov::Kind::GlobalAddr && has_c2) {
                int64_t lo = 0, hi = 0;
                if (safe_sub_i64(p1.lo, c2, lo) && safe_sub_i64(p1.hi, c2, hi))
                    res = Prov::global_addr(lo, hi, 0);
            } else if (in.src1 != 0 && in.src2 != 0) {
                // SubSliceLen: nl = hi - lo where lo <= hi
                const int32_t lo_s = in.src2 < syms.size() ? syms[in.src2].slot : 0;
                const int32_t hi_s = in.src1 < syms.size() ? syms[in.src1].slot : 0;
                const Prov p2 = st.get_vreg(in.src2);
                const bool lo_is_zero = (p2.kind == Prov::Kind::ConstInt && p2.lo == 0);
                const int64_t hi_c = (p1.kind == Prov::Kind::ConstInt && p1.lo >= 0) ? p1.lo : -1;
                const uint32_t hi_slice_id = (in.src1 < syms.size()) ? syms[in.src1].slice_id : 0;
                // Also handle `s[4..]` where lo is a constant checked via `BoundsCheck(lo, lp1)`.
                uint32_t lo_check_v = in.src2;
                int32_t lo_check_s = lo_s;
                const bool le_ok = lo_is_zero ||
                                   check_le_facts(facts, lo_check_v, lo_check_s,
                                                  in.src1, hi_s, hi_slice_id, hi_c);
                if (le_ok) {
                    res.kind = Prov::Kind::SubSliceLen;
                    res.sub_lo_v = in.src2;
                    res.sub_lo_slot = lo_s;
                    res.sub_lo_c = (p2.kind == Prov::Kind::ConstInt) ? p2.lo : -1;
                    res.sub_hi_v = in.src1;
                    res.sub_hi_slot = hi_s;
                    res.sub_hi_c = hi_c;
                }
            }
            apply_dst_home_kill(in.meta.frame_off, 8);
            kill_vreg_facts(in.dst);
            st.set_vreg(in.dst, res);
            return true;
        }
        case ThinOp::Mul: {
            Prov p1 = st.get_vreg(in.src1);
            Prov p2 = in.src2 != 0 ? st.get_vreg(in.src2) : Prov::constant(in.imm.i);
            SymInfo new_sym;
            if (p2.kind == Prov::Kind::ConstInt && p2.lo > 0 && in.src1 != 0) {
                new_sym.scale_src = in.src1;
                new_sym.scale_factor = uint64_t(p2.lo);
            } else if (p1.kind == Prov::Kind::ConstInt && p1.lo > 0 && in.src2 != 0) {
                new_sym.scale_src = in.src2;
                new_sym.scale_factor = uint64_t(p1.lo);
            }
            Prov res = Prov::top();
            if (p1.kind == Prov::Kind::ConstInt && p2.kind == Prov::Kind::ConstInt) {
                int64_t prod = 0;
                if (!__builtin_mul_overflow(p1.lo, p2.lo, &prod)) res = Prov::constant(prod);
            }
            apply_dst_home_kill(in.meta.frame_off, 8);
            kill_vreg_facts(in.dst);
            st.set_vreg(in.dst, res);
            if (in.dst < syms.size()) syms[in.dst] = new_sym;
            return true;
        }
        case ThinOp::StructLitInit:
        case ThinOp::ArrayLitInit: {
            int64_t addr = int64_t(in.meta.frame_off) + int64_t(in.meta.field_off);
            const bool is_slice_fld = in.meta.type && in.meta.type->is_slice;
            const uint64_t span = (in.meta.type && (in.meta.type->is_slice || in.meta.type->is_lambda)) ? 16 : 8;
            Prov p0 = st.get_vreg(in.src1);
            Prov p1 = is_slice_fld ? st.get_vreg(in.src1 + 1) : Prov::bottom();
            st.kill_overlapping_slots(addr, addr + int64_t(span));
            kill_slot_facts(addr, addr + int64_t(span));
            if (is_slice_fld && p0.kind == Prov::Kind::SlicePtr) {
                p0.len_slot = int32_t(addr + 8);
                st.set_slot(int32_t(addr), p0);
                if (p1.kind == Prov::Kind::ConstInt)
                    st.set_slot(int32_t(addr + 8), p1);
                else {
                    Prov sl;
                    sl.kind = Prov::Kind::SliceLen;
                    sl.slice_id = p0.slice_id;
                    st.set_slot(int32_t(addr + 8), sl);
                }
            }
            return true;
        }
        case ThinOp::CallNative:
        case ThinOp::CallScript:
        case ThinOp::CallIndirect:
        case ThinOp::CallCrossModule: {
            // Struct-return hidden destination slot is overwritten.
            if (!in.arg_frame_offs.empty() && in.arg_frame_offs[0] != -1 &&
                (in.args.empty() || in.args[0] == 0) && in.ret_type != nullptr) {
                uint64_t sz = prov_type_bytes(in.ret_type, sl_sizes);
                if (sz == 0) sz = 8;
                int64_t afo = int64_t(in.arg_frame_offs[0]);
                st.kill_overlapping_slots(afo, afo + int64_t(sz));
                kill_slot_facts(afo, afo + int64_t(sz));
                seed_aggregate_slices(st, int32_t(afo), in.ret_type, 0);
            }
            const bool pair = in.ret_type && (in.ret_type->is_slice || in.ret_type->is_lambda);
            apply_dst_home_kill(in.meta.frame_off, pair ? 16 : 8);
            kill_vreg_facts(in.dst);
            if (pair) kill_vreg_facts(in.dst + 1);
            if (in.dst != 0 && in.ret_type && in.ret_type->is_slice) {
                Prov sp;
                sp.kind = Prov::Kind::SlicePtr;
                sp.elem_sz = prov_type_bytes(in.ret_type->elem.get(), sl_sizes);
                sp.slice_id = instr_slice_ids[bi][ii];
                sp.len_vreg = in.dst + 1;
                if (in.meta.frame_off != 0) sp.len_slot = in.meta.frame_off + 8;
                st.set_vreg(in.dst, sp);
                Prov sl;
                sl.kind = Prov::Kind::SliceLen;
                sl.slice_id = sp.slice_id;
                st.set_vreg(in.dst + 1, sl);
                if (in.dst + 1 < syms.size()) syms[in.dst + 1].slice_id = sp.slice_id;
                if (in.meta.frame_off != 0) {
                    st.set_slot(in.meta.frame_off, sp);
                    st.set_slot(in.meta.frame_off + 8, sl);
                }
            } else if (in.dst != 0) {
                st.set_vreg(in.dst, Prov::top());
            }
            return true;
        }
        case ThinOp::StoreGlobal:
        case ThinOp::DivOverflowCheck:
        case ThinOp::DepthCheck:
        case ThinOp::BudgetCheck:
        case ThinOp::CallTargetGuard:
        case ThinOp::TryCatch:
        case ThinOp::CatchCleanup:
        case ThinOp::Throw:
        case ThinOp::GcDerefCheck:
        case ThinOp::IntOverflowCheck:
            return true;
        case ThinOp::CatchEntry:
            apply_dst_home_kill(in.meta.frame_off, 8);
            if (in.meta.field_off != 0) apply_dst_home_kill(in.meta.field_off, 8);
            if (in.meta.data_temp_off != 0)
                apply_dst_home_kill(in.meta.data_temp_off, 8 + context_t::MAX_THROWN_PAYLOAD_BYTES);
            return true;
        default: {
            // All other ops (arithmetic, float, cmp, cast, etc.) produce Top (non-pointer).
            apply_dst_home_kill(in.meta.frame_off, 8);
            kill_vreg_facts(in.dst);
            if (in.dst != 0) st.set_vreg(in.dst, Prov::top());
            return true;
        }
        }
    };

    // Pass 1: Fixed-point forward dataflow for VReg + slot provenance.
    std::vector<ProvState> in_states(nblocks), out_states(nblocks);
    std::vector<uint8_t> has_in(nblocks, 0);
    std::vector<std::vector<uint8_t>> vreg_widen(nblocks, std::vector<uint8_t>(max_vreg, 0));
    std::vector<std::map<int32_t, uint8_t>> slot_widen(nblocks);

    in_states[0] = entry;
    has_in[0] = 1;
    std::deque<size_t> work;
    std::vector<uint8_t> in_work(nblocks, 0);
    work.push_back(0);
    in_work[0] = 1;

    size_t work_iters = 0;
    constexpr size_t kMaxProvWorkIters = 50000;
    while (!work.empty()) {
        if (++work_iters > kMaxProvWorkIters)
            return fail("dataflow iteration limit exceeded");
        size_t bi = work.front();
        work.pop_front();
        in_work[bi] = 0;

        ProvState st = in_states[bi];
        if (st.slots.size() > 4096)
            return fail("slot provenance map exceeds verifier limit");
        std::vector<SymInfo> syms(max_vreg);
        std::vector<BoundFact> facts;
        for (size_t ii = 0; ii < thf.blocks[bi].instrs.size(); ++ii) {
            if (!transfer_instr(bi, ii, thf.blocks[bi].instrs[ii], st, syms, facts, /*verify_ops=*/false))
                return false;
        }
        out_states[bi] = std::move(st);

        for (size_t si : succs[bi]) {
            if (!has_in[si]) {
                in_states[si] = out_states[bi];
                has_in[si] = 1;
                if (!in_work[si]) { work.push_back(si); in_work[si] = 1; }
            } else {
                if (in_states[si].join_from(out_states[bi], vreg_widen[si], slot_widen[si])) {
                    if (!in_work[si]) { work.push_back(si); in_work[si] = 1; }
                }
            }
        }
    }

    // Pass 2: Dominator-tree preorder walk collecting dominating BoundsCheck
    // and conditional Branch edge facts, verifying EVERY instruction.
    // For each block `bi`, compute `branch_fact[bi]` if `bi` has a single
    // reachable predecessor whose Branch proves `idx <u limit` on the edge into `bi`.
    std::vector<std::vector<BoundFact>> edge_facts(nblocks);
    for (size_t bi = 0; bi < nblocks; ++bi) {
        if (!dom.reachable[bi]) continue;
        const ThinBlock& blk = thf.blocks[bi];
        if (blk.term.kind != TermKind::Branch || blk.term.cond == 0) continue;
        // Find the last def of `cond` in `bi`.
        const ThinInstr* cmp = nullptr;
        size_t cmp_ii = 0;
        for (size_t ii = blk.instrs.size(); ii-- > 0;) {
            if (blk.instrs[ii].dst == blk.term.cond) {
                if (blk.instrs[ii].op == ThinOp::Cmp) { cmp = &blk.instrs[ii]; cmp_ii = ii; }
                break;
            }
        }
        if (!cmp || cmp->src1 == 0) continue;
        // Recompute local syms/consts in `bi` up to `cmp_ii`.
        ProvState st = in_states[bi];
        std::vector<SymInfo> syms(max_vreg);
        std::vector<BoundFact> tmp_facts;
        for (size_t ii = 0; ii < cmp_ii; ++ii)
            transfer_instr(bi, ii, blk.instrs[ii], st, syms, tmp_facts, false);

        // Extract `lhs <u rhs` (true edge for Lt=2, false edge for Ge=5).
        bool is_true_edge = false;
        if (cmp->meta.cmp == 2) is_true_edge = true;       // Lt
        else if (cmp->meta.cmp == 5) is_true_edge = false; // Ge
        else continue;

        const bool is_uns = cmp->meta.is_unsigned != 0;
        const int32_t lhs_slot = cmp->src1 < syms.size() ? syms[cmp->src1].slot : 0;
        if (!is_uns && (lhs_slot == 0 || !nonneg_slots.count(lhs_slot)))
            continue;

        // Check that `lhs` (and `rhs` if slot) weren't overwritten after `cmp_ii`.
        int32_t rhs_slot = (cmp->src2 != 0 && cmp->src2 < syms.size()) ? syms[cmp->src2].slot : 0;
        bool clobbered = false;
        for (size_t ii = cmp_ii + 1; ii < blk.instrs.size(); ++ii) {
            const ThinInstr& x = blk.instrs[ii];
            if (x.op == ThinOp::StoreFrame && x.src2 == 0) {
                if (lhs_slot != 0 && x.meta.frame_off == lhs_slot) clobbered = true;
                if (rhs_slot != 0 && x.meta.frame_off == rhs_slot) clobbered = true;
            }
        }
        if (clobbered) continue;

        BoundTerm lhs;
        lhs.vreg = cmp->src1;
        lhs.slot = lhs_slot;
        if (cmp->src1 < syms.size()) lhs.slice_id = syms[cmp->src1].slice_id;
        BoundTerm rhs;
        if (cmp->src2 != 0) {
            rhs.vreg = cmp->src2;
            rhs.slot = rhs_slot;
            if (cmp->src2 < syms.size()) rhs.slice_id = syms[cmp->src2].slice_id;
            Prov rp = st.get_vreg(cmp->src2);
            if (rp.kind == Prov::Kind::ConstInt && rp.lo >= 0) {
                rhs.is_const = true;
                rhs.imm = rp.lo;
            }
        } else {
            rhs.is_const = true;
            rhs.imm = cmp->imm.i;
        }
        size_t target_bi = id_to_idx[is_true_edge ? blk.term.target : blk.term.false_target];
        // Edge fact applies cleanly when target_bi has `bi` as its sole reachable predecessor.
        size_t rpreds = 0;
        for (size_t p : preds[target_bi]) if (dom.reachable[p]) ++rpreds;
        if (rpreds == 1) {
            edge_facts[target_bi].push_back({lhs, rhs});
        }
    }

    // Iterative DFS over dominator tree so inherited BoundsFacts flow strictly
    // along dominance edges (never from a non-dominating sibling branch!).
    // Each block stores its own post-transfer fact list so a mutation in one
    // child subtree never erases a dominating fact needed by a sibling.
    struct VerifyFrame {
        size_t bi;
        size_t ci;
        std::vector<BoundFact> out_facts;
    };
    std::vector<VerifyFrame> vstack;
    auto enter_dom_block = [&](size_t bi, const std::vector<BoundFact>& parent_facts) -> bool {
        std::vector<BoundFact> facts = parent_facts;
        for (const auto& ef : edge_facts[bi]) facts.push_back(ef);
        // At a multi-predecessor join point, drop slot aliases on inherited
        // facts (a non-dominating predecessor may have written the slot), but
        // KEEP the VReg-level fact itself (dominance guarantees the VReg was
        // checked on every path reaching this block!).
        size_t rpreds = 0;
        for (size_t p : preds[bi]) if (dom.reachable[p]) ++rpreds;
        if (rpreds > 1) {
            for (auto it = facts.begin(); it != facts.end(); ) {
                it->lhs.slot = 0;
                it->rhs.slot = 0;
                if (it->lhs.vreg == 0 && !it->lhs.is_const) {
                    it = facts.erase(it);
                } else if (it->rhs.vreg == 0 && !it->rhs.is_const && it->rhs.slice_id == 0) {
                    it = facts.erase(it);
                } else {
                    ++it;
                }
            }
        }
        ProvState st = in_states[bi];
        std::vector<SymInfo> syms(max_vreg);
        for (size_t ii = 0; ii < thf.blocks[bi].instrs.size(); ++ii) {
            if (!transfer_instr(bi, ii, thf.blocks[bi].instrs[ii], st, syms, facts, /*verify_ops=*/true))
                return false;
        }
        vstack.push_back({bi, 0, std::move(facts)});
        return true;
    };

    std::vector<BoundFact> empty_facts;
    if (!enter_dom_block(0, empty_facts)) return false;
    while (!vstack.empty()) {
        VerifyFrame& top = vstack.back();
        if (top.ci < dom.children[top.bi].size()) {
            size_t c = dom.children[top.bi][top.ci++];
            // Copy out_facts because enter_dom_block may reallocate vstack.
            std::vector<BoundFact> pf = top.out_facts;
            if (!enter_dom_block(c, pf)) return false;
        } else {
            vstack.pop_back();
        }
    }
    return true;
}

// ─── Red 5: the in-memory, codegen-facing verifier ───
//
// Delegates the shared CFG/frame/rodata/VReg/op-shape invariants to
// validate_thin_function (dispatch=registry=0, so the host-table-only slot
// checks are skipped — those are load-time concerns, not pass-output ones),
// then adds a codegen-specific frame-plan consistency check (next_local_off
// must stay within the allocated frame) that the disk validator does not make.
// It does NOT validate the regalloc result: `thf.ra` is a JIT-time annotation
// computed by run_regalloc, not an IR invariant a pass produces. A stale/bogus
// `ra` is rejected/cleared by compile_func_checked before the single regalloc/
// emit stage, not by this verifier (see thin_ir_ser.hpp +
// docs/PASS_AUTHORING.md).
bool verify_thin_function_for_codegen(const ThinFunction& thf, std::string* err) {
    std::string v;
    std::string* ep = err ? err : &v;
    // save_slot_rules=false: the RC51 save-slot overlap rule models the
    // LOAD-TIME emit (empty struct layouts). JIT-lowered IR spills by-value
    // struct params with their exact layout size (a 3-byte struct param sits
    // at [-11, -8), right under the slot, but its load-time model is an
    // 8-byte word), so the rule does not apply to this trusted pipeline; the
    // lowering reserves the slot first and thin_ir_mutation treats it as a
    // barrier region.
    if (!validate_thin_function(thf, ep, /*dispatch_size=*/0,
                                /*registry_size=*/0, /*cross_module_slot_counts=*/nullptr,
                                /*skip_cross_module_range=*/true,
                                /*global_size=*/IR_GLOBALS_UNCHECKED,
                                /*save_slot_rules=*/false)) {
        if (err && !err->empty() && err->find("codegen") == std::string::npos)
            *err = "codegen verify: " + *err;
        return false;
    }
    // Codegen-specific strengthening: the next-free local offset must stay
    // within the allocated frame (a pass that bumped next_local_off past
    // frame_size would let emit write outside the frame). next_local_off is a
    // magnitude (e.g. 8 => the next free slot is [rbp-8]); frame_size is the
    // rounded total. Permit frame_size == 0 only when nothing is allocated.
    if (thf.frame.frame_size < thf.frame.next_local_off) {
        if (err) *err = "codegen verify: frame.next_local_off exceeds frame_size";
        return false;
    }
    return true;
}

} // namespace ember
