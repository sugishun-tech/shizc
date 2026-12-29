/* SPDX-License-Identifier: BSD-3-Clause */
#define _POSIX_C_SOURCE 200809L
#include "shizc.h"
#include "dict_format.h"
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* Linker wrapping affects this test binary only. Normal checks use real time;
   these controls make deadline/failure coverage independent of machine load. */
int __real_clock_gettime(clockid_t clock_id, struct timespec *time);
static unsigned clock_calls, clock_expire_after, clock_fail_after;
int __wrap_clock_gettime(clockid_t clock_id, struct timespec *time) {
    if (!clock_expire_after && !clock_fail_after)
        return __real_clock_gettime(clock_id, time);
    ++clock_calls;
    if (clock_fail_after && clock_calls >= clock_fail_after) { errno = EIO; return -1; }
    time->tv_sec = 123;
    time->tv_nsec = clock_expire_after && clock_calls >= clock_expire_after ? 100000000L : 0;
    return 0;
}
static unsigned checks;
#define CHECK(x) do { ++checks; if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); exit(1); } } while (0)
static uint32_t rng = 0xa3874a29;
static uint32_t random32(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }
static int has(const shizc_result *r, const char *s) {
    for (size_t i = 0; i < r->count; ++i) if (!strcmp(r->items[i].text, s)) return 1;
    return 0;
}
static void same_results(const shizc_result *a, const shizc_result *b) {
    CHECK(a->count == b->count);
    for (size_t i = 0; i < a->count; ++i) {
        CHECK(!strcmp(a->items[i].text, b->items[i].text));
        CHECK(a->items[i].cost == b->items[i].cost);
    }
}
static void check_results(const shizc_result *r, const char *reading) {
    CHECK(r->count >= 1 && r->count <= SHIZC_MAX_CANDIDATES);
    CHECK(has(r, reading));
    for (size_t i = 0; i < r->count; ++i) {
        size_t n = strnlen(r->items[i].text, SHIZC_MAX_OUTPUT);
        CHECK(n < SHIZC_MAX_OUTPUT); CHECK(shizc_utf8_valid(r->items[i].text, n));
        for (size_t j = 0; j < i; ++j) CHECK(strcmp(r->items[i].text, r->items[j].text) != 0);
        if (i) CHECK(r->items[i].cost >= r->items[i - 1].cost);
    }
}
static void write_all(int fd, const void *buf, size_t n) {
    const unsigned char *p = buf;
    while (n) { ssize_t k = write(fd, p, n); CHECK(k > 0); p += k; n -= (size_t)k; }
}
static void corruption_tests(const char *path) {
    FILE *f = fopen(path, "rb"); CHECK(f != NULL);
    CHECK(fseek(f, 0, SEEK_END) == 0); long length = ftell(f); CHECK(length > SHZ_HEADER);
    CHECK(fseek(f, 0, SEEK_SET) == 0);
    size_t n = (size_t)length; unsigned char *original = malloc(n), *copy = malloc(n);
    CHECK(original && copy); CHECK(fread(original, 1, n, f) == n); fclose(f);
    char tmp[] = "/tmp/shizc-corrupt-XXXXXX", error[256]; int fd = mkstemp(tmp); CHECK(fd >= 0);
    /* Verify bounds independently of the checksum for key/word offsets,
       first-word indices and counts. */
    const size_t fields[] = {SHZ_HEADER, SHZ_HEADER + 4, SHZ_HEADER + 8, shz_u64(original + 32)};
    for (size_t i = 0; i < sizeof fields / sizeof fields[0]; ++i) {
        memcpy(copy, original, n);
        shz_p32(copy + fields[i], UINT32_MAX);
        uint64_t h = shz_hash(SHZ_FNV_OFFSET, copy, 88);
        shz_p64(copy + 88, shz_hash(h, copy + SHZ_HEADER, n - SHZ_HEADER));
        CHECK(lseek(fd, 0, SEEK_SET) == 0); write_all(fd, copy, n);
        CHECK(shizc_engine_open(tmp, NULL, error, sizeof error) == NULL);
        CHECK(strstr(error, "invalid or unsupported") != NULL);
    }
    /* Both random byte damage and plausible headers with recomputed checksums. */
    for (unsigned round = 0; round < 120; ++round) {
        memcpy(copy, original, n);
        size_t offset = round < SHZ_HEADER ? round : (size_t)(random32() % n);
        copy[offset] ^= (unsigned char)(1u << (round % 8));
        if (round & 1u) {
            uint64_t h = shz_hash(SHZ_FNV_OFFSET, copy, 88);
            h = shz_hash(h, copy + SHZ_HEADER, n - SHZ_HEADER); shz_p64(copy + 88, h);
        }
        CHECK(ftruncate(fd, 0) == 0); CHECK(lseek(fd, 0, SEEK_SET) == 0); write_all(fd, copy, n);
        shizc_engine *e = shizc_engine_open(tmp, NULL, error, sizeof error);
        /* Rechecksummed text/cost mutations may form a valid, different dictionary. */
        if (e) {
            shizc_result *r = calloc(1, sizeof *r); CHECK(r != NULL);
            CHECK(shizc_convert(e, "あい", r, error, sizeof error) == 0);
            check_results(r, "あい"); free(r); shizc_engine_close(e);
        } else CHECK(error[0]);
    }
    const size_t cuts[] = {0, 1, 7, 8, 32, 95, 96, 97};
    for (size_t i = 0; i < sizeof cuts / sizeof cuts[0]; ++i) {
        CHECK(ftruncate(fd, 0) == 0); CHECK(lseek(fd, 0, SEEK_SET) == 0); write_all(fd, original, cuts[i]);
        CHECK(shizc_engine_open(tmp, NULL, error, sizeof error) == NULL);
    }
    close(fd); unlink(tmp); free(copy); free(original);
}
static void user_index_tests(const char *path) {
    char error[256], user[] = "/tmp/shizc-user-index-XXXXXX";
    int fd = mkstemp(user); CHECK(fd >= 0);
    const char *entries = "ねこ\tZ-first\r\nねこ\tA-second\nねこ\tZ-first\n"
                          "ねこ\tD-third\nねこ\tB-fourth\n"
                          "abc\tAlphabet\na\tLetter\nab\tPrefix\n"
                          "あい\tLongKana\nあ\tShortKana\n";
    write_all(fd, entries, strlen(entries)); CHECK(close(fd) == 0);
    shizc_engine *e = shizc_engine_open(path, user, error, sizeof error); CHECK(e);
    shizc_result *r = calloc(1, sizeof *r); CHECK(r);
    CHECK(shizc_convert(e, "ねこ", r, error, sizeof error) == 0);
    CHECK(!strcmp(r->items[0].text, "Z-first"));
    CHECK(r->count >= 4);
    CHECK(!strcmp(r->items[1].text, "A-second"));
    CHECK(!strcmp(r->items[2].text, "D-third"));
    CHECK(!strcmp(r->items[3].text, "B-fourth")); check_results(r, "ねこ");
    const char *readings[] = {"a", "ab", "abc", "あ", "あい"};
    const char *surfaces[] = {"Letter", "Prefix", "Alphabet", "ShortKana", "LongKana"};
    for (size_t i = 0; i < sizeof readings / sizeof *readings; ++i) {
        CHECK(shizc_convert(e, readings[i], r, error, sizeof error) == 0);
        CHECK(has(r, surfaces[i])); check_results(r, readings[i]);
    }
    shizc_engine_close(e);
    fd = open(user, O_WRONLY | O_TRUNC); CHECK(fd >= 0);
    /* When there are more registrations than slots, keep the earliest ones. */
    for (unsigned i = 0; i < 40; ++i) CHECK(dprintf(fd, "した\titem-%u\n", i) > 0);
    CHECK(close(fd) == 0);
    e = shizc_engine_open(path, user, error, sizeof error); CHECK(e);
    CHECK(shizc_convert(e, "した", r, error, sizeof error) == 0);
    CHECK(r->count == SHIZC_MAX_CANDIDATES);
    for (unsigned i = 0; i < SHIZC_MAX_CANDIDATES - 1; ++i) {
        char expected[32]; snprintf(expected, sizeof expected, "item-%u", i);
        CHECK(!strcmp(r->items[i].text, expected));
    }
    CHECK(!strcmp(r->items[r->count - 1].text, "した"));
    check_results(r, "した"); shizc_engine_close(e);
    /* If the first or last registration already supplies the raw reading,
       the system word still fits into slot 32. */
    const unsigned positions[] = {0, SHIZC_MAX_CANDIDATES - 2};
    for (size_t j = 0; j < sizeof positions / sizeof positions[0]; ++j) {
        unsigned raw = positions[j];
        fd = open(user, O_WRONLY | O_TRUNC); CHECK(fd >= 0);
        for (unsigned i = 0; i < SHIZC_MAX_CANDIDATES - 1; ++i) {
            if (i == raw) CHECK(dprintf(fd, "ねこ\tねこ\n") > 0);
            else CHECK(dprintf(fd, "ねこ\titem-%u\n", i) > 0);
        }
        CHECK(close(fd) == 0);
        e = shizc_engine_open(path, user, error, sizeof error); CHECK(e);
        CHECK(shizc_convert(e, "ねこ", r, error, sizeof error) == 0);
        CHECK(r->count == SHIZC_MAX_CANDIDATES);
        CHECK(!strcmp(r->items[raw].text, "ねこ"));
        CHECK(!strcmp(r->items[r->count - 1].text, "猫"));
        check_results(r, "ねこ"); shizc_engine_close(e);
    }
    fd = open(user, O_WRONLY | O_TRUNC); CHECK(fd >= 0);
    for (unsigned i = 0; i < 4096; ++i) write_all(fd, "あ\t🧪-only\n", strlen("あ\t🧪-only\n"));
    CHECK(close(fd) == 0);
    e = shizc_engine_open(path, user, error, sizeof error); CHECK(e);
    char reading[301];
    for (size_t i = 0; i < 100; ++i) {
        memcpy(reading + 3 * i, "あ", 3);
    }
    reading[300] = 0;
    /* Reimported duplicate words are deduplicated. A repeated reading cannot
       introduce an exact-only user shortcut at any of its 100 boundaries. */
    CHECK(shizc_convert(e, "あ", r, error, sizeof error) == 0);
    CHECK(has(r, "🧪-only"));
    CHECK(shizc_convert(e, reading, r, error, sizeof error) == 0);
    for (size_t i = 0; i < r->count; ++i) CHECK(!strstr(r->items[i].text, "🧪-only"));
    check_results(r, reading);
    shizc_engine_close(e);
    fd = open(user, O_WRONLY | O_APPEND); CHECK(fd >= 0);
    write_all(fd, "あ\t亜\n", strlen("あ\t亜\n")); CHECK(close(fd) == 0);
    CHECK(shizc_engine_open(path, user, error, sizeof error) == NULL);
    CHECK(error[0]); CHECK(unlink(user) == 0); free(r);
}
static void user_exact_tests(const char *path) {
    char error[256], user[] = "/tmp/shizc-user-exact-XXXXXX";
    int fd = mkstemp(user); CHECK(fd >= 0);
    const char *entries = "した\t↓\nした\t👇\nした\t↓\n"
                          "ねこ\t🐈-only\na\tASCII-only\nにゃ\tNyA-only\n";
    write_all(fd, entries, strlen(entries)); CHECK(close(fd) == 0);
    shizc_engine *base = shizc_engine_open(path, NULL, error, sizeof error); CHECK(base);
    shizc_engine *exact = shizc_engine_open(path, user, error, sizeof error); CHECK(exact);
    shizc_result *a = calloc(1, sizeof *a), *b = calloc(1, sizeof *b); CHECK(a && b);
    CHECK(shizc_convert(exact, "した", a, error, sizeof error) == 0);
    CHECK(has(a, "↓") && has(a, "👇")); check_results(a, "した");
    const char *readings[] = {"し", "けした", "したい", "あした", "したした", "けしたい",
        "あしたけした", "したねこ", "ねこした", "aしたb", " した", "した ", "シタ",
        "SHITA", "した。", "けし", "ねこです", "にゃにゃ", "あにゃ", "nyanya", "aa", "ab", "_a",
        "x", "あ", "あい", "えあ", "", "😀した😀"};
    for (size_t i = 0; i < sizeof readings / sizeof *readings; ++i) {
        CHECK(shizc_convert(base, readings[i], a, error, sizeof error) == 0);
        CHECK(shizc_convert(exact, readings[i], b, error, sizeof error) == 0);
        same_results(a, b); check_results(b, readings[i]);
    }
    CHECK(shizc_convert(exact, "a", a, error, sizeof error) == 0); CHECK(has(a, "ASCII-only"));
    CHECK(shizc_convert(exact, "にゃ", a, error, sizeof error) == 0); CHECK(has(a, "NyA-only"));
    free(a); free(b); shizc_engine_close(base); shizc_engine_close(exact); CHECK(unlink(user) == 0);
}
static void deadline_tests(const char *path) {
    char error[256];
    shizc_engine *e = shizc_engine_open(path, NULL, error, sizeof error); CHECK(e);
    shizc_result *r = calloc(1, sizeof *r); CHECK(r);
    char reading[] = "あい";
    clock_calls = 0; clock_expire_after = 2;
    CHECK(shizc_convert(e, reading, r, error, sizeof error) == -1);
    CHECK(r->count == 0); CHECK(strstr(error, "time limit") != NULL);
    CHECK(!strcmp(reading, "あい"));
    /* The exact first candidate is retained when only optional A* times out. */
    clock_calls = 0; clock_expire_after = 3;
    CHECK(shizc_convert(e, reading, r, error, sizeof error) == 0);
    CHECK(!strcmp(r->items[0].text, "亜伊") && r->items[0].cost == 300);
    CHECK(r->count == 2); CHECK(!error[0]); check_results(r, reading);
    clock_calls = 0; clock_expire_after = 0; clock_fail_after = 1;
    CHECK(shizc_convert(e, reading, r, error, sizeof error) == -1);
    CHECK(r->count == 0); CHECK(strstr(error, "timer") != NULL);
    clock_calls = 0; clock_fail_after = 2;
    CHECK(shizc_convert(e, reading, r, error, sizeof error) == -1);
    CHECK(r->count == 0); CHECK(error[0]);
    clock_calls = 0; clock_fail_after = 3;
    CHECK(shizc_convert(e, reading, r, error, sizeof error) == 0);
    CHECK(!strcmp(r->items[0].text, "亜伊")); check_results(r, reading);
    clock_calls = clock_expire_after = clock_fail_after = 0;
    CHECK(shizc_convert(e, reading, r, error, sizeof error) == 0);
    CHECK(r->count >= 4); CHECK(!strcmp(r->items[0].text, "亜伊"));
    check_results(r, reading); free(r); shizc_engine_close(e);
}
static void branching_limit_test(int dense) {
    /* A valid high-branching dictionary exercises the bounded failure path,
       including a second conversion on the same engine after it aborts. */
    enum { POS = 256, WORDOFF = SHZ_HEADER + SHZ_KEY_SIZE,
           STROFF = WORDOFF + POS * SHZ_WORD_SIZE, MATOFF = (STROFF + 4 + 7) & ~7,
           BYTES = MATOFF + 2 * POS * POS };
    unsigned char *data = calloc(1, BYTES); CHECK(data);
    memcpy(data, SHZ_MAGIC, 8); shz_p32(data + 8, 1); shz_p32(data + 12, SHZ_HEADER);
    shz_p64(data + 16, BYTES); shz_p64(data + 24, SHZ_HEADER);
    shz_p64(data + 32, WORDOFF); shz_p64(data + 40, STROFF); shz_p64(data + 48, 4);
    shz_p64(data + 56, MATOFF); shz_p32(data + 64, 1); shz_p32(data + 68, POS);
    shz_p32(data + 72, POS); shz_p32(data + 76, 1); shz_p64(data + 80, POS * POS);
    shz_p32(data + SHZ_HEADER + 8, POS); shz_p16(data + SHZ_HEADER + 12, 1);
    memcpy(data + STROFF, "a\0x\0", 4);
    for (unsigned i = 0; i < POS; ++i) {
        unsigned char *word = data + WORDOFF + i * SHZ_WORD_SIZE;
        shz_p32(word, 2); shz_p32(word + 4, 100); shz_p16(word + 8, (uint16_t)(dense ? i : 1));
        shz_p16(word + 10, (uint16_t)i); shz_p16(word + 12, 1);
    }
    uint64_t hash = shz_hash(SHZ_FNV_OFFSET, data, 88);
    hash = shz_hash(hash, data + SHZ_HEADER, BYTES - SHZ_HEADER); shz_p64(data + 88, hash);
    char path[] = "/tmp/shizc-branching-XXXXXX", error[256];
    int fd = mkstemp(path); CHECK(fd >= 0); write_all(fd, data, BYTES);
    CHECK(close(fd) == 0); free(data);
    shizc_engine *e = shizc_engine_open(path, NULL, error, sizeof error); CHECK(e);
    shizc_result *r = calloc(1, sizeof *r); CHECK(r);
    char reading[701]; memset(reading, 'a', sizeof reading - 1); reading[sizeof reading - 1] = 0;
    /* Hold time constant. With 256 left POS the transition budget is
       exhausted first, with just one the lattice hits the node limit. */
    clock_calls = 0; clock_expire_after = UINT32_MAX;
    CHECK(shizc_convert(e, reading, r, error, sizeof error) == -1);
    CHECK(r->count == 0); CHECK(strstr(error, "resource limit exceeded") != NULL);
    clock_calls = clock_expire_after = 0;
    CHECK(shizc_convert(e, "aa", r, error, sizeof error) == 0);
    CHECK(!strcmp(r->items[0].text, "xx")); check_results(r, "aa");
    free(r); shizc_engine_close(e); CHECK(unlink(path) == 0);
}
/* Independent forward enumeration for every 1..4-kana input over あいうえお.
   Mirror the small fixture as plain words, not the compiled indices. Include
   negative costs, an equal-cost pair, two paths yielding 亜伊 and unknown お. */
