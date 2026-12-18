#pragma once

#include <cstdio>
#include <stdint.h>
#include <string>
#include <vector>
#include <windows.h>

#ifndef _DIRENT_H
#define _DIRENT_H

#include <windows.h>

struct linux_dirent
{
    long d_ino;
    long d_off;
    unsigned short d_reclen;
    unsigned char d_type;
    char d_name[260];
};

struct linux_dirent64
{
    uint64_t d_ino;
    int64_t d_off;
    unsigned short d_reclen;
    unsigned char d_type;
    char d_name[256];
};

struct DIR_Impl
{
    HANDLE hFind;
    WIN32_FIND_DATAA findData;
    struct linux_dirent ent;
    struct linux_dirent64 ent64; // readdir64's
    bool first_read;
    bool finished;
    std::string path;
    std::string search; // FindFirstFile's pattern (rewinddir)
    // a listing from the directory cache (filesystemBridge.cpp): no hFind,
    // findData filled from it
    std::vector<WIN32_FIND_DATAA> cached;
    size_t cachedNext = 0;
};

#endif

struct linux_stat
{
    unsigned long st_dev;
    unsigned long st_ino;
    unsigned short st_mode;
    unsigned short st_nlink;
    unsigned short st_uid;
    unsigned short st_gid;
    unsigned long st_rdev;
    unsigned long st_size;
    unsigned long st_blksize;
    unsigned long st_blocks;
    unsigned long st_atime;
    unsigned long st_atime_nsec;
    unsigned long st_mtime;
    unsigned long st_mtime_nsec;
    unsigned long st_ctime;
    unsigned long st_ctime_nsec;
    unsigned long __unused4;
    unsigned long __unused5;
};

struct linux_stat64
{
    unsigned long long st_dev;
    unsigned char __pad0[4];
    unsigned long __st_ino;
    unsigned int st_mode;
    unsigned int st_nlink;
    unsigned long st_uid;
    unsigned long st_gid;
    unsigned long long st_rdev;
    unsigned char __pad3[4];
    long long st_size;
    unsigned long st_blksize;
    unsigned long long st_blocks;
    unsigned long st_atime;
    unsigned long st_atime_nsec;
    unsigned long st_mtime;
    unsigned long st_mtime_nsec;
    unsigned long st_ctime;
    unsigned long st_ctime_nsec;
    unsigned long long st_ino;
};

struct linux_stat_ver3
{
    uint64_t st_dev;
    uint16_t __pad1;
    uint16_t __reserved1;
    uint32_t st_ino;
    uint32_t st_mode;
    uint32_t st_nlink;
    uint32_t st_uid;
    uint32_t st_gid;
    uint64_t st_rdev;
    uint16_t __pad2;
    uint16_t __reserved2;
    int32_t st_size;
    uint32_t st_blksize;
    int32_t st_blocks;
    uint32_t st_atime;
    uint32_t st_atime_nsec;
    uint32_t st_mtime;
    uint32_t st_mtime_nsec;
    uint32_t st_ctime;
    uint32_t st_ctime_nsec;
    uint32_t __unused4;
    uint32_t __unused5;
};

#ifndef LINUX_TIMESPEC_DEFINED
#define LINUX_TIMESPEC_DEFINED
struct linux_timespec
{
    int32_t tv_sec;
    int32_t tv_nsec;
};
#endif

struct linux_stat64_safe
{
    unsigned long st_dev;
    unsigned long st_dev_high;
    char pad[8];
    unsigned long st_mode;
    unsigned long st_nlink;
    unsigned long st_uid;
    unsigned long st_gid;
    unsigned long st_rdev;
    unsigned long st_rdev_high;
    char pad2[4];
    long st_size;
    long st_size_high;
    unsigned long st_blksize;
    unsigned long st_blocks;
    unsigned long st_blocks_high;
    linux_timespec st_atim;
    linux_timespec st_mtim;
    linux_timespec st_ctim;
    unsigned long st_ino;
    char pad3[4];
};

// =============================================================
//   File Type Flags (st_mode)
// =============================================================
#define LINUX_S_IFMT 0170000
#define LINUX_S_IFSOCK 0140000
#define LINUX_S_IFLNK 0120000
#define LINUX_S_IFREG 0100000
#define LINUX_S_IFBLK 0060000
#define LINUX_S_IFDIR 0040000
#define LINUX_S_IFCHR 0020000
#define LINUX_S_IFIFO 0010000

