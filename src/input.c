/* SPDX-License-Identifier: BSD-3-Clause */
#include "shizc.h"
#include "shizc_input.h"
#include <limits.h>
#include <stdint.h>
#include <string.h>

struct roman_rule { const char *key, *value; uint8_t length, consume; };
struct roman_range { uint16_t begin, end; };
struct reverse_rule { const char *key, *value; uint8_t length, consume; };
#include "romaji_table.inc"
#include "latin_table.inc"

static size_t bounded_length(const char *s, size_t maximum) {
    size_t n = 0;
    if (!s) return maximum;
    while (n < maximum && s[n]) ++n;
    return n;
}

size_t shizc_utf8_decode(const char *s, size_t n, uint32_t *cp) {
    if (!s || !cp || n == 0) return 0;
    const unsigned char *p = (const unsigned char *)s;
    uint32_t c;
    size_t length;
    if (p[0] < 0x80) { *cp = p[0]; return 1; }
    if (p[0] >= 0xc2 && p[0] <= 0xdf) { length = 2; c = p[0] & 31u; }
    else if (p[0] >= 0xe0 && p[0] <= 0xef) { length = 3; c = p[0] & 15u; }
    else if (p[0] >= 0xf0 && p[0] <= 0xf4) { length = 4; c = p[0] & 7u; }
    else return 0;
    if (n < length) return 0;
    for (size_t i = 1; i < length; ++i) {
        if ((p[i] & 0xc0u) != 0x80u) return 0;
        c = (c << 6) | (p[i] & 63u);
    }
    if ((length == 2 && c < 0x80) || (length == 3 && c < 0x800) ||
        (length == 4 && c < 0x10000) || (c >= 0xd800 && c <= 0xdfff) ||
        c > 0x10ffff) return 0;
    *cp = c;
    return length;
}

int shizc_utf8_valid(const char *text, size_t length) {
    if (!text) return 0;
    for (size_t i = 0; i < length;) {
        uint32_t cp;
        size_t n = shizc_utf8_decode(text + i, length - i, &cp);
        if (!n) return 0;
        i += n;
    }
    return 1;
}

static int append(char *dst, size_t capacity, size_t *length,
                  const char *source, size_t n) {
    if (*length >= capacity || n >= capacity - *length) return -1;
    memcpy(dst + *length, source, n);
    *length += n;
    dst[*length] = '\0';
    return 0;
}

static int append_cp(char *dst, size_t capacity, size_t *length, uint32_t c) {
    char bytes[4]; size_t n;
    if (c < 0x80) { bytes[0] = (char)c; n = 1; }
    else if (c < 0x800) {
        bytes[0] = (char)(0xc0u | (c >> 6));
        bytes[1] = (char)(0x80u | (c & 63u)); n = 2;
    } else if (c < 0x10000) {
        bytes[0] = (char)(0xe0u | (c >> 12));
        bytes[1] = (char)(0x80u | ((c >> 6) & 63u));
        bytes[2] = (char)(0x80u | (c & 63u)); n = 3;
    } else {
        bytes[0] = (char)(0xf0u | (c >> 18));
        bytes[1] = (char)(0x80u | ((c >> 12) & 63u));
        bytes[2] = (char)(0x80u | ((c >> 6) & 63u));
        bytes[3] = (char)(0x80u | (c & 63u)); n = 4;
    }
    return append(dst, capacity, length, bytes, n);
}

static unsigned char lower_ascii(unsigned char c) {
    return c >= 'A' && c <= 'Z' ? (unsigned char)(c + ('a' - 'A')) : c;
}

static int vowel_or_y(unsigned char c) {
    return c == 'a' || c == 'i' || c == 'u' || c == 'e' || c == 'o' || c == 'y';
}

