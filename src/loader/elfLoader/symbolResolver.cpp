#if defined(_WIN32) || defined(__MINGW32__)
#define _CRT_SECURE_NO_WARNINGS
#define WIN32_LEAN_AND_MEAN

#include <windows.h>

// Declare Win7+ DLL search path APIs in case MinGW headers don't expose them
#ifndef LOAD_LIBRARY_SEARCH_DEFAULT_DIRS
#define LOAD_LIBRARY_SEARCH_DEFAULT_DIRS 0x00001000
extern "C"
{
    typedef PVOID DLL_DIRECTORY_COOKIE;
    __declspec(dllimport) BOOL WINAPI SetDefaultDllDirectories(DWORD DirectoryFlags);
    __declspec(dllimport) DLL_DIRECTORY_COOKIE WINAPI AddDllDirectory(PCWSTR NewDirectory);
    __declspec(dllimport) BOOL WINAPI RemoveDllDirectory(DLL_DIRECTORY_COOKIE Cookie);
}
#endif
#include <winsock2.h>
#include <objbase.h>
#include <excpt.h>
#include <string.h>

#ifdef _WIN32
#include <dbghelp.h>
#endif
#include <stdint.h>
#include <stdio.h>
#include <io.h>
#include <sys/stat.h>
#include <time.h>
#include <fcntl.h>
#include <direct.h>
#include <process.h>
#include <string>
#include <math.h>
#include <stdlib.h>
#include <fstream>
#include <iterator>
#include <crtdbg.h>
#include <algorithm>

#include "memoryManager.hpp"
#include "glHooks.hpp"
#include "libcBridge.hpp"
#include "tlsSupport.hpp"
#include "loader/redirections/libcShared.h"
#include "pthread/pthreadEmu.hpp"
#include "symbolResolver.hpp"
#include <mutex>
#include "elfLoader.hpp"
#include "../redirections/filesystemShared.h"
#include "../log/log.h"
#include "../patching/patch.h"

extern "C" void __gmon_start__()
{
    log_debug("Dummy __gmon_start__ called");
}
extern "C" int __libc_start_main(int (*main_func)(int, char **, char **), int argc, char **argv, void (*init)(void), void (*fini)(void),
                                 void (*rtld_fini)(void), void *stack_end)
{
    log_info("Intercepted __libc_start_main called!");

    _CrtSetReportMode(_CRT_ASSERT, 0);
    _CrtSetReportMode(_CRT_ERROR, 0);

    PthreadEmu::Initialize();
    log_info("PthreadEmu initialized");

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    WSADATA wsaData;
    WSAStartup(MAKEWORD(2, 2), &wsaData);

    if (init)
    {
        log_debug("Calling init from __libc_start_main");
        init();
    }

    CoInitializeEx(NULL, COINIT_MULTITHREADED);

    char **envp = argv + argc + 1;

    log_info("Transferring control to main()...");
    int exitCode = main_func(argc, argv, envp);
    log_info("Program main() exited with code: %d", exitCode);

    if (fini)
    {
        log_debug("Calling fini from __libc_start_main");
        fini();
    }

    PthreadEmu::Shutdown();
    log_info("PthreadEmu shutdown complete");
    exit(exitCode);
    return exitCode;
}

extern "C" int emuSemInit(void *sem, int pshared, unsigned int value);
extern "C" int emuSemDestroy(void *sem);
extern "C" int emuSemWait(void *sem);
extern "C" int emuSemTrywait(void *sem);
extern "C" int emuSemPost(void *sem);
extern "C" int emuSemGetValue(void *sem, int *sval);

// The C library's search functions with their C signatures: <cstring>
// declares C++ const/non-const overloads with some MinGW headers and the C
// prototype only with others, so no cast to one function type builds on both.
static void *libcMemchr(const void *s, int c, size_t n) { return const_cast<void *>(memchr(s, c, n)); }
static char *libcStrchr(const char *s, int c) { return const_cast<char *>(strchr(s, c)); }
static char *libcStrrchr(const char *s, int c) { return const_cast<char *>(strrchr(s, c)); }
static char *libcStrstr(const char *s, const char *find) { return const_cast<char *>(strstr(s, find)); }
static char *libcStrpbrk(const char *s, const char *accept) { return const_cast<char *>(strpbrk(s, accept)); }

extern "C" void *glImportFront(const char *name);

