/*
 * amiga_shim.c — POSIX shims for CPython on AmigaOS 4.
 *
 * Newlib on OS4 is missing a handful of POSIX-ish functions that
 * CPython core files reference. We provide minimal implementations
 * here and force-link this .o into the interpreter build.
 */

#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <stdint.h>
#include "amiga_shim.h"

#ifdef AMIGA_SHIM_NEEDS_POSIX_STUBS
int unsetenv(const char *name)
{
    if (!name || !*name) return -1;
    return setenv(name, "", 1);
}

int initgroups(const char *user, unsigned int group)
{
    (void)user;
    (void)group;
    return 0;
}

int setrlimit(int resource, const struct rlimit *rlim)
{
    (void)resource;
    (void)rlim;
    errno = ENOSYS;
    return -1;
}

int getrlimit(int resource, struct rlimit *rlim)
{
    (void)resource;
    if (rlim) {
        rlim->rlim_cur = 0;
        rlim->rlim_max = 0;
    }
    errno = ENOSYS;
    return -1;
}
#endif

int ioctl(int fd, unsigned long request, ...)
{
    (void)fd;
    (void)request;
    return 0;
}

#include <stdarg.h>
int fcntl(int fd, int cmd, ...)
{
    (void)fd;
    switch (cmd) {
    case 1: /* F_GETFD */
    case 3: /* F_GETFL */
        return 0;
    case 2: /* F_SETFD */
    case 4: /* F_SETFL */
        return 0;
    default:
        errno = ENOSYS;
        return -1;
    }
}

#include <time.h>
#include <unistd.h>
ssize_t getrandom(void *buf, size_t buflen, unsigned int flags)
{
    (void)flags;
    if (!buf) {
        errno = EFAULT;
        return -1;
    }

    unsigned long seed = (unsigned long)time(NULL);
    seed ^= (unsigned long)(uintptr_t)buf;
    seed ^= (unsigned long)(uintptr_t)&seed << 3;

    unsigned char *out = (unsigned char *)buf;
    for (size_t i = 0; i < buflen; ++i) {
        seed = seed * 1664525UL + 1013904223UL;
        out[i] = (unsigned char)((seed >> 16) & 0xff);
    }
    return (ssize_t)buflen;
}

#include <proto/dos.h>
#include <time.h>
int nanosleep(const struct timespec *req, struct timespec *rem)
{
    if (rem) {
        rem->tv_sec = 0;
        rem->tv_nsec = 0;
    }
    if (!req) {
        errno = EINVAL;
        return -1;
    }
    if (req->tv_sec < 0 || req->tv_nsec < 0 || req->tv_nsec >= 1000000000L) {
        errno = EINVAL;
        return -1;
    }

    unsigned long ticks = (unsigned long)req->tv_sec * 50UL;
    unsigned long extra = (unsigned long)req->tv_nsec / 20000000UL;
    if (req->tv_nsec % 20000000L != 0) ++extra;
    ticks += extra;
    if (ticks == 0) ticks = 1;

    Delay(ticks);
    return 0;
}

#ifndef __CLIB4__
#undef pthread_mutex_destroy
int amiga_pthread_mutex_destroy(pthread_mutex_t *mutex)
{
    if (mutex) memset(mutex, 0, sizeof(pthread_mutex_t));
    return 0;
}
#endif

#include <proto/exec.h>
#include <proto/dos.h>
#include <dos/dos.h>
__attribute__((constructor)) static void amiga_suppress_requesters(void)
{
    if (IExec) {
        struct Process *proc = (struct Process *)FindTask(NULL);
        if (proc && proc->pr_Task.tc_Node.ln_Type == NT_PROCESS) {
            proc->pr_WindowPtr = (APTR)-1;
        }
    }
    if (IDOS) {
        SetProcWindow((APTR)-1);
    }
}

/* -------------------------------------------------------------------------
 * All code below this point is newlib-specific — path translation and
 * the amiga_* wrappers that macro-substitute stdlib file operations.
 * clib4 provides Amiga-path handling natively (enableUnixPaths()), so
 * we compile none of this for clib4 builds. If a clib4 build shows
 * similar path corruption, remove the guard, and add clib4-native
 * volumes to _newlib_native_volumes[] below.
 * ---------------------------------------------------------------------- */
#ifndef __CLIB4__

/* Volume-name prefixes newlib recognises natively on OS4. For these,
 * VOL:path form works AND writes land in the real AmigaDOS-visible
 * filesystem. For anything NOT in this list (custom assigns like
 * System:, python3:, LIBS:, ...), newlib prepends CWD and corrupts
 * to /ystem: / /ython3: (Bill's bug from commit 130d850), so we
 * MUST translate to /VOL/path form for those.
 *
 * Case-insensitive prefix match. Order irrelevant; longest-match
 * not needed because volumes end at ':'.
 *
 * Additions here should be verified with the on-guest smoke test
 * (tests/on_guest/smoke.py — write_file_via_open + read_own_write). */
