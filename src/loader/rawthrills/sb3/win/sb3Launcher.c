// fnfmega.exe: Superbikes 3 on Windows (see sb3Win.c). It stands where
// Unity's WindowsPlayer.exe would (whose only work is to call
// UnityPlayer.dll's UnityMain), with the name that makes Unity take
// fnfmega_Data: sb3win.dll, beside it, hooks Mono and starts Unity.
//   fnfmega.exe [-c settings.ini] [Unity's own arguments]
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wchar.h>

typedef int (*Sb3WinMain)(HINSTANCE, const wchar_t *, int);

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE prev, LPWSTR args, int show)
{
    wchar_t path[MAX_PATH], *slash;
    HMODULE lib;
    Sb3WinMain start;
    (void)prev;
    GetModuleFileNameW(NULL, path, MAX_PATH);
    if ((slash = wcsrchr(path, L'\\')))
        wcscpy(slash + 1, L"sb3win.dll");
    if (!(lib = LoadLibraryW(path)) || !(start = (Sb3WinMain)(void *)GetProcAddress(lib, "sb3WinMain")))
    {
        MessageBoxW(NULL, L"sb3win.dll is missing beside fnfmega.exe.", L"Superbikes 3", MB_ICONERROR);
        return 1;
    }
    return start(instance, args, show);
}