SymbolResolver::SymbolResolver()
{
    m_VTables["__gmon_start__"] = reinterpret_cast<void *>(__gmon_start__);
    m_VTables["__libc_start_main"] = reinterpret_cast<void *>(__libc_start_main);
    // uClibc's (The Act): the same arguments.
    m_VTables["__uClibc_main"] = reinterpret_cast<void *>(__libc_start_main);

    // i386 ELF TLS (see tlsSupport): the game ELF / its libraries import
    // either the GNU form (___tls_get_addr, arg in %eax) or the "Sun"
    // form (__tls_get_addr, arg on the stack). Both point at our core.
    m_VTables["__tls_get_addr"] = reinterpret_cast<void *>(Tls::__tls_get_addr);
    m_VTables["___tls_get_addr"] = reinterpret_cast<void *>(Tls::___tls_get_addr);

    m_VTables["malloc"] = reinterpret_cast<void *>(MemoryManager::customMalloc);
    m_VTables["mallinfo"] = reinterpret_cast<void *>(MemoryManager::customMallinfo);
    m_VTables["calloc"] = reinterpret_cast<void *>(MemoryManager::customCalloc);
    m_VTables["realloc"] = reinterpret_cast<void *>(MemoryManager::customRealloc);
    m_VTables["free"] = reinterpret_cast<void *>(MemoryManager::customFree);
    m_VTables["memmove"] = reinterpret_cast<void *>(MemoryManager::customMemmove);
    m_VTables["wmemmove"] = reinterpret_cast<void *>(MemoryManager::customWmemmove);
    m_VTables["memalign"] = reinterpret_cast<void *>(MemoryManager::customMemalign);
    m_VTables["posix_memalign"] = reinterpret_cast<void *>(MemoryManager::customPosixMemalign);
    m_VTables["strndup"] = reinterpret_cast<void *>(MemoryManager::customStrndup);
    m_VTables["strdup"] = reinterpret_cast<void *>(MemoryManager::customStrdup);
    m_VTables["__strdup"] = reinterpret_cast<void *>(MemoryManager::customStrdup);
    m_VTables["strcoll"] = reinterpret_cast<void *>(MemoryManager::customStrcoll);
    m_VTables["strxfrm"] = reinterpret_cast<void *>(MemoryManager::customStrxfrm);
    m_VTables["memcpy"] = reinterpret_cast<void *>(memcpy);
    m_VTables["memset"] = reinterpret_cast<void *>(memset);
    m_VTables["memcmp"] = reinterpret_cast<void *>(memcmp);
    m_VTables["memchr"] = reinterpret_cast<void *>(libcMemchr);
    m_VTables["strlen"] = reinterpret_cast<void *>(strlen);
    m_VTables["strcpy"] = reinterpret_cast<void *>(strcpy);
    m_VTables["strncpy"] = reinterpret_cast<void *>(sharedStrncpy);
    m_VTables["strcmp"] = reinterpret_cast<void *>(strcmp);
    m_VTables["strncmp"] = reinterpret_cast<void *>(strncmp);
    m_VTables["strchr"] = reinterpret_cast<void *>(libcStrchr);
    m_VTables["strrchr"] = reinterpret_cast<void *>(libcStrrchr);
    m_VTables["strstr"] = reinterpret_cast<void *>(libcStrstr);
    m_VTables["strtol"] = reinterpret_cast<void *>(strtol);
    m_VTables["strtod"] = reinterpret_cast<void *>(strtod);
    m_VTables["strerror"] = reinterpret_cast<void *>(strerror);
    m_VTables["strtok"] = reinterpret_cast<void *>(strtok);
    m_VTables["strtok_r"] = reinterpret_cast<void *>(strtok_r);
    m_VTables["strncat"] = reinterpret_cast<void *>(strncat);
    m_VTables["strcat"] = reinterpret_cast<void *>(strcat);
    m_VTables["strpbrk"] = reinterpret_cast<void *>(libcStrpbrk);
    m_VTables["strcspn"] = reinterpret_cast<void *>(strcspn);
    m_VTables["strspn"] = reinterpret_cast<void *>(strspn);
    m_VTables["strcasecmp"] = reinterpret_cast<void *>(strcasecmp);
    m_VTables["strncasecmp"] = reinterpret_cast<void *>(strncasecmp);

    m_VTables["mblen"] = reinterpret_cast<void *>(mblen); // mblen is multi-byte character length, doesn't use wchar_t
    m_VTables["putc"] = reinterpret_cast<void *>(putc);
    m_VTables["putchar"] = reinterpret_cast<void *>(putchar);
    m_VTables["fputc"] = reinterpret_cast<void *>(fputc);
}

