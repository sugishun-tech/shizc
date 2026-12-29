/* SPDX-License-Identifier: BSD-3-Clause */
#define _DEFAULT_SOURCE
#include "session.h"
#include "shizc_input.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

static void erase(void *memory, size_t length) {
    /* Debian/glibc guarantees this wipe is not optimized away. Its optimized
     * memory clearing avoids a byte-at-a-time loop over the 128 KiB list on
     * reset and when leaving conversion. */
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
static void clear_candidates(shizc_session *s) {
    erase(&s->candidates,sizeof(s->candidates));
    s->selected=0;
}
static void clear_preedit(shizc_session *s) {
    erase(s->raw,sizeof(s->raw));
    erase(s->literal,sizeof(s->literal));
    erase(s->preedit,sizeof(s->preedit));
    if(s->spelling[0]) erase(s->spelling,sizeof(s->spelling));
    erase(s->error,sizeof(s->error));
    /* Reset zeroes the whole session. Only conversion writes this list, and
     * every failure or departure from conversion erases the entire list.
     * Ordinary typing may therefore leave the already empty buffer alone. */
    if(s->candidates.count) clear_candidates(s);
    s->stable_input=s->stable_output=s->stable_chars=0;
    s->length=s->cursor=s->preedit_cursor=0;
    s->temporary_ascii=s->shifted_sequence_count=0;
    s->mode=SZ_EDIT;
}
/* Render each roman/literal run separately. Case cannot encode the distinction:
 * after typing Shift+A, subsequent lowercase letters must also remain ASCII.
 * Optional output flags preserve that distinction when editing visible text. */
enum { TEMPORARY=1, FIXED=2 };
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
            /* A following literal closes the roman run, even when rendering
             * only the prefix up to the caret. The flag array has a zero
             * sentinel so the final run can stay pending until Space/Enter. */
            int closed=finalize || end<length || literal[end];
            int result=shizc_romaji(part,rendered,sizeof(rendered),closed);
            if(result<0 || shizc_japanese(rendered,rendered,sizeof(rendered),finalize)<0) return -1;
            n=strlen(rendered);text=rendered;
        }
        if(n>=capacity-used) return -1;
        memcpy(output+used,text,n);
        if(output_literal) {
            memset(output_literal+used,literal[start],n);
            /* The pinned www rule emits a fixed w and carries ww. Once the
             * carry resolves to っ, replaying those fixed w's before っ
             * would produce another っ. Keep trailing pending w's editable. */
            if(!literal[start]) {
                for(size_t i=0;i<n;) {
                    if(text[i]!='w') {++i;continue;}
                    size_t a=i;
                    while(i<n && text[i]=='w') ++i;
                    if(i-a>=2 && n-i>=3 && !memcmp(text+i,"っ",3))
                        memset(output_literal+used+a,FIXED,i-a);
                }
            }
        }
        used+=n;start=end;
    }
    output[used]='\0';
    if(output_literal) output_literal[used]=0;
    return (int)used;
}
static const char *spelling(const shizc_session *s) {
    return s->spelling[0]?s->spelling:s->raw;
}
/* F6-F8 explicitly reinterpret temporary English as roman input. Preserve
 * already resolved ASCII output when the user has edited the visible text. */
