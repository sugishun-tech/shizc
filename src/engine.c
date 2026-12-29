/* SPDX-License-Identifier: BSD-3-Clause
 * shizc's C conversion engine. Data is from the accompanying Mozc dictionary.
 * The first candidate is an exact Viterbi minimum for this dictionary model.
 * Additional complete-input candidates use a resource-bounded backward A*.
 */
#define _POSIX_C_SOURCE 200809L
#include "shizc.h"
#include "dict_format.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define MAX_WORD_COST 100000
#define MAX_NODES 131072u
#define MAX_STATES 131072u
#define MAX_EXPANSIONS 8192u
#define MAX_TRANSITIONS UINT64_C(32000000)
#define CONVERSION_BUDGET_NS 50000000L
#define MAX_USER 4096u
#define NONE UINT32_MAX
#define INF (INT64_MAX / 4)

typedef struct {
    char *key, *value;
    uint16_t keylen, valuelen;
    uint32_t order; /* Preserve the file order for equally scored user words. */
} UserWord;
typedef struct {
    const char *value;
    int64_t best;
    int32_t word_cost;
    uint32_t previous, next_end;
    uint16_t start, end, lid, rid, value_len;
} Node;
typedef struct {
    uint32_t node, next;
} SearchState;
/* Store (signed cost, insertion index) in heap order. Comparing priorities
   no longer needs random reads into the path array. Every estimate is the
   cost of a complete path: at most 1023 words (one per byte) plus EOS, with
   signed 16-bit transitions. The raw fallback cost INF never enters A*. */
_Static_assert((int64_t)SHIZC_MAX_INPUT * (MAX_WORD_COST + 32768) <= INT32_MAX,
               "path costs must fit the high half of a priority");
typedef int64_t Priority;
#define PRIORITY_SCALE (INT64_C(1) << 32)
struct shizc_engine {
    unsigned char *map;
    size_t map_size;
    const unsigned char *keys, *words, *strings, *matrix;
    uint32_t nkeys, nwords, pos, maxkey;
    uint32_t first_byte[257], user_first_byte[257];
    /* U+3040..U+30FF: kana input can skip the two very broad searches for
       the common UTF-8 prefix E3 81/82/83. Other scalars keep the generic path. */
    uint32_t kana_begin[192], kana_end[192];
    UserWord *user;
    size_t nuser, maxuser;
    uint16_t unknown_pos;
    Node *nodes;
    size_t node_cap, node_count;
    uint32_t ends[SHIZC_MAX_INPUT];
    uint32_t *best_rid, *best_lid;
    int64_t *best_lid_cost;
    uint16_t *active_rid, *active_lid;
    size_t active_count, active_lid_count;
    uint64_t work;
    struct timespec deadline;
    int budget_expired;
    SearchState *states;
    Priority *heap;
    size_t states_cap, state_count, heap_cap, heap_count;
};

