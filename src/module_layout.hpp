// module_layout.hpp — Red 3 (plan_IMPLICIT_ENVIRONMENTAL_KEYED_DISPATCH.md
// §5, §9.2, §14.3): logical/physical module layout planning.
//
// This is the GREEN side of the logical/physical layout contract. It takes a
// classified ModuleManifest (the output of the parse + sema + stable-logical-
// slot-assignment build step, §9.2) and produces a ModuleLayoutPlan: the
// deterministic mapping from stable logical identity to key-dependent physical
// dispatch storage position, with one ABI-compatible padding target per keyed
// domain.
//
// The design in one paragraph (§2.2, §2.5, §5.3): every logical callable
// belongs to exactly one ABI domain, grouped by (module id, public/private
// visibility, calling mode, exact ABI fingerprint, optional dispatch-domain
// label). Within a domain, callables get stable ordinals; the domain gets a
// deterministic public salt (NOT a key, NOT a verifier — §8.4). Build derives a
// transient target route word K from a BuildKeyView and places each callable at
// physical_slot = domain.physical_base + keyed_dispatch_permute(K, salt,
// version, ordinal, physical_count). Every keyed domain also gets exactly one
// ABI-compatible padding ordinal (§2.5), so a singleton real function forms a
// two-entry permutation. A disabled/unkeyed module uses identity layout
// (slot i -> physical slot i, no padding), preserving existing DispatchTable
// behavior.
//
// Constraints (§3, §7.1, §8.4, §14.6): this header/impl uses NO std::hash, NO
// native struct bytes, NO unordered-container iteration for ordering decisions,
// NO randomness, NO expected-key comparison, and NO direct pointers. Public
// domain salts and route words derive from deterministic canonical byte
// serializations folded through a pinned FNV-1a 64-bit (the same non-std::hash
// family dispatch_abi.cpp / seed_derivation.cpp use). Placement uses the ONE
// Red 1 authoritative helper (keyed_dispatch_permute) so the mathematics cannot
// drift. Malformed manifests and plans are rejected through structured
// ExtensionResult/ExtensionError diagnostics (src/extension_registry.hpp).
//
// Scope (§14.3 Red 3): layout metadata/planning ONLY. No JIT call lowering,
// V6 artifact, hot reload, threads, or the Red 4 runtime resolver. This file
// does not touch dispatch_table.hpp / codegen.* / thin_emit.* / context.hpp /
// module_registry.* — existing dispatch behavior is unchanged, and the identity
// planner reproduces the current slot-i->physical-i invariant.
//
// Dependency direction: module_layout.cpp links into ember_frontend (a
// compile-time/layout concern). It depends on keyed_dispatch.* (core ember,
// the Red 1 helper — reached via ember_frontend -> ember) and dispatch_abi.hpp
// (header-only enum types Visibility/CallingMode from Red 2). No cycle: the
// core lib never depends on ember_frontend.

#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "dispatch_abi.hpp"          // Visibility, CallingMode (Red 2 enum types)
#include "extension_registry.hpp"    // ExtensionResult / ExtensionStatus / ExtensionError
#include "keyed_dispatch.hpp"        // KEYED_DISPATCH_MAX_DOMAIN_SIZE, keyed_dispatch_permute (Red 1)