void SymbolResolver::InitSearchPaths(const std::string &libraryPathParam, const std::string &gameElfPath)
{
    m_LibrarySearchPaths.clear();

    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);

    DLL_DIRECTORY_COOKIE depsCookie = nullptr;

    char exePath[MAX_PATH];
    if (GetModuleFileNameA(NULL, exePath, MAX_PATH))
    {
        std::string exeDir = exePath;
        size_t lastSlash = exeDir.find_last_of("\\/");
        if (lastSlash != std::string::npos)
        {
            m_ExeDir = exeDir.substr(0, lastSlash);
            m_LibrarySearchPaths.push_back(m_ExeDir);
            log_info("Added library search path (exe dir): %s", m_ExeDir.c_str());

            std::string depsDir = m_ExeDir + "\\ll-deps";
            m_LibrarySearchPaths.push_back(depsDir);
            m_DllSearchBase = depsDir;
            m_DepsDir = depsDir;
            log_info("Added library search path (deps dir): %s", depsDir.c_str());

            std::wstring depsDirW(depsDir.begin(), depsDir.end());
            depsCookie = AddDllDirectory(depsDirW.c_str());
        }
    }

    if (!libraryPathParam.empty())
    {
        m_LibrarySearchPaths.push_back(libraryPathParam);
        m_DllSearchBase = libraryPathParam;
        log_info("Added library search path (parameter): %s", libraryPathParam.c_str());
        if (depsCookie)
            RemoveDllDirectory(depsCookie);
        std::wstring libraryPathW(libraryPathParam.begin(), libraryPathParam.end());
        AddDllDirectory(libraryPathW.c_str());
    }

    if (!gameElfPath.empty())
    {
        std::string gameDir = gameElfPath;
        size_t lastSlash = gameDir.find_last_of("\\/");
        if (lastSlash != std::string::npos)
        {
            gameDir = gameDir.substr(0, lastSlash);
            m_LibrarySearchPaths.push_back(gameDir);
            log_info("Added library search path (game dir): %s", gameDir.c_str());
        }
    }

    // 4th: Location of the game folder + /lib
    if (!gameElfPath.empty())
    {
        std::string gameDir = gameElfPath;
        size_t lastSlash = gameDir.find_last_of("\\/");
        if (lastSlash != std::string::npos)
        {
            std::string gameLibDir = gameDir.substr(0, lastSlash) + "\\lib";
            m_LibrarySearchPaths.push_back(gameLibDir);
            log_info("Added library search path (game lib dir): %s", gameLibDir.c_str());

            // ../lib, as the Linux launcher's LD_LIBRARY_PATH has it, and
            // ../data/so: Hero of Robots (IGS) runs from game/exe, its
            // libraries in game/lib and its Ogre ones in game/data/so.
            std::string parentLibDir = gameDir.substr(0, lastSlash) + "\\..\\lib";
            m_LibrarySearchPaths.push_back(parentLibDir);
            std::string ogreLibDir = gameDir.substr(0, lastSlash) + "\\..\\data\\so";
            m_LibrarySearchPaths.push_back(ogreLibDir);

            std::string axaLibDir = gameDir.substr(0, lastSlash) + "\\..\\dso\\q2satl_lind\\release";
            m_LibrarySearchPaths.push_back(axaLibDir);
            log_info("Added library search path (q2satl lib dir): %s", axaLibDir.c_str());

            std::string phLibDir = gameDir.substr(0, lastSlash) + "\\data\\drv\\cri\\lindbergh\\libs";
            m_LibrarySearchPaths.push_back(phLibDir);
            log_info("Added library search path (Primeval Hunt lib dir): %s", phLibDir.c_str());

            // The Raw Thrills g3 games' Ogg libraries (Deal or No Deal,
            // full version names: see the search below).
            std::string oggLibDir = gameDir.substr(0, lastSlash) + "\\ogglibs";
            m_LibrarySearchPaths.push_back(oggLibDir);
            log_info("Added library search path (ogglibs dir): %s", oggLibDir.c_str());

            // The IGS prepared packages (Speed Driver 3): game/libso and
            // game/lib_extra, as their Linux launcher's LD_LIBRARY_PATH.
            m_LibrarySearchPaths.push_back(gameDir.substr(0, lastSlash) + "\\libso");
            m_LibrarySearchPaths.push_back(gameDir.substr(0, lastSlash) + "\\lib_extra");
            // IGS dumps' runtime/lib (Panda Family's libIGS_API.so) and
            // runtime (Percussion Master's libcasmcard.so), as their Linux
            // launcher's LD_LIBRARY_PATH.
            m_LibrarySearchPaths.push_back(gameDir.substr(0, lastSlash) + "\\runtime\\lib");
            m_LibrarySearchPaths.push_back(gameDir.substr(0, lastSlash) + "\\runtime");
        }
    }
    log_info("Initialized %zu library search paths", m_LibrarySearchPaths.size());
    log_info("DLL search base set to: %s", m_DllSearchBase.c_str());
}

void SymbolResolver::AddDllSearchSubPath(const std::string &subPath)
{
    if (m_DllSearchBase.empty() || subPath.empty())
        return;

    std::string fullPath = m_DllSearchBase + "\\" + subPath;
    m_LibrarySearchPaths.push_back(fullPath);
    std::wstring fullPathW(fullPath.begin(), fullPath.end());
    AddDllDirectory(fullPathW.c_str());
    printf("[loader] Added subdirectory to DLL search path: %s\n", fullPath.c_str());
    log_info("Added subdirectory to DLL search path: %s", fullPath.c_str());
}

void SymbolResolver::AddLibrarySearchPath(const std::string &directory)
{
    if (directory.empty() ||
        std::find(m_LibrarySearchPaths.begin(), m_LibrarySearchPaths.end(), directory) != m_LibrarySearchPaths.end())
        return;
    m_LibrarySearchPaths.push_back(directory);
    log_info("Added library search path: %s", directory.c_str());
}

void SymbolResolver::RegisterLibrary(const std::string &linuxName, const std::string &windowsName)
{
    m_LibraryMap[linuxName] = windowsName;
    log_info("Registered library substitution: %s -> %s", linuxName.c_str(), windowsName.c_str());
}