static void message(char *out, size_t cap, const char *fmt, ...) {
    if (!out || !cap) return;
    va_list args; va_start(args, fmt); vsnprintf(out, cap, fmt, args); va_end(args);
}
static void clear_error(char *out, size_t cap) { if (out && cap) *out = 0; }
static int valid_string(const shizc_engine *e, uint32_t at, uint16_t n, uint64_t size) {
    return n && at < size && (uint64_t)n < size - at && !e->strings[at + n] &&
        shz_valid_text((const char *)e->strings + at, n);
}
static int validate(shizc_engine *e, char *error, size_t cap) {
    const unsigned char *h = e->map;
    if (e->map_size < SHZ_HEADER || memcmp(h, SHZ_MAGIC, 8) ||
        shz_u32(h + 8) != 1 || shz_u32(h + 12) != SHZ_HEADER ||
        shz_u64(h + 16) != e->map_size) goto invalid;
    e->nkeys = shz_u32(h + 64); e->nwords = shz_u32(h + 68);
    e->pos = shz_u32(h + 72); e->maxkey = shz_u32(h + 76);
    if (!e->nkeys || !e->nwords || e->nkeys > e->nwords ||
        e->nwords > SHZ_MAX_RECORDS || !e->pos || e->pos > SHZ_MAX_POS ||
        !e->maxkey || e->maxkey >= SHIZC_MAX_INPUT) goto invalid;
    uint64_t keyoff = shz_u64(h + 24), wordoff = shz_u64(h + 32);
    uint64_t stroff = shz_u64(h + 40), strsize = shz_u64(h + 48);
    uint64_t matoff = shz_u64(h + 56), cells = (uint64_t)e->pos * e->pos;
    if (keyoff != SHZ_HEADER || wordoff != keyoff + (uint64_t)e->nkeys * SHZ_KEY_SIZE ||
        stroff != wordoff + (uint64_t)e->nwords * SHZ_WORD_SIZE ||
        !strsize || strsize > e->map_size || stroff > e->map_size ||
        strsize > e->map_size - stroff ||
        matoff != ((stroff + strsize + 7) & ~UINT64_C(7)) ||
        cells != shz_u64(h + 80) || matoff > e->map_size ||
        cells * 2 != e->map_size - matoff) goto invalid;
    uint64_t hash = shz_hash(SHZ_FNV_OFFSET, h, 88);
    hash = shz_hash(hash, h + SHZ_HEADER, e->map_size - SHZ_HEADER);
    if (hash != shz_u64(h + 88)) {
        message(error, cap, "dictionary checksum mismatch"); return -1;
    }
    e->keys = h + keyoff; e->words = h + wordoff;
    e->strings = h + stroff; e->matrix = h + matoff;
    uint32_t expected = 0, actual_maxkey = 0;
    unsigned next_byte = 0;
    const char *last = NULL;
    for (uint32_t i = 0; i < e->nkeys; ++i) {
        const unsigned char *k = e->keys + (size_t)i * SHZ_KEY_SIZE;
        uint32_t at = shz_u32(k), first = shz_u32(k + 4), count = shz_u32(k + 8);
        uint16_t len = shz_u16(k + 12);
        if (len > e->maxkey || shz_u16(k + 14) || !valid_string(e, at, len, strsize) ||
            first != expected || !count || count > e->nwords - first) goto invalid;
        const char *text = (const char *)e->strings + at;
        if (last && strcmp(last, text) >= 0) goto invalid;
        last = text; expected += count;
        while (next_byte <= (unsigned char)text[0]) e->first_byte[next_byte++] = i;
        if (len >= 3 && (unsigned char)text[0] == 0xe3 &&
            (unsigned char)text[1] >= 0x81 && (unsigned char)text[1] <= 0x83) {
            unsigned kana = ((unsigned char)text[1] - 0x81u) * 64u +
                            ((unsigned char)text[2] & 63u);
            if (!e->kana_end[kana]) e->kana_begin[kana] = i;
            e->kana_end[kana] = i + 1;
        }
        if (len > actual_maxkey) actual_maxkey = len;
    }
    while (next_byte <= 256) e->first_byte[next_byte++] = e->nkeys;
    if (expected != e->nwords || actual_maxkey != e->maxkey) goto invalid;
    for (uint32_t i = 0; i < e->nwords; ++i) {
        const unsigned char *w = e->words + (size_t)i * SHZ_WORD_SIZE;
        int32_t cost = shz_i32(w + 4);
        uint16_t len = shz_u16(w + 12);
        if (len >= SHIZC_MAX_OUTPUT || shz_u16(w + 14) ||
            !valid_string(e, shz_u32(w), len, strsize) ||
            shz_u16(w + 8) >= e->pos || shz_u16(w + 10) >= e->pos ||
            cost < -MAX_WORD_COST || cost > MAX_WORD_COST) goto invalid;
    }
    return 0;
invalid:
    message(error, cap, "invalid or unsupported shizc dictionary"); return -1;
}
static int user_value_order(const void *left, const void *right) {
    const UserWord *a = left, *b = right;
    int order = strcmp(a->key, b->key);
    if (!order) order = strcmp(a->value, b->value);
    if (!order) order = (a->order > b->order) - (a->order < b->order);
    return order;
}
static int user_file_order(const void *left, const void *right) {
    const UserWord *a = left, *b = right;
    int order = strcmp(a->key, b->key);
    return order ? order : (a->order > b->order) - (a->order < b->order);
}
static void index_user(shizc_engine *e) {
    if (!e->nuser) return;
    qsort(e->user, e->nuser, sizeof *e->user, user_value_order);
    size_t out = 0;
    for (size_t i = 0; i < e->nuser; ++i) {
        UserWord *u = &e->user[i];
        if (out && !strcmp(e->user[out - 1].key, u->key) &&
                   !strcmp(e->user[out - 1].value, u->value)) {
            free(u->key); free(u->value);
        } else e->user[out++] = *u;
    }
    e->nuser = out;
    qsort(e->user, e->nuser, sizeof *e->user, user_file_order);
    unsigned next_byte = 0;
    for (size_t i = 0; i < e->nuser; ++i) {
        while (next_byte <= (unsigned char)e->user[i].key[0])
            e->user_first_byte[next_byte++] = (uint32_t)i;
        if (e->user[i].keylen > e->maxuser) e->maxuser = e->user[i].keylen;
    }
    while (next_byte <= 256) e->user_first_byte[next_byte++] = (uint32_t)e->nuser;
}
static int load_user(shizc_engine *e, const char *path, char *error, size_t cap) {
    if (!path || !*path) return 0;
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) { message(error, cap, "cannot open user dictionary: %s", strerror(errno)); return -1; }
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size < 0 || st.st_size > 4 * 1024 * 1024) {
        close(fd); message(error, cap, "user dictionary must be a regular file of at most 4 MiB"); return -1;
    }
    FILE *f = fdopen(fd, "r");
    if (!f) { close(fd); message(error, cap, "cannot read user dictionary"); return -1; }
    char line[8192]; size_t lineno = 0, bytes = 0, allocated = 0;
    for (;;) {
        size_t n = 0; int c;
        ++lineno;
        while ((c = getc_unlocked(f)) != EOF) {
            /* A regular file can grow after fstat; bound the actual read too. */
            if (++bytes > 4u * 1024u * 1024u) goto invalid;
            if (c == '\n') break;
            if (!c || n + 1 >= sizeof line) goto invalid;
            line[n++] = (char)c;
        }
        if (ferror(f)) { fclose(f); message(error, cap, "user dictionary read error"); return -1; }
        if (c == EOF && !n) break;
        if (n && line[n - 1] == '\r') --n;
        line[n] = 0;
        if (!n || line[0] == '#') continue;
        char *tab = strchr(line, '\t');
        if (!tab || strchr(tab + 1, '\t')) goto invalid;
        *tab = 0;
        size_t kn = (size_t)(tab - line), vn = strlen(tab + 1);
        if (!kn || !vn || kn >= SHIZC_MAX_INPUT || vn >= SHIZC_MAX_OUTPUT ||
            !shz_valid_text(line, kn) || !shz_valid_text(tab + 1, vn) || e->nuser >= MAX_USER) goto invalid;
        if (e->nuser == allocated) {
            size_t next = allocated ? allocated * 2 : 64;
            UserWord *words = realloc(e->user, next * sizeof *words);
            if (!words) goto memory;
            e->user = words; allocated = next;
        }
        UserWord *u = &e->user[e->nuser];
        u->key = strdup(line); u->value = strdup(tab + 1);
        if (!u->key || !u->value) { free(u->key); free(u->value); goto memory; }
        u->keylen = (uint16_t)kn; u->valuelen = (uint16_t)vn;
        u->order = (uint32_t)e->nuser; ++e->nuser;
    }
    fclose(f); index_user(e); return 0;
