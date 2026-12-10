/* SPDX-License-Identifier: BSD-3-Clause */
#define _DEFAULT_SOURCE
#include "session.h"
#include "shizc_input.h"
#include <stdio.h>
#include <string.h>

static void erase(void *memory, size_t length) {
    /* Debian/glibc guarantees this wipe is not optimized away. Its optimized
     * memory clearing avoids a byte-at-a-time loop over the 128 KiB list on
     * every commit/reset, while retaining the complete erasure guarantee. */
    explicit_bzero(memory,length);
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
    if(s && s->commit[0]) erase(s->commit,sizeof(s->commit));
}
static void clear_preedit(shizc_session *s) {
    erase(s->raw,sizeof(s->raw));
    erase(s->literal,sizeof(s->literal));
    erase(s->preedit,sizeof(s->preedit));
    erase(&s->candidates,sizeof(s->candidates));
    s->length=s->cursor=s->preedit_cursor=s->selected=0;
    s->temporary_ascii=s->shifted_sequence_count=0;
    s->mode=SZ_EDIT;
}
/* Render each roman/literal run separately. Case cannot encode the distinction:
 * after typing Shift+A, subsequent lowercase letters must also remain ASCII.
 * Optional output flags preserve that distinction when editing visible text. */
static int compose(const char *raw,const unsigned char *literal,size_t length,
                   char *output,size_t capacity,unsigned char *output_literal,
                   int finalize) {
    size_t used=0;
    if(!capacity) return -1;
    for(size_t start=0;start<length;) {
        size_t end=start+1;
        while(end<length && literal[end]==literal[start]) ++end;
        char part[SHIZC_MAX_INPUT],rendered[SHIZC_MAX_OUTPUT];
        size_t n=end-start;
        const char *text=raw+start;
        if(!literal[start]) {
            memcpy(part,text,n);part[n]='\0';
            /* A following literal run closes the roman composition. The last
             * run stays pending until Space/Enter, as in Mozc (n -> na/nya). */
            int result=shizc_romaji(part,rendered,sizeof(rendered),finalize || end<length);
            if(result<0 || shizc_hiragana(rendered,rendered,sizeof(rendered))<0) return -1;
            n=strlen(rendered);text=rendered;
        }
        if(n>=capacity-used) return -1;
        memcpy(output+used,text,n);
        if(output_literal) memset(output_literal+used,literal[start],n);
        used+=n;start=end;
    }
    output[used]='\0';
    if(output_literal) output_literal[used]=0;
    return (int)used;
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
    if(s->mode==SZ_EDIT) {
        n=compose(s->raw,s->literal,s->length,s->preedit,sizeof(s->preedit),NULL,0);
    } else if(s->mode==SZ_FULL_ASCII || s->mode==SZ_ASCII) {
        n=shizc_latin(s->raw,s->preedit,sizeof(s->preedit),s->mode==SZ_FULL_ASCII);
    } else {
        /* Explicit F6/F7/F8 conversion finalizes a pending n. */
        n=shizc_romaji(s->raw,reading,sizeof(reading),1);
        if(n<0) return failure(s,"Input cannot be represented");
        if(s->mode==SZ_KATAKANA || s->mode==SZ_HALF_KATAKANA)
            n=shizc_katakana(reading,s->preedit,sizeof(s->preedit),s->mode==SZ_HALF_KATAKANA);
        else n=shizc_hiragana(reading,s->preedit,sizeof(s->preedit));
    }
    if(n<0) return failure(s,"Output limit reached");
    if(s->mode==SZ_EDIT && s->cursor<s->length) {
        char converted[SHIZC_MAX_OUTPUT];
        if(compose(s->raw,s->literal,s->cursor,converted,sizeof(converted),NULL,0)<0)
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
    char raw[SHIZC_MAX_INPUT];unsigned char literal[SHIZC_MAX_INPUT];
    int size=compose(s->raw,s->literal,s->length,raw,sizeof(raw),literal,0);
    if(size<0) return failure(s,"Input limit reached");
    size_t n=(size_t)size;
    size_t p=0,c=0;
    while(p<n && c<s->preedit_cursor) {p=next(s->preedit,n,p);++c;}
    memcpy(s->raw,raw,n+1);memcpy(s->literal,literal,n+1);
    s->length=n;s->cursor=p;
    return 0;
}
int shizc_session_commit(shizc_session *s) {
    if(!s) return -1;
    if(!s->length) return 0;
    /* Enter finalizes pending roman input. Keep literal ASCII runs and direct
     * Unicode kana normalization identical to the normal display. */
    if(s->mode==SZ_EDIT) {
        if(compose(s->raw,s->literal,s->length,s->preedit,sizeof(s->preedit),NULL,1)<0)
            return failure(s,"Output limit reached");
    } else if(refresh(s)<0) return -1;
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
    char reading[SHIZC_MAX_INPUT];
    if(s->mode==SZ_EDIT) {
        if(compose(s->raw,s->literal,s->length,reading,sizeof(reading),NULL,1)<0)
            return failure(s,"Input limit reached");
    } else if(shizc_romaji(s->raw,reading,sizeof(reading),1)<0 ||
              shizc_hiragana(reading,reading,sizeof(reading))<0) {
        return failure(s,"Input limit reached");
    }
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
static void input_mode_at_cursor(shizc_session *s) {
    s->shifted_sequence_count=0;s->temporary_ascii=0;
    if(s->cursor) {
        unsigned previous_literal=s->literal[previous(s->raw,s->cursor)];
        if(s->cursor==s->length || previous_literal==s->literal[s->cursor])
            s->temporary_ascii=previous_literal;
    }
}
int shizc_session_key(shizc_session *s,shizc_engine *engine,
                     enum shizc_key key,uint32_t cp,unsigned modifiers) {
    if(!s) return -1;
    shizc_session_drain(s);s->error[0]='\0';
    if(modifiers & (SZ_MOD_CTRL|SZ_MOD_ALT|SZ_MOD_SUPER)) return 0;
    if(key==SZ_KEY_SHIFT) {
        /* This is a Shift tap, not the release after a Shift+letter chord. */
        if(!s->length || (!s->temporary_ascii && !s->shifted_sequence_count)) return 0;
        s->temporary_ascii=s->shifted_sequence_count=0;
        return 1;
    }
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
        if((key==SZ_KEY_BACKSPACE && !s->cursor) ||
           (key==SZ_KEY_DELETE && s->cursor==s->length)) return 1;
        if(materialize(s)<0) return -1;
        size_t from=s->cursor,to=s->cursor;
        if(key==SZ_KEY_BACKSPACE) from=previous(s->raw,from);
        else to=next(s->raw,s->length,to);
        if(key==SZ_KEY_BACKSPACE) {s->cursor=from;input_mode_at_cursor(s);}
        memmove(s->raw+from,s->raw+to,s->length-to+1);
        memmove(s->literal+from,s->literal+to,s->length-to+1);
        size_t old=s->length;
        s->length-=to-from;s->cursor=from;
        if(old>s->length) {
            erase(s->raw+s->length+1,old-s->length);
            erase(s->literal+s->length+1,old-s->length);
        }
        if(key==SZ_KEY_DELETE) input_mode_at_cursor(s);
        return refresh(s)<0?-1:1;
    }
    if(key==SZ_KEY_LEFT || key==SZ_KEY_RIGHT || key==SZ_KEY_HOME || key==SZ_KEY_END) {
        if(!s->length) return 0;
        if(s->mode==SZ_EDIT &&
           (((key==SZ_KEY_LEFT || key==SZ_KEY_HOME) && !s->cursor) ||
            ((key==SZ_KEY_RIGHT || key==SZ_KEY_END) && s->cursor==s->length))) {
            if(key==SZ_KEY_HOME || key==SZ_KEY_END)
                s->temporary_ascii=s->shifted_sequence_count=0;
            return 1;
        }
        if(materialize(s)<0) return -1;
        if(key==SZ_KEY_LEFT) s->cursor=previous(s->raw,s->cursor);
        else if(key==SZ_KEY_RIGHT) s->cursor=next(s->raw,s->length,s->cursor);
        else if(key==SZ_KEY_HOME) s->cursor=0;
        else s->cursor=s->length;
        if(key==SZ_KEY_HOME || key==SZ_KEY_END)
            s->temporary_ascii=s->shifted_sequence_count=0;
        else input_mode_at_cursor(s);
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
    unsigned temporary_ascii=s->temporary_ascii,sequence=s->shifted_sequence_count;
    int caps=(modifiers&SZ_MOD_CAPS)!=0;
    int upper=cp>='A' && cp<='Z',lower=cp>='a' && cp<='z';
    if(cp>=0x80) {temporary_ascii=0;sequence=0;}
    else if((!caps && upper) || (caps && lower)) {
        temporary_ascii=1;
        if(sequence<2) ++sequence;
    } else if((!caps && lower) || (caps && upper)) {
        if(sequence>1) temporary_ascii=0;
        sequence=0;
    } else sequence=0;
    char trial[SHIZC_MAX_INPUT],rendered[SHIZC_MAX_INPUT];
    unsigned char literal[SHIZC_MAX_INPUT];
    memcpy(trial,s->raw,s->cursor);
    memcpy(literal,s->literal,s->cursor);
    memcpy(trial+s->cursor,encoded,bytes);
    memset(literal+s->cursor,(int)temporary_ascii,bytes);
    memcpy(trial+s->cursor+bytes,s->raw+s->cursor,s->length-s->cursor+1);
    memcpy(literal+s->cursor+bytes,s->literal+s->cursor,s->length-s->cursor+1);
    int n=compose(trial,literal,s->length+bytes,rendered,sizeof(rendered),NULL,0);
    if(n<0) return failure(s,"Input limit reached");
    size_t preedit_cursor=chars(rendered);
    if(s->cursor<s->length) {
        char prefix[SHIZC_MAX_OUTPUT];
        if(compose(trial,literal,s->cursor+bytes,prefix,sizeof(prefix),NULL,0)<0)
            return failure(s,"Invalid input cursor");
        size_t prefix_chars=chars(prefix);
        if(prefix_chars<preedit_cursor) preedit_cursor=prefix_chars;
    }
    memcpy(s->raw,trial,s->length+bytes+1);
    memcpy(s->literal,literal,s->length+bytes+1);
    s->length+=bytes;s->cursor+=bytes;
    s->temporary_ascii=temporary_ascii;s->shifted_sequence_count=sequence;
    memcpy(s->preedit,rendered,(size_t)n+1);s->preedit_cursor=preedit_cursor;
    return 1;
}