void SymbolResolver::LoadNeededLibrary(const std::string &linuxName)
{
    // A DT_NEEDED with the cabinet's absolute path (the dumps keep it):
    // look up and load by the library's name.
    const char *basename = linuxName.c_str();
    const char *slash = strrchr(basename, '/');
    if (slash)
        basename = slash + 1;
    std::string targetName = basename;
    auto it = m_LibraryMap.find(basename);
    bool isMapped = false;

    if (it != m_LibraryMap.end())
    {
        targetName = it->second;
        isMapped = true;
        if (targetName == "INTERNAL")
        {
            log_debug("Skipping internal library: %s", linuxName.c_str());
            return;
        }
    }

    // IGS's own SDL_mixer (Speed Driver's lib_extra/: a second sound card,
    // Mix_OpenAudio2...), or one playing Ogg Vorbis (Tux Racer's music),
    // which the stock DLL lacks: the game's ELF copy.
    if (isMapped && !strcmp(basename, "libSDL_mixer-1.2.so.0"))
        for (const auto &searchPath : m_LibrarySearchPaths)
        {
            std::ifstream file((searchPath + "\\" + basename).c_str(), std::ios::binary);
            if (!file.good())
                continue;
            std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
            if (bytes.compare(0, 4, "\x7f" "ELF") == 0 && (bytes.find("Mix_OpenAudio2") != std::string::npos ||
                                                          bytes.find("libvorbisfile.so") != std::string::npos))
            {
                log_info("%s: the game's own", basename);
                targetName = basename;
                isMapped = false;
            }
            break;
        }

    bool tryAsDll = isMapped || (targetName.length() >= 4 && targetName.substr(targetName.length() - 4) == ".dll");

    // An ELF named .dll (WMMT4's alin.dll, nsAdrv.dll): Linux, not Windows.
    // LoadLibrary on it shows a "bad image" box on Windows (Wine fails
    // silently), so it goes straight to the ELF loader.
    if (tryAsDll && !isMapped)
        for (const auto &searchPath : m_LibrarySearchPaths)
        {
            std::ifstream testFile((searchPath + "\\" + targetName).c_str(), std::ios::binary);
            char magic[4] = {0};
            if (testFile.good() && testFile.read(magic, 4) && !memcmp(magic, "\x7f" "ELF", 4))
            {
                tryAsDll = false;
                break;
            }
        }

    if (tryAsDll)
    {
        for (const auto &searchPath : m_LibrarySearchPaths)
        {
            std::string candidatePath = searchPath + "\\" + targetName;
            std::ifstream testFile(candidatePath.c_str());
            if (testFile.good())
            {
                testFile.close();
                HMODULE handle = LoadLibraryExA(candidatePath.c_str(), NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
                if (handle)
                {
                    auto it = std::find(m_LoadedLibraries.begin(), m_LoadedLibraries.end(), reinterpret_cast<void *>(handle));
                    if (it == m_LoadedLibraries.end())
                    {
                        m_LoadedLibraries.push_back(reinterpret_cast<void *>(handle));
                    }
                    log_info("Successfully loaded DLL from search path: %s", candidatePath.c_str());
                    return;
                }
                log_warn("Failed to load DLL from path: %s", candidatePath.c_str());
            }
            testFile.close();
        }

        HMODULE handle = LoadLibraryA(targetName.c_str());
        if (handle)
        {
            auto it = std::find(m_LoadedLibraries.begin(), m_LoadedLibraries.end(), reinterpret_cast<void *>(handle));
            if (it == m_LoadedLibraries.end())
            {
                m_LoadedLibraries.push_back(reinterpret_cast<void *>(handle));
            }
            log_info("Successfully loaded DLL library: %s", targetName.c_str());
            return;
        }
        log_warn("Failed to load as DLL: %s. Will fallback to native ELF loader if possible.", targetName.c_str());
    }
    else
    {
        log_debug("Library is unmapped and not a .dll (%s). Directly routing to native Linux Shared Object loader.", targetName.c_str());
    }

    // By name: the libraries load theirs (recursively) before they are
    // done, so a name is recorded before its load (see below).
    if (std::find(m_LoadedNativeNames.begin(), m_LoadedNativeNames.end(), targetName) != m_LoadedNativeNames.end())
    {
        log_debug("Linux SO %s is already natively loaded. Skipping.", targetName.c_str());
        return;
    }

    std::string fullPath = targetName;
    bool found = false;
    // The game's own libogg and libtheora before ll-deps' (their builds have
    // functions of their own), whatever their file's version.
    const bool depsLast = targetName == "libogg.so.0" || targetName == "libtheora.so.0";

    for (const auto &searchPath : m_LibrarySearchPaths)
    {
        if (depsLast && searchPath == m_DepsDir)
            continue;
        std::string candidatePath = searchPath + "\\" + targetName;
        std::ifstream testFile(candidatePath.c_str());
        if (testFile.good())
        {
            // A symlink flattened to a small file holding its target's
            // name (Speed Driver 3's lib_extra/libogg.so.0): the target.
            char link[128] = {0};
            testFile.read(link, sizeof(link) - 1);
            size_t len = (size_t)testFile.gcount();
            while (len && (link[len - 1] == '\n' || link[len - 1] == '\r'))
                link[--len] = '\0';
            if (len && len < sizeof(link) - 1 && memcmp(link, "\x7f" "ELF", 4) && !strchr(link, '/') &&
                !strchr(link, '\\'))
            {
                std::string target = searchPath + "\\" + link;
                std::ifstream targetFile(target.c_str());
                if (targetFile.good())
                    candidatePath = target;
            }
            testFile.close();
            found = true;
            fullPath = candidatePath;
            log_info("Found library %s in search path: %s", targetName.c_str(), searchPath.c_str());
            break;
        }
        testFile.close();
    }

    // A soname's file under its full version (libogg.so.0 as
    // libogg.so.0.5.2), as ld.so's symlink would name it.
    for (size_t i = 0; !found && i < m_LibrarySearchPaths.size(); i++)
    {
        if (depsLast && m_LibrarySearchPaths[i] == m_DepsDir)
            continue;
        WIN32_FIND_DATAA data;
        std::string pattern = m_LibrarySearchPaths[i] + "\\" + targetName + ".*";
        HANDLE h = FindFirstFileA(pattern.c_str(), &data);
        if (h == INVALID_HANDLE_VALUE)
            continue;
        do
        {
            if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            {
                found = true;
                fullPath = m_LibrarySearchPaths[i] + "\\" + data.cFileName;
                log_info("Found library %s as %s", targetName.c_str(), fullPath.c_str());
            }
        } while (!found && FindNextFileA(h, &data));
        FindClose(h);
    }

    if (!found)
    {
        std::ifstream f(targetName.c_str());
        if (f.good())
        {
            f.close();
            found = true;
            fullPath = targetName;
        }
    }

    if (!found && depsLast && !m_DepsDir.empty())
    {
        std::string candidatePath = m_DepsDir + "\\" + targetName;
        if (std::ifstream(candidatePath.c_str()).good())
        {
            found = true;
            fullPath = candidatePath;
            log_info("Found library %s in the loader's own: %s", targetName.c_str(), m_DepsDir.c_str());
        }
    }

    if (found)
    {
        ElfLoader *soLoader = new ElfLoader();
        soLoader->SetIsSharedObject(true);
        // One copy of each library, its dependents included (libstdc++,
        // libfmod: several copies would each have their own globals).
        m_LoadedNativeNames.push_back(targetName);
        if (soLoader->Load(fullPath))
        {
            m_NativeLoaders.push_back(soLoader);
            m_NativeByName[targetName] = soLoader;
            log_info("Successfully loaded and exported symbols for native Linux SO: %s", fullPath.c_str());
            m_PendingSOPatches.push_back({(uintptr_t)soLoader->GetBaseAddress(), fullPath});
        }
        else
        {
            log_error("Failed to natively load Linux SO: %s", fullPath.c_str());
            m_LoadedNativeNames.erase(std::find(m_LoadedNativeNames.begin(), m_LoadedNativeNames.end(), targetName));
            delete soLoader;
            soLoader = nullptr;
        }
    }
    else
    {
        if (targetName.find("libstdc++") != std::string::npos)
        {
            log_fatal("Critical library not found: %s. Ensure the native Linux .so file "
                      "is present in the game or library directory.",
                      targetName.c_str());
            exit(1);
        }
        log_error("Library file not found at path: %s (searched in %zu paths)", targetName.c_str(), m_LibrarySearchPaths.size());
    }
}

void SymbolResolver::RegisterNativeSymbol(const std::string &symbolName, void *symbolPtr)
{
    if (m_NativeSymbols.find(symbolName) == m_NativeSymbols.end())
    {
        m_NativeSymbols[symbolName] = symbolPtr;
        log_trace("Exported native symbol: %s at %p", symbolName.c_str(), symbolPtr);
    }
}

void SymbolResolver::RecordMainImport(const std::string &symbolName, uint32_t *slot)
{
    for (const auto &import : m_MainImports)
        if (import.first == symbolName)
            return; // a few games import the same symbol twice
    m_MainImports.emplace_back(symbolName, slot);
}

// A replacement for a name the ELFs loaded later import (the first
// registration of a name is the one bound).
extern "C" void loaderRegisterNativeSymbol(const char *name, void *address)
{
    SymbolResolver::GetInstance().RegisterNativeSymbol(name, address);
}

// Replace the loader's bridge of name for the ELFs loaded from now on;
// returns the bridge it replaces (NULL: none), for the replacement to call.
extern "C" void *loaderReplaceBridge(const char *name, void *replacement)
{
    void *previous = SymbolResolver::GetInstance().GetVTable(name);
    SymbolResolver::GetInstance().RegisterVTable(name, replacement);
    return previous;
}

// Each bound native symbol whose name starts with prefix.
extern "C" void loaderForeachNativeSymbol(const char *prefix, void (*callback)(const char *, void *, void *), void *data)
{
    size_t n = strlen(prefix);
    for (const auto &symbol : SymbolResolver::GetInstance().NativeSymbols())
        if (symbol.first.compare(0, n, prefix) == 0)
            callback(symbol.first.c_str(), symbol.second, data);
}

extern "C" int loaderImportSlots(const char **names, uint32_t **slots, int max)
{
    const auto &imports = SymbolResolver::GetInstance().MainImports();
    int count = 0;
    for (const auto &import : imports)
    {
        if (count >= max)
            break;
        names[count] = import.first.c_str();
        slots[count] = import.second;
        count++;
    }
    return count;
}

// The main executable's GOT slot for name, NULL if it does not import it
// (all of them: Power Truck S has more than 1024 imports).
extern "C" uint32_t *loaderImportSlot(const char *name)
{
    for (const auto &import : SymbolResolver::GetInstance().MainImports())
        if (import.first == name)
            return import.second;
    return nullptr;
}

// name in the loaded libraries: the ELF ones, the DLLs standing in for
// Linux ones (libSDL-1.2.so.0's SDL.dll), the bridges; NULL (no stub)
// without it.
extern "C" void *loaderLibrarySymbol(const char *name)
{
    return SymbolResolver::GetInstance().ResolveSymbolInSharedLibs(name);
}

// The loader's bridge for an imported name (what the import would bind to),
// NULL without one.
extern "C" void *loaderBridgedSymbol(const char *name)
{
    return SymbolResolver::GetInstance().GetVTable(name);
}

extern "C" void HandleUnresolvedSymbol(const char *symbolName, void *callerAddress)
{
    printf("\n*** FATAL ERROR ***\nUnresolved symbol called: %s\nCaller Address: %p\n*******************\n", symbolName, callerAddress);
    fflush(stdout);
    log_fatal("Unresolved symbol called: %s (Caller: %p)", symbolName, callerAddress);

    char msg[512];
    snprintf(msg, sizeof(msg), "Unresolved symbol called: %s\nCaller Address: %p\n\nThe loader will now terminate.", symbolName,
             callerAddress);
    MessageBoxA(NULL, msg, "Lindbergh Loader Error", MB_ICONERROR | MB_OK);
    ExitProcess(1);
}

static void *CreateUnresolvedStub(const std::string &symbolName)
{
    static uint8_t *currentBlock = nullptr;
    static size_t offset = 0;

    if (!currentBlock || offset + 18 > 4096)
    {
        currentBlock = reinterpret_cast<uint8_t *>(MemoryManager::GetInstance().AllocateExecutable(4096, nullptr));
        offset = 0;
    }

    if (!currentBlock)
    {
        return nullptr;
    }

    uint8_t *stub = currentBlock + offset;
    offset += 18;

    size_t nameLen = symbolName.length() + 1;
    char *namePtr = nullptr;

    if (offset + nameLen <= 4096)
    {
        namePtr = reinterpret_cast<char *>(currentBlock + offset);
        offset += nameLen;
    }
    else
    {
        // A new block for the stub and its name (the stub at its start: the
        // old offset is past the name's room).
        currentBlock = reinterpret_cast<uint8_t *>(MemoryManager::GetInstance().AllocateExecutable(4096, nullptr));
        if (!currentBlock || 18 + nameLen > 4096)
        {
            return nullptr;
        }
        stub = currentBlock;
        offset = 18;
        namePtr = reinterpret_cast<char *>(currentBlock + offset);
        offset += nameLen;
    }

    strcpy(namePtr, symbolName.c_str());

    stub[0] = 0x8B;
    stub[1] = 0x04;
    stub[2] = 0x24;
    stub[3] = 0x50;
    stub[4] = 0x68;
    *reinterpret_cast<uint32_t *>(stub + 5) = reinterpret_cast<uint32_t>(namePtr);
    stub[9] = 0xE8;
    uint32_t callTarget = reinterpret_cast<uint32_t>(&HandleUnresolvedSymbol);
    uint32_t relOffset = callTarget - (reinterpret_cast<uint32_t>(stub) + 14);
    *reinterpret_cast<uint32_t *>(stub + 10) = relOffset;
    stub[14] = 0x83;
    stub[15] = 0xC4;
    stub[16] = 0x08;
    stub[17] = 0xC3;

    return stub;
}

bool loadingNeededLibrary = false;
void *SymbolResolver::ResolveSymbol(const std::string &symbolName, std::string *outModuleName)
{
    log_trace("Resolving symbol: %s", symbolName.c_str());
    void *resolvedAddr = nullptr;
    void *originalAddr = nullptr;

    if (strncmp(symbolName.c_str(), "__gmon_start__", 14) == 0 || strncmp(symbolName.c_str(), "_ITM_deregisterTMCloneTable", 27) == 0 ||
        strncmp(symbolName.c_str(), "_ITM_registerTMCloneTable", 27) == 0 || strncmp(symbolName.c_str(), "_Jv_RegisterClasses", 19) == 0 ||
        strncmp(symbolName.c_str(), "__cxa_finalize", 14) == 0)
    {
        log_info("Resolved weak symbol '%s' to NULL (Not Implemented/Required)", symbolName.c_str());
        if (outModuleName)
            *outModuleName = "WEAK_SYMBOL";
        return (void *)&LibcBridge::bridgeStubSuccess;
    }

    if (strncmp(symbolName.c_str(), "_Unwind_", 8) == 0 || symbolName == "__gxx_personality_v0")
    {
        HMODULE hMinGwGcc = GetModuleHandleA("libgcc_s_dw2-1.dll");
        if (!hMinGwGcc)
            hMinGwGcc = LoadLibraryA("libgcc_s_dw2-1.dll");
        if (hMinGwGcc)
        {
            void *proc = (void *)GetProcAddress(hMinGwGcc, symbolName.c_str());
            if (proc)
            {
                if (outModuleName)
                    *outModuleName = "libgcc_s_dw2-1.dll";
                return proc;
            }
        }
    }

    auto vtableIt = m_VTables.find(symbolName);
    if (vtableIt != m_VTables.end())
    {
        if (outModuleName)
            *outModuleName = "Internal VTable";
        resolvedAddr = vtableIt->second;
    }

    bool needsOriginal = !resolvedAddr || (m_OriginalSymbolPtrs.find(symbolName) != m_OriginalSymbolPtrs.end());

    if (needsOriginal && !originalAddr)
        originalAddr = FindOriginal(symbolName, !resolvedAddr ? outModuleName : nullptr);

    auto origPtrIt = m_OriginalSymbolPtrs.find(symbolName);
    if (origPtrIt != m_OriginalSymbolPtrs.end() && originalAddr)
    {
        *(origPtrIt->second) = originalAddr;
    }

    if (resolvedAddr)
    {
        log_trace("Symbol %s resolved at 0x%p (hooked)", symbolName.c_str(), resolvedAddr);
        return resolvedAddr;
    }

    if (originalAddr)
    {
        log_trace("Symbol %s resolved at 0x%p (original)", symbolName.c_str(), originalAddr);
        return originalAddr;
    }

    auto fallbackIt = m_Fallbacks.find(symbolName);
    if (fallbackIt != m_Fallbacks.end())
    {
        if (outModuleName)
            *outModuleName = "Fallback";
        return fallbackIt->second;
    }

    // A GL function the loader has no bridge for: the ICD's, on first call
    // (Namco ES1's glUniform*, glStencil*Separate...).
    if (void *front = glImportFront(symbolName.c_str()))
    {
        log_info("Symbol %s: the ICD's, fetched on its first call", symbolName.c_str());
        if (outModuleName)
            *outModuleName = "GL front";
        return front;
    }

    log_info("Symbol not found: %s. Generating crash stub.", symbolName.c_str());
    if (outModuleName)
        *outModuleName = "UNRESOLVED_STUB";
    return CreateUnresolvedStub(symbolName);
}

void *SymbolResolver::GetVTable(const std::string &className)
{
    auto it = m_VTables.find(className);
    if (it != m_VTables.end())
    {
        return it->second;
    }
    return nullptr;
}

void *SymbolResolver::FindOriginal(const std::string &symbolName, std::string *outModuleName)
{
    auto nativeIt = m_NativeSymbols.find(symbolName);
    if (nativeIt != m_NativeSymbols.end())
    {
        if (outModuleName)
            *outModuleName = "Native Symbol";
        return nativeIt->second;
    }

    for (void *handle : m_LoadedLibraries)
    {
        if (!handle)
            continue;

        void *symbolAddr = reinterpret_cast<void *>(GetProcAddress(reinterpret_cast<HMODULE>(handle), symbolName.c_str()));
        if (symbolAddr)
        {
            char path[MAX_PATH];
            if (GetModuleFileNameA(reinterpret_cast<HMODULE>(handle), path, sizeof(path)))
            {
                char *basename = strrchr(path, '\\');
                std::string modName = basename ? basename + 1 : path;
                if (outModuleName)
                    *outModuleName = modName;
            }
            else if (outModuleName)
            {
                *outModuleName = "Loaded Library";
            }
            return symbolAddr;
        }
    }

    if (strncmp(symbolName.c_str(), "gl", 2) == 0)
    {
        void *proc = GLHooks_GetProcAddress(symbolName.c_str());
        if (proc)
        {
            if (outModuleName)
                *outModuleName = "GLHooks";
            log_trace("Symbol %s resolved from GLHooks at 0x%p", symbolName.c_str(), proc);
            return proc;
        }
    }

    return nullptr;
}

void *SymbolResolver::HookImport(const std::string &symbolName, void *replacement)
{
    for (const auto &import : m_MainImports)
    {
        if (import.first != symbolName)
            continue;
        void *original = *(void **)import.second;
        *import.second = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(replacement));
        log_info("Import %s hooked at %p (was %p)", symbolName.c_str(), replacement, original);
        return original;
    }

    void *original = FindOriginal(symbolName, nullptr);
    RegisterVTable(symbolName, replacement);
    return original;
}

