// The Unity Windows launchers run from the loader's folder (unityWinDir.h).
#define WIN32_LEAN_AND_MEAN
#define UNITY_WIN_DIR_IMPL
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include "MinHook.h"
#include "../unity.h"
#include "unityWinDir.h"

static char gameFolder[MAX_PATH], programA[MAX_PATH * 2];
static wchar_t programW[MAX_PATH * 2];
static int elsewhere; // the launcher is not in the game's folder

void unityWinGameDir(char *dir, size_t size)
{
    char self[MAX_PATH], *slash;
    DWORD n = GetEnvironmentVariableA(UNITY_WIN_DIR_ENV, gameFolder, sizeof(gameFolder));
    GetModuleFileNameA(NULL, self, sizeof(self));
    slash = strrchr(self, '\\');
    if (n > 0 && n < sizeof(gameFolder))
    {
        n = (DWORD)strlen(gameFolder);
        if (n && gameFolder[n - 1] == '\\')
            gameFolder[n - 1] = 0;
        snprintf(programA, sizeof(programA), "%s\\%s", gameFolder, slash ? slash + 1 : self);
        MultiByteToWideChar(CP_ACP, 0, programA, -1, programW, sizeof(programW) / sizeof(programW[0]));
        elsewhere = _stricmp(programA, self) != 0;
    }
    else
    {
        if (slash)
            *slash = 0;
        snprintf(gameFolder, sizeof(gameFolder), "%s", self);
    }
    snprintf(dir, size, "%s", gameFolder);
}

static DWORD(WINAPI *realNameW)(HMODULE, LPWSTR, DWORD);
static DWORD(WINAPI *realNameA)(HMODULE, LPSTR, DWORD);

static DWORD WINAPI nameW(HMODULE module, LPWSTR out, DWORD size)
{
    DWORD n = (DWORD)wcslen(programW);
    if ((module && module != GetModuleHandleW(NULL)) || !out || !size)
        return realNameW(module, out, size);
    if (n >= size)
    {
        wmemcpy(out, programW, size - 1);
        out[size - 1] = 0;
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return size;
    }
    wcscpy(out, programW);
    SetLastError(ERROR_SUCCESS);
    return n;
}

static DWORD WINAPI nameA(HMODULE module, LPSTR out, DWORD size)
{
    DWORD n = (DWORD)strlen(programA);
    if ((module && module != GetModuleHandleW(NULL)) || !out || !size)
        return realNameA(module, out, size);
    if (n >= size)
    {
        memcpy(out, programA, size - 1);
        out[size - 1] = 0;
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return size;
    }
    strcpy(out, programA);
    SetLastError(ERROR_SUCCESS);
    return n;
}

void unityWinHookModuleName(void)
{
    HMODULE k = GetModuleHandleA("kernel32.dll");
    void *w = (void *)GetProcAddress(k, "GetModuleFileNameW"), *a = (void *)GetProcAddress(k, "GetModuleFileNameA");
    if (!elsewhere)
        return;
    if (!w || MH_CreateHook(w, (void *)nameW, (void **)&realNameW) || !a ||
        MH_CreateHook(a, (void *)nameA, (void **)&realNameA))
        unityLog("GetModuleFileName not hooked: Unity may not find the game's data\n");
    unityLog("the game's folder is %s\n", gameFolder);
}

HMODULE unityWinLoadPlayer(void)
{
    char path[MAX_PATH + 32];
    snprintf(path, sizeof(path), "%s\\UnityPlayer.dll", gameFolder);
    return LoadLibraryExA(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
}
