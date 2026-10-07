#if defined(_WIN32) || defined(__MINGW32__)
// #include <mutex>
#include "networkBridge.hpp"
#include "symbolResolver.hpp"
#include "../log/log.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <mutex>
#include <cerrno>

static std::mutex g_net_mutex;

#define MAP(name, func) SymbolResolver::GetInstance().RegisterVTable(name, reinterpret_cast<void *>(func))

// Helper to map WSA errors to POSIX errno

// Some POSIX error codes might not be defined in MinGW's <cerrno>
#ifndef ENOTSOCK
#define ENOTSOCK EINVAL
#endif
#ifndef EDESTADDRREQ
#define EDESTADDRREQ EINVAL
#endif
#ifndef EMSGSIZE
#define EMSGSIZE EINVAL
#endif
#ifndef EPROTOTYPE
#define EPROTOTYPE EINVAL
#endif
#ifndef ENOPROTOOPT
#define ENOPROTOOPT EINVAL
#endif
#ifndef EPROTONOSUPPORT
#define EPROTONOSUPPORT EINVAL
#endif
#ifndef ESOCKTNOSUPPORT
#define ESOCKTNOSUPPORT EINVAL
#endif
#ifndef EOPNOTSUPP
#define EOPNOTSUPP EINVAL
#endif
#ifndef EPFNOSUPPORT
#define EPFNOSUPPORT EINVAL
#endif
#ifndef EAFNOSUPPORT
#define EAFNOSUPPORT EINVAL
#endif
#ifndef EADDRINUSE
#define EADDRINUSE EINVAL
#endif
#ifndef EADDRNOTAVAIL
#define EADDRNOTAVAIL EINVAL
#endif
#ifndef ENETDOWN
#define ENETDOWN EINVAL
#endif
#ifndef ENETUNREACH
#define ENETUNREACH EINVAL
#endif
#ifndef ENETRESET
#define ENETRESET EINVAL
#endif
#ifndef ECONNABORTED
#define ECONNABORTED EINVAL
#endif
#ifndef ECONNRESET
#define ECONNRESET EINVAL
#endif
#ifndef ENOBUFS
#define ENOBUFS EINVAL
#endif
#ifndef EISCONN
#define EISCONN EINVAL
#endif
#ifndef ENOTCONN
#define ENOTCONN EINVAL
#endif
#ifndef ESHUTDOWN
#define ESHUTDOWN EINVAL
#endif
#ifndef ETOOMANYREFS
#define ETOOMANYREFS EINVAL
#endif
#ifndef ETIMEDOUT
#define ETIMEDOUT EINVAL
#endif
#ifndef ECONNREFUSED
#define ECONNREFUSED EINVAL
#endif
#ifndef EHOSTDOWN
#define EHOSTDOWN EINVAL
#endif
#ifndef EHOSTUNREACH
#define EHOSTUNREACH EINVAL
#endif
#ifndef EPROCLIM
#define EPROCLIM EINVAL
#endif
#ifndef EUSERS
#define EUSERS EINVAL
#endif
#ifndef EDQUOT
#define EDQUOT EINVAL
#endif
#ifndef ESTALE
#define ESTALE EINVAL
#endif
#ifndef EREMOTE
#define EREMOTE EINVAL
#endif

// Winsock's error as the game's errno: glibc's i386 numbers (the game reads
// errno as a Linux program; MinGW's differ from 35 up: its EINPROGRESS is
// 112, Linux's EHOSTDOWN).
static int mapWSAErrorToErrno(int wsaError)
{
    switch (wsaError)
    {
        case WSAEINTR:
            return 4;
        case WSAEBADF:
            return 9;
        case WSAEACCES:
            return 13;
        case WSAEFAULT:
            return 14;
        case WSAEINVAL:
            return 22;
        case WSAEMFILE:
            return 24;
        case WSAEWOULDBLOCK:
            return 11;
        case WSAEINPROGRESS:
            return 115;
        case WSAEALREADY:
            return 114;
        case WSAENOTSOCK:
            return 88;
        case WSAEDESTADDRREQ:
            return 89;
        case WSAEMSGSIZE:
            return 90;
        case WSAEPROTOTYPE:
            return 91;
        case WSAENOPROTOOPT:
            return 92;
        case WSAEPROTONOSUPPORT:
            return 93;
        case WSAESOCKTNOSUPPORT:
            return 94;
        case WSAEOPNOTSUPP:
            return 95;
        case WSAEPFNOSUPPORT:
            return 96;
        case WSAEAFNOSUPPORT:
            return 97;
        case WSAEADDRINUSE:
            return 98;
        case WSAEADDRNOTAVAIL:
            return 99;
        case WSAENETDOWN:
            return 100;
        case WSAENETUNREACH:
            return 101;
        case WSAENETRESET:
            return 102;
        case WSAECONNABORTED:
            return 103;
        case WSAECONNRESET:
            return 104;
        case WSAENOBUFS:
            return 105;
        case WSAEISCONN:
            return 106;
        case WSAENOTCONN:
            return 107;
        case WSAESHUTDOWN:
            return 108;
        case WSAETOOMANYREFS:
            return 109;
        case WSAETIMEDOUT:
            return 110;
        case WSAECONNREFUSED:
            return 111;
        case WSAELOOP:
            return 40;
        case WSAENAMETOOLONG:
            return 36;
        case WSAEHOSTDOWN:
            return 112;
        case WSAEHOSTUNREACH:
            return 113;
        case WSAENOTEMPTY:
            return 39;
        case WSAEPROCLIM:
            return 11;
        case WSAEUSERS:
            return 87;
        case WSAEDQUOT:
            return 122;
        case WSAESTALE:
            return 116;
        case WSAEREMOTE:
            return 66;
        default:
            return 22; // EINVAL
    }
}