int shizc_romaji(const char *input, char *output, size_t capacity, int finalize) {
    if (!input || !output || capacity == 0) return -1;
    size_t n = bounded_length(input, SHIZC_MAX_INPUT);
    if (n >= SHIZC_MAX_INPUT) return -1;
    char buffer[SHIZC_MAX_OUTPUT];buffer[0]='\0';
    size_t used = 0;
    for (size_t i = 0; i < n;) {
        unsigned char c = lower_ascii((unsigned char)input[i]);
        if (c >= 0x80) {
            uint32_t cp;
            size_t bytes = shizc_utf8_decode(input + i, n - i, &cp);
            if (!bytes) return -1;
            if (append(buffer, sizeof(buffer), &used, input + i, bytes)) return -1;
            i += bytes;
            continue;
        }
        if (c == 'n') {
            unsigned char next = i + 1 < n ? lower_ascii((unsigned char)input[i+1]) : 0;
            size_t consume = 0;
            if (next == '\'') consume = 2;
            else if (next == 'n') {
                unsigned char third = i + 2 < n ? lower_ascii((unsigned char)input[i+2]) : 0;
                consume = vowel_or_y(third) ? 1 : 2;
            } else if ((next && !vowel_or_y(next)) || (!next && finalize)) consume = 1;
            if (consume) {
                if (append(buffer, sizeof(buffer), &used, "ん", 3)) return -1;
                i += consume;
                continue;
            }
        }
        const struct roman_rule *best = NULL;
        if (c < 128) {
            struct roman_range range = roman_ranges[c];
            for (size_t k = range.begin; k < range.end; ++k) {
                const struct roman_rule *rule = &roman_rules[k];
                if (rule->length > n - i || (best && rule->length <= best->length)) continue;
                size_t j = 0;
                while (j < rule->length && lower_ascii((unsigned char)input[i+j]) ==
                       (unsigned char)rule->key[j]) ++j;
                if (j == rule->length) best = rule;
            }
        }
        if (best) {
            if (append(buffer, sizeof(buffer), &used, best->value, strlen(best->value))) return -1;
            i += best->consume;
        } else {
            if (append(buffer, sizeof(buffer), &used, input + i, 1)) return -1;
            ++i;
        }
    }
    if (used >= capacity || used > INT_MAX) return -1;
    memcpy(output, buffer, used + 1);
    return (int)used;
}

/* One or two Unicode half-width characters for each U+30A1..U+30F6. */
static const uint16_t half_kana[86][2] = {
    {0xff67,0},{0xff71,0},{0xff68,0},{0xff72,0},{0xff69,0},{0xff73,0},
    {0xff6a,0},{0xff74,0},{0xff6b,0},{0xff75,0},{0xff76,0},{0xff76,0xff9e},
    {0xff77,0},{0xff77,0xff9e},{0xff78,0},{0xff78,0xff9e},{0xff79,0},{0xff79,0xff9e},
    {0xff7a,0},{0xff7a,0xff9e},{0xff7b,0},{0xff7b,0xff9e},{0xff7c,0},{0xff7c,0xff9e},
    {0xff7d,0},{0xff7d,0xff9e},{0xff7e,0},{0xff7e,0xff9e},{0xff7f,0},{0xff7f,0xff9e},
    {0xff80,0},{0xff80,0xff9e},{0xff81,0},{0xff81,0xff9e},{0xff6f,0},{0xff82,0},
    {0xff82,0xff9e},{0xff83,0},{0xff83,0xff9e},{0xff84,0},{0xff84,0xff9e},
    {0xff85,0},{0xff86,0},{0xff87,0},{0xff88,0},{0xff89,0},
    {0xff8a,0},{0xff8a,0xff9e},{0xff8a,0xff9f},{0xff8b,0},{0xff8b,0xff9e},{0xff8b,0xff9f},
    {0xff8c,0},{0xff8c,0xff9e},{0xff8c,0xff9f},{0xff8d,0},{0xff8d,0xff9e},{0xff8d,0xff9f},
    {0xff8e,0},{0xff8e,0xff9e},{0xff8e,0xff9f},{0xff8f,0},{0xff90,0},{0xff91,0},{0xff92,0},{0xff93,0},
    {0xff6c,0},{0xff94,0},{0xff6d,0},{0xff95,0},{0xff6e,0},{0xff96,0},
    {0xff97,0},{0xff98,0},{0xff99,0},{0xff9a,0},{0xff9b,0},{0xff9c,0},{0xff9c,0},
    {0xff72,0},{0xff74,0},{0xff66,0},{0xff9d,0},{0xff73,0xff9e},{0xff76,0},{0xff79,0}
};

