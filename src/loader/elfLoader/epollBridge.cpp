// epoll and eventfd for the Linux games on Windows (Namco ES1: Dead Heat,
// Maximum Heat 3D and Dead Heat Riders run boost::asio's epoll reactor).
//
// The descriptors are the loader's, in a range neither the CRT's nor
// Winsock's take. An epoll set watches the game's sockets (Winsock handles,
// polled with WSAPoll) and its eventfds (a counter); epoll_wait looks at them
// every millisecond or so until one is ready or the timeout passes.
// EPOLLET reports a state only when it is new (asio re-arms its interrupter
// with EPOLL_CTL_MOD, which makes it new again), EPOLLONESHOT once.

#include <winsock2.h>
#include <windows.h>

#include <errno.h>
#include <stdint.h>
#include <string.h>

#include <map>
#include <mutex>

#include "../log/log.h"
#include "symbolResolver.hpp"

#define MAP(name, func) SymbolResolver::GetInstance().RegisterVTable(name, reinterpret_cast<void *>(func))

namespace
{
// Linux's values.
enum
{
    L_EPOLLIN = 0x001,
    L_EPOLLPRI = 0x002,
    L_EPOLLOUT = 0x004,
    L_EPOLLERR = 0x008,
    L_EPOLLHUP = 0x010,
    L_EPOLLONESHOT = 1u << 30,
    L_EPOLLET = 1u << 31,
    L_EPOLL_CTL_ADD = 1,
    L_EPOLL_CTL_DEL = 2,
    L_EPOLL_CTL_MOD = 3,
    L_EFD_SEMAPHORE = 1,
    L_O_NONBLOCK = 0x800,
    L_F_GETFL = 3,
    L_F_SETFL = 4,
    L_EAGAIN = 11,
    L_EBADF = 9,
    L_EEXIST = 17,
    L_ENOENT = 2,
    L_EINVAL = 22,
};

#pragma pack(push, 1)
struct LinuxEpollEvent
{
    uint32_t events;
    uint64_t data;
};
#pragma pack(pop)

const int FIRST_FD = 0x7e000000;

struct Watch
{
    uint32_t events;
    uint64_t data;
    uint32_t last;  // the state last reported (EPOLLET)
    bool disabled;  // reported once (EPOLLONESHOT)
};

struct Object
{
    bool isEpoll;
    // eventfd
    uint64_t counter;
    bool semaphore, nonblocking;
    // epoll
    std::map<int, Watch> watches;
};

std::mutex lock;
std::map<int, Object> objects;
volatile bool watching; // a socket has been in an epoll set
int nextFd = FIRST_FD;
HANDLE activity; // set when an eventfd is written or a set changes

void wake()
{
    if (activity)
        SetEvent(activity);
}

int newObject(bool isEpoll)
{
    std::lock_guard<std::mutex> guard(lock);
    if (!activity)
        activity = CreateEventA(NULL, FALSE, FALSE, NULL);
    int fd = nextFd++;
    Object &o = objects[fd];
    o.isEpoll = isEpoll;
    o.counter = 0;
    o.semaphore = o.nonblocking = false;
    return fd;
}

extern "C" SOCKET bridgeSocketHandle(int fd);

// A socket's state, as epoll's bits.
uint32_t socketState(int fd, uint32_t wanted)
{
    WSAPOLLFD p;
    p.fd = bridgeSocketHandle(fd);
    p.events = 0;
    if (wanted & (L_EPOLLIN | L_EPOLLPRI))
        p.events |= POLLRDNORM;
    if (wanted & L_EPOLLOUT)
        p.events |= POLLWRNORM;
    p.revents = 0;
    if (WSAPoll(&p, 1, 0) <= 0)
        return 0;
    uint32_t s = 0;
    if (p.revents & (POLLRDNORM | POLLRDBAND))
        s |= L_EPOLLIN;
    if (p.revents & POLLWRNORM)
        s |= L_EPOLLOUT;
    if (p.revents & POLLERR)
        s |= L_EPOLLERR;
    if (p.revents & POLLHUP)
        s |= L_EPOLLHUP | L_EPOLLIN;
    if (p.revents & POLLNVAL)
        s |= L_EPOLLERR;
    return s;
}

// Under the lock: the state of what fd is.
uint32_t stateOf(int fd, uint32_t wanted)
{
    auto it = objects.find(fd);
    if (it != objects.end())
        return (it->second.counter ? (int)L_EPOLLIN : 0) | L_EPOLLOUT;
    return socketState(fd, wanted);
}
} // namespace

