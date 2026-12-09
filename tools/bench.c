#define _POSIX_C_SOURCE 200809L
#include "shizc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <inttypes.h>
static double now(void) { struct timespec t; if (clock_gettime(CLOCK_MONOTONIC,&t)) abort(); return t.tv_sec*1e3+t.tv_nsec/1e6; }
static int cmp(const void *a,const void *b) { double x=*(const double*)a,y=*(const double*)b; return (x>y)-(x<y); }
int main(int argc,char **argv) {
    static const char *cases[]={"にほんご","きょうはいいてんきです","わたしはぷろぐらまーです","とうきょうとっきょきょかきょく","あしたかいぎがあります","へんかんそくどをけんしょうする","でんしけいさんき","すもももももももものうち","ありがとう","おつかれさまでした","きかいがくしゅうとじんこうちのう","このぷろぐらむはつうしんしません"};
    if(argc<2 || argc>3) { fputs("Usage: bench DICTIONARY [ITERATIONS]\n",stderr); return 2; }
    unsigned long rounds=100;
    if(argc==3) { char *e; rounds=strtoul(argv[2],&e,10); if(!*argv[2] || *e || !rounds || rounds>100000) return 2; }
    char error[256];
    if(shizc_sandbox_enter(1,error,sizeof error)) { fprintf(stderr,"%s\n",error); return 1; }
    double t=now();
    shizc_engine *engine=shizc_engine_open(argv[1],NULL,error,sizeof error);
    double startup=now()-t;
    if(!engine) { fprintf(stderr,"%s\n",error); return 1; }
    shizc_result *result=calloc(1,sizeof *result);
    const size_t nc=sizeof cases/sizeof cases[0],total=nc*rounds;
    double *samples=calloc(total,sizeof *samples);
    if(!result || !samples) return 1;
    uint64_t check=0;
    for(size_t i=0;i<nc;i++) {
        if(shizc_convert(engine,cases[i],result,error,sizeof error)) { fprintf(stderr,"%s\n",error); return 1; }
        printf("%s\t%s\n",cases[i],result->count?result->items[0].text:"");
    }
    for(size_t i=0;i<total;i++) {
        t=now();
        if(shizc_convert(engine,cases[i%nc],result,error,sizeof error)) { fprintf(stderr,"%s\n",error); return 1; }
        samples[i]=now()-t;
        check+=result->count+(result->count?strlen(result->items[0].text):0);
    }
    qsort(samples,total,sizeof *samples,cmp);
    double sum=0; for(size_t i=0;i<total;i++) sum+=samples[i];
    printf("samples=%zu startup_ms=%.3f mean_ms=%.6f p50_ms=%.6f p95_ms=%.6f p99_ms=%.6f max_ms=%.6f checksum=%" PRIu64 "\n",total,startup,sum/total,samples[total/2],samples[(total-1)*95/100],samples[(total-1)*99/100],samples[total-1],check);
    free(samples); free(result); shizc_engine_close(engine); return 0;
}
