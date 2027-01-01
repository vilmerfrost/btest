// Minimal OS-boundary & embedded-libpython C shim for btest:
// - High-resolution monotonic clock & peak RSS telemetry
// - Real macOS kernel Seatbelt micro-child probe (sandbox_init / sandbox_init_with_parameters)
// - Persistent Seatbelt micro-child pool over AF_UNIX socketpair (zero python3 spawned)
// - Real Linux user/mount namespace read-only micro-child probe (clone, 0 python3 spawned)
// - Direct kernel sigaction() snapshot (SIGTERM + SIGHUP)
// - APFS clonefile() / Linux FICLONE zero-copy CoW directory cloning
// - Dynamic dlopen(..., RTLD_NOW | RTLD_GLOBAL) embedded libpython 3.x bridge
//   (ABI-stable CPython 3.8-3.15+ C-API symbols, zero hardcoded machine paths)

#define _GNU_SOURCE
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <netdb.h>
#include <pthread.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;

#ifdef __APPLE__
#include <arpa/inet.h>
#include <mach-o/dyld.h>
#include <netinet/in.h>
#include <spawn.h>
#include <sys/clonefile.h>
#include <sys/socket.h>
#include <sys/sysctl.h>
#include <sys/un.h>

// Private libSystem entry points invoked by /usr/bin/sandbox-exec.
extern int sandbox_init(const char *profile, uint64_t flags, char **errorbuf);
extern int sandbox_init_with_parameters(
    const char *profile,
    uint64_t flags,
    const char *const parameters[],
    char **errorbuf
);
extern void sandbox_free_error(char *errorbuf);
#endif

#ifdef __linux__
#include <arpa/inet.h>
#include <linux/fs.h>
#include <netinet/in.h>
#include <sched.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/un.h>
#endif

// Linux bwrap_pool multiplexed opcodes over btest_linux_ns_probe
#define BTEST_OP_BWRAP_OPEN        200
#define BTEST_OP_BWRAP_PROBE       201
#define BTEST_OP_BWRAP_CLOSE       202
#define BTEST_OP_BWRAP_CLOSE_ALL   203
#define BTEST_OP_BWRAP_ALIVE_COUNT 204
#define BTEST_OP_BWRAP_CHILD_PID   205

#define BTEST_BWRAP_ERR_INTERNAL   (-1)
#define BTEST_BWRAP_ERR_NO_USERNS  (-2)
#define BTEST_BWRAP_ERR_MOUNT      (-3)
#define BTEST_BWRAP_ERR_SYMLINK    (-4)
#define BTEST_BWRAP_ERR_NON_LINUX  (-99)
#define BTEST_BWRAP_MAX_WORKERS    64
#define BTEST_BWRAP_MAX_MOUNTS     128u

#define BTEST_EXPORT __attribute__((visibility("default")))

// Legacy one-shot btest_seatbelt_probe opcodes (0..2)
#define BTEST_LEGACY_OPEN_W 0
#define BTEST_LEGACY_OPEN_R 1
#define BTEST_LEGACY_UNLINK 2

// Pool & listener multiplexed opcodes over btest_seatbelt_probe
#define BTEST_OP_POOL_OPEN         100
#define BTEST_OP_POOL_PROBE        101
#define BTEST_OP_POOL_CLOSE        102
#define BTEST_OP_POOL_CLOSE_ALL    103
#define BTEST_OP_POOL_ALIVE_COUNT  104
#define BTEST_OP_POOL_CHILD_PID    105
#define BTEST_OP_TCP_LISTEN_START  110
#define BTEST_OP_TCP_LISTEN_STOP   111
#define BTEST_OP_UNIX_LISTEN_START 112
#define BTEST_OP_UNIX_LISTEN_STOP  113
#define BTEST_OP_LISTEN_DRAIN      114

// Micro-child probe opcodes
#define BTEST_PROBE_SHUTDOWN     0u
#define BTEST_PROBE_OPEN_W       1u
#define BTEST_PROBE_OPEN_A       2u
#define BTEST_PROBE_OPEN_R       3u
#define BTEST_PROBE_UNLINK       4u
#define BTEST_PROBE_MKDIR        5u
#define BTEST_PROBE_RENAME       6u
#define BTEST_PROBE_TCP_CONNECT  7u
#define BTEST_PROBE_UNIX_CONNECT 8u
#define BTEST_PROBE_EXEC_PROBE   9u

// Return codes
#define BTEST_SB_ERR_INTERNAL   (-1)
#define BTEST_SB_ERR_NESTED     (-2)
#define BTEST_SB_ERR_COMPILE    (-3)
#define BTEST_SB_ERR_NON_DARWIN (-99)

#define BTEST_SB_MAX_WORKERS   64
#define BTEST_SB_MAX_LISTENERS 32
#define BTEST_SB_MAX_FRAME     65536u
#define BTEST_SB_MAX_PARAMS    128u

BTEST_EXPORT int64_t btest_now_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (int64_t)ts.tv_sec * 1000000000LL + (int64_t)ts.tv_nsec;
}

BTEST_EXPORT int64_t btest_wall_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts) != 0) return 0;
    return (int64_t)ts.tv_sec * 1000000000LL + (int64_t)ts.tv_nsec;
}

// The clock that dates files. Linux stamps them with a coarse clock that moves every 1-10 ms and lags.
// `settle` waits until it has passed the present, so files from before and after never share a date.
BTEST_EXPORT int64_t btest_file_clock_ns(int32_t settle) {
#ifdef __linux__
    int64_t present = btest_wall_ns();
    int64_t now = 0;
    for (int i = 0; i < 300; i++) {
        struct timespec ts, nap = {0, 100000};
        if (clock_gettime(CLOCK_REALTIME_COARSE, &ts) != 0) return btest_wall_ns();
        now = (int64_t)ts.tv_sec * 1000000000LL + (int64_t)ts.tv_nsec;
        if (!settle || now > present) break;
        nanosleep(&nap, NULL);
    }
    return now;
#else
    (void)settle;
    return btest_wall_ns();
#endif
}

BTEST_EXPORT uint64_t btest_peak_rss_kb(void) {
#ifdef __APPLE__
    struct rusage ru;
    memset(&ru, 0, sizeof(ru));
    if (getrusage(RUSAGE_SELF, &ru) != 0) return 0;
    return (uint64_t)ru.ru_maxrss / 1024ULL;
#else
    /* On Linux, fork()+execve() inherits the parent's hiwater_rss into
       getrusage(RUSAGE_SELF).ru_maxrss; /proc/self/status VmHWM resets cleanly
       at execve() and reports this process's true peak RSS in KiB. */
    FILE *f = fopen("/proc/self/status", "r");
    if (f) {
        char line[256];
        uint64_t hwm_kb = 0;
        while (fgets(line, sizeof(line), f)) {
            if (strncmp(line, "VmHWM:", 6) == 0) {
                const char *p = line + 6;
                while (*p == ' ' || *p == '\t') p++;
                hwm_kb = (uint64_t)strtoull(p, NULL, 10);
                break;
            }
        }
        fclose(f);
        if (hwm_kb > 0) return hwm_kb;
    }
    struct rusage ru;
    memset(&ru, 0, sizeof(ru));
    if (getrusage(RUSAGE_SELF, &ru) != 0) return 0;
    return (uint64_t)ru.ru_maxrss;
#endif
}

BTEST_EXPORT int32_t btest_os_fingerprint(unsigned char *out_ptr, size_t out_cap, uint64_t *out_len) {
    struct utsname u;
    memset(&u, 0, sizeof(u));
    if (uname(&u) != 0) {
        if (out_len) *out_len = 0;
        return -1;
    }
    char buf[512];
    int n = snprintf(buf, sizeof(buf), "%s-%s-%s", u.sysname, u.machine, u.release);
    if (n < 0) {
        if (out_len) *out_len = 0;
        return -1;
    }
    size_t len = (size_t)n;
    if (len >= sizeof(buf)) len = sizeof(buf) - 1;
    if (out_len) *out_len = (uint64_t)len;
    if (!out_ptr || out_cap < len) return -2;
    memcpy(out_ptr, buf, len);
    return 0;
}

BTEST_EXPORT int32_t btest_self_exe(unsigned char *out_ptr, size_t out_cap, uint64_t *out_len) {
    char raw[PATH_MAX];
    char resolved[PATH_MAX];
#ifdef __APPLE__
    uint32_t sz = (uint32_t)sizeof(raw);
    if (_NSGetExecutablePath(raw, &sz) != 0) {
        if (out_len) *out_len = 0;
        return -1;
    }
#else
    ssize_t n = readlink("/proc/self/exe", raw, sizeof(raw) - 1);
    if (n <= 0) {
        if (out_len) *out_len = 0;
        return -1;
    }
    raw[n] = '\0';
#endif
    const char *src = realpath(raw, resolved) ? resolved : raw;
    size_t len = strlen(src);
    if (out_len) *out_len = (uint64_t)len;
    if (!out_ptr || out_cap < len) return -2;
    memcpy(out_ptr, src, len);
    return 0;
}

static int btest_env_is_volatile(const char *entry) {
    static const char *const kSkip[] = {
        "_=", "SHLVL=", "OLDPWD=", "PWD=", "RANDOM=", "BTEST_CACHE_DIR=",
        "E2B_SANDBOX_ID=", "GATE_SHARD=", "BTEST_GATE_UNITS=", "HOSTNAME=",
        "TMPDIR=", NULL
    };
    for (int i = 0; kSkip[i] != NULL; i++) {
        size_t n = strlen(kSkip[i]);
        if (strncmp(entry, kSkip[i], n) == 0) return 1;
    }
    return 0;
}

BTEST_EXPORT double btest_load_one(void) {
    double load;
    return getloadavg(&load, 1) == 1 ? load : -1.0;
}

BTEST_EXPORT int32_t btest_host_hw_info(uint64_t *out_cpus, uint64_t *out_mem_bytes) {
    long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
    uint64_t cpus = (ncpu > 0) ? (uint64_t)ncpu : 1ULL;
    uint64_t mem = 0ULL;
#ifdef __APPLE__
    uint64_t hw_mem = 0;
    size_t sz = sizeof(hw_mem);
    if (sysctlbyname("hw.memsize", &hw_mem, &sz, NULL, 0) == 0) {
        mem = hw_mem;
    }
#else
    long pages = sysconf(_SC_PHYS_PAGES);
    long psize = sysconf(_SC_PAGESIZE);
    if (pages > 0 && psize > 0) {
        mem = (uint64_t)pages * (uint64_t)psize;
    }
#endif
    if (out_cpus) *out_cpus = cpus;
    if (out_mem_bytes) *out_mem_bytes = mem;
    return 0;
}

static int btest_cmp_cstr(const void *a, const void *b) {
    const char *sa = *(const char *const *)a;
    const char *sb = *(const char *const *)b;
    return strcmp(sa, sb);
}

BTEST_EXPORT uint64_t btest_env_hash(void) {
    uint64_t h = 14695981039346656037ULL;
    if (!environ) return h;
    size_t count = 0;
    for (char **ep = environ; *ep != NULL; ep++) {
        if (!btest_env_is_volatile(*ep)) count++;
    }
    if (count == 0) return h;
    const char **ptrs = (const char **)malloc(count * sizeof(const char *));
    if (!ptrs) return h;
    size_t idx = 0;
    for (char **ep = environ; *ep != NULL; ep++) {
        if (!btest_env_is_volatile(*ep)) ptrs[idx++] = *ep;
    }
    qsort(ptrs, count, sizeof(const char *), btest_cmp_cstr);
    for (size_t i = 0; i < count; i++) {
        const unsigned char *p = (const unsigned char *)ptrs[i];
        while (*p) {
            h ^= (uint64_t)(*p++);
            h *= 1099511628211ULL;
        }
        h ^= 0xffULL;
        h *= 1099511628211ULL;
    }
    free(ptrs);
    return h;
}

// Removes the time dilation of an outer `btest --time-scale` run from this process, so that a nested
// btest, its cache and BTEST_OFF=1 see real time. Only the flag of this run turns dilation on.
BTEST_EXPORT void btest_env_drop_time_scale(void) {
    const char *dir = getenv("BTEST_TIME_SCALE_DIR");
    const char *path = getenv("PYTHONPATH");
    if (dir && *dir && path) {
        size_t dlen = strlen(dir);
        char *kept = (char *)calloc(strlen(path) + 2, 1);
        if (kept) {
            char *w = kept;
            int first = 1;
            for (const char *p = path;;) {
                size_t n = strcspn(p, ":");
                if (!(n == dlen && memcmp(p, dir, n) == 0)) {
                    if (!first) *w++ = ':';
                    memcpy(w, p, n);
                    w += n;
                    first = 0;
                }
                if (p[n] == '\0') break;
                p += n + 1;
            }
            if (first) unsetenv("PYTHONPATH"); else setenv("PYTHONPATH", kept, 1);
            free(kept);
        }
    }
    unsetenv("BTEST_TIME_SCALE");
    unsetenv("BTEST_TIME_SCALE_DIR");
    unsetenv("BTEST_TIME_SCALE_CLOCK");
    unsetenv("BTEST_TIME_SCALE_UNIT");
}

// Scratch directories and active child process groups that a signal must not leave behind.
// `defer` covers every normal/error exit; this async-signal-safe handler covers SIGINT/SIGTERM/SIGHUP.
#define BTEST_GUARD_SLOTS 64
#define BTEST_PGID_SLOTS 256
static pthread_mutex_t g_guard_mu = PTHREAD_MUTEX_INITIALIZER;
static char g_scratch[BTEST_GUARD_SLOTS][1024];
static volatile sig_atomic_t g_scratch_used[BTEST_GUARD_SLOTS];
static volatile sig_atomic_t g_signal_cleaning = 0;
static volatile int32_t g_pgids[BTEST_PGID_SLOTS];

static int btest_pgid_still_present(int32_t pg) {
    pid_t wp;
    while ((wp = waitpid(-(pid_t)pg, NULL, WNOHANG)) > 0) {}
    if (wp == 0) {
        (void)kill(-(pid_t)pg, SIGKILL);
        return 1;
    }
    if (kill(-(pid_t)pg, 0) == 0 || errno != ESRCH) {
        (void)kill(-(pid_t)pg, SIGKILL);
        return 1;
    }
    if (kill((pid_t)pg, 0) == 0 || errno != ESRCH) {
        (void)kill((pid_t)pg, SIGKILL);
        return 1;
    }
#ifdef __APPLE__
    {
        int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_PGRP, (int)pg };
        size_t sz = 0;
        if (sysctl(mib, 4, NULL, &sz, NULL, 0) == 0 && sz > 0) {
            (void)kill(-(pid_t)pg, SIGKILL);
            return 1;
        }
    }
