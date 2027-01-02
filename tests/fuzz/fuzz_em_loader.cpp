// fuzz_em_loader.cpp — libFuzzer harness for the .em binary module loader.
//
// The .em loader (em_loader.cpp load_em_bytes) deserializes untrusted binary
// input — the #1 attack surface for ember. This harness feeds arbitrary bytes
// and asserts the loader either cleanly loads or cleanly rejects (no crash,
// no abort, no uncaught exception). The safety::DepthGuard + RSS cap protect
// against unbounded recursion/memory; the fuzzer catches any input that slips
// past them.
//
// Build (Linux/CI with libFuzzer):
//   clang++ -O1 -g -fsanitize=fuzzer,address \
//     -I src fuzz_em_loader.cpp -L build_fuzz -lember -lember_frontend \
//     -o fuzz_em_loader
//   ./fuzz_em_loader -max_total_time=60 -max_len=65536
//
// Build (Windows — no libFuzzer; use the batch harness driver instead):
//   See tests/fuzz/fuzz_batch_driver.cpp, which links THIS file (built with
//   EMBER_FUZZ_NO_LIBFUZZER_ENTRY) and calls ember_fuzz_em_loader_one.
#include "fuzz_harnesses.hpp"
#include "../src/em_loader.hpp"
#include "../src/safety.hpp"
#include "../thirdparty/ed25519/ed25519_ember.hpp"

#include <array>
#include <cstdint>
#include <cstddef>
#include <cstring>

// Never called: the loaded code is not executed, the trap stub only has to be
// a non-null code address for the guard re-emit.
static void fuzz_trap_stub_never_called() {}

int ember_fuzz_em_loader_one(const uint8_t* data, size_t size) {
    // Try to load the arbitrary bytes as a .em module. We pass no registry,
    // no native bindings and no raw code. The loader should
    // return false with a categorized error message for any malformed input,
    // or true for a valid .em. Either way: no crash.
    ember::EmLoadPolicy policy{0, false};
    policy.allow_unsigned_ir = true;   // or nothing behind the version word would be read
    // Accept identity-mode V6 so the fuzzer reaches the V6 metadata/slot
    // validation and staging paths (a null EmV6HostCaps rejects every V6
    // module up front).
    ember::EmV6HostCaps v6caps;
    v6caps.blob_v2_re_emit = true;
    v6caps.registered_strategies.push_back({"implicit-keyed-v1", 1u});
    v6caps.allow_identity_mode = true;
    v6caps.supports_all_abi_domains = true;
    {
        ember::LoadedModule out;
        std::string err;
        ember::load_em_bytes(data, size, out, &err, nullptr, nullptr, nullptr, &policy, &v6caps);
    }
    // Keyed V6 host caps: reaches the keyed topology validation (unique
    // physical placement, padding descriptors, logical-slot call space) and
    // the keyed dispatch-record build.
    {
        ember::EmV6HostCaps keyed = v6caps;
        keyed.keyed_dispatch_runtime = true;
        keyed.allow_keyed_mode = true;
        ember::LoadedModule out;
        std::string err;
        ember::load_em_bytes(data, size, out, &err, nullptr, nullptr, nullptr, &policy, &keyed);
    }
    // Signed-only mode (non-empty keyring): the loader must authenticate the
    // raw bytes BEFORE parsing them (F141); every input here either fails the
    // pre-parse signature check or (vanishingly unlikely) verifies.
    {
        static const ember::ed25519::PubKey trusted = [] {
            std::array<uint8_t, 32> seed{};
            for (size_t i = 0; i < seed.size(); ++i) seed[i] = uint8_t(0x5A ^ i);
            ember::ed25519::PubKey pub{};
            ember::ed25519::PrivKey priv{};
            ember::ed25519::keypair_from_seed(seed, pub, priv);
            return pub;
        }();
        ember::EmVerifyPolicy verify;
        verify.trusted_keys.push_back(trusted);
        ember::EmLoadPolicy raw{0, true};
        ember::LoadedModule out;
        std::string err;
        ember::load_em_bytes(data, size, out, &err, nullptr, nullptr, &verify, &raw, &v6caps);
    }
    // Context-register guards (F124 / R1): reaches the guard normalization
    // (canonicalize_guards) and the live try/catch re-emit. The loaded code is
    // never executed here, so the trap stub only has to be a non-null address.
    {
        ember::EmLoadPolicy guarded{0, false};
        guarded.allow_unsigned_ir = true;
        guarded.context_reg_guards = true;
        guarded.trap_stub = reinterpret_cast<void*>(&fuzz_trap_stub_never_called);
        ember::LoadedModule out;
        std::string err;
        ember::load_em_bytes(data, size, out, &err, nullptr, nullptr, nullptr, &guarded, &v6caps);
    }
    return 0;
}

#ifndef EMBER_FUZZ_NO_LIBFUZZER_ENTRY
extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    return ember_fuzz_em_loader_one(data, size);
}
#endif
