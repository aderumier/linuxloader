#if defined(_WIN32) || defined(__MINGW32__)
#include "../redirections/filesystemShared.h"
#include "filesystemBridge.hpp"
#include "libcBridge.hpp"
#include "symbolResolver.hpp"
#include "memoryManager.hpp"
#include "../log/log.h"
#include <process.h>
#include <string>
#include <unordered_map>
#include <vector>
#include <algorithm>
#include <windows.h>
#include <io.h>
#include <direct.h>
#include <cstdarg>
#include "../config/config.h"
#include "../common/gamePath.h"
extern "C" {
#include "../igs/igs.h"
#include "../roxor/roxor.h"
}

extern std::string g_absoluteElfPath;

#define MAP(name, func) SymbolResolver::GetInstance().RegisterVTable(name, reinterpret_cast<void *>(func))


static_assert(sizeof(linux_stat_ver3) == 88, "Linux stat ver3 size mismatch");
static_assert(sizeof(linux_stat64_safe) == 96, "Linux stat64 size mismatch");

extern "C" int linuxEventIsFd(int fd);
extern "C" int linuxEventFcntl(int fd, int cmd, long arg);


// The directory cache, while an IGS game loads: Hero of Robots' Ogre lists
// each media folder once per kind of file it looks for (17 times in a row),
// then stats every match; on Windows each stat is two opens of the file (the
// CRT's _stat64, then the file index). A folder's listing, its file indexes
// included (FileIdBothDirectoryInfo), answers its readdir and the stat of
// its files for 2 s; anything that changes files clears it.
namespace
{
    struct CachedDir
    {
        std::vector<WIN32_FIND_DATAA> entries;
        std::vector<uint64_t> fileIds;
        std::unordered_map<std::string, size_t> byName; // lower case
        DWORD volume = 0;
        ULONGLONG made = 0;
    };
    SRWLOCK dirCacheLock = SRWLOCK_INIT;
    std::unordered_map<std::string, CachedDir> dirCache; // key: lower-case Windows path, no trailing '\'
    volatile LONG dirCacheGeneration, dirCacheBuiltGeneration;
    const ULONGLONG DIR_CACHE_MS = 2000;

    std::string lowerKey(const std::string &path)
    {
        std::string key = path;
        while (key.size() > 1 && (key.back() == '\\' || key.back() == '/'))
            key.pop_back();
        for (char &c : key)
            c = c == '/' ? '\\' : (char)tolower((unsigned char)c);
        return key;
    }

    bool dirCacheOn()
    {
        return isIgsGame() && igsLoading();
    }

    // (with dirCacheLock held) the folder's listing, made if needed; NULL
    // when it cannot be read
    CachedDir *cachedDir(const std::string &winDir)
    {
        ULONGLONG now = GetTickCount64();
        LONG generation = dirCacheGeneration;
        if (generation != dirCacheBuiltGeneration)
        {
            dirCache.clear();
            dirCacheBuiltGeneration = generation;
        }
        std::string key = lowerKey(winDir);
        auto found = dirCache.find(key);
        if (found != dirCache.end() && now - found->second.made < DIR_CACHE_MS)
            return &found->second;
        HANDLE h = CreateFileA(winDir.empty() ? "." : winDir.c_str(), FILE_LIST_DIRECTORY,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                               FILE_FLAG_BACKUP_SEMANTICS, NULL);
        if (h == INVALID_HANDLE_VALUE)
            return NULL;
        CachedDir dir;
        BY_HANDLE_FILE_INFORMATION info;
        if (GetFileInformationByHandle(h, &info))
            dir.volume = info.dwVolumeSerialNumber;
        static thread_local std::vector<unsigned char> buffer(64 * 1024);
        FILE_INFO_BY_HANDLE_CLASS kind = FileIdBothDirectoryRestartInfo;
        bool ok = true;
        while (GetFileInformationByHandleEx(h, kind, buffer.data(), (DWORD)buffer.size()))
        {
            kind = FileIdBothDirectoryInfo;
            for (unsigned char *p = buffer.data();;)
            {
                FILE_ID_BOTH_DIR_INFO *e = (FILE_ID_BOTH_DIR_INFO *)p;
                WIN32_FIND_DATAA d;
                memset(&d, 0, sizeof(d));
                int n = WideCharToMultiByte(CP_ACP, 0, e->FileName, (int)(e->FileNameLength / 2), d.cFileName,
                                            sizeof(d.cFileName) - 1, NULL, NULL);
                d.cFileName[n > 0 ? n : 0] = '\0';
                d.dwFileAttributes = e->FileAttributes;
                d.ftCreationTime = *(FILETIME *)&e->CreationTime;
                d.ftLastAccessTime = *(FILETIME *)&e->LastAccessTime;
                d.ftLastWriteTime = *(FILETIME *)&e->LastWriteTime;
                d.nFileSizeHigh = (DWORD)(e->EndOfFile.QuadPart >> 32);
                d.nFileSizeLow = (DWORD)e->EndOfFile.QuadPart;
                // (names the ANSI code page cannot spell: not cached)
                if (n <= 0 || strchr(d.cFileName, '?'))
                    ok = false;
                std::string lower = d.cFileName;
                for (char &c : lower)
                    c = (char)tolower((unsigned char)c);
                dir.byName[lower] = dir.entries.size();
                dir.entries.push_back(d);
                dir.fileIds.push_back((uint64_t)e->FileId.QuadPart);
                if (!e->NextEntryOffset)
                    break;
                p += e->NextEntryOffset;
            }
        }
        DWORD error = GetLastError();
        CloseHandle(h);
        if (!ok || error != ERROR_NO_MORE_FILES)
            return NULL;
        dir.made = now;
        CachedDir &kept = dirCache[key];
        kept = std::move(dir);
        return &kept;
    }
}

// Something changed files: the listings are thrown away.
extern "C" void fsDirCacheChanged(void)
{
    InterlockedIncrement(&dirCacheGeneration);
}

