// The IGS boards not ported to Windows yet (linuxloader.exe: the A36's
// games only, see CMakeLists.txt), and the card binder (ImGui): their games
// stop with a message; the binder is not drawn (the QR scanner then only
// reads IGS_QR's cards).

#ifdef _WIN32

#include <stdio.h>
#include <stdlib.h>

#include "igs.h"
#include "igsBinder.h"
#include "../log/log.h"

static void notPorted(const char *board)
{
    log_error("IGS: %s games do not run on Windows yet", board);
    exit(1);
}

void igsA27Install(const IgsGame *game, const char *gameDir)
{
    notPorted("the A27 board's");
}

void igsWedoInstall(const IgsGame *game, const char *gameDir)
{
    notPorted("We Dancing Online's");
}

void igsGgbInstall(const IgsGame *game, const char *gameDir)
{
    notPorted("Go Go Ball's");
}

void igsGgbFrameDraw(int width, int height)
{
}

void igsSd2Install(const IgsGame *game, const char *gameDir)
{
    notPorted("Speed Driver 2's");
}

void igsSr1Install(const IgsGame *game, const char *gameDir)
{
    notPorted("Speed Rider's");
}

void igsGeodeInstall(const IgsGame *game)
{
    notPorted("the Geode's");
}

void igsCimarronInstall(const IgsGame *game)
{
    notPorted("the Geode's");
}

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