extern "C" int linuxEventIsFd(int fd)
{
    if (fd < FIRST_FD)
        return 0;
    std::lock_guard<std::mutex> guard(lock);
    return objects.count(fd) != 0;
}

// The game reads (bits EPOLLIN) or writes (EPOLLOUT) a socket: its edge
// is armed again. Linux's edge-triggered epoll reports every arrival;
// reporting only the state's changes, a socket that never empties between
// two waits (a LAN peer's steady datagrams: WMMT4's cabinet link) would
// never be reported again (boost::asio reads only when told).
extern "C" void linuxEpollRearm(int fd, unsigned bits)
{
    if (!watching)
        return;
    std::lock_guard<std::mutex> guard(lock);
    for (auto &o : objects)
    {
        auto w = o.second.watches.find(fd);
        if (w != o.second.watches.end())
            w->second.last &= ~bits;
    }
}

// A socket closed: out of every epoll set, as Linux's close does (Winsock
// hands its handle out again: boost::asio's next socket would get EEXIST).
extern "C" void linuxEpollForget(int fd)
{
    std::lock_guard<std::mutex> guard(lock);
    for (auto &o : objects)
        o.second.watches.erase(fd);
}

extern "C" int linuxEventClose(int fd)
{
    std::lock_guard<std::mutex> guard(lock);
    objects.erase(fd);
    for (auto &o : objects)
        o.second.watches.erase(fd);
    return 0;
}

extern "C" ssize_t linuxEventRead(int fd, void *buf, size_t count)
{
    if (count < 8)
    {
        errno = L_EINVAL;
        return -1;
    }
    for (;;)
    {
        {
            std::lock_guard<std::mutex> guard(lock);
            auto it = objects.find(fd);
            if (it == objects.end() || it->second.isEpoll)
            {
                errno = it == objects.end() ? L_EBADF : L_EINVAL;
                return -1;
            }
            Object &o = it->second;
            if (o.counter)
            {
                uint64_t value = o.semaphore ? 1 : o.counter;
                o.counter -= value;
                memcpy(buf, &value, 8);
                return 8;
            }
            if (o.nonblocking)
            {
                errno = L_EAGAIN;
                return -1;
            }
        }
        WaitForSingleObject(activity, 2);
    }
}

extern "C" ssize_t linuxEventWrite(int fd, const void *buf, size_t count)
{
    if (count < 8)
    {
        errno = L_EINVAL;
        return -1;
    }
    uint64_t value;
    memcpy(&value, buf, 8);
    std::lock_guard<std::mutex> guard(lock);
    auto it = objects.find(fd);
    if (it == objects.end() || it->second.isEpoll)
    {
        errno = it == objects.end() ? L_EBADF : L_EINVAL;
        return -1;
    }
    it->second.counter += value;
    wake();
    return 8;
}

// fcntl on one of these: O_NONBLOCK kept, the rest answered 0.
extern "C" int linuxEventFcntl(int fd, int cmd, long arg)
{
    std::lock_guard<std::mutex> guard(lock);
    auto it = objects.find(fd);
    if (it == objects.end())
    {
        errno = L_EBADF;
        return -1;
    }
    if (cmd == L_F_GETFL)
        return it->second.nonblocking ? (int)L_O_NONBLOCK : 0;
    if (cmd == L_F_SETFL)
        it->second.nonblocking = (arg & L_O_NONBLOCK) != 0;
    return 0;
}