struct LinuxMsghdr;
extern "C" long bridgeRecvmsg(int fd, LinuxMsghdr *msg, int flags);
extern "C" long bridgeSendmsg(int fd, const LinuxMsghdr *msg, int flags);
extern "C" int bridgeIsSocket(int fd);
extern "C" void linuxEpollRearm(int fd, unsigned bits); // (EPOLLIN 1, EPOLLOUT 4)

namespace NetworkBridge
{
    void initBridges()
    {
        log_info("Initializing Network Bridges...");

        MAP("socket", bridgeSocket);
        MAP("connect", bridgeConnect);
        MAP("bind", bridgeBind);
        MAP("listen", bridgeListen);
        MAP("accept", bridgeAccept);
        MAP("send", bridgeSend);
        MAP("recv", bridgeRecv);
        MAP("sendto", bridgeSendto);
        MAP("recvfrom", bridgeRecvfrom);
        MAP("recvmsg", bridgeRecvmsg);
        MAP("sendmsg", bridgeSendmsg);
        // (Winsock's is stdcall: it would pop the cdecl caller's arguments.)
        MAP("shutdown", bridgeShutdown);
        MAP("setsockopt", bridgeSetsockopt);
        MAP("getsockopt", bridgeGetsockopt);
        MAP("getpeername", bridgeGetpeername);
        MAP("getsockname", bridgeGetsockname);
        MAP("inet_pton", bridgeInet_pton);
        MAP("inet_aton", bridgeInet_aton);
        MAP("inet_addr", bridgeInet_addr);
        MAP("inet_ntoa", bridgeInet_ntoa);
        MAP("ntohs", bridgeNtohs);
        MAP("htons", bridgeHtons);
        MAP("htonl", bridgeHtonl);
        MAP("ntohl", bridgeNtohl);
        MAP("gethostbyname_r", bridgeGethostbyname_r);
        MAP("gethostbyaddr_r", bridgeGethostbyaddr_r);
        MAP("gethostbyaddr", bridgeGethostbyaddr);
        MAP("gethostbyname", bridgeGethostbyname);
        MAP("gethostname", bridgeGethostname);
        MAP("getservbyname", bridgeGetservbyname);
        MAP("getprotobyname", bridgeGetprotobyname);
    }

    unsigned long bridgeInet_addr(const char *cp)
    {
        // cp = "127.0.0.1";
        return inet_addr(cp);
    }

    int bridgeInet_aton(const char *cp, struct in_addr *inp)
    {
        unsigned long addr = bridgeInet_addr(cp);
        if (addr == INADDR_NONE && strcmp(cp, "255.255.255.255") != 0)
            return 0;
        if (inp)
            inp->s_addr = addr;
        return 1;
    }

    int bridgeInet_pton(int af, const char *src, void *dst)
    {
        return InetPtonA(af, src, dst);
    }

    char *bridgeInet_ntoa(struct in_addr in)
    {
        return inet_ntoa(in);
    }
    uint16_t bridgeNtohs(uint16_t netshort)
    {
        return ntohs(netshort);
    }
    uint16_t bridgeHtons(uint16_t hostshort)
    {
        return htons(hostshort);
    }
    uint32_t bridgeNtohl(uint32_t netlong)
    {
        return ntohl(netlong);
    }
    uint32_t bridgeHtonl(uint32_t hostlong)
    {
        return htonl(hostlong);
    }
}; // namespace NetworkBridge

// shutdown(): the Linux SHUT_RD/WR/RDWR are Winsock's SD_* values.
// The game's sockets, by handle (multiples of 4): its read, write, close
// and poll on one are Winsock's (redirections/filesystemShared.c,
// libcBridge.cpp); the C runtime's take only its own descriptors. OpenSSL's
// socket BIO reads and writes its connections so.
static const unsigned socketHandleLimit = 1u << 22;
static volatile LONG socketBits[socketHandleLimit / 4 / 32];

static void socketMark(SOCKET s, int on)
{
    unsigned i = (unsigned)s / 4;
    if ((unsigned)s >= socketHandleLimit)
        return;
    if (on)
        InterlockedOr(&socketBits[i / 32], (LONG)(1u << (i % 32)));
    else
        InterlockedAnd(&socketBits[i / 32], (LONG) ~(1u << (i % 32)));
}

// A socket the loader's own code made (the Namco ES1 server's), handed to
// the game's code (its OpenSSL reads and writes it): one of the game's.
extern "C" void bridgeSocketAdopt(int fd, int on)
{
    if (fd > 2)
        socketMark((SOCKET)(unsigned)fd, on);
}

// The game's sockets are small descriptors, as on Linux: a socket handle is
// a multiple of 4, often past 1024, and select()'s fd_set holds 1024 bits
// (Tank! Tank! Tank! set bit 2516 of a 1024-bit set on its stack and never
// saw its link socket readable). Below 1024 and never a multiple of 4, from
// the top down, they meet neither the C runtime's descriptors nor the
// socket handles the loader's own code hands the game (bridgeSocketAdopt).
static const int socketFdLimit = 1024;
static volatile LONG socketFds[socketFdLimit];

static int socketFdAllocate(SOCKET s)
{
    for (int fd = socketFdLimit - 1; fd > 512; fd--)
        if ((fd & 3) && InterlockedCompareExchange(&socketFds[fd], (LONG)s, 0) == 0)
            return fd;
    return -1;
}

static bool socketFdIsTable(int fd)
{
    return fd > 512 && fd < socketFdLimit && (fd & 3) && socketFds[fd] != 0;
}