namespace ember {

// ─── Build-time transient target key view (§5.3) ─────────────────────────
// A borrowed byte span over the transient target key material. The planner
// folds it into a deterministic route word (derive_route_word); it never
// stores the bytes and never compares an expected key. Empty is permitted
// (folds to the FNV-1a offset basis, a non-zero route word) so a degenerate
// key still yields a valid, fully-determined layout.
struct BuildKeyView {
    const uint8_t* bytes = nullptr;
    size_t size = 0;
};

// ─── Host-entry shape of a logical callable (cross-backend contract K5) ───
// The safe keyed host APIs (ember_call_keyed_*, resolve_entry_keyed*,
// engine.hpp) enter a script function through FIXED register-shape thunks:
// 0, 1 or 2 plain i64 arguments and an i64 (or ignored) return. A callee whose
// DECLARED signature has any other shape — a slice / lambda / struct / float /
// fn-handle param, a 3rd+ param, or a struct / slice / lambda / float return
// (hidden result pointer or second result word) — would read thunk register
// leftovers as its arguments (e.g. a slice {ptr=host int, len=&ctx}) and must
// never be entered that way. EntryShape is the compact, POD, key-independent
// summary of the declared signature the safe API checks BEFORE resolution.
// `recorded == 0` means "no shape recorded": the safe keyed API refuses such
// a slot (fail closed). Built from a FuncDecl by engine.hpp entry_shape_of(),
// whose rules are the hosts' (lifecycle.hpp host_param_ok / host_return_ok):
// a param is a full-width plain i64/u64; a return is void, bool or an integer
// (a typed enum is an integer).
enum class EntryRetKind : uint8_t {
    Void     = 0,   // no return value
    GpScalar = 1,   // one GP word: bool / integer / typed enum (rax / x0)
    Other    = 2,   // float, struct (hidden ptr), slice/lambda pair, fn handle
};
struct EntryShape {
    uint8_t recorded = 0;       // 1 = filled from the declared signature
    uint8_t all_gp_scalar = 0;  // 1 = every param is one full-width plain i64/u64 word
    uint8_t param_count = 0;    // declared param count (saturates at 255)
    EntryRetKind ret = EntryRetKind::Other;
};
// The most i64 words any fixed host thunk passes (ember_call_i64_i64 /
// ember_call_keyed_i64_i64).
constexpr int kMaxHostThunkArgs = 2;
// True iff a callable of shape `s` may be entered through the fixed thunk
// that passes exactly `argc` i64 words (argc in [0, kMaxHostThunkArgs]).
// argc < 0 means "any thunk arity": the shape must still be thunk-enterable
// (<= kMaxHostThunkArgs params). argc > kMaxHostThunkArgs names no thunk and
// is always refused.
inline bool entry_shape_host_callable(const EntryShape& s, int argc) noexcept {
    if (!s.recorded || !s.all_gp_scalar) return false;
    if (s.ret == EntryRetKind::Other) return false;
    if (argc > kMaxHostThunkArgs) return false;
    if (argc < 0) return s.param_count <= kMaxHostThunkArgs;
    return int(s.param_count) == argc;
}

// ─── A classified callable in a module manifest (§5.3) ───────────────────
// Plain data. `abi_fingerprint` is produced by the canonical ABI classifier
// (dispatch_abi.hpp classify_callable / abi_fingerprint) — NEVER a hand-
// written arbitrary hash. `dispatch_domain` is the optional explicit label
// from a `@dispatch_domain("...")` annotation (§2.6); "" means the default
// (unlabelled) domain for this (module, visibility, calling-mode, ABI) tuple.
struct ModuleCallable {
    std::string name;
    uint32_t logical_slot = 0;
    uint64_t abi_fingerprint = 0;          // canonical classifier output (Red 2)
    Visibility visibility = Visibility::Public;
    CallingMode calling_mode = CallingMode::LegacyContext;
    std::string dispatch_domain;           // optional explicit label; "" = default
    // K5: the declared host-entry shape (copied onto the plan's LogicalRoute
    // so the safe keyed host API can refuse a mismatched thunk shape).
    // Unrecorded by default (appended last: positional aggregate inits of the
    // fields above are unaffected). A host whose record will be entered
    // through the safe keyed API must set it (= entry_shape_of(decl)): an
    // unrecorded route is refused.
    EntryShape host_shape{};
};

// ─── Module manifest (the planner's input) ───────────────────────────────
// Plain data. Stands in for the output of the parse + sema + stable-logical-
// slot-assignment build step (§9.2). `module_id` is the stable module
// identity that participates in domain grouping.
struct ModuleManifest {
    std::string module_id;
    std::vector<ModuleCallable> callables;
};

// ─── A physical dispatch-table entry (real callable or padding) ──────────
// Plain data. `is_padding` distinguishes a real callable entry from an
// ABI-compatible padding/trap-stub entry. For a real entry, `logical_slot`
// is the logical slot it serves; for a padding entry, `logical_slot` is
// 0xFFFFFFFFu (sentinel: padding serves no logical callable). `domain_index`
// and `ordinal` locate the entry within its domain's permutation.
struct PhysicalEntry {
    uint32_t physical_slot = 0;            // index in the physical dispatch table
    uint64_t abi_fingerprint = 0;          // matches its domain's fingerprint
    Visibility visibility = Visibility::Public;
    CallingMode calling_mode = CallingMode::LegacyContext;
    std::string dispatch_domain;           // matches its domain's label
    std::string name;                      // real: callable name; padding: empty
    bool is_padding = false;
    uint32_t logical_slot = 0;             // real: served logical slot; padding: 0xFFFFFFFFu
    uint32_t domain_index = 0;             // index into ModuleLayoutPlan::domains
    uint32_t ordinal = 0;                  // ordinal within the domain
};

// ─── Runtime physical-entry descriptor (Red 4, §10.1, §10.4, §14.2) ──────
// Plain data describing ONE physical dispatch slot at RUNTIME. This is the
// per-entry metadata that lives on the immutable ModuleDispatchRecord so the
// strict whole-record validator can verify, BEFORE publication, that each
// stored target matches its domain's ABI fingerprint, visibility, calling
// mode, and dispatch-domain label, and that the record can distinguish a REAL
// callable entry from a PADDING/trap-stub entry. It mirrors the build-time
// PhysicalEntry field set but is a distinct runtime type so the record is
// self-describing: a host that publishes a keyed record supplies one
// PhysicalEntryDescriptor per physical slot (indexed by physical_slot, size ==
// physical_slot_count), and validate_dispatch_record cross-checks each
// descriptor against its domain identity and against the entry pointer stored
// at that physical slot (when the record's padding-stub identity is known via
// is_padding_target()).
//
// A padding descriptor is a NON-NULL same-ABI target (§7.3): its ABI
// fingerprint, visibility, calling mode, and dispatch-domain label match its
// domain exactly, is_padding == true, and logical_slot == kPaddingLogicalSlot
// (0xFFFFFFFFu). The runtime padding trap stub (ember_keyed_padding_trap)
// NEVER performs a key comparison — it has no key parameter; it only records
// TrapReason::KeyedDispatchPadding on the context and returns/traps.
struct PhysicalEntryDescriptor {
    uint32_t physical_slot = 0;            // index in the physical dispatch table
    uint64_t abi_fingerprint = 0;          // matches its domain's fingerprint
    Visibility visibility = Visibility::Public;
    CallingMode calling_mode = CallingMode::LegacyContext;
    std::string dispatch_domain;           // matches its domain's label
    bool is_padding = false;               // real callable vs padding/trap-stub entry
    uint32_t logical_slot = 0;             // real: served logical slot; padding: 0xFFFFFFFFu
    uint32_t domain_index = 0;             // index into record.domains
    uint32_t ordinal = 0;                  // ordinal within the domain
};

// Sentinel logical_slot for a padding entry (serves no callable). Same value
// the build-time PhysicalEntry uses (kPaddingLogicalSlot in module_layout.cpp);
// spelled here for the runtime descriptor.
inline constexpr uint32_t kPaddingLogicalSlotRuntime = 0xFFFFFFFFu;

// ─── Padding target descriptor (§7.3) ────────────────────────────────────
// Plain data describing the one ABI-compatible padding target for a keyed
// domain. The padding target does not compare a key (§7.3); it simply
// occupies one physical ordinal selected by the build permutation and traps
// through Ember's recoverable mechanism (TrapReason::KeyedDispatchPadding,
// wired in a later Red — this struct carries the metadata only).
struct PaddingDescriptor {
    uint32_t domain_index = 0;            // index into ModuleLayoutPlan::domains
    uint32_t ordinal = 0;                  // ordinal within domain (== logical_count)
    uint32_t physical_slot = 0;            // placed physical slot
    uint64_t abi_fingerprint = 0;          // ABI-compatible with its domain
    Visibility visibility = Visibility::Public;
    CallingMode calling_mode = CallingMode::LegacyContext;
    std::string dispatch_domain;           // matches its domain's label
};

inline bool operator==(const PaddingDescriptor& a, const PaddingDescriptor& b) {
    return a.domain_index == b.domain_index && a.ordinal == b.ordinal &&
           a.physical_slot == b.physical_slot &&
           a.abi_fingerprint == b.abi_fingerprint &&
           a.visibility == b.visibility &&
           a.calling_mode == b.calling_mode &&
           a.dispatch_domain == b.dispatch_domain;
}

// ─── A dispatch domain (§2.2, §7) ────────────────────────────────────────
// Plain data. A same-(module, visibility, calling-mode, ABI, label) group of
// callables. `domain_salt` is a public, deterministic per-domain tweak
// (§8.4) — NOT a key, NOT a verifier; it MAY be stored in an artifact
// alongside the physical layout. `strategy_version` is the versioned
// permutation contract (1 = the Red 1 reference affine permutation).
// `physical_base` is the first physical slot; `physical_count` is n =
// logical_count + padding_count (>= 2 for every keyed domain because every
// domain gets exactly one padding ordinal, §2.5). `logical_slots[ordinal]`
// maps an ordinal to its served logical slot; `padding_ordinal` is the
// ordinal occupied by the padding target (== logical_count).
struct DispatchDomain {
    // identity key (grouping axes per §2.6 / §7.2)
    std::string module_id;
    Visibility visibility = Visibility::Public;
    CallingMode calling_mode = CallingMode::LegacyContext;
    uint64_t abi_fingerprint = 0;
    std::string dispatch_domain;           // optional explicit label; "" = default

