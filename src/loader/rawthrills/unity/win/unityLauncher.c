// Unity Windows launcher: Nerf.exe (Nerf_Data, nerfwin.dll) or
// fnfmega.exe (fnfmega_Data, sb3win.dll). The game-specific runtime hooks
// Mono and cabinet plugins before entering the dump's UnityPlayer.dll.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wchar.h>

#ifdef UNITY_WIN_NERF
#define WIN_DLL L"nerfwin.dll"
#define WIN_ENTRY "nerfWinMain"
#define WIN_TITLE L"Nerf Arcade"
#else
#define WIN_DLL L"sb3win.dll"
#define WIN_ENTRY "sb3WinMain"
#define WIN_TITLE L"Superbikes 3"
#endif

typedef int (*UnityWinMain)(HINSTANCE, const wchar_t *, int);

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE prev, LPWSTR args, int show)
{
    wchar_t path[MAX_PATH], *slash;
    HMODULE lib;
    UnityWinMain start;
    (void)prev;
    GetModuleFileNameW(NULL, path, MAX_PATH);
    if ((slash = wcsrchr(path, L'\\')))
        wcscpy(slash + 1, WIN_DLL);
    if (!(lib = LoadLibraryW(path)) || !(start = (UnityWinMain)(void *)GetProcAddress(lib, WIN_ENTRY)))
    {
        MessageBoxW(NULL, L"The loader DLL is missing beside the launcher.", WIN_TITLE, MB_ICONERROR);
        return 1;
    }
    return start(instance, args, show);
}
