#define _POSIX_C_SOURCE 200809L
#include "shizc.h"
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void usage(FILE *out) {
    fputs("Usage: shizc [--romaji] [--json] [--limit N]\n"
          "             [--dictionary FILE] [--user-dictionary FILE] READING\n"
          "       shizc --help | --version\n", out);
}
static void json_string(const char *s) {
    putchar('"');
    for (const unsigned char *p=(const unsigned char *)s; *p; ++p) {
        switch (*p) {
        case '"': fputs("\\\"",stdout); break;
        case '\\': fputs("\\\\",stdout); break;
        case '\n': fputs("\\n",stdout); break;
        case '\r': fputs("\\r",stdout); break;
        case '\t': fputs("\\t",stdout); break;
        default:
            if (*p<0x20) printf("\\u%04x",(unsigned)*p);
            else putchar(*p);
        }
    }
    putchar('"');
}
int main(int argc, char **argv) {
    const char *dictionary=SHIZC_DATA_DIR "/shizc.dat", *user=NULL, *reading=NULL;
    int romaji=0, json=0, endopts=0;
    size_t limit=10;
    for (int i=1;i<argc;i++) {
        if (!endopts && !strcmp(argv[i],"--")) { endopts=1; continue; }
        if (!endopts && !strcmp(argv[i],"--help")) { usage(stdout); return fflush(stdout)==EOF || ferror(stdout); }
        if (!endopts && !strcmp(argv[i],"--version")) { puts("shizc " SHIZC_VERSION); return fflush(stdout)==EOF || ferror(stdout); }
        if (!endopts && !strcmp(argv[i],"--romaji")) { romaji=1; continue; }
        if (!endopts && !strcmp(argv[i],"--json")) { json=1; continue; }
        if (!endopts && (!strcmp(argv[i],"--dictionary") || !strcmp(argv[i],"--user-dictionary") || !strcmp(argv[i],"--limit"))) {
            const char *opt=argv[i];
            if (++i==argc) { fprintf(stderr,"shizc: %s needs a value\n",opt); return 2; }
            if (!strcmp(opt,"--dictionary")) dictionary=argv[i];
            else if (!strcmp(opt,"--user-dictionary")) user=argv[i];
            else {
                char *end; errno=0; unsigned long n=strtoul(argv[i],&end,10);
                if (errno || argv[i][0]<'0' || argv[i][0]>'9' || *end || n<1 || n>SHIZC_MAX_CANDIDATES) {
                    fputs("shizc: --limit must be 1..32\n",stderr); return 2;
                }
                limit=(size_t)n;
            }
            continue;
        }
        if ((!endopts && argv[i][0]=='-') || reading) { usage(stderr); return 2; }
        reading=argv[i];
    }
    if (!reading) { usage(stderr); return 2; }
    char error[256]={0}, kana[SHIZC_MAX_INPUT], user_path[4096];
    if (shizc_sandbox_enter(1,error,sizeof error)) { fprintf(stderr,"shizc: %s\n",error); return 1; }
    if (romaji) {
        if (shizc_romaji(reading,kana,sizeof kana,1)<0) {
            fputs("shizc: invalid UTF-8 or input too long\n",stderr); return 1;
        }
        reading=kana;
    }
    if (!user) {
        const char *base=getenv("XDG_CONFIG_HOME");
        const char *home=getenv("HOME");
        int n=-1;
        if (base && base[0]=='/') n=snprintf(user_path,sizeof user_path,"%s/shizc/dictionary.tsv",base);
        else if (home && home[0]=='/') n=snprintf(user_path,sizeof user_path,"%s/.config/shizc/dictionary.tsv",home);
        if (n>0 && (size_t)n<sizeof user_path && access(user_path,F_OK)==0) user=user_path;
    }
    shizc_engine *engine=shizc_engine_open(dictionary,user,error,sizeof error);
    if (!engine) { fprintf(stderr,"shizc: %s\n",error); return 1; }
    shizc_result *result=calloc(1,sizeof *result);
    if (!result) { shizc_engine_close(engine); fputs("shizc: out of memory\n",stderr); return 1; }
    int rc=shizc_convert(engine,reading,result,error,sizeof error);
    if (rc) fprintf(stderr,"shizc: %s\n",error);
    else {
        if (json) fputs("[",stdout);
        for (size_t i=0;i<result->count && i<limit;i++) {
            if (json) {
                if (i) fputs(",",stdout);
                fputs("{\"text\":",stdout); json_string(result->items[i].text);
                printf(",\"cost\":%" PRId64 "}",result->items[i].cost);
            } else puts(result->items[i].text);
        }
        if (json) fputs("]\n",stdout);
        if (fflush(stdout)==EOF || ferror(stdout)) rc=-1;
    }
    free(result); shizc_engine_close(engine);
    return rc ? 1 : 0;
}
