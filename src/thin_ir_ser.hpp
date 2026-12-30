// thin_ir_ser.hpp — Stage B c1b: the ThinFunction serializer/deserializer.
//
// This is the IR-blob codec: it turns a ThinFunction (src/thin_ir.hpp) into a
// self-contained byte blob (the `ir_blob` a v5 .em per-function record carries)
// and back. The blob is OPAQUE to the .em container — em_writer.cpp writes it
// as raw bytes (ir_blob_len + ir_blob) and em_loader.cpp reads it as raw bytes,
// then calls deserialize_thin_function to interpret it. The .em layer never
// parses inside the blob.
//
// ─── SERIALIZATION BOUNDARY (the contract thin_ir.hpp pins) ───
//
// ThinOp is a STABLE uint16_t enum — serialized VERBATIM (never renumber;
// append new ops at the END only). The numeric IDs are the on-disk identity.
//
// The ONLY raw pointer fields in the IR are NOT serialized as pointers:
//   1. ThinInstr::native_fn  — DROPPED. The symbolic binding is carried by
//      ThinMeta::native_name; the loader rebinds native_fn at load time by
//      looking up native_name in the host native table (never by
//      reverse-mapping a ptr).
//   2. const Type* fields (ThinMeta::type, ThinInstr::ret_type,
//      ThinInstr::arg_types[], ThinFramePlan::ParamSpill::ty,
//      ThinFunction::ret_type) — encoded via em_type_codec's emit_type /
//      parse_type (the canonical Prim + struct_name + is_slice + array_len +
//      elem chain). Each is prefixed by a has_type:u8 (0 = nullptr, 1 = type
//      follows) so the null case is explicit. Deserialized Type objects live
//      in ThinFunction::owned_types so the const Type* pointers remain valid
//      for the ThinFunction's lifetime.
//
// abs_fixups is NOT serialized — it is populated by emit_x64 at load time
// (the re-emit produces the same AbsFixup list the tree-walker would). The IR
// is serialized BEFORE emit; abs_fixups is empty at serialization time.
//
// rodata IS serialized (function-local string-literal bytes).
//
// ─── ir_blob FORMAT (little-endian, self-contained, counts-up-front) ───
//
//   Header:
//     ir_magic     : u32 = 0x4952464E ("IRFN") — reject garbage immediately
//     ir_version   : u16 = 2                  — IR serialization format version
//                                                       (v2 adds meta.data_temp_off)
//                                                       v1 blobs (no data_temp_off)
//                                                       are still decoded with
//                                                       data_temp_off defaulting
//                                                       to 0; a v1 StringDecrypt
//                                                       is rejected as unsafe
//     slot         : i32                      — dispatch slot
//     max_vreg     : u32                      — highest VReg+1; all VReg refs < this
//     num_blocks   : u16 (<= 65535)
//     has_ret_type : u8                       — 0=nullptr, 1=type follows
//     [ret_type    : canonical type via emit_type/parse_type if has_ret_type]
//
//   Frame plan:
//     frame_size, rbx_save_offset, struct_ret_ptr_offset,
//       arg_temps_base, next_local_off  : 5×i32
//     returns_struct_by_ptr : u8
//     num_params            : u16 (<= 1024)
//     per param:
//       name_len  : u16 (<= MAX_NAME_SIZE)
//       name      : bytes[name_len]
//       has_type  : u8, [type via emit_type/parse_type if has_type]
//       off       : i32
//       word0     : i32
//       nwords    : i32
//     num_native_fixup_names : u16 (<= 1024)
//     per name:
//       name_len  : u16 (<= MAX_NAME_SIZE)
//       name      : bytes[name_len]
//
//   Rodata:
//     rodata_len  : u32 (checked <= remaining blob)
//     rodata      : bytes[rodata_len]
//
//   Blocks (repeated num_blocks times):
//     block_id    : u32
//     num_instrs  : u16 (<= 65535)
//     per instr:
//       op        : u16 (validated against ThinOp enum range)
//       dst,src1,src2 : 3×u32 (< max_vreg or 0)
//       imm_i     : i64
//       imm_f     : f64 (raw 8 bytes)
//       meta:
//         frame_off, width, len, slot, mod_id, field_off,
//           data_temp_off : 7×i32 (data_temp_off added in v2: the StringDecrypt
//                              decrypted-data buffer offset)
//         base_kind : u8 (validated against AbsFixup::Kind range)
//         addend    : u32
//         native_name_len : u16 (<= MAX_NAME_SIZE), native_name
//         has_type  : u8, [type via emit_type/parse_type if has_type]
//         cmp, is_unsigned, is_f32, trap_reason : 4×u8
//       num_args  : u8 (<= 255)
//       args      : u32[num_args]
//       num_arg_frame_offs : u8 (== num_args or 0)
//       arg_frame_offs     : i32[num_arg_frame_offs]
//       num_arg_types      : u8 (== num_args or 0)
//       arg_types          : per: has_type:u8, [type]
//       has_ret_type       : u8, [ret_type]
//       loc_line : u32, loc_col : u32
//     terminator:
//       term_kind     : u8 (validated against TermKind enum range)
//       cond          : u32 (< max_vreg or 0)
//       target        : u32 (< num_blocks or 0)
//       false_target  : u32 (< num_blocks or 0)
//       ret           : u32 (< max_vreg or 0)
//       trap_reason   : u8
//
// ─── SAFETY-BY-CONSTRUCTION ───
//
// Every count is checked against a hard maximum BEFORE the corresponding
// resize/reserve. All cursor arithmetic uses uint64_t for avail = end - cur
// and n > avail (no uint32_t addition that can wrap). The ir_magic check
// rejects garbage before any allocation. max_vreg in the header lets every
// VReg reference be checked in O(1) without a pre-scan. Every count is ALSO
// checked against the bytes left in the blob (count * minimum encoded record
// size) before its reserve(), so a tiny blob cannot make the deserializer
// allocate for records it cannot back (F188). Structural failures return
// false + error; allocation failures (std::bad_alloc) are not caught here and
// propagate to the caller (the .em loader's no-throw boundary converts them).