namespace
{
    // The writes' bridges: the listings thrown away first.
    FILE *cacheFopen(const char *path, const char *mode)
    {
        if (mode && strpbrk(mode, "wa+"))
            fsDirCacheChanged();
        return sharedFopen(path, mode);
    }
    FILE *cacheFopen64(const char *path, const char *mode)
    {
        if (mode && strpbrk(mode, "wa+"))
            fsDirCacheChanged();
        return sharedFopen64(path, mode);
    }
    int cacheOpen(const char *path, int flags, int mode)
    {
        if (flags & 0x243) // O_WRONLY, O_RDWR, O_CREAT, O_TRUNC
            fsDirCacheChanged();
        return sharedOpen(path, flags, mode);
    }
    int cacheWrite(int fd, const void *buf, size_t count)
    {
        fsDirCacheChanged();
        return sharedWrite(fd, buf, count);
    }
    int cacheMkdir(const char *path, mode_t mode)
    {
        fsDirCacheChanged();
        return sharedMkdir(path, mode);
    }
    int cacheRemove(const char *path)
    {
        fsDirCacheChanged();
        return sharedRemove(path);
    }
}

namespace FileSystemBridge
{

    void initBridges()
    {
        log_info("Initializing FileSystemBridge...");

        // Standard I/O functions
        MAP("fopen", cacheFopen);
        MAP("fread", sharedFread);
        MAP("fwrite", bridgeFwrite);
        MAP("fseek", sharedFseek);
        MAP("ftell", sharedFtell);
        MAP("fclose", sharedFclose);
        MAP("ferror", bridgeFerror);
        MAP("rewind", sharedRewind);
        MAP("feof", bridgeFeof);
        MAP("fgets", sharedFgets);
        MAP("fgetc", bridgeFgetc);
        MAP("fflush", fflush);
        MAP("fputs", bridgeFputs);
        MAP("fputc", bridgeFputc);
        MAP("getc", bridgeGetc);
        MAP("_IO_getc", bridgeGetc);
        MAP("ungetc", bridgeUngetc);

        MAP("flock", LibcBridge::bridgeStubSuccess);

        // LFS (Large File Support) functions
        MAP("fopen64", cacheFopen64);
        MAP("fseeko64", sharedFseek);
        MAP("lseek64", _lseeki64);
        MAP("ftello64", sharedFtell);

        MAP("fileno", bridgeFileno);
        MAP("_fileno", bridgeFileno);

        // POSIX low-level I/O functions
        MAP("read", sharedRead);
        MAP("write", cacheWrite);
        MAP("__write", sharedWrite);
        MAP("close", sharedClose);
        MAP("lseek", bridgeLseek);
        MAP("open", cacheOpen);
        MAP("open64", cacheOpen);
        MAP("readlink", bridgeReadlink);
        MAP("fdopen", bridgeFdopen);
        MAP("setvbuf", bridgeSetvbuf);
        MAP("writev", bridgeWritev);
        MAP("readv", bridgeReadv);
        MAP("dup", bridgeDup);
        MAP("aio_read", bridgeAioRead);
        MAP("aio_read64", bridgeAioRead);
        MAP("aio_error", bridgeAioError);
        MAP("aio_error64", bridgeAioError);
        MAP("aio_suspend", bridgeAioSuspend);
        MAP("aio_suspend64", bridgeAioSuspend);

        // file IO
        MAP("fsync", bridgeFsync);
        MAP("sync", bridgeSync);
        MAP("fdatasync", bridgeFdatasync);
        MAP("access", bridgeAccess);
        MAP("chmod", bridgeChmod);
        MAP("chdir", bridgeChdir);

        MAP("ioctl", sharedIoctl);
        MAP("select", sharedSelect);
        MAP("creat", bridgeCreat);
        MAP("mkdir", cacheMkdir);
        MAP("rmdir", bridgeRmdir);
        MAP("getcwd", bridgeGetcwd);
        MAP("opendir", bridgeOpendir);
        MAP("readdir", bridgeReaddir);
        MAP("readdir_r", bridgeReaddir_r);
        MAP("readdir64", bridgeReaddir64);
        MAP("rewinddir", bridgeRewinddir);
        MAP("readdir64_r", bridgeReaddir64_r);
        MAP("closedir", bridgeClosedir);
        MAP("scandir", bridgeScandir);
        MAP("alphasort", bridgeAlphasort);
        MAP("clearerr", clearerr);

        MAP("unlink", bridgeUnlink);
        MAP("remove", cacheRemove);
        MAP("rename", bridgeRename);

        MAP("stat", bridgeStat);
        MAP("fstat", bridgeFstat);
        MAP("__xstat", bridgeXstat);
        MAP("__xstat64", bridgeXstat64);
        MAP("__lxstat", bridgeLxstat);
        MAP("__fxstat", bridgeFxstat);
        MAP("__fxstat64", bridgeFxstat64);
        MAP("stat64", bridgeStat64);
        MAP("lstat64", bridgeStat64);
        MAP("fstat64", bridgeFstat64);
        MAP("fcntl64", bridgeFcntl);
        MAP("pread64", bridgePread64);
        MAP("pwrite64", bridgePwrite64);
        MAP("ftruncate64", bridgeFtruncate64);
        MAP("fchmod", bridgeFchmod);
        MAP("fchown", bridgeFchown);
        MAP("utimes", bridgeUtimes);
        MAP("__xmknod", bridgeXmknod);
        MAP("fcntl", bridgeFcntl);
        MAP("__lxstat64", bridgeLxstat64);
    }

    size_t bridgeFwrite(const void *ptr, size_t size, size_t count, FILE *stream)
    {
        log_trace("Intercepted fwrite: %p %zu %zu %p", ptr, size, count, stream);
        return fwrite(ptr, size, count, stream);
    }

    int bridgeFerror(FILE *stream)
    {
        log_trace("Intercepted ferror: %p", stream);
        return ferror(stream);
    }

    int bridgeFeof(FILE *stream)
    {
        log_trace("Intercepted feof: %p", stream);
        return feof(stream);
    }