static const char *const _newlib_native_volumes[] = {
    "T:",       "RAM:",    "SYS:",     "PROGDIR:",
    "CON:",     "NIL:",    "RAW:",     "PIPE:",
    "DH0:",     "DH1:",    "DH2:",     "DH3:",
    "DH4:",     "DH5:",    "DH6:",     "DH7:",
    "DH8:",     "DH9:",    "DF0:",     "DF1:",
    "CD0:",     "CD1:",
    NULL
};

static int _is_newlib_native_volume(const char *path)
{
    if (!path) return 0;
    for (const char *const *v = _newlib_native_volumes; *v; v++) {
        size_t len = 0;
        while ((*v)[len]) len++;
        if (strncasecmp(path, *v, len) == 0) return 1;
    }
    return 0;
}

/* A volume name (DH1's "Workbench:", "Ram Disk:") or an assign that
 * isn't in the list above: ask AmigaDOS what it is and rewrite the
 * name to its device form ("chris:x" -> "DH1:x", "Ram Disk:T" ->
 * "RAM:T", "Python3:lib" -> "DH1:Python3/lib"), which newlib does
 * handle. Writes the result into buf and returns 1, or returns 0
 * when the name isn't mounted or doesn't lead to a native device.
 * The DosList check comes first so an unknown name never puts up a
 * "Please insert volume" requester. */
static int _resolve_to_native(const char *path, size_t vol_len,
                              const char *rest, char *buf, size_t buflen)
{
    char name[128];
    if (vol_len == 0 || vol_len + 2 > sizeof(name)) return 0;
    memcpy(name, path, vol_len);
    name[vol_len] = '\0';

    const uint32 flags = LDF_VOLUMES | LDF_ASSIGNS | LDF_DEVICES | LDF_READ;
    struct DosList *dl = LockDosList(flags);
    int known = FindDosEntry(dl, name, flags) != NULL;
    UnLockDosList(flags);
    if (!known) return 0;

    name[vol_len] = ':';
    name[vol_len + 1] = '\0';
    APTR oldwin = SetProcWindow((APTR)-1);
    BPTR lock = Lock(name, SHARED_LOCK);
    SetProcWindow(oldwin);
    if (!lock) return 0;
    int ok = DevNameFromLock(lock, buf, (int32)buflen, DN_FULLPATH);
    UnLock(lock);
    if (!ok || !_is_newlib_native_volume(buf)) return 0;

    size_t len = strlen(buf);
    if (*rest) {
        char last = len ? buf[len - 1] : ':';
        const char *sep = (last == ':' || last == '/') ? "" : "/";
        if (len + strlen(sep) + strlen(rest) + 1 > buflen) return 0;
        strcat(buf, sep);
        strcat(buf, rest);
    }
    return 1;
}

const char *amiga_to_posix_path(const char *path, char *buf, size_t buflen)
{
    /* Only translate VOL:path -> /VOL/path when the volume is NOT
     * one newlib knows natively. Native volumes must pass through
     * untouched — otherwise newlib creates a virtual file at
     * /VOL/path that AmigaDOS `list` never sees (silent-write bug).
     *
     * Non-native volumes MUST translate — otherwise newlib prepends
     * CWD and corrupts the path to /ystem: / /ython3: (Bill's
     * commit 130d850 bug — triggers "Please insert volume /ystem:"
     * requester). */
    if (!path || !*path || !buf || buflen < 4) return path;
    if (path[0] == '/') return path;

    const char *colon = strchr(path, ':');
    const char *slash = strchr(path, '/');
    const char *backslash = strchr(path, '\\');

    if (colon && colon > path && (!slash || colon < slash) &&
        (!backslash || colon < backslash)) {
        if (_is_newlib_native_volume(path)) return path;  /* pass through */
        size_t vol_len = (size_t)(colon - path);
        const char *rest = colon + 1;
        if (rest[0] == '/' || rest[0] == '\\') ++rest;
        if (_resolve_to_native(path, vol_len, rest, buf, buflen))
            return buf;
        int n = snprintf(buf, buflen, "/%.*s/%s", (int)vol_len, path, rest);
        if (n < 0 || (size_t)n >= buflen) {
            errno = ENAMETOOLONG;
            return NULL;
        }
        return buf;
    }

    return path;
}

#undef stat
#undef lstat
#undef access
#undef open
#undef opendir
#undef fopen
#undef freopen
#undef chdir
#undef mkdir
#undef rmdir
#undef unlink
#undef remove
#undef rename
#undef realpath
#undef readlink
#undef chmod
#undef utime

/* -------------------------------------------------------------------------
 * Since amiga_to_posix_path is now allowlist-aware (native volumes
 * pass through unchanged; only custom assigns get /VOL/path form),
 * we simply pass the translated result to the underlying libc call.
 * The old "try both and fall back" dance was needed when we
 * over-translated; the allowlist eliminates that need.
 *
 * The raw `stat`/`open`/`fopen`/etc. calls in this file resolve to
 * the libc originals (macros are #undef'd above), no recursion.
 * ---------------------------------------------------------------------- */