// A game descriptor's socket handle (itself if it is no table entry).
extern "C" SOCKET bridgeSocketHandle(int fd)
{
    return socketFdIsTable(fd) ? (SOCKET)(ULONG)socketFds[fd] : (SOCKET)(unsigned)fd;
}

// A socket handle's game descriptor (the reverse, for select()'s sets).
extern "C" int bridgeSocketFd(SOCKET s)
{
    for (int fd = socketFdLimit - 1; fd > 512; fd--)
        if ((fd & 3) && (SOCKET)(ULONG)socketFds[fd] == s)
            return fd;
    return (int)s;
}

// A new socket, as the game's descriptor.
static int socketFdFor(SOCKET s)
{
    int fd = socketFdAllocate(s);
    if (fd < 0)
    {
        socketMark(s, 1); // (table full: the handle itself)
        return (int)s;
    }
    return fd;
}

extern "C" int bridgeIsSocket(int fd)
{
    if (socketFdIsTable(fd))
        return 1;
    unsigned i = (unsigned)fd / 4;
    return fd > 2 && (unsigned)fd < socketHandleLimit && (fd & 3) == 0 &&
           (socketBits[i / 32] & (LONG)(1u << (i % 32))) != 0;
}

// fcntl's F_GETFL / F_SETFL on a socket: O_NONBLOCK as Winsock's FIONBIO
// (which it cannot be asked for: kept here). IQ Paradise reads its touch
// screen's port (a socket pair, igsA27.c) non-blocking.
static volatile LONG socketNonBlocking[4096 / 32];

extern "C" long long bridgeAlarmLeftMs(void); // (rtBridge.cpp)

extern "C" int bridgeSocketFcntl(int fd, int cmd, long arg)
{
    const int linuxGetFl = 3, linuxSetFl = 4, linuxNonBlock = 04000, linuxReadWrite = 2;
    unsigned i = (unsigned)fd % 4096;
    if (cmd == linuxGetFl)
        return linuxReadWrite | ((socketNonBlocking[i / 32] >> (i % 32) & 1) ? linuxNonBlock : 0);
    if (cmd == linuxSetFl)
    {
        u_long on = (arg & linuxNonBlock) != 0;
        if (ioctlsocket(bridgeSocketHandle(fd), FIONBIO, &on) != 0)
        {
            errno = mapWSAErrorToErrno(WSAGetLastError());
            return -1;
        }
        if (on)
            InterlockedOr(&socketNonBlocking[i / 32], (LONG)(1u << (i % 32)));
        else
            InterlockedAnd(&socketNonBlocking[i / 32], (LONG) ~(1u << (i % 32)));
        return 0;
    }
    return 0;
}

extern "C" long bridgeSocketRead(int fd, void *buffer, size_t count)
{
    linuxEpollRearm(fd, 1);
    int n = recv(bridgeSocketHandle(fd), (char *)buffer, (int)count, 0);
    if (n == SOCKET_ERROR)
    {
        errno = mapWSAErrorToErrno(WSAGetLastError());
        return -1;
    }
    return n;
}

extern "C" long bridgeSocketWrite(int fd, const void *buffer, size_t count)
{
    linuxEpollRearm(fd, 4);
    int n = send(bridgeSocketHandle(fd), (const char *)buffer, (int)count, 0);
    if (n == SOCKET_ERROR)
    {
        errno = mapWSAErrorToErrno(WSAGetLastError());
        return -1;
    }
    return n;
}

extern "C" void linuxEpollForget(int fd);

extern "C" int bridgeSocketClose(int fd)
{
    SOCKET handle = bridgeSocketHandle(fd);
    if (socketFdIsTable(fd))
        InterlockedExchange(&socketFds[fd], 0);
    socketMark(handle, 0);
    linuxEpollForget(fd);
    if (closesocket(handle) == SOCKET_ERROR)
    {
        errno = mapWSAErrorToErrno(WSAGetLastError());
        return -1;
    }
    return 0;
}

extern "C" int bridgeShutdown(SOCKET s, int how)
{
    const int gameFd = (int)s;
    s = bridgeSocketHandle(gameFd);
    (void)gameFd;
    return shutdown(s, how) == 0 ? 0 : -1;
}

extern "C" SOCKET bridgeSocket(int af, int type, int protocol)
{
    log_info(">>> socket called: af=%d, type=%d, protocol=%d", af, type, protocol);
    // Linux's type flags, which Winsock refuses (Big Buck HD Wild's
    // NetworkInit failed on SOCK_DGRAM | SOCK_NONBLOCK).
    const int linuxSockNonblock = 0x800, linuxSockCloexec = 0x80000;
    int nonblock = type & linuxSockNonblock;
    type &= ~(linuxSockNonblock | linuxSockCloexec);
    SOCKET s = socket(af, type, protocol);
    if (s == INVALID_SOCKET)
    {
        errno = mapWSAErrorToErrno(WSAGetLastError());
        return (SOCKET)-1;
    }
    if (nonblock)
    {
        u_long on = 1;
        ioctlsocket(s, FIONBIO, &on);
    }
    // A datagram to a port nobody listens on makes Windows fail the
    // socket's next receives with WSAECONNRESET (the ICMP "port
    // unreachable"); Linux ignores it. Tank! Tank! Tank! drains its UDP
    // socket until EAGAIN and spun forever on that error.
    if (type == SOCK_DGRAM)
    {
        BOOL report = FALSE;
        DWORD returned = 0;
        WSAIoctl(s, _WSAIOW(IOC_VENDOR, 12) /* SIO_UDP_CONNRESET */, &report, sizeof(report), NULL, 0, &returned,
                 NULL, NULL);
    }
    int fd = socketFdFor(s);
    log_info(">>> socket EXIT: returning %d (handle %lld)", fd, (long long)s);
    return (SOCKET)(unsigned)fd;
}

