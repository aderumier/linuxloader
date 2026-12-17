#include <string.h>
#if defined(_WIN32) || defined(__MINGW32__)

#include "symbolResolver.hpp"
#include "mathBridge.hpp"

#include <math.h>
#include <cmath>
#include <fenv.h>

// The x87 rounding modes: MinGW's FE_* values are glibc's (0, 0x400, 0x800,
// 0xc00). OpenAL Soft, static in Speed Driver 3, reads and sets them.
static int bridgeFegetround(void)
{
    return fegetround();
}
static int bridgeFesetround(int mode)
{
    return fesetround(mode);
}
// The exception flags too (x87 status bits, glibc's FE_* values; Gundam
// tests them after its float conversions).
static int bridgeFetestexcept(int excepts)
{
    return fetestexcept(excepts);
}
static int bridgeFeclearexcept(int excepts)
{
    return feclearexcept(excepts);
}
static int bridgeFeraiseexcept(int excepts)
{
    return feraiseexcept(excepts);
}

#define MAP(name, func) SymbolResolver::GetInstance().RegisterVTable(name, reinterpret_cast<void *>(func))

namespace MathBridge
{
    void initBridges()
    {
        MAP("fegetround", bridgeFegetround);
        MAP("fesetround", bridgeFesetround);
        MAP("fetestexcept", bridgeFetestexcept);
        MAP("feclearexcept", bridgeFeclearexcept);
        MAP("feraiseexcept", bridgeFeraiseexcept);
        MAP("atan", bridge_atan);
        MAP("atan2", bridge_atan2);
        MAP("atanf", bridge_atanf);
        MAP("atan2f", bridge_atan2f);
        MAP("tan", bridge_tan);
        MAP("log", bridge_log);
        MAP("logf", bridge_logf);
        MAP("log10", bridge_log10);
        MAP("log10f", bridge_log10f);
        MAP("exp", bridge_exp);
        MAP("expf", bridge_expf);
        MAP("asin", bridge_asin);
        MAP("asinf", bridge_asinf);
        MAP("sin", bridge_sin);
        MAP("sinh", bridge_sinh);
        MAP("sinf", bridge_sinf);
        MAP("sinhf", bridge_sinhf);
        MAP("acos", bridge_acos);
        MAP("acosf", bridge_acosf);
        MAP("cos", bridge_cos);
        MAP("cosh", bridge_cosh);
        MAP("cosf", bridge_cosf);
        MAP("coshf", bridge_coshf);
        MAP("tan", bridge_tan);
        MAP("tanh", bridge_tanh);
        MAP("tanf", bridge_tanf);
        MAP("tanhf", bridge_tanhf);
        MAP("pow", bridge_pow);
        MAP("powf", bridge_powf);
        MAP("__pow_finite", bridge_pow_finite);
        MAP("__powf_finite", bridge_powf_finite);
        MAP("hypot", bridge_hypot);
        MAP("hypotf", bridge_hypotf);
        MAP("fmod", bridge_fmod);
        MAP("fmodf", bridge_fmodf);
        MAP("modf", bridge_modf);
        MAP("modff", bridge_modff);
        MAP("ceil", (double (*)(double))::ceil);
        MAP("floor", (double (*)(double))::floor);
        MAP("sqrt", bridge_sqrt);
        MAP("sqrtf", bridge_sqrtf);
        MAP("div", bridgeLdiv);
        MAP("ldiv", bridgeLdiv);
        MAP("finitef", bridge_finitef);
        MAP("finite", bridge_finite);
        MAP("frexp", bridge_frexp);
        MAP("frexpf", bridge_frexpf);
        MAP("roundf", bridge_roundf);
        MAP("round", bridge_round);
        MAP("ldexpf", bridge_ldexpf);
        MAP("ldexp", bridge_ldexp);
        MAP("trunc", bridge_trunc);
        MAP("truncf", bridge_truncf);
        MAP("fabsf", bridge_fabsf);
        MAP("fabs", bridge_fabs);
        MAP("sincosf", bridge_sincosf);
        MAP("sincos", bridge_sincos);
        MAP("nextafterf", bridge_nextafterf);
        MAP("nextafter", bridge_nextafter);
    }
} // namespace MathBridge

