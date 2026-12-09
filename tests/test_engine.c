/* SPDX-License-Identifier: BSD-3-Clause */
#define _POSIX_C_SOURCE 200809L
#include "shizc.h"
#include "dict_format.h"
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static unsigned checks;
#define CHECK(x) do { ++checks; if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); exit(1); } } while (0)
static uint32_t rng = 0xa3874a29;
static uint32_t random32(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }
static int has(const shizc_result *r, const char *s) {
    for (size_t i = 0; i < r->count; ++i) if (!strcmp(r->items[i].text, s)) return 1;
    return 0;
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
static void fixture_tests(const char *path) {
    char error[256]; shizc_engine *e = shizc_engine_open(path, NULL, error, sizeof error); CHECK(e);
    shizc_result *r = calloc(1, sizeof *r); CHECK(r);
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
    free(r); shizc_engine_close(e); corruption_tests(path);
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
    if (argc > 2) fixture_tests(argv[2]);
    printf("engine: %u checks passed\n", checks); return 0;
}