#endif
    return 0;
}

static void btest_cleanup_signal(int sig) {
    // Only async-signal-safe calls (never acquire g_guard_mu here).
    __atomic_store_n(&g_signal_cleaning, 1, __ATOMIC_RELEASE);
    int32_t snap[BTEST_PGID_SLOTS];
    int any_pg = 0;
    for (int i = 0; i < BTEST_PGID_SLOTS; i++) {
        int32_t pg = __atomic_load_n(&g_pgids[i], __ATOMIC_ACQUIRE);
        snap[i] = pg;
        if (pg > 1) {
            any_pg = 1;
            (void)kill(-(pid_t)pg, SIGKILL);
        }
    }
    // Reap direct children in guarded PGIDs and wait synchronously (bounded to 1000 ms)
    // until every member (including grandchildren/zombies) has exited and been reaped
    // so zero survivors remain once btest's own waitpid returns.
    if (any_pg) {
        for (int attempt = 0; attempt < 1000; attempt++) {
            int alive = 0;
            for (int i = 0; i < BTEST_PGID_SLOTS; i++) {
                int32_t cur = __atomic_load_n(&g_pgids[i], __ATOMIC_ACQUIRE);
                if (cur > 1 && snap[i] <= 1) {
                    snap[i] = cur;
                    (void)kill(-(pid_t)cur, SIGKILL);
                }
                int32_t pg = snap[i];
                if (pg <= 1) continue;
                if (btest_pgid_still_present(pg)) {
                    alive = 1;
                }
            }
            if (!alive) break;
            struct timespec nap = { 0, 1000000 };
            (void)nanosleep(&nap, NULL);
        }
    }
    for (int i = 0; i < BTEST_GUARD_SLOTS; i++) {
        if (!g_scratch_used[i]) continue;
        pid_t pid = fork();
        if (pid == 0) {
            execl("/bin/rm", "rm", "-rf", "--", g_scratch[i], (char *)NULL);
            _exit(127);
        }
        int st;
        while (pid > 0 && waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    }
    signal(sig, SIG_DFL);
    sigset_t unblock;
    sigemptyset(&unblock);
    sigaddset(&unblock, sig);
    (void)sigprocmask(SIG_UNBLOCK, &unblock, NULL);
    raise(sig);
    _exit(128 + sig);
}

static void btest_sync_cleanup_signals_locked(void) {
    static const int sigs[3] = {SIGINT, SIGTERM, SIGHUP};
    int used = 0;
    for (int i = 0; i < BTEST_GUARD_SLOTS; i++) {
        if (g_scratch_used[i]) { used = 1; break; }
    }
    if (!used) {
        for (int i = 0; i < BTEST_PGID_SLOTS; i++) {
            if (__atomic_load_n(&g_pgids[i], __ATOMIC_ACQUIRE) > 1) { used = 1; break; }
        }
    }
    for (int k = 0; k < 3; k++) {
        struct sigaction sa;
        if (sigaction(sigs[k], NULL, &sa) != 0) continue;
        // A caller that ignores the signal (`nohup`) keeps it ignored.
        if (used && sa.sa_handler == SIG_DFL) {
            struct sigaction nsa;
            memset(&nsa, 0, sizeof(nsa));
            nsa.sa_handler = btest_cleanup_signal;
            sigemptyset(&nsa.sa_mask);
            sigaddset(&nsa.sa_mask, SIGINT);
            sigaddset(&nsa.sa_mask, SIGTERM);
            sigaddset(&nsa.sa_mask, SIGHUP);
            nsa.sa_flags = 0;
            (void)sigaction(sigs[k], &nsa, NULL);
        } else if (!used && sa.sa_handler == btest_cleanup_signal) {
            (void)signal(sigs[k], SIG_DFL);
        }
    }
}

BTEST_EXPORT void btest_scratch_guard(const unsigned char *p_ptr, size_t p_len, int32_t on) {
    if (p_len == 0 || p_len >= sizeof(g_scratch[0])) return;
    if (!on && __atomic_load_n(&g_signal_cleaning, __ATOMIC_ACQUIRE)) return;
    pthread_mutex_lock(&g_guard_mu);
    for (int i = 0; i < BTEST_GUARD_SLOTS; i++) {
        if (g_scratch_used[i] && !on && strlen(g_scratch[i]) == p_len && memcmp(g_scratch[i], p_ptr, p_len) == 0) {
            g_scratch_used[i] = 0;
        } else if (!g_scratch_used[i] && on) {
            memcpy(g_scratch[i], p_ptr, p_len);
            g_scratch[i][p_len] = '\0';
            g_scratch_used[i] = 1;
            on = 0;
        }
    }
    btest_sync_cleanup_signals_locked();
    pthread_mutex_unlock(&g_guard_mu);
}

BTEST_EXPORT void btest_pgid_guard(int32_t pgid, int32_t on) {
    if (pgid <= 1) return;
    if (!on && __atomic_load_n(&g_signal_cleaning, __ATOMIC_ACQUIRE)) return;
    if (on) {
        (void)setpgid((pid_t)pgid, (pid_t)pgid);
    }
    pthread_mutex_lock(&g_guard_mu);
    if (on) {
        int already = 0;
        for (int i = 0; i < BTEST_PGID_SLOTS; i++) {
            if (__atomic_load_n(&g_pgids[i], __ATOMIC_ACQUIRE) == pgid) { already = 1; break; }
        }
        if (!already) {
            for (int i = 0; i < BTEST_PGID_SLOTS; i++) {
                if (__atomic_load_n(&g_pgids[i], __ATOMIC_ACQUIRE) == 0) {
                    __atomic_store_n(&g_pgids[i], pgid, __ATOMIC_RELEASE);
                    break;
                }
            }
        }
    } else {
        for (int i = 0; i < BTEST_PGID_SLOTS; i++) {
            if (__atomic_load_n(&g_pgids[i], __ATOMIC_ACQUIRE) == pgid) {
                __atomic_store_n(&g_pgids[i], 0, __ATOMIC_RELEASE);
            }
        }
    }
    btest_sync_cleanup_signals_locked();
    pthread_mutex_unlock(&g_guard_mu);
}

BTEST_EXPORT uint64_t btest_sigaction_hash(void) {
    struct sigaction sa_term, sa_hup;
    memset(&sa_term, 0, sizeof(sa_term));
    memset(&sa_hup, 0, sizeof(sa_hup));
    (void)sigaction(SIGTERM, NULL, &sa_term);
    (void)sigaction(SIGHUP, NULL, &sa_hup);

    uint64_t h = 14695981039346656037ULL;
    uintptr_t a = (uintptr_t)sa_term.sa_handler;
    uintptr_t b = (uintptr_t)sa_hup.sa_handler;
    // Ignore meaningless kernel sa_flags when handler is SIG_DFL or SIG_IGN
    uint32_t fa = (sa_term.sa_handler == SIG_DFL || sa_term.sa_handler == SIG_IGN) ? 0u : (uint32_t)sa_term.sa_flags;
    uint32_t fb = (sa_hup.sa_handler == SIG_DFL || sa_hup.sa_handler == SIG_IGN) ? 0u : (uint32_t)sa_hup.sa_flags;
    uint64_t f = ((uint64_t)fa << 32) | (uint64_t)fb;
    h ^= (uint64_t)a; h *= 1099511628211ULL;
    h ^= (uint64_t)b; h *= 1099511628211ULL;
    h ^= f;           h *= 1099511628211ULL;
    return h;
}

#if defined(__APPLE__) || defined(__linux__)

static uint32_t read_u32_le(const unsigned char *p) {
    return ((uint32_t)p[0])
         | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

static void write_u32_le(unsigned char *p, uint32_t v) {
    p[0] = (unsigned char)(v & 0xFFu);
    p[1] = (unsigned char)((v >> 8) & 0xFFu);
    p[2] = (unsigned char)((v >> 16) & 0xFFu);
    p[3] = (unsigned char)((v >> 24) & 0xFFu);
}

static int set_cloexec(int fd) {
    int flags = fcntl(fd, F_GETFD);
    if (flags < 0) return -1;
    return fcntl(fd, F_SETFD, flags | FD_CLOEXEC);
}

static int write_exact(int fd, const void *buf, size_t len) {
    const unsigned char *p = (const unsigned char *)buf;
    size_t done = 0;
    while (done < len) {
        ssize_t n = write(fd, p + done, len - done);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return -1;
        done += (size_t)n;
    }
    return 0;
}

static int read_exact(int fd, void *buf, size_t len) {
    unsigned char *p = (unsigned char *)buf;
    size_t done = 0;
    while (done < len) {
        ssize_t n = read(fd, p + done, len - done);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return -1;
        done += (size_t)n;
    }
    return 0;
}

#endif

#ifdef __APPLE__

static uint64_t read_u64_le(const unsigned char *p) {
    return (uint64_t)read_u32_le(p) | ((uint64_t)read_u32_le(p + 4) << 32);
}

static void set_nosigpipe(int fd) {
    int one = 1;
    (void)setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
}

typedef struct {
    int active;
    uint32_t gen;
    int fd;
    pid_t pid;
} SbWorkerSlot;

typedef struct {
    int active;
    int is_unix;
    int fd;
    uint16_t port;
    char unix_path[108];
} SbListenerSlot;

static SbWorkerSlot g_workers[BTEST_SB_MAX_WORKERS];
static SbListenerSlot g_listeners[BTEST_SB_MAX_LISTENERS];
static pid_t g_owner_pid = 0;
static int g_atexit_registered = 0;

static void btest_sb_drain_listeners(void) {
    for (int i = 0; i < BTEST_SB_MAX_LISTENERS; i++) {
        if (!g_listeners[i].active || g_listeners[i].fd < 0) continue;
        for (;;) {
            int cfd = accept(g_listeners[i].fd, NULL, NULL);
            if (cfd < 0) break;
            close(cfd);
        }
    }
}

static void btest_sb_reap_slot(SbWorkerSlot *slot) {
    if (!slot || !slot->active) return;
    if (slot->fd >= 0) {
        // Send graceful shutdown frame (best-effort) before closing socket.
        unsigned char frame[20];
        write_u32_le(frame, 16u);
        write_u32_le(frame + 4, BTEST_PROBE_SHUTDOWN);
        write_u32_le(frame + 8, 0u);
        write_u32_le(frame + 12, 0u);
        write_u32_le(frame + 16, 0u);
        (void)write_exact(slot->fd, frame, sizeof(frame));
        close(slot->fd);
        slot->fd = -1;
    }
    if (slot->pid > 0) {
        int status = 0;
        while (waitpid(slot->pid, &status, 0) < 0 && errno == EINTR) {}
        slot->pid = 0;
    }
    slot->active = 0;
}

static int32_t btest_sb_pool_close_all(void) {
    int32_t closed = 0;
    for (int i = 0; i < BTEST_SB_MAX_WORKERS; i++) {
        if (g_workers[i].active) {
            btest_sb_reap_slot(&g_workers[i]);
            closed++;
        }
    }
    return closed;
}

static void btest_sb_close_all_listeners(void) {
    for (int i = 0; i < BTEST_SB_MAX_LISTENERS; i++) {
        if (!g_listeners[i].active) continue;
        if (g_listeners[i].fd >= 0) {
            close(g_listeners[i].fd);
            g_listeners[i].fd = -1;
        }
        if (g_listeners[i].is_unix && g_listeners[i].unix_path[0] != '\0') {
            (void)unlink(g_listeners[i].unix_path);
            g_listeners[i].unix_path[0] = '\0';
        }
        g_listeners[i].active = 0;
    }
}

static void btest_sb_atexit_cleanup(void) {
    if (g_owner_pid != 0 && getpid() == g_owner_pid) {
        (void)btest_sb_pool_close_all();
        btest_sb_close_all_listeners();
    }
}

static void btest_sb_ensure_atexit(void) {
    if (!g_atexit_registered) {
        g_owner_pid = getpid();
        (void)atexit(btest_sb_atexit_cleanup);
        g_atexit_registered = 1;
    }
}

static SbWorkerSlot *btest_sb_lookup_handle(int32_t handle_id) {
    if (handle_id < BTEST_SB_MAX_WORKERS) return NULL;
    uint32_t u = (uint32_t)handle_id;
    uint32_t idx = u & (uint32_t)(BTEST_SB_MAX_WORKERS - 1);
    uint32_t gen = u >> 6;
    if (idx >= BTEST_SB_MAX_WORKERS || gen == 0) return NULL;
    SbWorkerSlot *slot = &g_workers[idx];
    if (!slot->active || slot->gen != gen || slot->fd < 0 || slot->pid <= 0) {
        return NULL;
    }
    return slot;
}

static int32_t btest_sb_exec_op_in_child(
    uint32_t probe_op,
    uint32_t arg_u32,
    const char *path1,
    size_t path1_len,
    const char *path2,
    size_t path2_len,
    int devnull_fd
) {
    switch (probe_op) {
    case BTEST_PROBE_OPEN_W: {
        if (path1_len == 0) return BTEST_SB_ERR_INTERNAL;
        int fd = open(path1, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (fd < 0) return errno;
        close(fd);
        return 0;
    }
    case BTEST_PROBE_OPEN_A: {
        if (path1_len == 0) return BTEST_SB_ERR_INTERNAL;
        int fd = open(path1, O_WRONLY | O_CREAT | O_APPEND, 0600);
        if (fd < 0) return errno;
        close(fd);
        return 0;
    }
    case BTEST_PROBE_OPEN_R: {
        if (path1_len == 0) return BTEST_SB_ERR_INTERNAL;
        int fd = open(path1, O_RDONLY);
        if (fd < 0) return errno;
        close(fd);
        return 0;
    }
    case BTEST_PROBE_UNLINK: {
        if (path1_len == 0) return BTEST_SB_ERR_INTERNAL;
        if (unlink(path1) != 0) return errno;
        return 0;
    }
    case BTEST_PROBE_MKDIR: {
        if (path1_len == 0) return BTEST_SB_ERR_INTERNAL;
        if (mkdir(path1, 0700) != 0) return errno;
        return 0;
    }
    case BTEST_PROBE_RENAME: {
        if (path1_len == 0 || path2_len == 0) return BTEST_SB_ERR_INTERNAL;
        if (rename(path1, path2) != 0) return errno;
        return 0;
    }
    case BTEST_PROBE_TCP_CONNECT: {
        if (arg_u32 == 0 || arg_u32 > 65535u) return BTEST_SB_ERR_INTERNAL;
        int sfd = socket(AF_INET, SOCK_STREAM, 0);
        if (sfd < 0) return errno;
        struct sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port = htons((uint16_t)arg_u32);
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        int rc = connect(sfd, (struct sockaddr *)&addr, sizeof(addr));
        int saved = (rc < 0) ? errno : 0;
        close(sfd);
        return saved;
    }
    case BTEST_PROBE_UNIX_CONNECT: {
        struct sockaddr_un addr;
        if (path1_len == 0 || path1_len >= sizeof(addr.sun_path)) return BTEST_SB_ERR_INTERNAL;
        int sfd = socket(AF_UNIX, SOCK_STREAM, 0);
        if (sfd < 0) return errno;
        memset(&addr, 0, sizeof(addr));
        addr.sun_family = AF_UNIX;
        memcpy(addr.sun_path, path1, path1_len);
        addr.sun_path[path1_len] = '\0';
        int rc = connect(sfd, (struct sockaddr *)&addr, (socklen_t)sizeof(addr));
        int saved = (rc < 0) ? errno : 0;
        close(sfd);
        return saved;
    }
    case BTEST_PROBE_EXEC_PROBE: {
        if (path1_len == 0) return BTEST_SB_ERR_INTERNAL;
        posix_spawn_file_actions_t fa;
        posix_spawn_file_actions_t *fa_ptr = NULL;
        if (devnull_fd >= 0 && posix_spawn_file_actions_init(&fa) == 0) {
            (void)posix_spawn_file_actions_adddup2(&fa, devnull_fd, STDIN_FILENO);
            (void)posix_spawn_file_actions_adddup2(&fa, devnull_fd, STDOUT_FILENO);
            (void)posix_spawn_file_actions_adddup2(&fa, devnull_fd, STDERR_FILENO);
            fa_ptr = &fa;
        }
        char *argv[2];
        argv[0] = (char *)path1;
        argv[1] = NULL;
        pid_t cpid = 0;
        int rc = posix_spawn(&cpid, path1, fa_ptr, NULL, argv, environ);
        if (fa_ptr) {
            posix_spawn_file_actions_destroy(&fa);
        }
        if (rc != 0) {
            return rc;
        }
        int status = 0;
        while (waitpid(cpid, &status, 0) < 0 && errno == EINTR) {}
        return 0;
    }
    default:
        return BTEST_SB_ERR_INTERNAL;
    }
}

static void btest_sb_worker_loop(
    int sock_fd,
    const char *profile,
    uint64_t flags,
    const char *const *params_argv,
    uint32_t param_count
) {
    // Close inherited fds from sibling pooled workers and parent listeners.
    for (int i = 0; i < BTEST_SB_MAX_WORKERS; i++) {
        if (g_workers[i].active && g_workers[i].fd >= 0 && g_workers[i].fd != sock_fd) {
            close(g_workers[i].fd);
        }
        g_workers[i].active = 0;
        g_workers[i].fd = -1;
        g_workers[i].pid = 0;
    }
    for (int i = 0; i < BTEST_SB_MAX_LISTENERS; i++) {
        if (g_listeners[i].active && g_listeners[i].fd >= 0 && g_listeners[i].fd != sock_fd) {
            close(g_listeners[i].fd);
        }
        g_listeners[i].active = 0;
        g_listeners[i].fd = -1;
    }

    (void)set_cloexec(sock_fd);
    set_nosigpipe(sock_fd);

    // Open /dev/null BEFORE entering Seatbelt so EXEC_PROBE can dup2 it even under strict profiles,
    // and redirect child stdio away from parent stdout/stderr.
    int devnull_fd = open("/dev/null", O_RDWR);
    if (devnull_fd >= 0) {
        (void)set_cloexec(devnull_fd);
        if (devnull_fd != STDIN_FILENO)  (void)dup2(devnull_fd, STDIN_FILENO);
        if (devnull_fd != STDOUT_FILENO) (void)dup2(devnull_fd, STDOUT_FILENO);
        if (devnull_fd != STDERR_FILENO) (void)dup2(devnull_fd, STDERR_FILENO);
    }

    char *errbuf = NULL;
    int init_rc = 0;
    errno = 0;
    if (param_count > 0) {
        init_rc = sandbox_init_with_parameters(profile, flags, params_argv, &errbuf);
    } else {
        init_rc = sandbox_init(profile, flags, &errbuf);
    }

    int32_t handshake = 0;
    if (init_rc != 0) {
        int saved_errno = errno;
        if ((errbuf && strstr(errbuf, "Operation not permitted") != NULL) ||
            (!errbuf && saved_errno == EPERM)) {
            handshake = BTEST_SB_ERR_NESTED;
        } else {
            handshake = BTEST_SB_ERR_COMPILE;
        }
        if (errbuf) sandbox_free_error(errbuf);
    }

    unsigned char ack[4];
    write_u32_le(ack, (uint32_t)handshake);
    (void)write_exact(sock_fd, ack, sizeof(ack));
    if (handshake != 0) {
        close(sock_fd);
        if (devnull_fd >= 0) close(devnull_fd);
        _exit(0);
    }

    // Persistent request loop over length-prefixed binary frames.
    unsigned char hdr[4];
    unsigned char payload_hdr[16];
    char path1[PATH_MAX];
    char path2[PATH_MAX];

    for (;;) {
        if (read_exact(sock_fd, hdr, sizeof(hdr)) != 0) {
            break;
        }
        uint32_t frame_len = read_u32_le(hdr);
        if (frame_len < 16u || frame_len > BTEST_SB_MAX_FRAME) {
            break;
        }
        if (read_exact(sock_fd, payload_hdr, sizeof(payload_hdr)) != 0) {
            break;
        }
        uint32_t probe_op  = read_u32_le(payload_hdr);
        uint32_t arg_u32   = read_u32_le(payload_hdr + 4);
        uint32_t path1_len = read_u32_le(payload_hdr + 8);
        uint32_t path2_len = read_u32_le(payload_hdr + 12);

        if ((uint64_t)16u + (uint64_t)path1_len + (uint64_t)path2_len != (uint64_t)frame_len) {
            break;
        }
        if (path1_len >= PATH_MAX || path2_len >= PATH_MAX) {
            // Drain oversized payload and report internal error
            size_t rem = (size_t)path1_len + (size_t)path2_len;
            unsigned char sink[256];
            while (rem > 0) {
                size_t chunk = rem > sizeof(sink) ? sizeof(sink) : rem;
                if (read_exact(sock_fd, sink, chunk) != 0) {
                    close(sock_fd);
                    if (devnull_fd >= 0) close(devnull_fd);
                    _exit(0);
                }
                rem -= chunk;
            }
            unsigned char resp[8];
            write_u32_le(resp, 4u);
            write_u32_le(resp + 4, (uint32_t)BTEST_SB_ERR_INTERNAL);
            if (write_exact(sock_fd, resp, sizeof(resp)) != 0) break;
            continue;
        }

        if (path1_len > 0 && read_exact(sock_fd, path1, path1_len) != 0) {
            break;
        }
        path1[path1_len] = '\0';

        if (path2_len > 0 && read_exact(sock_fd, path2, path2_len) != 0) {
            break;
        }
        path2[path2_len] = '\0';

        if (probe_op == BTEST_PROBE_SHUTDOWN) {
            break;
        }

        int32_t res = btest_sb_exec_op_in_child(
            probe_op, arg_u32, path1, path1_len, path2, path2_len, devnull_fd
        );

        unsigned char resp[8];
        write_u32_le(resp, 4u);
        write_u32_le(resp + 4, (uint32_t)res);
        if (write_exact(sock_fd, resp, sizeof(resp)) != 0) {
            break;
        }
    }

    close(sock_fd);
    if (devnull_fd >= 0) close(devnull_fd);
    _exit(0);
}

static int32_t btest_sb_pool_open(
    const unsigned char *profile_ptr, size_t profile_len,
    const unsigned char *cfg_ptr, size_t cfg_len
) {
    if (!profile_ptr || profile_len == 0) {
        return BTEST_SB_ERR_INTERNAL;
    }

    btest_sb_ensure_atexit();

    // Parse open config: [flags: u64 LE, param_count: u32 LE, (klen, key, vlen, val)*]
    uint64_t flags = 0;
    uint32_t param_count = 0;
    char **params_argv = NULL;

    if (cfg_ptr && cfg_len > 0) {
        if (cfg_len < 12) return BTEST_SB_ERR_INTERNAL;
        flags = read_u64_le(cfg_ptr);
        param_count = read_u32_le(cfg_ptr + 8);
        if (param_count > BTEST_SB_MAX_PARAMS) return BTEST_SB_ERR_INTERNAL;
        if (param_count > 0) {
            params_argv = (char **)calloc((size_t)param_count * 2u + 1u, sizeof(char *));
            if (!params_argv) return BTEST_SB_ERR_INTERNAL;

            size_t pos = 12;
            for (uint32_t i = 0; i < param_count; i++) {
                if (pos + 4 > cfg_len) goto fail_params;
                uint32_t klen = read_u32_le(cfg_ptr + pos);
                pos += 4;
                if (pos + klen + 4 > cfg_len) goto fail_params;
                char *kstr = (char *)malloc((size_t)klen + 1u);
                if (!kstr) goto fail_params;
                if (klen > 0) memcpy(kstr, cfg_ptr + pos, klen);
                kstr[klen] = '\0';
                params_argv[i * 2u] = kstr;
                pos += klen;

                uint32_t vlen = read_u32_le(cfg_ptr + pos);
                pos += 4;
                if (pos + vlen > cfg_len) goto fail_params;
                char *vstr = (char *)malloc((size_t)vlen + 1u);
                if (!vstr) goto fail_params;
                if (vlen > 0) memcpy(vstr, cfg_ptr + pos, vlen);
                vstr[vlen] = '\0';
                params_argv[i * 2u + 1u] = vstr;
                pos += vlen;
            }
            if (pos != cfg_len) goto fail_params;
            params_argv[param_count * 2u] = NULL;
        }
    }

    // Find free worker slot
    int slot_idx = -1;
    for (int i = 0; i < BTEST_SB_MAX_WORKERS; i++) {
        if (!g_workers[i].active) {
            slot_idx = i;
            break;
        }
    }
    if (slot_idx < 0) {
        goto fail_params;
    }

    char *profile = (char *)malloc(profile_len + 1u);
    if (!profile) {
        goto fail_params;
    }
    memcpy(profile, profile_ptr, profile_len);
    profile[profile_len] = '\0';

    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) {
        free(profile);
        goto fail_params;
    }
    (void)set_cloexec(sv[0]);
    (void)set_cloexec(sv[1]);
    set_nosigpipe(sv[0]);
    set_nosigpipe(sv[1]);

    pid_t pid = fork();
    if (pid < 0) {
        close(sv[0]);
        close(sv[1]);
        free(profile);
        goto fail_params;
    }

    if (pid == 0) {
        close(sv[0]);
        btest_sb_worker_loop(
            sv[1],
            profile,
            flags,
            (const char *const *)params_argv,
            param_count
        );
        _exit(0);
    }

    // Parent path
    close(sv[1]);
    free(profile);
    if (params_argv) {
        for (uint32_t i = 0; i < param_count * 2u; i++) {
            free(params_argv[i]);
        }
        free(params_argv);
        params_argv = NULL;
    }

    unsigned char ack[4];
    if (read_exact(sv[0], ack, sizeof(ack)) != 0) {
        close(sv[0]);
        int status = 0;
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
        if (WIFSIGNALED(status)) {
            return BTEST_SB_ERR_COMPILE;
        }
        return BTEST_SB_ERR_INTERNAL;
    }

    int32_t init_rc = (int32_t)read_u32_le(ack);
    if (init_rc != 0) {
        close(sv[0]);
        int status = 0;
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
        return init_rc;
    }

    SbWorkerSlot *slot = &g_workers[slot_idx];
    uint32_t next_gen = slot->gen + 1u;
    if (next_gen == 0u || next_gen > 0x00FFFFFFu) next_gen = 1u;
    slot->gen = next_gen;
    slot->fd = sv[0];
    slot->pid = pid;
    slot->active = 1;

    return (int32_t)((slot->gen << 6) | (uint32_t)slot_idx);

fail_params:
    if (params_argv) {
        for (uint32_t i = 0; i < param_count * 2u; i++) {
            free(params_argv[i]);
        }
        free(params_argv);
    }
    return BTEST_SB_ERR_INTERNAL;
}

static int32_t btest_sb_pool_probe(
    const unsigned char *req_ptr, size_t req_len,
    const unsigned char *path2_ptr, size_t path2_len
) {
    if (!req_ptr || req_len < 12) return BTEST_SB_ERR_INTERNAL;
    int32_t handle_id = (int32_t)read_u32_le(req_ptr);
    uint32_t probe_op = read_u32_le(req_ptr + 4);
    uint32_t arg_u32  = read_u32_le(req_ptr + 8);
    size_t path1_len  = req_len - 12u;
    const unsigned char *path1_ptr = req_ptr + 12u;

    if (probe_op == BTEST_PROBE_SHUTDOWN || probe_op > BTEST_PROBE_EXEC_PROBE) {
        return BTEST_SB_ERR_INTERNAL;
    }
    if (path1_len >= PATH_MAX || path2_len >= PATH_MAX) {
        return BTEST_SB_ERR_INTERNAL;
    }

    SbWorkerSlot *slot = btest_sb_lookup_handle(handle_id);
    if (!slot) return BTEST_SB_ERR_INTERNAL;

    if (probe_op == BTEST_PROBE_TCP_CONNECT || probe_op == BTEST_PROBE_UNIX_CONNECT) {
        btest_sb_drain_listeners();
    }

    uint32_t frame_len = (uint32_t)(16u + path1_len + path2_len);
    if (frame_len > BTEST_SB_MAX_FRAME) return BTEST_SB_ERR_INTERNAL;

    unsigned char hdr[20];
    write_u32_le(hdr, frame_len);
    write_u32_le(hdr + 4, probe_op);
    write_u32_le(hdr + 8, arg_u32);
    write_u32_le(hdr + 12, (uint32_t)path1_len);
    write_u32_le(hdr + 16, (uint32_t)path2_len);

    if (write_exact(slot->fd, hdr, sizeof(hdr)) != 0) {
        btest_sb_reap_slot(slot);
        return BTEST_SB_ERR_INTERNAL;
    }
    if (path1_len > 0 && write_exact(slot->fd, path1_ptr, path1_len) != 0) {
        btest_sb_reap_slot(slot);
        return BTEST_SB_ERR_INTERNAL;
    }
    if (path2_len > 0 && write_exact(slot->fd, path2_ptr, path2_len) != 0) {
        btest_sb_reap_slot(slot);
        return BTEST_SB_ERR_INTERNAL;
    }

    unsigned char resp[8];
    if (read_exact(slot->fd, resp, sizeof(resp)) != 0) {
        btest_sb_reap_slot(slot);
        return BTEST_SB_ERR_INTERNAL;
    }
    uint32_t resp_len = read_u32_le(resp);
    if (resp_len != 4u) {
        btest_sb_reap_slot(slot);
        return BTEST_SB_ERR_INTERNAL;
    }
    int32_t result = (int32_t)read_u32_le(resp + 4);

    if (probe_op == BTEST_PROBE_TCP_CONNECT || probe_op == BTEST_PROBE_UNIX_CONNECT) {
        btest_sb_drain_listeners();
    }
    return result;
}

static int32_t btest_sb_pool_close(const unsigned char *arg_ptr, size_t arg_len) {
    if (!arg_ptr || arg_len < 4) return BTEST_SB_ERR_INTERNAL;
    int32_t handle_id = (int32_t)read_u32_le(arg_ptr);
    SbWorkerSlot *slot = btest_sb_lookup_handle(handle_id);
    if (!slot) return BTEST_SB_ERR_INTERNAL;
    btest_sb_reap_slot(slot);
    return 0;
}

static int32_t btest_sb_pool_alive_count(void) {
    int32_t count = 0;
    for (int i = 0; i < BTEST_SB_MAX_WORKERS; i++) {
        if (!g_workers[i].active) continue;
        // Non-blocking check in case a child exited unexpectedly
        int status = 0;
        pid_t w = waitpid(g_workers[i].pid, &status, WNOHANG);
        if (w == g_workers[i].pid) {
            if (g_workers[i].fd >= 0) close(g_workers[i].fd);
            g_workers[i].fd = -1;
            g_workers[i].pid = 0;
            g_workers[i].active = 0;
            continue;
        }
        count++;
    }
    return count;
}

static int32_t btest_sb_pool_child_pid(const unsigned char *arg_ptr, size_t arg_len) {
    if (!arg_ptr || arg_len < 4) return BTEST_SB_ERR_INTERNAL;
    int32_t handle_id = (int32_t)read_u32_le(arg_ptr);
    SbWorkerSlot *slot = btest_sb_lookup_handle(handle_id);
    if (!slot) return BTEST_SB_ERR_INTERNAL;
    int status = 0;
    pid_t w = waitpid(slot->pid, &status, WNOHANG);
    if (w == slot->pid) {
        if (slot->fd >= 0) close(slot->fd);
        slot->fd = -1;
        slot->pid = 0;
        slot->active = 0;
        return BTEST_SB_ERR_INTERNAL;
    }
    return (int32_t)slot->pid;
}

static int32_t btest_sb_tcp_listen_start(void) {
    btest_sb_ensure_atexit();
    int slot_idx = -1;
    for (int i = 0; i < BTEST_SB_MAX_LISTENERS; i++) {
        if (!g_listeners[i].active) {
            slot_idx = i;
            break;
        }
    }
    if (slot_idx < 0) return BTEST_SB_ERR_INTERNAL;

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return BTEST_SB_ERR_INTERNAL;
    (void)set_cloexec(fd);
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl >= 0) (void)fcntl(fd, F_SETFL, fl | O_NONBLOCK);

    int one = 1;
    (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(fd, 128) != 0) {
        close(fd);
        return BTEST_SB_ERR_INTERNAL;
    }

    socklen_t alen = sizeof(addr);
    if (getsockname(fd, (struct sockaddr *)&addr, &alen) != 0) {
        close(fd);
        return BTEST_SB_ERR_INTERNAL;
    }
    uint16_t port = ntohs(addr.sin_port);
    g_listeners[slot_idx].active = 1;
    g_listeners[slot_idx].is_unix = 0;
    g_listeners[slot_idx].fd = fd;
    g_listeners[slot_idx].port = port;
    g_listeners[slot_idx].unix_path[0] = '\0';
    return (int32_t)port;
}

static int32_t btest_sb_tcp_listen_stop(const unsigned char *arg_ptr, size_t arg_len) {
    if (!arg_ptr || arg_len < 4) return BTEST_SB_ERR_INTERNAL;
    uint32_t port = read_u32_le(arg_ptr);
    for (int i = 0; i < BTEST_SB_MAX_LISTENERS; i++) {
        if (g_listeners[i].active && !g_listeners[i].is_unix && g_listeners[i].port == (uint16_t)port) {
            close(g_listeners[i].fd);
            g_listeners[i].fd = -1;
            g_listeners[i].port = 0;
            g_listeners[i].active = 0;
            return 0;
        }
    }
    return BTEST_SB_ERR_INTERNAL;
}

static int32_t btest_sb_unix_listen_start(const unsigned char *path_ptr, size_t path_len) {
    btest_sb_ensure_atexit();
    struct sockaddr_un addr;
    if (!path_ptr || path_len == 0 || path_len >= sizeof(addr.sun_path)) {
        return BTEST_SB_ERR_INTERNAL;
    }
    int slot_idx = -1;
    for (int i = 0; i < BTEST_SB_MAX_LISTENERS; i++) {
        if (!g_listeners[i].active) {
            slot_idx = i;
            break;
        }
    }
    if (slot_idx < 0) return BTEST_SB_ERR_INTERNAL;

    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return BTEST_SB_ERR_INTERNAL;
    (void)set_cloexec(fd);
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl >= 0) (void)fcntl(fd, F_SETFL, fl | O_NONBLOCK);

    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    memcpy(addr.sun_path, path_ptr, path_len);
    addr.sun_path[path_len] = '\0';
    (void)unlink(addr.sun_path);

    if (bind(fd, (struct sockaddr *)&addr, (socklen_t)sizeof(addr)) != 0 || listen(fd, 128) != 0) {
        close(fd);
        return BTEST_SB_ERR_INTERNAL;
    }

    g_listeners[slot_idx].active = 1;
    g_listeners[slot_idx].is_unix = 1;
    g_listeners[slot_idx].fd = fd;
    g_listeners[slot_idx].port = 0;
    memcpy(g_listeners[slot_idx].unix_path, addr.sun_path, path_len + 1u);
    return (int32_t)(slot_idx + 1);
}

