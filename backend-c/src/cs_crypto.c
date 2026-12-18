#include "cs_crypto.h"
#include "cs_common.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static uint32_t rotr32(uint32_t x, uint32_t n) { return (x >> n) | (x << (32 - n)); }
static uint32_t rotl32(uint32_t x, uint32_t n) { return (x << n) | (x >> (32 - n)); }

static const uint32_t K256[64] = {
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U, 0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
    0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U, 0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
    0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU, 0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
    0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U, 0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
    0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U, 0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
    0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U, 0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
    0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U, 0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
    0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U, 0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U
};

static void sha256_transform(uint32_t state[8], const uint8_t block[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)block[i * 4] << 24) |
               ((uint32_t)block[i * 4 + 1] << 16) |
               ((uint32_t)block[i * 4 + 2] << 8) |
               ((uint32_t)block[i * 4 + 3]);
    }
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    uint32_t e = state[4], f = state[5], g = state[6], h = state[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t temp1 = h + S1 + ch + K256[i] + w[i];
        uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t temp2 = S0 + maj;
        h = g; g = f; f = e; e = d + temp1;
        d = c; c = b; b = a; a = temp1 + temp2;
    }
    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
    state[4] += e; state[5] += f; state[6] += g; state[7] += h;
}

void cs_sha256_bytes(const uint8_t *data, size_t len, uint8_t out_hash[32]) {
    if (!out_hash) return;
    if (!data) len = 0;
    uint32_t state[8] = {
        0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
        0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U
    };
    uint8_t buf[64];
    size_t idx = 0;
    for (size_t i = 0; i < len; i++) {
        buf[idx++] = data[i];
        if (idx == 64) {
            sha256_transform(state, buf);
            idx = 0;
        }
    }
    buf[idx++] = 0x80;
    if (idx > 56) {
        while (idx < 64) buf[idx++] = 0x00;
        sha256_transform(state, buf);
        idx = 0;
    }
    while (idx < 56) buf[idx++] = 0x00;
    uint64_t bit_len = (uint64_t)len * 8ULL;
    for (int i = 0; i < 8; i++) {
        buf[56 + i] = (uint8_t)((bit_len >> ((7 - i) * 8)) & 0xffU);
    }
    sha256_transform(state, buf);
    for (int i = 0; i < 8; i++) {
        out_hash[i * 4 + 0] = (uint8_t)((state[i] >> 24) & 0xffU);
        out_hash[i * 4 + 1] = (uint8_t)((state[i] >> 16) & 0xffU);
        out_hash[i * 4 + 2] = (uint8_t)((state[i] >> 8) & 0xffU);
        out_hash[i * 4 + 3] = (uint8_t)(state[i] & 0xffU);
    }
}

void cs_sha256_hex(const char *input, char out_hex[65]) {
    static const char HEX[] = "0123456789abcdef";
    uint8_t digest[32];
    const uint8_t *bytes = (const uint8_t *)(input ? input : "");
    size_t len = input ? strlen(input) : 0;
    cs_sha256_bytes(bytes, len, digest);
    for (int i = 0; i < 32; i++) {
        out_hex[i * 2] = HEX[(digest[i] >> 4) & 0x0f];
        out_hex[i * 2 + 1] = HEX[digest[i] & 0x0f];
    }
    out_hex[64] = '\0';
}

static void sha1_transform(uint32_t state[5], const uint8_t block[64]) {
    uint32_t w[80];
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)block[i * 4] << 24) |
               ((uint32_t)block[i * 4 + 1] << 16) |
               ((uint32_t)block[i * 4 + 2] << 8) |
               ((uint32_t)block[i * 4 + 3]);
    }
    for (int i = 16; i < 80; i++) {
        w[i] = rotl32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    }
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3], e = state[4];
    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20) {
            f = (b & c) | ((~b) & d);
            k = 0x5a827999U;
        } else if (i < 40) {
            f = b ^ c ^ d;
            k = 0x6ed9eba1U;
        } else if (i < 60) {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8f1bbcdcU;
        } else {
            f = b ^ c ^ d;
            k = 0xca62c1d6U;
        }
        uint32_t temp = rotl32(a, 5) + f + e + k + w[i];
        e = d; d = c; c = rotl32(b, 30); b = a; a = temp;
    }
    state[0] += a; state[1] += b; state[2] += c; state[3] += d; state[4] += e;
}

void cs_sha1_bytes(const uint8_t *data, size_t len, uint8_t out_hash[20]) {
    if (!out_hash) return;
    if (!data) len = 0;
    uint32_t state[5] = {
        0x67452301U, 0xefcdab89U, 0x98badcfeU, 0x10325476U, 0xc3d2e1f0U
    };
    uint8_t buf[64];
    size_t idx = 0;
    for (size_t i = 0; i < len; i++) {
        buf[idx++] = data[i];
        if (idx == 64) {
            sha1_transform(state, buf);
            idx = 0;
        }
    }
    buf[idx++] = 0x80;
    if (idx > 56) {
        while (idx < 64) buf[idx++] = 0x00;
        sha1_transform(state, buf);
        idx = 0;
    }
    while (idx < 56) buf[idx++] = 0x00;
    uint64_t bit_len = (uint64_t)len * 8ULL;
    for (int i = 0; i < 8; i++) {
        buf[56 + i] = (uint8_t)((bit_len >> ((7 - i) * 8)) & 0xffU);
    }
    sha1_transform(state, buf);
    for (int i = 0; i < 5; i++) {
        out_hash[i * 4 + 0] = (uint8_t)((state[i] >> 24) & 0xffU);
        out_hash[i * 4 + 1] = (uint8_t)((state[i] >> 16) & 0xffU);
        out_hash[i * 4 + 2] = (uint8_t)((state[i] >> 8) & 0xffU);
        out_hash[i * 4 + 3] = (uint8_t)(state[i] & 0xffU);
    }
}