int amiga_stat(const char *path, struct stat *buf)
{
    char pbuf[1024];
    const char *tp = amiga_to_posix_path(path, pbuf, sizeof(pbuf));
    if (!tp) return -1;
    return stat(tp, buf);
}

int amiga_lstat(const char *path, struct stat *buf)
{
    char pbuf[1024];
    const char *tp = amiga_to_posix_path(path, pbuf, sizeof(pbuf));
    if (!tp) return -1;
    return lstat(tp, buf);
}

int amiga_access(const char *path, int mode)
{
    char pbuf[1024];
    const char *tp = amiga_to_posix_path(path, pbuf, sizeof(pbuf));
    if (!tp) return -1;
    return access(tp, mode);
}

int amiga_open(const char *path, int flags, ...)
{
    char pbuf[1024];
    const char *tp = amiga_to_posix_path(path, pbuf, sizeof(pbuf));
    if (!tp) return -1;
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = va_arg(ap, mode_t);
        va_end(ap);
    }
    return open(tp, flags, mode);
}

DIR *amiga_opendir(const char *name)
{
    char pbuf[1024];
    const char *tp = amiga_to_posix_path(name, pbuf, sizeof(pbuf));
    if (!tp) return NULL;
    return opendir(tp);
}

FILE *amiga_fopen(const char *filename, const char *mode)
{
    char pbuf[1024];
    const char *tp = amiga_to_posix_path(filename, pbuf, sizeof(pbuf));
    if (!tp) return NULL;
    return fopen(tp, mode);
}

FILE *amiga_freopen(const char *filename, const char *mode, FILE *stream)
{
    char pbuf[1024];
    const char *tp = amiga_to_posix_path(filename, pbuf, sizeof(pbuf));
    if (!tp) return NULL;
    return freopen(tp, mode, stream);
}

int amiga_chdir(const char *path)
{
    char pbuf[1024];
    const char *tp = amiga_to_posix_path(path, pbuf, sizeof(pbuf));
    if (!tp) return -1;
    return chdir(tp);
}

int amiga_mkdir(const char *path, mode_t mode)
{
    char pbuf[1024];
    const char *tp = amiga_to_posix_path(path, pbuf, sizeof(pbuf));
    if (!tp) return -1;
    return mkdir(tp, mode);
}

int amiga_rmdir(const char *path)
{
    char pbuf[1024];
    const char *tp = amiga_to_posix_path(path, pbuf, sizeof(pbuf));
    if (!tp) return -1;
    return rmdir(tp);
}

int amiga_unlink(const char *path)
{
    char pbuf[1024];
    const char *tp = amiga_to_posix_path(path, pbuf, sizeof(pbuf));
    if (!tp) return -1;
    return unlink(tp);
}

int amiga_remove(const char *path)
{
    char pbuf[1024];
    const char *tp = amiga_to_posix_path(path, pbuf, sizeof(pbuf));
    if (!tp) return -1;
    return remove(tp);
}

int amiga_rename(const char *oldpath, const char *newpath)
{
    char oldbuf[1024], newbuf[1024];
    const char *to = amiga_to_posix_path(oldpath, oldbuf, sizeof(oldbuf));
    if (!to) return -1;
    const char *tn = amiga_to_posix_path(newpath, newbuf, sizeof(newbuf));
    if (!tn) return -1;
    int r = rename(to, tn);
    if (r != 0 && (to != oldpath || tn != newpath)) {
        errno = 0; r = rename(oldpath, newpath);
    }
    return r;
}

char *amiga_realpath(const char *path, char *resolved_path)
{
    char pbuf[1024];
    const char *tp = amiga_to_posix_path(path, pbuf, sizeof(pbuf));
    if (!tp) return NULL;
    char *r = realpath(tp, resolved_path);
    if (!r && tp != path) { errno = 0; r = realpath(path, resolved_path); }
    return r;
}

ssize_t amiga_readlink(const char *path, char *buf, size_t bufsiz)
{
    char pbuf[1024];
    const char *tp = amiga_to_posix_path(path, pbuf, sizeof(pbuf));
    if (!tp) return -1;
    ssize_t r = readlink(tp, buf, bufsiz);
    if (r < 0 && tp != path) { errno = 0; r = readlink(path, buf, bufsiz); }
    return r;
}

int amiga_chmod(const char *path, mode_t mode)
{
    char pbuf[1024];
    const char *tp = amiga_to_posix_path(path, pbuf, sizeof(pbuf));
    if (!tp) return -1;
    int r = chmod(tp, mode);
    if (r != 0 && tp != path) { errno = 0; r = chmod(path, mode); }
    return r;
}

int amiga_utime(const char *filename, const struct utimbuf *times)
{
    char pbuf[1024];
    const char *tp = amiga_to_posix_path(filename, pbuf, sizeof(pbuf));
    if (!tp) return -1;
    int r = utime(tp, times);
    if (r != 0 && tp != filename) { errno = 0; r = utime(filename, times); }
    return r;
}

#endif /* !__CLIB4__ — path-translation wrappers */
