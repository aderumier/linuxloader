// POSIX message queues for the Linux games on Windows (WMMT4 and WMMT5DX+
// pass messages between their own threads through named queues, opened
// O_CREAT | O_NONBLOCK, with SIGEV_THREAD notification).
//
// The queues live in the process: a name is a queue, a descriptor one of
// the loader's (positive, out of the CRT's and Winsock's ranges) naming a
// queue and its own O_NONBLOCK. Messages come out highest priority first,
// in order of arrival within a priority. A notification registered with
// mq_notify fires once, when a message arrives on an empty queue: its
// function runs on a thread of its own (the ELF loader's pthread, as the
// game's threads), with the sigevent's value.

#include <windows.h>
#include <stdint.h>
#include <string.h>
#include <map>
#include <string>
#include <vector>
#include "../log/log.h"
#include "symbolResolver.hpp"
#include "pthread/pthreadEmu.hpp"

#define MAP(name, func) SymbolResolver::GetInstance().RegisterVTable(name, reinterpret_cast<void *>(func))

namespace
{
// Linux's values.
enum
{
    L_O_ACCMODE = 3,
    L_O_CREAT = 0x40,
    L_O_EXCL = 0x80,
    L_O_NONBLOCK = 0x800,
    L_SIGEV_SIGNAL = 0,
    L_SIGEV_NONE = 1,
    L_SIGEV_THREAD = 2,
    L_EAGAIN = 11,
    L_EBADF = 9,
    L_EBUSY = 16,
    L_EEXIST = 17,
    L_ENOENT = 2,
    L_EINVAL = 22,
    L_EMSGSIZE = 90,
};

struct LinuxMqAttr
{
    int32_t mq_flags, mq_maxmsg, mq_msgsize, mq_curmsgs;
    int32_t reserved[4];
};

struct LinuxSigevent
{
    void *sigev_value;
    int32_t sigev_signo;
    int32_t sigev_notify;
    void (*sigev_notify_function)(void *);
    void *sigev_notify_attributes;
};

struct Message
{
    unsigned priority;
    std::vector<char> data;
};

struct Queue
{
    std::string name;
    int32_t maxmsg, msgsize;
    std::vector<Message> messages; // highest priority first, FIFO within one
    int opens;
    bool unlinked;
    bool notifying;
    LinuxSigevent notification;
    CONDITION_VARIABLE changed;
};

struct Descriptor
{
    Queue *queue;
    bool nonblock;
};

const int firstDescriptor = 0x6d710000; // "mq"

CRITICAL_SECTION lock;
std::map<std::string, Queue *> byName;
std::map<int, Descriptor> descriptors;
int nextDescriptor = firstDescriptor;

struct Locked
{
    Locked()
    {
        EnterCriticalSection(&lock);
    }
    ~Locked()
    {
        LeaveCriticalSection(&lock);
    }
};

int fail(int error)
{
    errno = error;
    return -1;
}

Descriptor *find(int mqd)
{
    auto it = descriptors.find(mqd);
    return it == descriptors.end() ? nullptr : &it->second;
}

void release(Queue *q)
{
    if (q->opens == 0 && q->unlinked)
        delete q;
}

// The notification's function on a thread of its own.
void notify(const LinuxSigevent &event)
{
    if (event.sigev_notify != L_SIGEV_THREAD || !event.sigev_notify_function)
        return;
    uint32_t thread = 0;
    if (PthreadEmu::pthreadCreate(&thread, nullptr, (void *(*)(void *))(void (*)(void))event.sigev_notify_function,
                                  event.sigev_value) == 0)
        PthreadEmu::pthreadDetach(thread);
    else
        log_error("mq_notify: cannot start the notification thread");
}

int bridgeMqOpen(const char *name, int flags, int mode, const LinuxMqAttr *attr)
{
    (void)mode;
    if (!name)
        return fail(L_EINVAL);
    Locked held;
    auto it = byName.find(name);
    Queue *q;
    if (it != byName.end())
    {
        if ((flags & L_O_CREAT) && (flags & L_O_EXCL))
            return fail(L_EEXIST);
        q = it->second;
    }
    else
    {
        if (!(flags & L_O_CREAT))
            return fail(L_ENOENT);
        if (attr && (attr->mq_maxmsg <= 0 || attr->mq_msgsize <= 0))
            return fail(L_EINVAL);
        q = new Queue();
        q->name = name;
        q->maxmsg = attr ? attr->mq_maxmsg : 10;
        q->msgsize = attr ? attr->mq_msgsize : 8192;
        InitializeConditionVariable(&q->changed);
        byName[name] = q;
    }
    q->opens++;
    int mqd = nextDescriptor++;
    descriptors[mqd] = {q, (flags & L_O_NONBLOCK) != 0};
    return mqd;
}

int bridgeMqClose(int mqd)
{
    Locked held;
    Descriptor *d = find(mqd);
    if (!d)
        return fail(L_EBADF);
    Queue *q = d->queue;
    descriptors.erase(mqd);
    q->opens--;
    release(q);
    return 0;
}

int bridgeMqUnlink(const char *name)
{
    Locked held;
    auto it = byName.find(name ? name : "");
    if (it == byName.end())
        return fail(L_ENOENT);
    Queue *q = it->second;
    byName.erase(it);
    q->unlinked = true;
    release(q);
    return 0;
}

int bridgeMqGetattr(int mqd, LinuxMqAttr *attr)
{
    Locked held;
    Descriptor *d = find(mqd);
    if (!d)
        return fail(L_EBADF);
    if (!attr)
        return fail(L_EINVAL);
    memset(attr, 0, sizeof(*attr));
    attr->mq_flags = d->nonblock ? L_O_NONBLOCK : 0;
    attr->mq_maxmsg = d->queue->maxmsg;
    attr->mq_msgsize = d->queue->msgsize;
    attr->mq_curmsgs = (int32_t)d->queue->messages.size();
    return 0;
}

int bridgeMqSend(int mqd, const char *data, size_t length, unsigned priority)
{
    LinuxSigevent fire = {};
    {
        Locked held;
        Descriptor *d = find(mqd);
        if (!d)
            return fail(L_EBADF);
        Queue *q = d->queue;
        if ((int32_t)length > q->msgsize)
            return fail(L_EMSGSIZE);
        while ((int32_t)q->messages.size() >= q->maxmsg)
        {
            if (d->nonblock)
                return fail(L_EAGAIN);
            SleepConditionVariableCS(&q->changed, &lock, INFINITE);
            if (!(d = find(mqd)))
                return fail(L_EBADF);
        }
        bool wasEmpty = q->messages.empty();
        auto at = q->messages.begin();
        while (at != q->messages.end() && at->priority >= priority)
            ++at;
        q->messages.insert(at, Message{priority, std::vector<char>(data, data + length)});
        WakeAllConditionVariable(&q->changed);
        if (wasEmpty && q->notifying)
        {
            fire = q->notification;
            q->notifying = false; // one shot
        }
    }
    notify(fire);
    return 0;
}

long bridgeMqReceive(int mqd, char *data, size_t length, unsigned *priority)
{
    Locked held;
    Descriptor *d = find(mqd);
    if (!d)
        return fail(L_EBADF);
    Queue *q = d->queue;
    if ((int32_t)length < q->msgsize)
        return fail(L_EMSGSIZE);
    while (q->messages.empty())
    {
        if (d->nonblock)
            return fail(L_EAGAIN);
        SleepConditionVariableCS(&q->changed, &lock, INFINITE);
        if (!(d = find(mqd)))
            return fail(L_EBADF);
    }
    Message m = std::move(q->messages.front());
    q->messages.erase(q->messages.begin());
    WakeAllConditionVariable(&q->changed);
    memcpy(data, m.data.data(), m.data.size());
    if (priority)
        *priority = m.priority;
    return (long)m.data.size();
}

int bridgeMqNotify(int mqd, const LinuxSigevent *event)
{
    Locked held;
    Descriptor *d = find(mqd);
    if (!d)
        return fail(L_EBADF);
    Queue *q = d->queue;
    if (!event)
    {
        q->notifying = false;
        return 0;
    }
    if (q->notifying)
        return fail(L_EBUSY);
    if (event->sigev_notify == L_SIGEV_SIGNAL)
        log_warn("mq_notify: signal notification not supported, ignored");
    q->notification = *event;
    q->notifying = event->sigev_notify == L_SIGEV_THREAD;
    return 0;
}
} // namespace

namespace MqBridge
{
void initBridges()
{
    InitializeCriticalSection(&lock);
    MAP("mq_open", bridgeMqOpen);
    MAP("mq_close", bridgeMqClose);
    MAP("mq_unlink", bridgeMqUnlink);
    MAP("mq_getattr", bridgeMqGetattr);
    MAP("mq_send", bridgeMqSend);
    MAP("mq_receive", bridgeMqReceive);
    MAP("mq_notify", bridgeMqNotify);
}
} // namespace MqBridge
