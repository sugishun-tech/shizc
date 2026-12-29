/* SPDX-License-Identifier: BSD-3-Clause */
#include "shizc.h"
#include "shizc_input.h"
#include <limits.h>
#include <stdint.h>
#include <string.h>

struct roman_rule {
    const char *value, *pending;
    uint16_t pending_node;
    uint8_t value_length, pending_length;
};
struct roman_node { uint16_t rule; uint8_t has_children; };
struct reverse_rule { const char *key, *value; uint8_t length, consume; };
struct reverse_range { uint16_t begin, end; };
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

int shizc_romaji(const char *input, char *output, size_t capacity, int finalize) {
    if (!input || !output || capacity == 0) return -1;
    size_t n = bounded_length(input, SHIZC_MAX_INPUT);
    if (n >= SHIZC_MAX_INPUT) return -1;
    char buffer[SHIZC_MAX_OUTPUT];buffer[0]='\0';
    size_t used = 0, pending_length = 0;
    uint16_t state = 0;
    unsigned ambiguous = 0;
    char pending[ROMAN_MAX_KEY];
    for (size_t i = 0; i < n;) {
        unsigned char c = lower_ascii((unsigned char)input[i]);
        uint16_t next_state = c < 128 ? roman_next[state][roman_char_index[c]] : 0;
        if (next_state) {
            const struct roman_node *node = &roman_nodes[next_state];
            if (node->rule && !node->has_children) {
                const struct roman_rule *rule = &roman_rules[node->rule];
                if (append(buffer, sizeof(buffer), &used, rule->value, rule->value_length)) return -1;
                pending_length = rule->pending_length;
                if (pending_length) memcpy(pending, rule->pending, pending_length);
                state = rule->pending_node;
                ambiguous = 0;
                ++i;
                continue;
            }
            /* Pending strings are trie prefixes, bounded by the generated
             * maximum key. Never re-use an n already consumed by nn. */
            if (pending_length >= sizeof(pending)) return -1;
            pending[pending_length++] = input[i++];
            state = next_state;
            ambiguous = node->rule != 0;
            continue;
        }
        if (state) {
            const struct roman_rule *rule = &roman_rules[roman_nodes[state].rule];
            if (rule->value_length) {
                if (append(buffer, sizeof(buffer), &used, rule->value, rule->value_length)) return -1;
                pending_length = rule->pending_length;
                if (pending_length) memcpy(pending, rule->pending, pending_length);
                state = rule->pending_node;
            } else {
                /* A failed unfinished prefix stays intact: n y n y a is
                 * nyにゃ, not んyにゃ. This matches Mozc's chunk boundary. */
                if (append(buffer, sizeof(buffer), &used, pending, pending_length)) return -1;
                pending_length = 0;
                state = 0;
            }
            ambiguous = 0;
            continue; /* Retry the unused key against the new pending state. */
        }
        uint32_t cp;
        size_t bytes = shizc_utf8_decode(input + i, n - i, &cp);
        if (!bytes) return -1;
        if (append(buffer, sizeof(buffer), &used, input + i, bytes)) return -1;
        i += bytes;
    }
    if (finalize && ambiguous) {
        const struct roman_rule *rule = &roman_rules[roman_nodes[state].rule];
        if (append(buffer, sizeof(buffer), &used, rule->value, rule->value_length)) return -1;
    } else if (append(buffer, sizeof(buffer), &used, pending, pending_length)) {
        return -1;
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

/* U+FF61..U+FF9F in Unicode order. Keep the combining marks distinct from
 * spacing ゛ and ゜. A standalone mark must never consume its neighbour. */
static const uint16_t wide_kana[] = {
    U'。',U'「',U'」',U'、',U'・',U'ヲ',U'ァ',U'ィ',
    U'ゥ',U'ェ',U'ォ',U'ャ',U'ュ',U'ョ',U'ッ',U'ー',
    U'ア',U'イ',U'ウ',U'エ',U'オ',U'カ',U'キ',U'ク',
    U'ケ',U'コ',U'サ',U'シ',U'ス',U'セ',U'ソ',U'タ',
    U'チ',U'ツ',U'テ',U'ト',U'ナ',U'ニ',U'ヌ',U'ネ',
    U'ノ',U'ハ',U'ヒ',U'フ',U'ヘ',U'ホ',U'マ',U'ミ',
    U'ム',U'メ',U'モ',U'ヤ',U'ユ',U'ヨ',U'ラ',U'リ',
    U'ル',U'レ',U'ロ',U'ワ',U'ン',0x3099,0x309a
};

static uint32_t wide_katakana(uint32_t cp, const char *next, size_t remaining, size_t *offset) {
    if (cp>=0xff61 && cp<=0xff9f) cp=wide_kana[cp-0xff61];
    if ((cp>=0x3041 && cp<=0x3096) || cp==0x309d || cp==0x309e) cp+=0x60;
    if (remaining<3 || cp<0x30a1 || cp>0x30fd) return cp;
    int voiced=!memcmp(next,"\u3099",3) || !memcmp(next,"ﾞ",3);
    if (!voiced && memcmp(next,"\u309a",3) && memcmp(next,"ﾟ",3)) return cp;
    if (cp>=U'ハ' && cp<=U'ホ' && (cp-U'ハ')%3==0) cp+=voiced?1:2;
    else if (!voiced) return cp;
    else if (cp==U'ウ') cp=U'ヴ';
    else if (cp>=U'ワ' && cp<=U'ヲ') cp+=U'ヷ'-U'ワ';
    else if ((cp>=U'カ' && cp<=U'チ' && cp%2==1) ||
             cp==U'ツ' || cp==U'テ' || cp==U'ト' || cp==U'ヽ') ++cp;
    else return cp;
    *offset+=3;
    return cp;
}

int shizc_katakana(const char *input, char *output, size_t capacity, int halfwidth) {
    if (!input || !output || !capacity) return -1;
    size_t n = bounded_length(input, SHIZC_MAX_OUTPUT);
    if (n >= SHIZC_MAX_OUTPUT) return -1;
    char buffer[SHIZC_MAX_OUTPUT];buffer[0]='\0';size_t used=0;
    for (size_t i = 0; i < n;) {
        uint32_t cp; size_t bytes = shizc_utf8_decode(input+i, n-i, &cp);
        if (!bytes) return -1;
        i += bytes;
        cp=wide_katakana(cp,input+i,n-i,&i);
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
                case 0xffe5: cp=0xa5; break;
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

enum kana_target { KANA_EDIT, KANA_HIRAGANA, KANA_REVERSE };
static int normalize_kana(const char *input, char *output, size_t capacity,
                          enum kana_target target, int finalize) {
    if (!input || !output || !capacity) return -1;
    size_t n = bounded_length(input, SHIZC_MAX_OUTPUT);
    if (n >= SHIZC_MAX_OUTPUT) return -1;
    char buffer[SHIZC_MAX_OUTPUT];buffer[0]='\0';size_t used=0;
    for (size_t i=0; i<n;) {
        uint32_t cp; size_t bytes=shizc_utf8_decode(input+i,n-i,&cp);
        if(!bytes) return -1;
        i+=bytes;
        /* Explicit width/script conversion only. Ordinary typing and Enter
         * must retain literal half-width and decomposed input. */
        if (target!=KANA_EDIT) {
            cp=wide_katakana(cp,input+i,n-i,&i);
            if (target==KANA_HIRAGANA && cp>=U'ヷ' && cp<=U'ヺ') {
                /* These four voiced kana have no precomposed hiragana or
                 * reverse rule. Keep them intact for Latin fallback. */
                if (append_cp(buffer,sizeof(buffer),&used,U'わ'+cp-U'ヷ')) return -1;
                cp=0x3099;
            }
        }
        if ((cp>=0x30a1 && cp<=0x30f6) || cp==0x30fd || cp==0x30fe) cp-=0x60;
        /* Widen only after trie matching so n', z shortcuts and punctuation
         * rules still consume the original keys. Leave pending letters alone. */
        /* Preserve t' and d' during editing. Replaying a widened apostrophe
         * on cursor movement would split a trie prefix such as t'yu. */
        int prefix=!finalize && cp==0x27 && i>=2 &&
                   (lower_ascii(input[i-2])=='t' || lower_ascii(input[i-2])=='d');
        if (target==KANA_EDIT && !prefix) {
            if (cp=='\\' || cp==0xa5) cp=0xffe5;
            else if (cp==' ') cp=0x3000;
            else if ((cp>='!' && cp<='@') || (cp>='[' && cp<='`') ||
                     (cp>='{' && cp<='~')) cp+=0xfee0;
        }
        if (append_cp(buffer,sizeof(buffer),&used,cp)) return -1;
    }
    if (used>=capacity) return -1;
    memcpy(output,buffer,used+1); return (int)used;
}

int shizc_hiragana(const char *input, char *output, size_t capacity) {
    return normalize_kana(input,output,capacity,KANA_HIRAGANA,0);
}
int shizc_japanese(const char *input, char *output, size_t capacity, int finalize) {
    return normalize_kana(input,output,capacity,KANA_EDIT,finalize);
}

int shizc_latin(const char *input, char *output, size_t capacity, int fullwidth) {
    if (!input || !output || !capacity) return -1;
    /* Raw roman keystrokes are the common F9/F10 path. ASCII already is
     * normalized, so avoid two UTF-8 passes and the reverse-kana lookup.
     * Inspect before writing to preserve overlap and failure semantics. */
    size_t ascii_length=0, expanded=0;
    while(ascii_length<SHIZC_MAX_OUTPUT) {
        unsigned char c=(unsigned char)input[ascii_length];
        if(!c || c>=0x80) break;
        expanded+=c>=0x20 && c<=0x7e;
        ++ascii_length;
    }
    if(ascii_length>=SHIZC_MAX_OUTPUT) return -1;
    if(!input[ascii_length]) {
        if(!fullwidth) {
            if(ascii_length>=capacity) return -1;
            memmove(output,input,ascii_length+1);
            return (int)ascii_length;
        }
        size_t bytes=ascii_length+2*expanded;
        if(bytes>=SHIZC_MAX_OUTPUT || bytes>=capacity) return -1;
        char ascii_output[SHIZC_MAX_OUTPUT];
        size_t used=0;
        for(size_t i=0;i<ascii_length;++i) {
            unsigned char c=(unsigned char)input[i];
            if(c>=0x20 && c<=0x7e) {
                uint32_t cp=c==0x20?0x3000:(uint32_t)c+0xfee0;
                ascii_output[used++]=(char)(0xe0u|(cp>>12));
                ascii_output[used++]=(char)(0x80u|((cp>>6)&63u));
                ascii_output[used++]=(char)(0x80u|(cp&63u));
            } else ascii_output[used++]=(char)c;
        }
        ascii_output[used]='\0';
        memcpy(output,ascii_output,used+1);
        return (int)used;
    }
    char hira[SHIZC_MAX_OUTPUT];
    int hn = normalize_kana(input,hira,sizeof(hira),KANA_REVERSE,0);
    if (hn<0) return -1;
    size_t n=(size_t)hn, used=0;
    char buffer[SHIZC_MAX_OUTPUT];buffer[0]='\0';
    for (size_t i=0;i<n;) {
        const struct reverse_rule *best=NULL;
        /* All reverse keys start with U+30xx. Index by that first scalar,
         * preserving longest-first rule order within its small range. */
        if(n-i>=3 && (unsigned char)hira[i]==0xe3 &&
           ((unsigned char)hira[i+1]&0xfcu)==0x80u) {
            unsigned first=(((unsigned char)hira[i+1]&3u)<<6)|((unsigned char)hira[i+2]&63u);
            struct reverse_range range=reverse_ranges[first];
            for (size_t k=range.begin;k<range.end;++k) {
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
            else if(cp==0xffe5 || cp==0xa5) cp=fullwidth?0xffe5:0xa5;
            else if(cp>=0xff01 && cp<=0xff5e) cp-=0xfee0;
            if (fullwidth) cp=cp==0x20?0x3000:(cp>=0x21 && cp<=0x7e?cp+0xfee0:cp);
            if (append_cp(buffer,sizeof(buffer),&used,cp)) return -1;
        }
    }
    if (used>=capacity) return -1;
    memcpy(output,buffer,used+1); return (int)used;
}