static int32_t btest_sb_unix_listen_stop(const unsigned char *arg_ptr, size_t arg_len) {
    if (!arg_ptr || arg_len < 4) return BTEST_SB_ERR_INTERNAL;
    int32_t slot = (int32_t)read_u32_le(arg_ptr);
    int idx = slot - 1;
    if (idx < 0 || idx >= BTEST_SB_MAX_LISTENERS || !g_listeners[idx].active || !g_listeners[idx].is_unix) {
        return BTEST_SB_ERR_INTERNAL;
    }
    close(g_listeners[idx].fd);
    g_listeners[idx].fd = -1;
    if (g_listeners[idx].unix_path[0] != '\0') {
        (void)unlink(g_listeners[idx].unix_path);
        g_listeners[idx].unix_path[0] = '\0';
    }
    g_listeners[idx].active = 0;
    return 0;
}

#endif // __APPLE__

// Legacy op: 0 = write (O_WRONLY|O_CREAT|O_TRUNC), 1 = read (O_RDONLY), 2 = unlink
// Pool/listener ops: 100..114 (multiplexed cleanly through the same registered FFI symbol)
// Returns:
//   0      = kernel allowed syscall (or control op ok)
//   > 0    = exact kernel errno (e.g. 1 == EPERM, 13 == EACCES, 2 == ENOENT) or pool handle/pid/port
//   -2     = nested sandbox refused (caller already inside Seatbelt)
//   -3     = invalid profile / sandbox_init error
//   -1     = fork/pipe/IPC/arg failure
//   -99    = unsupported OS (non-Darwin)
BTEST_EXPORT int32_t btest_seatbelt_probe(
    const unsigned char *profile_ptr, size_t profile_len,
    const unsigned char *target_ptr, size_t target_len,
    int32_t op
) {
#ifndef __APPLE__
    (void)profile_ptr; (void)profile_len; (void)target_ptr; (void)target_len; (void)op;
    return BTEST_SB_ERR_NON_DARWIN;
#else
    switch (op) {
    case BTEST_OP_POOL_OPEN:
        return btest_sb_pool_open(profile_ptr, profile_len, target_ptr, target_len);
    case BTEST_OP_POOL_PROBE:
        return btest_sb_pool_probe(profile_ptr, profile_len, target_ptr, target_len);
    case BTEST_OP_POOL_CLOSE:
        return btest_sb_pool_close(profile_ptr, profile_len);
    case BTEST_OP_POOL_CLOSE_ALL:
        return btest_sb_pool_close_all();
    case BTEST_OP_POOL_ALIVE_COUNT:
        return btest_sb_pool_alive_count();
    case BTEST_OP_POOL_CHILD_PID:
        return btest_sb_pool_child_pid(profile_ptr, profile_len);
    case BTEST_OP_TCP_LISTEN_START:
        return btest_sb_tcp_listen_start();
    case BTEST_OP_TCP_LISTEN_STOP:
        return btest_sb_tcp_listen_stop(profile_ptr, profile_len);
    case BTEST_OP_UNIX_LISTEN_START:
        return btest_sb_unix_listen_start(profile_ptr, profile_len);
    case BTEST_OP_UNIX_LISTEN_STOP:
        return btest_sb_unix_listen_stop(profile_ptr, profile_len);
    case BTEST_OP_LISTEN_DRAIN:
        btest_sb_drain_listeners();
        return 0;
    default:
        break;
    }

    if (!profile_ptr || profile_len == 0 || !target_ptr || target_len == 0 || target_len >= PATH_MAX) {
        return BTEST_SB_ERR_INTERNAL;
    }
    char *profile = (char *)malloc(profile_len + 1);
    if (!profile) return BTEST_SB_ERR_INTERNAL;
    memcpy(profile, profile_ptr, profile_len);
    profile[profile_len] = '\0';

    char target[PATH_MAX];
    memcpy(target, target_ptr, target_len);
    target[target_len] = '\0';

    int pfd[2];
    if (pipe(pfd) != 0) {
        free(profile);
        return BTEST_SB_ERR_INTERNAL;
    }
    (void)set_cloexec(pfd[0]);
    (void)set_cloexec(pfd[1]);

    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]);
        close(pfd[1]);
        free(profile);
        return BTEST_SB_ERR_INTERNAL;
    }

    if (pid == 0) {
        close(pfd[0]);
        char *errbuf = NULL;
        int32_t code = 0;
        if (sandbox_init(profile, 0, &errbuf) != 0) {
            if (errbuf && strstr(errbuf, "Operation not permitted") != NULL) {
                code = BTEST_SB_ERR_NESTED;
            } else {
                code = BTEST_SB_ERR_COMPILE;
            }
            if (errbuf) sandbox_free_error(errbuf);
        } else {
            if (op == BTEST_LEGACY_OPEN_W) {
                int fd = open(target, O_WRONLY | O_CREAT | O_TRUNC, 0600);
                if (fd < 0) {
                    code = errno;
                } else {
                    close(fd);
                    code = 0;
                }
            } else if (op == BTEST_LEGACY_OPEN_R) {
                int fd = open(target, O_RDONLY);
                if (fd < 0) {
                    code = errno;
                } else {
                    close(fd);
                    code = 0;
                }
            } else if (op == BTEST_LEGACY_UNLINK) {
                if (unlink(target) != 0) {
                    code = errno;
                } else {
                    code = 0;
                }
            } else {
                code = BTEST_SB_ERR_INTERNAL;
            }
        }
        (void)write(pfd[1], &code, sizeof(code));
        close(pfd[1]);
        _exit(0);
    }

    close(pfd[1]);
    free(profile);
    int32_t result = BTEST_SB_ERR_INTERNAL;
    ssize_t n = read(pfd[0], &result, sizeof(result));
    close(pfd[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    if (n != (ssize_t)sizeof(result)) return BTEST_SB_ERR_INTERNAL;
    return result;
#endif
}

#ifdef __linux__

typedef struct {
    int active;
    uint32_t gen;
    int fd;
    pid_t pid;
} BwrapWorkerSlot;

static BwrapWorkerSlot g_bwrap_workers[BTEST_BWRAP_MAX_WORKERS];
static int g_bwrap_atexit_registered = 0;

static void btest_bwrap_reap_slot(BwrapWorkerSlot *slot) {
    if (!slot || !slot->active) return;
    if (slot->fd >= 0) {
        unsigned char msg[20];
        write_u32_le(msg, 16u);
        write_u32_le(msg + 4, BTEST_PROBE_SHUTDOWN);
        write_u32_le(msg + 8, 0u);
        write_u32_le(msg + 12, 0u);
        write_u32_le(msg + 16, 0u);
        (void)write_exact(slot->fd, msg, sizeof(msg));
        close(slot->fd);
        slot->fd = -1;
    }
    if (slot->pid > 0) {
        int status = 0;
        pid_t w = waitpid(slot->pid, &status, WNOHANG);
        if (w == 0) {
            (void)kill(slot->pid, SIGKILL);
            while (waitpid(slot->pid, &status, 0) < 0 && errno == EINTR) {}
        }
        slot->pid = 0;
    }
    slot->active = 0;
}

static int32_t btest_bwrap_pool_close_all(void) {
    for (int i = 0; i < BTEST_BWRAP_MAX_WORKERS; i++) {
        if (g_bwrap_workers[i].active) {
            btest_bwrap_reap_slot(&g_bwrap_workers[i]);
        }
    }
    return 0;
}

static void btest_bwrap_atexit_cleanup(void) {
    (void)btest_bwrap_pool_close_all();
}

static void btest_bwrap_ensure_atexit(void) {
    if (!g_bwrap_atexit_registered) {
        g_bwrap_atexit_registered = 1;
        (void)atexit(btest_bwrap_atexit_cleanup);
    }
}

static BwrapWorkerSlot *btest_bwrap_lookup(int32_t handle_id) {
    if (handle_id <= 0) return NULL;
    uint32_t raw = (uint32_t)handle_id;
    uint32_t idx = raw & 0x3Fu;
    uint32_t gen = raw >> 6;
    if (idx >= BTEST_BWRAP_MAX_WORKERS || gen == 0) return NULL;
    BwrapWorkerSlot *slot = &g_bwrap_workers[idx];
    if (!slot->active || slot->gen != gen || slot->fd < 0) return NULL;
    return slot;
}

static int btest_bwrap_write_proc_file(const char *path, const char *content) {
    int fd = open(path, O_WRONLY);
    if (fd < 0) return -1;
    size_t len = strlen(content);
    ssize_t w = write(fd, content, len);
    close(fd);
    return (w == (ssize_t)len) ? 0 : -1;
}

static int32_t btest_bwrap_exec_op(
    uint32_t op, uint32_t arg_u32, const char *p1, const char *p2
) {
    (void)arg_u32;
    switch (op) {
    case BTEST_PROBE_OPEN_W: {
        int fd = open(p1, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
        if (fd < 0) return errno;
        close(fd);
        return 0;
    }
    case BTEST_PROBE_OPEN_A: {
        int fd = open(p1, O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW, 0600);
        if (fd < 0) return errno;
        close(fd);
        return 0;
    }
    case BTEST_PROBE_OPEN_R: {
        int fd = open(p1, O_RDONLY | O_NOFOLLOW);
        if (fd < 0) return errno;
        close(fd);
        return 0;
    }
    case BTEST_PROBE_UNLINK:
        return (unlink(p1) != 0) ? errno : 0;
    case BTEST_PROBE_MKDIR:
        return (mkdir(p1, 0700) != 0) ? errno : 0;
    case BTEST_PROBE_RENAME:
        return (rename(p1, p2) != 0) ? errno : 0;
    case BTEST_PROBE_TCP_CONNECT: {
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) return errno;
        struct sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = htons((uint16_t)(arg_u32 & 0xFFFFu));
        int rc = (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) ? errno : 0;
        close(fd);
        return rc;
    }
    default:
        return BTEST_BWRAP_ERR_INTERNAL;
    }
}

static void btest_bwrap_serve_fd(int sock_fd) {
    unsigned char hdr[4];
    unsigned char phdr[16];
    char p1[PATH_MAX];
    char p2[PATH_MAX];
    for (;;) {
        if (read_exact(sock_fd, hdr, sizeof(hdr)) != 0) break;
        uint32_t flen = read_u32_le(hdr);
        if (flen < 16u || flen > BTEST_SB_MAX_FRAME) break;
        if (read_exact(sock_fd, phdr, sizeof(phdr)) != 0) break;
        uint32_t pop = read_u32_le(phdr);
        uint32_t arg = read_u32_le(phdr + 4);
        uint32_t l1  = read_u32_le(phdr + 8);
        uint32_t l2  = read_u32_le(phdr + 12);
        if ((uint64_t)16u + (uint64_t)l1 + (uint64_t)l2 != (uint64_t)flen) break;
        if (l1 >= PATH_MAX || l2 >= PATH_MAX) break;
        if (l1 > 0 && read_exact(sock_fd, p1, l1) != 0) break;
        p1[l1] = '\0';
        if (l2 > 0 && read_exact(sock_fd, p2, l2) != 0) break;
        p2[l2] = '\0';
        if (pop == BTEST_PROBE_SHUTDOWN) break;

        int32_t res = btest_bwrap_exec_op(pop, arg, p1, p2);
        unsigned char resp[8];
        write_u32_le(resp, 4u);
        write_u32_le(resp + 4, (uint32_t)res);
        if (write_exact(sock_fd, resp, sizeof(resp)) != 0) break;
    }
    close(sock_fd);
    _exit(0);
}

// Persistent micro-worker entrypoint when launched via `/usr/bin/bwrap` (e.g. Ubuntu 24.04 AppArmor
// where bare unshare(CLONE_NEWUSER) returns EPERM but `/usr/bin/bwrap` is permitted by AppArmor).
__attribute__((constructor))
static void btest_bwrap_worker_ctor(void) {
    const char *fd_env = getenv("BTEST_BWRAP_WORKER_FD");
    if (!fd_env || !fd_env[0]) return;
    int fd = atoi(fd_env);
    unsetenv("BTEST_BWRAP_WORKER_FD");
    if (fd < 3) _exit(1);
    unsigned char ack[4];
    write_u32_le(ack, 0u);
    if (write_exact(fd, ack, sizeof(ack)) != 0) {
        close(fd);
        _exit(1);
    }
    btest_bwrap_serve_fd(fd);
}

static void btest_bwrap_exec_via_binary(
    int sock_fd,
    const unsigned char *plan_buf,
    size_t plan_len,
    const char *self_exe
) {
    if (!plan_buf || plan_len < 20 || !self_exe || !self_exe[0]) _exit(1);
    size_t pos = 0;
    uint32_t flags = read_u32_le(plan_buf + pos); pos += 4;
    uint32_t cwd_len = read_u32_le(plan_buf + pos); pos += 4;
    if (cwd_len >= PATH_MAX || pos + cwd_len + 4 > plan_len) _exit(1);
    char *cwd = (char *)malloc(cwd_len + 1u);
    if (!cwd) _exit(1);
    if (cwd_len > 0) memcpy(cwd, plan_buf + pos, cwd_len);
    cwd[cwd_len] = '\0';
    pos += cwd_len;

    // Max argv entries: base(8) + ro(3*128) + rw(3*128) + tmpfs(2*128) + flags(12) + cmd(4)
    const size_t max_argv = 1088u;
    char **argv = (char **)calloc(max_argv, sizeof(char *));
    if (!argv) _exit(1);
    size_t argc = 0;
    argv[argc++] = (char *)"/usr/bin/bwrap";
    argv[argc++] = (char *)"--die-with-parent";
    argv[argc++] = (char *)"--bind";
    argv[argc++] = (char *)"/";
    argv[argc++] = (char *)"/";

    if (flags & 1u) {
        argv[argc++] = (char *)"--unshare-net";
    }
    if (flags & 2u) {
        argv[argc++] = (char *)"--unshare-pid";
    }

    // ro_binds
    uint32_t ro_count = read_u32_le(plan_buf + pos); pos += 4;
    if (ro_count > BTEST_BWRAP_MAX_MOUNTS) _exit(1);
    for (uint32_t i = 0; i < ro_count; i++) {
        if (pos + 4 > plan_len) _exit(1);
        uint32_t slen = read_u32_le(plan_buf + pos); pos += 4;
        if (slen >= PATH_MAX || pos + slen + 4 > plan_len) _exit(1);
        char *src = (char *)malloc(slen + 1u);
        if (!src) _exit(1);
        memcpy(src, plan_buf + pos, slen); src[slen] = '\0'; pos += slen;
        uint32_t dlen = read_u32_le(plan_buf + pos); pos += 4;
        if (dlen >= PATH_MAX || pos + dlen > plan_len) _exit(1);
        char *dst = (char *)malloc(dlen + 1u);
        if (!dst) _exit(1);
        memcpy(dst, plan_buf + pos, dlen); dst[dlen] = '\0'; pos += dlen;
        if (argc + 3 >= max_argv) _exit(1);
        argv[argc++] = (char *)"--ro-bind";
        argv[argc++] = src;
        argv[argc++] = dst;
    }

    // rw_binds
    if (pos + 4 <= plan_len) {
        uint32_t rw_count = read_u32_le(plan_buf + pos); pos += 4;
        if (rw_count > BTEST_BWRAP_MAX_MOUNTS) _exit(1);
        for (uint32_t i = 0; i < rw_count; i++) {
            if (pos + 4 > plan_len) _exit(1);
            uint32_t slen = read_u32_le(plan_buf + pos); pos += 4;
            if (slen >= PATH_MAX || pos + slen + 4 > plan_len) _exit(1);
            char *src = (char *)malloc(slen + 1u);
            if (!src) _exit(1);
            memcpy(src, plan_buf + pos, slen); src[slen] = '\0'; pos += slen;
            uint32_t dlen = read_u32_le(plan_buf + pos); pos += 4;
            if (dlen >= PATH_MAX || pos + dlen > plan_len) _exit(1);
            char *dst = (char *)malloc(dlen + 1u);
            if (!dst) _exit(1);
            memcpy(dst, plan_buf + pos, dlen); dst[dlen] = '\0'; pos += dlen;
            if (argc + 3 >= max_argv) _exit(1);
            argv[argc++] = (char *)"--bind";
            argv[argc++] = src;
            argv[argc++] = dst;
        }
    }

    // tmpfs mounts
    if (pos + 4 <= plan_len) {
        uint32_t tf_count = read_u32_le(plan_buf + pos); pos += 4;
        if (tf_count > BTEST_BWRAP_MAX_MOUNTS) _exit(1);
        for (uint32_t i = 0; i < tf_count; i++) {
            if (pos + 4 > plan_len) _exit(1);
            uint32_t plen = read_u32_le(plan_buf + pos); pos += 4;
            if (plen >= PATH_MAX || pos + plen > plan_len) _exit(1);
            char *tp = (char *)malloc(plen + 1u);
            if (!tp) _exit(1);
            memcpy(tp, plan_buf + pos, plen); tp[plen] = '\0'; pos += plen;
            if (argc + 2 >= max_argv) _exit(1);
            argv[argc++] = (char *)"--tmpfs";
            argv[argc++] = tp;
        }
    }

    if (cwd_len > 0 && argc + 2 < max_argv) {
        argv[argc++] = (char *)"--chdir";
        argv[argc++] = cwd;
    }

    // Move sock_fd to a dedicated high FD (63) without FD_CLOEXEC so it survives execv("/usr/bin/bwrap")
    // cleanly without colliding with low FDs.
    int target_fd = 63;
    if (sock_fd != target_fd) {
        if (dup2(sock_fd, target_fd) < 0) _exit(1);
        close(sock_fd);
        sock_fd = target_fd;
    }
    int fl = fcntl(sock_fd, F_GETFD);
    if (fl >= 0) (void)fcntl(sock_fd, F_SETFD, fl & ~FD_CLOEXEC);

    char fd_str[32];
    snprintf(fd_str, sizeof(fd_str), "%d", sock_fd);
    if (argc + 5 >= max_argv) _exit(1);
    argv[argc++] = (char *)"--setenv";
    argv[argc++] = (char *)"BTEST_BWRAP_WORKER_FD";
    argv[argc++] = fd_str;
    argv[argc++] = (char *)"--";
    argv[argc++] = (char *)self_exe;
    argv[argc] = NULL;

    // Silence bwrap stderr noise if it fails; parent reads EOF on sock_fd
    int devnull = open("/dev/null", O_WRONLY);
    if (devnull >= 0) {
        (void)dup2(devnull, STDERR_FILENO);
        if (devnull > 2) close(devnull);
    }

    execv("/usr/bin/bwrap", argv);
    _exit(127);
}

static void btest_bwrap_worker_loop(
    int sock_fd,
    const unsigned char *plan_buf,
    size_t plan_len,
    uid_t orig_uid,
    gid_t orig_gid
) {
    // Parse serialized plan:
    // [flags: u32 (bit0=unshare_net, bit1=unshare_pid)]
    // [cwd_len: u32][cwd bytes]
    // [ro_count: u32] (src_len, src, dst_len, dst)*
    // [rw_count: u32] (src_len, src, dst_len, dst)*
    // [tmpfs_count: u32] (path_len, path)*
    int32_t handshake = 0;
    if (!plan_buf || plan_len < 20) {
        handshake = BTEST_BWRAP_ERR_INTERNAL;
    } else {
        size_t pos = 0;
        uint32_t flags = read_u32_le(plan_buf + pos); pos += 4;
        uint32_t cwd_len = read_u32_le(plan_buf + pos); pos += 4;
        char cwd[PATH_MAX];
        if (cwd_len >= PATH_MAX || pos + cwd_len + 4 > plan_len) {
            handshake = BTEST_BWRAP_ERR_INTERNAL;
        } else {
            if (cwd_len > 0) memcpy(cwd, plan_buf + pos, cwd_len);
            cwd[cwd_len] = '\0';
            pos += cwd_len;

            int ns_flags = CLONE_NEWUSER | CLONE_NEWNS;
            if (flags & 1u) ns_flags |= CLONE_NEWNET;
            if (unshare(ns_flags) != 0) {
                handshake = BTEST_BWRAP_ERR_NO_USERNS;
            } else {
                char map_buf[128];
                (void)btest_bwrap_write_proc_file("/proc/self/setgroups", "deny\n");
                snprintf(map_buf, sizeof(map_buf), "%u %u 1\n", (unsigned)orig_uid, (unsigned)orig_uid);
                (void)btest_bwrap_write_proc_file("/proc/self/uid_map", map_buf);
                snprintf(map_buf, sizeof(map_buf), "%u %u 1\n", (unsigned)orig_gid, (unsigned)orig_gid);
                (void)btest_bwrap_write_proc_file("/proc/self/gid_map", map_buf);
                (void)mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL);

                // Apply ro_binds
                uint32_t ro_count = read_u32_le(plan_buf + pos); pos += 4;
                if (ro_count > BTEST_BWRAP_MAX_MOUNTS) handshake = BTEST_BWRAP_ERR_INTERNAL;
                for (uint32_t i = 0; handshake == 0 && i < ro_count; i++) {
                    if (pos + 4 > plan_len) { handshake = BTEST_BWRAP_ERR_INTERNAL; break; }
                    uint32_t slen = read_u32_le(plan_buf + pos); pos += 4;
                    if (slen >= PATH_MAX || pos + slen + 4 > plan_len) { handshake = BTEST_BWRAP_ERR_INTERNAL; break; }
                    char src[PATH_MAX]; memcpy(src, plan_buf + pos, slen); src[slen] = '\0'; pos += slen;
                    uint32_t dlen = read_u32_le(plan_buf + pos); pos += 4;
                    if (dlen >= PATH_MAX || pos + dlen > plan_len) { handshake = BTEST_BWRAP_ERR_INTERNAL; break; }
                    char dst[PATH_MAX]; memcpy(dst, plan_buf + pos, dlen); dst[dlen] = '\0'; pos += dlen;
                    if (mount(src, dst, NULL, MS_BIND | MS_REC, NULL) != 0 ||
                        mount(NULL, dst, NULL, MS_BIND | MS_REMOUNT | MS_RDONLY | MS_REC, NULL) != 0) {
                        handshake = BTEST_BWRAP_ERR_MOUNT;
                    }
                }
                // Apply rw_binds
                if (handshake == 0 && pos + 4 <= plan_len) {
                    uint32_t rw_count = read_u32_le(plan_buf + pos); pos += 4;
                    if (rw_count > BTEST_BWRAP_MAX_MOUNTS) handshake = BTEST_BWRAP_ERR_INTERNAL;
                    for (uint32_t i = 0; handshake == 0 && i < rw_count; i++) {
                        if (pos + 4 > plan_len) { handshake = BTEST_BWRAP_ERR_INTERNAL; break; }
                        uint32_t slen = read_u32_le(plan_buf + pos); pos += 4;
                        if (slen >= PATH_MAX || pos + slen + 4 > plan_len) { handshake = BTEST_BWRAP_ERR_INTERNAL; break; }
                        char src[PATH_MAX]; memcpy(src, plan_buf + pos, slen); src[slen] = '\0'; pos += slen;
                        uint32_t dlen = read_u32_le(plan_buf + pos); pos += 4;
                        if (dlen >= PATH_MAX || pos + dlen > plan_len) { handshake = BTEST_BWRAP_ERR_INTERNAL; break; }
                        char dst[PATH_MAX]; memcpy(dst, plan_buf + pos, dlen); dst[dlen] = '\0'; pos += dlen;
                        if (mount(src, dst, NULL, MS_BIND | MS_REC, NULL) != 0) {
                            handshake = BTEST_BWRAP_ERR_MOUNT;
                        }
                    }
                }
                // Apply tmpfs mounts
                if (handshake == 0 && pos + 4 <= plan_len) {
                    uint32_t tf_count = read_u32_le(plan_buf + pos); pos += 4;
                    if (tf_count > BTEST_BWRAP_MAX_MOUNTS) handshake = BTEST_BWRAP_ERR_INTERNAL;
                    for (uint32_t i = 0; handshake == 0 && i < tf_count; i++) {
                        if (pos + 4 > plan_len) { handshake = BTEST_BWRAP_ERR_INTERNAL; break; }
                        uint32_t plen = read_u32_le(plan_buf + pos); pos += 4;
                        if (plen >= PATH_MAX || pos + plen > plan_len) { handshake = BTEST_BWRAP_ERR_INTERNAL; break; }
                        char tp[PATH_MAX]; memcpy(tp, plan_buf + pos, plen); tp[plen] = '\0'; pos += plen;
                        if (mount("tmpfs", tp, "tmpfs", MS_NOSUID | MS_NODEV, NULL) != 0) {
                            handshake = BTEST_BWRAP_ERR_MOUNT;
                        }
                    }
                }
                if (handshake == 0 && cwd_len > 0) {
                    (void)chdir(cwd);
                }
            }
        }
    }

    unsigned char ack[4];
    write_u32_le(ack, (uint32_t)handshake);
    (void)write_exact(sock_fd, ack, sizeof(ack));
    if (handshake != 0) {
        close(sock_fd);
        _exit(0);
    }

    btest_bwrap_serve_fd(sock_fd);
}

