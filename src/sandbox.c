/* SPDX-License-Identifier: BSD-3-Clause
 * shizc's deliberately small Linux-only syscall sandbox.
 * This constrains direct access by this process, not the user's IBus daemon.
 */
#define _GNU_SOURCE
#include "shizc.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/sched.h>
#include <linux/seccomp.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#if defined(__x86_64__) && defined(__LP64__)
#define SHIZC_AUDIT_ARCH AUDIT_ARCH_X86_64
#elif defined(__aarch64__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#define SHIZC_AUDIT_ARCH AUDIT_ARCH_AARCH64
#endif

#define DENY (SECCOMP_RET_ERRNO | (EPERM & SECCOMP_RET_DATA))
#define NO_SYSCALL (SECCOMP_RET_ERRNO | (ENOSYS & SECCOMP_RET_DATA))
#define LO_ARG(n) ((unsigned int)offsetof(struct seccomp_data, args[(n)]))
#define HI_ARG(n) (LO_ARG(n) + 4u)
#define MAX_FILTER 384u

/* Only the startup thread calls these APIs; TSYNC covers later workers. */
static int sandbox_phase;

static int fail(char *error, size_t size, const char *what)
{
    const int saved = errno;
    if (error != NULL && size != 0)
        (void)snprintf(error, size, "%s: %s", what, strerror(saved));
    errno = saved;
    return -1;
}

/* Reading procfs avoids an O(RLIMIT_NOFILE) loop (often > 1 million fds).
 * This is a startup precondition: inability to inspect procfs is fatal.
 */
static int audit_fds(char *error, size_t size)
{
    DIR *dir = opendir("/proc/self/fd");
    if (dir == NULL) return fail(error, size, "cannot audit inherited descriptors");
    struct dirent *entry;
    int result = 0;
    errno = 0;
    while ((entry = readdir(dir)) != NULL) {
        char *end;
        if (entry->d_name[0] == '.') continue;
        errno = 0;
        long number = strtol(entry->d_name, &end, 10);
        if (errno || *end || number < 0 || number > INT_MAX) {
            errno = EINVAL;
            result = fail(error, size, "invalid procfs descriptor");
            break;
        }
        int fd = (int)number;
        struct stat st;
        if (fstat(fd, &st) != 0) {
            if (errno == EBADF) { errno = 0; continue; }
            result = fail(error, size, "cannot inspect inherited descriptor");
            break;
        }
        if (S_ISSOCK(st.st_mode)) {
            int family = -1;
            socklen_t len = sizeof(family);
            if (getsockopt(fd, SOL_SOCKET, SO_DOMAIN, &family, &len) != 0 ||
                len != sizeof(family) || family != AF_UNIX) {
                errno = EPERM;
                if (error != NULL && size != 0)
                    (void)snprintf(error, size,
                                   "inherited descriptor %d is not an AF_UNIX socket", fd);
                result = -1;
                break;
            }
        }
        /* A pre-existing SQPOLL ring can bypass a ban on io_uring_enter. */
        char target[128];
        ssize_t used = readlinkat(dirfd(dir), entry->d_name, target, sizeof(target) - 1u);
        if (used < 0) {
            if (errno == ENOENT || errno == EBADF) { errno = 0; continue; }
            result = fail(error, size, "cannot inspect descriptor target");
            break;
        }
        target[(size_t)used] = '\0';
        if (strncmp(target, "anon_inode:", 11u) == 0 &&
            strstr(target + 11u, "io_uring") != NULL) {
            errno = EPERM;
            result = fail(error, size, "inherited io_uring descriptor");
            break;
        }
        errno = 0;
    }
    if (result == 0 && errno != 0)
        result = fail(error, size, "cannot enumerate inherited descriptors");
    int saved = errno;
    if (closedir(dir) != 0 && result == 0)
        return fail(error, size, "cannot close descriptor audit");
    errno = saved;
    return result;
}

