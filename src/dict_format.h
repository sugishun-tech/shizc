/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef SHIZC_DICT_FORMAT_H
#define SHIZC_DICT_FORMAT_H
#include <stddef.h>
#include <stdint.h>
#define SHZ_MAGIC "SHIZCD01"
#define SHZ_HEADER 96u
#define SHZ_KEY_SIZE 16u
#define SHZ_WORD_SIZE 16u
#define SHZ_MAX_POS 8192u
#define SHZ_MAX_RECORDS 4000000u
#define SHZ_MAX_FILE (UINT64_C(512) * 1024 * 1024)
#define SHZ_FNV_OFFSET UINT64_C(14695981039346656037)
#define SHZ_FNV_PRIME UINT64_C(1099511628211)
static inline uint16_t shz_u16(const unsigned char *p) {
    return (uint16_t)((uint16_t)p[0] | (uint16_t)((uint16_t)p[1] << 8));
}
static inline uint32_t shz_u32(const unsigned char *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 |
           (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static inline uint64_t shz_u64(const unsigned char *p) {
    return shz_u32(p) | (uint64_t)shz_u32(p + 4) << 32;
}
static inline int32_t shz_i32(const unsigned char *p) {
    uint32_t x = shz_u32(p);
    return x <= INT32_MAX ? (int32_t)x : -1 - (int32_t)(UINT32_MAX - x);
}
static inline int16_t shz_i16(const unsigned char *p) {
    uint16_t x = shz_u16(p);
    return x <= INT16_MAX ? (int16_t)x : (int16_t)(-1 - (int32_t)(UINT16_MAX - x));
}
static inline void shz_p16(unsigned char *p, uint16_t x) {
    p[0] = (unsigned char)x; p[1] = (unsigned char)(x >> 8);
}
static inline void shz_p32(unsigned char *p, uint32_t x) {
    for (unsigned i = 0; i < 4; ++i) p[i] = (unsigned char)(x >> (8 * i));
}
static inline void shz_p64(unsigned char *p, uint64_t x) {
    for (unsigned i = 0; i < 8; ++i) p[i] = (unsigned char)(x >> (8 * i));
}
static inline uint64_t shz_hash(uint64_t h, const void *buf, size_t n) {
    const unsigned char *p = buf;
    for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= SHZ_FNV_PRIME; }
    return h;
}
/* Strict Unicode scalar UTF-8, independent of locale. NUL is not a text byte. */
static inline int shz_valid_text(const char *s, size_t n) {
    const unsigned char *p = (const unsigned char *)s;
    size_t i = 0;
    while (i < n) {
        uint32_t cp; unsigned rem; unsigned char b = p[i++];
        if (b < 0x80) { if (!b || b < 0x20 || b == 0x7f) return 0; continue; }
        if (b >= 0xc2 && b <= 0xdf) { cp = b & 31u; rem = 1; }
        else if (b >= 0xe0 && b <= 0xef) { cp = b & 15u; rem = 2; }
        else if (b >= 0xf0 && b <= 0xf4) { cp = b & 7u; rem = 3; }
        else return 0;
        if (rem > n - i) return 0;
        unsigned width = rem + 1;
        for (unsigned j = 0; j < rem; ++j) {
            b = p[i++]; if ((b & 0xc0) != 0x80) return 0;
            cp = (cp << 6) | (b & 63u);
        }
        if ((width == 2 && cp < 0x80) || (width == 3 && cp < 0x800) ||
            (width == 4 && cp < 0x10000) || cp > 0x10ffff ||
            (cp >= 0xd800 && cp <= 0xdfff)) return 0;
    }
    return 1;
}
#endif
