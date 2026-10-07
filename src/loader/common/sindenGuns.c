// Sinden light guns are found by their mice in the Raw Input device list:
// USB VID 16C0, PID 0F01/0F02 (blue/red) or 0F38/0F39 (black/red, v2).
// The border they need ([Display] BORDER_ENABLED = AUTO) is then drawn
// without setting it.

#include "sindenGuns.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

static int isSinden(const char *name)
{
    static const char *const ids[] = {"VID_16C0&PID_0F01", "VID_16C0&PID_0F02", "VID_16C0&PID_0F38",
                                      "VID_16C0&PID_0F39"};
    char upper[512];
    size_t i;
    for (i = 0; name[i] && i < sizeof(upper) - 1; i++)
        upper[i] = (char)toupper((unsigned char)name[i]);
    upper[i] = 0;
    for (i = 0; i < sizeof(ids) / sizeof(ids[0]); i++)
        if (strstr(upper, ids[i]))
            return 1;
    return 0;
}

int sindenGunsPlugged(void)
{
    UINT count = 0;
    RAWINPUTDEVICELIST *list;
    int guns = 0;

    if (GetRawInputDeviceList(NULL, &count, sizeof(RAWINPUTDEVICELIST)) != 0 || !count)
        return 0;
    list = (RAWINPUTDEVICELIST *)calloc(count, sizeof(*list));
    if (!list)
        return 0;
    int found = (int)GetRawInputDeviceList(list, &count, sizeof(RAWINPUTDEVICELIST));
    for (int i = 0; i < found; i++)
    {
        char name[512];
        UINT size = sizeof(name);
        if (list[i].dwType != RIM_TYPEMOUSE)
            continue;
        if ((int)GetRawInputDeviceInfoA(list[i].hDevice, RIDI_DEVICENAME, name, &size) <= 0)
            continue;
        name[sizeof(name) - 1] = 0;
        guns += isSinden(name);
    }
    free(list);
    return guns;
}
#else
int sindenGunsPlugged(void)
{
    return 0;
}
#endif
