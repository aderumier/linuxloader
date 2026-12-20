// Windows: the Raw Thrills games that run on their dump's own Unity Windows
// player (Nerf Arcade, Marvel Contest of Champions, Super Bikes 3) start
// from their launcher (Nerf.exe, mcoc2.exe, fnfmega.exe) with the loader's
// plugin DLL beside it: this release's, in nerf, mcoc and sb3 beside
// linuxloader.exe (told the game's folder: unityWinDir.h), else those in
// the game folder. linuxloader.exe -g <folder> hands such a folder to its
// launcher, with the same settings file, and returns its exit code: every
// game then starts the same way.

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>

#include "../log/log.h"
#include "rtWinLaunch.h"
#include "unity/win/unityWinDir.h"

static const struct
{
    const char *exe, *plugin;
    const char *data;   // the game's, in its folder
    const char *folder; // beside linuxloader.exe
} launchers[] = {
    {"Nerf.exe", "nerfwin.dll", "Nerf_Data", "nerf"},
    {"mcoc2.exe", "mcocwin.dll", "mcoc2_Data", "mcoc"},
    {"fnfmega.exe", "sb3win.dll", "fnfmega_Data", "sb3"},
};

static int isFile(const char *path)
{
    DWORD a = GetFileAttributesA(path);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static int isDir(const char *path)
{
    DWORD a = GetFileAttributesA(path);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

// The launcher of launchers[i] in folder, with its DLL.
static int launcherIn(size_t i, const char *folder, char *exe, size_t size)
{
    char plugin[MAX_PATH * 2];
    snprintf(exe, size, "%s\\%s", folder, launchers[i].exe);
    snprintf(plugin, sizeof(plugin), "%s\\%s", folder, launchers[i].plugin);
    return isFile(exe) && isFile(plugin);
}

// The game's launcher: its index, its path; -1 if gameDir is none of theirs.
static int findLauncher(const char *dir, char *exe, size_t size)
{
    char self[MAX_PATH], path[MAX_PATH * 2], *slash;
    DWORD n = GetModuleFileNameA(NULL, self, sizeof(self));
    if (n && n < sizeof(self) && (slash = strrchr(self, '\\')))
        *slash = 0;
    else
        self[0] = 0;
    for (size_t i = 0; i < sizeof(launchers) / sizeof(launchers[0]); i++)
    {
        snprintf(path, sizeof(path), "%s\\%s", dir, launchers[i].data);
        if (!isDir(path))
            continue;
        snprintf(path, sizeof(path), "%s\\%s", self, launchers[i].folder);
        if ((self[0] && launcherIn(i, path, exe, size)) || launcherIn(i, dir, exe, size))
            return (int)i;
    }
    return -1;
}

int rtWinHasLauncher(const char *gameDir)
{
    char dir[MAX_PATH], exe[MAX_PATH * 2];
    return gameDir && *gameDir && GetFullPathNameA(gameDir, sizeof(dir), dir, NULL) &&
           findLauncher(dir, exe, sizeof(exe)) >= 0;
}

int rtWinLauncherHandoff(const char *gameDir, const char *configPath)
{
    char dir[MAX_PATH], exe[MAX_PATH * 2], cmd[4 * MAX_PATH];
    STARTUPINFOA si = {0};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi;
    DWORD code = 1;

    if (!gameDir || !*gameDir || !GetFullPathNameA(gameDir, sizeof(dir), dir, NULL))
        return -1;
    int i = findLauncher(dir, exe, sizeof(exe));
    if (i < 0)
        return -1;
    if (configPath && *configPath)
        snprintf(cmd, sizeof(cmd), "\"%s\" -c \"%s\"", exe, configPath);
    else
        snprintf(cmd, sizeof(cmd), "\"%s\"", exe);
    log_info("%s: started by its launcher, %s", dir, cmd);
    fflush(stdout);
    SetEnvironmentVariableA(UNITY_WIN_DIR_ENV, dir);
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

#endif
