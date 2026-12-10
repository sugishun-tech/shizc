/* SPDX-License-Identifier: BSD-3-Clause
 * Input-only benchmark. Excludes dictionary lookup, IBus IPC and rendering.
 * The same source can be compiled against 0.1.2 to compare identical work.
 */
#define _POSIX_C_SOURCE 200809L
#include "session.h"
#include "shizc_input.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static volatile size_t checksum;
static double now(void) {
    struct timespec t;
    if(clock_gettime(CLOCK_MONOTONIC,&t)) abort();
    return t.tv_sec+t.tv_nsec*1e-9;
}
int main(void) {
    char raw[513],output[SHIZC_MAX_OUTPUT];
    memset(raw,'a',512);raw[512]='\0';
    double begin=now();
    for(unsigned i=0;i<10000;++i) {
        int n=shizc_latin(raw,output,sizeof(output),1);
        if(n<0) return 1;
        checksum+=(size_t)n;
    }
    printf("full_width_ascii_512_bytes_us=%.3f\n",(now()-begin)*100.0);
    begin=now();
    for(unsigned i=0;i<10000;++i) {
        int n=shizc_romaji(raw,output,sizeof(output),1);
        if(n<0) return 1;
        checksum+=(size_t)n;
    }
    printf("romaji_512_bytes_us=%.3f\n",(now()-begin)*100.0);
    const char *kana="にほんごのにゅうりょくです。これはてきとうなぶんしょうです。"
        "かんじへんかんはおこなわず、にゅうりょくしょりだけのそくどをそくていします。";
    begin=now();
    for(unsigned i=0;i<10000;++i) {
        int n=shizc_latin(kana,output,sizeof(output),0);
        if(n<0) return 1;
        checksum+=(size_t)n;
    }
    printf("kana_to_latin_us=%.3f\n",(now()-begin)*100.0);
    shizc_session *s=calloc(1,sizeof(*s));
    if(!s) return 1;
    const char *line="nihongononyuuryokudesu.korehatekitounabunshoudesu."
        "kanjihenkanhaokonavazu,nyuuryokushoridakenosokudowosokuteishimasu.";
    double elapsed=0;size_t events=0;
    for(unsigned i=0;i<2000;++i) {
        shizc_session_reset(s);begin=now();
        for(const char *p=line;*p;++p) {
            if(shizc_session_key(s,NULL,SZ_KEY_TEXT,(unsigned char)*p,0)!=1) {
                free(s);return 1;
            }
            ++events;
        }
        elapsed+=now()-begin;checksum+=strlen(s->preedit);
    }
    printf("typing_us_per_key=%.3f events=%zu checksum=%zu\n",elapsed*1e6/events,events,checksum);
    begin=now();
    for(unsigned i=0;i<10000;++i) shizc_session_reset(s);
    printf("session_reset_us=%.3f\n",(now()-begin)*100.0);
    begin=now();
    for(unsigned i=0;i<10000;++i) {
        for(const unsigned char *p=(const unsigned char*)"nihongo";*p;++p)
            if(shizc_session_key(s,NULL,SZ_KEY_TEXT,*p,0)!=1) {free(s);return 1;}
        if(shizc_session_key(s,NULL,SZ_KEY_ENTER,0,0)!=1 ||
           strcmp(s->commit,"にほんご")) {free(s);return 1;}
        checksum+=strlen(s->commit);
    }
    printf("type_nihongo_and_commit_us=%.3f checksum=%zu\n",(now()-begin)*100.0,checksum);
    shizc_session_reset(s);free(s);return 0;
}
