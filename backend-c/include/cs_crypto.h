#ifndef CS_CRYPTO_H
#define CS_CRYPTO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void cs_sha256_bytes(const uint8_t *data, size_t len, uint8_t out_hash[32]);
void cs_sha256_hex(const char *input, char out_hex[65]);
void cs_sha1_bytes(const uint8_t *data, size_t len, uint8_t out_hash[20]);

size_t cs_base64_encode(const uint8_t *src, size_t len, char *dst, size_t dst_cap);
int cs_base64_decode(const char *src, uint8_t *dst, size_t dst_cap, size_t *out_len);

bool cs_random_hex(size_t byte_len, char *out_hex, size_t out_cap);
bool cs_hash_password(const char *password, char *out_stored, size_t out_cap);
bool cs_verify_password(const char *password, const char *stored);
bool cs_constant_time_eq(const char *a, const char *b);

#ifdef __cplusplus
}
#endif

#endif /* CS_CRYPTO_H */