    // A read of stdin that would wait: the games poll it after making the
    // terminal non-blocking (tcsetattr VMIN 0: WMMT3's igAGLEKeyboard, each
    // frame), and on Windows it is the console (or a pipe) that nobody types
    // into: EOF, as the non-blocking terminal says, instead of hanging.
    bool stdinWouldBlock(FILE *stream)
    {
        if (stream != stdin)
            return false;
        HANDLE h = GetStdHandle(STD_INPUT_HANDLE);
        DWORD available = 0;
        switch (h && h != INVALID_HANDLE_VALUE ? GetFileType(h) : FILE_TYPE_UNKNOWN)
        {
        case FILE_TYPE_DISK:
            return false;
        case FILE_TYPE_PIPE:
            return !PeekNamedPipe(h, NULL, 0, NULL, &available, NULL) || available == 0;
        case FILE_TYPE_CHAR:
            return true; // the console: line input, it would wait for Enter
        default:
            return false;
        }
    }

    int bridgeFgetc(FILE *stream)
    {
        log_trace("Intercepted fgetc: %p", stream);
        if (stdinWouldBlock(stream))
            return EOF;
        return fgetc(stream);
    }

    int bridgeFileno(FILE *stream)
    {
        log_trace("Intercepted fileno: %p", stream);
        return fileno(stream);
    }

    long int bridgeLseek(int fd, long int offset, int whence)
    {
        log_trace("Intercepted lseek: %d %ld %d", fd, offset, whence);
        return lseek(fd, offset, whence);
    }

    int bridgeReadlink(const char *path, char *buf, size_t bufsiz)
    {
        log_trace("Intercepted readlink: %s", path ? path : "NULL");
        if (!path || !buf || bufsiz == 0)
            return -1;

        // /proc/self/exe, or /proc/<our pid>/exe (Monopoly: its own folder from getpid's)
        char ownPid[32];
        snprintf(ownPid, sizeof(ownPid), "/proc/%lu/exe", (unsigned long)_getpid());
        if (strcmp(path, "/proc/self/exe") == 0 || strcmp(path, ownPid) == 0)
        {
            const char *elfPath = g_absoluteElfPath.c_str();
            if (elfPath[0] == '\0')
            {
                log_warn("readlink: /proc/self/exe requested but ELF path not set");
                return -1;
            }
            size_t len = strlen(elfPath);
            if (len > bufsiz)
                len = bufsiz;
            memcpy(buf, elfPath, len);
            return (int)len;
        }
        log_error("readlink not implemented for %s", path);
        return -1;
    }

    FILE *bridgeFdopen(int fd, const char *mode)
    {
        log_trace("Intercepted fdopen");
        // Binary, as on Linux (filesystemShared.c).
        char modeBuf[16];
        return fdopen(fd, binaryMode(mode, modeBuf, sizeof(modeBuf)));
    }

    int bridgeSetvbuf(FILE *stream, char *buf, int mode, size_t size)
    {
        log_trace("Intercepted setvbuf");
        return setvbuf(stream, buf, mode, size);
    }

    size_t bridgeWritev(int fd, const struct iovec *iov, int iovcnt)
    {
        log_trace("Intercepted writev");
        size_t total_written = 0;
        for (int i = 0; i < iovcnt; ++i)
        {
            int written = _write(fd, iov[i].iov_base, iov[i].iov_len);
            if (written < 0)
            {
                if (total_written == 0)
                    return -1;
                break;
            }
            total_written += written;
            if ((size_t)written < iov[i].iov_len)
                break;
        }
        return total_written;
    }

    ssize_t bridgeReadv(int fd, const struct iovec *iov, int iovcnt)
    {
        log_trace("Intercepted readv");
        ssize_t total_read = 0;
        for (int i = 0; i < iovcnt; ++i)
        {
            int bytes_read = _read(fd, iov[i].iov_base, iov[i].iov_len);
            if (bytes_read < 0)
            {
                if (total_read == 0)
                    return -1;
                break;
            }
            total_read += bytes_read;
            if ((size_t)bytes_read < iov[i].iov_len)
                break;
            if (bytes_read == 0)
                break; // EOF
        }
        return total_read;
    }

    // glibc's i386 struct aiocb, the fields used: aio_fildes at 0, aio_buf
    // at 12, aio_nbytes at 16, __error_code at 96, __return_value at 100,
    // aio_offset at 104 (aio_read64's 64-bit one there too). Target: Terror
    // Gold streams its files with aio_read then polls aio_error (EINPROGRESS
    // 115, else done): the read is made at once.
    int bridgeAioRead(void *aiocb)
    {
        uint8_t *cb = (uint8_t *)aiocb;
        int fd = *(int *)(cb + 0);
        void *buf = *(void **)(cb + 12);
        size_t nbytes = *(size_t *)(cb + 16);
        int64_t offset = *(int32_t *)(cb + 104);
        int result = -1, error = 0;

        if (_lseeki64(fd, offset, SEEK_SET) < 0 || (result = _read(fd, buf, (unsigned)nbytes)) < 0)
            error = errno ? errno : 5; // EIO
        *(int *)(cb + 96) = error;
        *(int *)(cb + 100) = result;
        return 0;
    }

    int bridgeAioError(const void *aiocb)
    {
        return *(const int *)((const uint8_t *)aiocb + 96);
    }

    int bridgeAioSuspend(const void *const list[], int count, const void *timeout)
    {
        (void)list;
        (void)count;
        (void)timeout;
        return 0;
    }

    int bridgeDup(int fd)
    {
        log_trace("Intercepted dup: %d", fd);
        return dup(fd);
    }

    extern "C" int bridgeFsync(int fd)
    {
        return _commit(fd);
    }
    extern "C" int bridgeFdatasync(int fd)
    {
        return _commit(fd);
    }
    extern "C" void bridgeSync(void)
    {
        _flushall();
    }

    int bridgeAccess(const char *pathname, int mode)
    {
        char pathBuf[MAX_PATH];
        pathname = gameRedirectPath(pathname, pathBuf, sizeof(pathBuf));

        if (pathname && strstr(pathname, "/dev/") != NULL)
        {
            return 0; // Success
        }
        if (mode == 1)
            mode = 0;
        return _access(pathname, mode);
    }

