// Counter Strike NEO on Windows: the shop's store server (the Linux shim's,
// libs/linux_x86/csneo_server.c), built into the loader over Winsock. The
// engine's connections to the store (<subnet>.241, localms1) come here
// (namcoN2CsneoWin.c); without it the game stops on "PC RESET ERROR".
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <direct.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

// The few POSIX names the server uses, on Winsock and the C runtime.
#define MSG_NOSIGNAL 0

static int srvSend(int s, const void *buf, size_t len, int flags)
{
    return send((SOCKET)s, (const char *)buf, (int)len, flags);
}

static int srvRecv(int s, void *buf, size_t len, int flags)
{
    return recv((SOCKET)s, (char *)buf, (int)len, flags);
}

static int srvSetsockopt(int s, int level, int name, const void *value, int len)
{
    return setsockopt((SOCKET)s, level, name, (const char *)value, len);
}

static int srvClose(int s)
{
    return closesocket((SOCKET)s);
}

static int srvMkdir(const char *path, int mode)
{
    (void)mode;
    return _mkdir(path);
}

// rename() over an existing file (the saves are rewritten in place).
static int srvRename(const char *from, const char *to)
{
    return MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING) ? 0 : -1;
}

static const char *srvStrcasestr(const char *haystack, const char *needle)
{
    size_t n = strlen(needle);
    for (; *haystack; haystack++)
        if (!_strnicmp(haystack, needle, n))
            return haystack;
    return NULL;
}

#define send srvSend
#define recv srvRecv
#define setsockopt srvSetsockopt
#define close srvClose
#define mkdir srvMkdir
#define rename srvRename
#define strcasestr srvStrcasestr

#include "../../../libs/linux_x86/csneo_server.c"

// Started on the game's first connection to the store. Players are saved in
// CSNEO_SAVE_DIR, else the game's saves folder (beside csneo2).
void namcoN2CsneoServerStart(void)
{
    static int started;
    if (!started)
    {
        WSADATA wsa;
        char dir[MAX_PATH];
        started = 1;
        WSAStartup(MAKEWORD(2, 2), &wsa);
        if (!getenv("CSNEO_SAVE_DIR") && GetFullPathNameA("..\\..\\saves", sizeof(dir), dir, NULL))
        {
            for (char *p = dir; *p; p++)
                if (*p == '\\')
                    *p = '/';
            char env[MAX_PATH + 16];
            snprintf(env, sizeof(env), "CSNEO_SAVE_DIR=%s", dir);
            _putenv(env);
        }
    }
    csneo_server_start();
}
#endif
