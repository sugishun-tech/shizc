/* SPDX-License-Identifier: BSD-3-Clause */
#include "session.h"
#include "shizc_input.h"
#include <stdio.h>
#include <string.h>

static void erase(void *memory, size_t length) {
    volatile unsigned char *p=memory;
    while(length--) *p++=0;
}
static size_t chars(const char *s) {
    size_t n=0;
    for (const unsigned char *p=(const unsigned char*)s;*p;++p)
        n+=(*p & 0xc0u)!=0x80u;
    return n;
}
static size_t previous(const char *s,size_t p) {
    if (!p) return 0;
    --p;
    while(p && ((unsigned char)s[p]&0xc0u)==0x80u) --p;
    return p;
}
static size_t next(const char *s,size_t n,size_t p) {
    if(p>=n) return n;
    ++p;
    while(p<n && ((unsigned char)s[p]&0xc0u)==0x80u) ++p;
    return p;
}
static int failure(shizc_session *s,const char *message) {
    (void)snprintf(s->error,sizeof(s->error),"%s",message);
    return -1;
}
void shizc_session_reset(shizc_session *s) {
    if(s) erase(s,sizeof(*s));
}
void shizc_session_drain(shizc_session *s) {
    if(s) erase(s->commit,sizeof(s->commit));
}
static void clear_preedit(shizc_session *s) {
    erase(s->raw,sizeof(s->raw));
    erase(s->preedit,sizeof(s->preedit));
    erase(&s->candidates,sizeof(s->candidates));
    s->length=s->cursor=s->preedit_cursor=s->selected=0;
    s->mode=SZ_EDIT;
}
static int refresh(shizc_session *s) {
    char reading[SHIZC_MAX_OUTPUT];
    int n;
    if(s->mode==SZ_CONVERTED) {
        if(s->selected>=s->candidates.count) return failure(s,"Invalid candidate index");
        memcpy(s->preedit,s->candidates.items[s->selected].text,
               strlen(s->candidates.items[s->selected].text)+1);
        s->preedit_cursor=chars(s->preedit);
        return 0;
    }
    /* Display trailing n as provisional ん. Raw n is retained, so na/nya
     * still recompute correctly, while IBus focus COMMIT never commits a raw n. */
    n=shizc_romaji(s->raw,reading,sizeof(reading),1);
    if(n<0) return failure(s,"Input cannot be represented");
    switch(s->mode) {
        case SZ_KATAKANA: n=shizc_katakana(reading,s->preedit,sizeof(s->preedit),0); break;
        case SZ_HALF_KATAKANA: n=shizc_katakana(reading,s->preedit,sizeof(s->preedit),1); break;
        case SZ_FULL_ASCII: n=shizc_latin(s->raw,s->preedit,sizeof(s->preedit),1); break;
        case SZ_ASCII: n=shizc_latin(s->raw,s->preedit,sizeof(s->preedit),0); break;
        default: n=shizc_hiragana(reading,s->preedit,sizeof(s->preedit)); break;
    }
    if(n<0) return failure(s,"Output limit reached");
    if(s->mode==SZ_EDIT && s->cursor<s->length) {
        char prefix[SHIZC_MAX_INPUT],converted[SHIZC_MAX_OUTPUT];
        memcpy(prefix,s->raw,s->cursor); prefix[s->cursor]='\0';
        if(shizc_romaji(prefix,converted,sizeof(converted),0)<0)
            return failure(s,"Invalid input cursor");
        s->preedit_cursor=chars(converted);
        size_t total=chars(s->preedit);
        if(s->preedit_cursor>total) s->preedit_cursor=total;
    } else s->preedit_cursor=chars(s->preedit);
    return 0;
}
/* Editing refers to visible Unicode characters, not internal roman keystrokes.
 * Materialization also prevents deleting only the 'a' of an already composed ka.
 */
