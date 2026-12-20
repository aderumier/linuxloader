#ifndef RT_WIN_LAUNCH_H
#define RT_WIN_LAUNCH_H

#ifdef _WIN32
// Whether that folder is a game started by its Unity Windows launcher.
int rtWinHasLauncher(const char *gameDir);
// A game folder with a Unity Windows launcher and the loader's plugin DLL
// (see rtWinLaunch.c): runs it with the settings file and returns its exit
// code; -1 when the folder has none.
int rtWinLauncherHandoff(const char *gameDir, const char *configPath);
#endif

#endif
