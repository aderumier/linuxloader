#if defined(_WIN32) || defined(__MINGW32__)
#include "ipcBridge.hpp"
#include <windows.h>
#include <cstdint>
#include <cstdarg>
#include <vector>
#include <map>
#include "../log/log.h"
#include "symbolResolver.hpp"
#include "libcBridge.hpp"

#define MAP(name, func) SymbolResolver::GetInstance().RegisterVTable(name, reinterpret_cast<void *>(func))

namespace IpcBridge
{

    void initBridges()
    {
        log_info("Initializing IPC Bridges...");

        MAP("shmget", bridgeShmget);
        MAP("shmat", bridgeShmat);
        MAP("shmctl", bridgeShmctl);
        MAP("shmdt", bridgeShmdt);

        // System V semaphores, as Linux's within the process: segaboot
        // posts before it waits on the same thread; Puck Off's threads
        // signal each other with them (its DNS/connect worker, its own
        // semaphore objects): a wait that returned at once left its
        // connections never done.
        MAP("semget", bridgeSemget);
        MAP("semop", bridgeSemop);
        MAP("semtimedop", bridgeSemtimedop);
        MAP("semctl", bridgeSemctl);
    }
}

// The semaphore sets: values under one lock, waiters on one condition.
namespace
{
    struct SemSet
    {
        int key;
        std::vector<int> values;
    };
    std::map<int, SemSet> g_semSets;
    int g_semNextId = 1;
    CRITICAL_SECTION g_semLock;
    CONDITION_VARIABLE g_semChanged = CONDITION_VARIABLE_INIT;
    INIT_ONCE g_semInit = INIT_ONCE_STATIC_INIT;

    BOOL CALLBACK semInitOnce(PINIT_ONCE, PVOID, PVOID *)
    {
        InitializeCriticalSection(&g_semLock);
        return TRUE;
    }

    void semLock()
    {
        InitOnceExecuteOnce(&g_semInit, semInitOnce, NULL, NULL);
        EnterCriticalSection(&g_semLock);
    }

    // i386 Linux's struct sembuf.
    struct LinuxSembuf
    {
        unsigned short num;
        short op;
        short flg;
    };

    const int LINUX_IPC_PRIVATE = 0, LINUX_IPC_CREAT = 01000, LINUX_IPC_EXCL = 02000, LINUX_IPC_NOWAIT = 04000;
    const int LINUX_IPC_RMID = 0, LINUX_GETVAL = 12, LINUX_GETALL = 13, LINUX_SETVAL = 16, LINUX_SETALL = 17;
    const int LINUX_EAGAIN = 11, LINUX_EINVAL = 22, LINUX_ENOENT = 2, LINUX_EEXIST = 17, LINUX_EFBIG = 27;

    // Whether the operations can all be done now; done if so.
    bool semTry(SemSet &set, const LinuxSembuf *ops, size_t n)
    {
        for (size_t i = 0; i < n; i++)
        {
            int v = set.values[ops[i].num];
            if ((ops[i].op < 0 && v + ops[i].op < 0) || (ops[i].op == 0 && v != 0))
                return false;
        }
        for (size_t i = 0; i < n; i++)
            set.values[ops[i].num] += ops[i].op;
        return true;
    }
}

extern "C" int *__errno_location(void);

