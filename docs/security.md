# Runtime isolation

The Linux sandbox applies to the shizc CLI and IBus engine on Debian
amd64 and arm64. Conversion uses local data. The build-time dictionary
compiler, package manager and [manual updater](dictionary-update.md) run
separately. Only an explicit remote update contacts GitHub for new data.

## Startup and socket policy

`src/sandbox.c` installs Linux seccomp BPF filters directly, without
libseccomp, a separate daemon or root privileges. Before starting worker
threads, the process checks `/proc/self/task` and `/proc/self/fd`. It
rejects inherited non-Unix sockets, including standard streams, and
inherited io_uring descriptors. An unavailable audit, failed filter or
failed thread synchronization stops startup. There is no runtime switch
to disable the sandbox.

The process sets `no_new_privs`, lowers the core dump limit to zero and
sets `PR_SET_DUMPABLE=0`. A syscall allowlist permits read-only opens,
memory management, local IPC and event-loop operations. Unknown syscalls
are denied. Both stages require `SECCOMP_FILTER_FLAG_TSYNC` so that the
second filter also applies to existing GLib and D-Bus threads.

| Operation | CLI | IBus startup | IBus after registration |
| --- | --- | --- | --- |
| New IPv4, IPv6, packet or netlink socket | Deny | Deny | Deny |
| New AF_UNIX socket or socketpair | Deny | Allow | Deny |
| `connect` | Deny | Allow | Deny |
| Existing Unix socket I/O | Allow | Allow | Allow |
| External program or child process | Deny | Deny | Deny |
| Shared-memory worker thread | Allow | Allow | Allow |
| `kill(pid, 0)` liveness query | Allow | Allow | Allow |
| Sending actual signals via `kill` | Deny | Deny | Deny |
| io_uring, ptrace, bpf, pidfd_getfd, new namespaces | Deny | Deny | Deny |
| Creating a file or opening one for writing | Deny | Deny | Deny |
| Writing to inherited standard output | Allow | Allow | Allow |

`clone3` passes its flags through a pointer that the filter cannot inspect.
Returning `ENOSYS` lets glibc fall back to `clone` for threads with
`CLONE_THREAD`, `CLONE_VM` and `CLONE_SIGHAND` set. The filter rejects
process creation, `fork`, `vfork`, `execve`, `execveat` and the x32 ABI
on amd64.

## IBus discovery and handshake

1. `src/startup.c` gives an explicit `IBUS_ADDRESS` priority. An empty
   override is an error. Otherwise libibus supplies the address filename.
   shizc opens it with `O_NONBLOCK`, requires a regular file and bounds
   both file size and bytes read to 16 KiB. It rejects FIFOs, devices,
   embedded NULs, duplicate records and malformed daemon PIDs. The user
   dictionary has a separate 4 MiB read limit.
2. For file discovery, `kill(pid, 0)` checks that the recorded daemon
   exists and is accessible. This query sends no signal. Version 0.1.0
   denied the probe and could incorrectly report a missing daemon.
3. shizc requires one supported local `unix:path` or `unix:abstract`
   address of at most 4,096 bytes. The decoded endpoint must fit the 107-byte
   Linux limit. A filesystem path must be absolute and an optional GUID
   must be unique and valid. GDBus connects, authenticates and
   performs the bus Hello handshake. A five-second timer requests
   cancellation if startup stalls. The callback must finish before the
   attempt returns.
4. The engine creates a factory and requests its name under `--ibus`,
   or calls `RegisterComponent` when launched directly. Each registration
   call has a five-second timeout. After registration, the engine audits
   descriptors again and seals the socket policy. It exits on bus loss.
   A fresh instance can connect after the daemon restarts.

## Trust boundary

The engine has no HTTP, DNS, telemetry, update or URL-launching code.
The sandbox constrains the input process. It cannot control the OS,
dynamic loader, desktop services or applications. IBus receives preedit and
committed text. A browser, for example, can send submitted text to a server.

D-Bus requires `recvmsg`. The filter cannot fully inspect descriptor
passing via `SCM_RIGHTS` or prevent indirect requests through trusted local
services. It does not isolate injected code from the entire desktop.
The engine does not ask services to transmit or store input on its behalf.

Read-only open restrictions leave inherited writable descriptors, swap,
OS diagnostics and application storage outside the guarantee. Disabling
dumpability also limits ordinary users' ability to attach a debugger.

## Tests

`make check` installs real filters in isolated subprocesses. Sandbox tests
cover socket families, inherited IP descriptors, process creation,
io_uring, read-only opens, existing Unix socket I/O, thread synchronization
and the amd64 x32 ABI. The PID regression tests check a live PID, `ESRCH`
for a missing PID and rejection of real signals. The original 0.1.0 filter
returned `EPERM` for the live PID. The GLib directory check covers
`g_mkdir_with_parents` on an existing directory without enabling creation.

`tests/test_gio_sandbox.c` authenticates a GDBus client and server over
a Unix socketpair. After sealing, it tests signal delivery, flushing and
closing. `tests/test_startup.c` exercises the production handshake and
registration code. These tests can run when a host permits socketpairs
but blocks `socket(AF_UNIX, ...)`. Check host restrictions and any `SKIP`
messages separately from the sandbox results. The 0.1.3 verification host
already blocked new Unix sockets and ptrace before sandbox setup. The
[measurement record](measurements.md) describes the current environment.

References include [Linux seccomp BPF](https://www.kernel.org/doc/html/latest/userspace-api/seccomp_filter.html)
and [seccomp(2)](https://man7.org/linux/man-pages/man2/seccomp.2.html).