void *SymbolResolver::FindNativeSymbol(const std::string &symbolName)
{
    auto it = m_NativeSymbols.find(symbolName);
    return it != m_NativeSymbols.end() ? it->second : nullptr;
}

void SymbolResolver::RegisterVTable(const std::string &className, void *vtablePtr, void **originalSymbolPtr)
{
    m_VTables[className] = vtablePtr;
    if (originalSymbolPtr)
    {
        m_OriginalSymbolPtrs[className] = originalSymbolPtr;
        *originalSymbolPtr = nullptr;
    }
    log_debug("Registered VTable for class: %s at %p", className.c_str(), vtablePtr);
}

void SymbolResolver::RegisterFallback(const std::string &symbolName, void *replacement)
{
    m_Fallbacks[symbolName] = replacement;
}

void *bridgeResolveSymbol(const char *symbolName)
{
    std::string moduleName;
    return SymbolResolver::GetInstance().ResolveSymbol(symbolName, &moduleName);
}

// One library load at a time: the load relocates the new libraries, then
// runs every library's pending init. Two threads' dlopen at once (Counter
// Strike NEO's store client loading its transport while the main thread
// loads client_amd.so) ran client_amd.so's init from the other thread
// before its relocations were done (its first PLT call jumped to the
// unbound GOT value). Recursive: an init may dlopen.
static std::recursive_mutex libraryLoadLock;