extern "C"
{
    int bridgeSemget(int key, int nsems, int flags)
    {
        semLock();
        if (key != LINUX_IPC_PRIVATE)
            for (auto &it : g_semSets)
                if (it.second.key == key)
                {
                    int id = it.first;
                    LeaveCriticalSection(&g_semLock);
                    if ((flags & LINUX_IPC_CREAT) && (flags & LINUX_IPC_EXCL))
                    {
                        *__errno_location() = LINUX_EEXIST;
                        return -1;
                    }
                    return id;
                }
        if (key != LINUX_IPC_PRIVATE && !(flags & LINUX_IPC_CREAT))
        {
            LeaveCriticalSection(&g_semLock);
            *__errno_location() = LINUX_ENOENT;
            return -1;
        }
        if (nsems <= 0 || nsems > 256)
            nsems = 1;
        int id = g_semNextId++;
        g_semSets[id] = SemSet{key, std::vector<int>((size_t)nsems, 0)};
        LeaveCriticalSection(&g_semLock);
        return id;
    }

    // timeoutMs: INFINITE, or how long to wait.
    static int semDo(int id, const LinuxSembuf *ops, size_t n, DWORD timeoutMs)
    {
        semLock();
        auto it = g_semSets.find(id);
        if (it == g_semSets.end() || !ops)
        {
            LeaveCriticalSection(&g_semLock);
            *__errno_location() = LINUX_EINVAL;
            return -1;
        }
        bool noWait = false;
        for (size_t i = 0; i < n; i++)
        {
            if (ops[i].num >= it->second.values.size())
            {
                LeaveCriticalSection(&g_semLock);
                *__errno_location() = LINUX_EFBIG;
                return -1;
            }
            if (ops[i].flg & LINUX_IPC_NOWAIT)
                noWait = true;
        }
        ULONGLONG start = GetTickCount64();
        for (;;)
        {
            it = g_semSets.find(id);
            if (it == g_semSets.end())
            {
                LeaveCriticalSection(&g_semLock);
                *__errno_location() = LINUX_EINVAL; // removed while waiting (EIDRM)
                return -1;
            }
            if (semTry(it->second, ops, n))
            {
                WakeAllConditionVariable(&g_semChanged);
                LeaveCriticalSection(&g_semLock);
                return 0;
            }
            DWORD left = INFINITE;
            if (timeoutMs != INFINITE)
            {
                ULONGLONG spent = GetTickCount64() - start;
                left = spent >= timeoutMs ? 0 : (DWORD)(timeoutMs - spent);
            }
            if (noWait || left == 0)
            {
                LeaveCriticalSection(&g_semLock);
                *__errno_location() = LINUX_EAGAIN;
                return -1;
            }
            SleepConditionVariableCS(&g_semChanged, &g_semLock, left);
        }
    }

    int bridgeSemop(int id, void *ops, unsigned int n)
    {
        return semDo(id, (const LinuxSembuf *)ops, n, INFINITE);
    }

    // i386 Linux's struct timespec: 32-bit seconds and nanoseconds.
    int bridgeSemtimedop(int id, void *ops, unsigned int n, const int32_t *timeout)
    {
        DWORD ms = timeout ? (DWORD)(timeout[0] * 1000 + timeout[1] / 1000000) : INFINITE;
        return semDo(id, (const LinuxSembuf *)ops, n, ms);
    }

    int bridgeSemctl(int id, int num, int cmd, ...)
    {
        va_list args;
        va_start(args, cmd);
        void *arg = va_arg(args, void *); // (the union semun, a word)
        va_end(args);
        cmd &= 0xff; // (IPC_64)
        semLock();
        auto it = g_semSets.find(id);
        int result = 0;
        if (it == g_semSets.end())
            result = -1;
        else if (cmd == LINUX_IPC_RMID)
            g_semSets.erase(it);
        else if (cmd == LINUX_SETVAL && num >= 0 && (size_t)num < it->second.values.size())
            it->second.values[num] = (int)(intptr_t)arg;
        else if (cmd == LINUX_GETVAL && num >= 0 && (size_t)num < it->second.values.size())
            result = it->second.values[num];
        else if (cmd == LINUX_SETALL && arg)
            for (size_t i = 0; i < it->second.values.size(); i++)
                it->second.values[i] = ((unsigned short *)arg)[i];
        else if (cmd == LINUX_GETALL && arg)
            for (size_t i = 0; i < it->second.values.size(); i++)
                ((unsigned short *)arg)[i] = (unsigned short)it->second.values[i];
        // (IPC_STAT and the others: done, nothing given back)
        WakeAllConditionVariable(&g_semChanged);
        LeaveCriticalSection(&g_semLock);
        if (result < 0)
            *__errno_location() = LINUX_EINVAL;
        return result;
    }

    int bridgeShmget(int key, size_t size, int shmflg)
    {
        log_debug("shmget(key=%d, size=%zu, flags=0x%X)", key, size, shmflg);

        if (g_shmMap.find(key) != g_shmMap.end())
        {
            log_trace("shmget: Returning existing key %d", key);
            return key;
        }

        char mapName[64];
        sprintf(mapName, "Global\\Windy_SHM_%d", key);

        HANDLE hMap = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, (DWORD)size, mapName);
        // Global\ takes SeCreateGlobalPrivilege, which a user's session has
        // not (access denied; Wine never asks): the session's own namespace.
        if (!hMap && GetLastError() == ERROR_ACCESS_DENIED)
        {
            sprintf(mapName, "Local\\Windy_SHM_%d", key);
            hMap = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, (DWORD)size, mapName);
        }

        if (!hMap)
        {
            log_error("shmget failed: CreateFileMapping error %lu", GetLastError());
            return -1;
        }

        if (GetLastError() == ERROR_ALREADY_EXISTS)
        {
            log_trace("shmget: Opened existing mapping for key %d", key);
        }

        ShmInfo info;
        info.hMap = hMap;
        info.pMem = NULL;
        info.size = size;
        info.key = key;

        g_shmMap[key] = info;

        log_debug("shmget: Created mapping for key %d, size %zu", key, size);
        return key;
    }

    void *bridgeShmat(int shmid, const void *shmaddr, int shmflg)
    {
        log_trace("shmat(id=%d, addr=%p, flags=0x%X)", shmid, shmaddr, shmflg);

        if (g_shmMap.find(shmid) == g_shmMap.end())
        {
            log_error("shmat failed: Invalid shmid %d", shmid);
            return (void *)-1;
        }

        ShmInfo &info = g_shmMap[shmid];

        if (info.pMem)
        {
            return info.pMem;
        }

        info.pMem = MapViewOfFile(info.hMap, FILE_MAP_ALL_ACCESS, 0, 0, 0);

        if (!info.pMem)
        {
            log_error("shmat failed: MapViewOfFile error %lu", GetLastError());
            return (void *)-1;
        }

        log_debug("shmat: Attached id=%d at %p", shmid, info.pMem);
        return info.pMem;
    }

    int bridgeShmctl(int shmid, int cmd, void *buf)
    {
        if (cmd == 0)
        { // IPC_RMID
            log_debug("shmctl: Removing id=%d", shmid);

            if (g_shmMap.find(shmid) != g_shmMap.end())
            {
                ShmInfo &info = g_shmMap[shmid];

                if (info.pMem)
                {
                    UnmapViewOfFile(info.pMem);
                }

                if (info.hMap)
                {
                    CloseHandle(info.hMap);
                }

                g_shmMap.erase(shmid);
            }
        }

        return 0;
    }

    int bridgeShmdt(const void *shmaddr)
    {
        log_trace("shmdt(%p)", shmaddr);
        return 0;
    }
}   

#endif