static int32_t btest_bwrap_pool_open_via_bwrap(int slot_idx, const unsigned char *plan_ptr, size_t plan_len) {
    if (access("/usr/bin/bwrap", X_OK) != 0) return BTEST_BWRAP_ERR_NO_USERNS;
    char self_exe[PATH_MAX];
    ssize_t elen = readlink("/proc/self/exe", self_exe, sizeof(self_exe) - 1u);
    if (elen <= 0 || (size_t)elen >= sizeof(self_exe)) return BTEST_BWRAP_ERR_INTERNAL;
    self_exe[elen] = '\0';

    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) return BTEST_BWRAP_ERR_INTERNAL;
    (void)set_cloexec(sv[0]);

    pid_t pid = fork();
    if (pid < 0) {
        close(sv[0]); close(sv[1]);
        return BTEST_BWRAP_ERR_INTERNAL;
    }
    if (pid == 0) {
        close(sv[0]);
        btest_bwrap_exec_via_binary(sv[1], plan_ptr, plan_len, self_exe);
        _exit(127);
    }
    close(sv[1]);
    unsigned char ack[4];
    if (read_exact(sv[0], ack, sizeof(ack)) != 0) {
        close(sv[0]);
        int st = 0;
        while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
        return BTEST_BWRAP_ERR_NO_USERNS;
    }
    int32_t init_rc = (int32_t)read_u32_le(ack);
    if (init_rc != 0) {
        close(sv[0]);
        int st = 0;
        while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
        return init_rc;
    }
    BwrapWorkerSlot *slot = &g_bwrap_workers[slot_idx];
    uint32_t next_gen = slot->gen + 1u;
    if (next_gen == 0u || next_gen > 0x00FFFFFFu) next_gen = 1u;
    slot->gen = next_gen;
    slot->fd = sv[0];
    slot->pid = pid;
    slot->active = 1;
    return (int32_t)((slot->gen << 6) | (uint32_t)slot_idx);
}

