// wasm_writer.hpp - the byte-level half of the WebAssembly emitter (docs/planning/plan_WASM_BACKEND.md 2.1): LEB128, a
// code buffer with typed helpers, function-type interning and section assembly. It knows nothing about ThinIR.
//
// Everything here is deterministic: no hash container is iterated, so the same calls give the same bytes on any host.
#pragma once
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace ember::wasm {

using Bytes = std::vector<uint8_t>;

enum ValType : uint8_t { I32 = 0x7F, I64 = 0x7E, F32 = 0x7D, F64 = 0x7C };

inline void put_u8(Bytes& b, uint8_t v) { b.push_back(v); }
inline void put_uleb(Bytes& b, uint64_t v) {
    do {
        uint8_t c = v & 0x7F;
        v >>= 7;
        if (v) c |= 0x80;
        b.push_back(c);
    } while (v);
}
inline void put_sleb(Bytes& b, int64_t v) {
    bool more = true;
    while (more) {
        uint8_t c = v & 0x7F;
        v = v < 0 ? ~(~v >> 7) : v >> 7;   // the arithmetic shift, without shifting a negative number
        if ((v == 0 && !(c & 0x40)) || (v == -1 && (c & 0x40))) more = false;
        else c |= 0x80;
        b.push_back(c);
    }
}
inline void put_name(Bytes& b, const std::string& s) {
    put_uleb(b, s.size());
    b.insert(b.end(), s.begin(), s.end());
}
inline void put_f32bits(Bytes& b, uint32_t bits) { for (int i = 0; i < 4; ++i) b.push_back(uint8_t(bits >> (8 * i))); }
inline void put_f64bits(Bytes& b, uint64_t bits) { for (int i = 0; i < 8; ++i) b.push_back(uint8_t(bits >> (8 * i))); }

// Opcodes used by the emitter.
namespace op {
enum : uint8_t {
    unreachable = 0x00, nop = 0x01, block = 0x02, loop = 0x03, if_ = 0x04, else_ = 0x05, end = 0x0B, br = 0x0C, br_if = 0x0D,
    return_ = 0x0F, call = 0x10, drop = 0x1A, select = 0x1B,
    local_get = 0x20, local_set = 0x21, local_tee = 0x22, global_get = 0x23, global_set = 0x24,
    i32_load = 0x28, i64_load = 0x29, f32_load = 0x2A, f64_load = 0x2B,
    i64_load8_u = 0x31, i64_load16_u = 0x33, i64_load32_u = 0x35,
    i32_store = 0x36, i64_store = 0x37, f32_store = 0x38, f64_store = 0x39,
    i64_store8 = 0x3C, i64_store16 = 0x3D, i64_store32 = 0x3E,
    memory_size = 0x3F, memory_grow = 0x40,
    i32_const = 0x41, i64_const = 0x42, f32_const = 0x43, f64_const = 0x44,
    i32_eqz = 0x45, i32_eq = 0x46, i32_ne = 0x47, i32_lt_s = 0x48, i32_lt_u = 0x49, i32_gt_s = 0x4A, i32_gt_u = 0x4B,
    i32_le_s = 0x4C, i32_le_u = 0x4D, i32_ge_s = 0x4E, i32_ge_u = 0x4F,
    i64_eqz = 0x50, i64_eq = 0x51, i64_ne = 0x52, i64_lt_s = 0x53, i64_lt_u = 0x54, i64_gt_s = 0x55, i64_gt_u = 0x56,
    i64_le_s = 0x57, i64_le_u = 0x58, i64_ge_s = 0x59, i64_ge_u = 0x5A,
    f32_eq = 0x5B, f32_ne = 0x5C, f32_lt = 0x5D, f32_gt = 0x5E, f32_le = 0x5F, f32_ge = 0x60,
    f64_eq = 0x61, f64_ne = 0x62, f64_lt = 0x63, f64_gt = 0x64, f64_le = 0x65, f64_ge = 0x66,
    i32_add = 0x6A, i32_sub = 0x6B, i32_mul = 0x6C, i32_and = 0x71, i32_or = 0x72, i32_xor = 0x73, i32_shl = 0x74,
    i64_add = 0x7C, i64_sub = 0x7D, i64_mul = 0x7E, i64_div_s = 0x7F, i64_div_u = 0x80, i64_rem_s = 0x81, i64_rem_u = 0x82,
    i64_and = 0x83, i64_or = 0x84, i64_xor = 0x85, i64_shl = 0x86, i64_shr_s = 0x87, i64_shr_u = 0x88,
    f32_abs = 0x8B, f32_neg = 0x8C, f32_ceil = 0x8D, f32_floor = 0x8E, f32_trunc = 0x8F, f32_nearest = 0x90, f32_sqrt = 0x91,
    f32_add = 0x92, f32_sub = 0x93, f32_mul = 0x94, f32_div = 0x95, f32_min = 0x96, f32_max = 0x97, f32_copysign = 0x98,
    f64_abs = 0x99, f64_neg = 0x9A, f64_ceil = 0x9B, f64_floor = 0x9C, f64_trunc = 0x9D, f64_nearest = 0x9E, f64_sqrt = 0x9F,
    f64_add = 0xA0, f64_sub = 0xA1, f64_mul = 0xA2, f64_div = 0xA3, f64_min = 0xA4, f64_max = 0xA5, f64_copysign = 0xA6,
    i32_wrap_i64 = 0xA7, i64_trunc_f32_s = 0xAE, i64_trunc_f64_s = 0xB0,
    i64_extend_i32_s = 0xAC, i64_extend_i32_u = 0xAD,
    f32_convert_i64_s = 0xB4, f32_convert_i64_u = 0xB5, f32_demote_f64 = 0xB6,
    f64_convert_i64_s = 0xB9, f64_convert_i64_u = 0xBA, f64_promote_f32 = 0xBB,
    i64_extend8_s = 0xC2, i64_extend16_s = 0xC3, i64_extend32_s = 0xC4,
    prefix_fc = 0xFC,
};
}  // namespace op
// 0xFC-prefixed sub-opcodes: saturating conversions (i32 from f32 0,1; i32 from f64 2,3; i64 from f32 4,5; i64 from f64 6,7) and bulk memory.
inline constexpr uint8_t kSatI64F32S = 4, kSatI64F32U = 5, kSatI64F64S = 6, kSatI64F64U = 7, kMemCopy = 10, kMemFill = 11;

// A function body under construction. Locals are referred to by absolute index.
struct Code {
    Bytes b;
    void u8(uint8_t v) { b.push_back(v); }
    void op(uint8_t v) { b.push_back(v); }
    void idx(uint32_t v) { put_uleb(b, v); }
    void local_get(uint32_t i) { op(op::local_get); idx(i); }
    void local_set(uint32_t i) { op(op::local_set); idx(i); }
    void local_tee(uint32_t i) { op(op::local_tee); idx(i); }
    void global_get(uint32_t i) { op(op::global_get); idx(i); }
    void global_set(uint32_t i) { op(op::global_set); idx(i); }
    void i32c(int32_t v) { op(op::i32_const); put_sleb(b, v); }
    void i64c(int64_t v) { op(op::i64_const); put_sleb(b, v); }
    void f32c(float v) { uint32_t u; std::memcpy(&u, &v, 4); op(op::f32_const); put_f32bits(b, u); }
    void f64c(double v) { uint64_t u; std::memcpy(&u, &v, 8); op(op::f64_const); put_f64bits(b, u); }
    void mem(uint8_t opc, uint32_t align_log2, uint32_t offset) { op(opc); idx(align_log2); idx(offset); }
    void fc(uint8_t sub) { op(op::prefix_fc); idx(sub); }
    void call(uint32_t f) { op(op::call); idx(f); }
    void br(uint32_t d) { op(op::br); idx(d); }
    void br_if(uint32_t d) { op(op::br_if); idx(d); }
    void block_void() { op(op::block); u8(0x40); }
    void loop_void() { op(op::loop); u8(0x40); }
    void if_void() { op(op::if_); u8(0x40); }
    void else_() { op(op::else_); }
    void end() { op(op::end); }
};

struct FuncType {
    std::vector<uint8_t> params, results;
    bool operator<(const FuncType& o) const { return std::tie(params, results) < std::tie(o.params, o.results); }
    bool operator==(const FuncType& o) const { return params == o.params && results == o.results; }
};

// Interns function types in first-use order.
struct TypeTable {
    std::vector<FuncType> types;
    std::map<FuncType, uint32_t> index;
    uint32_t intern(const FuncType& t) {
        auto it = index.find(t);
        if (it != index.end()) return it->second;
        uint32_t i = uint32_t(types.size());
        types.push_back(t);
        index.emplace(t, i);
        return i;
    }
};

inline void put_section(Bytes& out, uint8_t id, const Bytes& body) {
    out.push_back(id);
    put_uleb(out, body.size());
    out.insert(out.end(), body.begin(), body.end());
}

}  // namespace ember::wasm
