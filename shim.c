// Minimal OS-boundary & embedded-libpython C shim for btest:
// - High-resolution monotonic clock & peak RSS telemetry
// - Real macOS kernel Seatbelt micro-child probe (sandbox_init, 0 python3 spawned)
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

#ifdef __APPLE__
#include <sys/clonefile.h>
extern int sandbox_init(const char *profile, uint64_t flags, char **errorbuf);
extern void sandbox_free_error(char *errorbuf);
#endif

#ifdef __linux__
#include <linux/fs.h>
#include <sched.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#endif

#define BTEST_EXPORT __attribute__((visibility("default")))

BTEST_EXPORT int64_t btest_now_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (int64_t)ts.tv_sec * 1000000000LL + (int64_t)ts.tv_nsec;
}

BTEST_EXPORT uint64_t btest_peak_rss_kb(void) {
    struct rusage ru;
    memset(&ru, 0, sizeof(ru));
    if (getrusage(RUSAGE_SELF, &ru) != 0) return 0;
#ifdef __APPLE__
    return (uint64_t)ru.ru_maxrss / 1024ULL;
#else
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

// op: 0 = write (O_WRONLY|O_CREAT|O_TRUNC), 1 = read (O_RDONLY), 2 = unlink
// Returns:
//   0      = kernel allowed syscall
//   > 0    = exact kernel errno (e.g. 1 == EPERM, 13 == EACCES, 2 == ENOENT)
//   -2     = nested sandbox refused (caller already inside Seatbelt)
//   -3     = invalid profile / sandbox_init error
//   -1     = fork/pipe/arg failure
//   -99    = unsupported OS (non-Darwin)
BTEST_EXPORT int32_t btest_seatbelt_probe(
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

// Real Linux user+mount namespace read-only probe micro-child (0 python3 spawned).
// Binds `ro_dir` read-only inside an unshared user+mount namespace and tests `op` on `target`.
// Returns 0 on allow, >0 exact kernel errno (e.g. EROFS=30, EACCES=13, EPERM=1),
// -2 if unprivileged user namespaces are disabled by kernel sysctl, -99 on non-Linux.
BTEST_EXPORT int32_t btest_linux_ns_probe(
    const unsigned char *ro_dir_ptr, size_t ro_dir_len,
    const unsigned char *target_ptr, size_t target_len,
    int32_t op
) {
#ifndef __linux__
    (void)ro_dir_ptr; (void)ro_dir_len; (void)target_ptr; (void)target_len; (void)op;
    return -99;
#else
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
        return -1;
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
typedef PyObj *(*fn_PyUnicode_FromStringAndSize)(const char *, PySsizeT);
typedef const char *(*fn_PyUnicode_AsUTF8AndSize)(PyObj *, PySsizeT *);
typedef PyObj *(*fn_PyObject_CallFunctionObjArgs)(PyObj *, ...);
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
    fn_PyUnicode_FromStringAndSize PyUnicode_FromStringAndSize;
    fn_PyUnicode_AsUTF8AndSize PyUnicode_AsUTF8AndSize;
    fn_PyObject_CallFunctionObjArgs PyObject_CallFunctionObjArgs;
    fn_Py_DecRef Py_DecRef;
    fn_PyErr_Occurred PyErr_Occurred;
    fn_PyErr_Print PyErr_Print;
    fn_PyErr_Clear PyErr_Clear;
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
    LOAD_SYM(PyUnicode_FromStringAndSize, "PyUnicode_FromStringAndSize");
    LOAD_SYM(PyUnicode_AsUTF8AndSize, "PyUnicode_AsUTF8AndSize");
    LOAD_SYM(PyObject_CallFunctionObjArgs, "PyObject_CallFunctionObjArgs");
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

    PyObj *main_mod = g_py.PyImport_AddModule("__main__");
    if (!main_mod) return -2;
    PyObj *main_dict = g_py.PyModule_GetDict(main_mod);
    if (!main_dict) return -2;
    PyObj *fn = g_py.PyDict_GetItemString(main_dict, "__btest_dispatch__");
    if (!fn) return -3;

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
    py_clear_resp();
    if (!g_py.ready) return 0;
    g_py.ready = 0;
    if (g_py.Py_IsInitialized && g_py.Py_IsInitialized() && g_py.Py_FinalizeEx) {
        return g_py.Py_FinalizeEx();
    }
    return 0;
}