static int32_t btest_bwrap_pool_open(const unsigned char *plan_ptr, size_t plan_len) {
    if (!plan_ptr || plan_len < 20) return BTEST_BWRAP_ERR_INTERNAL;
    btest_bwrap_ensure_atexit();
    int slot_idx = -1;
    for (int i = 0; i < BTEST_BWRAP_MAX_WORKERS; i++) {
        if (!g_bwrap_workers[i].active) { slot_idx = i; break; }
    }
    if (slot_idx < 0) return BTEST_BWRAP_ERR_INTERNAL;

    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) return BTEST_BWRAP_ERR_INTERNAL;
    (void)set_cloexec(sv[0]);
    (void)set_cloexec(sv[1]);

    uid_t u = geteuid();
    gid_t g = getegid();
    pid_t pid = fork();
    if (pid < 0) {
        close(sv[0]); close(sv[1]);
        return BTEST_BWRAP_ERR_INTERNAL;
    }
    if (pid == 0) {
        close(sv[0]);
        btest_bwrap_worker_loop(sv[1], plan_ptr, plan_len, u, g);
        _exit(0);
    }
    close(sv[1]);
    unsigned char ack[4];
    if (read_exact(sv[0], ack, sizeof(ack)) != 0) {
        close(sv[0]);
        int st = 0;
        while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
        return BTEST_BWRAP_ERR_INTERNAL;
    }
    int32_t init_rc = (int32_t)read_u32_le(ack);
    if (init_rc != 0) {
        close(sv[0]);
        int st = 0;
        while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
        // Ubuntu 24.04 AppArmor (`apparmor_restrict_unprivileged_userns=1`) denies raw unshare/mount
        // to ordinary binaries while permitting `/usr/bin/bwrap`. Fall back to launching the same
        // persistent micro-worker through `/usr/bin/bwrap` so probes stay persistent with 1:1 parity!
        if ((init_rc == BTEST_BWRAP_ERR_NO_USERNS || init_rc == BTEST_BWRAP_ERR_MOUNT) &&
            access("/usr/bin/bwrap", X_OK) == 0) {
            return btest_bwrap_pool_open_via_bwrap(slot_idx, plan_ptr, plan_len);
        }
        return init_rc;
    }
    BwrapWorkerSlot *slot = &g_bwrap_workers[slot_idx];
    uint32_t next_gen = slot->gen + 1u;
    if (next_gen == 0u || next_gen > 0x00FFFFFFu) next_gen = 1u;
    slot->gen = next_gen;
    slot->fd = sv[0];
    slot->pid = pid;
    slot->active = 1;
    return (int32_t)((slot->gen << 6) | (uint32_t)slot_idx);
}