typedef struct { char text[13]; int cost; } Path;
typedef struct { Path paths[128]; size_t count; } Paths;
static void enumerate(Paths *out, const char *reading, int prev, int cost, char *text, size_t used) {
    static const int transition[3][3] = {{0, 10, 50}, {20, 30, 40}, {60, 70, 80}};
    static const struct { const char *key, *surface; int left, right, cost; } words[] = {
        {"あ", "亜", 1, 2, 100}, {"あ", "阿", 1, 2, 200}, {"い", "伊", 1, 1, 100},
        {"あい", "愛", 2, 2, 500}, {"あい", "亜伊", 1, 1, 400}, {"え", "絵", 2, 1, -50},
        {"う", "宇", 1, 1, 100}, {"う", "羽", 2, 2, 20}
    };
    if (!*reading) {
        text[used] = 0;
        cost += transition[prev][0];
        for (size_t i = 0; i < out->count; ++i) {
            if (strcmp(text, out->paths[i].text)) continue;
            if (cost < out->paths[i].cost) out->paths[i].cost = cost;
            return;
        }
        CHECK(out->count < sizeof out->paths / sizeof out->paths[0]);
        Path *p = &out->paths[out->count++];
        memcpy(p->text, text, used + 1);
        p->cost = cost;
        return;
    }
    for (size_t i = 0; i < sizeof words / sizeof words[0]; ++i) {
        size_t n = strlen(words[i].key), v = strlen(words[i].surface);
        if (strncmp(reading, words[i].key, n)) continue;
        memcpy(text + used, words[i].surface, v);
        enumerate(out, reading + n, words[i].right,
                  cost + transition[prev][words[i].left] + words[i].cost, text, used + v);
    }
    memcpy(text + used, reading, 3);
    enumerate(out, reading + 3, 1, cost + transition[prev][1] + 14000, text, used + 3);
}
static int by_cost(const void *a, const void *b) {
    return ((const Path *)a)->cost - ((const Path *)b)->cost;
}
static void oracle_tests(shizc_engine *e, shizc_result *r) {
    char error[256];
    for (unsigned len = 1, total = 5; len <= 4; ++len, total *= 5) {
        for (unsigned code = 0; code < total; ++code) {
            char reading[13] = {0}, text[13]; unsigned value = code;
            for (unsigned i = 0; i < len; ++i, value /= 5)
                memcpy(reading + 3 * i, "あいうえお" + 3 * (value % 5), 3);
            Paths expected = {0};
            enumerate(&expected, reading, 0, 0, text, 0);
            qsort(expected.paths, expected.count, sizeof(Path), by_cost);
            CHECK(shizc_convert(e, reading, r, error, sizeof error) == 0);
            check_results(r, reading);
            size_t limit = expected.count < SHIZC_MAX_CANDIDATES ? expected.count : SHIZC_MAX_CANDIDATES;
            CHECK(r->count == limit);
            for (size_t i = 0; i < limit; ++i) {
                const shizc_candidate *c = &r->items[i];
                /* Only the last slot may be filled by the raw fallback. */
                if (i == SHIZC_MAX_CANDIDATES - 1 && !strcmp(c->text, reading)) break;
                CHECK(c->cost == expected.paths[i].cost);
                /* Tied paths need not be returned in qsort order. */
                size_t j = 0;
                while (j < expected.count && strcmp(c->text, expected.paths[j].text)) ++j;
                CHECK(j < expected.count && c->cost == expected.paths[j].cost);
            }
        }
    }
    CHECK(shizc_convert(e, "う", r, error, sizeof error) == 0);
    CHECK(!strcmp(r->items[0].text, "宇") && !strcmp(r->items[1].text, "羽"));
    /* Exercise negative priorities for both the Viterbi path and A*. */
    CHECK(shizc_convert(e, "xう", r, error, sizeof error) == 0);
    CHECK(r->count >= 2 && r->items[0].cost == -870 && r->items[1].cost == -840);
    CHECK(!strcmp(r->items[1].text, "0123456789abcdefghijklmnopqrstuv宇"));
    /* Reuse a candidate buffer as the reading. The longer winner must
       not overwrite the raw bytes needed by the remaining paths. */
    shizc_result *reuse = calloc(1, sizeof *reuse); CHECK(reuse);
    for (size_t i = 0; i < r->count; ++i) {
        strcpy(reuse->items[i].text, "xう");
        CHECK(shizc_convert(e, reuse->items[i].text, reuse, error, sizeof error) == 0);
        same_results(r, reuse);
    }
    free(reuse);
    /* x expands to 32 bytes, y to 31. Stay exact at 4095, fail at 4096,
       then convert again on the same engine without retaining stale state. */
    char input[129]; memset(input, 'x', 128); input[128] = 0;
    CHECK(shizc_convert(e, input, r, error, sizeof error) == -1);
    CHECK(!r->count && strstr(error, "output limit"));
    input[127] = 'y';
    CHECK(shizc_convert(e, input, r, error, sizeof error) == 0);
    CHECK(strlen(r->items[0].text) == SHIZC_MAX_OUTPUT - 1);
    check_results(r, input);
}
static void fixture_tests(const char *path) {
    char error[256]; shizc_engine *e = shizc_engine_open(path, NULL, error, sizeof error); CHECK(e);
    shizc_result *r = calloc(1, sizeof *r); CHECK(r);
    oracle_tests(e, r);
    CHECK(shizc_convert(e, "あい", r, error, sizeof error) == 0);
    CHECK(r->count >= 4);
    CHECK(strcmp(r->items[0].text, "亜伊") == 0 && r->items[0].cost == 300);
    CHECK(strcmp(r->items[1].text, "阿伊") == 0 && r->items[1].cost == 400);
    CHECK(strcmp(r->items[2].text, "愛") == 0 && r->items[2].cost == 610);
    check_results(r, "あい");
    CHECK(shizc_convert(e, "えあ", r, error, sizeof error) == 0);
    CHECK(strcmp(r->items[0].text, "絵亜") == 0 && r->items[0].cost == 190);
    const char *pieces[] = {"あ", "い", "え", "ねこ", "a", "Z", "1", "_", "界", "😀", "🧪", "、", "　"};
    for (unsigned round = 0; round < 300; ++round) {
        char input[256] = {0}; size_t at = 0, count = random32() % 30;
        for (size_t i = 0; i < count; ++i) {
            const char *p = pieces[random32() % (sizeof pieces / sizeof pieces[0])];
            size_t bytes = strlen(p); memcpy(input + at, p, bytes + 1); at += bytes;
        }
        CHECK(shizc_convert(e, input, r, error, sizeof error) == 0); check_results(r, input);
    }
    char user[] = "/tmp/shizc-user-XXXXXX"; int fd = mkstemp(user); CHECK(fd >= 0);
    const char *entry = "# explicit local dictionary\nねこ\t我が家の猫\n";
    write_all(fd, entry, strlen(entry)); close(fd);
    shizc_engine *ue = shizc_engine_open(path, user, error, sizeof error); CHECK(ue);
    CHECK(shizc_convert(ue, "ねこ", r, error, sizeof error) == 0);
    CHECK(!strcmp(r->items[0].text, "我が家の猫")); shizc_engine_close(ue);
    fd = open(user, O_WRONLY | O_TRUNC); CHECK(fd >= 0);
    const char *bad = "ねこ\t\n"; write_all(fd, bad, strlen(bad)); close(fd);
    CHECK(shizc_engine_open(path, user, error, sizeof error) == NULL);
    fd = open(user, O_WRONLY | O_TRUNC); CHECK(fd >= 0);
    const char nul[] = "ねこ\t猫\0unparsed"; write_all(fd, nul, sizeof nul - 1); close(fd);
    CHECK(shizc_engine_open(path, user, error, sizeof error) == NULL);
    unlink(user);
    CHECK(shizc_engine_open(path, user, error, sizeof error) == NULL);
    free(r); shizc_engine_close(e); corruption_tests(path); user_index_tests(path);
    user_exact_tests(path); deadline_tests(path);
}
int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: test_engine DICTIONARY.dat [FIXTURE.dat]\n"); return 2; }
    char error[256]; shizc_engine *e = shizc_engine_open(argv[1], NULL, error, sizeof error);
    if (!e) { fprintf(stderr, "%s\n", error); return 1; }
    shizc_result *r = calloc(1, sizeof *r); CHECK(r);
    const char *samples[] = {"", "にほんご", "ねこ", "とうきょう", "きょうはいいてんきです",
        "わたしはぷろぐらまーです", "にほんごをにゅうりょくする", "😀", "abc_XYZ123", "𠮷野家", "かな。", "a b"};
    for (size_t i = 0; i < sizeof samples / sizeof samples[0]; ++i) {
        CHECK(shizc_convert(e, samples[i], r, error, sizeof error) == 0); check_results(r, samples[i]);
    }
    /* Multiple segmentations and POS tags yield identical kana. Previously
       the entire search budget was spent on the unchanged reading, so
       cycling with Space could never display an alternative. Freeze only
       the test clock to exercise the state limit independently of CPU load. */
    char repeated[10 * (sizeof "あれ" - 1) + 1] = "";
    clock_calls = 0; clock_expire_after = UINT32_MAX;
    for (unsigned i = 0; i < 10; ++i) strcat(repeated, "あれ");
    CHECK(shizc_convert(e, repeated, r, error, sizeof error) == 0);
    CHECK(r->count > 1); check_results(r, repeated);
    clock_calls = clock_expire_after = 0;
    CHECK(shizc_convert(e, "にほんご", r, error, sizeof error) == 0);
    CHECK(!strcmp(r->items[0].text, "日本語")); check_results(r, "にほんご");
    const char *invalid[] = {"\xc0\x80", "\xed\xa0\x80", "\xf4\x90\x80\x80", "\x80", "\xe3\x81", "a\nb"};
    for (size_t i = 0; i < sizeof invalid / sizeof invalid[0]; ++i) {
        CHECK(shizc_convert(e, invalid[i], r, error, sizeof error) == -1); CHECK(r->count == 0); CHECK(error[0]);
    }
    char maximum[SHIZC_MAX_INPUT + 1]; memset(maximum, 'x', sizeof maximum - 1); maximum[sizeof maximum - 1] = 0;
    CHECK(shizc_convert(e, maximum, r, error, sizeof error) == -1);
    maximum[SHIZC_MAX_INPUT - 1] = 0;
    CHECK(shizc_convert(e, maximum, r, error, sizeof error) == 0); check_results(r, maximum);
    CHECK(shizc_convert(NULL, "x", r, error, sizeof error) == -1);
    CHECK(shizc_convert(e, NULL, r, error, sizeof error) == -1);
    CHECK(shizc_convert(e, "x", NULL, error, sizeof error) == -1);
    free(r); shizc_engine_close(e);
    user_exact_tests(argv[1]);
    if (argc > 2) fixture_tests(argv[2]);
    branching_limit_test(0); branching_limit_test(1);
    printf("engine: %u checks passed\n", checks); return 0;
}
