// Windows: the Raw Thrills games that run on their dump's own Unity Windows
// player (Nerf Arcade, Marvel Contest of Champions, Super Bikes 3) start
// from their launcher in the game folder (Nerf.exe, mcoc2.exe, fnfmega.exe),
// with the loader's plugin DLL beside it. linuxloader.exe -g <folder> hands
// such a folder to its launcher, with the same settings file, and returns
// its exit code: every game then starts the same way.

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>

#include "../log/log.h"
#include "rtWinLaunch.h"

static const struct
{
    const char *exe, *plugin;
} launchers[] = {
    {"Nerf.exe", "nerfwin.dll"},
    {"mcoc2.exe", "mcocwin.dll"},
    {"fnfmega.exe", "sb3win.dll"},
};

static int isFile(const char *path)
{
    DWORD a = GetFileAttributesA(path);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

int rtWinLauncherHandoff(const char *gameDir, const char *configPath)
{
    char dir[MAX_PATH], exe[MAX_PATH], plugin[MAX_PATH], cmd[3 * MAX_PATH];
    STARTUPINFOA si = {0};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi;
    DWORD code = 1;

    if (!gameDir || !*gameDir || !GetFullPathNameA(gameDir, sizeof(dir), dir, NULL))
        return -1;
    for (size_t i = 0; i < sizeof(launchers) / sizeof(launchers[0]); i++)
    {
        snprintf(exe, sizeof(exe), "%s\\%s", dir, launchers[i].exe);
        snprintf(plugin, sizeof(plugin), "%s\\%s", dir, launchers[i].plugin);
        if (!isFile(exe) || !isFile(plugin))
            continue;
        if (configPath && *configPath)
            snprintf(cmd, sizeof(cmd), "\"%s\" -c \"%s\"", exe, configPath);
        else
            snprintf(cmd, sizeof(cmd), "\"%s\"", exe);
        log_info("%s with %s: started by its launcher, %s", dir, launchers[i].plugin, cmd);
        fflush(stdout);
        if (!CreateProcessA(exe, cmd, NULL, NULL, FALSE, 0, NULL, dir, &si, &pi))
        {
            log_fatal("Cannot start %s (error %lu)", exe, GetLastError());
            return 1;
        }
        CloseHandle(pi.hThread);
        WaitForSingleObject(pi.hProcess, INFINITE);
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hProcess);
        log_info("%s exited with %lu", launchers[i].exe, code);
        return (int)code;
    }
    return -1;
}

#endif