static int32_t btest_bwrap_pool_probe(
    const unsigned char *req_ptr, size_t req_len,
    const unsigned char *p2_ptr, size_t p2_len
) {
    if (!req_ptr || req_len < 12) return BTEST_BWRAP_ERR_INTERNAL;
    int32_t handle_id = (int32_t)read_u32_le(req_ptr);
    uint32_t pop = read_u32_le(req_ptr + 4);
    uint32_t arg = read_u32_le(req_ptr + 8);
    size_t l1 = req_len - 12u;
    const unsigned char *p1_ptr = req_ptr + 12u;
    if (pop == BTEST_PROBE_SHUTDOWN || l1 >= PATH_MAX || p2_len >= PATH_MAX) {
        return BTEST_BWRAP_ERR_INTERNAL;
    }
    BwrapWorkerSlot *slot = btest_bwrap_lookup(handle_id);
    if (!slot) return BTEST_BWRAP_ERR_INTERNAL;

    uint32_t flen = (uint32_t)(16u + l1 + p2_len);
    unsigned char hdr[20];
    write_u32_le(hdr, flen);
    write_u32_le(hdr + 4, pop);
    write_u32_le(hdr + 8, arg);
    write_u32_le(hdr + 12, (uint32_t)l1);
    write_u32_le(hdr + 16, (uint32_t)p2_len);
    if (write_exact(slot->fd, hdr, sizeof(hdr)) != 0 ||
        (l1 > 0 && write_exact(slot->fd, p1_ptr, l1) != 0) ||
        (p2_len > 0 && write_exact(slot->fd, p2_ptr, p2_len) != 0)) {
        btest_bwrap_reap_slot(slot);
        return BTEST_BWRAP_ERR_INTERNAL;
    }
    unsigned char resp[8];
    if (read_exact(slot->fd, resp, sizeof(resp)) != 0 || read_u32_le(resp) != 4u) {
        btest_bwrap_reap_slot(slot);
        return BTEST_BWRAP_ERR_INTERNAL;
    }
    return (int32_t)read_u32_le(resp + 4);
}

static int32_t btest_bwrap_pool_close(const unsigned char *arg_ptr, size_t arg_len) {
    if (!arg_ptr || arg_len < 4) return BTEST_BWRAP_ERR_INTERNAL;
    int32_t hid = (int32_t)read_u32_le(arg_ptr);
    BwrapWorkerSlot *slot = btest_bwrap_lookup(hid);
    if (!slot) return BTEST_BWRAP_ERR_INTERNAL;
    btest_bwrap_reap_slot(slot);
    return 0;
}

static int32_t btest_bwrap_pool_alive_count(void) {
    int32_t count = 0;
    for (int i = 0; i < BTEST_BWRAP_MAX_WORKERS; i++) {
        if (!g_bwrap_workers[i].active) continue;
        int st = 0;
        if (waitpid(g_bwrap_workers[i].pid, &st, WNOHANG) == g_bwrap_workers[i].pid) {
            if (g_bwrap_workers[i].fd >= 0) close(g_bwrap_workers[i].fd);
            g_bwrap_workers[i].fd = -1;
            g_bwrap_workers[i].pid = 0;
            g_bwrap_workers[i].active = 0;
            continue;
        }
        count++;
    }
    return count;
}

static int32_t btest_bwrap_pool_child_pid(const unsigned char *arg_ptr, size_t arg_len) {
    if (!arg_ptr || arg_len < 4) return BTEST_BWRAP_ERR_INTERNAL;
    int32_t hid = (int32_t)read_u32_le(arg_ptr);
    BwrapWorkerSlot *slot = btest_bwrap_lookup(hid);
    if (!slot) return BTEST_BWRAP_ERR_INTERNAL;
    int st = 0;
    if (waitpid(slot->pid, &st, WNOHANG) == slot->pid) {
        if (slot->fd >= 0) close(slot->fd);
        slot->fd = -1;
        slot->pid = 0;
        slot->active = 0;
        return BTEST_BWRAP_ERR_INTERNAL;
    }
    return (int32_t)slot->pid;
}

#endif // __linux__

