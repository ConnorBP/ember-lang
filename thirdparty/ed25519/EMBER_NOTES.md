# ed25519 — ember notes (F2 .em content authentication)

This directory vendors a small, self-contained Ed25519 implementation that ember
links to sign/verify `.em` modules (F2, `docs/spec/SPEC_AUDIT_2026-07-10.md` F2:
signed raw-x86 `.em` — Ed25519 over the `.em` content, verified before
`alloc_executable_rw`).

## Provenance

Vendored verbatim from **orlp/ed25519** (https://github.com/orlp/ed25519), the
portable public-domain Ed25519 by Orson Peters. The C sources (`fe.c`, `ge.c`,
`sc.c`, `sha512.c`, `keypair.c`, `sign.c`, `verify.c`, `add_scalar.c`,
`key_exchange.c`, and their headers) are unchanged except for the ember
patches listed under "Local patches" below. See `license.txt` (the
zlib-style public-domain release) and `readme.md` (the upstream README — note the
lowercase `readme.md`; on case-insensitive filesystems a separate `README.md`
collides with it, so these ember notes live in `EMBER_NOTES.md`).

## Local patches

Patches 1 and 2 are in `sign.c` (plus their declarations in `ed25519.h`), patch 3 is in
`verify.c`; every other file is as vendored.

1. **Secret wipe in `ed25519_sign` (F142 / TC72).** Before returning,
   `ed25519_sign` zeroes its secret temporaries with a volatile byte loop
   (`ember_wipe`): the nonce `r[64]`, the challenge `hram[64]`, the
   `sha512_context hash` (it absorbed the secret nonce prefix), and the
   `ge_p3 R` nonce-multiplication intermediate. The signature bytes are
   unchanged (the RFC 8032 test vector 1 known-answer check in
   `examples/em_redteam_audit_test.cpp` pins them).
2. **Misuse-resistant signing (F82 / TC71).** New
   `ed25519_ember_key_pair_ok(pub, priv)` returns 1 only when `priv[0..32]` is
   an RFC 8032-clamped scalar (`(priv[0] & 7) == 0`, `(priv[31] & 0x80) == 0`,
   `(priv[31] & 0x40) != 0`) and `pub == [s]B` (constant-time compare). New
   `ed25519_ember_sign_checked(...)` signs only after that check, verifies the
   result under `pub`, and on any failure returns 0 with all 64 signature bytes
   zero. orlp hashes the CALLER's `pub` into the challenge while the nonce
   depends only on `priv[32..64]` and the message, so signing one message under
   two different pubs (a stale pub, `priv[32..64]` passed as the pub, a NaCl
   `seed||pk` buffer passed as priv) would reveal the private scalar.
   `ember::ed25519::sign` (in `ed25519_ember.hpp`) calls the checked signer and
   returns `bool`.
3. **Canonical signatures in `ed25519_verify`.** The scalar half of a signature (bytes
   32..63) must be below the group order L (RFC 8032 section 5.1.7), so a signature has
   one encoding. `examples/em_redteam_audit_test.cpp` checks it.

## Key layout (orlp expanded private key)

`priv = clamp(SHA-512(seed)[0..32]) || SHA-512(seed)[32..64]`. Both halves are
secret (the second is the deterministic nonce prefix), `priv` contains **no**
public key, and it is **not** the NaCl/libsodium `seed||pk` layout. No part of
it may be published or used as a key id.

## What ember uses

Only `ed25519_ember_sign_checked` (through `ember::ed25519::sign`, which wraps
the upstream `ed25519_sign`) / `ed25519_ember_key_pair_ok` / `ed25519_verify` /
`ed25519_create_keypair` (the standard sign/verify/keygen surface plus the two
checked helpers above). `add_scalar` and `key_exchange` ship in the lib for
completeness but are not called by ember. The C++ wrapper
`ed25519_ember.hpp` gives ember a clean `std::array<uint8_t,32/64>` surface
(`PubKey`, `PrivKey`, `Sig`, `keypair_from_seed`, `sign`, `verify`).

## ED25519_NO_SEED — why `seed.c` is excluded

`seed.c` (the CSPRNG `ed25519_create_seed`) is **excluded** from the build via
`-DED25519_NO_SEED` (see `CMakeLists.txt`). Two reasons:

1. **Portability.** `seed.c` uses `wincrypt.h` (`CryptAcquireContext` /
   `CryptGenRandom`) on Windows — a platform coupling the F2 audit asked ember to
   avoid (ember is meant to be portable; the build uses no crypto lib). Excluding
   it keeps ember dependency-free and cross-platform.
2. **Reproducibility.** The F2 test harness (`examples/em_signed_test.cpp`) needs
   a **deterministic** 32-byte seed so the tamper test is reproducible. A CSPRNG
   seed would make the test non-deterministic.

Production hosts that want a CSPRNG seed provide their own 32-byte seed to
`ember::ed25519::keypair_from_seed` (the wrapper's `keypair_from_seed` calls
`ed25519_create_keypair`, which is the deterministic keygen that hashes the seed
with SHA-512 — no CSPRNG needed inside the lib). The signing key (seed / expanded
priv) stays **OFF the host**; the host gets only the 32-byte verification public
key.

## "Ed25519 over SHA-256" — the scheme note

The F2 audit (`docs/spec/SPEC_AUDIT_2026-07-10.md` F2) says "Ed25519 over
SHA-256." Standard Ed25519 (RFC 8032) signs the message bytes directly
(PureEdDSA) and uses **SHA-512** as its INTERNAL hash as part of the EdDSA
construction — there is no separate SHA-256 pass. A "SHA-256-prehashed Ed25519"
would be a non-standard variant no off-the-shelf keypair/tool verifies, and
would buy nothing here (the vendored impl already hashes the full message into
the signature). The audit's "over SHA-256" is read as "**cryptographic content
authentication via Ed25519 over the `.em` content**" (a real hash, not the FNV1a
identity hash the v2/v3 build_id/abi_hash is). The implementation signs the
canonical content byte range directly; the scheme's internal hash is SHA-512
per the standard. See `ed25519_ember.hpp` and the F2 commit message.