static int require_single_thread(char *error, size_t size)
{
    DIR *dir = opendir("/proc/self/task");
    if (dir == NULL) return fail(error, size, "cannot audit startup threads");
    size_t count = 0;
    struct dirent *entry;
    errno = 0;
    while ((entry = readdir(dir)) != NULL)
        if (entry->d_name[0] != '.') ++count;
    int saved = errno;
    if (closedir(dir) != 0 && saved == 0) saved = errno;
    if (saved != 0) { errno = saved; return fail(error, size, "cannot audit startup threads"); }
    if (count != 1) {
        errno = EPERM;
        return fail(error, size, "sandbox must start before worker threads");
    }
    return 0;
}

#ifdef SHIZC_AUDIT_ARCH
struct filter_builder {
    struct sock_filter code[MAX_FILTER];
    size_t count;
};
static void emit(struct filter_builder *b, struct sock_filter instruction)
{
    /* MAX_FILTER exceeds the compile-time count. Never write beyond it. */
    if (b->count < MAX_FILTER) b->code[b->count] = instruction;
    ++b->count;
}
#define STMT(b, code, k) emit((b), (struct sock_filter)BPF_STMT((code), (k)))
#define JUMP(b, code, k, t, f) emit((b), (struct sock_filter)BPF_JUMP((code), (k), (t), (f)))