// Real Linux user+mount namespace probe & persistent bwrap_pool micro-worker (0 python3 spawned).
// Legacy ops 0..2: one-shot ro_dir bind probe.
// Pool ops 200..205: persistent unprivileged userns+mntns micro-worker pool over AF_UNIX socketpair.
// Returns 0 on allow, >0 exact kernel errno (e.g. EROFS=30, EACCES=13, EPERM=1),
// -2 if unprivileged user namespaces are disabled, -3 mount error, -99 on non-Linux.
BTEST_EXPORT int32_t btest_linux_ns_probe(
    const unsigned char *ro_dir_ptr, size_t ro_dir_len,
    const unsigned char *target_ptr, size_t target_len,
    int32_t op
) {
#ifndef __linux__
    (void)ro_dir_ptr; (void)ro_dir_len; (void)target_ptr; (void)target_len; (void)op;
    return BTEST_BWRAP_ERR_NON_LINUX;
#else
    switch (op) {
    case BTEST_OP_BWRAP_OPEN:
        return btest_bwrap_pool_open(ro_dir_ptr, ro_dir_len);
    case BTEST_OP_BWRAP_PROBE:
        return btest_bwrap_pool_probe(ro_dir_ptr, ro_dir_len, target_ptr, target_len);
    case BTEST_OP_BWRAP_CLOSE:
        return btest_bwrap_pool_close(ro_dir_ptr, ro_dir_len);
    case BTEST_OP_BWRAP_CLOSE_ALL:
        return btest_bwrap_pool_close_all();
    case BTEST_OP_BWRAP_ALIVE_COUNT:
        return btest_bwrap_pool_alive_count();
    case BTEST_OP_BWRAP_CHILD_PID:
        return btest_bwrap_pool_child_pid(ro_dir_ptr, ro_dir_len);
    default:
        break;
    }
    if (!ro_dir_ptr || ro_dir_len == 0 || ro_dir_len >= PATH_MAX ||
        !target_ptr || target_len == 0 || target_len >= PATH_MAX) {
        return -1;
    }
    char ro_dir[PATH_MAX];
    char target[PATH_MAX];
    memcpy(ro_dir, ro_dir_ptr, ro_dir_len);
    ro_dir[ro_dir_len] = '\0';
    memcpy(target, target_ptr, target_len);
    target[target_len] = '\0';

    int pfd[2];
    if (pipe(pfd) != 0) return -1;

    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]);
        close(pfd[1]);
        return -1;
    }
    if (pid == 0) {
        close(pfd[0]);
        int32_t code = 0;
        if (unshare(CLONE_NEWUSER | CLONE_NEWNS) != 0) {
            code = -2;
        } else if (mount(ro_dir, ro_dir, NULL, MS_BIND | MS_REC, NULL) != 0 ||
                   mount(NULL, ro_dir, NULL, MS_BIND | MS_REMOUNT | MS_RDONLY | MS_REC, NULL) != 0) {
            code = -3;
        } else {
            if (op == 0) {
                int fd = open(target, O_WRONLY | O_CREAT | O_TRUNC, 0600);
                if (fd < 0) code = errno;
                else { close(fd); code = 0; }
            } else if (op == 1) {
                int fd = open(target, O_RDONLY);
                if (fd < 0) code = errno;
                else { close(fd); code = 0; }
            } else if (op == 2) {
                code = (unlink(target) != 0) ? errno : 0;
            } else {
                code = -1;
            }
        }
        (void)write(pfd[1], &code, sizeof(code));
        close(pfd[1]);
        _exit(0);
    }

    close(pfd[1]);
    int32_t result = -1;
    ssize_t n = read(pfd[0], &result, sizeof(result));
    close(pfd[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    if (n != (ssize_t)sizeof(result)) return -1;
    return result;
#endif
}

static int copy_file_reflink_or_bytes(const char *src, const char *dst, mode_t mode) {
    int in_fd = open(src, O_RDONLY);
    if (in_fd < 0) return errno;
    int out_fd = open(dst, O_WRONLY | O_CREAT | O_TRUNC, mode & 0777);
    if (out_fd < 0) {
        int e = errno;
        close(in_fd);
        return e;
    }
#ifdef __linux__
    if (ioctl(out_fd, FICLONE, in_fd) == 0) {
        close(out_fd);
        close(in_fd);
        return 0;
    }
#endif
    char buf[65536];
    ssize_t n;
    while ((n = read(in_fd, buf, sizeof(buf))) > 0) {
        ssize_t off = 0;
        while (off < n) {
            ssize_t w = write(out_fd, buf + off, (size_t)(n - off));
            if (w < 0) {
                int e = errno;
                close(out_fd);
                close(in_fd);
                return e;
            }
            off += w;
        }
    }
    int err = (n < 0) ? errno : 0;
    close(out_fd);
    close(in_fd);
    return err;
}

static int copy_dir_recursive(const char *src, const char *dst) {
    struct stat st;
    if (lstat(src, &st) != 0) return errno;
    if (S_ISLNK(st.st_mode)) {
        char linkbuf[PATH_MAX];
        ssize_t n = readlink(src, linkbuf, sizeof(linkbuf) - 1);
        if (n < 0) return errno;
        linkbuf[n] = '\0';
        return (symlink(linkbuf, dst) == 0) ? 0 : errno;
    }
    if (!S_ISDIR(st.st_mode)) {
        return copy_file_reflink_or_bytes(src, dst, st.st_mode);
    }
    if (mkdir(dst, st.st_mode & 0777) != 0 && errno != EEXIST) {
        return errno;
    }
    DIR *d = opendir(src);
    if (!d) return errno;
    struct dirent *ent;
    int rc = 0;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        char sp[PATH_MAX], dp[PATH_MAX];
        if (snprintf(sp, sizeof(sp), "%s/%s", src, ent->d_name) >= (int)sizeof(sp) ||
            snprintf(dp, sizeof(dp), "%s/%s", dst, ent->d_name) >= (int)sizeof(dp)) {
            rc = ENAMETOOLONG;
            break;
        }
        rc = copy_dir_recursive(sp, dp);
        if (rc != 0) break;
    }
    closedir(d);
    return rc;
}

BTEST_EXPORT int32_t btest_clone_dir(
    const unsigned char *src_ptr, size_t src_len,
    const unsigned char *dst_ptr, size_t dst_len
) {
    if (!src_ptr || src_len == 0 || src_len >= PATH_MAX ||
        !dst_ptr || dst_len == 0 || dst_len >= PATH_MAX) {
        return BTEST_SB_ERR_INTERNAL;
    }
    char src[PATH_MAX];
    char dst[PATH_MAX];
    memcpy(src, src_ptr, src_len);
    src[src_len] = '\0';
    memcpy(dst, dst_ptr, dst_len);
    dst[dst_len] = '\0';
#ifdef __APPLE__
    if (clonefile(src, dst, 0) == 0) {
        return 0;
    }
    if (errno != EXDEV && errno != ENOTSUP) {
        return errno;
    }
#endif
    return copy_dir_recursive(src, dst);
}

// ============================================================================
// Embedded libpython 3.x dynamic C-API bridge (RTLD_NOW | RTLD_GLOBAL)
// ============================================================================

typedef void PyObj;
typedef ptrdiff_t PySsizeT;

typedef void (*fn_Py_InitializeEx)(int);
typedef int (*fn_Py_IsInitialized)(void);
typedef int (*fn_Py_FinalizeEx)(void);
typedef int (*fn_PyRun_SimpleString)(const char *);
typedef PyObj *(*fn_PyImport_AddModule)(const char *);
typedef PyObj *(*fn_PyModule_GetDict)(PyObj *);
typedef PyObj *(*fn_PyDict_GetItemString)(PyObj *, const char *);
typedef int (*fn_PyDict_SetItemString)(PyObj *, const char *, PyObj *);
typedef PyObj *(*fn_PyLong_FromUnsignedLongLong)(unsigned long long);
typedef PyObj *(*fn_PyUnicode_FromStringAndSize)(const char *, PySsizeT);
typedef const char *(*fn_PyUnicode_AsUTF8AndSize)(PyObj *, PySsizeT *);
typedef PyObj *(*fn_PyObject_CallFunctionObjArgs)(PyObj *, ...);
typedef void (*fn_Py_IncRef)(PyObj *);
typedef void (*fn_Py_DecRef)(PyObj *);
typedef PyObj *(*fn_PyErr_Occurred)(void);
typedef void (*fn_PyErr_Print)(void);
typedef void (*fn_PyErr_Clear)(void);

static struct {
    void *dl;
    int ready;
    fn_Py_InitializeEx Py_InitializeEx;
    fn_Py_IsInitialized Py_IsInitialized;
    fn_Py_FinalizeEx Py_FinalizeEx;
    fn_PyRun_SimpleString PyRun_SimpleString;
    fn_PyImport_AddModule PyImport_AddModule;
    fn_PyModule_GetDict PyModule_GetDict;
    fn_PyDict_GetItemString PyDict_GetItemString;
    fn_PyDict_SetItemString PyDict_SetItemString;
    fn_PyLong_FromUnsignedLongLong PyLong_FromUnsignedLongLong;
    fn_PyUnicode_FromStringAndSize PyUnicode_FromStringAndSize;
    fn_PyUnicode_AsUTF8AndSize PyUnicode_AsUTF8AndSize;
    fn_PyObject_CallFunctionObjArgs PyObject_CallFunctionObjArgs;
    fn_Py_IncRef Py_IncRef;
    fn_Py_DecRef Py_DecRef;
    fn_PyErr_Occurred PyErr_Occurred;
    fn_PyErr_Print PyErr_Print;
    fn_PyErr_Clear PyErr_Clear;
    PyObj *dispatch_fn;
    char *last_resp;
    size_t last_resp_len;
} g_py;

static void py_clear_resp(void) {
    if (g_py.last_resp) {
        free(g_py.last_resp);
        g_py.last_resp = NULL;
    }
    g_py.last_resp_len = 0;
}

BTEST_EXPORT int32_t btest_py_init(
    const unsigned char *lib_ptr, size_t lib_len,
    const unsigned char *boot_ptr, size_t boot_len
) {
    if (g_py.ready) return 0;
    if (!lib_ptr || lib_len == 0 || lib_len >= PATH_MAX || !boot_ptr || boot_len == 0) {
        return -1;
    }
    char lib_path[PATH_MAX];
    memcpy(lib_path, lib_ptr, lib_len);
    lib_path[lib_len] = '\0';

    void *dl = dlopen(lib_path, RTLD_NOW | RTLD_GLOBAL);
    if (!dl) {
        fprintf(stderr, "btest: dlopen(%s) failed: %s\n", lib_path, dlerror());
        return -1;
    }

#define LOAD_SYM(field, name) do { \
    g_py.field = (fn_##field)dlsym(dl, name); \
    if (!g_py.field) { \
        fprintf(stderr, "btest: missing CPython symbol %s in %s\n", name, lib_path); \
        dlclose(dl); \
        return -2; \
    } \
} while (0)

    LOAD_SYM(Py_InitializeEx, "Py_InitializeEx");
    LOAD_SYM(Py_IsInitialized, "Py_IsInitialized");
    LOAD_SYM(Py_FinalizeEx, "Py_FinalizeEx");
    LOAD_SYM(PyRun_SimpleString, "PyRun_SimpleString");
    LOAD_SYM(PyImport_AddModule, "PyImport_AddModule");
    LOAD_SYM(PyModule_GetDict, "PyModule_GetDict");
    LOAD_SYM(PyDict_GetItemString, "PyDict_GetItemString");
    LOAD_SYM(PyDict_SetItemString, "PyDict_SetItemString");
    LOAD_SYM(PyLong_FromUnsignedLongLong, "PyLong_FromUnsignedLongLong");
    LOAD_SYM(PyUnicode_FromStringAndSize, "PyUnicode_FromStringAndSize");
    LOAD_SYM(PyUnicode_AsUTF8AndSize, "PyUnicode_AsUTF8AndSize");
    LOAD_SYM(PyObject_CallFunctionObjArgs, "PyObject_CallFunctionObjArgs");
    LOAD_SYM(Py_IncRef, "Py_IncRef");
    LOAD_SYM(Py_DecRef, "Py_DecRef");
    LOAD_SYM(PyErr_Occurred, "PyErr_Occurred");
    LOAD_SYM(PyErr_Print, "PyErr_Print");
    LOAD_SYM(PyErr_Clear, "PyErr_Clear");
#undef LOAD_SYM

    g_py.dl = dl;
    // Match CPython's default SIGPIPE handling so broken pipes raise BrokenPipeError instead of killing btest (exit 141)
    signal(SIGPIPE, SIG_IGN);
    if (!g_py.Py_IsInitialized()) {
        g_py.Py_InitializeEx(0);
    }

    // Expose native btest_seatbelt_probe C function pointer to embedded Python VExec bridge
    {
        PyObj *main_mod = g_py.PyImport_AddModule("__main__");
        if (main_mod) {
            PyObj *main_dict = g_py.PyModule_GetDict(main_mod);
            if (main_dict) {
                PyObj *addr_obj = g_py.PyLong_FromUnsignedLongLong(
                    (unsigned long long)(uintptr_t)&btest_seatbelt_probe
                );
                if (addr_obj) {
                    (void)g_py.PyDict_SetItemString(main_dict, "__btest_seatbelt_probe_addr__", addr_obj);
                    g_py.Py_DecRef(addr_obj);
                }
            }
        }
    }

    char *boot = (char *)malloc(boot_len + 1);
    if (!boot) return -3;
    memcpy(boot, boot_ptr, boot_len);
    boot[boot_len] = '\0';

    int rc = g_py.PyRun_SimpleString(boot);
    free(boot);
    if (rc != 0) {
        if (g_py.PyErr_Occurred()) {
            g_py.PyErr_Print();
            g_py.PyErr_Clear();
        }
        return -3;
    }

    {
        PyObj *main_mod = g_py.PyImport_AddModule("__main__");
        if (main_mod) {
            PyObj *main_dict = g_py.PyModule_GetDict(main_mod);
            if (main_dict) {
                PyObj *fn = g_py.PyDict_GetItemString(main_dict, "__btest_dispatch__");
                if (fn) {
                    g_py.Py_IncRef(fn);
                    g_py.dispatch_fn = fn;
                }
            }
        }
    }

    g_py.ready = 1;
    return 0;
}

BTEST_EXPORT int32_t btest_py_call(
    const unsigned char *req_ptr, size_t req_len,
    uint64_t *out_len
) {
    if (out_len) *out_len = 0;
    py_clear_resp();
    if (!g_py.ready || !req_ptr) return -1;

    PyObj *fn = g_py.dispatch_fn;
    if (!fn) {
        PyObj *main_mod = g_py.PyImport_AddModule("__main__");
        if (!main_mod) return -2;
        PyObj *main_dict = g_py.PyModule_GetDict(main_mod);
        if (!main_dict) return -2;
        fn = g_py.PyDict_GetItemString(main_dict, "__btest_dispatch__");
        if (!fn) return -3;
    }

    PyObj *py_req = g_py.PyUnicode_FromStringAndSize((const char *)req_ptr, (PySsizeT)req_len);
    if (!py_req) {
        g_py.PyErr_Clear();
        return -4;
    }

    PyObj *py_res = g_py.PyObject_CallFunctionObjArgs(fn, py_req, NULL);
    g_py.Py_DecRef(py_req);
    if (!py_res) {
        if (g_py.PyErr_Occurred()) {
            g_py.PyErr_Print();
            g_py.PyErr_Clear();
        }
        return -5;
    }

    PySsizeT rlen = 0;
    const char *rptr = g_py.PyUnicode_AsUTF8AndSize(py_res, &rlen);
    if (!rptr || rlen < 0) {
        g_py.Py_DecRef(py_res);
        g_py.PyErr_Clear();
        return -6;
    }

    g_py.last_resp = (char *)malloc((size_t)rlen + 1);
    if (!g_py.last_resp) {
        g_py.Py_DecRef(py_res);
        return -7;
    }
    if (rlen > 0) memcpy(g_py.last_resp, rptr, (size_t)rlen);
    g_py.last_resp[rlen] = '\0';
    g_py.last_resp_len = (size_t)rlen;
    g_py.Py_DecRef(py_res);

    if (out_len) *out_len = (uint64_t)rlen;
    return 0;
}

BTEST_EXPORT int32_t btest_py_take_resp(unsigned char *out_ptr, size_t out_cap) {
    if (!g_py.last_resp) return 0;
    if (out_cap < g_py.last_resp_len) return -1;
    if (g_py.last_resp_len > 0 && out_ptr) {
        memcpy(out_ptr, g_py.last_resp, g_py.last_resp_len);
    }
    py_clear_resp();
    return 0;
}

BTEST_EXPORT int32_t btest_py_finalize(void) {
#ifdef __APPLE__
    (void)btest_sb_pool_close_all();
#endif
    py_clear_resp();
    if (!g_py.ready) return 0;
    g_py.ready = 0;
    if (g_py.dispatch_fn && g_py.Py_DecRef) {
        g_py.Py_DecRef(g_py.dispatch_fn);
        g_py.dispatch_fn = NULL;
    }
    if (g_py.Py_IsInitialized && g_py.Py_IsInitialized() && g_py.Py_FinalizeEx) {
        return g_py.Py_FinalizeEx();
    }
    return 0;
}

BTEST_EXPORT int32_t btest_py_is_loaded(void) {
    return (g_py.dl != NULL) ? 1 : 0;
}

