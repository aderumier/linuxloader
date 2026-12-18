// The IGS card binder (ImGui) on Windows: not drawn (the QR scanner then
// only reads IGS_QR's cards).

#ifdef _WIN32

#include "igsBinder.h"

void igsBinderInstall(void)
{
}

int igsBinderButtons(unsigned held)
{
    (void)held;
    return 0;
}

void igsBinderDispensed(void)
{
}

void igsBinderDraw(void)
{
}

#endif