extern "C" int bridgeConnect(SOCKET s, const struct sockaddr *name, int namelen)
{
    const int gameFd = (int)s;
    s = bridgeSocketHandle(gameFd);
    (void)gameFd;
    log_info(">>> connect called: socket=%lld", (long long)s);
    // A blocking connect under an ITIMER_REAL alarm (Puck Off's link to its
    // peers times out that way): on Linux the alarm's SIGALRM interrupts it
    // (EINTR); Windows sends none, and a peer that is not there kept the game
    // waiting. The connection is made without blocking, given until then.
    unsigned slot = (unsigned)gameFd % 4096;
    long long alarmMs = (socketNonBlocking[slot / 32] >> (slot % 32) & 1) ? -1 : bridgeAlarmLeftMs();
    if (alarmMs >= 0)
    {
        u_long on = 1, off = 0;
        ioctlsocket(s, FIONBIO, &on);
        int ret = connect(s, name, namelen);
        int error = ret == SOCKET_ERROR ? WSAGetLastError() : 0;
        if (ret == SOCKET_ERROR && error == WSAEWOULDBLOCK)
        {
            fd_set writable, failed;
            FD_ZERO(&writable);
            FD_ZERO(&failed);
            FD_SET(s, &writable);
            FD_SET(s, &failed);
            struct timeval tv = {(long)(alarmMs / 1000), (long)(alarmMs % 1000) * 1000};
            int ready = select(0, NULL, &writable, &failed, &tv);
            if (ready > 0 && FD_ISSET(s, &writable))
                ret = 0;
            else if (ready > 0)
            {
                int soError = 0, len = sizeof(soError);
                getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&soError, &len);
                error = soError ? soError : WSAECONNREFUSED;
            }
            else
                error = WSAEINTR; // the alarm's time
        }
        ioctlsocket(s, FIONBIO, &off);
        if (ret == SOCKET_ERROR)
            errno = error == WSAEINTR ? 4 /* EINTR */ : mapWSAErrorToErrno(error);
        log_info(">>> connect EXIT (alarm %lld ms): returning %d (WSAError=%d)", alarmMs, ret, ret < 0 ? error : 0);
        return ret;
    }
    int ret = connect(s, name, namelen);
    if (ret == SOCKET_ERROR)
    {
        int error = WSAGetLastError();
        // (a non-blocking socket's connection under way: Linux says EINPROGRESS)
        errno = error == WSAEWOULDBLOCK ? 115 : mapWSAErrorToErrno(error);
    }
    log_info(">>> connect EXIT: returning %d (WSAError=%d)", ret, ret < 0 ? WSAGetLastError() : 0);
    return ret;
}

extern "C" int bridgeBind(SOCKET s, const struct sockaddr *name, int namelen)
{
    const int gameFd = (int)s;
    s = bridgeSocketHandle(gameFd);
    (void)gameFd;
    log_info(">>> bind called: socket=%lld", (long long)s);
    // A bind to the broadcast address (Linux: that port's broadcasts, as
    // Tank! Tank! Tank!'s link sockets do), which Windows refuses
    // (WSAEADDRNOTAVAIL): the port on every address, where they arrive too.
    struct sockaddr_in any;
    if (name && name->sa_family == AF_INET && namelen >= (int)sizeof(any) &&
        ((const struct sockaddr_in *)name)->sin_addr.s_addr == INADDR_BROADCAST)
    {
        any = *(const struct sockaddr_in *)name;
        any.sin_addr.s_addr = INADDR_ANY;
        name = (const struct sockaddr *)&any;
    }
    int ret = bind(s, name, namelen);
    int error = ret == SOCKET_ERROR ? WSAGetLastError() : 0;
    if (ret == SOCKET_ERROR)
    {
        errno = mapWSAErrorToErrno(error);
    }
    if (name && name->sa_family == AF_INET)
    {
        const struct sockaddr_in *in = (const struct sockaddr_in *)name;
        log_info(">>> bind EXIT: %d.%d.%d.%d:%d returning %d (WSA error %d)", in->sin_addr.s_addr & 0xff,
                 (in->sin_addr.s_addr >> 8) & 0xff, (in->sin_addr.s_addr >> 16) & 0xff, in->sin_addr.s_addr >> 24,
                 ntohs(in->sin_port), ret, error);
    }
    else
        log_info(">>> bind EXIT: returning %d", ret);
    return ret;
}

extern "C" int bridgeListen(SOCKET s, int backlog)
{
    const int gameFd = (int)s;
    s = bridgeSocketHandle(gameFd);
    (void)gameFd;
    log_info(">>> listen called: socket=%lld, backlog=%d", (long long)s, backlog);
    int ret = listen(s, backlog);
    if (ret == SOCKET_ERROR)
    {
        errno = mapWSAErrorToErrno(WSAGetLastError());
    }
    log_info(">>> listen EXIT: returning %d", ret);
    return ret;
}

extern "C" SOCKET bridgeAccept(SOCKET s, struct sockaddr *addr, int *addrlen)
{
    const int gameFd = (int)s;
    s = bridgeSocketHandle(gameFd);
    (void)gameFd;
    linuxEpollRearm(gameFd, 1);
    log_info(">>> accept ENTRY: socket=%lld (THIS MAY BLOCK!)", (long long)s);
    SOCKET ret = accept(s, addr, addrlen);
    if (ret == INVALID_SOCKET)
    {
        errno = mapWSAErrorToErrno(WSAGetLastError());
        return (SOCKET)-1;
    }
    int fd = socketFdFor(ret);
    log_info(">>> accept EXIT: returning %d (handle %lld)", fd, (long long)ret);
    return (SOCKET)(unsigned)fd;
}

