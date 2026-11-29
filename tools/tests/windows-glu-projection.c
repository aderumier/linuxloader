// Compile glxBridge.c with -ffunction-sections -fdata-sections and
// -fno-asynchronous-unwind-tables -fno-unwind-tables, then link with
// --gc-sections. No graphics context is required.
#include <assert.h>
#include <math.h>
#include <stdio.h>
extern int bridgegluProject(double, double, double, const double *, const double *, const int *, double *, double *, double *);
extern int bridgegluUnProject(double, double, double, const double *, const double *, const int *, double *, double *, double *);
static void closeEnough(double a, double b)
{
    assert(fabs(a - b) < 1e-8);
}
int main(void)
{
    double identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    double model[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 2, -1, -5, 1};
    double projection[16] = {1, 0, 0, 0, 0, 2, 0, 0, 0, 0, -11.0 / 9, -1, 0, 0, -20.0 / 9, 0};
    double singular[16] = {0};
    int viewport[4] = {100, 50, 1280, 720};
    double x, y, z, ox, oy, oz;
    assert(bridgegluProject(.5, -.5, 0, identity, identity, viewport, &x, &y, &z));
    closeEnough(x, 1060);
    closeEnough(y, 230);
    closeEnough(z, .5);
    assert(bridgegluUnProject(x, y, z, identity, identity, viewport, &ox, &oy, &oz));
    closeEnough(ox, .5);
    closeEnough(oy, -.5);
    closeEnough(oz, 0);
    for (int i = 0; i < 1000; i++)
    {
        assert(bridgegluProject(.25, .5, -2, model, projection, viewport, &x, &y, &z));
        closeEnough(x, 100 + 1280 * (1 + 2.25 / 7) / 2);
        closeEnough(y, 50 + 720 * (1 - 1.0 / 7) / 2);
        assert(bridgegluUnProject(x, y, z, model, projection, viewport, &ox, &oy, &oz));
        closeEnough(ox, .25);
        closeEnough(oy, .5);
        closeEnough(oz, -2);
    }
    assert(!bridgegluUnProject(500, 200, .5, identity, singular, viewport, &ox, &oy, &oz));
    puts("PASS: GLU viewport projection, perspective round trip, singular matrix, repeated Windows ABI calls");
}
