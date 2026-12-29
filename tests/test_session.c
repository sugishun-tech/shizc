/* SPDX-License-Identifier: BSD-3-Clause */
#define _POSIX_C_SOURCE 200809L
#include "session.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static shizc_session *session;
static shizc_engine *engine;
static size_t characters(const char *text) {
    size_t count=0;
    for(const unsigned char *p=(const unsigned char*)text;*p;++p)
        count+=(*p&0xc0u)!=0x80u;
    return count;
}
static void invariant(void) {
    assert(session->length==strlen(session->raw));
    assert(session->length<SHIZC_MAX_INPUT && session->cursor<=session->length);
    if(session->cursor<session->length)
        assert(((unsigned char)session->raw[session->cursor]&0xc0u)!=0x80u);
    assert(shizc_utf8_valid(session->raw,session->length));
    assert(shizc_utf8_valid(session->preedit,strlen(session->preedit)));
    assert(session->temporary_ascii<=1 && session->shifted_sequence_count<=2);
    assert(session->literal[session->length]==0);
    for(size_t i=0;i<session->length;++i) {
        assert(session->literal[i]<=2);
        if(session->literal[i]) assert((unsigned char)session->raw[i]<0x80);
    }
    size_t count=characters(session->preedit);
    assert(session->preedit_cursor<=count);
    if(session->mode==SZ_EDIT) {
        assert(strlen(session->preedit)<SHIZC_MAX_INPUT);
        assert(characters(session->raw+session->cursor)==count-session->preedit_cursor);
    }
    if(session->mode==SZ_CONVERTED) {
        assert(session->candidates.count>0 && session->candidates.count<=SHIZC_MAX_CANDIDATES);
        assert(session->selected<session->candidates.count);
    } else {
        assert(!session->candidates.count && !session->selected);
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
static void drained(void) {
    shizc_session_drain(session);
    const unsigned char *bytes=(const unsigned char *)session;
    for(size_t i=0;i<sizeof(*session);++i) assert(!bytes[i]);
}
static uint32_t rng=0x79292fe2u;
static uint32_t rand32(void) {rng^=rng<<13;rng^=rng>>17;rng^=rng<<5;return rng;}
static void full_calendar(const char *dictionary) {
    char path[]="/tmp/shizc-session-XXXXXX",error[256];
    int fd=mkstemp(path);assert(fd>=0);
    for(size_t i=1;i<SHIZC_MAX_CANDIDATES;++i)
        assert(dprintf(fd,"いま\tentry-%zu\n",i)>0);
    assert(close(fd)==0);
    engine=shizc_engine_open(dictionary,path,error,sizeof(error));
    assert(!unlink(path));assert(engine);
    type("ima");assert(key(SZ_KEY_SPACE,0,0)==1);
    preedit("entry-1");
    assert(session->candidates.count==SHIZC_MAX_CANDIDATES);
    assert(strchr(session->candidates.items[1].text,':'));
    assert(!strcmp(session->candidates.items[4].text,"entry-2"));
    assert(key(SZ_KEY_UP,0,0)==1);preedit("いま");
    assert(key(SZ_KEY_ENTER,0,0)==1 && !strcmp(session->commit,"いま"));
    drained();shizc_engine_close(engine);
}
int main(int argc,char **argv) {
    if(argc!=2) {fputs("test_session DICTIONARY\n",stderr);return 2;}
    char error[256];engine=shizc_engine_open(argv[1],NULL,error,sizeof(error));
    if(!engine) {fprintf(stderr,"test_session: %s\n",error);return 1;}
    session=calloc(1,sizeof(*session));assert(session);
    assert(key(SZ_KEY_ENTER,0,0)==0);
    assert(key(SZ_KEY_SPACE,0,0)==1 && !strcmp(session->commit,"　"));
    drained();
    assert(key(SZ_KEY_SPACE,0,SZ_MOD_SHIFT)==1 && !strcmp(session->commit," "));
    drained();
    assert(key(SZ_KEY_SPACE,0,SZ_MOD_CTRL)==0 && !session->commit[0]);
    assert(key(SZ_KEY_TAB,0,0)==0);
    type("!?123@#\\");preedit("！？１２３＠＃￥");
    key(SZ_KEY_F10,0,0);preedit("!?123@#\\");
    key(SZ_KEY_ESCAPE,0,0);key(SZ_KEY_ENTER,0,0);
    assert(!strcmp(session->commit,"！？１２３＠＃￥"));drained();
    type("n'a.,-[]zh");preedit("んあ。、ー「」←");clear();
    type("A!?1");preedit("A!?1");clear();
    type("kyou");assert(key(SZ_KEY_SPACE,0,SZ_MOD_SHIFT)==1);preedit("今日");
    assert(session->candidates.count>=4);
    assert(strstr(session->candidates.items[1].text,"年"));
    assert(strchr(session->candidates.items[2].text,'/'));
    assert(strchr(session->candidates.items[3].text,'-'));
    key(SZ_KEY_SPACE,0,0);assert(session->selected==1);
    key(SZ_KEY_SPACE,0,SZ_MOD_SHIFT);preedit("今日");clear();
    type("ima");key(SZ_KEY_SPACE,0,0);preedit("今");
    assert(session->candidates.count>=4);
    assert(strstr(session->candidates.items[2].text,"時"));
    assert(strlen(session->candidates.items[3].text)==8);
    key(SZ_KEY_TEXT,'2',0);assert(strlen(session->commit)==5 && session->commit[2]==':');
    drained();
    assert(key(SZ_KEY_BACKSPACE,0,0)==0);
    type("ka");preedit("か");
    assert(key(SZ_KEY_BACKSPACE,0,0)==1);preedit("");drained();
    type("k");preedit("k");key(SZ_KEY_BACKSPACE,0,0);preedit("");
    type("kyou");preedit("きょう");
    key(SZ_KEY_LEFT,0,0);assert(session->preedit_cursor==2);
    key(SZ_KEY_BACKSPACE,0,0);preedit("きう");assert(session->preedit_cursor==1);
    type("a");preedit("きあう");
    key(SZ_KEY_HOME,0,0);key(SZ_KEY_DELETE,0,0);preedit("あう");
    key(SZ_KEY_END,0,0);key(SZ_KEY_ENTER,0,0);
    assert(!strcmp(session->commit,"あう") && !session->length);
    drained();
    type("kan");preedit("かn");key(SZ_KEY_ENTER,0,0);assert(!strcmp(session->commit,"かん"));
    /* Pending n remains editable; nn closes the chunk and consumes both keys.
     * These cases distinguish Mozc's default table from overlapping nn rules. */
    const char *roman_cases[][3]={
        {"n","n","ん"},{"nn","ん","ん"},{"nnn","んn","んん"},
        {"nnnn","んん","んん"},{"nna","んあ","んあ"},
        {"nni","んい","んい"},{"nnu","んう","んう"},
        {"nne","んえ","んえ"},{"nno","んお","んお"},
        {"nnna","んな","んな"},{"nnni","んに","んに"},
        {"nnnu","んぬ","んぬ"},{"nnne","んね","んね"},
        {"nnno","んの","んの"},{"nnya","んや","んや"},
        {"nnyu","んゆ","んゆ"},{"nnyo","んよ","んよ"},
        {"nnnya","んにゃ","んにゃ"},{"nnnyu","んにゅ","んにゅ"},
        {"nnnyo","んにょ","んにょ"},{"n'na","んな","んな"},
        {"n'nya","んにゃ","んにゃ"},{"naninuneno","なにぬねの","なにぬねの"},
        {"nyanyunyo","にゃにゅにょ","にゃにゅにょ"}
    };
    for(size_t i=0;i<sizeof(roman_cases)/sizeof(roman_cases[0]);++i) {
        clear();type(roman_cases[i][0]);preedit(roman_cases[i][1]);
        assert(key(SZ_KEY_ENTER,0,0)==1);
        assert(!strcmp(session->commit,roman_cases[i][2]));
    }
    clear();type("ny");preedit("ny");key(SZ_KEY_BACKSPACE,0,0);preedit("n");
    type("a");preedit("な");
    /* A completed rule can consume a key to the right of the insertion
     * point. The next key must start after the whole rule, even mid-line. */
    clear();type("n");key(SZ_KEY_HOME,0,0);type("n");preedit("ん");
    assert(session->cursor==session->length && session->preedit_cursor==1);
    type("a");preedit("んあ");
    assert(key(SZ_KEY_F10,0,0)==1);preedit("nna");
    clear();type("nyka");key(SZ_KEY_HOME,0,0);type("n");preedit("んyか");
    assert(session->preedit_cursor==1);
    type("a");preedit("んあyか");
    assert(key(SZ_KEY_DELETE,0,0)==1);preedit("んあか");
    clear();type("h");key(SZ_KEY_HOME,0,0);type("z");preedit("←");
    type("a");preedit("←あ");
    /* An unconsumed character on the right must stay in place. */
    clear();type("ka");key(SZ_KEY_HOME,0,0);type("na");preedit("なか");
    clear();type("k");key(SZ_KEY_HOME,0,0);type("k");preedit("っk");
    assert(session->preedit_cursor==1);
    type("yo");preedit("きょk");assert(session->preedit_cursor==2);
    clear();type("w");key(SZ_KEY_HOME,0,0);type("w");preedit("ww");
    assert(session->preedit_cursor==1);
    type("a");preedit("わw");assert(session->preedit_cursor==1);
    /* A literal suffix closes ww. Cursor motion and the next edit must
     * remain at the visible boundary, even if the contraction is to its right. */
    clear();type("K");key(SZ_KEY_HOME,0,0);type("ww");preedit("っK");
    assert(session->preedit_cursor==1);type("a");preedit("っわK");
    clear();type("wK");key(SZ_KEY_HOME,0,0);type("w");preedit("っK");
    assert(key(SZ_KEY_LEFT,0,0)==1 && !session->preedit_cursor);
    clear();type("xwwA");key(SZ_KEY_HOME,0,0);key(SZ_KEY_DELETE,0,0);
    preedit("っA");assert(!session->preedit_cursor);
    type("a");preedit("あっA");
    clear();type("o");key(SZ_KEY_HOME,0,0);type("kyo");preedit("きょお");
    assert(session->preedit_cursor==2);
    clear();type("n");key(SZ_KEY_RIGHT,0,0);key(SZ_KEY_END,0,0);
    key(SZ_KEY_DELETE,0,0);type("ya");preedit("にゃ");
    clear();type("nn");key(SZ_KEY_BACKSPACE,0,0);preedit("");
    clear();type("n");key(SZ_KEY_F6,0,0);preedit("ん");
    key(SZ_KEY_ESCAPE,0,0);preedit("n");type("a");preedit("な");
    clear();type("nAa");preedit("んAa");key(SZ_KEY_SHIFT,0,0);type("na");preedit("んAaな");
    clear();type("nihongo");key(SZ_KEY_F7,0,0);preedit("ニホンゴ");
    key(SZ_KEY_F8,0,0);preedit("ﾆﾎﾝｺﾞ");
    key(SZ_KEY_F6,0,0);preedit("にほんご");
    key(SZ_KEY_F9,0,0);preedit("ｎｉｈｏｎｇｏ");
    key(SZ_KEY_F10,0,0);preedit("nihongo");
    key(SZ_KEY_ESCAPE,0,0);preedit("にほんご");
    key(SZ_KEY_ESCAPE,0,0);preedit("");
    type("ABC123");key(SZ_KEY_F10,0,0);preedit("ABC123");
    key(SZ_KEY_ENTER,0,0);assert(!strcmp(session->commit,"ABC123"));
    /* Mozc's default ASCII_INPUT_MODE: a single shifted initial keeps lowercase
     * ASCII, a run of shifted letters ends on the next unshifted alphabet. */
    clear();type("kana");
    for(const char *p="ABC";*p;++p) assert(key(SZ_KEY_TEXT,(uint32_t)*p,SZ_MOD_SHIFT)==1);
    preedit("かなABC");assert(!session->commit[0]);
    type("ka");preedit("かなABCか");assert(!session->commit[0]);
    key(SZ_KEY_ENTER,0,0);assert(!strcmp(session->commit,"かなABCか"));
    type("ka");preedit("か");
    clear();type("Google");preedit("Google");
    key(SZ_KEY_SPACE,0,0);
    int found_literal=0;
    for(size_t i=0;i<session->candidates.count;++i)
        found_literal|=!strcmp(session->candidates.items[i].text,"Google");
    assert(found_literal);
    key(SZ_KEY_ESCAPE,0,0);preedit("Google");
    key(SZ_KEY_SHIFT,0,0);type("ka");preedit("Googleか");
    clear();type("aAa");preedit("あAa");
    assert(key(SZ_KEY_SHIFT,0,0)==1);type("a");preedit("あAaあ");
    key(SZ_KEY_SHIFT,0,0);type("a");preedit("あAaああ");
    clear();type("AaAAa");preedit("AaAAあ");
    clear();type("D&D2a");preedit("D&D2a");
    clear();type("AA.a");preedit("AA.a");
    /* Same switch semantics with CapsLock, as in Mozc's composer tests. */
    clear();key(SZ_KEY_TEXT,'A',SZ_MOD_CAPS);preedit("あ");
    key(SZ_KEY_TEXT,'a',SZ_MOD_CAPS|SZ_MOD_SHIFT);preedit("あa");
    key(SZ_KEY_TEXT,'B',SZ_MOD_CAPS);preedit("あaB");
    key(SZ_KEY_TEXT,'c',SZ_MOD_CAPS|SZ_MOD_SHIFT);
    key(SZ_KEY_TEXT,'c',SZ_MOD_CAPS|SZ_MOD_SHIFT);
    key(SZ_KEY_TEXT,'D',SZ_MOD_CAPS);key(SZ_KEY_TEXT,'A',SZ_MOD_CAPS);preedit("あaBccだ");
    clear();type("Aa");key(SZ_KEY_TEXT,0x304b,0);type("na");preedit("Aaかな");
    /* Editing must not feed existing ASCII letters back into romaji conversion. */
    clear();type("ABC");key(SZ_KEY_LEFT,0,0);key(SZ_KEY_BACKSPACE,0,0);preedit("AC");
    type("e");preedit("AeC");
    key(SZ_KEY_HOME,0,0);type("ka");preedit("かAeC");
    key(SZ_KEY_END,0,0);type("na");preedit("かAeCな");
    key(SZ_KEY_BACKSPACE,0,0);preedit("かAeC");
    key(SZ_KEY_ENTER,0,0);assert(!strcmp(session->commit,"かAeC"));
    clear();key(SZ_KEY_TEXT,0xff21,0);key(SZ_KEY_TEXT,0xff22,0);
    key(SZ_KEY_F10,0,0);preedit("AB");
    /* Cursor motion must preserve the input spelling for F9/F10, even when
     * the reverse table would choose a different romanization. */
    clear();type("shi");preedit("し");
    assert(key(SZ_KEY_LEFT,0,0)==1 && !session->preedit_cursor);
    assert(key(SZ_KEY_RIGHT,0,0)==1 && session->preedit_cursor==1);
    assert(key(SZ_KEY_F10,0,0)==1);preedit("shi");
    assert(key(SZ_KEY_F9,0,0)==1);preedit("ｓｈｉ");
    assert(key(SZ_KEY_ESCAPE,0,0)==1);preedit("し");
    assert(key(SZ_KEY_HOME,0,0)==1 && !session->preedit_cursor);
    assert(key(SZ_KEY_DELETE,0,0)==1);preedit("");
    type("ka");assert(key(SZ_KEY_F10,0,0)==1);preedit("ka");
    clear();type("shi");assert(key(SZ_KEY_HOME,0,0)==1);
    type("ka");preedit("かし");assert(key(SZ_KEY_F10,0,0)==1);preedit("kasi");
    assert(key(SZ_KEY_TEXT,'n',0)==1 && !strcmp(session->commit,"kasi"));preedit("n");
    type("a");preedit("な");assert(key(SZ_KEY_F10,0,0)==1);preedit("na");
    assert(key(SZ_KEY_ENTER,0,0)==1 && !strcmp(session->commit,"na"));drained();
    clear();type("Aka");preedit("Aka");
    assert(key(SZ_KEY_LEFT,0,0)==1);
    assert(key(SZ_KEY_F6,0,0)==1);preedit("あか");
    assert(key(SZ_KEY_F7,0,0)==1);preedit("アカ");
    assert(key(SZ_KEY_F8,0,0)==1);preedit("ｱｶ");
    assert(key(SZ_KEY_ESCAPE,0,0)==1);preedit("Aka");
    assert(key(SZ_KEY_ENTER,0,0)==1 && !strcmp(session->commit,"Aka"));drained();
    clear();type("wwwwaka");preedit("wwっわか");
    assert(key(SZ_KEY_HOME,0,0)==1 && key(SZ_KEY_END,0,0)==1);
    assert(key(SZ_KEY_F6,0,0)==1);preedit("wwっわか");
    assert(key(SZ_KEY_F7,0,0)==1);preedit("wwッワカ");
    assert(key(SZ_KEY_F8,0,0)==1);preedit("wwｯﾜｶ");
    assert(key(SZ_KEY_F10,0,0)==1);preedit("wwwwaka");
    assert(key(SZ_KEY_ESCAPE,0,0)==1);preedit("wwっわか");
    assert(key(SZ_KEY_BACKSPACE,0,0)==1);preedit("wwっわ");
    assert(key(SZ_KEY_F6,0,0)==1);preedit("wwっわ");
    assert(key(SZ_KEY_F7,0,0)==1);preedit("wwッワ");
    assert(key(SZ_KEY_F8,0,0)==1);preedit("wwｯﾜ");
    assert(key(SZ_KEY_ESCAPE,0,0)==1);preedit("wwっわ");
    assert(key(SZ_KEY_ENTER,0,0)==1 && !strcmp(session->commit,"wwっわ"));
    /* Width previews must not lose temporary ASCII spans on Space. */
    for(enum shizc_key width=SZ_KEY_F9;width<=SZ_KEY_F10;++width) {
        clear();type("Google");
        assert(key(width,0,0)==1);
        assert(key(SZ_KEY_SPACE,0,0)==1);
        int literal=0;
        for(size_t i=0;i<session->candidates.count;++i)
            literal|=!strcmp(session->candidates.items[i].text,"Google");
        assert(literal);
    }
    /* Stale candidates must not survive any exit from conversion. */
    const enum shizc_key cancel[]={SZ_KEY_ESCAPE,SZ_KEY_BACKSPACE,SZ_KEY_DELETE,
        SZ_KEY_F6,SZ_KEY_F7,SZ_KEY_F8,SZ_KEY_F9,SZ_KEY_F10,
        SZ_KEY_HOME,SZ_KEY_END,SZ_KEY_LEFT,SZ_KEY_RIGHT};
    for(size_t i=0;i<sizeof(cancel)/sizeof(cancel[0]);++i) {
        clear();type("nihon");
        assert(key(SZ_KEY_SPACE,0,0)==1 && key(SZ_KEY_DOWN,0,0)==1);
        assert(session->selected==1);
        assert(key(cancel[i],0,0)==1 && !session->commit[0]);
        for(size_t n=strlen(session->preedit);n<sizeof(session->preedit);++n)
            assert(!session->preedit[n]);
        const unsigned char *data=(const unsigned char *)&session->candidates;
        for(size_t n=0;n<sizeof(session->candidates);++n) assert(!data[n]);
        assert(shizc_session_select(session,0,1)==0 && !session->commit[0]);
    }
    clear();type("nihon");
    assert(key(SZ_KEY_SPACE,0,0)==1 && session->mode==SZ_CONVERTED);
    assert(session->candidates.count>1);
    key(SZ_KEY_SPACE,0,0);assert(session->selected==1);
    key(SZ_KEY_SPACE,0,SZ_MOD_SHIFT);assert(session->selected==0);
    key(SZ_KEY_ESCAPE,0,0);preedit("にほn");
    key(SZ_KEY_SPACE,0,0);
    char selected[SHIZC_MAX_OUTPUT];strcpy(selected,session->preedit);
    key(SZ_KEY_TEXT,'k',0);assert(!strcmp(session->commit,selected));preedit("k");
    key(SZ_KEY_TEXT,'a',0);assert(!session->commit[0]);preedit("か");
    size_t raw_length=session->length;
    assert(key(SZ_KEY_TEXT,'a',SZ_MOD_CTRL)==0);
    assert(session->length==raw_length);preedit("か");
    assert(key(SZ_KEY_TEXT,'a',SZ_MOD_ALT)==0);preedit("か");
    assert(key(SZ_KEY_TEXT,'a',SZ_MOD_SUPER)==0);preedit("か");
    /* Edit the last visible kana, then reconvert and commit the new reading. */
    clear();type("nihonka");preedit("にほんか");
    assert(key(SZ_KEY_SPACE,0,0)==1 && key(SZ_KEY_ESCAPE,0,0)==1);
    assert(key(SZ_KEY_BACKSPACE,0,0)==1);preedit("にほん");
    type("go");preedit("にほんご");
    assert(key(SZ_KEY_SPACE,0,0)==1);preedit("日本語");
    assert(key(SZ_KEY_ENTER,0,0)==1 && !strcmp(session->commit,"日本語"));
    drained();
    clear();type("nihon");
    assert(shizc_session_key(session,NULL,SZ_KEY_SPACE,0,0)==-1);
    preedit("にほn");assert(session->length>0 && session->mode==SZ_EDIT);
    /* Use a hand-constructed list for precise page/number boundary semantics. */
    session->mode=SZ_CONVERTED;session->candidates.count=12;session->selected=0;
    for(size_t i=0;i<12;++i)
        snprintf(session->candidates.items[i].text,SHIZC_MAX_OUTPUT,"candidate-%zu",i+1);
    assert(shizc_session_select(session,12,0)==0);
    assert(shizc_session_select(session,1,0)==1);preedit("candidate-2");
    assert(key(SZ_KEY_PAGE_DOWN,0,0)==1 && session->selected==10);preedit("candidate-11");
    assert(key(SZ_KEY_PAGE_UP,0,0)==1 && session->selected==1);preedit("candidate-2");
    assert(key(SZ_KEY_PAGE_UP,0,0)==1 && session->selected==10);preedit("candidate-11");
    assert(key(SZ_KEY_TEXT,'9',0)==1 && session->selected==10 && !session->commit[0]);
    assert(key(SZ_KEY_TEXT,'3',0)==1 && !strcmp(session->commit,"candidate-12"));
    assert(!session->length && session->mode==SZ_EDIT);
    clear();type("n");
    assert(key(SZ_KEY_TEXT,0xd800,0)==-1);preedit("n");
    assert(key(SZ_KEY_TEXT,0x110000,0)==-1);preedit("n");
    assert(key(SZ_KEY_TEXT,0,0)==0);preedit("n");
    clear();assert(key(SZ_KEY_TEXT,0x65e5,0)==1);preedit("日");
    assert(key(SZ_KEY_TEXT,0x1f600,0)==1);preedit("日😀");
    key(SZ_KEY_BACKSPACE,0,0);preedit("日");
    /* Direct Unicode keyvals must commit and convert the displayed kana. */
    clear();assert(key(SZ_KEY_TEXT,0x30ab,0)==1);preedit("か");
    key(SZ_KEY_ENTER,0,0);assert(!strcmp(session->commit,"か"));
    const uint32_t voiced[][2]={{0xff76,0xff9e},{0x304b,0x3099}};
    const char *original[]={"ｶﾞ","か\u3099"};
    for(size_t i=0;i<2;++i) {
        clear();key(SZ_KEY_TEXT,voiced[i][0],0);key(SZ_KEY_TEXT,voiced[i][1],0);
        preedit(original[i]);
        key(SZ_KEY_F6,0,0);preedit("が");
        key(SZ_KEY_F7,0,0);preedit("ガ");
        key(SZ_KEY_F8,0,0);preedit("ｶﾞ");
        key(SZ_KEY_F9,0,0);preedit("ｇａ");
        key(SZ_KEY_F10,0,0);preedit("ga");
        key(SZ_KEY_ESCAPE,0,0);preedit(original[i]);
        key(SZ_KEY_ENTER,0,0);assert(!strcmp(session->commit,original[i]));drained();
    }
    clear();
    const uint32_t katakana[]={0x30cb,0x30db,0x30f3,0x30b4};
    for(size_t i=0;i<sizeof(katakana)/sizeof(katakana[0]);++i)
        assert(key(SZ_KEY_TEXT,katakana[i],0)==1);
    preedit("にほんご");assert(key(SZ_KEY_SPACE,0,0)==1);
    preedit("日本語");key(SZ_KEY_ENTER,0,0);
    assert(!strcmp(session->commit,"日本語"));
    /* Deleting y would close an unfinished ny before the kana, expanding
     * n to ん and producing 1024 bytes. Reject just that edit, then recover. */
    clear();type("ny");
    for(size_t i=0;i<340;++i) type("ka");
    type("w");assert(strlen(session->preedit)==1023);
    assert(key(SZ_KEY_HOME,0,0)==1 && key(SZ_KEY_RIGHT,0,0)==1);
    assert(key(SZ_KEY_DELETE,0,0)==-1 && session->error[0]);
    assert(!strncmp(session->preedit,"nyか",5) && session->preedit_cursor==1);
    assert(key(SZ_KEY_BACKSPACE,0,0)==1 && !session->error[0]);
    assert(!strncmp(session->preedit,"yか",4) && !session->preedit_cursor);
    assert(key(SZ_KEY_DELETE,0,0)==1 && strlen(session->preedit)==1021);
    assert(key(SZ_KEY_END,0,0)==1 && session->preedit_cursor==341);
    assert(key(SZ_KEY_ENTER,0,0)==1 && strlen(session->commit)==1021);
    drained();
    clear();unsigned accepted=0;
    while(key(SZ_KEY_TEXT,'a',0)==1) ++accepted;
    assert(accepted==341 && strlen(session->preedit)==1023);
    key(SZ_KEY_BACKSPACE,0,0);assert(strlen(session->preedit)==1020);
    assert(key(SZ_KEY_TEXT,'a',0)==1 && strlen(session->preedit)==1023);
    assert(key(SZ_KEY_TEXT,'a',0)==-1 && strlen(session->preedit)==1023);
    assert(key(SZ_KEY_TEXT,'A',SZ_MOD_SHIFT)==-1);
    assert(!session->temporary_ascii && !session->shifted_sequence_count);
    key(SZ_KEY_BACKSPACE,0,0);key(SZ_KEY_TEXT,'a',0);
    assert(strlen(session->preedit)==1023 && !session->temporary_ascii);
    clear();type("A");accepted=1;
    while(key(SZ_KEY_TEXT,'b',0)==1) ++accepted;
    assert(accepted==1023 && strlen(session->preedit)==1023);
    assert(session->temporary_ascii);
    key(SZ_KEY_BACKSPACE,0,0);assert(strlen(session->preedit)==1022);
    assert(key(SZ_KEY_TEXT,'c',0)==1 && strlen(session->preedit)==1023);
    clear();
    /* Exercise mixed state transitions, malformed scalar input, and cursor bounds. */
    for(unsigned i=0;i<25000;++i) {
        enum shizc_key k=(enum shizc_key)(rand32()%(SZ_KEY_OTHER+1));
        uint32_t cp='a'+rand32()%26;
        if((i%23)==0) cp=0x3041+rand32()%80;
        unsigned modifiers=(i%19)==0?SZ_MOD_CTRL:0;
        if((i%7)==0) {cp='A'+rand32()%26;modifiers|=SZ_MOD_SHIFT;}
        if((i%11)==0) modifiers|=SZ_MOD_CAPS;
        (void)key(k,cp,modifiers);
        if((i%211)==0) clear();
    }
    clear();
    const unsigned char *bytes=(const unsigned char*)session;
    for(size_t i=0;i<sizeof(*session);++i) assert(bytes[i]==0);
    shizc_engine_close(engine);
    full_calendar(argv[1]);
    free(session);
    puts("session: Mozc Shift/Caps, mixed ASCII/kana editing, candidates, limits, 25000 state transitions passed");
    return 0;
}