extern "C" int bridgeRecv(SOCKET s, char *buf, int len, int flags)
{
    const int gameFd = (int)s;
    s = bridgeSocketHandle(gameFd);
    (void)gameFd;
    linuxEpollRearm(gameFd, 1);
    log_info(">>> recv ENTRY: socket=%lld, len=%d (THIS MAY BLOCK!)", (long long)s, len);

    if (flags & 0x40)
    {
        flags &= ~0x40;
    }

    int ret = recv(s, buf, len, flags);
    if (ret == SOCKET_ERROR)
    {
        errno = mapWSAErrorToErrno(WSAGetLastError());
    }
    log_info(">>> recv EXIT: returning %d", ret);
    return ret;
}

extern "C" int bridgeSend(SOCKET s, const char *buf, int len, int flags)
{
    const int gameFd = (int)s;
    s = bridgeSocketHandle(gameFd);
    (void)gameFd;
    linuxEpollRearm(gameFd, 4);
    log_info(">>> send called: socket=%lld, len=%d", (long long)s, len);

    flags &= ~(0x4000 | 0x40);

    int ret = send(s, buf, len, flags);
    if (ret == SOCKET_ERROR)
    {
        errno = mapWSAErrorToErrno(WSAGetLastError());
    }
    log_info(">>> send EXIT: returning %d", ret);
    return ret;
}

extern "C" int bridgeRecvfrom(SOCKET s, char *buf, int len, int flags, struct sockaddr *from, int *fromlen)
{
    const int gameFd = (int)s;
    s = bridgeSocketHandle(gameFd);
    (void)gameFd;
    linuxEpollRearm(gameFd, 1);
    log_info(">>> recvfrom ENTRY: socket=%lld, len=%d (THIS MAY BLOCK!)", (long long)s, len);
    if (flags & 0x40)
        flags &= ~0x40;
    int ret = recvfrom(s, buf, len, flags, from, fromlen);
    int error = ret == SOCKET_ERROR ? WSAGetLastError() : 0;
    if (ret == SOCKET_ERROR)
    {
        errno = mapWSAErrorToErrno(error);
    }
    log_info(">>> recvfrom EXIT: returning %d (WSA error %d)", ret, error);
    return ret;
}

extern "C" int bridgeSendto(SOCKET s, const char *buf, int len, int flags, const struct sockaddr *to, int tolen)
{
    const int gameFd = (int)s;
    s = bridgeSocketHandle(gameFd);
    (void)gameFd;
    linuxEpollRearm(gameFd, 4);
    log_info(">>> sendto called: socket=%lld, len=%d", (long long)s, len);
    flags &= ~(0x4000 | 0x40);
    int ret = sendto(s, buf, len, flags, to, tolen);
    if (ret == SOCKET_ERROR)
    {
        errno = mapWSAErrorToErrno(WSAGetLastError());
    }
    log_info(">>> sendto EXIT: returning %d", ret);
    return ret;
}

// recvmsg and sendmsg (boost::asio's datagram and stream sockets: WMMT5DX+'s
// cabinet LAN, its terminal) in glibc's i386 layout: the iovecs as WSABUFs,
// the address as Winsock's (AF_INET6 10 here, 23 there). A datagram larger
// than the buffers comes back cut (MSG_TRUNC), as on Linux; a "connection
// reset" on a datagram socket (an earlier send's ICMP port unreachable,
// which Linux keeps to connected sockets) is passed over.
struct LinuxIovec
{
    void *base;
    uint32_t length;
};

struct LinuxMsghdr
{
    void *name;
    uint32_t nameLength;
    LinuxIovec *iov;
    uint32_t iovCount;
    void *control;
    uint32_t controlLength;
    int flags;
};

enum
{
    L_MSG_OOB = 0x1,
    L_MSG_PEEK = 0x2,
    L_MSG_TRUNC = 0x20,
    L_AF_INET6 = 10,
    L_ENOTSOCK = 88,
    L_EMSGSIZE = 90,
};

static bool toWsaBufs(const LinuxMsghdr *msg, WSABUF *bufs, DWORD max, DWORD *count, size_t *total)
{
    if (!msg || msg->iovCount > max || (msg->iovCount && !msg->iov))
        return false;
    *total = 0;
    for (DWORD i = 0; i < msg->iovCount; i++)
    {
        bufs[i].buf = (char *)msg->iov[i].base;
        bufs[i].len = msg->iov[i].length;
        *total += msg->iov[i].length;
    }
    *count = msg->iovCount;
    return true;
}

static uint16_t *addressFamily(void *address)
{
    return (uint16_t *)address;
}

