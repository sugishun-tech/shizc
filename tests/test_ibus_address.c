/* SPDX-License-Identifier: BSD-3-Clause
 * Exercise the actual libibus address-file/PID-discovery path under seccomp.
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
#include <sys/wait.h>
#include <unistd.h>

#define CHECK(x) do {if(!(x)){fprintf(stderr,"address check line %d: %s\n",__LINE__,#x);exit(1);}}while(0)
static unsigned checks;
static void discovery(const char *file,const char *environment,gboolean success,int code) {
    pid_t child=fork();CHECK(child>=0);
    if(!child) {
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
        } else {CHECK(!address && error && error->code==code);g_clear_error(&error);}
        _exit(0);
    }
    int status;CHECK(waitpid(child,&status,0)==child);CHECK(WIFEXITED(status) && WEXITSTATUS(status)==0);++checks;
}
static void write_address(const char *file,long pid) {
    FILE *f=fopen(file,"w");CHECK(f);
    CHECK(fprintf(f,"# IBus address fixture\nIBUS_ADDRESS=unix:path=/tmp/shizc-address-test\nIBUS_DAEMON_PID=%ld\n",pid)>0);
    CHECK(fclose(f)==0);
}
int main(void) {
    const char *good[]={"unix:path=/tmp/ibus-x","unix:abstract=ibus-x",
        "unix:path=/tmp/name%3bwith-semicolon,guid=0123456789abcdef0123456789abcdef"};
    const char *bad[]={NULL,"","tcp:host=localhost,port=1","autolaunch:",
        "unix:","unix:path=","unix:notpath=/tmp/ibus", "unix:abstract=",
        "unix:path=/a;unix:path=/b", "unix:path=/a;tcp:host=localhost,port=1",
        "unix:path=/a,abstract=b", "unix:path=/a,path=/b","unix:path=/tmp/%zz"};
    for(size_t i=0;i<sizeof good/sizeof good[0];++i){CHECK(shizc_ibus_address_is_local(good[i]));++checks;}
    for(size_t i=0;i<sizeof bad/sizeof bad[0];++i){CHECK(!shizc_ibus_address_is_local(bad[i]));++checks;}
    char file[]="/tmp/shizc-ibus-address-XXXXXX";int fd=mkstemp(file);CHECK(fd>=0);CHECK(close(fd)==0);
    write_address(file,(long)getpid());
    discovery(file,NULL,TRUE,0);
    discovery(file,"unix:path=/tmp/ibus-env",TRUE,0);
    discovery(file,"tcp:host=localhost,port=1",FALSE,G_IO_ERROR_INVALID_ARGUMENT);
    write_address(file,2147483647L);
    discovery(file,NULL,FALSE,G_IO_ERROR_NOT_FOUND);
    CHECK(unlink(file)==0);
    discovery(file,NULL,FALSE,G_IO_ERROR_NOT_FOUND);
    printf("IBus address: %u cases passed (real libibus PID discovery under seccomp)\n",checks);
    return 0;
}
