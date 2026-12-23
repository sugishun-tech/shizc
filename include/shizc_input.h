#ifndef SHIZC_INPUT_H
#define SHIZC_INPUT_H
#include <stddef.h>
#include <stdint.h>
/* Internal helpers. All transformations reject malformed UTF-8 and overflow. */
size_t shizc_utf8_decode(const char *s, size_t n, uint32_t *codepoint);
int shizc_hiragana(const char *input, char *output, size_t capacity);
int shizc_japanese(const char *input, char *output, size_t capacity, int finalize);
int shizc_latin(const char *input, char *output, size_t capacity, int fullwidth);
#endif
