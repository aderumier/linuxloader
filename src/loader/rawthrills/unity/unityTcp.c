// TCP input (tcpNames.h) for the Unity games, on Linux (unityInput.c) and on
// Windows (<game>/win): the launcher's sticks, by [EVDEV]'s names.
#include "unity.h"
#include "../../input/tcpNames.h"

void unityTcpState(UnityInput *in)
{
    for (const UnitySwitchKey *map = unityGame->switches; map && map->key; map++)
        if (tcpNameHeld(map->key))
            in->switches[map->sw] = 1;
    for (int a = 0; a < 4; a++)
        in->analog[a] = tcpNameAnalogue(a);
    if (unityGame->evdevState)
        unityGame->evdevState(in);
}
