#include "cs_jpeg_sw.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint8_t *data;
    size_t size;
    size_t cap;
    uint32_t bitbuf;
    int bitcnt;
    bool oom;
} cs_jbuf_t;

typedef struct {
    uint16_t code[256];
    uint8_t len[256];
} cs_dht_lut_t;

static void jbuf_reserve(cs_jbuf_t *jb, size_t extra) {
    if (jb->oom) return;
    if (jb->size + extra <= jb->cap) return;
    size_t ncap = jb->cap ? jb->cap : 16384;
    while (ncap < jb->size + extra) {
        if (ncap > SIZE_MAX / 2) {
            jb->oom = true;
            return;
        }
        ncap *= 2;
    }
    uint8_t *nd = (uint8_t *)realloc(jb->data, ncap);
    if (!nd) {
        jb->oom = true;
        return;
    }
    jb->data = nd;
    jb->cap = ncap;
}

static void jbuf_put_u8(cs_jbuf_t *jb, uint8_t b) {
    jbuf_reserve(jb, 1);
    if (jb->oom) return;
    jb->data[jb->size++] = b;
}

static void jbuf_put_u16(cs_jbuf_t *jb, uint16_t v) {
    jbuf_put_u8(jb, (uint8_t)((v >> 8) & 0xffU));
    jbuf_put_u8(jb, (uint8_t)(v & 0xffU));
}

static void jbuf_put_bytes(cs_jbuf_t *jb, const uint8_t *src, size_t n) {
    jbuf_reserve(jb, n);
    if (jb->oom || !n) return;
    memcpy(jb->data + jb->size, src, n);
    jb->size += n;
}

static void jbuf_put_bits(cs_jbuf_t *jb, uint32_t bits, int nbits) {
    if (jb->oom || nbits <= 0) return;
    uint32_t mask = (nbits >= 32) ? 0xffffffffU : ((1U << nbits) - 1U);
    jb->bitbuf = (jb->bitbuf << nbits) | (bits & mask);
    jb->bitcnt += nbits;
    while (jb->bitcnt >= 8) {
        jb->bitcnt -= 8;
        uint8_t byte = (uint8_t)((jb->bitbuf >> jb->bitcnt) & 0xffU);
        jbuf_put_u8(jb, byte);
        if (byte == 0xffU) {
            jbuf_put_u8(jb, 0x00U);
        }
    }
}

static void jbuf_flush_bits(cs_jbuf_t *jb) {
    if (jb->oom) return;
    if (jb->bitcnt > 0) {
        int pad = 8 - jb->bitcnt;
        jbuf_put_bits(jb, (1U << pad) - 1U, pad);
    }
    jb->bitbuf = 0;
    jb->bitcnt = 0;
}

static void build_dht_lut(const uint8_t bits[16], const uint8_t *vals, cs_dht_lut_t *lut) {
    memset(lut, 0, sizeof(*lut));
    uint32_t code = 0;
    int idx = 0;
    for (int len = 1; len <= 16; len++) {
        int cnt = bits[len - 1];
        for (int i = 0; i < cnt; i++) {
            uint8_t sym = vals[idx++];
            lut->code[sym] = (uint16_t)code;
            lut->len[sym] = (uint8_t)len;
            code++;
        }
        code <<= 1;
    }
}

static int bit_length_u32(uint32_t v) {
    int n = 0;
    while (v > 0U) {
        n++;
        v >>= 1;
    }
    return n;
}