void bridgeLoadNeededLibrary(const char *filename)
{
    std::lock_guard<std::recursive_mutex> lock(libraryLoadLock);
    loadingNeededLibrary = true;
    SymbolResolver::GetInstance().LoadNeededLibrary(filename);
    SymbolResolver::GetInstance().ProcessAllRelocations();
    SymbolResolver::GetInstance().PatchAllSOs();
    SymbolResolver::GetInstance().RunAllInits();
    // (their exceptions caught too: Hero of Robots' Cg plugin, loaded by
    // Ogre, throws and catches its own)
    ElfLoader::RegisterAllEhFrames();
}

int bridgeLoadNativeLibrary(const char *filename)
{
    const char *slash = strrchr(filename, '/');
    bridgeLoadNeededLibrary(filename);
    return SymbolResolver::GetInstance().IsNativeLoaded(slash ? slash + 1 : filename);
}

// dlopen's handle: a Linux library loaded here, its loader (dlsym looks in
// it first: Ogre's plugins each export their own dllStartPlugin); one the
// loader stands in for (mapped, by its name or its name before ".so":
// libGL.so is libGL.so.1's), a handle of no library. Another is nowhere:
// NULL, as Linux would say (NVPerfSDK's libnvpmapi-int.so.1 in Hero of
// Robots; the SDK then gives up instead of calling stubs).
void *bridgeDlopenHandle(const char *filename)
{
    const char *slash = strrchr(filename, '/');
    std::string name = slash ? slash + 1 : filename;
    // A path to a file there (Crazy Shoot's Unity player's
    // <data>/Mono/x86/libmono.so): its directory searched too.
    if (slash)
    {
        char winPath[MAX_PATH];
        ConvertPath(winPath, filename, sizeof(winPath));
        if (GetFileAttributesA(winPath) != INVALID_FILE_ATTRIBUTES)
        {
            std::string directory = winPath;
            size_t cut = directory.find_last_of('\\');
            if (cut != std::string::npos)
                SymbolResolver::GetInstance().AddLibrarySearchPath(directory.substr(0, cut));
        }
    }
    bridgeLoadNeededLibrary(filename);
    void *native = SymbolResolver::GetInstance().NativeLoaderByName(name);
    if (native)
        return native;
    return SymbolResolver::GetInstance().IsKnownLibrary(name) ? (void *)0xDEADBEEF : nullptr;
}

