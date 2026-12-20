#ifndef UNITY_WIN_DIR_H
#define UNITY_WIN_DIR_H

// The game's folder, for a launcher and DLL kept beside linuxloader.exe
// (rtWinLaunch.c, which names it by this variable) rather than in it.
#define UNITY_WIN_DIR_ENV "UNITY_GAME_DIR"

#ifdef UNITY_WIN_DIR_IMPL
#include <windows.h>
// That folder, else the launcher's own, without its last separator.
void unityWinGameDir(char *dir, size_t size);
// Unity finds its data and Mono from its program's path: the launcher's, as
// if it were in the game's folder (after MH_Initialize, before
// MH_EnableHook). Nothing to do when it is there.
void unityWinHookModuleName(void);
// The game's UnityPlayer.dll, NULL if missing.
HMODULE unityWinLoadPlayer(void);
#endif

#endif
