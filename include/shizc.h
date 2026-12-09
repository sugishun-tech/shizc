#ifndef SHIZC_H
#define SHIZC_H
#include <stddef.h>
#include <stdint.h>
#define SHIZC_VERSION "0.1.0"
#define SHIZC_MAX_INPUT 1024
#define SHIZC_MAX_OUTPUT 4096
#define SHIZC_MAX_CANDIDATES 32
#define SHIZC_MAX_SEGMENTS 128
#ifndef SHIZC_DATA_DIR
#define SHIZC_DATA_DIR "/usr/share/shizc"
#endif
#ifndef SHIZC_LIBEXEC_DIR
#define SHIZC_LIBEXEC_DIR "/usr/libexec"
#endif
/* All byte lengths exclude NUL. Input is strict UTF-8; limits are enforced. */
typedef struct shizc_engine shizc_engine;
typedef struct {
    char text[SHIZC_MAX_OUTPUT];
    int64_t cost;
} shizc_candidate;
typedef struct {
    size_t count;
    shizc_candidate items[SHIZC_MAX_CANDIDATES];
} shizc_result;
shizc_engine *shizc_engine_open(const char *dictionary, const char *user_dictionary,
                              char *error, size_t error_size);
void shizc_engine_close(shizc_engine *engine);
/* Returns 0 on success, -1 on invalid input/resource limits. Never silently truncates. */
int shizc_convert(shizc_engine *engine, const char *reading, shizc_result *result,
                  char *error, size_t error_size);
/* Byte-safe kana helpers, returns UTF-8 bytes or -1 on invalid input/overflow. */
int shizc_utf8_valid(const char *text, size_t length);
int shizc_romaji(const char *input, char *output, size_t capacity, int finalize);
int shizc_katakana(const char *input, char *output, size_t capacity, int halfwidth);
/* Linux sandbox. Startup rejects inherited non-AF_UNIX sockets, including stdin/out/err.
   strict=1 disallows all new sockets/connections (CLI); strict=0 permits AF_UNIX
   before seal. seal disallows all new socket/connect/exec operations. */
int shizc_sandbox_enter(int strict, char *error, size_t error_size);
int shizc_sandbox_seal(char *error, size_t error_size);
#endif
