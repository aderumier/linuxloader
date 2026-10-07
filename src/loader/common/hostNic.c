// See hostNic.h.

#include "hostNic.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <windows.h>
#else
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include "../config/config.h"
#include "../log/log.h"

#ifdef _WIN32
int hostNicAddress(unsigned char address[4], unsigned char mask[4], unsigned char mac[6])
{
    const char *nic = getConfig()->nicName;
    IP_ADAPTER_ADDRESSES *list;
    ULONG size = 32768;
    int found = 0;

    if (!nic[0])
        return 0;
    list = (IP_ADAPTER_ADDRESSES *)malloc(size);
    if (list && GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, NULL,
                                     list, &size) == ERROR_BUFFER_OVERFLOW)
    {
        free(list);
        list = (IP_ADAPTER_ADDRESSES *)malloc(size);
        if (list && GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                         NULL, list, &size) != ERROR_SUCCESS)
        {
            free(list);
            list = NULL;
        }
    }
    for (IP_ADAPTER_ADDRESSES *a = list; a && !found; a = a->Next)
    {
        char friendly[256] = "", description[256] = "";
        WideCharToMultiByte(CP_UTF8, 0, a->FriendlyName, -1, friendly, sizeof(friendly), NULL, NULL);
        WideCharToMultiByte(CP_UTF8, 0, a->Description, -1, description, sizeof(description), NULL, NULL);
        if (_stricmp(friendly, nic) && _stricmp(description, nic) && _stricmp(a->AdapterName, nic))
            continue;
        for (IP_ADAPTER_UNICAST_ADDRESS *u = a->FirstUnicastAddress; u; u = u->Next)
        {
            struct sockaddr_in *in = (struct sockaddr_in *)u->Address.lpSockaddr;
            if (!in || in->sin_family != AF_INET)
                continue;
            unsigned bits = u->OnLinkPrefixLength > 32 ? 32 : u->OnLinkPrefixLength;
            unsigned long m = bits ? htonl(0xffffffffu << (32 - bits)) : 0;
            memcpy(address, &in->sin_addr, 4);
            memcpy(mask, &m, 4);
            memset(mac, 0, 6);
            memcpy(mac, a->PhysicalAddress, a->PhysicalAddressLength < 6 ? a->PhysicalAddressLength : 6);
            found = 1;
            break;
        }
    }
    free(list);
    if (!found)
        log_warn("NIC_NAME %s: no such adapter with an IPv4 address", nic);
    return found;
}
#else
int hostNicAddress(unsigned char address[4], unsigned char mask[4], unsigned char mac[6])
{
    const char *nic = getConfig()->nicName;
    struct ifaddrs *list;
    int found = 0;

    if (!nic[0] || getifaddrs(&list) != 0)
        return 0;
    for (struct ifaddrs *i = list; i; i = i->ifa_next)
    {
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || !i->ifa_netmask || strcmp(i->ifa_name, nic))
            continue;
        memcpy(address, &((struct sockaddr_in *)i->ifa_addr)->sin_addr, 4);
        memcpy(mask, &((struct sockaddr_in *)i->ifa_netmask)->sin_addr, 4);
        memset(mac, 0, 6);
        int s = socket(AF_INET, SOCK_DGRAM, 0);
        if (s >= 0)
        {
            struct ifreq ifr = {0};
            snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", nic);
            if (ioctl(s, SIOCGIFHWADDR, &ifr) == 0)
                memcpy(mac, ifr.ifr_hwaddr.sa_data, 6);
            close(s);
        }
        found = 1;
        break;
    }
    freeifaddrs(list);
    if (!found)
        log_warn("NIC_NAME %s: no such interface with an IPv4 address", nic);
    return found;
}
#endif

// One command of a list (up to ; & | or the end): its words, up to a
// redirection.
static int segmentChanges(const char *s, size_t n)
{
    char words[8][32];
    int count = 0;
    size_t i = 0;

    while (i < n && count < 8)
    {
        while (i < n && (s[i] == ' ' || s[i] == '\t'))
            i++;
        if (i >= n || s[i] == '>' || s[i] == '<' || (s[i] == '2' && i + 1 < n && s[i + 1] == '>'))
            break;
        size_t start = i;
        while (i < n && s[i] != ' ' && s[i] != '\t')
            i++;
        size_t len = i - start < sizeof(words[0]) - 1 ? i - start : sizeof(words[0]) - 1;
        memcpy(words[count], s + start, len);
        words[count++][len] = 0;
    }
    int first = 0;
    if (count && !strcmp(words[0], "sudo"))
        first = 1;
    if (first >= count)
        return 0;
    const char *name = strrchr(words[first], '/') ? strrchr(words[first], '/') + 1 : words[first];
    if (!strcmp(name, "ifup") || !strcmp(name, "ifdown") || !strcmp(name, "dhclient") || !strcmp(name, "udhcpc") ||
        !strcmp(name, "dhcpcd"))
        return 1;
    if (!strcmp(name, "ifconfig"))
    {
        // (ifconfig, ifconfig -a, ifconfig eth0: a report)
        int plain = 0;
        for (int w = first + 1; w < count; w++)
            if (words[w][0] != '-')
                plain++;
        return plain > 1;
    }
    if (!strcmp(name, "route") || !strcmp(name, "ip") || !strcmp(name, "ethtool"))
        for (int w = first + 1; w < count; w++)
            if (!strcmp(words[w], "add") || !strcmp(words[w], "del") || !strcmp(words[w], "delete") ||
                !strcmp(words[w], "set") || !strcmp(words[w], "flush") || !strcmp(words[w], "change") ||
                !strcmp(words[w], "replace") || !strcmp(words[w], "-s"))
                return 1;
    return 0;
}

int hostNicChangingCommand(const char *command)
{
    if (!command)
        return 0;
    for (const char *s = command; *s;)
    {
        size_t n = strcspn(s, ";&|\n");
        if (segmentChanges(s, n))
        {
            log_info("Network: not run (the host's adapters are left alone): %s", command);
            return 1;
        }
        s += n;
        while (*s == ';' || *s == '&' || *s == '|' || *s == '\n')
            s++;
    }
    return 0;
}
