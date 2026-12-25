#pragma once
/* NOT AES. A keyed XOR stream that depends on the key and the nonce, so a
 * wrong key or counter handed over by the component shows up as wrong bytes. */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
typedef struct { uint8_t key[16]; } mbedtls_aes_context;
static inline void mbedtls_aes_init(mbedtls_aes_context *c) { memset(c, 0, sizeof(*c)); }
static inline void mbedtls_aes_free(mbedtls_aes_context *c) { (void)c; }
static inline int mbedtls_aes_setkey_enc(mbedtls_aes_context *c, const unsigned char *key, unsigned bits)
{
    memcpy(c->key, key, bits / 8);
    return 0;
}
static inline int mbedtls_aes_crypt_ctr(mbedtls_aes_context *c, size_t len, size_t *nc_off,
                                        unsigned char nonce[16], unsigned char stream[16],
                                        const unsigned char *in, unsigned char *out)
{
    (void)nc_off; (void)stream;
    for (size_t i = 0; i < len; i++) {
        out[i] = (unsigned char)(in[i] ^ c->key[i % 16] ^ nonce[i % 2] ^ (uint8_t)(i * 37));
    }
    return 0;
}
