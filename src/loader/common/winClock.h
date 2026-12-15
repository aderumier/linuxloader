// clock_nanosleep on Windows (linuxloader.exe): winpthreads' refuses
// TIMER_ABSTIME on the monotonic clock (EINVAL at once, so a loop pacing a
// beat on it spins: WMMT4's 60 Hz frame clock, IT's I/O board packets, the
// Cimarron's refresh). What is left is slept on a high-resolution timer,
// the last bit yielded.

#ifndef WIN_CLOCK_H
#define WIN_CLOCK_H

#ifdef _WIN32

#include <windows.h>
#include <errno.h>
#include <pthread.h>
#include <time.h>

static inline int llWinClockNanosleep(clockid_t clock, int flags, const struct timespec *request,
                                      struct timespec *remain)
{
    static __thread HANDLE timer;
    struct timespec now;
    double until;

    (void)remain;
    if (!request)
        return EINVAL;
    clock_gettime(clock, &now);
    until = request->tv_sec + request->tv_nsec / 1e9;
    if (!(flags & TIMER_ABSTIME))
        until += now.tv_sec + now.tv_nsec / 1e9;
    if (!timer)
        timer = CreateWaitableTimerExW(NULL, NULL, 0x2 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */,
                                       TIMER_ALL_ACCESS);
    for (;;)
    {
        double left;
        clock_gettime(clock, &now);
        left = until - (now.tv_sec + now.tv_nsec / 1e9);
        if (left <= 0)
            return 0;
        if (left > 0.0015 && timer)
        {
            LARGE_INTEGER due;
            due.QuadPart = -(LONGLONG)((left - 0.001) * 1e7); // 100 ns units, relative
            if (SetWaitableTimer(timer, &due, 0, NULL, NULL, FALSE))
            {
                WaitForSingleObject(timer, INFINITE);
                continue;
            }
        }
        if (left > 0.002)
            Sleep(1);
        else
            SwitchToThread();
    }
}
#define clock_nanosleep llWinClockNanosleep

#endif

#endif
