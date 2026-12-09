/* SPDX-License-Identifier: BSD-3-Clause */
#include "session.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static shizc_session *session;
static shizc_engine *engine;
static void invariant(void) {
    assert(session->length==strlen(session->raw));
    assert(session->length<SHIZC_MAX_INPUT && session->cursor<=session->length);
    if(session->cursor<session->length)
        assert(((unsigned char)session->raw[session->cursor]&0xc0u)!=0x80u);
    assert(shizc_utf8_valid(session->raw,session->length));
    assert(shizc_utf8_valid(session->preedit,strlen(session->preedit)));
    if(session->mode==SZ_CONVERTED) {
        assert(session->candidates.count>0 && session->candidates.count<=SHIZC_MAX_CANDIDATES);
        assert(session->selected<session->candidates.count);
    }
}
static int key(enum shizc_key keycode,uint32_t cp,unsigned mods) {
    int r=shizc_session_key(session,engine,keycode,cp,mods);invariant();return r;
}
static void type(const char *text) {
    for(const unsigned char *p=(const unsigned char*)text;*p;++p)
        assert(key(SZ_KEY_TEXT,*p,0)==1);
}
static void preedit(const char *expected) {
    if(strcmp(session->preedit,expected)) {
        fprintf(stderr,"session preedit: got %s expected %s\n",session->preedit,expected);assert(0);
    }
}
static void clear(void) {shizc_session_reset(session);invariant();}
static uint32_t rng=0x79292fe2u;
static uint32_t rand32(void) {rng^=rng<<13;rng^=rng>>17;rng^=rng<<5;return rng;}
int main(int argc,char **argv) {
    if(argc!=2) {fputs("test_session DICTIONARY\n",stderr);return 2;}
    char error[256];engine=shizc_engine_open(argv[1],NULL,error,sizeof(error));
    if(!engine) {fprintf(stderr,"test_session: %s\n",error);return 1;}
    session=calloc(1,sizeof(*session));assert(session);
    assert(key(SZ_KEY_ENTER,0,0)==0);
    assert(key(SZ_KEY_SPACE,0,0)==0);
    assert(key(SZ_KEY_BACKSPACE,0,0)==0);
    type("ka");preedit("か");
    assert(key(SZ_KEY_BACKSPACE,0,0)==1);preedit("");
    type("k");preedit("k");key(SZ_KEY_BACKSPACE,0,0);preedit("");
    type("kyou");preedit("きょう");
    key(SZ_KEY_LEFT,0,0);assert(session->preedit_cursor==2);
    key(SZ_KEY_BACKSPACE,0,0);preedit("きう");assert(session->preedit_cursor==1);
    type("a");preedit("きあう");
    key(SZ_KEY_HOME,0,0);key(SZ_KEY_DELETE,0,0);preedit("あう");
    key(SZ_KEY_END,0,0);key(SZ_KEY_ENTER,0,0);
    assert(!strcmp(session->commit,"あう") && !session->length);
    shizc_session_drain(session);assert(!session->commit[0]);
    type("kan");preedit("かん");key(SZ_KEY_ENTER,0,0);assert(!strcmp(session->commit,"かん"));
    clear();type("nihongo");key(SZ_KEY_F7,0,0);preedit("ニホンゴ");
    key(SZ_KEY_F8,0,0);preedit("ﾆﾎﾝｺﾞ");
    key(SZ_KEY_F6,0,0);preedit("にほんご");
    key(SZ_KEY_F9,0,0);preedit("ｎｉｈｏｎｇｏ");
    key(SZ_KEY_F10,0,0);preedit("nihongo");
    key(SZ_KEY_ESCAPE,0,0);preedit("にほんご");
    key(SZ_KEY_ESCAPE,0,0);preedit("");
    type("ABC123");key(SZ_KEY_F10,0,0);preedit("ABC123");
    key(SZ_KEY_ENTER,0,0);assert(!strcmp(session->commit,"ABC123"));
    clear();type("nihon");
    assert(key(SZ_KEY_SPACE,0,0)==1 && session->mode==SZ_CONVERTED);
    assert(session->candidates.count>1);
    key(SZ_KEY_SPACE,0,0);assert(session->selected==1);
    key(SZ_KEY_SPACE,0,SZ_MOD_SHIFT);assert(session->selected==0);
    key(SZ_KEY_ESCAPE,0,0);preedit("にほん");
    key(SZ_KEY_SPACE,0,0);
    char selected[SHIZC_MAX_OUTPUT];strcpy(selected,session->preedit);
    key(SZ_KEY_TEXT,'k',0);assert(!strcmp(session->commit,selected));preedit("k");
    key(SZ_KEY_TEXT,'a',0);assert(!session->commit[0]);preedit("か");
    size_t raw_length=session->length;
    assert(key(SZ_KEY_TEXT,'a',SZ_MOD_CTRL)==0);
    assert(session->length==raw_length);preedit("か");
    assert(key(SZ_KEY_TEXT,'a',SZ_MOD_ALT)==0);preedit("か");
    assert(key(SZ_KEY_TEXT,'a',SZ_MOD_SUPER)==0);preedit("か");
    clear();type("nihon");
    assert(shizc_session_key(session,NULL,SZ_KEY_SPACE,0,0)==-1);
    preedit("にほん");assert(session->length>0 && session->mode==SZ_EDIT);
    /* Use a hand-constructed list for precise page/number boundary semantics. */
    session->mode=SZ_CONVERTED;session->candidates.count=12;session->selected=0;
    for(size_t i=0;i<12;++i)
        snprintf(session->candidates.items[i].text,SHIZC_MAX_OUTPUT,"candidate-%zu",i+1);
    assert(shizc_session_select(session,12,0)==0);
    assert(shizc_session_select(session,1,0)==1);preedit("candidate-2");
    assert(key(SZ_KEY_PAGE_DOWN,0,0)==1 && session->selected==10);preedit("candidate-11");
    assert(key(SZ_KEY_TEXT,'3',0)==1 && !strcmp(session->commit,"candidate-12"));
    assert(!session->length && session->mode==SZ_EDIT);
    clear();type("n");
    assert(key(SZ_KEY_TEXT,0xd800,0)==-1);preedit("ん");
    assert(key(SZ_KEY_TEXT,0x110000,0)==-1);preedit("ん");
    assert(key(SZ_KEY_TEXT,0,0)==0);preedit("ん");
    clear();assert(key(SZ_KEY_TEXT,0x65e5,0)==1);preedit("日");
    assert(key(SZ_KEY_TEXT,0x1f600,0)==1);preedit("日😀");
    key(SZ_KEY_BACKSPACE,0,0);preedit("日");
    /* Direct Unicode keyvals must commit and convert the displayed kana. */
    clear();assert(key(SZ_KEY_TEXT,0x30ab,0)==1);preedit("か");
    key(SZ_KEY_ENTER,0,0);assert(!strcmp(session->commit,"か"));
    clear();
    const uint32_t katakana[]={0x30cb,0x30db,0x30f3,0x30b4};
    for(size_t i=0;i<sizeof(katakana)/sizeof(katakana[0]);++i)
        assert(key(SZ_KEY_TEXT,katakana[i],0)==1);
    preedit("にほんご");assert(key(SZ_KEY_SPACE,0,0)==1);
    preedit("日本語");key(SZ_KEY_ENTER,0,0);
    assert(!strcmp(session->commit,"日本語"));
    clear();unsigned accepted=0;
    while(key(SZ_KEY_TEXT,'a',0)==1) ++accepted;
    assert(accepted==341 && strlen(session->preedit)==1023);
    key(SZ_KEY_BACKSPACE,0,0);assert(strlen(session->preedit)==1020);
    assert(key(SZ_KEY_TEXT,'a',0)==1 && strlen(session->preedit)==1023);
    assert(key(SZ_KEY_TEXT,'a',0)==-1 && strlen(session->preedit)==1023);
    clear();
    /* Exercise mixed state transitions, malformed scalar input, and cursor bounds. */
    for(unsigned i=0;i<5000;++i) {
        enum shizc_key k=(enum shizc_key)(rand32()%(SZ_KEY_OTHER+1));
        uint32_t cp='a'+rand32()%26;
        if((i%23)==0) cp=0x3041+rand32()%80;
        unsigned modifiers=(i%19)==0?SZ_MOD_CTRL:0;
        (void)key(k,cp,modifiers);
        if((i%211)==0) clear();
    }
    clear();
    const unsigned char *bytes=(const unsigned char*)session;
    for(size_t i=0;i<sizeof(*session);++i) assert(bytes[i]==0);
    free(session);shizc_engine_close(engine);
    puts("session: editing, mode changes, candidates, limits, 5000 state transitions passed");
    return 0;
}
