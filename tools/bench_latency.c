/* SPDX-License-Identifier: BSD-3-Clause
 * Synthetic tail latency. The same source builds against shizc 0.1.3.
 * Durations include the monotonic clock reads, excluding rendering and IPC. */
#define _POSIX_C_SOURCE 200809L
#include "session.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>

enum { KEYS=336, LINES=100, SHORT=2000, LONG=200, PAGES=10000 };
static uint64_t samples[KEYS*LINES];
static uint64_t now(void) {
    struct timespec t;
    if(clock_gettime(CLOCK_MONOTONIC,&t)) abort();
    return (uint64_t)t.tv_sec*1000000000u+t.tv_nsec;
}
static int cmp(const void *a,const void *b) {
    uint64_t x=*(const uint64_t*)a,y=*(const uint64_t*)b;
    return (x>y)-(x<y);
}
static void report(const char *name,size_t count,size_t check) {
    qsort(samples,count,sizeof(*samples),cmp);
    printf("%s n=%zu p50_ns=%" PRIu64 " p95_ns=%" PRIu64 " p99_ns=%" PRIu64
           " max_ns=%" PRIu64 " checksum=%zu\n",name,count,samples[count/2],
           samples[(count-1)*95/100],samples[(count-1)*99/100],samples[count-1],check);
}
static void lookup(shizc_engine *e,shizc_result *r,const char *text,size_t count,const char *name) {
    char error[256];
    size_t check=0;
    for(size_t i=0;i<count+1;++i) {
        uint64_t t=now();
        if(shizc_convert(e,text,r,error,sizeof(error)) || !r->count) {
            fprintf(stderr,"%s failed at %zu: %s\n",name,i,error);exit(1);
        }
        if(!i) continue; /* warm up allocations */
        samples[i-1]=now()-t;
        check+=r->count+strlen(r->items[0].text);
    }
    report(name,count,check);
}
int main(int argc,char **argv) {
    if(argc!=2) {fputs("Usage: bench_latency DICTIONARY\n",stderr);return 2;}
    char error[256];
    if(shizc_sandbox_enter(1,error,sizeof(error))) {fprintf(stderr,"%s\n",error);return 1;}
    shizc_engine *e=shizc_engine_open(argv[1],NULL,error,sizeof(error));
    if(!e) {fprintf(stderr,"%s\n",error);return 1;}
    shizc_session *s=calloc(1,sizeof(*s));
    if(!s) return 1;
    size_t check=0;
    const char *input="nihongo";
    for(size_t i=0;i<LINES;++i) {
        shizc_session_reset(s);
        for(size_t j=0;j<KEYS;++j) {
            uint64_t t=now();
            if(shizc_session_key(s,e,SZ_KEY_TEXT,(unsigned char)input[j%7],0)!=1) return 1;
            samples[i*KEYS+j]=now()-t;
            check+=s->preedit_cursor;
        }
    }
    report("append",KEYS*LINES,check);
    shizc_session_reset(s);
    for(const char *p=input;*p;++p)
        if(shizc_session_key(s,e,SZ_KEY_TEXT,(unsigned char)*p,0)!=1) return 1;
    if(shizc_session_key(s,e,SZ_KEY_SPACE,0,0)!=1 || s->candidates.count<=SHIZC_PAGE_SIZE)
        return 1;
    check=0;
    for(size_t i=0;i<PAGES;++i) {
        uint64_t t=now();
        if(shizc_session_page(s,1)!=1) return 1;
        samples[i]=now()-t;
        check+=s->selected+s->preedit_cursor;
    }
    report("page",PAGES,check);
    shizc_session_reset(s);
    lookup(e,&s->candidates,"にほんご",SHORT,"repeated");
    char long_reading[SHIZC_MAX_INPUT]={0};
    for(size_t i=0;i<24;++i) strcat(long_reading,"にほんご");
    lookup(e,&s->candidates,long_reading,LONG,"long");
    struct rusage usage;
    if(getrusage(RUSAGE_SELF,&usage)) return 1;
    printf("peak_rss_kib=%ld session_bytes=%zu\n",usage.ru_maxrss,sizeof(*s));
    shizc_session_reset(s);free(s);shizc_engine_close(e);
    return 0;
}
