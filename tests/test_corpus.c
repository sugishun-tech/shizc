/* SPDX-License-Identifier: BSD-3-Clause
 * Offline differential test of every system reading. No personal dictionary. */
#define _POSIX_C_SOURCE 200809L
#include "shizc.h"
#include "dict_format.h"
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

static const unsigned char *keys, *words, *matrix;
static const char *strings, *reading = "dictionary";
static size_t nkeys, pos, unknown, retries;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s: %s\n", \
    __FILE__, __LINE__, reading, #x); exit(1); } } while (0)

static int compare_key(const void *text, const void *key) {
    return strcmp(text, strings + shz_u32(key));
}

/* At each byte boundary keep the minimum cost for every reachable right
 * POS. Exhaustively try predecessors, including the BOS/EOS transitions. */
typedef struct { size_t right; int64_t cost; } Choice;
static struct { size_t count; Choice *items; } dp[SHIZC_MAX_INPUT];

static int64_t previous(size_t start, size_t left) {
    int64_t best = INT64_MAX;
    for (size_t i = 0; i < dp[start].count; ++i) {
        Choice p = dp[start].items[i];
        int64_t cost = p.cost + shz_i16(matrix + 2 * (p.right * pos + left));
        if (cost < best) best = cost;
    }
    return best;
}

static void relax(size_t start, size_t end, size_t left, size_t right, int32_t cost) {
    int64_t total = previous(start, left) + cost;
    for (size_t i = 0; i < dp[end].count; ++i) {
        Choice *p = &dp[end].items[i];
        if (p->right != right) continue;
        if (total < p->cost) p->cost = total;
        return;
    }
    CHECK(dp[end].count < pos);
    dp[end].items[dp[end].count++] = (Choice){right, total};
}

static int64_t minimum_cost(void) {
    size_t length = strlen(reading);
    for (size_t i = 0; i <= length; ++i) dp[i].count = 0;
    dp[0].items[dp[0].count++] = (Choice){0, 0};
    for (size_t i = 0; i < length; ++i) {
        if (!dp[i].count) continue; /* UTF-8 continuation byte */
        size_t end = i + 1;
        while ((reading[end] & 0xc0) == 0x80) ++end;
        relax(i, end, unknown, unknown, 14000);
        size_t run = strspn(reading + i, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_");
        if (run >= 2) relax(i, i + run, unknown, unknown, 8000);

        /* Exact binary searches for all prefixes, independent of the
         * converter's range narrowing, kana index and predecessor caches. */
        for (; end <= length; ++end) {
            if ((reading[end] & 0xc0) == 0x80) continue;
            char prefix[SHIZC_MAX_INPUT];
            memcpy(prefix, reading + i, end - i);
            prefix[end - i] = 0;
            const unsigned char *k = bsearch(prefix, keys, nkeys, SHZ_KEY_SIZE, compare_key);
            if (!k) continue;
            const unsigned char *word = words + shz_u32(k + 4) * SHZ_WORD_SIZE;
            for (uint32_t j = 0; j < shz_u32(k + 8); ++j, word += SHZ_WORD_SIZE)
                relax(i, end, shz_u16(word + 8), shz_u16(word + 10), shz_i32(word + 4));
        }
    }
    return previous(length, 0);
}

static void check_reading(shizc_engine *engine) {
    static shizc_result result;
    char error[256];
    int status = shizc_convert(engine, reading, &result, error, sizeof error);
    /* The real wall-clock budget includes descheduling on busy machines.
     * Retry only a timeout, once, and report every such retry. */
    if (status && !strcmp(error, "conversion time limit exceeded")) {
        ++retries;
        status = shizc_convert(engine, reading, &result, error, sizeof error);
    }
    if (status) {
        fprintf(stderr, "%s: %s\n", reading, error);
        exit(1);
    }
    CHECK(result.count && result.count <= SHIZC_MAX_CANDIDATES);
    int original = 0;
    for (size_t i = 0; i < result.count; ++i) {
        const shizc_candidate *c = &result.items[i];
        size_t n = strnlen(c->text, sizeof c->text);
        CHECK(n && n < sizeof c->text && shz_valid_text(c->text, n));
        if (!strcmp(c->text, reading)) original = 1;
        if (i) CHECK(c->cost >= result.items[i - 1].cost);
        for (size_t j = 0; j < i; ++j) CHECK(strcmp(c->text, result.items[j].text));
    }
    CHECK(original);
    int64_t expected = minimum_cost();
    if (expected != result.items[0].cost) {
        fprintf(stderr, "%s: first cost %" PRId64 ", expected %" PRId64 "\n",
                reading, result.items[0].cost, expected);
        exit(1);
    }
}

int main(int argc, char **argv) {
    if (argc != 2) { fprintf(stderr, "usage: %s shizc.dat\n", argv[0]); return 2; }
    /* Have the public loader validate the exact file mapped below. */
    int fd = open(argv[1], O_RDONLY | O_NONBLOCK);
    if (fd < 0) { perror(argv[1]); return 1; }
    char path[64], error[256];
    snprintf(path, sizeof path, "/proc/self/fd/%d", fd);
    shizc_engine *engine = shizc_engine_open(path, NULL, error, sizeof error);
    if (!engine) { fprintf(stderr, "%s\n", error); close(fd); return 1; }
    struct stat st;
    CHECK(fstat(fd, &st) == 0);
    const unsigned char *h = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    CHECK(h != MAP_FAILED);
    keys = h + shz_u64(h + 24);
    words = h + shz_u64(h + 32);
    strings = (const char *)h + shz_u64(h + 40);
    matrix = h + shz_u64(h + 56);
    nkeys = shz_u32(h + 64);
    pos = shz_u32(h + 72);
    unknown = pos > 1851 ? 1851 : pos > 1 ? 1 : 0;
    size_t longest = shz_u32(h + 76);
    Choice *storage = calloc((longest + 1) * pos, sizeof *storage);
    CHECK(storage);
    for (size_t i = 0; i <= longest; ++i) dp[i].items = storage + i * pos;
    for (size_t i = 0; i < nkeys; ++i) {
        reading = strings + shz_u32(keys + i * SHZ_KEY_SIZE);
        check_reading(engine);
    }
    printf("corpus: %zu readings, %zu timeout retries, minimum costs and candidate invariants passed\n",
           nkeys, retries);
    free(storage);
    munmap((void *)h, st.st_size);
    shizc_engine_close(engine);
    return 0;
}