static void allow_nr(struct filter_builder *b, unsigned int nr)
{
    JUMP(b, BPF_JMP | BPF_JEQ | BPF_K, nr, 0, 1);
    STMT(b, BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
}
static void result_nr(struct filter_builder *b, unsigned int nr, unsigned int result)
{
    JUMP(b, BPF_JMP | BPF_JEQ | BPF_K, nr, 0, 1);
    STMT(b, BPF_RET | BPF_K, result);
}
/* For a syscall taking integer flags, reject any of the forbidden bits.
 * Integer flags are intentionally read as 32 bits, like the kernel ABI.
 */
static void read_only_open(struct filter_builder *b, unsigned int nr, unsigned int arg)
{
    const unsigned int forbidden = O_WRONLY | O_RDWR | O_CREAT | O_TRUNC | O_APPEND | (O_TMPFILE & ~O_DIRECTORY);
    JUMP(b, BPF_JMP | BPF_JEQ | BPF_K, nr, 0, 4);
    STMT(b, BPF_LD | BPF_W | BPF_ABS, LO_ARG(arg));
    JUMP(b, BPF_JMP | BPF_JSET | BPF_K, forbidden, 0, 1);
    STMT(b, BPF_RET | BPF_K, DENY);
    STMT(b, BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
}
/* Pointer argument must be exactly NULL (both halves), e.g. query-only prlimit. */
static void allow_null_argument(struct filter_builder *b, unsigned int nr, unsigned int arg)
{
    JUMP(b, BPF_JMP | BPF_JEQ | BPF_K, nr, 0, 6);
    STMT(b, BPF_LD | BPF_W | BPF_ABS, HI_ARG(arg));
    JUMP(b, BPF_JMP | BPF_JEQ | BPF_K, 0, 0, 3);
    STMT(b, BPF_LD | BPF_W | BPF_ABS, LO_ARG(arg));
    JUMP(b, BPF_JMP | BPF_JEQ | BPF_K, 0, 0, 1);
    STMT(b, BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
    STMT(b, BPF_RET | BPF_K, DENY);
}
static int install(struct filter_builder *b, char *error, size_t size)
{
    if (b->count > MAX_FILTER || b->count > USHRT_MAX) {
        errno = EOVERFLOW;
        return fail(error, size, "seccomp filter is too large");
    }
    struct sock_fprog program = { (unsigned short)b->count, b->code };
    /* TSYNC is mandatory: after IBus has started, filtering only this thread
     * would leave the GLib/D-Bus workers able to create network sockets.
     */
    long rc = syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER,
                      SECCOMP_FILTER_FLAG_TSYNC, &program);
    if (rc != 0) {
        if (rc > 0) errno = EBUSY; /* TSYNC reports an unsynchronizable thread id. */
        return fail(error, size, "cannot synchronize seccomp filter");
    }
    return 0;
}
static void prologue(struct filter_builder *b)
{
    STMT(b, BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch));
    JUMP(b, BPF_JMP | BPF_JEQ | BPF_K, SHIZC_AUDIT_ARCH, 1, 0);
    STMT(b, BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS);
    STMT(b, BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr));
#if defined(__x86_64__)
    /* x32 shares AUDIT_ARCH_X86_64 but has a separate syscall ABI. */
    JUMP(b, BPF_JMP | BPF_JSET | BPF_K, 0x40000000u, 0, 1);
    STMT(b, BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS);
#endif
}
static void socket_family(struct filter_builder *b, unsigned int nr, int strict)
{
    if (strict) { result_nr(b, nr, DENY); return; }
    JUMP(b, BPF_JMP | BPF_JEQ | BPF_K, nr, 0, 4);
    STMT(b, BPF_LD | BPF_W | BPF_ABS, LO_ARG(0));
    JUMP(b, BPF_JMP | BPF_JEQ | BPF_K, AF_UNIX, 0, 1);
    STMT(b, BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
    STMT(b, BPF_RET | BPF_K, DENY);
}
#endif

int shizc_sandbox_enter(int strict, char *error, size_t size)
{
    if (error != NULL && size != 0) error[0] = '\0';
#ifndef SHIZC_AUDIT_ARCH
    (void)strict;
    errno = ENOTSUP;
    return fail(error, size, "sandbox supports Debian amd64 and arm64 only");
#else
    if (sandbox_phase != 0) {
        errno = EALREADY;
        return fail(error, size, "sandbox is already initialized");
    }
    if (strict != 0 && strict != 1) {
        errno = EINVAL;
        return fail(error, size, "invalid sandbox mode");
    }
    if (require_single_thread(error, size) != 0 || audit_fds(error, size) != 0) return -1;
    struct rlimit no_core = {0, 0};
    if (setrlimit(RLIMIT_CORE, &no_core) != 0 || prctl(PR_SET_DUMPABLE, 0L) != 0)
        return fail(error, size, "cannot disable core dumps");
    if (prctl(PR_SET_NO_NEW_PRIVS, 1L, 0L, 0L, 0L) != 0)
        return fail(error, size, "cannot enable no_new_privs");
    struct filter_builder b = { .count = 0 };
    prologue(&b);
    socket_family(&b, SYS_socket, strict);
    socket_family(&b, SYS_socketpair, strict);
    if (strict) result_nr(&b, SYS_connect, DENY);
    else allow_nr(&b, SYS_connect);

    /* IBus checks the daemon PID with kill(pid, 0) when discovering its
     * address file. Signal zero is an existence/permission query, not signal
     * delivery. Denying it makes a live local IBus daemon appear absent.
     * Continue denying every actual signal, including process-group sends.
     */
    JUMP(&b, BPF_JMP | BPF_JEQ | BPF_K, SYS_kill, 0, 4);
    STMT(&b, BPF_LD | BPF_W | BPF_ABS, LO_ARG(1));
    JUMP(&b, BPF_JMP | BPF_JEQ | BPF_K, 0, 0, 1);
    STMT(&b, BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
    STMT(&b, BPF_RET | BPF_K, DENY);

    /* clone3 hides its flags behind a pointer seccomp cannot dereference.
     * ENOSYS makes glibc use clone; only real shared-memory threads pass.
     */
#ifdef SYS_clone3
    result_nr(&b, SYS_clone3, NO_SYSCALL);
#endif
#ifdef SYS_clone
    JUMP(&b, BPF_JMP | BPF_JEQ | BPF_K, SYS_clone, 0, 8);
    STMT(&b, BPF_LD | BPF_W | BPF_ABS, LO_ARG(0));
    const unsigned int clone_bad = CLONE_NEWCGROUP | CLONE_NEWIPC | CLONE_NEWNET |
        CLONE_NEWNS | CLONE_NEWPID | CLONE_NEWUSER | CLONE_NEWUTS | CLONE_PTRACE | CLONE_UNTRACED;
    JUMP(&b, BPF_JMP | BPF_JSET | BPF_K, clone_bad, 5, 0);
    STMT(&b, BPF_ALU | BPF_AND | BPF_K, CLONE_THREAD | CLONE_VM | CLONE_SIGHAND);
    JUMP(&b, BPF_JMP | BPF_JEQ | BPF_K, CLONE_THREAD | CLONE_VM | CLONE_SIGHAND, 0, 3);
    STMT(&b, BPF_LD | BPF_W | BPF_ABS, HI_ARG(0));
    JUMP(&b, BPF_JMP | BPF_JEQ | BPF_K, 0, 0, 1);
    STMT(&b, BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
    STMT(&b, BPF_RET | BPF_K, DENY);
#endif
#ifdef SYS_open
    read_only_open(&b, SYS_open, 1);
#endif
    read_only_open(&b, SYS_openat, 2);
#ifdef SYS_prlimit64
    allow_null_argument(&b, SYS_prlimit64, 2);
#endif
    /* Seccomp is monotonic: allowing another filter cannot relax this one.
     * Only SET_MODE_FILTER + TSYNC is needed for the second phase.
     */
    JUMP(&b, BPF_JMP | BPF_JEQ | BPF_K, SYS_seccomp, 0, 6);
    STMT(&b, BPF_LD | BPF_W | BPF_ABS, LO_ARG(0));
    JUMP(&b, BPF_JMP | BPF_JEQ | BPF_K, SECCOMP_SET_MODE_FILTER, 0, 3);
    STMT(&b, BPF_LD | BPF_W | BPF_ABS, LO_ARG(1));
    JUMP(&b, BPF_JMP | BPF_JEQ | BPF_K, SECCOMP_FILTER_FLAG_TSYNC, 0, 1);
    STMT(&b, BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
    STMT(&b, BPF_RET | BPF_K, DENY);

    /* Memory, read-only dictionary access, local IPC, and event-loop support.
     * Unknown/new syscalls are denied by default, not silently admitted.
     */
#define ALLOW(name) allow_nr(&b, SYS_##name)
    ALLOW(read); ALLOW(write); ALLOW(readv); ALLOW(writev);
    ALLOW(pread64); ALLOW(close); ALLOW(lseek); ALLOW(fstat);
#ifdef SYS_newfstatat
    ALLOW(newfstatat);
#endif
#ifdef SYS_stat
    ALLOW(stat);
#endif
#ifdef SYS_lstat
    ALLOW(lstat);
#endif
#ifdef SYS_statx
    ALLOW(statx);
#endif
    ALLOW(mmap); ALLOW(mprotect); ALLOW(munmap); ALLOW(brk); ALLOW(mremap);
    ALLOW(madvise); ALLOW(mincore);
#ifdef SYS_membarrier
    ALLOW(membarrier);
#endif
    ALLOW(rt_sigaction); ALLOW(rt_sigprocmask); ALLOW(rt_sigreturn);
    ALLOW(sigaltstack); ALLOW(rt_sigsuspend); ALLOW(rt_sigtimedwait);
    ALLOW(futex); ALLOW(set_robust_list);
#ifdef SYS_futex_waitv
    ALLOW(futex_waitv);
#endif
#ifdef SYS_rseq
    ALLOW(rseq);
#endif
    ALLOW(set_tid_address); ALLOW(getpid); ALLOW(getppid); ALLOW(gettid);
    ALLOW(getuid); ALLOW(geteuid); ALLOW(getgid); ALLOW(getegid);
    ALLOW(getgroups); ALLOW(uname); ALLOW(sysinfo);
    ALLOW(sched_yield); ALLOW(sched_getaffinity);
    ALLOW(clock_gettime); ALLOW(clock_getres); ALLOW(clock_nanosleep);
    ALLOW(nanosleep); ALLOW(gettimeofday); ALLOW(times);
#ifdef SYS_time
    ALLOW(time);
#endif
    ALLOW(getrusage);
#ifdef SYS_getrlimit
    ALLOW(getrlimit);
#endif
    ALLOW(getrandom);
#ifdef SYS_arch_prctl
    ALLOW(arch_prctl);
#endif
    ALLOW(getcwd); ALLOW(readlinkat); ALLOW(getdents64);
#ifdef SYS_readlink
    ALLOW(readlink);
#endif
#ifdef SYS_access
    ALLOW(access);
#endif
    ALLOW(faccessat);
#ifdef SYS_faccessat2
    ALLOW(faccessat2);
#endif
    ALLOW(fstatfs);
#ifdef SYS_statfs
    ALLOW(statfs);
#endif
    ALLOW(dup); ALLOW(dup3); ALLOW(fcntl);
#ifdef SYS_dup2
    ALLOW(dup2);
#endif
#ifdef SYS_pipe
    ALLOW(pipe);
#endif
    ALLOW(pipe2); ALLOW(eventfd2); ALLOW(timerfd_create);
    ALLOW(timerfd_settime); ALLOW(timerfd_gettime);
    ALLOW(epoll_create1); ALLOW(epoll_ctl); ALLOW(epoll_pwait);
#ifdef SYS_epoll_wait
    ALLOW(epoll_wait);
#endif
#ifdef SYS_epoll_pwait2
    ALLOW(epoll_pwait2);
#endif
#ifdef SYS_poll
    ALLOW(poll);
#endif
    ALLOW(ppoll); ALLOW(pselect6);
#ifdef SYS_select
    ALLOW(select);
#endif
    ALLOW(inotify_init1); ALLOW(inotify_add_watch); ALLOW(inotify_rm_watch);
    ALLOW(getsockname); ALLOW(getpeername); ALLOW(getsockopt); ALLOW(setsockopt);
    ALLOW(sendto); ALLOW(recvfrom); ALLOW(sendmsg); ALLOW(recvmsg);
#ifdef SYS_sendmmsg
    ALLOW(sendmmsg);
#endif
#ifdef SYS_recvmmsg
    ALLOW(recvmmsg);
#endif
    ALLOW(shutdown);
    ALLOW(exit); ALLOW(exit_group); ALLOW(restart_syscall);
#undef ALLOW
    STMT(&b, BPF_RET | BPF_K, DENY);
    if (install(&b, error, size) != 0) return -1;
    sandbox_phase = strict ? 2 : 1;
    return 0;
#endif
}

int shizc_sandbox_seal(char *error, size_t size)
{
    if (error != NULL && size != 0) error[0] = '\0';
#ifndef SHIZC_AUDIT_ARCH
    errno = ENOTSUP;
    return fail(error, size, "sandbox supports Debian amd64 and arm64 only");
#else
    if (sandbox_phase == 0) {
        errno = EINVAL;
        return fail(error, size, "sandbox enter must precede seal");
    }
    if (sandbox_phase == 2) return 0;
    if (audit_fds(error, size) != 0) return -1;
    struct filter_builder b = { .count = 0 };
    prologue(&b);
    result_nr(&b, SYS_socket, DENY);
    result_nr(&b, SYS_socketpair, DENY);
    result_nr(&b, SYS_connect, DENY);
    STMT(&b, BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
    if (install(&b, error, size) != 0) return -1;
    sandbox_phase = 2;
    return 0;
#endif
}