static int materialize(shizc_session *s) {
    s->mode=SZ_EDIT;
    if(refresh(s)<0) return -1;
    size_t n=strlen(s->preedit);
    if(n>=sizeof(s->raw)) return failure(s,"Input limit reached");
    size_t p=0,c=0;
    while(p<n && c<s->preedit_cursor) {p=next(s->preedit,n,p);++c;}
    memcpy(s->raw,s->preedit,n+1);
    s->length=n;s->cursor=p;
    return 0;
}
int shizc_session_commit(shizc_session *s) {
    if(!s) return -1;
    if(!s->length) return 0;
    /* Commit exactly the finalized display, including direct Unicode kana.
     * Using only the raw romaji conversion here committed カ while showing か. */
    if(refresh(s)<0) return -1;
    memcpy(s->commit,s->preedit,strlen(s->preedit)+1);
    clear_preedit(s);
    return 1;
}
int shizc_session_select(shizc_session *s,size_t absolute_index,int commit) {
    if(!s || s->mode!=SZ_CONVERTED || absolute_index>=s->candidates.count) return 0;
    s->selected=absolute_index;
    if(refresh(s)<0) return -1;
    return commit?shizc_session_commit(s):1;
}
int shizc_session_page(shizc_session *s,int direction) {
    if(!s || s->mode!=SZ_CONVERTED || !s->candidates.count) return 0;
    size_t page=s->selected/SHIZC_PAGE_SIZE;
    size_t pages=(s->candidates.count+SHIZC_PAGE_SIZE-1)/SHIZC_PAGE_SIZE;
    size_t column=s->selected%SHIZC_PAGE_SIZE;
    page=direction>0?(page+1)%pages:(page+pages-1)%pages;
    size_t selected=page*SHIZC_PAGE_SIZE+column;
    if(selected>=s->candidates.count) selected=s->candidates.count-1;
    return shizc_session_select(s,selected,0);
}
static int convert(shizc_session *s,shizc_engine *engine,int direction) {
    if(!s->length) return 0;
    if(s->mode==SZ_CONVERTED) {
        size_t count=s->candidates.count;
        if(!count) return failure(s,"No conversion candidates");
        s->selected=direction>0?(s->selected+1)%count:(s->selected+count-1)%count;
        return refresh(s)<0?-1:1;
    }
    if(!engine) return failure(s,"Conversion dictionary is unavailable");
    char roman[SHIZC_MAX_INPUT],reading[SHIZC_MAX_INPUT];
    if(shizc_romaji(s->raw,roman,sizeof(roman),1)<0 ||
       shizc_hiragana(roman,reading,sizeof(reading))<0)
        return failure(s,"Input limit reached");
    if(shizc_convert(engine,reading,&s->candidates,s->error,sizeof(s->error))<0) {
        /* Engine error text must not contain input data; clear candidates. */
        erase(&s->candidates,sizeof(s->candidates));
        return failure(s,"Conversion failed; input was preserved");
    }
    if(!s->candidates.count) return failure(s,"No conversion candidates");
    s->mode=SZ_CONVERTED;s->selected=0;
    return refresh(s)<0?-1:1;
}
static size_t encode(uint32_t cp,char out[4]) {
    if(cp<0x80) {out[0]=(char)cp;return 1;}
    if(cp<0x800) {out[0]=(char)(0xc0u|(cp>>6));out[1]=(char)(0x80u|(cp&63u));return 2;}
    if(cp>=0xd800 && cp<=0xdfff) return 0;
    if(cp<0x10000) {
        out[0]=(char)(0xe0u|(cp>>12));out[1]=(char)(0x80u|((cp>>6)&63u));
        out[2]=(char)(0x80u|(cp&63u));return 3;
    }
    if(cp>0x10ffff) return 0;
    out[0]=(char)(0xf0u|(cp>>18));out[1]=(char)(0x80u|((cp>>12)&63u));
    out[2]=(char)(0x80u|((cp>>6)&63u));out[3]=(char)(0x80u|(cp&63u));return 4;
}
int shizc_session_key(shizc_session *s,shizc_engine *engine,
                     enum shizc_key key,uint32_t cp,unsigned modifiers) {
    if(!s) return -1;
    shizc_session_drain(s);s->error[0]='\0';
    if(modifiers & (SZ_MOD_CTRL|SZ_MOD_ALT|SZ_MOD_SUPER)) return 0;
    if(key==SZ_KEY_ENTER) return shizc_session_commit(s);
    if(key==SZ_KEY_ESCAPE) {
        if(!s->length) return 0;
        if(s->mode!=SZ_EDIT) {s->mode=SZ_EDIT;return refresh(s)<0?-1:1;}
        clear_preedit(s);return 1;
    }
    if(key==SZ_KEY_SPACE || key==SZ_KEY_TAB)
        return convert(s,engine,(modifiers&SZ_MOD_SHIFT)?-1:1);
    if(key==SZ_KEY_PAGE_UP || key==SZ_KEY_PAGE_DOWN)
        return shizc_session_page(s,key==SZ_KEY_PAGE_DOWN?1:-1);
    if(key==SZ_KEY_UP || key==SZ_KEY_DOWN) {
        if(s->mode!=SZ_CONVERTED) return 0;
        return convert(s,engine,key==SZ_KEY_DOWN?1:-1);
    }
    if(key>=SZ_KEY_F6 && key<=SZ_KEY_F10) {
        if(!s->length) return 0;
        static const enum shizc_mode modes[]={SZ_HIRAGANA,SZ_KATAKANA,SZ_HALF_KATAKANA,SZ_FULL_ASCII,SZ_ASCII};
        s->mode=modes[key-SZ_KEY_F6];
        return refresh(s)<0?-1:1;
    }
    if(key==SZ_KEY_BACKSPACE || key==SZ_KEY_DELETE) {
        if(!s->length) return 0;
        if(s->mode!=SZ_EDIT) {s->mode=SZ_EDIT;return refresh(s)<0?-1:1;}
        if(materialize(s)<0) return -1;
        size_t from=s->cursor,to=s->cursor;
        if(key==SZ_KEY_BACKSPACE) from=previous(s->raw,from);
        else to=next(s->raw,s->length,to);
        memmove(s->raw+from,s->raw+to,s->length-to+1);
        size_t old=s->length;
        s->length-=to-from;s->cursor=from;
        if(old>s->length) erase(s->raw+s->length+1,old-s->length);
        return refresh(s)<0?-1:1;
    }
    if(key==SZ_KEY_LEFT || key==SZ_KEY_RIGHT || key==SZ_KEY_HOME || key==SZ_KEY_END) {
        if(!s->length) return 0;
        if(materialize(s)<0) return -1;
        if(key==SZ_KEY_LEFT) s->cursor=previous(s->raw,s->cursor);
        else if(key==SZ_KEY_RIGHT) s->cursor=next(s->raw,s->length,s->cursor);
        else if(key==SZ_KEY_HOME) s->cursor=0;
        else s->cursor=s->length;
        return refresh(s)<0?-1:1;
    }
    if(key!=SZ_KEY_TEXT || cp<0x20 || (cp>=0x7f && cp<=0x9f)) return 0;
    if(s->mode==SZ_CONVERTED && !(modifiers&SZ_MOD_SHIFT) && cp>='1' && cp<='9') {
        size_t index=(s->selected/SHIZC_PAGE_SIZE)*SHIZC_PAGE_SIZE+cp-'1';
        if(index>=s->candidates.count) return 1;
        return shizc_session_select(s,index,1);
    }
    char encoded[4];size_t bytes=encode(cp,encoded);
    if(!bytes) return failure(s,"Invalid Unicode input");
    if(s->mode!=SZ_EDIT && shizc_session_commit(s)<0) return -1;
    if(bytes>=sizeof(s->raw)-s->length) return failure(s,"Input limit reached");
    char trial[SHIZC_MAX_INPUT],rendered[SHIZC_MAX_OUTPUT];
    memcpy(trial,s->raw,s->cursor);
    memcpy(trial+s->cursor,encoded,bytes);
    memcpy(trial+s->cursor+bytes,s->raw+s->cursor,s->length-s->cursor+1);
    int n=shizc_romaji(trial,rendered,sizeof(rendered),1);
    if(n<0 || n>=SHIZC_MAX_INPUT) return failure(s,"Input limit reached");
    memcpy(s->raw,trial,s->length+bytes+1);
    s->length+=bytes;s->cursor+=bytes;
    return refresh(s)<0?-1:1;
}