static int kana_reading(const shizc_session *s,char *output,size_t capacity) {
    const char *text=spelling(s);
    size_t length=strlen(text);
    unsigned char fixed[SHIZC_MAX_INPUT];
    for(size_t i=0;i<length;++i) fixed[i]=text==s->raw && s->literal[i]==FIXED;
    fixed[length]=0;
    /* Explicit kana conversion also folds direct half-width input and
     * combining dakuten. Enter in edit mode keeps those scalars intact. */
    char reading[SHIZC_MAX_OUTPUT];
    if(compose(text,fixed,length,reading,sizeof(reading),NULL,1)<0) return -1;
    return shizc_hiragana(reading,output,capacity);
}
static void clear_raw_tail(shizc_session *s,size_t length) {
    if(s->length>length) {
        erase(s->raw+length+1,s->length-length);
        erase(s->literal+length+1,s->length-length);
    }
}
static int refresh(shizc_session *s) {
    s->stable_input=s->stable_output=s->stable_chars=0;
    if(s->mode!=SZ_CONVERTED && s->candidates.count) clear_candidates(s);
    char reading[SHIZC_MAX_OUTPUT];
    size_t old=strlen(s->preedit);
    int n;
    if(s->mode==SZ_CONVERTED) {
        if(s->selected>=s->candidates.count) return failure(s,"Invalid candidate index");
        const char *text=s->candidates.items[s->selected].text;
        n=(int)strlen(text);
        memcpy(s->preedit,text,(size_t)n+1);
    } else if(s->mode==SZ_EDIT) {
        n=compose(s->raw,s->literal,s->length,s->preedit,sizeof(s->preedit),NULL,0);
    } else if(s->mode==SZ_FULL_ASCII || s->mode==SZ_ASCII) {
        n=shizc_latin(spelling(s),s->preedit,sizeof(s->preedit),s->mode==SZ_FULL_ASCII);
    } else {
        /* Explicit F6/F7/F8 conversion finalizes a pending n. */
        n=kana_reading(s,reading,sizeof(reading));
        if(n<0) return failure(s,"Input cannot be represented");
        if(s->mode==SZ_KATAKANA || s->mode==SZ_HALF_KATAKANA)
            n=shizc_katakana(reading,s->preedit,sizeof(s->preedit),s->mode==SZ_HALF_KATAKANA);
        else memcpy(s->preedit,reading,(size_t)n+1);
    }
    if(n<0) return failure(s,"Output limit reached");
    if(old>(size_t)n) erase(s->preedit+n+1,old-(size_t)n);
    if(s->mode==SZ_EDIT && s->cursor<s->length) {
        /* The suffix is materialized. Replaying a prefix alone can reopen
         * a chunk closed by the character following the caret. */
        size_t total=chars(s->preedit),right=chars(s->raw+s->cursor);
        if(right>total) return failure(s,"Invalid input cursor");
        s->preedit_cursor=total-right;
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
    if(!s->spelling[0] && strcmp(s->raw,raw))
        memcpy(s->spelling,s->raw,s->length+1);
    memcpy(s->raw,raw,n+1);memcpy(s->literal,literal,n+1);
    clear_raw_tail(s,n);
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
/* Snapshot once per conversion. Keep the dictionary winner and avoid
 * duplicates even when a user dictionary contains a formatted value. */
static void calendar_candidates(const char *reading,shizc_result *r) {
    int date=!strcmp(reading,"きょう") || !strcmp(reading,"今日");
    if(!date && strcmp(reading,"いま") && strcmp(reading,"今")) return;
    time_t now=time(NULL);
    struct tm t;
    if(now==(time_t)-1 || !localtime_r(&now,&t)) return;
    char values[3][64];
    if(date) {
        int y=t.tm_year+1900,m=t.tm_mon+1,d=t.tm_mday;
        snprintf(values[0],sizeof(values[0]),"%04d年%d月%d日",y,m,d);
        snprintf(values[1],sizeof(values[1]),"%04d/%02d/%02d",y,m,d);
        snprintf(values[2],sizeof(values[2]),"%04d-%02d-%02d",y,m,d);
    } else {
        snprintf(values[0],sizeof(values[0]),"%02d:%02d",t.tm_hour,t.tm_min);
        snprintf(values[1],sizeof(values[1]),"%d時%02d分",t.tm_hour,t.tm_min);
        snprintf(values[2],sizeof(values[2]),"%02d:%02d:%02d",t.tm_hour,t.tm_min,t.tm_sec);
    }
    size_t pos=1;
    for(size_t i=0;i<3;++i) {
        size_t end=0;
        while(end<r->count && strcmp(r->items[end].text,values[i])) ++end;
        if(end<pos) continue;
        if(end==r->count && r->count<SHIZC_MAX_CANDIDATES) ++r->count;
        if(end==SHIZC_MAX_CANDIDATES) {
            --end;
            /* The engine reserves a slot for the original reading. */
            if(!strcmp(r->items[end].text,reading)) --end;
        }
        memmove(r->items+pos+1,r->items+pos,(end-pos)*sizeof(r->items[0]));
        strcpy(r->items[pos].text,values[i]);
        r->items[pos++].cost=r->items[0].cost;
    }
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
    if(s->mode==SZ_EDIT || s->mode==SZ_ASCII || s->mode==SZ_FULL_ASCII) {
        if(compose(s->raw,s->literal,s->length,reading,sizeof(reading),NULL,1)<0)
            return failure(s,"Input limit reached");
    } else if(kana_reading(s,reading,sizeof(reading))<0) {
        return failure(s,"Input limit reached");
    }
    if(shizc_convert(engine,reading,&s->candidates,s->error,sizeof(s->error))<0) {
        /* Engine error text must not contain input data; clear candidates. */
        clear_candidates(s);
        return failure(s,"Conversion failed; input was preserved");
    }
    if(!s->candidates.count) {
        clear_candidates(s);return failure(s,"No conversion candidates");
    }
    calendar_candidates(reading,&s->candidates);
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
            s->temporary_ascii=previous_literal==TEMPORARY;
    }
}
/* Stage a replacement and render before changing the session. Even a deletion
 * may expand UTF-8 when newly adjacent keys close an unfinished roman chunk. */
static int replace(shizc_session *s,size_t from,size_t to,const char *text,
                   size_t bytes,unsigned temporary_ascii) {
    char trial[SHIZC_MAX_INPUT],rendered[SHIZC_MAX_INPUT];
    unsigned char literal[SHIZC_MAX_INPUT];
    size_t length=s->length-(to-from)+bytes,cursor=from+bytes;
    if(!length) {clear_preedit(s);return 1;}
    if(length>=sizeof(trial)) return failure(s,"Input limit reached");
    int append=from==s->length;
    size_t start=append?s->stable_input:0;
    size_t prefix=append?s->stable_output:0;
    memcpy(trial+start,s->raw+start,from-start);
    memcpy(literal+start,s->literal+start,from-start);
    memcpy(trial+from,text,bytes);
    memset(literal+from,(int)temporary_ascii,bytes);
    memcpy(trial+cursor,s->raw+to,s->length-to+1);
    memcpy(literal+cursor,s->literal+to,s->length-to+1);
    int n=compose(trial+start,literal+start,length-start,rendered,
                  sizeof(rendered)-prefix,NULL,0);
    if(n<0) return failure(s,"Input limit reached");
    size_t caret=(append?s->stable_chars:0)+chars(rendered);
    int remap=0;
    if(cursor<length) {
        char left[SHIZC_MAX_OUTPUT];
        if(compose(trial,literal,cursor,left,sizeof(left),NULL,0)<0)
            return failure(s,"Invalid input cursor");
        size_t before=chars(left);
        /* Navigation and deletion materialize the suffix as visible text.
         * Inserting n before n (or z before h) can consume its first key.
         * Advance past consumed keys so the next insert cannot split the
         * completed rule. Keep the original keystrokes for F9/F10. */
        size_t after=caret>before?caret-before:0;
        for(size_t right=chars(trial+cursor);right>after;--right)
            cursor=next(trial,length,cursor);
        if(before<caret) caret=before;
        /* A contraction can occur entirely on the right. Deleting x in
         * xwwA closes ww as っ before literal A. Do not leave the raw
         * cursor between the two w's when it should precede the kana. */
        if(cursor>from+bytes && cursor<length) {
            if(compose(trial,literal,cursor,left,sizeof(left),NULL,0)<0)
                return failure(s,"Invalid input cursor");
            remap=chars(left)!=caret;
        }
    }
    if(s->spelling[0]) erase(s->spelling,sizeof(s->spelling));
    memcpy(s->raw+from,trial+from,length-from+1);
    memcpy(s->literal+from,literal+from,length-from+1);
    clear_raw_tail(s,length);
    s->length=length;s->cursor=cursor;
    size_t old=strlen(s->preedit+prefix);
    memcpy(s->preedit+prefix,rendered,(size_t)n+1);
    if(old>(size_t)n) erase(s->preedit+prefix+n+1,old-(size_t)n);
    s->preedit_cursor=caret;
    /* All trie prefixes are ASCII and are emitted verbatim while pending.
     * A final non-ASCII byte or literal therefore closes every roman chunk.
     * Reuse that prefix on append only. An edit or refresh invalidates it. */
    if(!append) s->stable_input=s->stable_output=s->stable_chars=0;
    else if(temporary_ascii || (n && (unsigned char)rendered[n-1]>=0x80)) {
        s->stable_input=length;s->stable_output=prefix+(size_t)n;
        s->stable_chars=caret;
    }
    if(remap && materialize(s)<0) return -1;
    return 1;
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
    if(key==SZ_KEY_SPACE && !s->length) {
        strcpy(s->commit,(modifiers&SZ_MOD_SHIFT)?" ":"　");
        return 1;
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
        /* Backspace inherits the mode at the left of the removed character.
         * Deleting the first kana after a Shift tap must not revive ASCII. */
        int stay_ascii=from && s->literal[from-1]==TEMPORARY && s->literal[from]==TEMPORARY;
        if(replace(s,from,to,"",0,0)<0) return -1;
        if(key==SZ_KEY_DELETE) input_mode_at_cursor(s);
        else {s->temporary_ascii=stay_ascii;s->shifted_sequence_count=0;}
        return 1;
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
    if(replace(s,s->cursor,s->cursor,encoded,bytes,temporary_ascii)<0) return -1;
    s->temporary_ascii=temporary_ascii;s->shifted_sequence_count=sequence;
    return 1;
}