invalid:
    fclose(f); message(error, cap, "invalid user dictionary at line %zu (reading<TAB>surface required)", lineno); return -1;
memory:
    fclose(f); message(error, cap, "out of memory loading user dictionary"); return -1;
}
shizc_engine *shizc_engine_open(const char *dictionary, const char *user_dictionary,
                              char *error, size_t cap) {
    clear_error(error, cap);
    if (!dictionary || !*dictionary) { message(error, cap, "no dictionary path"); return NULL; }
    int fd = open(dictionary, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) { message(error, cap, "cannot open dictionary: %s", strerror(errno)); return NULL; }
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size < SHZ_HEADER || (uint64_t)st.st_size > SHZ_MAX_FILE) {
        close(fd); message(error, cap, "invalid dictionary file type or size"); return NULL;
    }
    shizc_engine *e = calloc(1, sizeof *e);
    if (!e) { close(fd); message(error, cap, "out of memory"); return NULL; }
    e->map_size = (size_t)st.st_size;
    e->map = mmap(NULL, e->map_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (e->map == MAP_FAILED) { e->map = NULL; message(error, cap, "cannot map dictionary"); goto fail; }
    if (validate(e, error, cap)) goto fail;
    e->unknown_pos = e->pos > 1851 ? 1851 : e->pos > 1 ? 1 : 0;
    e->best_rid = malloc((size_t)e->pos * sizeof *e->best_rid);
    e->best_lid = malloc((size_t)e->pos * sizeof *e->best_lid);
    e->best_lid_cost = malloc((size_t)e->pos * sizeof *e->best_lid_cost);
    e->active_rid = malloc((size_t)e->pos * sizeof *e->active_rid);
    e->active_lid = malloc((size_t)e->pos * sizeof *e->active_lid);
    if (!e->best_rid || !e->best_lid || !e->best_lid_cost || !e->active_rid || !e->active_lid) { message(error, cap, "out of memory"); goto fail; }
    for (uint32_t i = 0; i < e->pos; ++i) e->best_rid[i] = e->best_lid[i] = NONE;
    if (load_user(e, user_dictionary, error, cap)) goto fail;
    return e;
fail:
    shizc_engine_close(e); return NULL;
}
void shizc_engine_close(shizc_engine *e) {
    if (!e) return;
    for (size_t i = 0; i < e->nuser; ++i) { free(e->user[i].key); free(e->user[i].value); }
    free(e->user); free(e->nodes); free(e->best_rid); free(e->best_lid); free(e->best_lid_cost);
    free(e->active_rid); free(e->active_lid);
    free(e->states); free(e->heap);
    if (e->map) munmap(e->map, e->map_size);
    free(e);
}
static int connection(const shizc_engine *e, uint16_t rid, uint16_t lid) {
    return shz_i16(e->matrix + 2 * ((size_t)rid * e->pos + lid));
}
/* Cooperative elapsed-time guard, sampled in batches to keep normal typing
   cheap. It bounds our continued CPU work, not scheduler delays or kernel I/O. */
