#ifndef SHIZC_SESSION_H
#define SHIZC_SESSION_H
#include "shizc.h"
#include <stdint.h>
#define SHIZC_PAGE_SIZE 9

enum shizc_key {
    SZ_KEY_TEXT, SZ_KEY_SPACE, SZ_KEY_ENTER, SZ_KEY_ESCAPE, SZ_KEY_BACKSPACE,
    SZ_KEY_DELETE, SZ_KEY_LEFT, SZ_KEY_RIGHT, SZ_KEY_HOME, SZ_KEY_END,
    SZ_KEY_UP, SZ_KEY_DOWN, SZ_KEY_PAGE_UP, SZ_KEY_PAGE_DOWN, SZ_KEY_TAB,
    SZ_KEY_F6, SZ_KEY_F7, SZ_KEY_F8, SZ_KEY_F9, SZ_KEY_F10, SZ_KEY_SHIFT,
    SZ_KEY_OTHER
};
enum shizc_mod { SZ_MOD_SHIFT=1, SZ_MOD_CTRL=2, SZ_MOD_ALT=4, SZ_MOD_SUPER=8,
                 SZ_MOD_CAPS=16 };
enum shizc_mode { SZ_EDIT, SZ_CONVERTED, SZ_HIRAGANA, SZ_KATAKANA,
                   SZ_HALF_KATAKANA, SZ_FULL_ASCII, SZ_ASCII };
typedef struct {
    char raw[SHIZC_MAX_INPUT];
    /* ASCII bytes from temporary alphanumeric input (1) or fixed output (2).
     * Keep this independently of output mode so F6/Esc can restore composition. */
    unsigned char literal[SHIZC_MAX_INPUT];
    /* Navigation works on visible characters. Preserve the original keystrokes
     * for width previews until the next successful text change. */
    char spelling[SHIZC_MAX_INPUT];
    /* Prefix ending at a closed chunk, reusable for end-of-line appends. */
    size_t stable_input, stable_output, stable_chars;
    unsigned temporary_ascii, shifted_sequence_count;
    size_t length, cursor;
    char preedit[SHIZC_MAX_OUTPUT];
    size_t preedit_cursor; /* Unicode scalar count for IBus. */
    enum shizc_mode mode;
    shizc_result candidates;
    size_t selected;
    char commit[SHIZC_MAX_OUTPUT]; /* Drain and erase after every event. */
    char error[192]; /* Constant descriptions, never input text. */
} shizc_session;
void shizc_session_reset(shizc_session *s);
/* 1=consumed, 0=pass through, -1=consumed with a visible error. */
int shizc_session_key(shizc_session *s, shizc_engine *engine,
                     enum shizc_key key, uint32_t codepoint, unsigned modifiers);
int shizc_session_commit(shizc_session *s);
int shizc_session_select(shizc_session *s, size_t absolute_index, int commit);
int shizc_session_page(shizc_session *s, int direction);
void shizc_session_drain(shizc_session *s);
#endif