extern "C" long bridgeRecvmsg(int fd, LinuxMsghdr *msg, int flags)
{
    linuxEpollRearm(fd, 1);
    WSABUF bufs[64];
    DWORD count = 0, got = 0, wsaFlags = (DWORD)(flags & (L_MSG_OOB | L_MSG_PEEK));
    size_t total = 0;
    if (!bridgeIsSocket(fd))
    {
        errno = L_ENOTSOCK;
        return -1;
    }
    if (!toWsaBufs(msg, bufs, 64, &count, &total))
    {
        errno = L_EMSGSIZE;
        return -1;
    }
    for (;;)
    {
        sockaddr_storage from = {};
        int fromLength = sizeof(from);
        DWORD callFlags = wsaFlags;
        int ret = WSARecvFrom(bridgeSocketHandle(fd), bufs, count, &got, &callFlags,
                              msg->name ? (sockaddr *)&from : NULL, msg->name ? &fromLength : NULL, NULL, NULL);
        int error = ret == SOCKET_ERROR ? WSAGetLastError() : 0;
        if (error == WSAECONNRESET)
        {
            int type = 0, typeLength = sizeof(type);
            if (getsockopt(bridgeSocketHandle(fd), SOL_SOCKET, SO_TYPE, (char *)&type, &typeLength) == 0 &&
                type == SOCK_DGRAM)
                continue;
        }
        msg->flags = 0;
        if (error == WSAEMSGSIZE)
        {
            got = (DWORD)total;
            msg->flags = L_MSG_TRUNC;
        }
        else if (error)
        {
            errno = mapWSAErrorToErrno(error);
            return -1;
        }
        if (msg->name)
        {
            if (from.ss_family == AF_INET6)
                from.ss_family = L_AF_INET6;
            uint32_t n = (uint32_t)fromLength < msg->nameLength ? (uint32_t)fromLength : msg->nameLength;
            memcpy(msg->name, &from, n);
            msg->nameLength = (uint32_t)fromLength;
        }
        msg->controlLength = 0;
        return (long)got;
    }
}

extern "C" long bridgeSendmsg(int fd, const LinuxMsghdr *msg, int flags)
{
    linuxEpollRearm(fd, 4);
    WSABUF bufs[64];
    DWORD count = 0, sent = 0;
    size_t total = 0;
    (void)flags; // (MSG_NOSIGNAL, MSG_DONTWAIT: Winsock's sockets have neither)
    if (!bridgeIsSocket(fd))
    {
        errno = L_ENOTSOCK;
        return -1;
    }
    if (!toWsaBufs(msg, bufs, 64, &count, &total))
    {
        errno = L_EMSGSIZE;
        return -1;
    }
    sockaddr_storage to = {};
    int toLength = 0;
    if (msg->name && msg->nameLength)
    {
        toLength = msg->nameLength < sizeof(to) ? (int)msg->nameLength : (int)sizeof(to);
        memcpy(&to, msg->name, toLength);
        if (*addressFamily(&to) == L_AF_INET6)
            to.ss_family = AF_INET6;
    }
    if (WSASendTo(bridgeSocketHandle(fd), bufs, count, &sent, (DWORD)(flags & L_MSG_OOB),
                  toLength ? (sockaddr *)&to : NULL, toLength, NULL, NULL) == SOCKET_ERROR)
    {
        errno = mapWSAErrorToErrno(WSAGetLastError());
        return -1;
    }
    return (long)sent;
}

// The Linux socket options a game passes (glibc's values), as Winsock's.
// Linux SOL_SOCKET is 1, IPPROTO_IP 0, IPPROTO_TCP 6 (TCP_NODELAY 1 on
// both). Returns 0 for an option Winsock has no counterpart of.
static int linuxSocketOption(int *level, int *optname)
{
    if (*level == 1) // SOL_SOCKET
    {
        *level = SOL_SOCKET;
        switch (*optname)
        {
        case 2: *optname = SO_REUSEADDR; return 1;
        case 3: *optname = SO_TYPE; return 1;
        case 4: *optname = SO_ERROR; return 1;
        case 5: *optname = SO_DONTROUTE; return 1;
        case 6: *optname = SO_BROADCAST; return 1;
        case 7: *optname = SO_SNDBUF; return 1;
        case 8: *optname = SO_RCVBUF; return 1;
        case 9: *optname = SO_KEEPALIVE; return 1;
        case 10: *optname = SO_OOBINLINE; return 1;
        case 13: *optname = SO_LINGER; return 1;
        case 20: *optname = SO_RCVTIMEO; return 1;
        case 21: *optname = SO_SNDTIMEO; return 1;
        default: return 0; // SO_REUSEPORT, SO_PRIORITY, SO_BINDTODEVICE...
        }
    }
    if (*level == IPPROTO_IP)
    {
        switch (*optname)
        {
        case 1: *optname = IP_TOS; return 1;
        case 2: *optname = IP_TTL; return 1;
        case 32: *optname = IP_MULTICAST_IF; return 1;
        case 33: *optname = IP_MULTICAST_TTL; return 1;
        case 34: *optname = IP_MULTICAST_LOOP; return 1;
        case 35: *optname = IP_ADD_MEMBERSHIP; return 1;
        case 36: *optname = IP_DROP_MEMBERSHIP; return 1;
        default: return 0; // IP_MULTICAST_ALL, IP_PKTINFO...
        }
    }
    return 1; // IPPROTO_TCP and the rest as they are
}

extern "C" int bridgeSetsockopt(SOCKET s, int level, int optname, const char *optval, int optlen)
{
    const int gameFd = (int)s;
    s = bridgeSocketHandle(gameFd);
    (void)gameFd;
    log_info(">>> setsockopt called: socket=%lld, level=%d, optname=%d", (long long)s, level, optname);

    if (!linuxSocketOption(&level, &optname))
        return 0;
    // Linux's timeouts are a struct timeval (two 32-bit longs), Winsock's a
    // DWORD of milliseconds; its multicast TTL and loop may be a byte,
    // Winsock wants a DWORD.
    DWORD value;
    if (level == SOL_SOCKET && (optname == SO_RCVTIMEO || optname == SO_SNDTIMEO) && optval && optlen >= 8)
    {
        const int32_t *tv = (const int32_t *)optval;
        value = (DWORD)tv[0] * 1000 + (DWORD)tv[1] / 1000;
        optval = (const char *)&value;
        optlen = sizeof(value);
    }
    else if (level == IPPROTO_IP && (optname == IP_MULTICAST_TTL || optname == IP_MULTICAST_LOOP) && optval &&
             optlen == 1)
    {
        value = (unsigned char)optval[0];
        optval = (const char *)&value;
        optlen = sizeof(value);
    }

    int ret = setsockopt(s, level, optname, optval, optlen);
    if (ret == SOCKET_ERROR)
    {
        errno = mapWSAErrorToErrno(WSAGetLastError());
    }
    log_info(">>> setsockopt EXIT: returning %d", ret);
    return ret;
}