static int budget_exhausted(shizc_engine *e) {
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) || now.tv_sec > e->deadline.tv_sec ||
        (now.tv_sec == e->deadline.tv_sec && now.tv_nsec >= e->deadline.tv_nsec)) {
        e->budget_expired = 1; return 1;
    }
    return 0;
}
static int room_nodes(shizc_engine *e) {
    if (e->node_count == MAX_NODES) return -1;
    if (e->node_count < e->node_cap) return 0;
    size_t cap = e->node_cap ? e->node_cap * 2 : 1024;
    if (cap > MAX_NODES) cap = MAX_NODES;
    Node *nodes = realloc(e->nodes, cap * sizeof *nodes);
    if (!nodes) return -1;
    e->nodes = nodes; e->node_cap = cap; return 0;
}
static void prepare_position(shizc_engine *e, size_t start) {
    /* Clear only POS entries touched at the previous boundary. Most boundaries
       use a small fraction of the 2672 POS entries in the shipped dictionary. */
    for (size_t i = 0; i < e->active_count; ++i) e->best_rid[e->active_rid[i]] = NONE;
    for (size_t i = 0; i < e->active_lid_count; ++i) e->best_lid[e->active_lid[i]] = NONE;
    e->active_count = e->active_lid_count = 0;
    for (uint32_t p = e->ends[start]; p != NONE; p = e->nodes[p].next_end) {
        uint16_t rid = e->nodes[p].rid; uint32_t old = e->best_rid[rid];
        if (old == NONE) { e->active_rid[e->active_count++] = rid; e->best_rid[rid] = p; }
        else if (e->nodes[p].best < e->nodes[old].best ||
                 (e->nodes[p].best == e->nodes[old].best && p < old)) e->best_rid[rid] = p;
    }
}
static int add_node(shizc_engine *e, size_t start, size_t end, const char *value,
                    uint16_t value_len, uint16_t lid, uint16_t rid, int32_t word_cost) {
    if (!(e->node_count & 255u) && budget_exhausted(e)) return -1;
    if (room_nodes(e)) return -1;
    uint32_t prev = e->best_lid[lid];
    if (prev == NONE) {
        int64_t best = INF;
        for (size_t i = 0; i < e->active_count; ++i) {
            uint16_t r = e->active_rid[i]; uint32_t p = e->best_rid[r];
            int64_t cost = e->nodes[p].best + connection(e, r, lid);
            if (cost < best || (cost == best && p < prev)) { best = cost; prev = p; }
        }
        e->work += e->active_count;
        if (e->work > MAX_TRANSITIONS || prev == NONE) return -1;
        e->best_lid[lid] = prev;
        e->best_lid_cost[lid] = best;
        e->active_lid[e->active_lid_count++] = lid;
    }
    uint32_t at = (uint32_t)e->node_count++;
    e->nodes[at] = (Node){
        .value = value, .best = e->best_lid_cost[lid] + word_cost,
        .word_cost = word_cost, .previous = prev, .next_end = e->ends[end],
        .start = (uint16_t)start, .end = (uint16_t)end, .lid = lid, .rid = rid, .value_len = value_len
    };
    e->ends[end] = at; return 0;
}
static int key_byte(const shizc_engine *e, uint32_t key, size_t depth) {
    const unsigned char *k = e->keys + (size_t)key * SHZ_KEY_SIZE;
    if (shz_u16(k + 12) <= depth) return -1;
    return e->strings[shz_u32(k) + depth];
}
static void refine(const shizc_engine *e, uint32_t *lo, uint32_t *hi, size_t depth, int c) {
    uint32_t l = *lo, r = *hi;
    int first = key_byte(e, l, depth), last = key_byte(e, r - 1, depth);
    if (c < first || c > last) { *lo = *hi; return; }
    /* Most continuation bytes have the same value across the entire prefix
       range. They need neither of the two binary searches. */
    if (first != c) {
        while (l < r) { uint32_t m = l + (r - l) / 2; if (key_byte(e, m, depth) < c) l = m + 1; else r = m; }
        *lo = l;
    }
    if (last != c) {
        r = *hi;
        while (l < r) { uint32_t m = l + (r - l) / 2; if (key_byte(e, m, depth) <= c) l = m + 1; else r = m; }
        *hi = l;
    }
}
static int dictionary_nodes(shizc_engine *e, const char *text, size_t length, size_t start) {
    unsigned first_byte = (unsigned char)text[start];
    uint32_t lo = e->first_byte[first_byte], hi = e->first_byte[first_byte + 1];
    size_t max = length - start; if (max > e->maxkey) max = e->maxkey;
    size_t initial_depth = 0;
    if (max >= 3 && first_byte == 0xe3 &&
        (unsigned char)text[start + 1] >= 0x81 && (unsigned char)text[start + 1] <= 0x83) {
        unsigned kana = ((unsigned char)text[start + 1] - 0x81u) * 64u +
                        ((unsigned char)text[start + 2] & 63u);
        lo = e->kana_begin[kana]; hi = e->kana_end[kana]; initial_depth = 2;
    }
    for (size_t depth = initial_depth; depth < max; ++depth) {
        if (depth != initial_depth) refine(e, &lo, &hi, depth, (unsigned char)text[start + depth]);
        if (lo == hi) break;
        const unsigned char *k = e->keys + (size_t)lo * SHZ_KEY_SIZE;
        size_t key_length = shz_u16(k + 12);
        if (hi - lo == 1 && key_length > depth + 1) {
            /* A unique remaining key has no branching prefixes: compare its
               complete suffix once instead of searching byte by byte. */
            if (key_length > max || memcmp(e->strings + shz_u32(k) + depth + 1,
                text + start + depth + 1, key_length - depth - 1)) return 0;
            depth = key_length - 1;
        }
        if (key_length != depth + 1) continue;
        uint32_t first = shz_u32(k + 4), count = shz_u32(k + 8);
        for (uint32_t i = first; i < first + count; ++i) {
            const unsigned char *w = e->words + (size_t)i * SHZ_WORD_SIZE;
            if (add_node(e, start, start + depth + 1, (const char *)e->strings + shz_u32(w),
                         shz_u16(w + 12), shz_u16(w + 8), shz_u16(w + 10), shz_i32(w + 4))) return -1;
        }
        if (hi - lo == 1) return 0;
    }
    return 0;
}
static int user_nodes(shizc_engine *e, const char *text, size_t length) {
    /* Explicit registrations are complete-reading shortcuts, not tokens for
       segmentation. A registered "した" must never occur inside "けした". */
    if (!e->nuser || length > e->maxuser) return 0;
    unsigned first = (unsigned char)text[0];
    uint32_t lo = e->user_first_byte[first], hi = e->user_first_byte[first + 1];
    while (lo < hi) {
        uint32_t middle = lo + (hi - lo) / 2;
        if (strcmp(e->user[middle].key, text) < 0) lo = middle + 1;
        else hi = middle;
    }
    uint32_t begin = (uint32_t)e->node_count;
    uint32_t tail = e->ends[length];
    for (size_t i = lo; i < e->nuser && e->user[i].keylen == length &&
                      !memcmp(e->user[i].key, text, length); ++i) {
        /* Deduplicated entries have identical POS and score. Later ones
           cannot displace earlier ones from the slots before the raw reading. */
        if (i - lo == SHIZC_MAX_CANDIDATES - 1) break;
        UserWord *u = &e->user[i];
        if (add_node(e, 0, length, u->value, u->valuelen,
                     e->unknown_pos, e->unknown_pos, -2000)) return -1;
    }
    /* Viterbi breaks ties by node ID, but backward A* uses insertion order.
       add_node prepends to the end list. Restore just the registration block
       to file order without disturbing the ordering of system candidates. */
    if (e->node_count > begin + 1) {
        e->ends[length] = begin;
        for (uint32_t i = begin; i + 1 < e->node_count; ++i)
            e->nodes[i].next_end = i + 1;
        e->nodes[e->node_count - 1].next_end = tail;
    }
    return 0;
}
static size_t utf8_width(unsigned char c) { return c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4; }
static int ascii_word(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}
static int build_lattice(shizc_engine *e, const char *text, size_t length) {
    e->node_count = 0; e->work = 0;
    for (size_t i = 0; i <= length; ++i) e->ends[i] = NONE;
    if (room_nodes(e)) return -1;
    e->nodes[0] = (Node){.value = "", .best = 0, .previous = NONE, .next_end = NONE};
    e->node_count = 1; e->ends[0] = 0;
    size_t positions = 0, ascii_end = 0;
    for (size_t start = 0; start < length;) {
        if (!(positions++ & 15u) && budget_exhausted(e)) return -1;
        size_t width = utf8_width((unsigned char)text[start]);
        if (e->ends[start] != NONE) {
            prepare_position(e, start);
            if (dictionary_nodes(e, text, length, start)) return -1;
            if (!start && user_nodes(e, text, length)) return -1;
            /* Preserve arbitrary Unicode and ASCII without dropping an input byte. */
            if (add_node(e, start, start + width, text + start, (uint16_t)width,
                         e->unknown_pos, e->unknown_pos, 14000)) return -1;
            if (ascii_word((unsigned char)text[start])) {
                if (ascii_end <= start) {
                    ascii_end = start + 1;
                    while (ascii_end < length && ascii_word((unsigned char)text[ascii_end])) ++ascii_end;
                }
                if (ascii_end > start + 1 && add_node(e, start, ascii_end, text + start, (uint16_t)(ascii_end - start),
                                               e->unknown_pos, e->unknown_pos, 8000)) return -1;
            }
        }
        start += width;
    }
    return 0;
}
static int add_candidate(shizc_result *result, const char *text, int64_t cost) {
    for (size_t i = 0; i < result->count; ++i)
        if (!strcmp(result->items[i].text, text)) return 0;
    if (result->count == SHIZC_MAX_CANDIDATES) return 0;
    shizc_candidate *c = &result->items[result->count++];
    memcpy(c->text, text, strlen(text) + 1); c->cost = cost; return 1;
}
static int first_candidate(shizc_engine *e, size_t length, shizc_result *result) {
    uint32_t best = NONE; int64_t cost = INF;
    for (uint32_t p = e->ends[length]; p != NONE; p = e->nodes[p].next_end) {
        int64_t v = e->nodes[p].best + connection(e, e->nodes[p].rid, 0);
        if (v < cost || (v == cost && p < best)) { cost = v; best = p; }
    }
    if (best == NONE) return -1;
    uint32_t path[SHIZC_MAX_INPUT]; size_t count = 0, bytes = 0;
    for (uint32_t p = best; p != 0; p = e->nodes[p].previous) {
        if (p == NONE || count >= SHIZC_MAX_INPUT) return -1;
        path[count++] = p;
        if (e->nodes[p].value_len >= SHIZC_MAX_OUTPUT - bytes) return -1;
        bytes += e->nodes[p].value_len;
    }
    char output[SHIZC_MAX_OUTPUT]; size_t at = 0;
    while (count) {
        Node *n = &e->nodes[path[--count]];
        memcpy(output + at, n->value, n->value_len); at += n->value_len;
    }
    output[at] = 0; add_candidate(result, output, cost); return 0;
}
static int push_state(shizc_engine *e, uint32_t node, uint32_t next, int64_t g) {
    if (!(e->state_count & 255u) && budget_exhausted(e)) return -1;
    if (e->state_count == MAX_STATES) return -1;
    if (e->state_count == e->states_cap) {
        size_t cap = e->states_cap ? e->states_cap * 2 : 1024;
        if (cap > MAX_STATES) cap = MAX_STATES;
        SearchState *s = realloc(e->states, cap * sizeof *s); if (!s) return -1;
        e->states = s; e->states_cap = cap;
    }
    if (e->heap_count == e->heap_cap) {
        size_t cap = e->heap_cap ? e->heap_cap * 2 : 1024;
        if (cap > MAX_STATES) cap = MAX_STATES;
        Priority *h = realloc(e->heap, cap * sizeof *h); if (!h) return -1;
        e->heap = h; e->heap_cap = cap;
    }
    uint32_t at = (uint32_t)e->state_count++;
    e->states[at] = (SearchState){node, next};
    Priority rank = (g + e->nodes[node].best) * PRIORITY_SCALE + at;
    size_t i = e->heap_count++;
    while (i) {
        size_t parent = (i - 1) / 2;
        if (rank >= e->heap[parent]) break;
        e->heap[i] = e->heap[parent]; i = parent;
    }
    e->heap[i] = rank; return 0;
}
static Priority pop_state(shizc_engine *e) {
    Priority top = e->heap[0], tail = e->heap[--e->heap_count];
    if (!e->heap_count) return top;
    size_t i = 0;
    while (i * 2 + 1 < e->heap_count) {
        size_t child = i * 2 + 1;
        if (child + 1 < e->heap_count && e->heap[child + 1] < e->heap[child]) ++child;
        if (e->heap[child] >= tail) break;
        e->heap[i] = e->heap[child]; i = child;
    }
    e->heap[i] = tail; return top;
}
/* Compare surface bytes across different word boundaries. Stop at a
   shared tail and cap the comparison at one output buffer. */
