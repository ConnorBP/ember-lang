// key_provider.cpp — Red 5 (plan_IMPLICIT_ENVIRONMENTAL_KEYED_DISPATCH.md
// §6.1): the DispatchKeyAdapter route-word fold.
//
// The adapter folds the provider's 32-byte derived material + the
// (domain, module, strategy_version) identity into ONE 64-bit route word via a
// pinned FNV-1a 64-bit over a canonical little-endian byte serialization. NOT
// std::hash, NOT a native struct memcpy, NOT unordered-container iteration.
// The root machine material stays inside the provider; the adapter only folds
// the derived 32 bytes (§6.1: "folds route output only after deriving 256-bit
// material").

#include "key_provider.hpp"

#include <cstdint>
#include <string>

namespace ember {

namespace {

// ─── Pinned FNV-1a 64-bit (the non-std::hash family dispatch_abi.cpp /
// module_layout.cpp / seed_derivation.cpp use) ────────────────────────────
inline constexpr uint64_t kFnv1aOffset = 0xcbf29ce484222325ULL;
inline constexpr uint64_t kFnv1aPrime  = 0x100000001b3ULL;

inline uint64_t fnv1a64(const uint8_t* data, size_t n, uint64_t h) {
    for (size_t i = 0; i < n; ++i) {
        h ^= static_cast<uint64_t>(data[i]);
        h *= kFnv1aPrime;
    }
    return h;
}

// Incremental canonical serialization: each field is folded straight into the
// running FNV-1a state (byte-identical to hashing the concatenated LE
// serialization), so the provider material is never copied into a buffer.
inline uint64_t fold_u32_le(uint64_t h, uint32_t v) {
    uint8_t b[4];
    for (int i = 0; i < 4; ++i) b[i] = static_cast<uint8_t>((v >> (8 * i)) & 0xFF);
    return fnv1a64(b, sizeof(b), h);
}
inline uint64_t fold_lpref_str(uint64_t h, std::string_view s) {
    h = fold_u32_le(h, static_cast<uint32_t>(s.size()));
    return fnv1a64(reinterpret_cast<const uint8_t*>(s.data()), s.size(), h);
}

} // namespace

void secure_zero(void* p, size_t n) noexcept {
    if (!p || n == 0) return;
    // Volatile stores are observable side effects the optimizer may not elide
    // (portable across MinGW / clang / gcc / Emscripten without pulling in
    // <windows.h> or relying on explicit_bzero / memset_s availability); the
    // empty asm with a memory clobber additionally pins the stores before any
    // later free/reuse of the buffer.
    volatile uint8_t* vp = static_cast<volatile uint8_t*>(p);
    for (size_t i = 0; i < n; ++i) vp[i] = 0;
#if (defined(__GNUC__) || defined(__clang__)) && !defined(__EMSCRIPTEN__)
    __asm__ __volatile__("" : : "r"(p) : "memory");
#endif
}

ExtensionResult<uint64_t> DispatchKeyAdapter::route_word(const ModuleId& module,
                                                         uint32_t strategy_version,
                                                         std::string_view purpose) const {
    if (!provider_) {
        return make_extension_result_error<uint64_t>(
            "ember-keyed-dispatch", "adapter", "null provider");
    }
    // Derive 256-bit material for the (domain, public-context) request. The
    // public context is empty here — the (module, strategy_version, purpose)
    // identity is folded below; the provider's root machine material is the
    // load-bearing input. A provider failure propagates as a structured error.
    DerivationRequest req;
    req.domain = purpose;
    req.public_context = nullptr;
    req.public_context_size = 0;
    auto mat = provider_->derive(req);
    if (!mat) {
        return ExtensionResult<uint64_t>{std::move(mat.error.value())};
    }
    // Canonical byte serialization: domain || module.name || module.version ||
    // strategy_version || the 32 derived bytes. Field-by-field little-endian,
    // length-prefixed strings. NOT a native struct memcpy. Folded
    // incrementally (bit-identical to hashing the concatenation) so the
    // derived material is never copied into a heap buffer (F142); the local
    // copy returned by the provider is wiped before returning.
    uint64_t word = kFnv1aOffset;
    word = fold_lpref_str(word, purpose);
    word = fold_lpref_str(word, module.name);
    word = fold_u32_le(word, module.version);
    word = fold_u32_le(word, strategy_version);
    word = fnv1a64(mat.value->data(), 32, word);
    secure_zero(mat.value->data(), mat.value->size());
    return make_extension_result_ok(word);
}

} // namespace ember
