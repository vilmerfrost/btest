// Minimal OS-boundary C shim for btest:
// - High-resolution monotonic clock
// - Real macOS kernel Seatbelt micro-child probe (sandbox_init, 0 python3 spawned)
// - Direct kernel sigaction() snapshot (SIGTERM + SIGHUP)
// - macOS APFS clonefile() zero-copy CoW directory cloning

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifdef __APPLE__
#include <sys/clonefile.h>
// Private libSystem entry point invoked by /usr/bin/sandbox-exec.
extern int sandbox_init(const char *profile, uint64_t flags, char **errorbuf);
extern void sandbox_free_error(char *errorbuf);
#endif

int64_t btest_now_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (int64_t)ts.tv_sec * 1000000000LL + (int64_t)ts.tv_nsec;
}

uint64_t btest_sigaction_hash(void) {
    struct sigaction sa_term, sa_hup;
    memset(&sa_term, 0, sizeof(sa_term));
    memset(&sa_hup, 0, sizeof(sa_hup));
    (void)sigaction(SIGTERM, NULL, &sa_term);
    (void)sigaction(SIGHUP, NULL, &sa_hup);

    uint64_t h = 14695981039346656037ULL;
    uintptr_t a = (uintptr_t)sa_term.sa_handler;
    uintptr_t b = (uintptr_t)sa_hup.sa_handler;
    uint64_t f = ((uint64_t)(uint32_t)sa_term.sa_flags << 32) | (uint64_t)(uint32_t)sa_hup.sa_flags;
    h ^= (uint64_t)a; h *= 1099511628211ULL;
    h ^= (uint64_t)b; h *= 1099511628211ULL;
    h ^= f;           h *= 1099511628211ULL;
    return h;
}

// op: 0 = write (O_WRONLY|O_CREAT|O_TRUNC), 1 = read (O_RDONLY), 2 = unlink
// Returns:
//   0      = kernel allowed syscall
//   > 0    = exact kernel errno (e.g. 1 == EPERM, 13 == EACCES, 2 == ENOENT)
//   -2     = nested sandbox refused (caller already inside Seatbelt)
//   -3     = invalid profile / sandbox_init error
//   -1     = fork/pipe/arg failure
//   -99    = unsupported OS (non-Darwin)
int32_t btest_seatbelt_probe(
    const unsigned char *profile_ptr, size_t profile_len,
    const unsigned char *target_ptr, size_t target_len,
    int32_t op
) {
#ifndef __APPLE__
    (void)profile_ptr; (void)profile_len; (void)target_ptr; (void)target_len; (void)op;
    return -99;
#else
    if (!profile_ptr || profile_len == 0 || !target_ptr || target_len == 0 || target_len >= PATH_MAX) {
        return -1;
    }
    char *profile = (char *)malloc(profile_len + 1);
    if (!profile) return -1;
    memcpy(profile, profile_ptr, profile_len);
    profile[profile_len] = '\0';

    char target[PATH_MAX];
    memcpy(target, target_ptr, target_len);
    target[target_len] = '\0';

    int pfd[2];
    if (pipe(pfd) != 0) {
        free(profile);
        return -1;
    }

    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]);
        close(pfd[1]);
        free(profile);
        return -1;
    }

    if (pid == 0) {
        close(pfd[0]);
        char *errbuf = NULL;
        int32_t code = 0;
        if (sandbox_init(profile, 0, &errbuf) != 0) {
            if (errbuf && strstr(errbuf, "Operation not permitted") != NULL) {
                code = -2;
            } else {
                code = -3;
            }
            if (errbuf) sandbox_free_error(errbuf);
        } else {
            if (op == 0) {
                int fd = open(target, O_WRONLY | O_CREAT | O_TRUNC, 0600);
                if (fd < 0) {
                    code = errno;
                } else {
                    close(fd);
                    code = 0;
                }
            } else if (op == 1) {
                int fd = open(target, O_RDONLY);
                if (fd < 0) {
                    code = errno;
                } else {
                    close(fd);
                    code = 0;
                }
            } else if (op == 2) {
                if (unlink(target) != 0) {
                    code = errno;
                } else {
                    code = 0;
                }
            } else {
                code = -1;
            }
        }
        (void)write(pfd[1], &code, sizeof(code));
        close(pfd[1]);
        _exit(0);
    }

    close(pfd[1]);
    free(profile);
    int32_t result = -1;
    ssize_t n = read(pfd[0], &result, sizeof(result));
    close(pfd[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    if (n != (ssize_t)sizeof(result)) return -1;
    return result;
#endif
}

int32_t btest_clone_dir(
    const unsigned char *src_ptr, size_t src_len,
    const unsigned char *dst_ptr, size_t dst_len
) {
#ifndef __APPLE__
    (void)src_ptr; (void)src_len; (void)dst_ptr; (void)dst_len;
    return -99;
#else
    if (!src_ptr || src_len == 0 || src_len >= PATH_MAX ||
        !dst_ptr || dst_len == 0 || dst_len >= PATH_MAX) {
        return -1;
    }
    char src[PATH_MAX];
    char dst[PATH_MAX];
    memcpy(src, src_ptr, src_len);
    src[src_len] = '\0';
    memcpy(dst, dst_ptr, dst_len);
    dst[dst_len] = '\0';
    if (clonefile(src, dst, 0) != 0) {
        return errno;
    }
    return 0;
#endif
}