#pragma once

#include "thin_ir.hpp"        // ThinFunction, ThinOp, ThinBlock, etc.
#include "em_type_codec.hpp"  // emit_type / parse_type (const Type* codec)

#include <cstdint>
#include <string>
#include <vector>

namespace ember {

// ir_blob magic + version.
constexpr uint32_t IR_BLOB_MAGIC    = 0x4952464Eu;  // "IRFN" (LE: 'N','F','R','I')
constexpr uint16_t IR_BLOB_VERSION  = 4u;  // v4 adds struct_layouts (ABI-complete
                                           // by-value struct descriptors for load-time
                                           // validation and cross-ABI re-emit);
                                           // v3 adds the precise-GC frame-plan
                                           // fields (gc_ptr_frame_offs + the
                                           // 24-byte GcFrameRecord region
                                           // offsets) after native_fixup_names.

// Hard maxima (bounded counts — checked before any resize/reserve).
constexpr uint32_t IR_MAX_BLOCKS         = 65535u;
constexpr uint32_t IR_MAX_INSTRS         = 65535u;
constexpr uint32_t IR_MAX_ARGS           = 255u;
constexpr uint32_t IR_MAX_PARAMS         = 1024u;
constexpr uint32_t IR_MAX_NFIXUPS        = 1024u;
constexpr uint32_t IR_MAX_GC_OFFS        = 4096u;  // precise-GC frame-slot offsets per fn
constexpr uint32_t IR_MAX_STRUCT_LAYOUTS = 256u;   // v4: struct layouts per fn
constexpr uint32_t IR_MAX_STRUCT_FIELDS  = 512u;   // v4: fields per struct layout
constexpr uint32_t IR_MAX_VREGS          = (1u << 24);  // 16M — generous; checked against blob size

// Serialize a ThinFunction into `out`. The function's name is NOT written
// (it's carried by the .em per-function record; the deserializer takes name as
// a parameter). Returns true on success; false + *err on failure (e.g. a count
// exceeds a hard maximum). Does NOT serialize abs_fixups (empty at serialize
// time — emit_x64 populates them at load time) or native_fn (rebound by name).
bool serialize_thin_function(const ThinFunction& thf, std::vector<uint8_t>& out,
                             std::string* err);

// Deserialize a ThinFunction from the byte range [cur, end). On success
// advances `cur` past the consumed bytes, fills `out`, and returns true. On
// failure leaves `cur` at an unspecified position, sets `*err`, and returns
// false — no partial `out` is published (the caller discards it on false).
//
// `name` and `slot` are supplied by the .em container (they live in the
// per-function record, not the blob). Reconstructed Type objects are pushed
// into `out.owned_types` so the const Type* pointers (ret_type, arg_types,
// meta.type, frame.params[].ty) remain valid for `out`'s lifetime.
//
// This function performs STRUCTURAL validation only (checks 1–10 from the
// Stage B design: magic, version, count bounds, cursor bounds, ThinOp range,
// TermKind range, base_kind range, width range, canonical-type shape via
// em_type_codec). SEMANTIC validation (VReg bounds, block-target bounds,
// native-name rebinding, rodata bounds, slot consistency) is the loader's
// responsibility — see validate_thin_function — because it needs the host
// native table.
bool deserialize_thin_function(const uint8_t*& cur, const uint8_t* end,
                               const std::string& name, int32_t slot,
                               ThinFunction& out, std::string* err);

// Semantic validation of a deserialized ThinFunction, performed by the loader
// AFTER deserialize_thin_function succeeds and BEFORE emit_x64 (so no
// executable page is allocated for a malformed/invalid IR function). Checks:
//   - Block id bounds: every block.id < num_blocks (emit_x64 uses blk.id as a
//     vector index — an out-of-range id is a heap OOB).
//   - Block 0 is entry (blocks[0].id == 0).
//   - Every block has a terminator (term.kind != None).
//   - Block-target bounds: every term.target/false_target < num_blocks.
//   - Terminator shape consistency (Jmp/Branch/Return/Trap fields).
//   - VReg bounds: every dst/src1/src2/args[i]/term.cond/term.ret is 0 or
//     < max_vreg (computed from the function's VReg usage).
//   - Rodata bounds: every ConstStringRef AND StringDecrypt addend+len <=
//     rodata.size().
//   - CallScript slot < dispatch_size (if dispatch_size > 0).
//   - CallCrossModule mod_id < registry_size (if registry_size > 0).
//   - CallCrossModule slot < target_dispatch_slot_count (X1 redesign,
//     SANDBOX_REVALIDATION_2026-07-12_ROUND2 / EM_FORMAT_RED_TEAM_2026-07-11):
//     `slot` indexes the TARGET module's dispatch table directly, so the real
//     bound is that target's dispatch size, NOT an arbitrary ceiling. The
//     per-module dispatch-slot counts arrive via `cross_module_slot_counts`
//     (length `registry_size`; `cross_module_slot_counts[mod_id]` = the target's
//     dispatch size). When `cross_module_slot_counts == nullptr` the slot
//     cannot be range-checked against the real target, so every CallCrossModule
//     with a non-negative slot is REJECTED (fail-closed — the prior arbitrary
//     10000 ceiling accepted slots 1..9999 against a one-slot target, an OOB
//     dispatch read followed by a wild call). A target that published a 0
//     dispatch size rejects every slot (the module opted out of being a
//     cross-module dispatch target).
//   - Cmp predicate in [0,5] (Eq..Ge).
//   - CallNative has a non-empty native_name (the rebind gate relies on this).
//   - Frame plan sanity: frame_size in [0, 1MB]; every rbp-relative frame-plan
//     write offset (rbx_save_offset, struct_ret_ptr_offset, params[].off)
//     keeps its FULL multi-word spill span within [-frame_size, 0) so no
//     prologue/param-spill can reach saved rbp ([rbp+0]) or the return
//     address ([rbp+8]) (Finding C, EM_FORMAT_RED_TEAM_2026-07-11).
//   - Per-instruction rbp-relative full-span validation (Finding C residual):
//     every instr.meta.frame_off / field_off / data_temp_off rbp-relative
//     access keeps its FULL read/write span (slice=16, F32=4, F64=8, int=8,
//     narrow field=width, copy/string=len, StringDecrypt data=len +
//     result=16) within [-frame_size, 0). Computed-address ops (StoreAddr
//     [src2+frame_off], StoreFrame with src2!=0, LoadFrame's computed
//     field_off, IndexAddr/MakeSlice/FieldAddr lea bases) are NOT rbp-
//     relative and are excluded. ThinInstr::arg_frame_offs entries (!= -1)
//     — struct-by-value call args (read) and struct-return hidden dest
//     (write) — are full-span-validated too. Offset 0 is a sentinel only
//     for the optional homes listed under "Offset 0" below; every
//     always-accessed offset is validated even when it is 0, and
//     frame_size == 0 rejects it (Finding A: a leaf with no frame must
//     not carry a slot).
//     Each span is the number of bytes the EMITTERS store, which is not
//     always what meta says (round-3 repair, R3-1/R3-2): ConstStringRef
//     always pins a 16-byte {ptr,len} pair; an untyped Move takes its
//     source's type (16); only the float-pinning ops (ConstFloat,
//     FAdd..FMod, typed Move, LoadGlobal, calls by ret_type) store 4 for
//     an F32, every other dst spill is a full qword; a StructLitInit /
//     ArrayLitInit int field stores value_bytes(meta.type) whatever
//     meta.width says (a qword unless 1/2/4); a legacy StringDecrypt
//     (data_temp_off == 0) also pins its 16-byte result at frame_off on
//     AArch64.
//   - Callee-saved save slot (RC51, round 3): rbx_save_offset (the rbx /
//     x20 spill the prologue writes and the epilogue reloads) lies within
//     [-frame_size, 0), or within [-16, 0) when frame_size == 0. With
//     `save_slot_rules` (the default; the loader's mode) NO access modelled
//     above (instr frame_off / field_off / data_temp_off spans,
//     arg_frame_offs, params[].off, struct_ret_ptr_offset, the GC record
//     words and gc_ptr_frame_offs) may overlap [rbx_save_offset,
//     rbx_save_offset + 8). Otherwise IR could store a script-chosen value
//     that the epilogue returns to the host as its callee-saved register,
//     or read the host's register. The overlap uses the bytes the LOAD-TIME
//     emit really writes / lets the program observe (a narrow LoadFrame
//     keeps its normalized low bytes; a layout-less struct param spills one
//     8-byte word). verify_thin_function_for_codegen passes false: JIT IR
//     carries exact struct layouts the validator cannot see.
//     The narrow-LoadFrame rule assumes every later reload of the loaded
//     VReg's home (the variable's slot) respects its type: emit_arm64 fails
//     a raw float / pair-word reload of a narrower home closed
//     (RV-arm64loader-5, round 3b), and so does emit_x64, which also
//     refuses any raw reload whose bytes (a pair's second word at head + 8,
//     an explicit two-word call operand) overlap a save slot or reach
//     [rbp+0] (round-3b review).
//   - Offset 0 (round 3b, RC-16/17/18): [fp+0] is the saved frame pointer,
//     so an offset the emitters always access (LoadFrame src1 == 0,
//     StoreFrame src2 == 0, CopyBytes frame-sided dest/source,
//     StringDecrypt's data buffer, StructLitInit/ArrayLitInit's
//     frame_off + field_off, arg_frame_offs entries other than -1,
//     struct_ret_ptr_offset when returns_struct_by_ptr) is validated even
//     when it is 0. 0 stays a "no frame operand" sentinel only where every
//     emitter gates the access on off != 0 (dst homes of producing ops,
//     LoadFrame src1 != 0, FieldAddr's spill, CatchEntry, StringDecrypt's
//     slice slot with data_temp_off != 0). A fixed-array arg_frame_offs
//     entry (by-value array argument / hidden-pointer array return on
//     AArch64) is sized by the array's load-time byte size.
//     KNOWN GAP: the excluded computed-address ops above (FieldAddr /
//     IndexAddr / MakeSlice lea bases on the frame, then StoreAddr /
//     computed LoadFrame/StoreFrame through the result) can still form an
//     fp-relative pointer to any frame byte, the save slot and saved
//     fp/lr included. Closing that needs a typed provenance verifier for
//     loaded IR (an open design decision), not more span checks.
//
// `dispatch_size` and `registry_size` are the host's dispatch table size and
// module registry size (0 = unknown / no check; the loader passes the real
// values so CallScript/CallCrossModule slots can be range-checked).
// `cross_module_slot_counts` (optional, length `registry_size`) carries each
// registered module's actual dispatch-table slot count for the
// CallCrossModule slot range check (X1); `nullptr` = fail-closed on any
// CallCrossModule slot that is non-negative (see above). The loader builds
// this array from the ModuleRegistry before the v5 re-emit loop.
//
// NOTE: native-name rebinding (looking up meta.native_name in the host table
// and setting native_fn) is a SEPARATE step the loader performs between
// deserialize and validate, because it needs the host natives table and
// produces a reject on unknown names (the core v5 security gate). The
// validator's CallNative non-empty-name check is the structural half of that
// gate (a CallNative with no name is malformed and rejected here).
//
// `global_size` (F119 / K2 loader side): the byte size of the globals block
// the function will run against. When it is not IR_GLOBALS_UNCHECKED every
// globals-relative access is range-checked against it: LoadGlobal /
// StoreGlobal (addend + access span; 16 for a slice/lambda pair, 4/8 for a
// float, meta.width for a narrow int, else 8; a StoreGlobal with no
// meta.type is rejected outright, RC42), and CopyBytes / IndexAddr /
// MakeSlice whose meta.base_kind is GlobalsBase (the globals-side offset +
// len / the element base / addend + len*elem). Displacements >= 2^31 are rejected (the emitters sign-convert
// them to int32), and with global_size == 0 any globals access is rejected.
// The loader passes the parsed module's real block size; the JIT-side
// verify_thin_function_for_codegen passes IR_GLOBALS_UNCHECKED (no fixed
// block in view at that point).
constexpr uint64_t IR_GLOBALS_UNCHECKED = ~uint64_t(0);
bool validate_thin_function(const ThinFunction& thf, std::string* err,
                            uint32_t dispatch_size = 0,
                            uint32_t registry_size = 0,
                            const int64_t* cross_module_slot_counts = nullptr,
                            bool skip_cross_module_range = false,
                            uint64_t global_size = IR_GLOBALS_UNCHECKED,
                            bool save_slot_rules = true);

// Typed provenance, displacement-bounds, and BoundsCheck dominance verifier
// (GA-SAFE-07 / D1, closes KNOWN GAP RV10). Run by em_loader after
// validate_thin_function on every loaded v5/v6 IR function before any
// executable page is allocated. Checks:
//   - Frame, global, slice-base, slice-element, and struct-return provenance
//     for every address-forming / computed-memory op (FieldAddr, IndexAddr,
//     MakeSlice, StoreAddr, LoadFrame src1!=0, StoreFrame src2!=0, CopyBytes
//     dst!=0). Arbitrary integers and uninitialized/conflicting VRegs are
//     rejected fail-closed.
//   - Full displacement bounds: every derived frame access stays strictly
//     within [-frame_size, 0) and disjoint from [rbx_save_offset, +8),
//     closing RV10 (FieldAddr + StoreAddr reaching saved fp/lr/x20/rbx).
//     Every derived globals access stays within [0, global_size). Every
//     SliceElem access stays within its element size (and never writes a
//     read-only ConstStringRef / StringDecrypt slice).
//   - BoundsCheck dominance: every dynamic IndexAddr is dominated by a
//     matching BoundsCheck or dominating unsigned/non-negative bounds Branch.
//     Frame/global dynamic IndexAddr additionally requires a proven upper
//     bound that keeps the full scaled range inside the frame/globals block.
// Assumes validate_thin_function has already succeeded on `thf`.
bool verify_thin_ir_provenance(const ThinFunction& thf, std::string* err,
                               uint64_t global_size = IR_GLOBALS_UNCHECKED,
                               bool save_slot_rules = true);

// Canonical byte size of a value of type `t` without a struct layout table
// (slice/lambda 16, scalars by prim, fixed arrays len*elem, saturating).
// Returns 0 when the size is unknown (a by-value struct or an array of one).
uint64_t ir_canonical_value_bytes(const Type* t);

// ─── Red 5: the in-memory, codegen-facing verifier ───
//
// `validate_thin_function` is the DISK-facing structural/security validator run
// by the loader after deserialize and before emit (it needs the host native /
// dispatch / registry tables to range-check call slots). `verify_thin_function
// _for_codegen` is the IN-MEMORY validator for pass OUTPUT: it runs after a pass
// mutates a JIT-time ThinFunction and before regalloc/emit. It covers the same
// CFG/frame/rodata/VReg/op-shape invariants as validate_thin_function (the
// shared checks that do NOT need the host tables: block ids, terminators, edge
// bounds, frame spans, rodata bounds, VReg bounds, op/term enum ranges, native
// name presence), and ADDITIONALLY checks the frame-plan consistency
// (next_local_off must stay within frame_size) so a pass that bumped the
// next-free offset past the allocated frame is caught before emit_x64. It does
// NOT validate the regalloc result (`thf.ra` is a JIT-time annotation produced
// by run_regalloc, not an IR invariant a pass produces); a stale/bogus `ra` is
// rejected/cleared by compile_func_checked before the single regalloc/emit
// stage.
//
// It does NOT perform native-name rebinding (at JIT time `native_fn` is already
// a valid host pointer) and does NOT range-check CallScript/CallCrossModule
// slots against the dispatch/registry tables (those are load-time concerns;
// passes do not rewrite call slots). `dispatch_size`/`registry_size` are
// therefore passed as 0 to the shared validator (the slot checks are skipped).
//
// Returns true on a codegen-valid function; on failure sets *err and returns
// false. Tests and the checked pass path use THIS verifier for pass output;
// `validate_thin_function` remains the disk-facing validator (see
// docs/PASS_AUTHORING.md).
bool verify_thin_function_for_codegen(const ThinFunction& thf, std::string* err);

} // namespace ember