extern "C" int bridgeGetsockopt(SOCKET s, int level, int optname, char *optval, int *optlen)
{
    const int gameFd = (int)s;
    s = bridgeSocketHandle(gameFd);
    (void)gameFd;
    log_info(">>> getsockopt called: socket=%lld, level=%d, optname=%d", (long long)s, level, optname);

    if (!linuxSocketOption(&level, &optname))
    {
        errno = 92; // ENOPROTOOPT (Linux)
        return -1;
    }
    int ret = getsockopt(s, level, optname, optval, optlen);
    if (ret == SOCKET_ERROR)
    {
        errno = mapWSAErrorToErrno(WSAGetLastError());
    }
    // SO_ERROR's value: a Winsock error, the game reads an errno.
    else if (level == SOL_SOCKET && optname == SO_ERROR && optval && optlen && *optlen >= 4 && *(int *)optval)
        *(int *)optval = mapWSAErrorToErrno(*(int *)optval);
    log_info(">>> getsockopt EXIT: returning %d", ret);
    return ret;
}

extern "C" int bridgeGetpeername(SOCKET s, struct sockaddr *addr, int *addrlen)
{
    const int gameFd = (int)s;
    s = bridgeSocketHandle(gameFd);
    (void)gameFd;
    if (getpeername(s, addr, addrlen) == SOCKET_ERROR)
    {
        errno = mapWSAErrorToErrno(WSAGetLastError());
        return -1;
    }
    return 0;
}

// (boost::asio's local_endpoint(): WMMT5DX+'s UDP sockets.)
extern "C" int bridgeGetsockname(SOCKET s, struct sockaddr *addr, int *addrlen)
{
    const int gameFd = (int)s;
    s = bridgeSocketHandle(gameFd);
    (void)gameFd;
    if (getsockname(s, addr, addrlen) == SOCKET_ERROR)
    {
        errno = mapWSAErrorToErrno(WSAGetLastError());
        return -1;
    }
    return 0;
}

// glibc's i386 struct hostent and struct servent: int fields where Winsock's
// have shorts.
struct LinuxHostent
{
    char *h_name;
    char **h_aliases;
    int h_addrtype;
    int h_length;
    char **h_addr_list;
};

struct LinuxServent
{
    char *s_name;
    char **s_aliases;
    int s_port;
    char *s_proto;
};

// he into out, its name and addresses copied into buf (the _r calls).
static int packHostent(const struct hostent *he, LinuxHostent *out, char *buf, size_t buflen)
{
    size_t count = 0;
    while (he->h_addr_list && he->h_addr_list[count])
        count++;
    size_t nameLen = he->h_name ? strlen(he->h_name) + 1 : 1;
    size_t need = (count + 2) * sizeof(char *) + count * (size_t)he->h_length + nameLen;
    if (!out || !buf || buflen < need)
        return ERANGE;

    char **addrs = (char **)buf;
    char **aliases = addrs + count + 1;
    char *data = (char *)(aliases + 1);
    for (size_t i = 0; i < count; i++, data += he->h_length)
    {
        memcpy(data, he->h_addr_list[i], he->h_length);
        addrs[i] = data;
    }
    addrs[count] = nullptr;
    aliases[0] = nullptr;
    memcpy(data, he->h_name ? he->h_name : "", nameLen);

    out->h_name = data;
    out->h_aliases = aliases;
    out->h_addrtype = he->h_addrtype;
    out->h_length = he->h_length;
    out->h_addr_list = addrs;
    return 0;
}

// The _r calls: 0 and *result set, or an error number and *result NULL.
static int hostentResult(const struct hostent *he, void *ret, char *buf, size_t buflen, void **result, int *h_errnop)
{
    if (result)
        *result = nullptr;
    if (!he)
    {
        if (h_errnop)
            *h_errnop = 1; // HOST_NOT_FOUND
        return ENOENT;
    }
    int error = packHostent(he, (LinuxHostent *)ret, buf, buflen);
    if (error)
        return error;
    if (result)
        *result = ret;
    return 0;
}

// The plain calls: a static copy, as glibc's (Winsock's own arrays stay valid
// until this thread's next lookup).
static LinuxHostent *hostentStatic(const struct hostent *he)
{
    static LinuxHostent out;
    if (!he)
        return nullptr;
    out.h_name = he->h_name;
    out.h_aliases = he->h_aliases;
    out.h_addrtype = he->h_addrtype;
    out.h_length = he->h_length;
    out.h_addr_list = he->h_addr_list;
    return &out;
}

int NetworkBridge::bridgeGethostbyname_r(const char *name, void *ret, char *buf, size_t buflen, void **result, int *h_errnop)
{
    std::lock_guard<std::mutex> lock(g_net_mutex);
    return hostentResult(gethostbyname(name), ret, buf, buflen, result, h_errnop);
}

int NetworkBridge::bridgeGethostbyaddr_r(const void *addr, int len, int type, void *ret, char *buf, size_t buflen, void **result,
                                         int *h_errnop)
{
    std::lock_guard<std::mutex> lock(g_net_mutex);
    return hostentResult(gethostbyaddr((const char *)addr, len, type), ret, buf, buflen, result, h_errnop);
}

