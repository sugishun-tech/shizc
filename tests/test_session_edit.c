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
/* Check visible motion independently of the raw keystrokes. Alternate
 * short compositions, edits and literal runs at a high rate. */
static void check_motion(void) {
    static const char keys[]="aiutctchwwwwwnnnyyxkQKBCZTD'zj!?-./[]";
    static const enum shizc_key edits[]={SZ_KEY_BACKSPACE,SZ_KEY_DELETE,
        SZ_KEY_LEFT,SZ_KEY_RIGHT,SZ_KEY_HOME,SZ_KEY_END,SZ_KEY_SHIFT};
    uint32_t rng=0x34548955u;
    for(unsigned i=0;i<65536;++i) {
        if(i%64==0) shizc_session_reset(s);
        rng^=rng<<13;rng^=rng>>17;rng^=rng<<5;
        enum shizc_key key=(rng&3)?SZ_KEY_TEXT:edits[(rng>>2)%(sizeof(edits)/sizeof(*edits))];
        uint32_t cp=(unsigned char)keys[(rng>>10)%(sizeof(keys)-1)];
        if((rng&63)==1) cp=0x1f600;
        char before[SHIZC_MAX_OUTPUT];
        size_t caret=s->preedit_cursor;
        int move=key>=SZ_KEY_LEFT && key<=SZ_KEY_END;
        if(move) {
            strcpy(before,s->preedit);
            size_t total=0;
            for(size_t j=0;before[j];++j) total+=((unsigned char)before[j]&0xc0)!=0x80;
            if(key==SZ_KEY_LEFT && caret) --caret;
            if(key==SZ_KEY_RIGHT && caret<total) ++caret;
            if(key==SZ_KEY_HOME) caret=0;
            if(key==SZ_KEY_END) caret=total;
        }
        assert(shizc_session_key(s,NULL,key,cp,0)>=0);
        invariant();
        if(move) assert(!strcmp(before,s->preedit) && s->preedit_cursor==caret);
    }
}
/* Compare each cached append with a complete render in a separate session.
 * Include mid-line edits, literal runs, pending chunks and rejected appends. */
static void compare_appends(void) {
    static const char keys[]="aaeeiioouukkssyyttnnnnwww'.,-z[]ABCaZX012";
    static const enum shizc_key edits[]={SZ_KEY_BACKSPACE,SZ_KEY_DELETE,
        SZ_KEY_LEFT,SZ_KEY_RIGHT,SZ_KEY_HOME,SZ_KEY_END,SZ_KEY_SHIFT};
    shizc_session *full=calloc(1,sizeof(*full));assert(full);
    uint32_t rng=0x39d40b7au;
    for(unsigned i=0;i<32768;++i) {
        if(i%1024==0) {shizc_session_reset(s);shizc_session_reset(full);}
        rng^=rng<<13;rng^=rng>>17;rng^=rng<<5;
        enum shizc_key key=SZ_KEY_TEXT;
        if((rng&15)==0) key=edits[(rng>>4)%(sizeof(edits)/sizeof(*edits))];
        uint32_t cp=(unsigned char)keys[(rng>>8)%(sizeof(keys)-1)];
        if((rng&63)==1) cp=0x30ab;
        if((rng&63)==2) cp=0x1f600;
        unsigned mods=(rng&1024)?SZ_MOD_CAPS:0;
        full->stable_input=full->stable_output=full->stable_chars=0;
        int a=shizc_session_key(s,NULL,key,cp,mods);
        int b=shizc_session_key(full,NULL,key,cp,mods);
        assert(a==b && !strcmp(s->preedit,full->preedit));
        assert(s->preedit_cursor==full->preedit_cursor && s->cursor==full->cursor);
        assert(s->length==full->length && !strcmp(s->raw,full->raw));
        assert(!memcmp(s->literal,full->literal,s->length));
        assert(s->temporary_ascii==full->temporary_ascii);
        assert(!strcmp(s->error,full->error) && !s->commit[0] && !full->commit[0]);
    }
    shizc_session_reset(full);free(full);
}
int main(void) {
    s=calloc(1,sizeof(*s));assert(s);
    /* The pinned www rule emits a fixed w and carries two pending w's.
     * Moving through those fixed letters must never parse them twice. */
    check("wwwwa");check("wwwwn");check("wwwwwk");check("wwwww");
    char word[8];enumerate(word,0,5);
    check_motion();
    puts("session editing: 65536 mixed events, visible cursor motion passed");
    compare_appends();
    puts("session editing: 32768 cached and full-render events matched");
    printf("session editing: %u strings, navigation/backspace/end no-op invariants passed\n",tested);
    shizc_session_reset(s);free(s);
    return 0;
}
