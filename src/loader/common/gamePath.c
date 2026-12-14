// Cabinet paths of the PC-based arcade systems (Raw Thrills, Namco ES1 and
// N2, Teamplay, Global VR, Roxor, Cecropia, IGS, Cosmodog, Gaelco, Paokai, IT), mapped to the host by the running game's system:
// the loader's file interposers (redirections/filesystemShared.c) and the
// libc path calls below.

#include <limits.h>
#include <stddef.h>
#include <stdio.h>
#include <sys/stat.h>

#include "gamePath.h"
#include "../teamplay/teamplay.h"
// Compiled on both hosts (see the ports): only Global VR, Cecropia, Cosmodog,
// Paokai and IT are Linux-only.
#include "../rawthrills/rawthrills.h"
#include "../namco/namcoEs1.h"
#include "../namco/namcoN2.h"
#include "../roxor/roxor.h"
#include "../igs/igs.h"
#ifdef __linux__
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <stdint.h>
#include <string.h>
#include "ossDsp.h"
#include "../globalvr/gvr.h"
#include "../cecropia/cecropia.h"
#include "../cosmodog/cosmodog.h"
#include "../paokai/paokai.h"
#include "../itech/itech.h"
#endif
#include "../gaelco/gaelco.h"

// The running game's cabinet paths mapped to their host location, by its
// system (Raw Thrills, Namco ES1 and N2, Teamplay, Global VR, Roxor, Cecropia,
// IGS, Cosmodog): path, or buf holding the mapped one. The systems compiled in on the host's: Linux,
// all of them; Windows, Teamplay, IGS and Gaelco (see the families' ports).
const char *gameRedirectPath(const char *path, char *buf, size_t size)
{
    if (!path)
        return path;
    if (isRawThrillsGame())
        return rtRedirectPath(path, buf, size);
    if (isTeamplayGame())
        return teamplayRedirectPath(path, buf, size);
    if (isIgsGame())
        return igsRedirectPath(path, buf, size);
#ifdef __linux__
    if (isGvrGame())
        return gvrRedirectPath(path, buf, size);
    if (isCecropiaGame())
        return cecropiaRedirectPath(path, buf, size);
    if (isCosmodogGame())
        return cosmodogRedirectPath(path, buf, size);
    if (isPaokaiGame())
        return paokaiRedirectPath(path, buf, size);
    if (isItechGame())
        return itechRedirectPath(path, buf, size);
#endif
    if (isGaelcoGame())
        return gaelcoRedirectPath(path, buf, size);
    if (isRoxorGame())
        return roxorRedirectPath(path, buf, size);
    if (isNamcoEs1Game())
        return namcoEs1RedirectPath(path, buf, size);
    if (isNamcoN2Game())
        return namcoN2RedirectPath(path, buf, size);
    return path;
}

#ifdef __linux__
#define REDIRECT(path)                                                                                                \
    char redirectBuf[PATH_MAX];                                                                                       \
    path = gameRedirectPath(path, redirectBuf, sizeof(redirectBuf))

int access(const char *path, int mode)
{
    static int (*real)(const char *, int);
    if (!real)
        real = dlsym(RTLD_NEXT, "access");
    REDIRECT(path);
    return real(path, mode);
}

int rename(const char *from, const char *to)
{
    static int (*real)(const char *, const char *);
    char toBuf[PATH_MAX];
    if (!real)
        real = dlsym(RTLD_NEXT, "rename");
    REDIRECT(from);
    return real(from, gameRedirectPath(to, toBuf, sizeof(toBuf)));
}

int unlink(const char *path)
{
    static int (*real)(const char *);
    if (!real)
        real = dlsym(RTLD_NEXT, "unlink");
    REDIRECT(path);
    return real(path);
}

int chdir(const char *path)
{
    static int (*real)(const char *);
    if (!real)
        real = dlsym(RTLD_NEXT, "chdir");
    REDIRECT(path);
    return real(path);
}

// Old glibc stat entry points: only versioned compat symbols remain.
static void *nextCompat(const char *name)
{
    void *p = dlvsym(RTLD_NEXT, name, "GLIBC_2.0");
    return p ? p : dlsym(RTLD_NEXT, name);
}

