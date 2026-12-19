/* SPDX-License-Identifier: BSD-3-Clause
 * Exercise IBus filename selection and bounded address/PID discovery under seccomp.
 * This regression fails with the 0.1.0 sandbox (kill(pid, 0) was denied).
 */
#define _POSIX_C_SOURCE 200809L
#include "shizc.h"
#include "shizc_startup.h"
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wvariadic-macros"
#pragma GCC diagnostic ignored "-Wstrict-prototypes"
#endif
#include <ibus.h>
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define CHECK(x) do {if(!(x)){fprintf(stderr,"address check line %d: %s\n",__LINE__,#x);exit(1);}}while(0)
static unsigned checks;
static void discovery(const char *file,const char *environment,gboolean success,int code) {
    pid_t child=fork();CHECK(child>=0);
    if(!child) {
        /* Arm before seccomp, so a blocking FIFO regression fails, not hangs. */
        alarm(3);
        CHECK(setenv("IBUS_ADDRESS_FILE",file,1)==0);
        if(environment) CHECK(setenv("IBUS_ADDRESS",environment,1)==0);
        else CHECK(unsetenv("IBUS_ADDRESS")==0);
        /* This is deliberately unrelated. shizc only connects to IBUS_ADDRESS. */
        CHECK(setenv("DBUS_SESSION_BUS_ADDRESS","tcp:host=example.invalid,port=1",1)==0);
        char sandbox_error[256];
        CHECK(shizc_sandbox_enter(0,sandbox_error,sizeof sandbox_error)==0);
        ibus_init();GError *error=NULL;
        gchar *address=shizc_ibus_resolve_address(&error);
        if(success) {
            if(error) fprintf(stderr,"unexpected address failure: %s\n",error->message);
            CHECK(address && !error);CHECK(shizc_ibus_address_is_local(address));g_free(address);
        } else {
            if(address || !error || error->code!=code)
                fprintf(stderr,"unexpected discovery result: %s / %s\n",address?address:"none",error?error->message:"none");
            CHECK(!address && error && error->domain==G_IO_ERROR && error->code==code);g_clear_error(&error);
        }
        _exit(0);
    }
    int status;CHECK(waitpid(child,&status,0)==child);CHECK(WIFEXITED(status) && WEXITSTATUS(status)==0);++checks;
}
static void write_address(const char *file,long pid) {
    FILE *f=fopen(file,"w");CHECK(f);
    CHECK(fprintf(f,"# IBus address fixture\nIBUS_ADDRESS=unix:path=/tmp/shizc-address-test\nIBUS_DAEMON_PID=%ld\n",pid)>0);
    CHECK(fclose(f)==0);
}
static void write_bytes(const char *file,const void *text,size_t size) {
    FILE *f=fopen(file,"wb");CHECK(f);
    CHECK(fwrite(text,1,size,f)==size);CHECK(fclose(f)==0);
}
int main(void) {
    const char *good[]={"unix:path=/tmp/ibus-x","unix:abstract=ibus-x","unix:path=%2Ftmp%2Fbus",
        "unix:path=/tmp/name%3bwith-semicolon,guid=0123456789abcdef0123456789abcdef"};
    const char *bad[]={NULL,"","tcp:host=localhost,port=1","autolaunch:",
        "unix:","unix:path=","unix:notpath=/tmp/ibus", "unix:abstract=",
        "unix:path=/a;unix:path=/b", "unix:path=/a;tcp:host=localhost,port=1",
        "unix:path=/a,abstract=b", "unix:path=/a,path=/b","unix:path=/tmp/%zz",
        "unix:path=relative", "unix:path=/a,%70ath=/b", "unix:abstract=x,abstract=",
        "unix:path=/x,guid=1","unix:path=/x,guid=0123456789abcdef0123456789abcdef,guid=0123456789abcdef0123456789abcdef"};
    for(size_t i=0;i<sizeof good/sizeof good[0];++i){CHECK(shizc_ibus_address_is_local(good[i]));++checks;}
    for(size_t i=0;i<sizeof bad/sizeof bad[0];++i){CHECK(!shizc_ibus_address_is_local(bad[i]));++checks;}
    /* Linux sockaddr_un has 108 bytes including the NUL terminator
     * (or the initial abstract byte). Measure the decoded endpoint. */
    char endpoint[256];
    for(unsigned i=0;i<2;++i) {
        int n=snprintf(endpoint,sizeof endpoint,"unix:%s%0106u",i?"path=%2F":"abstract=x",0u);
        CHECK(n>0 && (size_t)n+2<sizeof endpoint);
        CHECK(shizc_ibus_address_is_local(endpoint));++checks;
        endpoint[n]='x';endpoint[n+1]=0;
        CHECK(!shizc_ibus_address_is_local(endpoint));++checks;
    }
    char file[]="/tmp/shizc-ibus-address-XXXXXX";int fd=mkstemp(file);CHECK(fd>=0);CHECK(close(fd)==0);
    write_address(file,(long)getpid());
    discovery(file,NULL,TRUE,0);
    discovery(file,"unix:path=/tmp/ibus-env",TRUE,0);
    discovery(file,"tcp:host=localhost,port=1",FALSE,G_IO_ERROR_INVALID_ARGUMENT);
    discovery(file,"",FALSE,G_IO_ERROR_NOT_FOUND);
    char text[512];
    int n=snprintf(text,sizeof text,"# comment\r\n\r\nIBUS_ADDRESS=unix:path=/tmp/a\r\n\r\nIBUS_DAEMON_PID=%ld",(long)getpid());
    CHECK(n>0 && (size_t)n<sizeof text);write_bytes(file,text,(size_t)n);
    discovery(file,NULL,TRUE,0);
    const char *invalid[]={
        "IBUS_ADDRESS=unix:path=/tmp/a\n",
        "IBUS_ADDRESS=unix:path=/tmp/a\nIBUS_DAEMON_PID=0\n",
        "IBUS_ADDRESS=unix:path=/tmp/a\nIBUS_DAEMON_PID=-2\n",
        "IBUS_ADDRESS=unix:path=/tmp/a\nIBUS_DAEMON_PID=999999999999999999999\n",
        "IBUS_ADDRESS=unix:path=/tmp/a\nIBUS_DAEMON_PID=1x\n",
        "IBUS_ADDRESS=unix:path=/tmp/a\nIBUS_DAEMON_PID=1\nIBUS_DAEMON_PID=1\n",
        "IBUS_ADDRESS=unix:path=/tmp/a\nIBUS_ADDRESS=unix:path=/tmp/b\nIBUS_DAEMON_PID=1\n"
    };
    for(size_t i=0;i<sizeof invalid/sizeof invalid[0];++i) {
        write_bytes(file,invalid[i],strlen(invalid[i]));
        discovery(file,NULL,FALSE,G_IO_ERROR_INVALID_DATA);
    }
    const char binary[]="IBUS_ADDRESS=unix:path=/tmp/a\0hidden\nIBUS_DAEMON_PID=1\n";
    write_bytes(file,binary,sizeof binary-1);
    discovery(file,NULL,FALSE,G_IO_ERROR_INVALID_DATA);
    char oversized[16385];memset(oversized,'#',sizeof oversized);write_bytes(file,oversized,sizeof oversized);
    discovery(file,NULL,FALSE,G_IO_ERROR_INVALID_DATA);
    oversized[sizeof oversized-1]='\0';memcpy(oversized,"unix:path=/tmp/",15);
    CHECK(!shizc_ibus_address_is_local(oversized));++checks;
    discovery(file,oversized,FALSE,G_IO_ERROR_INVALID_ARGUMENT);
    write_address(file,2147483647L);
    discovery(file,NULL,FALSE,G_IO_ERROR_NOT_FOUND);
    CHECK(unlink(file)==0);
    CHECK(mkfifo(file,0600)==0);
    discovery(file,NULL,FALSE,G_IO_ERROR_INVALID_DATA);
    /* A valid environment address still wins without opening the FIFO. */
    discovery(file,"unix:path=/tmp/ibus-env",TRUE,0);
    CHECK(unlink(file)==0);
    discovery("/dev/null",NULL,FALSE,G_IO_ERROR_INVALID_DATA);
    discovery(file,NULL,FALSE,G_IO_ERROR_NOT_FOUND);
    printf("IBus address: %u cases passed (bounded discovery, FIFO rejection and PID checks under seccomp)\n",checks);
    return 0;
}
