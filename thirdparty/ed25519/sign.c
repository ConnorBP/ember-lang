#include "ed25519.h"
#include "sha512.h"
#include "ge.h"
#include "sc.h"


/* ember patch (F142 / TC72, see EMBER_NOTES.md): zero a buffer that held
   secret material. The volatile pointer keeps the compiler from eliding the
   stores as dead (they are the last writes before the object goes out of
   scope). */
static void ember_wipe(void *p, size_t n) {
    volatile unsigned char *v = (volatile unsigned char *) p;
    while (n--) {
        *v++ = 0;
    }
}


void ed25519_sign(unsigned char *signature, const unsigned char *message, size_t message_len, const unsigned char *public_key, const unsigned char *private_key) {
    sha512_context hash;
    unsigned char hram[64];
    unsigned char r[64];
    ge_p3 R;


    sha512_init(&hash);
    sha512_update(&hash, private_key + 32, 32);
    sha512_update(&hash, message, message_len);
    sha512_final(&hash, r);

    sc_reduce(r);
    ge_scalarmult_base(&R, r);
    ge_p3_tobytes(signature, &R);

    sha512_init(&hash);
    sha512_update(&hash, signature, 32);
    sha512_update(&hash, public_key, 32);
    sha512_update(&hash, message, message_len);
    sha512_final(&hash, hram);

    sc_reduce(hram);
    sc_muladd(signature + 32, hram, private_key, r);

    /* ember patch (F142 / TC72): r is the secret per-message nonce (with S and
       hram it yields the private scalar), hram is its challenge, `hash` holds
       SHA-512 state that absorbed the secret nonce prefix, and R holds the
       projective intermediate of the nonce multiplication (only its affine
       encoding, signature[0..32], is public). Wipe all four before returning. */
    ember_wipe(r, sizeof r);
    ember_wipe(hram, sizeof hram);
    ember_wipe(&hash, sizeof hash);
    ember_wipe(&R, sizeof R);
}


/* ember addition (F82 / TC71, see EMBER_NOTES.md): returns 1 iff
   private_key[0..32] is an RFC 8032-clamped scalar (as ed25519_create_keypair
   emits) AND public_key is [s]B for that scalar; else 0. The comparison is
   constant time. Signing under a public key that is not the private key's own
   reveals the private scalar (orlp hashes the CALLER's public key into the
   challenge while the nonce depends only on private_key[32..64] and the
   message), so a misuse-resistant signer checks this first. */
int ed25519_ember_key_pair_ok(const unsigned char *public_key, const unsigned char *private_key) {
    ge_p3 A;
    unsigned char derived[32];
    unsigned char diff = 0;
    size_t i;
    int clamped = ((private_key[0] & 7) == 0) &
                  ((private_key[31] & 0x80) == 0) &
                  ((private_key[31] & 0x40) != 0);

    ge_scalarmult_base(&A, private_key);
    ge_p3_tobytes(derived, &A);
    for (i = 0; i < 32; ++i) {
        diff |= (unsigned char) (derived[i] ^ public_key[i]);
    }
    ember_wipe(&A, sizeof A);
    ember_wipe(derived, sizeof derived);
    return clamped & (diff == 0);
}


/* ember addition (F82 / TC71): ed25519_sign behind ed25519_ember_key_pair_ok,
   with the result verified under public_key before it is released. Returns 1
   and fills `signature` on success; on any failure returns 0 and leaves all
   64 bytes of `signature` zero. */
int ed25519_ember_sign_checked(unsigned char *signature, const unsigned char *message, size_t message_len, const unsigned char *public_key, const unsigned char *private_key) {
    if (!ed25519_ember_key_pair_ok(public_key, private_key)) {
        ember_wipe(signature, 64);
        return 0;
    }
    ed25519_sign(signature, message, message_len, public_key, private_key);
    if (!ed25519_verify(signature, message, message_len, public_key)) {
        ember_wipe(signature, 64);
        return 0;
    }
    return 1;
}