namespace
{
int bridgeEventfd(unsigned int initval, int flags)
{
    int fd = newObject(false);
    std::lock_guard<std::mutex> guard(lock);
    Object &o = objects[fd];
    o.counter = initval;
    o.semaphore = (flags & L_EFD_SEMAPHORE) != 0;
    o.nonblocking = (flags & L_O_NONBLOCK) != 0;
    log_debug("eventfd(%u, 0x%x) = 0x%x", initval, flags, fd);
    return fd;
}

int bridgeEpollCreate(int size)
{
    (void)size;
    int fd = newObject(true);
    log_debug("epoll_create = 0x%x", fd);
    return fd;
}

int bridgeEpollCreate1(int flags)
{
    (void)flags;
    return bridgeEpollCreate(1);
}

int bridgeEpollCtl(int epfd, int op, int fd, LinuxEpollEvent *event)
{
    std::lock_guard<std::mutex> guard(lock);
    auto it = objects.find(epfd);
    if (it == objects.end() || !it->second.isEpoll)
    {
        errno = L_EBADF;
        return -1;
    }
    auto &watches = it->second.watches;
    auto w = watches.find(fd);
    switch (op)
    {
    case L_EPOLL_CTL_ADD:
        if (w != watches.end())
        {
            errno = L_EEXIST;
            return -1;
        }
        // fallthrough
    case L_EPOLL_CTL_MOD:
        if (op == L_EPOLL_CTL_MOD && w == watches.end())
        {
            errno = L_ENOENT;
            return -1;
        }
        if (!event)
        {
            errno = L_EINVAL;
            return -1;
        }
        watches[fd] = Watch{event->events, event->data, 0, false};
        watching = true;
        break;
    case L_EPOLL_CTL_DEL:
        if (w == watches.end())
        {
            errno = L_ENOENT;
            return -1;
        }
        watches.erase(w);
        break;
    default:
        errno = L_EINVAL;
        return -1;
    }
    wake();
    return 0;
}

int bridgeEpollWait(int epfd, LinuxEpollEvent *events, int maxevents, int timeout)
{
    if (maxevents <= 0 || !events)
    {
        errno = L_EINVAL;
        return -1;
    }
    ULONGLONG start = GetTickCount64();
    for (;;)
    {
        int n = 0;
        {
            std::lock_guard<std::mutex> guard(lock);
            auto it = objects.find(epfd);
            if (it == objects.end() || !it->second.isEpoll)
            {
                errno = L_EBADF;
                return -1;
            }
            for (auto &entry : it->second.watches)
            {
                if (n >= maxevents)
                    break;
                Watch &w = entry.second;
                if (w.disabled)
                    continue;
                uint32_t wanted = w.events | L_EPOLLERR | L_EPOLLHUP;
                uint32_t state = stateOf(entry.first, w.events) & wanted;
                uint32_t report = (w.events & L_EPOLLET) ? state & ~w.last : state;
                w.last = state;
                if (!report)
                    continue;
                if (w.events & L_EPOLLONESHOT)
                    w.disabled = true;
                events[n].events = report;
                events[n].data = w.data;
                n++;
            }
        }
        if (n)
            return n;
        if (timeout == 0)
            return 0;
        if (timeout > 0 && GetTickCount64() - start >= (ULONGLONG)timeout)
            return 0;
        WaitForSingleObject(activity, 1);
    }
}

int bridgeEpollPwait(int epfd, LinuxEpollEvent *events, int maxevents, int timeout, const void *sigmask)
{
    (void)sigmask;
    return bridgeEpollWait(epfd, events, maxevents, timeout);
}
} // namespace

namespace EpollBridge
{
void initBridges()
{
    MAP("epoll_create", bridgeEpollCreate);
    MAP("epoll_create1", bridgeEpollCreate1);
    MAP("epoll_ctl", bridgeEpollCtl);
    MAP("epoll_wait", bridgeEpollWait);
    MAP("epoll_pwait", bridgeEpollPwait);
    MAP("eventfd", bridgeEventfd);
}
} // namespace EpollBridge
