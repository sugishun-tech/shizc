/* SPDX-License-Identifier: BSD-3-Clause */
#define _GNU_SOURCE
#include "shizc.h"
#include <errno.h>
#include <fcntl.h>
#include <linux/io_uring.h>
#include <linux/sched.h>
#include <limits.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/ptrace.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#define CHECK(c) do { if (!(c)) { dprintf(2,"line %d: %s (errno=%d)\n",__LINE__,#c,errno); return 1; } } while (0)
static int host_unix_socket = 1;
static int enter(int strict)
{
    char error[256];
    if (shizc_sandbox_enter(strict,error,sizeof(error)) != 0) {
        dprintf(2,"sandbox: %s\n",error);
        return -1;
    }
    return 0;
}
static int networks(void)
{
    CHECK(enter(0)==0);
    const int families[]={ AF_INET, AF_INET6, AF_PACKET, AF_NETLINK };
    for(size_t i=0;i<sizeof(families)/sizeof(families[0]);++i) {
        errno=0;
        CHECK(socket(families[i],SOCK_STREAM,0)==-1 && errno==EPERM);
        errno=0;
        CHECK(socket(families[i],SOCK_DGRAM,0)==-1 && errno==EPERM);
    }
    int pair[2];
    CHECK(socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,pair)==0);
    CHECK(write(pair[0],"a",1)==1);
    char byte=0;
    CHECK(read(pair[1],&byte,1)==1 && byte=='a');
    close(pair[0]); close(pair[1]);
    errno=0;
    CHECK(socketpair(AF_INET,SOCK_STREAM,0,pair)==-1 && errno==EPERM);
    return 0;
}
static int unix_startup(void)
{
    if(!host_unix_socket) return 77;
    CHECK(enter(0)==0);
    int fd=socket(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0);
    CHECK(fd>=0); CHECK(close(fd)==0);
    return 0;
}
static int strict_mode(void)
{
    CHECK(enter(1)==0);
    errno=0;
    CHECK(socket(AF_UNIX,SOCK_STREAM,0)==-1 && errno==EPERM);
    errno=0;
    CHECK(socket(AF_INET,SOCK_DGRAM,0)==-1 && errno==EPERM);
    struct sockaddr_un addr={.sun_family=AF_UNIX};
    errno=0;
    CHECK(connect(-1,(struct sockaddr*)&addr,sizeof(addr))==-1 && errno==EPERM);
    return 0;
}
static int dangerous_syscalls(void)
{
    CHECK(enter(0)==0);
    char *argv[]={"false",NULL};
    errno=0;
    CHECK(execv("/bin/false",argv)==-1 && errno==EPERM);
#ifdef SYS_execveat
    errno=0;
    CHECK(syscall(SYS_execveat,AT_FDCWD,"/bin/false",argv,NULL,0)==-1 && errno==EPERM);
#endif
#ifdef SYS_fork
    errno=0;
    CHECK(syscall(SYS_fork)==-1 && errno==EPERM);
#endif
#ifdef SYS_clone
    errno=0;
    CHECK(syscall(SYS_clone,SIGCHLD,NULL,NULL,NULL,0)==-1 && errno==EPERM);
#endif
#ifdef SYS_clone3
    errno=0;
    CHECK(syscall(SYS_clone3,NULL,0)==-1 && errno==ENOSYS);
#endif
#ifdef SYS_io_uring_setup
    struct io_uring_params p={0};
    errno=0;
    CHECK(syscall(SYS_io_uring_setup,1,&p)==-1 && errno==EPERM);
#endif
#ifdef SYS_io_uring_enter
    errno=0;
    CHECK(syscall(SYS_io_uring_enter,-1,0,0,0,NULL)==-1 && errno==EPERM);
#endif
#ifdef SYS_io_uring_register
    errno=0;
    CHECK(syscall(SYS_io_uring_register,-1,0,NULL,0)==-1 && errno==EPERM);
#endif
#ifdef SYS_pidfd_getfd
    errno=0;
    CHECK(syscall(SYS_pidfd_getfd,-1,0,0)==-1 && errno==EPERM);
#endif
#ifdef SYS_bpf
    errno=0;
    CHECK(syscall(SYS_bpf,0,NULL,0)==-1 && errno==EPERM);
#endif
    errno=0;
    CHECK(ptrace(PTRACE_TRACEME,0,0,0)==-1 && errno==EPERM);
    errno=0;
    CHECK(unshare(CLONE_NEWNET)==-1 && errno==EPERM);
    errno=0;
    CHECK(prctl(PR_SET_NO_NEW_PRIVS,0,0,0,0)==-1 && errno==EPERM);
    errno=0;
    CHECK(prctl(PR_SET_DUMPABLE,1L)==-1 && errno==EPERM);
    struct rlimit core;
    CHECK(getrlimit(RLIMIT_CORE,&core)==0 && core.rlim_cur==0 && core.rlim_max==0);
    core.rlim_cur=core.rlim_max=RLIM_INFINITY;
    errno=0;
    CHECK(setrlimit(RLIMIT_CORE,&core)==-1 && errno==EPERM);
    return 0;
}
static int readonly_files(void)
{
    CHECK(enter(0)==0);
    int fd=open("/etc/os-release",O_RDONLY|O_CLOEXEC);
    CHECK(fd>=0); CHECK(close(fd)==0);
    errno=0;
    CHECK(open("/tmp/shizc-sandbox-must-not-exist",O_WRONLY|O_CREAT|O_TRUNC,0600)==-1 && errno==EPERM);
    errno=0;
    CHECK(open("/dev/null",O_RDWR)==-1 && errno==EPERM);
    errno=0;
    CHECK(openat(AT_FDCWD,"/tmp/shizc-sandbox-must-not-exist",O_WRONLY|O_CREAT,0600)==-1 && errno==EPERM);
    return 0;
}
static int daemon_liveness(void)
{
    pid_t self=getpid();
    CHECK(kill(self,0)==0);
    CHECK(enter(0)==0);
    CHECK(kill(self,0)==0);
    errno=0;
    CHECK(kill((pid_t)INT_MAX,0)==-1 && errno==ESRCH);
    const int signals[]={SIGHUP,SIGTERM,SIGKILL,SIGUSR1,SIGCONT};
    for(size_t i=0;i<sizeof(signals)/sizeof(signals[0]);++i) {
        errno=0;
        CHECK(kill(self,signals[i])==-1 && errno==EPERM);
        errno=0;
        CHECK(kill(0,signals[i])==-1 && errno==EPERM);
    }
    char error[256];
    CHECK(shizc_sandbox_seal(error,sizeof(error))==0);
    CHECK(kill(self,0)==0);
    errno=0;
    CHECK(kill(self,SIGTERM)==-1 && errno==EPERM);
    return 0;
}
static int inherited_socket(void)
{
    int fd=socket(AF_INET,SOCK_DGRAM|SOCK_CLOEXEC,0);
    CHECK(fd>=0);
    char error[256];
    CHECK(shizc_sandbox_enter(0,error,sizeof(error))==-1);
    CHECK(strstr(error,"AF_UNIX")!=NULL);
    close(fd);
    return 0;
}
static int inherited_standard_socket(void)
{
    int fd=socket(AF_INET6,SOCK_DGRAM|SOCK_CLOEXEC,0);
    CHECK(fd>=0);
    CHECK(dup2(fd,STDIN_FILENO)==STDIN_FILENO);
    close(fd);
    char error[256];
    CHECK(shizc_sandbox_enter(0,error,sizeof(error))==-1);
    CHECK(strstr(error,"descriptor 0")!=NULL);
    return 0;
}
static int seal(void)
{
    CHECK(enter(0)==0);
    int pair[2];
    CHECK(socketpair(AF_UNIX,SOCK_STREAM,0,pair)==0);
    char error[256];
    if(shizc_sandbox_seal(error,sizeof(error))!=0) { dprintf(2,"seal: %s\n",error); return 1; }
    errno=0;
    CHECK(socket(AF_UNIX,SOCK_STREAM,0)==-1 && errno==EPERM);
    errno=0;
    int other[2];
    CHECK(socketpair(AF_UNIX,SOCK_STREAM,0,other)==-1 && errno==EPERM);
    errno=0;
    CHECK(connect(pair[0],NULL,0)==-1 && errno==EPERM);
    CHECK(send(pair[0],"ok",2,MSG_NOSIGNAL)==2);
    char buffer[3]={0};
    CHECK(recv(pair[1],buffer,2,0)==2 && !strcmp(buffer,"ok"));
    close(pair[0]); close(pair[1]);
    return 0;
}
static pthread_mutex_t mutex=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t condition=PTHREAD_COND_INITIALIZER;
static int thread_phase=0;
static int thread_ok=0;
static void *worker(void *unused)
{
    (void)unused;
    int pair[2];
    int rc=socketpair(AF_UNIX,SOCK_STREAM,0,pair);
    if(rc==0) { close(pair[0]); close(pair[1]); }
    pthread_mutex_lock(&mutex);
    thread_ok=(rc==0);
    thread_phase=1;
    pthread_cond_broadcast(&condition);
    while(thread_phase!=2) pthread_cond_wait(&condition,&mutex);
    pthread_mutex_unlock(&mutex);
    errno=0;
    rc=socketpair(AF_UNIX,SOCK_STREAM,0,pair);
    thread_ok=thread_ok && rc==-1 && errno==EPERM;
    if(rc==0) { close(pair[0]); close(pair[1]); }
    return NULL;
}
static int thread_sync(void)
{
    CHECK(enter(0)==0);
    pthread_t thread;
    CHECK(pthread_create(&thread,NULL,worker,NULL)==0);
    pthread_mutex_lock(&mutex);
    while(thread_phase!=1) pthread_cond_wait(&condition,&mutex);
    char error[256];
    if(shizc_sandbox_seal(error,sizeof(error))!=0) { dprintf(2,"seal: %s\n",error); return 1; }
    thread_phase=2;
    pthread_cond_broadcast(&condition);
    pthread_mutex_unlock(&mutex);
    CHECK(pthread_join(thread,NULL)==0);
    CHECK(thread_ok);
    return 0;
}
static int argument_errors(void)
{
    char error[256];
    CHECK(shizc_sandbox_seal(error,sizeof(error))==-1 && errno==EINVAL);
    CHECK(shizc_sandbox_enter(2,error,sizeof(error))==-1 && errno==EINVAL);
    CHECK(error[0]);
    CHECK(shizc_sandbox_enter(-1,NULL,0)==-1 && errno==EINVAL);
    return 0;
}
static int bad_architecture(void)
{
#if defined(__x86_64__)
    CHECK(enter(0)==0);
    (void)syscall(0x40000000u|SYS_socket,AF_INET,SOCK_STREAM,0);
    return 1;
#else
    return 77;
#endif
}
struct test {const char *name; int (*fn)(void); int signal;};
int main(void)
{
    int probe=socket(AF_UNIX,SOCK_STREAM,0);
    if(probe>=0) close(probe);
    else if(errno==EPERM) {
        host_unix_socket=0;
        puts("NOTE host denies AF_UNIX socket() before shizc; local IPC tested using socketpair().");
    } else { perror("AF_UNIX preflight"); return 1; }
    const struct test tests[]={
        {"IPv4/IPv6/packet/netlink denied; local IPC permitted",networks,0},
        {"AF_UNIX socket() permitted at startup",unix_startup,0},
        {"strict mode creates no sockets",strict_mode,0},
        {"exec/fork/io_uring/ptrace and privilege changes denied",dangerous_syscalls,0},
        {"dictionary reads allowed, new file writes denied",readonly_files,0},
        {"IBus daemon liveness probes allowed, real signals denied",daemon_liveness,0},
        {"inherited IPv4 socket rejected",inherited_socket,0},
        {"inherited IPv6 stdin socket rejected",inherited_standard_socket,0},
        {"sealed IPC remains functional, new connections denied",seal,0},
        {"existing worker receives sealed filter with TSYNC",thread_sync,0},
        {"invalid API arguments rejected",argument_errors,0},
        {"x32 ABI bypass killed",bad_architecture,SIGSYS}
    };
    size_t passed=0, skipped=0;
    for(size_t i=0;i<sizeof(tests)/sizeof(tests[0]);++i) {
        fflush(NULL);
        pid_t pid=fork();
        if(pid<0) {perror("fork test");return 1;}
        if(pid==0) _exit(tests[i].fn());
        int status;
        if(waitpid(pid,&status,0)!=pid) {perror("waitpid");return 1;}
        if(WIFEXITED(status) && WEXITSTATUS(status)==77) {
            printf("SKIP %s\n",tests[i].name); ++skipped; continue;
        }
        int ok=tests[i].signal ? (WIFSIGNALED(status) && WTERMSIG(status)==tests[i].signal)
             : (WIFEXITED(status) && WEXITSTATUS(status)==0);
        printf("%s %s\n",ok?"PASS":"FAIL",tests[i].name);
        if(!ok) return 1;
        ++passed;
    }
    printf("sandbox: %zu passed, %zu skipped\n",passed,skipped);
    return 0;
}