void *bridgeDlsymHandle(void *handle, const char *symbol)
{
    void *found = SymbolResolver::GetInstance().FindInNativeLoader(handle, symbol);
    if (found)
        return found;
    // An ALSA function the bridge lacks: none, as a libasound without it
    // would say. OpenAL Soft (statically in Speed Driver 3) then gives up
    // its ALSA backend for OSS (/dev/dsp, common/ossDsp.c) instead of
    // calling a stub.
    if (symbol && !strncmp(symbol, "snd_", 4) && !SymbolResolver::GetInstance().GetVTable(symbol))
        return nullptr;
    // A name a Linux library loaded here does not export and nothing else
    // defines: NULL, as Linux's dlsym says, not a stub that kills the game
    // when called. Counter Strike NEO's engine asks the game dll for
    // "GetEntityAPI2" (exported only C++-mangled) and falls back to
    // GetEntityAPI.
    std::string moduleName;
    void *resolved = SymbolResolver::GetInstance().ResolveSymbol(symbol, &moduleName);
    if (moduleName == "UNRESOLVED_STUB" && SymbolResolver::GetInstance().IsNativeLoaderHandle(handle))
        return nullptr;
    return resolved;
}

bool SymbolResolver::IsNativeLoaderHandle(void *handle)
{
    for (ElfLoader *loader : m_NativeLoaders)
        if (loader && loader == handle)
            return true;
    return false;
}