size_t cs_base64_encode(const uint8_t *src, size_t len, char *dst, size_t dst_cap) {
    static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    if (!dst || dst_cap == 0) return 0;
    if (!src && len > 0) {
        dst[0] = '\0';
        return 0;
    }
    size_t out_idx = 0;
    for (size_t i = 0; i < len; i += 3) {
        if (out_idx + 5 > dst_cap) break;
        uint32_t b0 = src[i];
        uint32_t b1 = (i + 1 < len) ? src[i + 1] : 0;
        uint32_t b2 = (i + 2 < len) ? src[i + 2] : 0;
        uint32_t trip = (b0 << 16) | (b1 << 8) | b2;
        dst[out_idx++] = B64[(trip >> 18) & 0x3f];
        dst[out_idx++] = B64[(trip >> 12) & 0x3f];
        dst[out_idx++] = (i + 1 < len) ? B64[(trip >> 6) & 0x3f] : '=';
        dst[out_idx++] = (i + 2 < len) ? B64[trip & 0x3f] : '=';
    }
    dst[out_idx] = '\0';
    return out_idx;
}

static int b64_val(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

int cs_base64_decode(const char *src, uint8_t *dst, size_t dst_cap, size_t *out_len) {
    if (!src || !dst) return -1;
    size_t slen = strlen(src);
    size_t oi = 0;
    uint32_t buf = 0;
    int bits = 0;
    for (size_t i = 0; i < slen; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == '=') break;
        int v = b64_val(c);
        if (v < 0) continue;
        buf = (buf << 6) | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (oi >= dst_cap) return -1;
            dst[oi++] = (uint8_t)((buf >> bits) & 0xffU);
        }
    }
    if (out_len) *out_len = oi;
    return 0;
}

static void secure_zero(void *ptr, size_t len) {
    volatile unsigned char *p = (volatile unsigned char *)ptr;
    while (len--) *p++ = 0;
}

bool cs_random_hex(size_t byte_len, char *out_hex, size_t out_cap) {
    static const char HEX[] = "0123456789abcdef";
    if (!out_hex || byte_len == 0 || byte_len > (SIZE_MAX - 1) / 2 || out_cap < byte_len * 2 + 1) {
        return false;
    }
    uint8_t *buf = (uint8_t *)malloc(byte_len);
    if (!buf) return false;
    int fd = open("/dev/urandom", O_RDONLY);
    size_t read_total = 0;
    if (fd >= 0) {
        while (read_total < byte_len) {
            ssize_t r = read(fd, buf + read_total, byte_len - read_total);
            if (r < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (r == 0) break;
            read_total += (size_t)r;
        }
        close(fd);
    }
    if (read_total < byte_len) {
        CS_LOGW("crypto", "/dev/urandom short read (%zu/%zu), mixing monotonic fallback entropy",
                read_total, byte_len);
        uint64_t seed = cs_monotonic_us() ^ ((uint64_t)getpid() << 16);
        for (size_t i = read_total; i < byte_len; i++) {
            seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
            buf[i] = (uint8_t)((seed >> 32) & 0xffU);
        }
    }
    for (size_t i = 0; i < byte_len; i++) {
        out_hex[i * 2] = HEX[(buf[i] >> 4) & 0x0f];
        out_hex[i * 2 + 1] = HEX[buf[i] & 0x0f];
    }
    out_hex[byte_len * 2] = '\0';
    secure_zero(buf, byte_len);
    free(buf);
    return true;
}

bool cs_constant_time_eq(const char *a, const char *b) {
    if (!a || !b) return false;
    size_t la = strlen(a);
    size_t lb = strlen(b);
    if (la != lb) return false;
    unsigned char diff = 0;
    for (size_t i = 0; i < la; i++) {
        diff |= (unsigned char)(a[i] ^ b[i]);
    }
    return diff == 0;
}

bool cs_hash_password(const char *password, char *out_stored, size_t out_cap) {
    if (!password || !out_stored || out_cap < 98) return false;
    char salt[33];
    if (!cs_random_hex(16, salt, sizeof(salt))) return false;
    size_t pass_len = strlen(password);
    size_t msg_len = 32 + 1 + pass_len;
    char *msg = (char *)malloc(msg_len + 1);
    if (!msg) {
        secure_zero(salt, sizeof(salt));
        return false;
    }
    memcpy(msg, salt, 32);
    msg[32] = ':';
    memcpy(msg + 33, password, pass_len + 1);
    char digest[65];
    cs_sha256_hex(msg, digest);
    secure_zero(msg, msg_len);
    free(msg);
    snprintf(out_stored, out_cap, "%s:%s", salt, digest);
    secure_zero(salt, sizeof(salt));
    secure_zero(digest, sizeof(digest));
    return true;
}

bool cs_verify_password(const char *password, const char *stored) {
    if (!password || !stored) return false;
    const char *colon = strchr(stored, ':');
    if (!colon || colon == stored) return false;
    size_t salt_len = (size_t)(colon - stored);
    const char *expected = colon + 1;
    if (strlen(expected) != 64) return false;
    size_t pass_len = strlen(password);
    size_t msg_len = salt_len + 1 + pass_len;
    char *msg = (char *)malloc(msg_len + 1);
    if (!msg) return false;
    memcpy(msg, stored, salt_len);
    msg[salt_len] = ':';
    memcpy(msg + salt_len + 1, password, pass_len + 1);
    char actual[65];
    cs_sha256_hex(msg, actual);
    secure_zero(msg, msg_len);
    free(msg);
    bool match = cs_constant_time_eq(actual, expected);
    secure_zero(actual, sizeof(actual));
    return match;
}