    int bridgeChdir(const char *path)
    {
        fsDirCacheChanged();
        char pathBuf[MAX_PATH];
        path = gameRedirectPath(path, pathBuf, sizeof(pathBuf));
        char winPath[MAX_PATH];
        ConvertPath(winPath, path, MAX_PATH);
        log_debug("chdir: %s (as %s)", path, winPath);
        return _chdir(winPath);
    }

    int bridgeChmod(const char *filename, int pmode)
    {
        return _chmod(filename, pmode);
    }

    int bridgeCreat(const char *pathname, int mode)
    {
        fsDirCacheChanged();
        if (strncmp(pathname, "/tmp", 4) == 0)
            pathname += 1;

        if (strncmp(pathname, "/var/tmp", 8) == 0)
            pathname += 5;

        char winPath[MAX_PATH];
        ConvertPath(winPath, pathname, MAX_PATH);
        return _creat(winPath, mode);
    }

    int bridgeRmdir(const char *path)
    {
        fsDirCacheChanged();
        if (strncmp(path, "/home/disk2/ram/tmp", 4) == 0)
            return 0;

        char winPath[MAX_PATH];
        ConvertPath(winPath, path, MAX_PATH);
        return _rmdir(winPath);
    }

    // Tux Racer's Tcl takes its course's cup folder out of [pwd] by its
    // last '/': its directory with the separators of its Linux.
    static char *slashedCwd(char *path)
    {
        if (path && isRoxorGame())
            for (char *c = path; *c; c++)
                if (*c == '\\')
                    *c = '/';
        return path;
    }

    char *bridgeGetcwd(char *buf, size_t size)
    {
        if (buf != nullptr)
            return slashedCwd(_getcwd(buf, (int)size));
        char *tmp = slashedCwd(_getcwd(NULL, 0));
        if (!tmp)
            return nullptr;
        size_t len = strlen(tmp) + 1;
        if (size > 0 && size < len)
            len = size;
        char *aligned_ptr = (char *)_aligned_malloc(len, 16);
        if (aligned_ptr)
        {
            strncpy(aligned_ptr, tmp, len);
            aligned_ptr[len - 1] = '\0';
        }
        free(tmp); // _getcwd's, the CRT malloc's
        return aligned_ptr;
    }
} // namespace FileSystemBridge

