/* SPDX-License-Identifier: BSD-3-Clause
 * Exhaustive pending-romaji editing regressions. */
#include "session.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static shizc_session *s;
static unsigned tested;
static void type(const char *word) {
    shizc_session_reset(s);
    for (const unsigned char *p=(const unsigned char*)word;*p;++p)
        assert(shizc_session_key(s,NULL,SZ_KEY_TEXT,*p,0)==1);
}
static void invariant(void) {
    assert(s->length==strlen(s->raw));
    assert(s->cursor<=s->length);
    assert(shizc_utf8_valid(s->raw,s->length));
    assert(shizc_utf8_valid(s->preedit,strlen(s->preedit)));
}
static void check(const char *word) {
    char before[SHIZC_MAX_OUTPUT],expected[SHIZC_MAX_OUTPUT];
    type(word);strcpy(before,s->preedit);
    (void)shizc_session_key(s,NULL,SZ_KEY_LEFT,0,0);invariant();
    (void)shizc_session_key(s,NULL,SZ_KEY_RIGHT,0,0);invariant();
    if(strcmp(before,s->preedit)) {
        fprintf(stderr,"navigation changed text for %s: %s -> %s\n",word,before,s->preedit);exit(1);
    }
    type(word);strcpy(expected,s->preedit);
    size_t n=strlen(expected);
    if(n) {--n;while(n && ((unsigned char)expected[n]&0xc0)==0x80)--n;expected[n]=0;}
    (void)shizc_session_key(s,NULL,SZ_KEY_BACKSPACE,0,0);invariant();
    if(strcmp(expected,s->preedit)) {
        fprintf(stderr,"backspace differed for %s: expected %s got %s\n",word,expected,s->preedit);exit(1);
    }
    type(word);char raw[SHIZC_MAX_INPUT];strcpy(raw,s->raw);
    (void)shizc_session_key(s,NULL,SZ_KEY_RIGHT,0,0);
    (void)shizc_session_key(s,NULL,SZ_KEY_END,0,0);
    (void)shizc_session_key(s,NULL,SZ_KEY_DELETE,0,0);invariant();
    if(strcmp(raw,s->raw) || strcmp(before,s->preedit)) {
        fprintf(stderr,"end no-op changed raw/display for %s\n",word);exit(1);
    }
    ++tested;
}
static void enumerate(char *word,unsigned at,unsigned max) {
    static const char alphabet[]="ainykst'";
    word[at]=0;check(word);
    if(at==max)return;
    for(unsigned i=0;alphabet[i];++i){word[at]=alphabet[i];enumerate(word,at+1,max);}
}
int main(void) {
    s=calloc(1,sizeof(*s));assert(s);
    char word[8];enumerate(word,0,5);
    printf("session editing: %u strings, navigation/backspace/end no-op invariants passed\n",tested);
    shizc_session_reset(s);free(s);
    return 0;
}
