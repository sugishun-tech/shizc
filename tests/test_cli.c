#define _POSIX_C_SOURCE 200809L
#include "shizc.h"
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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
    char *empty[]={program,NULL};CHECK(invoke(empty,NULL,0,0)==2);
    const char *bad_limits[]={"0","33","-1","nonsense","9999999999999999999999"};
    for(size_t i=0;i<sizeof bad_limits/sizeof bad_limits[0];i++) {
        char *args[]={program,"--limit",(char *)bad_limits[i],"あ",NULL};
        CHECK(invoke(args,NULL,0,0)==2);
    }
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
    printf("cli: %u checks passed\n",checks);return 0;
}