extern "C"
{
    // FindNextFile, or the cached listing's next entry
    static bool dirNext(DIR_Impl *dir)
    {
        if (dir->hFind == INVALID_HANDLE_VALUE)
        {
            if (dir->cachedNext >= dir->cached.size())
                return false;
            dir->findData = dir->cached[dir->cachedNext++];
            return true;
        }
        return FindNextFileA(dir->hFind, &dir->findData) != 0;
    }

    void *bridgeOpendir(const char *name)
    {
        log_debug("opendir(\"%s\")", name);

        // Every failure sets errno, as libc's: libusb-0.1 returns -errno from
        // its bus scan, and a 0 there is a success that walks its uninitialized
        // list (Cruis'n Blast overwrote its return address on a PC with no
        // /dev/bus/usb).
        if(strncmp(name, "/proc", 5) == 0)
        {
            errno = ENOENT;
            return 0;
        }

        char pathBuf[MAX_PATH];
        name = gameRedirectPath(name, pathBuf, sizeof(pathBuf));

        char winPath[MAX_PATH];
        ConvertPath(winPath, name, MAX_PATH);

        if (strcmp(winPath, "\\home\\disk1\\rankingdata") == 0 &&
            (getConfig()->gameGroup == GROUP_OUTRUN || getConfig()->gameGroup == GROUP_OUTRUN_TEST))
        {
            strcpy(winPath, ".\\rankingdata");
        }

        if(strcmp(winPath, "\\tmp\\") == 0)
        {
            strcpy(winPath, ".\\tmp\\");
        }

        std::string searchPath = winPath;
        if (searchPath.empty())
        {
            errno = ENOENT;
            return NULL;
        }

        if (searchPath.back() == '/' || searchPath.back() == '\\')
        {
            searchPath += "*";
        }
        else
        {
            searchPath += "\\*";
        }

        DIR_Impl *dir = new DIR_Impl();
        dir->path = name; // logging uses original name
        dir->search = searchPath;
        if (dirCacheOn())
        {
            AcquireSRWLockExclusive(&dirCacheLock);
            CachedDir *cached = cachedDir(searchPath.substr(0, searchPath.size() - 2));
            if (cached && !cached->entries.empty())
                dir->cached = cached->entries;
            ReleaseSRWLockExclusive(&dirCacheLock);
            if (!dir->cached.empty())
            {
                dir->hFind = INVALID_HANDLE_VALUE;
                dir->findData = dir->cached[0];
                dir->cachedNext = 1;
                dir->first_read = true;
                dir->finished = false;
                return (void *)dir;
            }
        }
        dir->hFind = FindFirstFileA(searchPath.c_str(), &dir->findData);

        if (dir->hFind == INVALID_HANDLE_VALUE)
        {
            delete dir;
            errno = ENOENT;
            return NULL;
        }

        dir->first_read = true;
        dir->finished = false;
        return (void *)dir;
    }

    struct linux_dirent *bridgeReaddir(void *dirp)
    {
        if (!dirp)
            return NULL;
        DIR_Impl *dir = (DIR_Impl *)dirp;

        if (dir->finished)
            return NULL;

        if (dir->first_read)
        {
            dir->first_read = false;
        }
        else
        {
            if (!dirNext(dir))
            {
                dir->finished = true;
                return NULL;
            }
        }

        memset(&dir->ent, 0, sizeof(linux_dirent));
        dir->ent.d_ino = 1;
        dir->ent.d_off = 0;

        strncpy(dir->ent.d_name, dir->findData.cFileName, 260);
        dir->ent.d_reclen = (unsigned short)strlen(dir->ent.d_name);

        if (dir->findData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            dir->ent.d_type = 4; // DT_DIR
        }
        else
        {
            dir->ent.d_type = 8; // DT_REG
        }

        return &dir->ent;
    }

    // readdir's entry as the 64-bit layout (Dead Heat), kept in the DIR.
    struct linux_dirent64 *bridgeReaddir64(void *dirp)
    {
        struct linux_dirent *e = bridgeReaddir(dirp);
        if (!e)
            return NULL;
        DIR_Impl *dir = (DIR_Impl *)dirp;
        memset(&dir->ent64, 0, sizeof(dir->ent64));
        dir->ent64.d_ino = 1;
        dir->ent64.d_type = e->d_type;
        strncpy(dir->ent64.d_name, e->d_name, sizeof(dir->ent64.d_name) - 1);
        dir->ent64.d_reclen = (unsigned short)sizeof(dir->ent64);
        return &dir->ent64;
    }

    // Back to the first entry: the search started again.
    void bridgeRewinddir(void *dirp)
    {
        if (!dirp)
            return;
        DIR_Impl *dir = (DIR_Impl *)dirp;
        if (dir->hFind == INVALID_HANDLE_VALUE && !dir->cached.empty())
        {
            dir->findData = dir->cached[0];
            dir->cachedNext = 1;
            dir->first_read = true;
            dir->finished = false;
            return;
        }
        if (dir->hFind != INVALID_HANDLE_VALUE)
            FindClose(dir->hFind);
        dir->hFind = FindFirstFileA(dir->search.c_str(), &dir->findData);
        dir->first_read = true;
        dir->finished = dir->hFind == INVALID_HANDLE_VALUE;
    }

    int bridgeReaddir64_r(void *dirp, struct linux_dirent64 *entry, struct linux_dirent64 **result)
    {
        if (!dirp || !entry || !result)
            return -1;
        DIR_Impl *dir = (DIR_Impl *)dirp;
        if (dir->finished)
        {
            *result = NULL;
            return 0;
        }
        if (dir->first_read)
        {
            dir->first_read = false;
        }
        else
        {
            if (!dirNext(dir))
            {
                dir->finished = true;
                *result = NULL;
                return 0;
            }
        }
        memset(entry, 0, sizeof(struct linux_dirent64));
        entry->d_ino = 1;
        entry->d_off = 0;
        strncpy(entry->d_name, dir->findData.cFileName, 255);
        entry->d_reclen = (unsigned short)strlen(entry->d_name);
        if (dir->findData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            entry->d_type = 4; // DT_DIR
        }
        else
        {
            entry->d_type = 8; // DT_REG
        }
        *result = entry;
        return 0;
    }

    int bridgeReaddir_r(void *dirp, struct linux_dirent *entry, struct linux_dirent **result)
    {
        if (!dirp || !entry || !result)
            return -1;
        DIR_Impl *dir = (DIR_Impl *)dirp;
        if (dir->finished)
        {
            *result = NULL;
            return 0;
        }
        if (dir->first_read)
        {
            dir->first_read = false;
        }
        else
        {
            if (!dirNext(dir))
            {
                dir->finished = true;
                *result = NULL;
                return 0;
            }
        }
        memset(entry, 0, sizeof(struct linux_dirent));
        entry->d_ino = 1;
        entry->d_off = 0;
        strncpy(entry->d_name, dir->findData.cFileName, 259);
        entry->d_reclen = (unsigned short)strlen(entry->d_name);
        if (dir->findData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            entry->d_type = 4; // DT_DIR
        }
        else
        {
            entry->d_type = 8; // DT_REG
        }
        *result = entry;
        return 0;
    }

    // scandir: the entries and their list in the game's heap, which frees
    // them (Gaelco Championship Tuning Race's record files).
    int bridgeScandir(const char *name, struct linux_dirent ***namelist,
                      int (*filter)(const struct linux_dirent *),
                      int (*compar)(const struct linux_dirent **, const struct linux_dirent **))
    {
        void *dirp = bridgeOpendir(name);
        if (!dirp)
            return -1;
        struct linux_dirent **list = NULL;
        int count = 0, capacity = 0;
        for (struct linux_dirent *ent; (ent = bridgeReaddir(dirp));)
        {
            if (filter && !filter(ent))
                continue;
            if (count == capacity)
            {
                capacity = capacity ? capacity * 2 : 16;
                list = (struct linux_dirent **)MemoryManager::customRealloc(list, capacity * sizeof(*list));
            }
            list[count] = (struct linux_dirent *)MemoryManager::customMalloc(sizeof(struct linux_dirent));
            memcpy(list[count++], ent, sizeof(struct linux_dirent));
        }
        bridgeClosedir(dirp);
        if (compar && count > 1)
            qsort(list, count, sizeof(*list), (int (*)(const void *, const void *))compar);
        *namelist = list;
        return count;
    }

    int bridgeAlphasort(const struct linux_dirent **a, const struct linux_dirent **b)
    {
        return strcmp((*a)->d_name, (*b)->d_name);
    }

    int bridgeClosedir(void *dirp)
    {
        if (!dirp)
            return -1;
        DIR_Impl *dir = (DIR_Impl *)dirp;
        if (dir->hFind != INVALID_HANDLE_VALUE)
        {
            FindClose(dir->hFind);
        }
        delete dir;
        return 0;
    }


    int bridgeUnlink(const char *pathname)
    {
        fsDirCacheChanged();
        char pathBuf[MAX_PATH];
        pathname = gameRedirectPath(pathname, pathBuf, sizeof(pathBuf));
        if (strncmp(pathname, "/tmp", 4) == 0)
        {
            pathname += 1;
        }
        return _unlink(pathname);
    }

    int bridgeRename(const char *oldpath, const char *newpath)
    {
        fsDirCacheChanged();
        log_debug("rename(\" % s\", \" % s\")", oldpath, newpath);
        char oldBuf[MAX_PATH];
        oldpath = gameRedirectPath(oldpath, oldBuf, sizeof(oldBuf));
        char newBuf[MAX_PATH];
        newpath = gameRedirectPath(newpath, newBuf, sizeof(newBuf));
        char winOld[MAX_PATH];
        char winNew[MAX_PATH];
        ConvertPath(winOld, oldpath, MAX_PATH);
        ConvertPath(winNew, newpath, MAX_PATH);
        return rename(winOld, winNew);
    }

    static void CopyStatVer3(const struct _stat64 &src, void *dst_ptr)
    {
        struct linux_stat_ver3 *dst = (struct linux_stat_ver3 *)dst_ptr;
        memset(dst, 0, sizeof(struct linux_stat_ver3));

        dst->st_dev = (uint64_t)src.st_dev;
        dst->st_ino = (uint32_t)src.st_ino;
        dst->st_nlink = src.st_nlink;
        dst->st_uid = src.st_uid;
        dst->st_gid = src.st_gid;
        dst->st_rdev = (uint64_t)src.st_rdev;
        dst->st_size = (int32_t)src.st_size; // 32-bit size
        dst->st_blksize = 4096;
        dst->st_blocks = (int32_t)((src.st_size + 511) / 512);
        dst->st_atime = (uint32_t)src.st_atime;
        dst->st_mtime = (uint32_t)src.st_mtime;
        dst->st_ctime = (uint32_t)src.st_ctime;

        dst->st_mode = 0;
        if (src.st_mode & _S_IFDIR)
            dst->st_mode |= LINUX_S_IFDIR;
        if (src.st_mode & _S_IFREG)
            dst->st_mode |= LINUX_S_IFREG;
        if (src.st_mode & _S_IFCHR)
            dst->st_mode |= LINUX_S_IFCHR;
        if (src.st_mode & _S_IFIFO)
            dst->st_mode |= LINUX_S_IFIFO;
        dst->st_mode |= (src.st_mode & 0777);
    }

    static void CopyStat64(const struct _stat64 &src, void *dst_ptr)
    {
        struct linux_stat64_safe dst;
        memset(&dst, 0, sizeof(dst));

        dst.st_dev = (unsigned long)(src.st_dev & 0xFFFFFFFF);
        dst.st_dev_high = (unsigned long)(((uint64_t)src.st_dev >> 32) & 0xFFFFFFFF);

        dst.st_nlink = (unsigned long)src.st_nlink;
        dst.st_uid = (unsigned long)src.st_uid;
        dst.st_gid = (unsigned long)src.st_gid;

        dst.st_rdev = (unsigned long)(src.st_rdev & 0xFFFFFFFF);
        dst.st_rdev_high = (unsigned long)(((uint64_t)src.st_rdev >> 32) & 0xFFFFFFFF);

        dst.st_size = (long)(src.st_size & 0xFFFFFFFF);
        dst.st_size_high = (long)((src.st_size >> 32) & 0xFFFFFFFF);

        dst.st_blksize = 4096;

        unsigned long long blocks = (src.st_size + 511) / 512;
        dst.st_blocks = (unsigned long)(blocks & 0xFFFFFFFF);
        dst.st_blocks_high = (unsigned long)((blocks >> 32) & 0xFFFFFFFF);

        dst.st_atim.tv_sec = (int32_t)src.st_atime;
        dst.st_atim.tv_nsec = 0;
        dst.st_mtim.tv_sec = (int32_t)src.st_mtime;
        dst.st_mtim.tv_nsec = 0;
        dst.st_ctim.tv_sec = (int32_t)src.st_ctime;
        dst.st_ctim.tv_nsec = 0;

        dst.st_ino = (unsigned long)(src.st_ino & 0xFFFFFFFF);

        dst.st_mode = 0;
        if (src.st_mode & _S_IFDIR)
            dst.st_mode |= LINUX_S_IFDIR;
        if (src.st_mode & _S_IFREG)
            dst.st_mode |= LINUX_S_IFREG;
        if (src.st_mode & _S_IFCHR)
            dst.st_mode |= LINUX_S_IFCHR;
        if (src.st_mode & _S_IFIFO)
            dst.st_mode |= LINUX_S_IFIFO;
        dst.st_mode |= (src.st_mode & 0777);

        memcpy(dst_ptr, &dst, sizeof(dst));
    }

    // The file's identity: the CRT's _stat64 has no inode (0 for every file),
    // and SQLite keys its in-process locks by st_dev/st_ino: all databases
    // then share one lock, the second one opened is "busy" for ever (WMMT4's
    // billing00..billing0N). Windows' volume serial and file index instead.
    static void SetFileId(HANDLE h, void *buf, bool use_stat64)
    {
        BY_HANDLE_FILE_INFORMATION info;
        if (h == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(h, &info))
            return;
        uint32_t ino = info.nFileIndexLow ^ (info.nFileIndexHigh * 0x9e3779b1u);
        if (use_stat64)
        {
            struct linux_stat64_safe *dst = (struct linux_stat64_safe *)buf;
            dst->st_dev = info.dwVolumeSerialNumber;
            dst->st_dev_high = 0;
            memcpy(dst->pad + 4, &ino, 4); // __st_ino
            dst->st_ino = ino;
        }
        else
        {
            struct linux_stat_ver3 *dst = (struct linux_stat_ver3 *)buf;
            dst->st_dev = info.dwVolumeSerialNumber;
            dst->st_ino = ino;
        }
    }

    static void SetPathFileId(const char *winPath, void *buf, bool use_stat64)
    {
        HANDLE h = CreateFileA(winPath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                               OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
        if (h == INVALID_HANDLE_VALUE)
            return;
        SetFileId(h, buf, use_stat64);
        CloseHandle(h);
    }

    static void SetFdFileId(int fd, void *buf, bool use_stat64)
    {
        SetFileId((HANDLE)_get_osfhandle(fd), buf, use_stat64);
    }

    // A file in a cached listing: its stat as _stat64 and SetPathFileId
    // give it (the CRT's mode bits, times, size; the volume and file index).
    static bool statFromDirCache(const char *winPath, void *buf, bool use_stat64)
    {
        const char *slash = strrchr(winPath, '\\');
        if (!slash || !slash[1] || strchr(winPath, '*') || strchr(winPath, '?'))
            return false;
        std::string name = slash + 1;
        for (char &c : name)
            c = (char)tolower((unsigned char)c);
        if (name == "." || name == "..")
            return false;
        AcquireSRWLockExclusive(&dirCacheLock);
        CachedDir *dir = cachedDir(std::string(winPath, slash - winPath));
        auto found = dir ? dir->byName.find(name) : std::unordered_map<std::string, size_t>::iterator();
        bool hit = dir && found != dir->byName.end();
        WIN32_FIND_DATAA d;
        uint64_t fileId = 0;
        DWORD volume = 0;
        if (hit)
        {
            d = dir->entries[found->second];
            fileId = dir->fileIds[found->second];
            volume = dir->volume;
        }
        ReleaseSRWLockExclusive(&dirCacheLock);
        // (a reparse point: the CRT follows it, the listing does not)
        if (!hit || (d.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
            return false;

        auto toTime = [](const FILETIME &t) -> __time64_t {
            uint64_t v = ((uint64_t)t.dwHighDateTime << 32) | t.dwLowDateTime;
            return v ? (__time64_t)(v / 10000000ULL - 11644473600ULL) : 0;
        };
        struct _stat64 st;
        memset(&st, 0, sizeof(st));
        unsigned short mode = (d.dwFileAttributes & FILE_ATTRIBUTE_READONLY) ? _S_IREAD : (_S_IREAD | _S_IWRITE);
        if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            mode |= _S_IFDIR | _S_IEXEC;
        else
        {
            mode |= _S_IFREG;
            const char *dot = strrchr(d.cFileName, '.');
            if (dot && (!_stricmp(dot, ".exe") || !_stricmp(dot, ".cmd") || !_stricmp(dot, ".bat") || !_stricmp(dot, ".com")))
                mode |= _S_IEXEC;
        }
        mode |= (mode & 0700) >> 3;
        mode |= (mode & 0700) >> 6;
        st.st_mode = mode;
        st.st_nlink = 1;
        st.st_size = (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? 0 : (((__int64)d.nFileSizeHigh << 32) | d.nFileSizeLow);
        st.st_mtime = toTime(d.ftLastWriteTime);
        st.st_atime = d.ftLastAccessTime.dwLowDateTime || d.ftLastAccessTime.dwHighDateTime ? toTime(d.ftLastAccessTime) : st.st_mtime;
        st.st_ctime = d.ftCreationTime.dwLowDateTime || d.ftCreationTime.dwHighDateTime ? toTime(d.ftCreationTime) : st.st_mtime;
        st.st_dev = st.st_rdev = winPath[1] == ':' ? (unsigned)(tolower((unsigned char)winPath[0]) - 'a') : (unsigned)_getdrive() - 1;
        if (use_stat64)
            CopyStat64(st, buf);
        else
            CopyStatVer3(st, buf);
        // (SetFileId's)
        uint32_t ino = (uint32_t)fileId ^ ((uint32_t)(fileId >> 32) * 0x9e3779b1u);
        if (use_stat64)
        {
            struct linux_stat64_safe *dst = (struct linux_stat64_safe *)buf;
            dst->st_dev = volume;
            dst->st_dev_high = 0;
            memcpy(dst->pad + 4, &ino, 4);
            dst->st_ino = ino;
        }
        else
        {
            struct linux_stat_ver3 *dst = (struct linux_stat_ver3 *)buf;
            dst->st_dev = volume;
            dst->st_ino = ino;
        }
        return true;
    }

    static int myStatImpl(const char *path, void *buf, bool use_stat64)
    {
        char pathBuf[MAX_PATH];
        path = gameRedirectPath(path, pathBuf, sizeof(pathBuf));

        if (strncmp(path, "/tmp", 4) == 0)
            path += 1;

        if (strncmp(path, "/var/tmp", 8) == 0)
            path += 5;

        if (path && (strstr(path, "/dev/") != NULL || strstr(path, "i2c/") != NULL || strstr(path, "ttyS") != NULL))
        {
            log_debug("stat: Spoofing virtual device for %s", path);

            if (use_stat64)
            {
                struct linux_stat64_safe *s = (struct linux_stat64_safe *)buf;
                memset(s, 0, sizeof(*s));
                s->st_mode = LINUX_S_IFCHR | 0666;
                s->st_rdev = 1;
                s->st_nlink = 1;
            }
            else
            {
                struct linux_stat_ver3 *s = (struct linux_stat_ver3 *)buf;
                memset(s, 0, sizeof(*s));
                s->st_mode = LINUX_S_IFCHR | 0666;
                s->st_rdev = 1;
                s->st_nlink = 1;
            }
            return 0;
        }

        struct _stat64 win_stat;
        char winPath[MAX_PATH];
        ConvertPath(winPath, path, MAX_PATH);
        // The root, "/": the current drive's ("\\" alone fails); Orange
        // County Choppers Pinball's directory maker checks it is one, and
        // retries forever otherwise.
        if (!strcmp(winPath, "\\") && _getcwd(winPath, MAX_PATH) && winPath[0] && winPath[1] == ':')
            winPath[3] = '\0', winPath[2] = '\\';
        log_debug("stat: %s (as %s)", path, winPath);
        if (dirCacheOn() && statFromDirCache(winPath, buf, use_stat64))
            return 0;
        if (_stat64(winPath, &win_stat) != 0)
        {
            log_debug("stat failed: %s", path);
            errno = ENOENT;
            return -1;
        }

        if (use_stat64)
        {
            CopyStat64(win_stat, buf);
        }
        else
        {
            CopyStatVer3(win_stat, buf);
        }
        SetPathFileId(winPath, buf, use_stat64);

        return 0;
    }

    int bridgeStat(const char *path, struct linux_stat64 *buf)
    {
        return myStatImpl(path, buf, false);
    }

    int bridgeFstat(int fd, struct linux_stat64 *buf)
    {
        log_debug("fstat called: fd=%d", fd);
        struct _stat64 win_stat;
        if (_fstat64(fd, &win_stat) != 0)
            return -1;
        CopyStatVer3(win_stat, buf);
        SetFdFileId(fd, buf, false);
        return 0;
    }

    int bridgeXstat(int ver, const char *path, struct linux_stat *buf)
    {
        log_debug("__xstat called: ver=%d, path=\"%s\"", ver, path);
        return myStatImpl(path, buf, false);
    }

    int bridgeXstat64(int ver, const char *path, struct linux_stat64 *buf)
    {
        log_debug("__xstat64 called: ver=%d, path=\" % s\"", ver, path);
        return myStatImpl(path, buf, true);
    }

    int bridgeLxstat(int ver, const char *path, struct linux_stat *buf)
    {
        log_debug("__lxstat called: ver=%d, path=\" % s\"", ver, path);
        return bridgeXstat(ver, path, buf);
    }

    int bridgeLxstat64(int ver, const char *path, struct linux_stat64 *buf)
    {
        log_debug("__lxstat64 called: ver=%d, path=\" % s\"", ver, path);
        return bridgeXstat64(ver, path, buf);
    }

    int bridgeFxstat(int ver, int fd, struct linux_stat *buf)
    {
        log_debug("__fxstat called: ver=%d, fd=%d", ver, fd);
        if (!buf)
            return -1;
        struct _stat64 win_stat;
        if (_fstat64(fd, &win_stat) != 0)
            return -1;

        CopyStatVer3(win_stat, buf);
        SetFdFileId(fd, buf, false);
        return 0;
    }

    int bridgeFxstat64(int ver, int fd, struct linux_stat64 *buf)
    {
        log_debug("__fxstat64 called: ver=%d, fd=%d", ver, fd);
        if (!buf)
            return -1;
        struct _stat64 win_stat;
        if (_fstat64(fd, &win_stat) != 0)
            return -1;

        CopyStat64(win_stat, buf);
        SetFdFileId(fd, buf, true);
        return 0;
    }

    int bridgeFstat64(int fd, struct linux_stat64 *buf)
    {
        return bridgeFxstat64(3, fd, buf);
    }

    int bridgeXmknod(int ver, const char *path, unsigned int mode, void *dev)
    {
        log_debug("__xmknod called: ver=%d, path=\"%s\", mode=0x%x", ver, path, mode);
        return 0;
    }

    extern "C" int bridgeIsSocket(int fd);
    extern "C" int bridgeSocketFcntl(int fd, int cmd, long arg);

    // The large-file names of the stat and file calls (glibc's without
    // _FILE_OFFSET_BITS' aliases: The Act's repacked sqlite and ffmpeg).
    int bridgeStat64(const char *path, struct linux_stat64 *buf)
    {
        return myStatImpl(path, buf, true);
    }

    int bridgeFstat64(int fd, struct linux_stat64 *buf);

    int bridgePread64(int fd, void *buf, unsigned int count, long long offset)
    {
        long long here = _lseeki64(fd, 0, SEEK_CUR);
        if (here < 0 || _lseeki64(fd, offset, SEEK_SET) < 0)
            return -1;
        int n = _read(fd, buf, count);
        _lseeki64(fd, here, SEEK_SET);
        return n;
    }

    int bridgePwrite64(int fd, const void *buf, unsigned int count, long long offset)
    {
        long long here = _lseeki64(fd, 0, SEEK_CUR);
        if (here < 0 || _lseeki64(fd, offset, SEEK_SET) < 0)
            return -1;
        int n = _write(fd, buf, count);
        _lseeki64(fd, here, SEEK_SET);
        return n;
    }

    int bridgeFtruncate64(int fd, long long length)
    {
        return _chsize_s(fd, length) == 0 ? 0 : -1;
    }

    // Owners and times of files: kept as they are.
    int bridgeFchmod(int fd, int mode)
    {
        (void)fd;
        (void)mode;
        return 0;
    }

    int bridgeFchown(int fd, unsigned int uid, unsigned int gid)
    {
        (void)fd;
        (void)uid;
        (void)gid;
        return 0;
    }

    int bridgeUtimes(const char *path, const void *times)
    {
        (void)path;
        (void)times;
        return 0;
    }

    int bridgeFcntl(int fd, int cmd, ...)
    {
        log_debug("fcntl(fd=%d, cmd=%d)", fd, cmd);
        // The loader's eventfds keep their O_NONBLOCK (boost::asio sets it
        // with F_SETFL and counts on read failing with EAGAIN).
        if (linuxEventIsFd(fd))
        {
            va_list ap;
            va_start(ap, cmd);
            long arg = va_arg(ap, long);
            va_end(ap);
            return linuxEventFcntl(fd, cmd, arg);
        }
        // (a socket's O_NONBLOCK: Winsock's FIONBIO)
        if (bridgeIsSocket(fd))
        {
            va_list ap;
            va_start(ap, cmd);
            long arg = va_arg(ap, long);
            va_end(ap);
            return bridgeSocketFcntl(fd, cmd, arg);
        }
        return 0;
    }

    int bridgeFputc(int c, FILE *stream)
    {
        if (!stream)
            return EOF;

        int ret = EOF;
        ret = fputc(c, stream);

        if (ret == EOF)
        {
            return c;
        }
        return ret;
    }

    int bridgeFputs(const char *str, FILE *stream)
    {
        if (!stream)
            return EOF;

        int ret = EOF;
        ret = fputs(str, stream);

        if (ret == EOF)
        {
            return 0;
        }
        return ret;
    }

    int bridgeGetc(FILE *stream)
    {
        log_trace("Intercepted getc: %p", stream);
        if (FileSystemBridge::stdinWouldBlock(stream))
            return EOF;
        return fgetc(stream);
    }

    int bridgeUngetc(int c, FILE *stream)
    {
        log_trace("Intercepted ungetc: %d %p", c, stream);
        return ungetc(c, stream);
    }

}

#endif
// For redirections/filesystemShared.c's fread and fgets.
extern "C" int bridgeStdinWouldBlock(FILE *stream)
{
    return FileSystemBridge::stdinWouldBlock(stream);
}