static int same_suffix(const shizc_engine *e, uint32_t i, uint32_t j) {
    size_t ai = 0, bj = 0, remaining = SHIZC_MAX_OUTPUT;
    while (i != j) {
        if (i == NONE || j == NONE) return 0;
        const Node *a = &e->nodes[e->states[i].node];
        const Node *b = &e->nodes[e->states[j].node];
        size_t n = a->value_len - ai;
        if (n > b->value_len - bj) n = b->value_len - bj;
        if (n >= remaining || memcmp(a->value + ai, b->value + bj, n)) return 0;
        ai += n; bj += n; remaining -= n;
        if (ai == a->value_len) { ai = 0; i = e->states[i].next; }
        if (bj == b->value_len) { bj = 0; j = e->states[j].next; }
    }
    return ai == bj;
}
static void alternatives(shizc_engine *e, const char *input, size_t length, shizc_result *result) {
    int64_t *seen = NULL;
    /* Reserve one slot only until the unchanged reading has appeared. */
    size_t limit = SHIZC_MAX_CANDIDATES - (strcmp(result->items[0].text, input) != 0);
    e->state_count = e->heap_count = 0;
    for (uint32_t p = e->ends[length]; p != NONE; p = e->nodes[p].next_end)
        if (push_state(e, p, NONE, connection(e, e->nodes[p].rid, 0))) return;
    for (size_t expansions = 0; e->heap_count && expansions < MAX_EXPANSIONS &&
                               result->count < limit; ++expansions) {
        /* Popping duplicates need not push any states or sample the clock.
           Reuse the finished Viterbi pass's scratch space on long searches. */
        if (expansions && !(expansions & 255u)) {
            if (budget_exhausted(e)) return;
            if (!seen) {
                seen = e->best_lid_cost;
                memset(seen, 0, e->pos * sizeof *seen);
            }
        }
        Priority top = pop_state(e);
        /* Subtract the low half first for exact division even on negatives. */
        uint32_t index = (uint32_t)top;
        int64_t estimate = (top - index) / PRIORITY_SCALE;
        SearchState s = e->states[index]; Node *n = &e->nodes[s.node];
        if (s.node == 0) {
            char output[SHIZC_MAX_OUTPUT]; size_t bytes = 0;
            uint32_t p = s.next;
            for (; p != NONE; p = e->states[p].next) {
                Node *part = &e->nodes[e->states[p].node];
                if (part->value_len >= SHIZC_MAX_OUTPUT - bytes) break;
                memcpy(output + bytes, part->value, part->value_len); bytes += part->value_len;
            }
            if (p == NONE) {
                output[bytes] = 0;
                if (add_candidate(result, output, estimate) && bytes == length &&
                    !memcmp(output, input, length)) limit = SHIZC_MAX_CANDIDATES;
            }
            continue;
        }
        /* Equal start and left POS give the same possible prefixes and
           transition costs. A* pops the cheapest equivalent suffix first.
           Collisions only evict an entry, never suppress a distinct path. */
        if (seen) {
            uint32_t slot = (n->lid + n->start * 53u) % e->pos;
            if (seen[slot]) {
                uint32_t previous = (uint32_t)seen[slot] - 1;
                const Node *old = &e->nodes[e->states[previous].node];
                if (old->start == n->start && old->lid == n->lid &&
                    same_suffix(e, previous, index)) continue;
            }
            seen[slot] = index + 1;
        }
        /* estimate includes the best prefix through n. Recover the suffix
           at this boundary once for all possible predecessors. */
        int64_t suffix = estimate - n->best + n->word_cost;
        for (uint32_t p = e->ends[n->start]; p != NONE; p = e->nodes[p].next_end) {
            int64_t g = suffix + connection(e, e->nodes[p].rid, n->lid);
            if (push_state(e, p, index, g)) return;
        }
    }
}
int shizc_convert(shizc_engine *e, const char *reading, shizc_result *result,
                  char *error, size_t cap) {
    clear_error(error, cap);
    if (result) result->count = 0;
    if (!e || !reading || !result) { message(error, cap, "invalid conversion argument"); return -1; }
    size_t length = strnlen(reading, SHIZC_MAX_INPUT);
    if (length == SHIZC_MAX_INPUT || (length && !shz_valid_text(reading, length))) {
        message(error, cap, "input must be UTF-8 text shorter than %d bytes", SHIZC_MAX_INPUT); return -1;
    }
    if (!length) { add_candidate(result, "", 0); return 0; }
    /* A caller may reconvert a previous candidate into the same result.
       Fallback edges borrow these bytes until the last alternative is built. */
    char input[SHIZC_MAX_INPUT];
    memcpy(input, reading, length + 1);
    e->budget_expired = 0;
    if (clock_gettime(CLOCK_MONOTONIC, &e->deadline)) {
        message(error, cap, "cannot start conversion timer"); return -1;
    }
    e->deadline.tv_nsec += CONVERSION_BUDGET_NS;
    if (e->deadline.tv_nsec >= 1000000000L) {
        e->deadline.tv_nsec -= 1000000000L; ++e->deadline.tv_sec;
    }
    if (build_lattice(e, input, length)) {
        message(error, cap, e->budget_expired ? "conversion time limit exceeded" :
                                               "conversion resource limit exceeded"); return -1;
    }
    if (first_candidate(e, length, result)) {
        result->count = 0; message(error, cap, "converted text exceeds output limit"); return -1;
    }
    alternatives(e, input, length, result);
    add_candidate(result, input, INF);
    return 0;
}
