/* SPDX-License-Identifier: BSD-3-Clause
 * Deterministic, offline compiler for the text data distributed with shizc.
 */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "shizc.h"
#include "dict_format.h"

typedef struct {
    uint32_t key, value;
    int32_t cost;
    uint16_t lid, rid, klen, vlen;
} Record;
typedef struct { unsigned char *p; size_t len, cap; } Bytes;
static Bytes input_strings;
static Record *records;
static size_t nrecords, caprecords;
static char *temporary_path;
static FILE *temporary_file;
static void cleanup_output(void) {
    if (temporary_file) fclose(temporary_file);
    if (temporary_path) unlink(temporary_path);
}
static void fail(const char *s) { fprintf(stderr, "dictc: %s\n", s); exit(1); }
static void *grow(void *p, size_t n) {
    void *q = realloc(p, n); if (!q) fail("out of memory"); return q;
}
static uint32_t append(Bytes *b, const void *p, size_t n) {
    if (b->len > SHZ_MAX_FILE || n > SHZ_MAX_FILE - b->len)
        fail("dictionary buffer exceeds size limit");
    size_t need = b->len + n;
    if (need > b->cap) {
        size_t next = b->cap ? b->cap : 1048576;
        while (next < need) next *= 2;
        b->p = grow(b->p, next); b->cap = next;
    }
    uint32_t at = (uint32_t)b->len;
    if (n) memcpy(b->p + b->len, p, n);
    b->len = need; return at;
}
static int number(const char *s, long min, long max, long *out) {
    /* Match the updater's optional sign and 1..12 ASCII digits. strtol
       alone would also accept whitespace, including control characters. */
    const char *digits = s + (*s == '+' || *s == '-');
    if (*digits < '0' || *digits > '9') return 0;
    char *end; errno = 0;
    long x = strtol(s, &end, 10);
    if (errno || *end || end - digits > 12 || x < min || x > max) return 0;
    *out = x; return 1;
}
static int line_read(FILE *f, char *line, size_t cap, const char *path, size_t *lineno) {
    size_t n = 0; int c;
    while ((c = getc_unlocked(f)) != EOF && c != '\n') {
        if (!c || n + 1 >= cap) {
            fprintf(stderr, "dictc: %s:%zu: overlong line or embedded NUL\n", path, *lineno + 1);
            exit(1);
        }
        line[n++] = (char)c;
    }
    if (ferror(f)) fail("input read failed");
    if (c == EOF && !n) return 0;
    ++*lineno;
    if (n && line[n - 1] == '\r') --n;
    line[n] = 0;
    return 1;
}
static void input_error(const char *path, size_t line, const char *s) {
    fprintf(stderr, "dictc: %s:%zu: %s\n", path, line, s); exit(1);
}
static FILE *open_input(const char *path) {
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) { perror(path); exit(1); }
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size < 0 ||
        (uint64_t)st.st_size > SHZ_MAX_FILE) {
        close(fd); fail("input must be a regular file of at most 512 MiB");
    }
    FILE *f = fdopen(fd, "r");
    if (!f) { close(fd); perror(path); exit(1); }
    return f;
}
static void load_records(const char *path, uint32_t pos, size_t *skipped) {
    FILE *f = open_input(path);
    size_t before = nrecords + *skipped;
    char line[8192]; size_t lineno = 0;
    while (line_read(f, line, sizeof line, path, &lineno)) {
        if (!line[0] || line[0] == '#') continue;
        char *fields[6] = {line}; size_t count = 1;
        for (char *p = line; *p; ++p) if (*p == '\t') {
            if (count == 6) input_error(path, lineno, "too many fields");
            *p = 0; fields[count++] = p + 1;
        }
        if (count < 5) input_error(path, lineno, "expected reading, lid, rid, cost, surface");
        if (count == 6 && strcmp(fields[5], "SPELLING_CORRECTION"))
            input_error(path, lineno, "unknown entry flag");
        size_t kn = strlen(fields[0]), vn = strlen(fields[4]);
        if (!kn || !vn || kn >= SHIZC_MAX_INPUT || vn >= SHIZC_MAX_OUTPUT ||
            !shz_valid_text(fields[0], kn) || !shz_valid_text(fields[4], vn))
            input_error(path, lineno, "invalid UTF-8/text length");
        long lid, rid, cost;
        if (!number(fields[1], 0, pos - 1, &lid) ||
            !number(fields[2], 0, pos - 1, &rid) ||
            !number(fields[3], -100000, 100000, &cost))
            input_error(path, lineno, "invalid POS/cost");
        if (count == 6) { ++*skipped; continue; }
        if (nrecords >= SHZ_MAX_RECORDS) fail("too many dictionary entries");
        if (nrecords == caprecords) {
            caprecords = caprecords ? caprecords * 2 : 65536;
            records = grow(records, caprecords * sizeof *records);
        }
        records[nrecords++] = (Record){
            append(&input_strings, fields[0], kn + 1),
            append(&input_strings, fields[4], vn + 1),
            (int32_t)cost, (uint16_t)lid, (uint16_t)rid, (uint16_t)kn, (uint16_t)vn
        };
    }
    if (fclose(f)) fail("input close failed");
    if (before == nrecords + *skipped) input_error(path, lineno, "no dictionary records");
}
static int compare(const void *aa, const void *bb) {
    const Record *a = aa, *b = bb;
    int c = strcmp((char *)input_strings.p + a->key, (char *)input_strings.p + b->key);
    if (c) return c;
    c = strcmp((char *)input_strings.p + a->value, (char *)input_strings.p + b->value);
    if (c) return c;
    if (a->lid != b->lid) return a->lid < b->lid ? -1 : 1;
    if (a->rid != b->rid) return a->rid < b->rid ? -1 : 1;
    if (a->cost != b->cost) return a->cost < b->cost ? -1 : 1;
    return 0;
}
static int same_entry(const Record *a, const Record *b) {
    return a->lid == b->lid && a->rid == b->rid &&
        !strcmp((char *)input_strings.p + a->key, (char *)input_strings.p + b->key) &&
        !strcmp((char *)input_strings.p + a->value, (char *)input_strings.p + b->value);
}
static unsigned char *load_matrix(const char *path, uint32_t *pos_out) {
    FILE *f = open_input(path);
    char line[128]; size_t lineno = 0; long dim;
    if (!line_read(f, line, sizeof line, path, &lineno) ||
        !number(line, 1, SHZ_MAX_POS, &dim)) fail("invalid matrix dimension");
    size_t cells = (size_t)dim * (size_t)dim;
    unsigned char *m = malloc(cells * 2); if (!m) fail("out of memory");
    for (size_t i = 0; i < cells; ++i) {
        long v;
        if (!line_read(f, line, sizeof line, path, &lineno) ||
            !number(line, INT16_MIN, INT16_MAX, &v)) input_error(path, lineno, "invalid/missing matrix cell");
        shz_p16(m + 2 * i, (uint16_t)(int16_t)v);
    }
    if (line_read(f, line, sizeof line, path, &lineno)) input_error(path, lineno, "extra matrix data");
    if (fclose(f)) fail("matrix close failed");
    *pos_out = (uint32_t)dim; return m;
}
static void write_bytes(FILE *f, const void *buf, size_t n) {
    if (n && fwrite(buf, 1, n, f) != n) fail("output write failed");
}
int main(int argc, char **argv) {
    if (argc < 4) { fprintf(stderr, "usage: dictc OUTPUT.dat CONNECTION.txt DICTIONARY.txt [...]\n"); return 2; }
    /* The atomic rename would otherwise replace a source file after a typo.
     * Compare file identities so alternate spellings of a path also work. */
    struct stat output;
    if (!stat(argv[1], &output)) {
        for (int i = 2; i < argc; ++i) {
            struct stat input;
            if (!stat(argv[i], &input) && input.st_dev == output.st_dev &&
                input.st_ino == output.st_ino) fail("output must differ from all input files");
        }
    } else if (errno != ENOENT) { perror(argv[1]); return 1; }
    if (atexit(cleanup_output)) fail("cannot register output cleanup");
    uint32_t pos; unsigned char *matrix = load_matrix(argv[2], &pos);
    size_t skipped = 0;
    for (int i = 3; i < argc; ++i) load_records(argv[i], pos, &skipped);
    if (!nrecords) fail("empty dictionary");
    qsort(records, nrecords, sizeof *records, compare);
    size_t kept = 0;
    for (size_t i = 0; i < nrecords; ++i) {
        if (kept && same_entry(&records[kept - 1], &records[i])) continue;
        records[kept++] = records[i];
    }
    nrecords = kept;
    Bytes keys = {0}, words = {0}, strings = {0};
    uint32_t nkeys = 0, maxkey = 0;
    for (size_t start = 0; start < nrecords;) {
        size_t end = start + 1;
        Record *r = &records[start];
        while (end < nrecords && !strcmp((char *)input_strings.p + r->key,
                                         (char *)input_strings.p + records[end].key)) ++end;
        unsigned char key[SHZ_KEY_SIZE] = {0};
        shz_p32(key, append(&strings, input_strings.p + r->key, (size_t)r->klen + 1));
        shz_p32(key + 4, (uint32_t)start); shz_p32(key + 8, (uint32_t)(end - start));
        shz_p16(key + 12, r->klen); append(&keys, key, sizeof key);
        ++nkeys; if (r->klen > maxkey) maxkey = r->klen;
        uint32_t previous_value = 0;
        for (size_t i = start; i < end; ++i) {
            r = &records[i]; unsigned char word[SHZ_WORD_SIZE] = {0};
            if (i == start || strcmp((char *)input_strings.p + records[i - 1].value,
                                     (char *)input_strings.p + r->value))
                previous_value = append(&strings, input_strings.p + r->value, (size_t)r->vlen + 1);
            shz_p32(word, previous_value); shz_p32(word + 4, (uint32_t)r->cost);
            shz_p16(word + 8, r->lid); shz_p16(word + 10, r->rid);
            shz_p16(word + 12, r->vlen); append(&words, word, sizeof word);
        }
        start = end;
    }
    free(records); free(input_strings.p);
    unsigned char zeros[8] = {0}; size_t pad = (8 - strings.len % 8) % 8;
    uint64_t keyoff = SHZ_HEADER, wordoff = keyoff + keys.len;
    uint64_t stroff = wordoff + words.len, matoff = stroff + strings.len + pad;
    uint64_t matsize = (uint64_t)pos * pos * 2, total = matoff + matsize;
    if (total > SHZ_MAX_FILE) fail("compiled dictionary exceeds size limit");
    unsigned char header[SHZ_HEADER] = {0}; memcpy(header, SHZ_MAGIC, 8);
    shz_p32(header + 8, 1); shz_p32(header + 12, SHZ_HEADER); shz_p64(header + 16, total);
    shz_p64(header + 24, keyoff); shz_p64(header + 32, wordoff);
    shz_p64(header + 40, stroff); shz_p64(header + 48, strings.len);
    shz_p64(header + 56, matoff); shz_p32(header + 64, nkeys);
    shz_p32(header + 68, (uint32_t)nrecords); shz_p32(header + 72, pos);
    shz_p32(header + 76, maxkey); shz_p64(header + 80, (uint64_t)pos * pos);
    uint64_t hash = shz_hash(SHZ_FNV_OFFSET, header, 88);
    hash = shz_hash(hash, keys.p, keys.len); hash = shz_hash(hash, words.p, words.len);
    hash = shz_hash(hash, strings.p, strings.len); hash = shz_hash(hash, zeros, pad);
    hash = shz_hash(hash, matrix, (size_t)matsize); shz_p64(header + 88, hash);
    size_t tmplen = strlen(argv[1]) + 64;
    char *tmp = malloc(tmplen); if (!tmp) fail("out of memory");
    snprintf(tmp, tmplen, "%s.tmp.%ld", argv[1], (long)getpid());
    FILE *out = fopen(tmp, "wx"); if (!out) { perror(tmp); free(tmp); return 1; }
    temporary_path = tmp; temporary_file = out;
    write_bytes(out, header, sizeof header); write_bytes(out, keys.p, keys.len);
    write_bytes(out, words.p, words.len); write_bytes(out, strings.p, strings.len);
    write_bytes(out, zeros, pad); write_bytes(out, matrix, (size_t)matsize);
    int failed = fflush(out) != 0;
    if (!failed && fsync(fileno(out))) failed = 1;
    if (fclose(out)) failed = 1;
    temporary_file = NULL;
    if (failed) fail("output flush failed");
    if (rename(tmp, argv[1])) { perror(argv[1]); return 1; }
    temporary_path = NULL;
    fprintf(stderr, "dictc: %" PRIu32 " keys, %zu entries, %" PRIu32 " POS, %" PRIu64
                    " bytes; %zu spelling-correction entries excluded\n", nkeys, nrecords, pos, total, skipped);
    free(tmp); free(keys.p); free(words.p); free(strings.p); free(matrix);
    return 0;
}