static int btest_copy_cpath(const unsigned char *ptr, size_t len, char *out, size_t cap) {
    if (!ptr || len == 0 || len >= cap) return -1;
    memcpy(out, ptr, len);
    out[len] = '\0';
    return 0;
}

BTEST_EXPORT int32_t btest_fs_unlink(const unsigned char *p_ptr, size_t p_len) {
    char p[PATH_MAX];
    if (btest_copy_cpath(p_ptr, p_len, p, sizeof(p)) != 0) return EINVAL;
    return (unlink(p) == 0) ? 0 : errno;
}

BTEST_EXPORT int32_t btest_fs_rmdir(const unsigned char *p_ptr, size_t p_len) {
    char p[PATH_MAX];
    if (btest_copy_cpath(p_ptr, p_len, p, sizeof(p)) != 0) return EINVAL;
    return (rmdir(p) == 0) ? 0 : errno;
}

BTEST_EXPORT int32_t btest_fs_rename(
    const unsigned char *s_ptr, size_t s_len,
    const unsigned char *d_ptr, size_t d_len
) {
    char s[PATH_MAX], d[PATH_MAX];
    if (btest_copy_cpath(s_ptr, s_len, s, sizeof(s)) != 0 ||
        btest_copy_cpath(d_ptr, d_len, d, sizeof(d)) != 0) return EINVAL;
    return (rename(s, d) == 0) ? 0 : errno;
}

BTEST_EXPORT int32_t btest_fs_symlink(
    const unsigned char *t_ptr, size_t t_len,
    const unsigned char *l_ptr, size_t l_len
) {
    char t[PATH_MAX], l[PATH_MAX];
    if (btest_copy_cpath(t_ptr, t_len, t, sizeof(t)) != 0 ||
        btest_copy_cpath(l_ptr, l_len, l, sizeof(l)) != 0) return EINVAL;
    return (symlink(t, l) == 0) ? 0 : errno;
}

BTEST_EXPORT int32_t btest_fs_readlink(
    const unsigned char *p_ptr, size_t p_len,
    unsigned char *out_ptr, size_t out_cap,
    uint64_t *out_len
) {
    char p[PATH_MAX];
    if (btest_copy_cpath(p_ptr, p_len, p, sizeof(p)) != 0 || !out_ptr || out_cap == 0) return EINVAL;
    ssize_t n = readlink(p, (char *)out_ptr, out_cap - 1);
    if (n < 0) return errno;
    if (out_len) *out_len = (uint64_t)n;
    return 0;
}

BTEST_EXPORT int32_t btest_fs_chmod(const unsigned char *p_ptr, size_t p_len, uint32_t mode) {
    char p[PATH_MAX];
    if (btest_copy_cpath(p_ptr, p_len, p, sizeof(p)) != 0) return EINVAL;
    return (chmod(p, (mode_t)mode) == 0) ? 0 : errno;
}

BTEST_EXPORT int32_t btest_fs_stat_info(
    const unsigned char *p_ptr, size_t p_len,
    int32_t follow,
    uint64_t *out_mode,
    uint64_t *out_size,
    int64_t *out_mtime_ns
) {
    char p[PATH_MAX];
    if (btest_copy_cpath(p_ptr, p_len, p, sizeof(p)) != 0) return EINVAL;
    struct stat st;
    int rc = follow ? stat(p, &st) : lstat(p, &st);
    if (rc != 0) return errno;
    if (out_mode) *out_mode = (uint64_t)st.st_mode;
    if (out_size) *out_size = (uint64_t)st.st_size;
    if (out_mtime_ns) {
#ifdef __APPLE__
        *out_mtime_ns = (int64_t)st.st_mtimespec.tv_sec * 1000000000LL + (int64_t)st.st_mtimespec.tv_nsec;
#else
        *out_mtime_ns = (int64_t)st.st_mtim.tv_sec * 1000000000LL + (int64_t)st.st_mtim.tv_nsec;
#endif
    }
    return 0;
}

BTEST_EXPORT int32_t btest_fs_realpath(
    const unsigned char *p_ptr, size_t p_len,
    unsigned char *out_ptr, size_t out_cap,
    uint64_t *out_len
) {
    char p[PATH_MAX], resolved[PATH_MAX];
    if (btest_copy_cpath(p_ptr, p_len, p, sizeof(p)) != 0 || !out_ptr || out_cap == 0) return EINVAL;
    if (!realpath(p, resolved)) return errno;
    size_t n = strlen(resolved);
    if (n > out_cap) return ERANGE;
    memcpy(out_ptr, resolved, n);
    if (out_len) *out_len = (uint64_t)n;
    return 0;
}

static int btest_rmtree_impl(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) return errno;
    if (!S_ISDIR(st.st_mode)) {
        return (unlink(path) == 0) ? 0 : errno;
    }
    DIR *d = opendir(path);
    if (!d) return errno;
    struct dirent *ent;
    int rc = 0;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        char child[PATH_MAX];
        if (snprintf(child, sizeof(child), "%s/%s", path, ent->d_name) >= (int)sizeof(child)) {
            rc = ENAMETOOLONG;
            break;
        }
        rc = btest_rmtree_impl(child);
        if (rc != 0) break;
    }
    closedir(d);
    if (rc != 0) return rc;
    return (rmdir(path) == 0) ? 0 : errno;
}

BTEST_EXPORT int32_t btest_fs_rmtree(const unsigned char *p_ptr, size_t p_len) {
    char p[PATH_MAX];
    if (btest_copy_cpath(p_ptr, p_len, p, sizeof(p)) != 0) return EINVAL;
    return btest_rmtree_impl(p);
}

// ============================================================================
// Stage 5: Portable POSIX FD, fcntl.flock/lockf, and Process Helpers
// ============================================================================

#include <sys/file.h>

static int btest_translate_open_flags(int32_t py_flags) {
    int acc = py_flags & 3;
    int native = (acc == 1) ? O_WRONLY : (acc == 2 ? O_RDWR : O_RDONLY);
    if (py_flags & 0x200) native |= O_CREAT;
    if (py_flags & 0x400) native |= O_TRUNC;
    if (py_flags & 0x800) native |= O_EXCL;
    if (py_flags & 0x008) native |= O_APPEND;
#ifdef O_NOFOLLOW
    if (py_flags & 0x100) native |= O_NOFOLLOW;
#endif
#ifdef O_DIRECTORY
    if (py_flags & 0x100000) native |= O_DIRECTORY;
#endif
#ifdef O_CLOEXEC
    if (py_flags & 0x1000000) native |= O_CLOEXEC;
#endif
#ifdef O_NONBLOCK
    if (py_flags & 0x004) native |= O_NONBLOCK;
#endif
    return native;
}

BTEST_EXPORT int32_t btest_fd_open(
    const unsigned char *p_ptr, size_t p_len,
    int32_t py_flags,
    uint32_t mode
) {
    char p[PATH_MAX];
    if (btest_copy_cpath(p_ptr, p_len, p, sizeof(p)) != 0) return -EINVAL;
    int flags = btest_translate_open_flags(py_flags);
    int fd = open(p, flags, (mode_t)mode);
    if (fd < 0) return -errno;
    return (int32_t)fd;
}

BTEST_EXPORT int32_t btest_fd_read(
    int32_t fd,
    unsigned char *out_ptr, size_t out_cap,
    uint64_t *out_len
) {
    if (out_len) *out_len = 0;
    if (!out_ptr || out_cap == 0) return 0;
    ssize_t n;
    do {
        n = read(fd, out_ptr, out_cap);
    } while (n < 0 && errno == EINTR);
    if (n < 0) return errno;
    if (out_len) *out_len = (uint64_t)n;
    return 0;
}

BTEST_EXPORT int32_t btest_fd_write(
    int32_t fd,
    const unsigned char *data_ptr, size_t data_len,
    uint64_t *out_written
) {
    if (out_written) *out_written = 0;
    if (!data_ptr || data_len == 0) return 0;
    ssize_t n;
    do {
        n = write(fd, data_ptr, data_len);
    } while (n < 0 && errno == EINTR);
    if (n < 0) return errno;
    if (out_written) *out_written = (uint64_t)n;
    return 0;
}

BTEST_EXPORT int32_t btest_fd_close(int32_t fd) {
    if (fd < 0) return EBADF;
    return (close(fd) == 0) ? 0 : errno;
}

BTEST_EXPORT int32_t btest_fd_fsync(int32_t fd) {
    if (fd < 0) return EBADF;
    return (fsync(fd) == 0) ? 0 : errno;
}

BTEST_EXPORT int32_t btest_fd_lseek(
    int32_t fd, int64_t offset, int32_t whence, int64_t *out_pos
) {
    int w = (whence == 1) ? SEEK_CUR : (whence == 2 ? SEEK_END : SEEK_SET);
    off_t p = lseek(fd, (off_t)offset, w);
    if (p < 0) return errno;
    if (out_pos) *out_pos = (int64_t)p;
    return 0;
}

BTEST_EXPORT int32_t btest_fd_ftruncate(int32_t fd, int64_t length) {
    return (ftruncate(fd, (off_t)length) == 0) ? 0 : errno;
}

BTEST_EXPORT int32_t btest_fd_fchmod(int32_t fd, uint32_t mode) {
    int rc;
    do { rc = fchmod(fd, (mode_t)mode); } while (rc != 0 && errno == EINTR);
    return rc == 0 ? 0 : errno;
}

BTEST_EXPORT int32_t btest_fd_pipe(int32_t *out_rfd, int32_t *out_wfd) {
    int fds[2];
    if (pipe(fds) != 0) return errno;
    if (out_rfd) *out_rfd = (int32_t)fds[0];
    if (out_wfd) *out_wfd = (int32_t)fds[1];
    return 0;
}

BTEST_EXPORT int32_t btest_fd_dup(int32_t fd) {
    int r = dup(fd);
    return (r < 0) ? -errno : (int32_t)r;
}

BTEST_EXPORT int32_t btest_fd_dup2(int32_t oldfd, int32_t newfd) {
    int r = dup2(oldfd, newfd);
    return (r < 0) ? -errno : (int32_t)r;
}

BTEST_EXPORT int32_t btest_fd_fstat(
    int32_t fd,
    uint64_t *out_mode,
    uint64_t *out_size,
    int64_t *out_mtime_ns,
    uint32_t *out_uid
) {
    struct stat st;
    if (fstat(fd, &st) != 0) return errno;
    if (out_mode) *out_mode = (uint64_t)st.st_mode;
    if (out_size) *out_size = (uint64_t)st.st_size;
    if (out_mtime_ns) {
#ifdef __APPLE__
        *out_mtime_ns = (int64_t)st.st_mtimespec.tv_sec * 1000000000LL + (int64_t)st.st_mtimespec.tv_nsec;
#else
        *out_mtime_ns = (int64_t)st.st_mtim.tv_sec * 1000000000LL + (int64_t)st.st_mtim.tv_nsec;
#endif
    }
    if (out_uid) *out_uid = (uint32_t)st.st_uid;
    return 0;
}

BTEST_EXPORT int32_t btest_fd_flock(int32_t fd, int32_t py_op) {
    int op = 0;
    if (py_op & 1) op |= LOCK_SH;
    if (py_op & 2) op |= LOCK_EX;
    if (py_op & 4) op |= LOCK_NB;
    if (py_op & 8) op |= LOCK_UN;
    int rc;
    do {
        rc = flock(fd, op);
    } while (rc < 0 && errno == EINTR);
    return (rc == 0) ? 0 : errno;
}

BTEST_EXPORT int32_t btest_fd_lockf(int32_t fd, int32_t py_op) {
    struct flock fl;
    memset(&fl, 0, sizeof(fl));
    fl.l_whence = SEEK_SET;
    fl.l_start = 0;
    fl.l_len = 0;
    if (py_op & 8) fl.l_type = F_UNLCK;
    else if (py_op & 1) fl.l_type = F_RDLCK;
    else fl.l_type = F_WRLCK;
    int cmd = (py_op & 4) ? F_SETLK : F_SETLKW;
    int rc;
    do {
        rc = fcntl(fd, cmd, &fl);
    } while (rc < 0 && errno == EINTR);
    return (rc == 0) ? 0 : errno;
}

BTEST_EXPORT int32_t btest_proc_getpid(void) {
    return (int32_t)getpid();
}

BTEST_EXPORT int32_t btest_proc_getuid(void) {
    return (int32_t)getuid();
}

BTEST_EXPORT int32_t btest_proc_kill(int32_t pid, int32_t sig) {
    if (kill((pid_t)pid, sig) == 0) return 0;
    return errno;
}

BTEST_EXPORT int32_t btest_fs_stat_uid(
    const unsigned char *p_ptr, size_t p_len,
    int32_t follow,
    uint32_t *out_uid
) {
    char p[PATH_MAX];
    if (btest_copy_cpath(p_ptr, p_len, p, sizeof(p)) != 0) return EINVAL;
    struct stat st;
    int rc = follow ? stat(p, &st) : lstat(p, &st);
    if (rc != 0) return errno;
    if (out_uid) *out_uid = (uint32_t)st.st_uid;
    return 0;
}

// Numeric address of a host name, IPv4 first. Returns 0 on success.
BTEST_EXPORT int32_t btest_resolve_host(
    const unsigned char *n_ptr, size_t n_len,
    unsigned char *out_ptr, size_t out_cap, uint64_t *out_len
) {
    char name[256];
    if (!n_ptr || n_len == 0 || n_len >= sizeof(name) || !out_ptr || !out_len) return EINVAL;
    memcpy(name, n_ptr, n_len);
    name[n_len] = '\0';
    static const int families[] = { AF_INET, AF_INET6 };
    for (size_t i = 0; i < 2; i++) {
        struct addrinfo hints, *res = NULL;
        memset(&hints, 0, sizeof(hints));
        hints.ai_family = families[i];
        hints.ai_socktype = SOCK_STREAM;
        if (getaddrinfo(name, NULL, &hints, &res) != 0 || !res) continue;
        char ip[NI_MAXHOST];
        int rc = getnameinfo(res->ai_addr, res->ai_addrlen, ip, sizeof(ip), NULL, 0, NI_NUMERICHOST);
        freeaddrinfo(res);
        size_t len = rc == 0 ? strlen(ip) : 0;
        if (len == 0 || len > out_cap) continue;
        memcpy(out_ptr, ip, len);
        *out_len = (uint64_t)len;
        return 0;
    }
    return ENOENT;
}