static void encode_block(cs_jbuf_t *jb, float block[64], const float fdtbl[64],
                         int *dc_pred, const cs_dht_lut_t *dc_lut, const cs_dht_lut_t *ac_lut) {
    static const uint8_t zigzag[64] = {
         0,  1,  8, 16,  9,  2,  3, 10,
        17, 24, 32, 25, 18, 11,  4,  5,
        12, 19, 26, 33, 40, 48, 41, 34,
        27, 20, 13,  6,  7, 14, 21, 28,
        35, 42, 49, 56, 57, 50, 43, 36,
        29, 22, 15, 23, 30, 37, 44, 51,
        58, 59, 52, 45, 38, 31, 39, 46,
        53, 60, 61, 54, 47, 55, 62, 63
    };

    /* Pass 1: process rows (AAN FDCT) */
    for (int r = 0; r < 8; r++) {
        float *d = block + r * 8;
        float tmp0 = d[0] + d[7];
        float tmp7 = d[0] - d[7];
        float tmp1 = d[1] + d[6];
        float tmp6 = d[1] - d[6];
        float tmp2 = d[2] + d[5];
        float tmp5 = d[2] - d[5];
        float tmp3 = d[3] + d[4];
        float tmp4 = d[3] - d[4];

        float tmp10 = tmp0 + tmp3;
        float tmp13 = tmp0 - tmp3;
        float tmp11 = tmp1 + tmp2;
        float tmp12 = tmp1 - tmp2;

        d[0] = tmp10 + tmp11;
        d[4] = tmp10 - tmp11;

        float z1 = (tmp12 + tmp13) * 0.707106781f;
        d[2] = tmp13 + z1;
        d[6] = tmp13 - z1;

        tmp10 = tmp4 + tmp5;
        tmp11 = tmp5 + tmp6;
        tmp12 = tmp6 + tmp7;

        float z5 = (tmp10 - tmp12) * 0.382683433f;
        float z2 = 0.541196100f * tmp10 + z5;
        float z4 = 1.306562965f * tmp12 + z5;
        float z3 = tmp11 * 0.707106781f;

        float z11 = tmp7 + z3;
        float z13 = tmp7 - z3;

        d[5] = z13 + z2;
        d[3] = z13 - z2;
        d[1] = z11 + z4;
        d[7] = z11 - z4;
    }

    /* Pass 2: process columns */
    for (int c = 0; c < 8; c++) {
        float *d = block + c;
        float tmp0 = d[0]  + d[56];
        float tmp7 = d[0]  - d[56];
        float tmp1 = d[8]  + d[48];
        float tmp6 = d[8]  - d[48];
        float tmp2 = d[16] + d[40];
        float tmp5 = d[16] - d[40];
        float tmp3 = d[24] + d[32];
        float tmp4 = d[24] - d[32];

        float tmp10 = tmp0 + tmp3;
        float tmp13 = tmp0 - tmp3;
        float tmp11 = tmp1 + tmp2;
        float tmp12 = tmp1 - tmp2;

        d[0]  = tmp10 + tmp11;
        d[32] = tmp10 - tmp11;

        float z1 = (tmp12 + tmp13) * 0.707106781f;
        d[16] = tmp13 + z1;
        d[48] = tmp13 - z1;

        tmp10 = tmp4 + tmp5;
        tmp11 = tmp5 + tmp6;
        tmp12 = tmp6 + tmp7;

        float z5 = (tmp10 - tmp12) * 0.382683433f;
        float z2 = 0.541196100f * tmp10 + z5;
        float z4 = 1.306562965f * tmp12 + z5;
        float z3 = tmp11 * 0.707106781f;

        float z11 = tmp7 + z3;
        float z13 = tmp7 - z3;

        d[40] = z13 + z2;
        d[24] = z13 - z2;
        d[8]  = z11 + z4;
        d[56] = z11 - z4;
    }

    int q[64];
    for (int i = 0; i < 64; i++) {
        float v = block[zigzag[i]] * fdtbl[zigzag[i]];
        if (!isfinite(v)) v = 0.0f;
        int iv = (int)(v >= 0.0f ? (v + 0.5f) : (v - 0.5f));
        if (i == 0) {
            if (iv > 1023) iv = 1023;
            if (iv < -1023) iv = -1023;
        } else {
            if (iv > 1023) iv = 1023;
            if (iv < -1023) iv = -1023;
        }
        q[i] = iv;
    }

    /* DC coefficient (baseline 8-bit max magnitude diff is 11 bits) */
    int diff = q[0] - *dc_pred;
    *dc_pred = q[0];
    if (diff == 0) {
        jbuf_put_bits(jb, dc_lut->code[0], dc_lut->len[0]);
    } else {
        uint32_t mag = (uint32_t)(diff < 0 ? -diff : diff);
        int nb = bit_length_u32(mag);
        if (nb > 11) nb = 11;
        uint32_t bits = (diff < 0) ? ((~mag) & ((1U << nb) - 1U)) : mag;
        jbuf_put_bits(jb, dc_lut->code[nb], dc_lut->len[nb]);
        jbuf_put_bits(jb, bits, nb);
    }

    /* AC coefficients (baseline 8-bit max magnitude is 10 bits) */
    int last_nz = 63;
    while (last_nz > 0 && q[last_nz] == 0) {
        last_nz--;
    }
    if (last_nz == 0) {
        jbuf_put_bits(jb, ac_lut->code[0x00], ac_lut->len[0x00]);
        return;
    }

    int zrun = 0;
    for (int i = 1; i <= last_nz; i++) {
        int ac = q[i];
        if (ac == 0) {
            zrun++;
            continue;
        }
        while (zrun >= 16) {
            jbuf_put_bits(jb, ac_lut->code[0xf0], ac_lut->len[0xf0]);
            zrun -= 16;
        }
        uint32_t mag = (uint32_t)(ac < 0 ? -ac : ac);
        int nb = bit_length_u32(mag);
        if (nb > 10) nb = 10;
        uint8_t sym = (uint8_t)((zrun << 4) | nb);
        uint32_t bits = (ac < 0) ? ((~mag) & ((1U << nb) - 1U)) : mag;
        jbuf_put_bits(jb, ac_lut->code[sym], ac_lut->len[sym]);
        jbuf_put_bits(jb, bits, nb);
        zrun = 0;
    }
    if (last_nz < 63) {
        jbuf_put_bits(jb, ac_lut->code[0x00], ac_lut->len[0x00]);
    }
}