extern "C" double bridge_log(double x)
{
    return ::log(x);
}
extern "C" float bridge_logf(float x)
{
    return ::logf(x);
}
extern "C" double bridge_log10(double x)
{
    return ::log10(x);
}
extern "C" float bridge_log10f(float x)
{
    return ::log10f(x);
}
extern "C" double bridge_exp(double x)
{
    return ::exp(x);
}
extern "C" float bridge_expf(float x)
{
    return ::expf(x);
}
extern "C" double bridge_asin(double x)
{
    return ::asin(x);
}
extern "C" float bridge_asinf(float x)
{
    return ::asinf(x);
}
extern "C" double bridge_sin(double x)
{
    return ::sin(x);
}
extern "C" double bridge_sinh(double x)
{
    return ::sinh(x);
}
extern "C" float bridge_sinf(float x)
{
    return ::sinf(x);
}
extern "C" float bridge_sinhf(float x)
{
    return ::sinhf(x);
}
extern "C" double bridge_acos(double x)
{
    return ::acos(x);
}
extern "C" float bridge_acosf(float x)
{
    return ::acosf(x);
}
extern "C" double bridge_cos(double x)
{
    return ::cos(x);
}
extern "C" double bridge_cosh(double x)
{
    return ::cosh(x);
}
extern "C" float bridge_cosf(float x)
{
    return ::cosf(x);
}
extern "C" float bridge_coshf(float x)
{
    return ::coshf(x);
}
extern "C" double bridge_atan(double x)
{
    return ::atan(x);
}
extern "C" double bridge_atan2(double y, double x)
{
    return ::atan2(y, x);
}
extern "C" float bridge_atanf(float x)
{
    return ::atanf(x);
}
extern "C" float bridge_atan2f(float y, float x)
{
    return ::atan2f(y, x);
}
extern "C" double bridge_tan(double x)
{
    return ::tan(x);
}
extern "C" double bridge_tanh(double x)
{
    return ::tanh(x);
}
extern "C" float bridge_tanf(float x)
{
    return ::tanf(x);
}
extern "C" float bridge_tanhf(float x)
{
    return ::tanhf(x);
}
extern "C" double bridge_pow(double x, double y)
{
    return ::pow(x, y);
}
extern "C" float bridge_powf(float x, float y)
{
    return ::powf(x, y);
}
// glibc's pow internal (Angry Birds, The Walking Dead): pow without the
// errno side effects the games do not use.
extern "C" double bridge_pow_finite(double x, double y)
{
    return ::pow(x, y);
}
extern "C" float bridge_powf_finite(float x, float y)
{
    return ::powf(x, y);
}
extern "C" double bridge_hypot(double x, double y)
{
    return ::hypot(x, y);
}
extern "C" float bridge_hypotf(float x, float y)
{
    return ::hypotf(x, y);
}
extern "C" double bridge_fmod(double x, double y)
{
    return ::fmod(x, y);
}
extern "C" float bridge_fmodf(float x, float y)
{
    return ::fmodf(x, y);
}
extern "C" double bridge_modf(double x, double *iptr)
{
    return ::modf(x, iptr);
}
extern "C" float bridge_modff(float x, float *iptr)
{
    return ::modff(x, iptr);
}
extern "C" double bridge_sqrt(double x)
{
    return ::sqrt(x);
}
extern "C" float bridge_sqrtf(float x)
{
    return ::sqrtf(x);
}

// Guest expects the i386 SysV struct return: hidden result pointer, popped by the
// callee. MinGW uses EDX:EAX instead, so spell it out in asm. int == long here.
extern "C" void __attribute__((naked)) bridgeLdiv()
{
    __asm__ volatile(".intel_syntax noprefix\n\t"
                     "mov ecx, [esp + 4]\n\t"
                     "mov eax, [esp + 8]\n\t"
                     "cdq\n\t"
                     "idiv dword ptr [esp + 12]\n\t"
                     "mov [ecx], eax\n\t"
                     "mov [ecx + 4], edx\n\t"
                     "mov eax, ecx\n\t"
                     "ret 4\n\t"
                     ".att_syntax prefix\n\t");
}
extern "C" int bridge_finite(double x)
{
    return std::isfinite(x) ? 1 : 0;
}
extern "C" int bridge_finitef(float x)
{
    return std::isfinite(x) ? 1 : 0;
}
extern "C" double bridge_frexp(double x, int *exp)
{
    return ::frexp(x, exp);
}
extern "C" float bridge_frexpf(float x, int *exp)
{
    return ::frexpf(x, exp);
}
extern "C" float bridge_roundf(float x)
{
    return ::roundf(x);
}
extern "C" double bridge_round(double x)
{
    return ::round(x);
}
extern "C" double bridge_ldexp(double x, int exp)
{
    return ::ldexp(x, exp);
}
extern "C" float bridge_ldexpf(float x, int exp)
{
    return ::ldexpf(x, exp);
}
extern "C" double bridge_trunc(double x)
{
    return ::trunc(x);
}
extern "C" float bridge_truncf(float x)
{
    return ::truncf(x);
}
extern "C" float bridge_fabsf(float x)
{
    return ::fabsf(x);
}
extern "C" double bridge_fabs(double x)
{
    return ::fabs(x);
}
extern "C" void bridge_sincos(double x, double *s, double *c)
{
    ::sincos(x, s, c);
}
extern "C" void bridge_sincosf(float x, float *s, float *c)
{
    ::sincosf(x, s, c);
}
extern "C" double bridge_nextafter(double x, double y)
{
    return ::nextafter(x, y);
}
extern "C" float bridge_nextafterf(float x, float y)
{
    return ::nextafterf(x, y);
}

#endif