struct iovec
{
    void *iov_base;
    size_t iov_len;
};

namespace FileSystemBridge
{
    void initBridges();

    // MSYS/Windows compatible file operations intercepting Linux calls
    size_t bridgeFwrite(const void *ptr, size_t size, size_t count, FILE *stream);
    int bridgeFerror(FILE *stream);
    int bridgeFeof(FILE *stream);
    int bridgeFgetc(FILE *stream);

    int bridgeFileno(FILE *stream);
    long int bridgeLseek(int fd, long int offset, int whence);
    int bridgeReadlink(const char *path, char *buf, size_t bufsiz);
    FILE *bridgeFdopen(int fd, const char *mode);
    int bridgeSetvbuf(FILE *stream, char *buf, int mode, size_t size);
    size_t bridgeWritev(int fd, const struct iovec *iov, int iovcnt);
    ssize_t bridgeReadv(int fd, const struct iovec *iov, int iovcnt);
    int bridgeDup(int fd);
    // POSIX AIO (librt), done at once: glibc's i386 struct aiocb.
    int bridgeAioRead(void *aiocb);
    int bridgeAioError(const void *aiocb);
    int bridgeAioSuspend(const void *const list[], int count, const void *timeout);
    extern "C" int bridgeFsync(int fd);
    extern "C" int bridgeFdatasync(int fd);
    extern "C" void bridgeSync(void);
    int bridgeAccess(const char *pathname, int mode);
    int bridgeChdir(const char *path);
    int bridgeChmod(const char *filename, int pmode);

    int bridgeCreat(const char *pathname, int mode);
    int bridgeRmdir(const char *path);
    char *bridgeGetcwd(char *buf, size_t size);
} // namespace FileSystemBridge
extern "C"
{
    int bridgeFputs(const char *str, FILE *stream);
    int bridgeFputc(int c, FILE *stream);
    int bridgeGetc(FILE *stream);
    int bridgeUngetc(int c, FILE *stream);

    void *bridgeOpendir(const char *name);
    struct linux_dirent *bridgeReaddir(void *dirp);
    struct linux_dirent64 *bridgeReaddir64(void *dirp);
    void bridgeRewinddir(void *dirp);
    int bridgeReaddir_r(void *dirp, struct linux_dirent *entry, struct linux_dirent **result);
    int bridgeReaddir64_r(void *dirp, struct linux_dirent64 *entry, struct linux_dirent64 **result);
    int bridgeClosedir(void *dirp);
    int bridgeScandir(const char *name, struct linux_dirent ***namelist, int (*filter)(const struct linux_dirent *),
                      int (*compar)(const struct linux_dirent **, const struct linux_dirent **));
    int bridgeAlphasort(const struct linux_dirent **a, const struct linux_dirent **b);

    int bridgeUnlink(const char *pathname);
    int bridgeRename(const char *oldpath, const char *newpath);

    int bridgeFstat(int fd, struct linux_stat64 *buf);
    int bridgeStat(const char *path, struct linux_stat64 *buf);
    int bridgeXstat(int ver, const char *path, struct linux_stat *buf);
    int bridgeXstat64(int ver, const char *path, struct linux_stat64 *buf);
    int bridgeLxstat(int ver, const char *path, struct linux_stat *buf);
    int bridgeLxstat64(int ver, const char *path, struct linux_stat64 *buf);
    int bridgeFxstat(int ver, int fd, struct linux_stat *buf);
    int bridgeFxstat64(int ver, int fd, struct linux_stat64 *buf);
    int bridgeXmknod(int ver, const char *path, unsigned int mode, void *dev);
    int bridgeFcntl(int fd, int cmd, ...);
    int bridgeStat64(const char *path, struct linux_stat64 *buf);
    int bridgeFstat64(int fd, struct linux_stat64 *buf);
    int bridgePread64(int fd, void *buf, unsigned int count, long long offset);
    int bridgePwrite64(int fd, const void *buf, unsigned int count, long long offset);
    int bridgeFtruncate64(int fd, long long length);
    int bridgeFchmod(int fd, int mode);
    int bridgeFchown(int fd, unsigned int uid, unsigned int gid);
    int bridgeUtimes(const char *path, const void *times);
}; // namespace FileSystemBridge