static uint8_t clamp_u8_int(int v) {
    if (v < 0) return 0;
    if (v > 255) return 255;
    return (uint8_t)v;
}

static void sample_ycbcr(const cs_raw_image_t *img, int x, int y,
                         uint8_t *out_y, uint8_t *out_cb, uint8_t *out_cr) {
    int px = x < img->width ? x : (img->width - 1);
    int py = y < img->height ? y : (img->height - 1);
    if (px < 0) px = 0;
    if (py < 0) py = 0;

    int s0 = img->strides[0] > 0 ? img->strides[0]
           : ((img->fmt == CS_PIX_RGB888 || img->fmt == CS_PIX_BGR888) ? img->width * 3 : img->width);
    int s1 = img->strides[1] > 0 ? img->strides[1]
           : (img->fmt == CS_PIX_YUV420P ? (img->width / 2) : img->width);
    int s2 = img->strides[2] > 0 ? img->strides[2] : (img->width / 2);

    if (img->fmt == CS_PIX_NV21) {
        *out_y = img->planes[0][py * s0 + px];
        int uv_off = (py / 2) * s1 + (px & ~1);
        *out_cr = img->planes[1][uv_off];
        *out_cb = img->planes[1][uv_off + 1];
        return;
    }
    if (img->fmt == CS_PIX_NV12) {
        *out_y = img->planes[0][py * s0 + px];
        int uv_off = (py / 2) * s1 + (px & ~1);
        *out_cb = img->planes[1][uv_off];
        *out_cr = img->planes[1][uv_off + 1];
        return;
    }
    if (img->fmt == CS_PIX_YUV420P) {
        *out_y = img->planes[0][py * s0 + px];
        *out_cb = img->planes[1][(py / 2) * s1 + (px / 2)];
        *out_cr = img->planes[2][(py / 2) * s2 + (px / 2)];
        return;
    }

    int r = 0, g = 0, b = 0;
    if (img->fmt == CS_PIX_RGB888) {
        const uint8_t *p = img->planes[0] + py * s0 + px * 3;
        r = p[0]; g = p[1]; b = p[2];
    } else if (img->fmt == CS_PIX_BGR888) {
        const uint8_t *p = img->planes[0] + py * s0 + px * 3;
        b = p[0]; g = p[1]; r = p[2];
    } else if (img->fmt == CS_PIX_RGB888_PLANAR) {
        r = img->planes[0][py * s0 + px];
        g = img->planes[1][py * (img->strides[1] > 0 ? img->strides[1] : img->width) + px];
        b = img->planes[2][py * (img->strides[2] > 0 ? img->strides[2] : img->width) + px];
    } else {
        b = img->planes[0][py * s0 + px];
        g = img->planes[1][py * (img->strides[1] > 0 ? img->strides[1] : img->width) + px];
        r = img->planes[2][py * (img->strides[2] > 0 ? img->strides[2] : img->width) + px];
    }

    *out_y  = clamp_u8_int((( 77 * r + 150 * g +  29 * b + 128) >> 8));
    *out_cb = clamp_u8_int(((-43 * r -  85 * g + 128 * b + 128) >> 8) + 128);
    *out_cr = clamp_u8_int(((128 * r - 107 * g -  21 * b + 128) >> 8) + 128);
}

