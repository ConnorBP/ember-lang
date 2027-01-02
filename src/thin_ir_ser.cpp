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