    // permutation configuration (public, deterministic)
    uint64_t domain_salt = 0;              // deterministic canonical derivation (not a key)
    uint32_t strategy_version = 1;         // versioned permutation contract

    // placement
    uint32_t physical_base = 0;            // first physical slot
    uint32_t physical_count = 0;           // n = logical_count + padding_count
    uint32_t logical_count = 0;            // real callables in this domain
    uint32_t padding_count = 0;            // 1 for keyed domains, 0 for identity
    uint32_t padding_ordinal = 0;          // == logical_count for keyed domains

    // ordinal -> logical slot (size == logical_count, ordered by logical slot)
    std::vector<uint32_t> logical_slots;
};

// ─── A logical -> domain/ordinal route ───────────────────────────────────
// Plain data. Indexed by logical_slot in ModuleLayoutPlan::logical_routes.
struct LogicalRoute {
    uint32_t logical_slot = 0;
    uint32_t domain_index = 0;             // index into ModuleLayoutPlan::domains
    uint32_t ordinal = 0;                  // ordinal within the domain
    uint64_t abi_fingerprint = 0;          // matches the domain's fingerprint
    Visibility visibility = Visibility::Public;
    CallingMode calling_mode = CallingMode::LegacyContext;
    std::string dispatch_domain;           // matches the domain's label
    // K5: the callable's declared host-entry shape (from
    // ModuleCallable::host_shape, or RecordBuilderStorage::entry_shapes for an
    // identity record assembled on a ModuleInstance). Not part of the routing
    // arithmetic or of validate_dispatch_record; consulted only by the safe
    // keyed host API before it enters a fixed-shape thunk.
    EntryShape host_shape{};
};

// ─── The layout plan (§5.3) ──────────────────────────────────────────────
// Plain data. `logical_routes` is indexed by logical_slot (size ==
// logical_slot_count). `physical_entries` is indexed by physical_slot (size ==
// physical_slot_count) and covers every physical slot exactly once.
// `padding_descriptors` carries one complete ABI-compatible padding record
// per keyed domain (in domain order, size == domains.size() for a keyed plan,
// empty for an identity plan); each is validated against its domain and the
// physical entry at its slot. `build_physical_placement[logical_slot]` is the build-time physical slot for
// that real callable (§5.3: "exists only during build/load planning ... does
// not contain the key"). `keyed` is true for the keyed planner, false for the
// identity planner.
struct ModuleLayoutPlan {
    std::string module_id;
    bool keyed = false;
    uint32_t logical_slot_count = 0;
    uint32_t physical_slot_count = 0;
    std::vector<DispatchDomain> domains;
    std::vector<LogicalRoute> logical_routes;          // indexed by logical_slot
    std::vector<PhysicalEntry> physical_entries;       // indexed by physical_slot
    std::vector<PaddingDescriptor> padding_descriptors; // one per keyed domain (indexed in domain order)
    std::vector<uint32_t> build_physical_placement;    // [logical_slot] -> physical_slot
};

// ─── Layout strategy concept (§5.3 ModuleLayoutConcept) ──────────────────
// A versioned, configured layout strategy. `plan` derives a plan from a
// manifest + transient target key; `validate` checks structural invariants
// (the planner calls validate internally before returning a plan, and tests
// call it directly on malformed plans).
class ModuleLayoutConcept {
public:
    virtual ~ModuleLayoutConcept() = default;
    virtual ExtensionResult<ModuleLayoutPlan> plan(const ModuleManifest& manifest,
                                                   BuildKeyView target_key) const = 0;
    virtual ExtensionStatus validate(const ModuleLayoutPlan& plan) const = 0;
    virtual std::string name() const = 0;
};

// ─── implicit-keyed-v1 layout planner ────────────────────────────────────
// The keyed layout planner. Groups callables into domains, derives
// deterministic public salts, assigns stable ordinals and contiguous bases,
// adds exactly one ABI-tagged padding ordinal per domain, uses the Red 1
// helper for placement, and validates total routes + exactly-once complete
// physical coverage before returning a plan.
class ImplicitKeyedLayoutV1 : public ModuleLayoutConcept {
public:
    ExtensionResult<ModuleLayoutPlan> plan(const ModuleManifest& manifest,
                                           BuildKeyView target_key) const override;
    // Plan directly from a transient route word (§6.2: the planner consumes
    // the SAME word the runtime derives). plan(manifest, key) is exactly
    // plan_route_word(manifest, derive_route_word(key)). A host whose keyed
    // module is later entered through the safe keyed API
    // (ember_call_keyed_* / resolve_entry_keyed*) must plan with the word that
    // API derives — engine.hpp keyed_dispatch_route_word(adapter, module_id,
    // strategy_version) — or the runtime resolves logical slots to different
    // same-domain entries / the padding target. The word is not stored.
    ExtensionResult<ModuleLayoutPlan> plan_route_word(const ModuleManifest& manifest,
                                                      uint64_t route_word) const;
    ExtensionStatus validate(const ModuleLayoutPlan& plan) const override;
    std::string name() const override;
};

// ─── Identity layout planner (disabled / unkeyed mode) ───────────────────
// Logical slot i -> physical slot i, physical_count == logical_count, no
// padding, no keyed domains. Preserves existing DispatchTable behavior.
class IdentityLayout : public ModuleLayoutConcept {
public:
    ExtensionResult<ModuleLayoutPlan> plan(const ModuleManifest& manifest,
                                           BuildKeyView target_key) const override;
    ExtensionStatus validate(const ModuleLayoutPlan& plan) const override;
    std::string name() const override;
};

// Free-function form for identity layout (convenience; matches IdentityLayout).
ExtensionResult<ModuleLayoutPlan> plan_identity_layout(const ModuleManifest& manifest);

// ─── Red 4: runtime resolver + immutable module dispatch record (§10, §5.5,
//   §14.3) ────────────────────────────────────────────────────────────────
// The GREEN side of the runtime-resolver contract. An IMMUTABLE, host-published
// record describing a module's keyed dispatch topology at runtime, plus a
// stable C-ABI resolver that validates a logical identity and resolves it to
// a physical dispatch entry through the same versioned permutation the build
// placed it with (keyed_dispatch_permute_runtime — the ONE Red 1 helper).
//
// The record (§10.1) is the runtime shape of the §10.4 atomic immutable
// publication: build/validate the complete generation privately, then publish
// one coherent record. It carries separate logical and physical counts
// (§2.3, §9.7), the physical atomic slot storage pointer, the logical routes,
// the domains, the logical allowlist, and the strategy version. It carries NO
// expected key, machine fingerprint, key digest, verifier, or predecoded
// key-specific permutation (§3.3, §11.3, §14.6) — the route word is transient,
// supplied per resolution, and only participates in the routing arithmetic.
//
// The resolver implements the §2.4 wrong-key safety contract:
//   1. resolution terminates in bounded work (one permute evaluation);
//   2. the resulting physical index lies inside the callable's domain;
//   3. the selected entry shares the domain's canonical ABI fingerprint,
//      visibility, calling mode, and dispatch-domain label (these are
//      properties of the domain, so any in-domain entry — including a padding
//      entry — matches them by construction);
//   4. the entry is non-null finalized RX code (the storage rejects null at
//      publication, §10.4; the resolver acquire-loads and returns null on a
//      null/unfinalized entry);
//   5. malformed metadata resolves to a structured failure (C++ wrapper) or
//      null (C-ABI) BEFORE any physical-slot read — no OOB read;
//   6. NO expected-key comparison occurs (§3.3).
//
// A wrong route word may route a logical callable to a DIFFERENT same-domain
// physical entry (alternate selection) or to the domain's padding ordinal (a
// non-null same-ABI trap stub that fires TrapReason::KeyedDispatchPadding,
// §7.3). Not every wrong key traps; this is implicit keyed control-flow, not
// authentication (§1, §3.3). Every selected destination nevertheless remains
// inside the chosen domain and matches its ABI fingerprint/visibility/calling-
// mode/domain label, NOT merely inside the global physical table range (§14.2
// regression bucket).

// Dispatch mode of a module's dispatch record (§9.7, §11.3). Identity mode is
// the legacy/unkeyed path (logical slot == physical index, no permutation,
// no padding); Keyed mode permutes logical ordinals into physical slots.
enum class DispatchMode : uint8_t {
    Identity = 0,   // legacy/unkeyed: physical_slots[logical_slot] is the entry
    Keyed    = 1,   // keyed: P(route_word, domain, ordinal) selects the entry
};

// The immutable module dispatch record (§10.1). A borrowed, read-only view
// over host-owned storage. Lifetime: the host owns the physical slot storage,
// the routes, the domains, and the allowlist on the ModuleInstance (§10.3) and
// guarantees they outlive every record that references them. The record itself
// is plain data so it can be published through one atomic pointer swap (§10.2:
// std::atomic<const ModuleDispatchRecord*>).
//
// Field set (§10.1 + the task's "sufficient per-entry metadata for strict
// validation"): mode, strategy_version, physical_slots, physical_slot_count,
// logical_slot_count, logical_routes, domains, domain_count, logical_allowlist,
// logical_allowlist_bytes. The LogicalRoute and DispatchDomain types (defined
// above) carry the per-entry/per-domain metadata (ABI fingerprint, visibility,
// calling mode, dispatch-domain label, salt, strategy_version, base, counts,
// logical_slots) the strict whole-record validator and the resolver both use.
//
// The record contains NO field for: an expected target/runtime key, a machine
// fingerprint, a key digest/hash, a verifier/comparison constant, or a
// predecoded key-specific permutation map (§3.3, §11.3, §14.6). The route word
// is NEVER stored here — it is a per-resolution transient supplied to the
// resolver. The physical slot order itself is the build-time key's influence
// and is necessarily observable (§3.3); the record exposes that order, not the
// key.
struct ModuleDispatchRecord {
    DispatchMode mode = DispatchMode::Identity;
    uint32_t strategy_version = 1;          // versioned permutation contract
    const std::atomic<void*>* physical_slots = nullptr;   // physical slot storage (borrowed)
    uint32_t physical_slot_count = 0;       // keyed dispatch storage size (§9.7)
    uint32_t logical_slot_count = 0;        // stable logical identity range (§2.3)
    const LogicalRoute* logical_routes = nullptr;         // indexed by logical_slot (borrowed)
    const DispatchDomain* domains = nullptr;              // domain descriptors (borrowed)
    uint32_t domain_count = 0;
    // Logical allowlist bitset: bit i set iff logical slot i is a registered,
    // callable entry (the function-ref REDSHELL guard #6 shape, extended to
    // keyed mode — §4.6, §9.6 validate the logical handle with the allowlist
    // FIRST). logical_allowlist_bytes = ceil(logical_slot_count / 8). A null
    // allowlist with a nonzero logical_slot_count is malformed (rejected by
    // validation); an empty (0-count) module has a null/0-byte allowlist.
    const uint8_t* logical_allowlist = nullptr;
    uint32_t logical_allowlist_bytes = 0;
    // Runtime physical-entry descriptors (Red 4, §10.1, §10.4, §14.2): one per
    // physical slot, indexed by physical_slot, size == physical_slot_count.
    // These let the strict whole-record validator verify, BEFORE publication,
    // that each stored target matches its domain's ABI fingerprint, visibility,
    // calling mode, and dispatch-domain label, and distinguish a REAL callable
    // entry from a PADDING/trap-stub entry. A non-null pointer with a count ==
    // physical_slot_count is REQUIRED for a non-empty keyed record (validation
    // rejects a null/short descriptor table); an identity record MAY omit them
    // (the identity resolver indexes physical_slots[logical_slot] directly and
    // needs no per-entry metadata to validate the permutation, but if present
    // they must be consistent). For an empty module the pointer is null and
    // the count is 0.
    const PhysicalEntryDescriptor* physical_descriptors = nullptr;
    uint32_t physical_descriptor_count = 0;
    // The runtime identity of the ABI-compatible padding/trap stub installed at
    // every padding physical slot (§7.3). When non-null, validate_dispatch_record
    // treats an entry whose pointer equals padding_trap_target as a PADDING
    // entry and cross-checks its descriptor (is_padding, ABI/visibility/mode/
    // label match its domain, logical_slot == kPaddingLogicalSlotRuntime).
    // A real callable entry must NOT equal this pointer. Null means the record
    // does not declare a padding-trap identity (the validator then verifies each
    // padding descriptor against its domain metadata only, not against the
    // stored pointer). The padding target NEVER compares a key (§7.3) — it has
    // no key parameter; ember_keyed_padding_trap is the reference implementation.
    const void* padding_trap_target = nullptr;
};

// Strict whole-record validation BEFORE publication (§10.4, §14.2 should-fail
// bucket). Rejects a malformed record through a structured ExtensionStatus so a
// bad generation is never published. Checks:
//   - mode is Identity or Keyed; strategy_version is supported;
//   - counts are consistent (physical >= logical for keyed; physical == logical
//     for identity with no domains);
//   - every logical route is dense (route[i].logical_slot == i), in range, and
//     matches its domain's ABI fingerprint, visibility, calling mode, and
//     dispatch-domain label; route ordinal is a real (< logical_count) ordinal
//     the domain assigns to that logical slot;
//   - domains do not overlap and cover the physical range exactly for keyed;
//   - the allowlist is non-null when logical_slot_count > 0 and has the right
//     byte count, and every set bit indexes a present route;
//   - the physical-descriptor table is present, sized == physical_slot_count,
//     and each descriptor is inside its domain, matches its domain's ABI
//     fingerprint/visibility/calling mode/dispatch-domain label, and is
//     consistent (a real descriptor's ordinal < logical_count serves the
//     domain's logical_slots[ordinal]; a padding descriptor's ordinal ==
//     padding_ordinal and logical_slot == kPaddingLogicalSlotRuntime); every
//     physical slot is covered exactly once;
//   - every physical slot acquire-loads a NON-NULL finalized entry (§10.4 / §14.2
//     "Physical table publication with null/unfinalized entry" is a should-fail);
//     when padding_trap_target is non-null, an entry equal to it must be a
//     padding descriptor and vice versa, and a real entry must NOT equal it;
//   - no expected-key / fingerprint / digest / verifier field exists (the
//     record's field set is the documented one — this is a structural shape
//     check, not a value check).
// Identity mode (§10.1 legacy path): a record with mode == Identity and zero
// domains is accepted if counts match and physical_slots is non-null (or the
// module is empty) and every slot is non-null; physical_descriptors MAY be
// null (identity needs no per-entry metadata) but if present must be sized ==
// physical_slot_count and consistent. The identity resolver indexes
// physical_slots[logical_slot] directly.
ExtensionStatus validate_dispatch_record(const ModuleDispatchRecord& rec) noexcept;

// Structured C++ resolver wrapper (for diagnostics). Validates the logical
// identity against the record, resolves through keyed_dispatch_permute_runtime
// (keyed mode) or the identity index (identity mode), adds the domain base
// safely, and acquire-loads a non-null entry. Returns the entry pointer on
// success or a structured ExtensionError on failure. NEVER performs an OOB
// read: a malformed record, an out-of-range logical slot, a cleared allowlist
// bit, a permute failure, an OOB base+ordinal, or a null/unfinalized entry all
// return a structured failure BEFORE any physical-slot read past the validated
// index.
//
// The route word is a transient, locally-derived value (§6.3); it is NEVER
// stored in the record and NEVER compared to an expected value. The resolver
// only feeds it to the permutation arithmetic (§3.3).
ExtensionResult<void*> resolve_keyed_dispatch(
    const ModuleDispatchRecord* rec, uint32_t logical_slot,
    uint64_t transient_route_word) noexcept;

// ─── Stable C-ABI reference resolver (§5.5 prototype path) ───────────────
// The planned C-ABI contract:
//   extern "C" void* ember_resolve_keyed_dispatch(const ModuleDispatchRecord*,
//                                                  uint32_t logical_slot,
//                                                  uint64_t transient_route_word);
//
// Returns a non-null finalized entry pointer on success, or nullptr on any
// failure (malformed record, OOB logical slot, cleared allowlist bit, permute
// failure, OOB physical index, or a null/unfinalized entry) — with NO out-of-
// bounds read. The C++ wrapper `resolve_keyed_dispatch` carries the structured
// diagnostic; this C helper is the no-exceptions, host-callable form that the
// generated resolver helper path and the §11.5 name resolver use.
extern "C" void* ember_resolve_keyed_dispatch(const ModuleDispatchRecord* rec,
                                              uint32_t logical_slot,
                                              uint64_t transient_route_word) noexcept;

// ─── Runtime ABI-compatible padding/trap target (§7.3) ───────────────────
// A REAL, callable, ABI-compatible padding target. The reference implementation
// is a universal C-ABI stub whose entry ABI safely ignores every incoming
// argument class (args live in registers/stack the stub never reads): it
// reads only the platform CONTEXT REGISTER (r14 on x86-64, x19 on AArch64 —
// never the first argument register, which holds a user argument), records
// TrapReason::KeyedDispatchPadding on it, and returns a neutral result in
// every result register (rax/rdx/xmm0/xmm1; x0/x1/d0/d1), so a slice- or
// lambda-returning call site records {0,0}. It is the non-null same-ABI target
// installed at every keyed domain's padding ordinal so a wrong route word that
// lands there is memory-safe (a real call into finalized RX code) and records
// the keyed-padding reason; it RETURNS (no longjmp), and the safe keyed host
// API reports such a call as trapped (engine.cpp). A hidden-aggregate (struct
// return) call site gets no write to its result slot. On a target with no
// context-register stub the installed target records nothing and returns 0.
//
// The padding target performs NO key comparison (§7.3): it has NO key
// parameter, reads NO route word, and compares NO expected value. Its only
// input is the context pointer. This is the architectural assertion the Red 4
// test invokes: calling ember_keyed_padding_trap sets last_trap to
// KeyedDispatchPadding and never consults a key.
//
// `context_t` is forward-declared here (defined in context.hpp) so this header
// does not pull context.hpp into every module_layout consumer; the stub is
// defined in module_layout.cpp where context.hpp is included.
struct context_t;   // forward decl (src/context.hpp)

// The universal padding-trap entry signature. It matches the host trap-stub
// shape (context_t*, TrapReason, const char*) is NOT it — that is the TrapStub
// the JIT calls. This is the ENTRY POINT installed in the physical dispatch
// table at a padding ordinal: a callable that takes the context pointer (and
// ignores all other ABI argument classes) and returns i64. The i64 return is a
// neutral default for any domain whose callables return a GP scalar; the stub
// records the trap on the context so a host with a checkpoint can recover.
extern "C" int64_t ember_keyed_padding_trap(ember::context_t* ctx) noexcept;

// The address of ember_keyed_padding_trap, as a void*, for setting a record's
// padding_trap_target field. Returns the same pointer each call (the stub is a
// single function). Use this instead of reinterpret_cast in host/test code.
const void* ember_keyed_padding_trap_target() noexcept;

// Is `entry` the runtime padding-trap target? Returns true iff entry is non-null
// and equals ember_keyed_padding_trap_target(). Used by the validator (entry ==
// padding_trap_target => padding descriptor) and by tests to recognize a padding
// target without comparing a key.
bool ember_is_padding_trap_target(const void* entry) noexcept;

// ─── Record builder: assemble a runtime record from a layout plan ────────
// Build an immutable ModuleDispatchRecord view over host-owned storage from a
// Red 3 ModuleLayoutPlan. The caller owns `storage`, `routes`, `domains`,
// `descriptors`, and `allowlist` (this helper fills them from the plan and
// returns a record that borrows them; the caller must keep them alive for the
// record's lifetime). The physical slot storage is populated with the encoded
// entry pointers the caller supplies via `real_entry` (per real physical slot)
// and the padding-trap stub at every padding slot — so the record is the §10.4
// publication shape: validation MUST pass before the host publishes it.
//
// `real_entry(physical_slot)` returns the non-null finalized entry pointer for
// a REAL physical slot; padding slots are filled with ember_keyed_padding_trap.
// Returns the filled-out record (the borrows point at the caller's vectors).
//
// The record NEVER stores the route word: the plan's domains/salts are key-
// independent (§8.4); only the entry PLACEMENT reflects the build key, and the
// resolver re-derives the physical index from the per-call route word.
struct RecordBuilderStorage {
    std::vector<std::atomic<void*>> storage;        // physical slot storage
    std::vector<LogicalRoute> routes;               // indexed by logical_slot
    std::vector<DispatchDomain> domains;            // domain descriptors
    std::vector<PhysicalEntryDescriptor> descriptors; // indexed by physical_slot
    std::vector<uint8_t> allowlist;                 // ceil(logical_slot_count/8)
    // K5: host-recorded per-logical-slot entry shapes (engine.hpp
    // record_entry_shapes). Input to assemble_identity_dispatch_record, which
    // copies them onto the identity routes and preserves this vector across
    // re-assembly. Empty = no shapes recorded: every route is then unrecorded
    // and the safe keyed host API refuses to enter it.
    std::vector<EntryShape> entry_shapes;
};

// Build the storage + a record view from a plan. `real_entry` is invoked once
// per REAL physical slot to obtain its non-null finalized entry pointer;
// padding slots are filled with ember_keyed_padding_trap. Returns the record
// (borrowing st's vectors). On a malformed plan or a null real_entry, returns a
// structured ExtensionError and leaves st untouched.
ExtensionResult<ModuleDispatchRecord> build_module_dispatch_record(
    RecordBuilderStorage& st,
    const ModuleLayoutPlan& plan,
    const std::function<void*(uint32_t physical_slot)>& real_entry) noexcept;

// ─── Deterministic derivations (exposed for oracle cross-checking) ───────
// Fold a BuildKeyView into a deterministic route word (pinned FNV-1a 64-bit
// over the key bytes; NOT std::hash). Empty input folds to the FNV-1a offset
// basis (a non-zero route word).
uint64_t derive_route_word(BuildKeyView key) noexcept;

// Derive a public, deterministic per-domain salt from the domain identity
// (§8.4). Canonical byte serialization (length-prefixed LE fields, field-by-
// field — NOT a native struct memcpy) folded through pinned FNV-1a 64-bit.
// NOT std::hash, NOT a key, NOT a verifier.
uint64_t derive_domain_salt(const std::string& module_id, Visibility visibility,
                            CallingMode calling_mode, uint64_t abi_fingerprint,
                            const std::string& dispatch_domain,
                            uint32_t strategy_version) noexcept;

// ─── KeyedDispatchRegistry: configured immutable strategy factories ──────
// (§5.2). Holds named ModuleLayoutConcept factories. add_factory rejects
// empty names, null factories, and duplicate names WITHOUT replacement.
// create returns a FRESH configured instance each call. list_names returns
// names in deterministic (sorted) order. All errors are structured
// ExtensionError diagnostics.
class KeyedDispatchRegistry {
public:
    using StrategyFactory = std::function<std::unique_ptr<ModuleLayoutConcept>()>;

    // Register a configured factory under `name`. Rejects:
    //   - empty name          -> ExtensionError
    //   - null factory        -> ExtensionError
    //   - duplicate name      -> ExtensionError (WITHOUT replacing the existing
    //                            factory — "duplicates without replacement")
    ExtensionStatus add_factory(const std::string& name, StrategyFactory factory);

    // Create a fresh configured instance for `name`. Unknown name -> structured
    // ExtensionError. Each call returns a distinct instance.
    ExtensionResult<std::unique_ptr<ModuleLayoutConcept>> create(const std::string& name) const;

    // Names in deterministic (sorted) order. Not insertion/unordered order.
    std::vector<std::string> list_names() const;

    // Whether a name is registered.
    bool has(const std::string& name) const;

private:
    // std::map is ordered by key (NOT std::unordered_map), so iteration is
    // deterministic and list_names is sorted by construction.
    std::map<std::string, StrategyFactory> factories_;
};

// Register the implicit-keyed-v1 strategy package into `registry`. Returns the
// registration status (structured diagnostic on failure).
ExtensionStatus register_implicit_keyed_v1(KeyedDispatchRegistry& registry);

} // namespace ember
