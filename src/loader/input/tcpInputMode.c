// Whether TCP input is on (tcpInput.h): apart from it, for the loader's
// starter program too (its evdev listing).

#include <stdlib.h>
#include <string.h>

#include "tcpInput.h"

int tcpInputEnabled(void)
{
    static int enabled = -1;
    if (enabled < 0)
    {
        const char *port = getenv("TCP_PORT");
        enabled = port && atoi(port) > 0;
    }
    return enabled;
}

int tcpInputBlocksPath(const char *path)
{
    static const char *const devices[] = {"/dev/input/", "/dev/hidraw", "/dev/js", "/dev/usb/hiddev", "/dev/uinput"};
    if (!path || !tcpInputEnabled())
        return 0;
    for (size_t i = 0; i < sizeof(devices) / sizeof(devices[0]); i++)
        if (!strncmp(path, devices[i], strlen(devices[i])))
            return 1;
    return 0;
}