// An emulated /dev/dsp (ossDsp.c) is a character device to stat: SDL 1.2's
// OSS driver opens the device only once stat says so (the host has none).
// 64-bit inode numbers (btrfs, XFS, overlay and FUSE mounts, NFS): the
// 32-bit stat and readdir fail on them with EOVERFLOW, as if the file or the
// directory's entries were missing. A 32-bit game then finds no data (Terminator
// Salvation: no level programs, a black level). Their 64-bit forms answer, with
// the inode number cut to 32 bits; a file over 2 GB still overflows.
static int statFrom64(struct stat *st, const struct stat64 *s)
{
    if (s->st_size > INT32_MAX || s->st_blocks > INT32_MAX)
    {
        errno = EOVERFLOW;
        return -1;
    }
    memset(st, 0, sizeof(*st));
    st->st_dev = s->st_dev;
    st->st_ino = (ino_t)s->st_ino;
    st->st_mode = s->st_mode;
    st->st_nlink = s->st_nlink;
    st->st_uid = s->st_uid;
    st->st_gid = s->st_gid;
    st->st_rdev = s->st_rdev;
    st->st_size = (off_t)s->st_size;
    st->st_blksize = s->st_blksize;
    st->st_blocks = (blkcnt_t)s->st_blocks;
    st->st_atim = s->st_atim;
    st->st_mtim = s->st_mtim;
    st->st_ctim = s->st_ctim;
    return 0;
}

int __xstat(int ver, const char *path, struct stat *st)
{
    static int (*real)(int, const char *, struct stat *);
    static int (*real64)(int, const char *, struct stat64 *);
    if (!real)
    {
        real = nextCompat("__xstat");
        real64 = nextCompat("__xstat64");
    }
    if (ossDspIsPath(path))
        path = "/dev/null";
    REDIRECT(path);
    int r = real(ver, path, st);
    struct stat64 s;
    if (r < 0 && errno == EOVERFLOW && real64 && real64(ver, path, &s) == 0)
        return statFrom64(st, &s);
    return r;
}

int __lxstat(int ver, const char *path, struct stat *st)
{
    static int (*real)(int, const char *, struct stat *);
    static int (*real64)(int, const char *, struct stat64 *);
    if (!real)
    {
        real = nextCompat("__lxstat");
        real64 = nextCompat("__lxstat64");
    }
    REDIRECT(path);
    int r = real(ver, path, st);
    struct stat64 s;
    if (r < 0 && errno == EOVERFLOW && real64 && real64(ver, path, &s) == 0)
        return statFrom64(st, &s);
    return r;
}

int __fxstat(int ver, int fd, struct stat *st)
{
    static int (*real)(int, int, struct stat *);
    static int (*real64)(int, int, struct stat64 *);
    if (!real)
    {
        real = nextCompat("__fxstat");
        real64 = nextCompat("__fxstat64");
    }
    int r = real(ver, fd, st);
    struct stat64 s;
    if (r < 0 && errno == EOVERFLOW && real64 && real64(ver, fd, &s) == 0)
        return statFrom64(st, &s);
    return r;
}

struct dirent *readdir(DIR *dir)
{
    static struct dirent64 *(*real64)(DIR *);
    static __thread struct dirent entry;
    if (!real64)
        real64 = dlsym(RTLD_NEXT, "readdir64");
    struct dirent64 *e = real64(dir);
    if (!e)
        return NULL;
    entry.d_ino = (ino_t)e->d_ino;
    entry.d_off = (off_t)e->d_off;
    entry.d_reclen = sizeof(entry);
    entry.d_type = e->d_type;
    snprintf(entry.d_name, sizeof(entry.d_name), "%s", e->d_name);
    return &entry;
}

int __lxstat64(int ver, const char *path, struct stat64 *st)
{
    static int (*real)(int, const char *, struct stat64 *);
    if (!real)
        real = nextCompat("__lxstat64");
    REDIRECT(path);
    return real(ver, path, st);
}
#endif // __linux__
