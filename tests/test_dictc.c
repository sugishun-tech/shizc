/* SPDX-License-Identifier: BSD-3-Clause */
#define _POSIX_C_SOURCE 200809L
#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

static unsigned checks;
#define CHECK(x) do { ++checks; if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); exit(1); } } while (0)
static void file_write(const char *path, const void *bytes, size_t n) {
    FILE *f = fopen(path, "wb"); CHECK(f); CHECK(fwrite(bytes, 1, n, f) == n); CHECK(fclose(f) == 0);
}
static int compile_inputs(const char *program, const char *out, const char *matrix,
                          const char *words, const char *extra, int short_file) {
    pid_t pid = fork(); CHECK(pid >= 0);
    if (!pid) {
        int null = open("/dev/null", O_WRONLY);
        if (null < 0 || dup2(null, STDERR_FILENO) < 0) _exit(125);
        close(null);
        if (short_file) {
            struct rlimit limit = {100, 100};
            if (signal(SIGXFSZ, SIG_IGN) == SIG_ERR || setrlimit(RLIMIT_FSIZE, &limit)) _exit(125);
        }
        execl(program, program, out, matrix, words, extra, (char *)NULL); _exit(125);
    }
    int status; CHECK(waitpid(pid, &status, 0) == pid);
    CHECK(WIFEXITED(status)); return WEXITSTATUS(status);
}
static int compile(const char *program, const char *out, const char *matrix, const char *words, int short_file) {
    return compile_inputs(program, out, matrix, words, NULL, short_file);
}
static void check_unchanged(const char *out) {
    char bytes[16] = {0}; FILE *f = fopen(out, "rb"); CHECK(f);
    CHECK(fread(bytes, 1, sizeof bytes, f) == 9); CHECK(!memcmp(bytes, "unchanged", 9)); fclose(f);
}
static void check_no_temps(const char *dir) {
    DIR *d = opendir(dir); CHECK(d);
    struct dirent *ent;
    while ((ent = readdir(d))) CHECK(strstr(ent->d_name, ".tmp.") == NULL);
    closedir(d);
}
int main(int argc, char **argv) {
    if (argc != 2) { fputs("usage: test_dictc DICTC\n", stderr); return 2; }
    char dir[] = "/tmp/shizc-dictc-XXXXXX"; CHECK(mkdtemp(dir));
    char output[256], matrix[256], words[256], copy[256];
    snprintf(output, sizeof output, "%s/out.dat", dir);
    snprintf(copy, sizeof copy, "%s/copy.dat", dir);
    snprintf(matrix, sizeof matrix, "%s/matrix.txt", dir);
    snprintf(words, sizeof words, "%s/words.txt", dir);
    const char *m = "2\n0\n10\n20\n30\n";
    file_write(matrix, m, strlen(m)); file_write(output, "unchanged", 9);
    static const char nul[] = "a\t1\t1\t10\tA\0hidden";
    struct { const char *text; size_t size; } cases[] = {
        {nul, sizeof nul - 1},
        {"", 0},
        {"\0", 1},
        {"a\t1\t1\t10\t\xc0\x80", sizeof "a\t1\t1\t10\t\xc0\x80" - 1},
        {"a\t4294967296\t1\t10\tA", sizeof "a\t4294967296\t1\t10\tA" - 1},
        {"a\t1\t1\t2147483648\tA", sizeof "a\t1\t1\t2147483648\tA" - 1},
        {"a\t1\t1\t10\tA\tUNKNOWN", sizeof "a\t1\t1\t10\tA\tUNKNOWN" - 1},
        {"a\t1\t1\t10\t", sizeof "a\t1\t1\t10\t" - 1},
        {"a\t1\t1\t10", sizeof "a\t1\t1\t10" - 1}
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        file_write(words, cases[i].text, cases[i].size);
        CHECK(compile(argv[1], output, matrix, words, 0) == 1);
        check_unchanged(output); check_no_temps(dir);
    }
    /* Apply the same validation as the updater, even to excluded records. */
    const char *bad_records[] = {
        "b\t1\t1\t0\t\xc0\x80\tSPELLING_CORRECTION",
        "b\t1\t2\t0\tB\tSPELLING_CORRECTION",
        "b\t1\t1\t100001\tB\tSPELLING_CORRECTION",
        "b\t 1\t1\t0\tB", "b\t1\t1\t0000000000001\tB"
    };
    for (size_t i = 0; i < sizeof bad_records / sizeof bad_records[0]; ++i) {
        char data[128]; int n = snprintf(data, sizeof data, "a\t1\t1\t10\tA\n%s", bad_records[i]);
        CHECK(n > 0 && (size_t)n < sizeof data); file_write(words, data, (size_t)n);
        CHECK(compile(argv[1], output, matrix, words, 0) == 1);
        check_unchanged(output); check_no_temps(dir);
    }
    char huge[8192]; memset(huge, 'x', sizeof huge); file_write(words, huge, sizeof huge);
    CHECK(compile(argv[1], output, matrix, words, 0) == 1); check_unchanged(output);
    unlink(words); CHECK(mkfifo(words, 0600) == 0);
    CHECK(compile(argv[1], output, matrix, words, 0) == 1); check_unchanged(output); unlink(words);
    const char *valid = "あ\t1\t1\t100\t亜\nあ\t1\t1\t200\t亜\na\t1\t1\t10\tA";
    file_write(words, valid, strlen(valid));
    /* Test only disposable copies. Both the source and the matrix must survive. */
    CHECK(compile(argv[1], words, matrix, words, 0) == 1);
    char alternate[256]; snprintf(alternate, sizeof alternate, "%s/./matrix.txt", dir);
    CHECK(compile(argv[1], alternate, matrix, words, 0) == 1);
    file_write(copy, "# missing records", 17);
    CHECK(compile_inputs(argv[1], output, matrix, words, copy, 0) == 1);
    check_unchanged(output); check_no_temps(dir);
    CHECK(compile(argv[1], copy, matrix, words, 0) == 0);
    const char *bad_matrices[] = {"2\n0\n10\n20\n", "2\n0\n10\n20\n30\n40\n", "2\n0\n10\n20\n99999\n", "8193\n"};
    for (size_t i = 0; i < sizeof bad_matrices / sizeof bad_matrices[0]; ++i) {
        file_write(matrix, bad_matrices[i], strlen(bad_matrices[i]));
        CHECK(compile(argv[1], output, matrix, words, 0) == 1); check_unchanged(output);
    }
    file_write(matrix, m, strlen(m));
    CHECK(compile(argv[1], output, matrix, words, 1) == 1);
    check_unchanged(output); check_no_temps(dir);
    CHECK(compile(argv[1], output, matrix, words, 0) == 0);
    CHECK(compile(argv[1], copy, matrix, words, 0) == 0);
    FILE *a = fopen(output, "rb"), *b = fopen(copy, "rb"); CHECK(a && b);
    int ca, cb;
    do { ca = fgetc(a); cb = fgetc(b); CHECK(ca == cb); } while (ca != EOF);
    CHECK(!ferror(a) && !ferror(b)); fclose(a); fclose(b);
    unlink(output); unlink(copy); unlink(matrix); unlink(words); CHECK(rmdir(dir) == 0);
    printf("dictc: %u checks passed\n", checks); return 0;
}
