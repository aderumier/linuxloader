// Cross-build with pthreadMapper/Mutex/Cond/Thread.cpp and --gc-sections.
// Exercises the Linux synchronization behavior PhysX relies on.
#include "loader/elfLoader/pthread/pthreadInternal.hpp"
#include "loader/elfLoader/pthread/pthreadEmu.hpp"
#include "loader/elfLoader/linuxStack.hpp"
#include <cassert>
#include <cstdio>
#include <initializer_list>

// These tests execute C++ callbacks, not ELF code or ELF TLS.
bool LinuxStack::CommitCurrentThreadStack()
{
    return true;
}
namespace Tls
{
    void *EnsureThreadTls()
    {
        return nullptr;
    }
    void ReleaseThreadTls()
    {
    }
} // namespace Tls

static unsigned char gate[24], condition[48];
static HANDLE entered, finished;
static uint32_t workerSelf;
static bool predicate;

static void *waitGate(void *)
{
    workerSelf = PthreadEmu::pthreadSelf();
    SetEvent(entered);
    assert(PthreadEmu::pthreadMutexLock(gate) == 0);
    SetEvent(finished);
    assert(PthreadEmu::pthreadMutexUnlock(gate) == 0);
    return nullptr;
}
static DWORD WINAPI releaseGate(void *)
{
    // glibc normal mutexes allow this; PhysX uses it to signal an event.
    assert(PthreadEmu::pthreadMutexUnlock(gate) == 0);
    return 0;
}
static void *waitCondition(void *)
{
    assert(PthreadEmu::pthreadMutexLock(gate) == 0);
    SetEvent(entered);
    while (!predicate)
        assert(PthreadEmu::pthreadCondWait(condition, gate) == 0);
    assert(PthreadEmu::pthreadMutexTrylock(gate) == LINUX_EBUSY);
    assert(PthreadEmu::pthreadMutexUnlock(gate) == 0);
    SetEvent(finished);
    return nullptr;
}
static void join(uint32_t thread)
{
    assert(WaitForSingleObject(finished, 5000) == WAIT_OBJECT_0);
    assert(PthreadEmu::pthreadJoin(thread, nullptr) == 0);
}
int main()
{
    PthreadMapper::Initialize();
    entered = CreateEvent(nullptr, TRUE, FALSE, nullptr);
    finished = CreateEvent(nullptr, TRUE, FALSE, nullptr);
    assert(PthreadEmu::pthreadMutexInit(gate, nullptr) == 0);
    assert(PthreadEmu::pthreadMutexLock(gate) == 0);
    assert(PthreadEmu::pthreadMutexTrylock(gate) == LINUX_EBUSY);
    uint32_t thread;
    assert(PthreadEmu::pthreadCreate(&thread, nullptr, waitGate, nullptr) == 0);
    assert(WaitForSingleObject(entered, 5000) == WAIT_OBJECT_0);
    assert(WaitForSingleObject(finished, 100) == WAIT_TIMEOUT);
    HANDLE releaser = CreateThread(nullptr, 0, releaseGate, nullptr, 0, nullptr);
    assert(WaitForSingleObject(releaser, 5000) == WAIT_OBJECT_0);
    CloseHandle(releaser);
    join(thread);
    assert(workerSelf == thread);

    ResetEvent(entered);
    ResetEvent(finished);
    assert(PthreadEmu::pthreadCondInit(condition, nullptr) == 0);
    assert(PthreadEmu::pthreadCreate(&thread, nullptr, waitCondition, nullptr) == 0);
    assert(WaitForSingleObject(entered, 5000) == WAIT_OBJECT_0);
    assert(PthreadEmu::pthreadMutexLock(gate) == 0);
    predicate = true;
    assert(PthreadEmu::pthreadCondSignal(condition) == 0);
    assert(PthreadEmu::pthreadMutexUnlock(gate) == 0);
    join(thread);
    timespec expired = {0, 0};
    assert(PthreadEmu::pthreadMutexLock(gate) == 0);
    assert(PthreadEmu::pthreadCondTimedwait(condition, gate, &expired) == LINUX_ETIMEDOUT);
    assert(PthreadEmu::pthreadMutexTrylock(gate) == LINUX_EBUSY);
    assert(PthreadEmu::pthreadMutexUnlock(gate) == 0);
    assert(PthreadEmu::pthreadCondDestroy(condition) == 0);
    assert(PthreadEmu::pthreadMutexDestroy(gate) == 0);

    void *attr = nullptr;
    assert(PthreadEmu::pthreadMutexattrInit(&attr) == 0);
    for (int type : {LINUX_PTHREAD_MUTEX_RECURSIVE, LINUX_PTHREAD_MUTEX_ERRORCHECK})
    {
        assert(PthreadEmu::pthreadMutexattrSettype(&attr, type) == 0);
        assert(PthreadEmu::pthreadMutexInit(gate, &attr) == 0);
        assert(PthreadEmu::pthreadMutexLock(gate) == 0);
        if (type == LINUX_PTHREAD_MUTEX_RECURSIVE)
        {
            assert(PthreadEmu::pthreadMutexTrylock(gate) == 0);
            assert(PthreadEmu::pthreadMutexUnlock(gate) == 0);
        }
        else
        {
            assert(PthreadEmu::pthreadMutexTrylock(gate) == LINUX_EBUSY);
            assert(PthreadEmu::pthreadMutexLock(gate) == LINUX_EDEADLK);
        }
        assert(PthreadEmu::pthreadMutexUnlock(gate) == 0);
        assert(PthreadEmu::pthreadMutexDestroy(gate) == 0);
    }
    assert(PthreadEmu::pthreadMutexattrDestroy(&attr) == 0);
    CloseHandle(entered);
    CloseHandle(finished);
    PthreadMapper::Shutdown();
    puts("PASS: normal mutex blocking/cross-thread release, pthread identity, condition signal/timeout, recursive/error-check mutexes");
}
