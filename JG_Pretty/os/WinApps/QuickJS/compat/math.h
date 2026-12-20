#ifndef JG_QJS_MATH_H
#define JG_QJS_MATH_H
#include <stdint.h>

#define INFINITY (__builtin_inf())
#define NAN      (__builtin_nan(""))
#define HUGE_VAL (__builtin_huge_val())
#define M_PI     3.14159265358979323846
#define M_E      2.71828182845904523536
#define M_LN2    0.69314718055994530942
#define M_LN10   2.30258509299404568402
#define M_LOG2E  1.44269504088896340736
#define M_LOG10E 0.43429448190325182765
#define M_SQRT2  1.41421356237309504880
#define M_SQRT1_2 0.70710678118654752440

#define isnan(x)     __builtin_isnan((double)(x))
#define isinf(x)     __builtin_isinf((double)(x))
#define isfinite(x)  __builtin_isfinite((double)(x))
#define signbit(x)   __builtin_signbit((double)(x))
#define copysign(x,y) __builtin_copysign((double)(x), (double)(y))
double fabs(double x);
double sqrt(double x);

double floor(double x);
double ceil(double x);
double trunc(double x);
double round(double x);
double rint(double x);
double fmod(double x, double y);
double sin(double x);
double cos(double x);
double tan(double x);
double asin(double x);
double acos(double x);
double atan(double x);
double atan2(double y, double x);
double sinh(double x);
double cosh(double x);
double tanh(double x);
double asinh(double x);
double acosh(double x);
double atanh(double x);
double exp(double x);
double expm1(double x);
double log(double x);
double log1p(double x);
double log2(double x);
double log10(double x);
double pow(double x, double y);
double cbrt(double x);
double hypot(double x, double y);
double scalbn(double x, int n);
double ldexp(double x, int n);
double frexp(double x, int* exp);
double modf(double x, double* iptr);
double fmax(double x, double y);
double fmin(double x, double y);
float  fmaxf(float x, float y);
float  fminf(float x, float y);
double lrint(double x);
#endif