int shizc_katakana(const char *input, char *output, size_t capacity, int halfwidth) {
    if (!input || !output || !capacity) return -1;
    size_t n = bounded_length(input, SHIZC_MAX_OUTPUT);
    if (n >= SHIZC_MAX_OUTPUT) return -1;
    char buffer[SHIZC_MAX_OUTPUT];buffer[0]='\0';size_t used=0;
    for (size_t i = 0; i < n;) {
        uint32_t cp; size_t bytes = shizc_utf8_decode(input+i, n-i, &cp);
        if (!bytes) return -1;
        i += bytes;
        if ((cp >= 0x3041 && cp <= 0x3096) || cp == 0x309d || cp == 0x309e) cp += 0x60;
        if (halfwidth && cp >= 0x30a1 && cp <= 0x30f6) {
            const uint16_t *p = half_kana[cp - 0x30a1];
            if (append_cp(buffer, sizeof(buffer), &used, p[0])) return -1;
            if (p[1] && append_cp(buffer, sizeof(buffer), &used, p[1])) return -1;
            continue;
        }
        if (halfwidth) {
            /* Voiced archaic katakana have no single half-width scalar. */
            if(cp>=0x30f7 && cp<=0x30fa) {
                static const uint16_t archaic[]={0xff9c,0xff72,0xff74,0xff66};
                if(append_cp(buffer,sizeof(buffer),&used,archaic[cp-0x30f7]) ||
                   append_cp(buffer,sizeof(buffer),&used,0xff9e)) return -1;
                continue;
            }
            if(cp>=0xff01 && cp<=0xff5e) cp-=0xfee0;
            switch (cp) {
                case 0x3000: cp=0x20; break;
                case 0x3002: cp=0xff61; break; case 0x300c: cp=0xff62; break;
                case 0x300d: cp=0xff63; break; case 0x3001: cp=0xff64; break;
                case 0x30fb: cp=0xff65; break; case 0x30fc: cp=0xff70; break;
                case 0x3099: case 0x309b: cp=0xff9e; break;
                case 0x309a: case 0x309c: cp=0xff9f; break;
                default: break;
            }
        }
        if (append_cp(buffer, sizeof(buffer), &used, cp)) return -1;
    }
    if (used >= capacity) return -1;
    memcpy(output, buffer, used+1); return (int)used;
}

int shizc_hiragana(const char *input, char *output, size_t capacity) {
    if (!input || !output || !capacity) return -1;
    size_t n = bounded_length(input, SHIZC_MAX_OUTPUT);
    if (n >= SHIZC_MAX_OUTPUT) return -1;
    char buffer[SHIZC_MAX_OUTPUT];buffer[0]='\0';size_t used=0;
    for (size_t i=0; i<n;) {
        uint32_t cp; size_t bytes=shizc_utf8_decode(input+i,n-i,&cp);
        if(!bytes) return -1;
        i+=bytes;
        if ((cp>=0x30a1 && cp<=0x30f6) || cp==0x30fd || cp==0x30fe) cp-=0x60;
        if (append_cp(buffer,sizeof(buffer),&used,cp)) return -1;
    }
    if (used>=capacity) return -1;
    memcpy(output,buffer,used+1); return (int)used;
}

int shizc_latin(const char *input, char *output, size_t capacity, int fullwidth) {
    if (!input || !output || !capacity) return -1;
    char hira[SHIZC_MAX_OUTPUT];
    int hn = shizc_hiragana(input,hira,sizeof(hira));
    if (hn<0) return -1;
    size_t n=(size_t)hn, used=0;
    char buffer[SHIZC_MAX_OUTPUT];buffer[0]='\0';
    for (size_t i=0;i<n;) {
        const struct reverse_rule *best=NULL;
        /* All reverse rules start with U+30xx (UTF-8 E3). Avoid scanning the
         * table for raw Latin keystrokes, numbers, emoji and full-width Latin. */
        if((unsigned char)hira[i]==0xe3) {
            for (size_t k=0;k<sizeof(reverse_rules)/sizeof(reverse_rules[0]);++k) {
                const struct reverse_rule *r=&reverse_rules[k];
                if (r->length<=n-i && !memcmp(hira+i,r->key,r->length)) { best=r; break; }
            }
        }
        if (best) {
            for (const unsigned char *p=(const unsigned char*)best->value;*p;++p) {
                uint32_t cp=*p;
                if (fullwidth) cp=cp==0x20?0x3000:(cp>=0x21 && cp<=0x7e?cp+0xfee0:cp);
                if (append_cp(buffer,sizeof(buffer),&used,cp)) return -1;
            }
            i+=best->consume;
        } else {
            uint32_t cp; size_t bytes=shizc_utf8_decode(hira+i,n-i,&cp); i+=bytes;
            if(cp==0x3000) cp=0x20;
            else if(cp>=0xff01 && cp<=0xff5e) cp-=0xfee0;
            if (fullwidth) cp=cp==0x20?0x3000:(cp>=0x21 && cp<=0x7e?cp+0xfee0:cp);
            if (append_cp(buffer,sizeof(buffer),&used,cp)) return -1;
        }
    }
    if (used>=capacity) return -1;
    memcpy(output,buffer,used+1); return (int)used;
}