void *SymbolResolver::NativeLoaderByName(const std::string &fileName)
{
    auto it = m_NativeByName.find(fileName);
    return it != m_NativeByName.end() ? it->second : nullptr;
}

void *SymbolResolver::FindInNativeLoader(void *handle, const std::string &symbolName)
{
    for (ElfLoader *loader : m_NativeLoaders)
        if (loader && loader == handle)
            return loader->FindExportedSymbol(symbolName);
    return nullptr;
}

bool SymbolResolver::IsKnownLibrary(const std::string &fileName)
{
    if (fileName.find(".so") == std::string::npos || IsNativeLoaded(fileName) || m_LibraryMap.count(fileName))
        return true;
    std::string stem = fileName.substr(0, fileName.find(".so"));
    for (const auto &entry : m_LibraryMap)
        if (entry.first.substr(0, entry.first.find(".so")) == stem)
            return true;
    return false;
}

bool SymbolResolver::IsNativeLoaded(const std::string &fileName)
{
    return std::find(m_LoadedNativeNames.begin(), m_LoadedNativeNames.end(), fileName) != m_LoadedNativeNames.end();
}

void *bridgeGetLoadedLibrary(const char *dllName)
{
    return SymbolResolver::GetInstance().GetLoadedLibrary(dllName);
}

void *bridgeHookImport(const char *symbolName, void *replacement)
{
    return SymbolResolver::GetInstance().HookImport(symbolName, replacement);
}

// The address a natively loaded Linux shared object exports under name, or
// NULL (namco/namcoN2Csneo.c: the engine's own symbols).
extern "C" void *bridgeFindNativeSymbol(const char *symbolName)
{
    if (!symbolName)
        return nullptr;
    return SymbolResolver::GetInstance().FindNativeSymbol(symbolName);
}

void *SymbolResolver::GetLoadedLibrary(const std::string &dllName)
{
    for (void *handle : m_LoadedLibraries)
    {
        if (!handle)
            continue;
        char path[MAX_PATH];
        if (GetModuleFileNameA(reinterpret_cast<HMODULE>(handle), path, sizeof(path)))
        {
            const char *base = strrchr(path, '\\');
            if (base && _stricmp(base + 1, dllName.c_str()) == 0)
                return handle;
        }
    }
    return nullptr;
}

bool SymbolResolver::ProcessAllRelocations()
{
    for (auto it = m_NativeLoaders.rbegin(); it != m_NativeLoaders.rend(); ++it)
    {
        if (*it && !(*it)->ProcessRelocations())
        {
            return false;
        }
    }
    return true;
}

void SymbolResolver::PatchAllSOs()
{
    for (auto &patch : m_PendingSOPatches)
    {
        log_info("Applying deferred SO patch: base=0x%08X path=%s", (uint32_t)patch.first, patch.second.c_str());
        patchSO(patch.first, patch.second.c_str());
    }
    m_PendingSOPatches.clear();
}

void SymbolResolver::RecordCopy(const std::string &symbolName, void *source, void *copy, uint32_t size)
{
    m_Copies[symbolName] = {(uintptr_t)source, (uintptr_t)copy, size};
}

void SymbolResolver::RebindCopies()
{
    size_t rebound = 0;
    if (m_Copies.empty())
        return;
    for (ElfLoader *loader : m_NativeLoaders)
        if (loader)
            rebound += loader->RebindCopies(m_Copies);
    log_info("Pointed %zu of the libraries' references at the executable's %zu copies", rebound, m_Copies.size());
}

bool SymbolResolver::RunAllInits()
{
    for (auto it = m_NativeLoaders.rbegin(); it != m_NativeLoaders.rend(); ++it)
    {
        if (*it && !(*it)->RunInit())
        {
            return false;
        }
    }
    return true;
}

void *SymbolResolver::ResolveSymbolInSharedLibs(const std::string &symbolName)
{
    for (ElfLoader *loader : m_NativeLoaders)
    {
        if (!loader)
            continue;
        void *addr = loader->FindExportedSymbol(symbolName);
        if (addr)
        {
            log_trace("ResolveSymbolInSharedLibs: '%s' found in native SO at %p", symbolName.c_str(), addr);
            return addr;
        }
    }

    for (void *handle : m_LoadedLibraries)
    {
        if (!handle)
            continue;
        void *symbolAddr = reinterpret_cast<void *>(GetProcAddress(reinterpret_cast<HMODULE>(handle), symbolName.c_str()));
        if (symbolAddr)
        {
            log_trace("ResolveSymbolInSharedLibs: '%s' found in loaded DLL at %p", symbolName.c_str(), symbolAddr);
            return symbolAddr;
        }
    }

    auto vtableIt = m_VTables.find(symbolName);
    if (vtableIt != m_VTables.end())
    {
        log_info("ResolveSymbolInSharedLibs: '%s' found in internal VTable bridge at %p", symbolName.c_str(), vtableIt->second);
        return vtableIt->second;
    }

    log_info("ResolveSymbolInSharedLibs: '%s' not found in any shared library", symbolName.c_str());
    return nullptr;
}

#endif