void *NetworkBridge::bridgeGethostbyname(const char *name)
{
    std::lock_guard<std::mutex> lock(g_net_mutex);
    return hostentStatic(gethostbyname(name));
}

void *NetworkBridge::bridgeGethostbyaddr(const void *addr, int len, int type)
{
    std::lock_guard<std::mutex> lock(g_net_mutex);
    return hostentStatic(gethostbyaddr((const char *)addr, len, type));
}

void *NetworkBridge::bridgeGetservbyname(const char *name, const char *proto)
{
    std::lock_guard<std::mutex> lock(g_net_mutex);
    static LinuxServent out;
    struct servent *se = getservbyname(name, proto);
    if (!se)
        return nullptr;
    out.s_name = se->s_name;
    out.s_aliases = se->s_aliases;
    out.s_port = se->s_port;
    out.s_proto = se->s_proto;
    return &out;
}

// glibc's struct protoent (Winsock's has a short p_proto): IQnet's network
// check asks for "tcp"/"udp".
struct LinuxProtoent
{
    char *p_name;
    char **p_aliases;
    int p_proto;
};

void *NetworkBridge::bridgeGetprotobyname(const char *name)
{
    std::lock_guard<std::mutex> lock(g_net_mutex);
    static LinuxProtoent out;
    static char *noAliases[1];
    static char nameCopy[32];
    int proto = -1;
    if (!name)
        return nullptr;
    // Winsock's protocol database may be absent (Wine without /etc/protocols)
    struct protoent *pe = getprotobyname(name);
    if (pe)
        proto = pe->p_proto;
    else if (!strcmp(name, "ip"))
        proto = 0;
    else if (!strcmp(name, "icmp"))
        proto = 1;
    else if (!strcmp(name, "tcp"))
        proto = 6;
    else if (!strcmp(name, "udp"))
        proto = 17;
    if (proto < 0)
        return nullptr;
    snprintf(nameCopy, sizeof(nameCopy), "%s", name);
    out.p_name = nameCopy;
    out.p_aliases = noAliases;
    out.p_proto = proto;
    return &out;
}

extern "C" int bridgeGethostname(char *name, size_t namelen)
{
    // fallback to localhost if gethostname fails
    if (name == nullptr || namelen == 0)
    {
        return -1;
    }
    strncpy(name, "localhost", namelen - 1);
    name[namelen - 1] = '\0';
    return 0;
}

#endif
// The host's address and netmask on the network broadcasts go out to (the
// address its own broadcasts come back from), as a Linux game's eth0: the
// Namco ES1 games without an eth0 of their own tell their own link packets
// from another cabinet's by it (Tank! Tank! Tank!: SEAT ID DUPLICATED).
// 0, or -1 without a network.
extern "C" int bridgeHostAddress(unsigned char address[4], unsigned char netmask[4])
{
    SOCKET s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s == INVALID_SOCKET)
        return -1;
    BOOL on = TRUE;
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, (const char *)&on, sizeof(on));
    sockaddr_in to = {}, self = {};
    to.sin_family = AF_INET;
    to.sin_port = htons(9);
    to.sin_addr.s_addr = INADDR_BROADCAST;
    int length = sizeof(self);
    bool found = connect(s, (sockaddr *)&to, sizeof(to)) == 0 &&
                 getsockname(s, (sockaddr *)&self, &length) == 0 && self.sin_addr.s_addr != INADDR_ANY;
    closesocket(s);
    if (!found)
        return -1;
    memcpy(address, &self.sin_addr, 4);
    // Its netmask: its adapter's prefix (a /24 without one).
    ULONG prefix = 24, size = 16384;
    IP_ADAPTER_ADDRESSES *list = (IP_ADAPTER_ADDRESSES *)malloc(size);
    if (list && GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                     NULL, list, &size) == NO_ERROR)
        for (IP_ADAPTER_ADDRESSES *a = list; a; a = a->Next)
            for (IP_ADAPTER_UNICAST_ADDRESS *u = a->FirstUnicastAddress; u; u = u->Next)
                if (u->Address.lpSockaddr->sa_family == AF_INET &&
                    ((sockaddr_in *)u->Address.lpSockaddr)->sin_addr.s_addr == self.sin_addr.s_addr)
                    prefix = u->OnLinkPrefixLength;
    free(list);
    uint32_t mask = prefix ? htonl(0xffffffffu << (32 - (prefix > 32 ? 32 : prefix))) : 0;
    memcpy(netmask, &mask, 4);
    return 0;
}

// One of this machine's own IPv4 addresses (network byte order).
extern "C" int bridgeIsLocalAddress(uint32_t address)
{
    static uint32_t addresses[32];
    static int count = -1;
    if (count < 0)
    {
        ULONG size = 16384;
        IP_ADAPTER_ADDRESSES *list = (IP_ADAPTER_ADDRESSES *)malloc(size);
        int n = 0;
        if (list && GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                                                      GAA_FLAG_SKIP_DNS_SERVER,
                                         NULL, list, &size) == NO_ERROR)
            for (IP_ADAPTER_ADDRESSES *a = list; a; a = a->Next)
                for (IP_ADAPTER_UNICAST_ADDRESS *u = a->FirstUnicastAddress; u && n < 32; u = u->Next)
                    if (u->Address.lpSockaddr->sa_family == AF_INET)
                        addresses[n++] = ((sockaddr_in *)u->Address.lpSockaddr)->sin_addr.s_addr;
        free(list);
        count = n;
    }
    for (int i = 0; i < count; i++)
        if (addresses[i] == address)
            return 1;
    return 0;
}