static void emit_dht_segment(cs_jbuf_t *jb, uint8_t class_id,
                             const uint8_t bits[16], const uint8_t *vals, int val_count) {
    jbuf_put_u16(jb, 0xFFC4U);
    jbuf_put_u16(jb, (uint16_t)(2 + 1 + 16 + val_count));
    jbuf_put_u8(jb, class_id);
    jbuf_put_bytes(jb, bits, 16);
    jbuf_put_bytes(jb, vals, (size_t)val_count);
}

bool cs_jpeg_encode_raw(const cs_raw_image_t *img, int quality,
                        uint8_t **out_jpeg, size_t *out_len) {
    if (out_jpeg) *out_jpeg = NULL;
    if (out_len) *out_len = 0;
    if (!img || !out_jpeg || !out_len || img->width <= 0 || img->height <= 0 ||
        img->width > 8192 || img->height > 8192 || !img->planes[0]) {
        return false;
    }
    if ((img->fmt == CS_PIX_NV12 || img->fmt == CS_PIX_NV21) && !img->planes[1]) return false;
    if ((img->fmt == CS_PIX_YUV420P || img->fmt == CS_PIX_RGB888_PLANAR ||
         img->fmt == CS_PIX_BGR888_PLANAR) && (!img->planes[1] || !img->planes[2])) {
        return false;
    }

    static const uint8_t std_luma_qt[64] = {
        16, 11, 10, 16, 24,  40,  51,  61,
        12, 12, 14, 19, 26,  58,  60,  55,
        14, 13, 16, 24, 40,  57,  69,  56,
        14, 17, 22, 29, 51,  87,  80,  62,
        18, 22, 37, 56, 68, 109, 103,  77,
        24, 35, 55, 64, 81, 104, 113,  92,
        49, 64, 78, 87,103, 121, 120, 101,
        72, 92, 95, 98,112, 100, 103,  99
    };
    static const uint8_t std_chroma_qt[64] = {
        17, 18, 24, 47, 99, 99, 99, 99,
        18, 21, 26, 66, 99, 99, 99, 99,
        24, 26, 56, 99, 99, 99, 99, 99,
        47, 66, 99, 99, 99, 99, 99, 99,
        99, 99, 99, 99, 99, 99, 99, 99,
        99, 99, 99, 99, 99, 99, 99, 99,
        99, 99, 99, 99, 99, 99, 99, 99,
        99, 99, 99, 99, 99, 99, 99, 99
    };
    static const uint8_t zigzag[64] = {
         0,  1,  8, 16,  9,  2,  3, 10,
        17, 24, 32, 25, 18, 11,  4,  5,
        12, 19, 26, 33, 40, 48, 41, 34,
        27, 20, 13,  6,  7, 14, 21, 28,
        35, 42, 49, 56, 57, 50, 43, 36,
        29, 22, 15, 23, 30, 37, 44, 51,
        58, 59, 52, 45, 38, 31, 39, 46,
        53, 60, 61, 54, 47, 55, 62, 63
    };
    static const float aansf[8] = {
        1.0f, 1.387039845f, 1.306562965f, 1.175875602f,
        1.0f, 0.785694958f, 0.541196100f, 0.275899379f
    };

    static const uint8_t dc_luma_bits[16] = { 0,1,5,1,1,1,1,1,1,0,0,0,0,0,0,0 };
    static const uint8_t dc_luma_vals[12] = { 0,1,2,3,4,5,6,7,8,9,10,11 };
    static const uint8_t dc_chroma_bits[16] = { 0,3,1,1,1,1,1,1,1,1,1,0,0,0,0,0 };
    static const uint8_t dc_chroma_vals[12] = { 0,1,2,3,4,5,6,7,8,9,10,11 };

    static const uint8_t ac_luma_bits[16] = { 0,2,1,3,3,2,4,3,5,5,4,4,0,0,1,125 };
    static const uint8_t ac_luma_vals[162] = {
        0x01,0x02,0x03,0x00,0x04,0x11,0x05,0x12,0x21,0x31,0x41,0x06,0x13,0x51,0x61,0x07,
        0x22,0x71,0x14,0x32,0x81,0x91,0xa1,0x08,0x23,0x42,0xb1,0xc1,0x15,0x52,0xd1,0xf0,
        0x24,0x33,0x62,0x72,0x82,0x09,0x0a,0x16,0x17,0x18,0x19,0x1a,0x25,0x26,0x27,0x28,
        0x29,0x2a,0x34,0x35,0x36,0x37,0x38,0x39,0x3a,0x43,0x44,0x45,0x46,0x47,0x48,0x49,
        0x4a,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5a,0x63,0x64,0x65,0x66,0x67,0x68,0x69,
        0x6a,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7a,0x83,0x84,0x85,0x86,0x87,0x88,0x89,
        0x8a,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0xa2,0xa3,0xa4,0xa5,0xa6,0xa7,
        0xa8,0xa9,0xaa,0xb2,0xb3,0xb4,0xb5,0xb6,0xb7,0xb8,0xb9,0xba,0xc2,0xc3,0xc4,0xc5,
        0xc6,0xc7,0xc8,0xc9,0xca,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0xe1,0xe2,
        0xe3,0xe4,0xe5,0xe6,0xe7,0xe8,0xe9,0xea,0xf1,0xf2,0xf3,0xf4,0xf5,0xf6,0xf7,0xf8,
        0xf9,0xfa
    };

    static const uint8_t ac_chroma_bits[16] = { 0,2,1,2,4,4,3,4,7,5,4,4,0,1,2,119 };
    static const uint8_t ac_chroma_vals[162] = {
        0x00,0x01,0x02,0x03,0x11,0x04,0x05,0x21,0x31,0x06,0x12,0x41,0x51,0x07,0x61,0x71,
        0x13,0x22,0x32,0x81,0x08,0x14,0x42,0x91,0xa1,0xb1,0xc1,0x09,0x23,0x33,0x52,0xf0,
        0x15,0x62,0x72,0xd1,0x0a,0x16,0x24,0x34,0xe1,0x25,0xf1,0x17,0x18,0x19,0x1a,0x26,
        0x27,0x28,0x29,0x2a,0x35,0x36,0x37,0x38,0x39,0x3a,0x43,0x44,0x45,0x46,0x47,0x48,
        0x49,0x4a,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5a,0x63,0x64,0x65,0x66,0x67,0x68,
        0x69,0x6a,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7a,0x82,0x83,0x84,0x85,0x86,0x87,
        0x88,0x89,0x8a,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0xa2,0xa3,0xa4,0xa5,
        0xa6,0xa7,0xa8,0xa9,0xaa,0xb2,0xb3,0xb4,0xb5,0xb6,0xb7,0xb8,0xb9,0xba,0xc2,0xc3,
        0xc4,0xc5,0xc6,0xc7,0xc8,0xc9,0xca,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,
        0xe2,0xe3,0xe4,0xe5,0xe6,0xe7,0xe8,0xe9,0xea,0xf2,0xf3,0xf4,0xf5,0xf6,0xf7,0xf8,
        0xf9,0xfa
    };

    if (quality < 1) quality = 1;
    if (quality > 100) quality = 100;
    int scale = (quality < 50) ? (5000 / quality) : (200 - quality * 2);

    uint8_t q_luma[64], q_chroma[64];
    float fd_luma[64], fd_chroma[64];
    for (int i = 0; i < 64; i++) {
        int ql = (std_luma_qt[i] * scale + 50) / 100;
        if (ql < 1) ql = 1;
        if (ql > 255) ql = 255;
        q_luma[i] = (uint8_t)ql;

        int qc = (std_chroma_qt[i] * scale + 50) / 100;
        if (qc < 1) qc = 1;
        if (qc > 255) qc = 255;
        q_chroma[i] = (uint8_t)qc;

        int r = i / 8;
        int c = i % 8;
        float af = aansf[r] * aansf[c] * 8.0f;
        fd_luma[i] = 1.0f / ((float)ql * af);
        fd_chroma[i] = 1.0f / ((float)qc * af);
    }

    cs_dht_lut_t dc_luma_lut, ac_luma_lut, dc_chroma_lut, ac_chroma_lut;
    build_dht_lut(dc_luma_bits, dc_luma_vals, &dc_luma_lut);
    build_dht_lut(ac_luma_bits, ac_luma_vals, &ac_luma_lut);
    build_dht_lut(dc_chroma_bits, dc_chroma_vals, &dc_chroma_lut);
    build_dht_lut(ac_chroma_bits, ac_chroma_vals, &ac_chroma_lut);

    cs_jbuf_t jb;
    memset(&jb, 0, sizeof(jb));

    /* SOI + APP0 (JFIF) */
    jbuf_put_u16(&jb, 0xFFD8U);
    jbuf_put_u16(&jb, 0xFFE0U);
    jbuf_put_u16(&jb, 16);
    jbuf_put_bytes(&jb, (const uint8_t *)"JFIF\0", 5);
    jbuf_put_u8(&jb, 1);
    jbuf_put_u8(&jb, 1);
    jbuf_put_u8(&jb, 0);
    jbuf_put_u16(&jb, 1);
    jbuf_put_u16(&jb, 1);
    jbuf_put_u8(&jb, 0);
    jbuf_put_u8(&jb, 0);

    /* DQT Luma (0) + Chroma (1) */
    jbuf_put_u16(&jb, 0xFFDBU);
    jbuf_put_u16(&jb, 67);
    jbuf_put_u8(&jb, 0);
    for (int i = 0; i < 64; i++) jbuf_put_u8(&jb, q_luma[zigzag[i]]);

    jbuf_put_u16(&jb, 0xFFDBU);
    jbuf_put_u16(&jb, 67);
    jbuf_put_u8(&jb, 1);
    for (int i = 0; i < 64; i++) jbuf_put_u8(&jb, q_chroma[zigzag[i]]);

    /* SOF0 (Baseline DCT, 4:2:0) */
    jbuf_put_u16(&jb, 0xFFC0U);
    jbuf_put_u16(&jb, 17);
    jbuf_put_u8(&jb, 8);
    jbuf_put_u16(&jb, (uint16_t)img->height);
    jbuf_put_u16(&jb, (uint16_t)img->width);
    jbuf_put_u8(&jb, 3);
    jbuf_put_u8(&jb, 1); jbuf_put_u8(&jb, 0x22U); jbuf_put_u8(&jb, 0);
    jbuf_put_u8(&jb, 2); jbuf_put_u8(&jb, 0x11U); jbuf_put_u8(&jb, 1);
    jbuf_put_u8(&jb, 3); jbuf_put_u8(&jb, 0x11U); jbuf_put_u8(&jb, 1);

    /* DHT */
    emit_dht_segment(&jb, 0x00U, dc_luma_bits, dc_luma_vals, 12);
    emit_dht_segment(&jb, 0x10U, ac_luma_bits, ac_luma_vals, 162);
    emit_dht_segment(&jb, 0x01U, dc_chroma_bits, dc_chroma_vals, 12);
    emit_dht_segment(&jb, 0x11U, ac_chroma_bits, ac_chroma_vals, 162);

    /* SOS */
    jbuf_put_u16(&jb, 0xFFDAU);
    jbuf_put_u16(&jb, 12);
    jbuf_put_u8(&jb, 3);
    jbuf_put_u8(&jb, 1); jbuf_put_u8(&jb, 0x00U);
    jbuf_put_u8(&jb, 2); jbuf_put_u8(&jb, 0x11U);
    jbuf_put_u8(&jb, 3); jbuf_put_u8(&jb, 0x11U);
    jbuf_put_u8(&jb, 0);
    jbuf_put_u8(&jb, 63);
    jbuf_put_u8(&jb, 0);

    int dc_y = 0, dc_cb = 0, dc_cr = 0;
    for (int my = 0; my < img->height; my += 16) {
        for (int mx = 0; mx < img->width; mx += 16) {
            float y_blk[4][64];
            float cb_blk[64];
            float cr_blk[64];

            for (int dy = 0; dy < 16; dy += 2) {
                for (int dx = 0; dx < 16; dx += 2) {
                    int sum_cb = 0, sum_cr = 0;
                    for (int sy = 0; sy < 2; sy++) {
                        for (int sx = 0; sx < 2; sx++) {
                            int px = mx + dx + sx;
                            int py = my + dy + sy;
                            uint8_t yv = 0, cbv = 128, crv = 128;
                            sample_ycbcr(img, px, py, &yv, &cbv, &crv);
                            int sub = ((dy + sy) >= 8 ? 2 : 0) + ((dx + sx) >= 8 ? 1 : 0);
                            int br = (dy + sy) & 7;
                            int bc = (dx + sx) & 7;
                            y_blk[sub][br * 8 + bc] = (float)yv - 128.0f;
                            sum_cb += cbv;
                            sum_cr += crv;
                        }
                    }
                    int cr_idx = (dy / 2) * 8 + (dx / 2);
                    cb_blk[cr_idx] = (float)((sum_cb + 2) >> 2) - 128.0f;
                    cr_blk[cr_idx] = (float)((sum_cr + 2) >> 2) - 128.0f;
                }
            }

            for (int b = 0; b < 4; b++) {
                encode_block(&jb, y_blk[b], fd_luma, &dc_y, &dc_luma_lut, &ac_luma_lut);
            }
            encode_block(&jb, cb_blk, fd_chroma, &dc_cb, &dc_chroma_lut, &ac_chroma_lut);
            encode_block(&jb, cr_blk, fd_chroma, &dc_cr, &dc_chroma_lut, &ac_chroma_lut);
        }
    }

    jbuf_flush_bits(&jb);
    jbuf_put_u16(&jb, 0xFFD9U); /* EOI */

    if (jb.oom || !jb.data || jb.size == 0) {
        free(jb.data);
        return false;
    }
    *out_jpeg = jb.data;
    *out_len = jb.size;
    return true;
}
