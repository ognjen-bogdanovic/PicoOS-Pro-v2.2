/* Freestanding math declarations for the PicoOS QuickJS runtime. */
#ifndef _PICO_QJS_MATH_H
#define _PICO_QJS_MATH_H
#include <float.h>
#define NAN       __builtin_nanf("")
#define INFINITY  __builtin_inff()
#define HUGE_VALF INFINITY
#define HUGE_VAL  ((double)INFINITY)
#define HUGE_VALL ((long double)INFINITY)
#define FP_NAN       0
#define FP_INFINITE  1
#define FP_ZERO      2
#define FP_SUBNORMAL 3
#define FP_NORMAL    4
#define FP_ILOGB0    (-2147483647 - 1)
#define FP_ILOGBNAN  (-2147483647 - 1)
#define MATH_ERRNO 1
#define MATH_ERREXCEPT 2
#define math_errhandling MATH_ERREXCEPT
#define fpclassify(x) __builtin_fpclassify(FP_NAN, FP_INFINITE, FP_NORMAL, FP_SUBNORMAL, FP_ZERO, (x))
#define isnan(x)      __builtin_isnan(x)
#define isinf(x)      __builtin_isinf(x)
#define isfinite(x)   __builtin_isfinite(x)
#define isnormal(x)   (fpclassify(x) == FP_NORMAL)
#define signbit(x)    __builtin_signbit(x)
#define isunordered(x,y) __builtin_isunordered((x),(y))
#define isgreater(x,y) __builtin_isgreater((x),(y))
#define isgreaterequal(x,y) __builtin_isgreaterequal((x),(y))
#define isless(x,y) __builtin_isless((x),(y))
#define islessequal(x,y) __builtin_islessequal((x),(y))
#define islessgreater(x,y) __builtin_islessgreater((x),(y))
#if defined(__FLT_EVAL_METHOD__) && __FLT_EVAL_METHOD__ == 0
typedef float float_t;
typedef double double_t;
#else
typedef long double float_t;
typedef long double double_t;
#endif
#define M_PI        3.14159265358979323846
#define M_PI_2      1.57079632679489661923
#define M_PI_4      0.78539816339744830962
#define M_E         2.71828182845904523536
#define M_LN2       0.69314718055994530942
#define M_LN10      2.30258509299404568402
double acos(double); double acosh(double); double asin(double); double asinh(double);
double atan(double); double atan2(double,double); double atanh(double);
double cbrt(double); double ceil(double); double copysign(double,double);
double cos(double); double cosh(double); double exp(double); double expm1(double);
double fabs(double); double floor(double); double fmax(double,double); double fmin(double,double);
double fmod(double,double); double frexp(double,int *); double hypot(double,double);
double ldexp(double,int); double log(double); double log10(double); double log1p(double);
double log2(double); double modf(double,double *); double pow(double,double);
double round(double); double scalbn(double,int); double sin(double); double sinh(double);
double sqrt(double); double tan(double); double tanh(double); double trunc(double);
long lrint(double);
long double sqrtl(long double);
#endif
