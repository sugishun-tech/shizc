#define _POSIX_C_SOURCE 200809L
#include "shizc.h"
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
static unsigned checks;
#define CHECK(x) do {checks++;if(!(x)){fprintf(stderr,"CLI check failed at %d: %s\n",__LINE__,#x);exit(1);}} while(0)
static int invoke(char *const argv[],char *output,size_t cap,int fail_output) {
    char path[]="/tmp/shizc-cli-XXXXXX";
    int fd=fail_output?open("/dev/full",O_WRONLY):mkstemp(path);
    CHECK(fd>=0);
    if(!fail_output) CHECK(unlink(path)==0);
    pid_t p=fork();CHECK(p>=0);
    if(!p) {
        alarm(10);
        int err=open("/dev/null",O_WRONLY);
        if(err<0 || dup2(fd,STDOUT_FILENO)<0 || dup2(err,STDERR_FILENO)<0) _exit(125);
        close(fd);close(err);
        execv(argv[0],argv);_exit(126);
    }
    int status;CHECK(waitpid(p,&status,0)==p);
    if(output && cap) {
        CHECK(!fail_output);CHECK(lseek(fd,0,SEEK_SET)==0);
        ssize_t n=read(fd,output,cap-1);CHECK(n>=0);output[n]=0;
    }
    CHECK(close(fd)==0);CHECK(WIFEXITED(status));return WEXITSTATUS(status);
}
int main(int argc,char **argv) {
    if(argc!=3) {fputs("Usage: test_cli SHIZC DICTIONARY\n",stderr);return 2;}
    char *program=argv[1],*dictionary=argv[2],output[65536];
    /* Avoid reading the testing user's optional private dictionary. */
    CHECK(setenv("XDG_CONFIG_HOME","/nonexistent-shizc-test-config",1)==0);
    char *version[]={program,"--version",NULL};
    CHECK(invoke(version,output,sizeof output,0)==0);CHECK(!strcmp(output,"shizc " SHIZC_VERSION "\n"));
    char *help[]={program,"--help",NULL};
    CHECK(invoke(help,output,sizeof output,0)==0 && strstr(output,"Usage: shizc"));
    CHECK(invoke(help,NULL,0,1)==1);
    CHECK(invoke(version,NULL,0,1)==1);
    char *empty[]={program,NULL};CHECK(invoke(empty,NULL,0,0)==2);
    const char *bad_limits[]={"0","33","-1","+1"," 1","-18446744073709551615","nonsense","9999999999999999999999"};
    for(size_t i=0;i<sizeof bad_limits/sizeof bad_limits[0];i++) {
        char *args[]={program,"--limit",(char *)bad_limits[i],"あ",NULL};
        CHECK(invoke(args,NULL,0,0)==2);
    }
    char *roman_only[]={program,"--dictionary",dictionary,"--romaji","nihongo",NULL};
    CHECK(invoke(roman_only,output,sizeof output,0)==0);
    CHECK(strstr(output,"日本語\n")==output);
    size_t lines=0;
    for(const char *p=output;*p;++p) lines+=*p=='\n';
    CHECK(lines==10);
    char *json_only[]={program,"--dictionary",dictionary,"--json","にほんご",NULL};
    CHECK(invoke(json_only,output,sizeof output,0)==0);
    CHECK(strstr(output,"[{\"text\":\"日本語\",\"cost\":")==output);
    CHECK(strlen(output)>2 && !strcmp(output+strlen(output)-2,"]\n"));
    char *plain[]={program,"--dictionary",dictionary,"--romaji","--limit","1","nihongo",NULL};
    CHECK(invoke(plain,output,sizeof output,0)==0);CHECK(!strcmp(output,"日本語\n"));
    CHECK(invoke(plain,NULL,0,1)==1); /* /dev/full must not falsely succeed. */
    char *invalid[]={program,"--dictionary",dictionary,"\xed\xa0\x80",NULL};
    CHECK(invoke(invalid,NULL,0,0)==1);
    char *missing[]={program,"--dictionary","/nonexistent-shizc-data","あ",NULL};
    CHECK(invoke(missing,NULL,0,0)==1);
    char *json[]={program,"--dictionary",dictionary,"--json","--limit","32","a\"b\\c",NULL};
    CHECK(invoke(json,output,sizeof output,0)==0);
    CHECK(output[0]=='[');CHECK(strstr(output,"a\\\"b\\\\c")!=NULL);
    CHECK(strstr(output,"\"cost\":")!=NULL);
    char *dash[]={program,"--dictionary",dictionary,"--limit","1","--","--hello",NULL};
    CHECK(invoke(dash,output,sizeof output,0)==0);CHECK(strlen(output)>0);
    char dir[]="/tmp/shizc-cli-xdg-XXXXXX",sub[128],path[160];
    CHECK(mkdtemp(dir)!=NULL);
    snprintf(sub,sizeof sub,"%s/shizc",dir);CHECK(!mkdir(sub,0700));
    snprintf(path,sizeof path,"%s/dictionary.tsv",sub);
    FILE *f=fopen(path,"w");CHECK(f!=NULL);
    CHECK(fputs("した\t↓\nした\t矢印\nした\t↓\nした\t下向き\n",f)>=0);
    CHECK(!fclose(f));CHECK(!setenv("XDG_CONFIG_HOME",dir,1));
    char *registered[]={program,"--dictionary",dictionary,"--limit","3","した",NULL};
    CHECK(invoke(registered,output,sizeof output,0)==0);
    CHECK(!strcmp(output,"↓\n矢印\n下向き\n"));
    char *substring[]={program,"--dictionary",dictionary,"--limit","32","けした",NULL};
    CHECK(invoke(substring,output,sizeof output,0)==0);CHECK(!strstr(output,"↓"));
    CHECK(!unlink(path));CHECK(!rmdir(sub));CHECK(!rmdir(dir));
    printf("cli: %u checks passed\n",checks);return 0;
}
