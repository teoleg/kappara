#ifndef _MATH_H
#define _MATH_H

/*
 * <math.h> -- the functions of C99 for double and float
 *
 * They come from fdlibm, which Sun wrote in 1993 (lib/libm), and are part of
 * libc.so.  There is none for long double.  A function that has no answer
 * returns NAN, and one whose answer is too big HUGE_VAL; errno stays as it is.
 */

typedef float  float_t;
typedef double double_t;

#define HUGE_VAL   __builtin_huge_val()
#define HUGE_VALF  __builtin_huge_valf()
#define INFINITY   __builtin_inff()
#define NAN        __builtin_nanf("")

#define MATH_ERRNO        1
#define MATH_ERREXCEPT    2
#define math_errhandling  MATH_ERREXCEPT

#define FP_NAN        0
#define FP_INFINITE   1
#define FP_ZERO       2
#define FP_SUBNORMAL  3
#define FP_NORMAL     4

#define FP_ILOGB0     (-2147483647)
#define FP_ILOGBNAN   2147483647

#define fpclassify(x) \
	__builtin_fpclassify(FP_NAN, FP_INFINITE, FP_NORMAL, FP_SUBNORMAL, FP_ZERO, x)
#define isfinite(x)   __builtin_isfinite(x)
#define isinf(x)      __builtin_isinf_sign(x)
#define isnan(x)      __builtin_isnan(x)
#define isnormal(x)   __builtin_isnormal(x)
#define signbit(x)    __builtin_signbit(x)

#define isgreater(x, y)       __builtin_isgreater(x, y)
#define isgreaterequal(x, y)  __builtin_isgreaterequal(x, y)
#define isless(x, y)          __builtin_isless(x, y)
#define islessequal(x, y)     __builtin_islessequal(x, y)
#define islessgreater(x, y)   __builtin_islessgreater(x, y)
#define isunordered(x, y)     __builtin_isunordered(x, y)

double acos(double x);			float acosf(float x);
double asin(double x);			float asinf(float x);
double atan(double x);			float atanf(float x);
double atan2(double y, double x);	float atan2f(float y, float x);
double cos(double x);			float cosf(float x);
double sin(double x);			float sinf(float x);
double tan(double x);			float tanf(float x);

double acosh(double x);			float acoshf(float x);
double asinh(double x);			float asinhf(float x);
double atanh(double x);			float atanhf(float x);
double cosh(double x);			float coshf(float x);
double sinh(double x);			float sinhf(float x);
double tanh(double x);			float tanhf(float x);

double exp(double x);			float expf(float x);
double exp2(double x);			float exp2f(float x);
double expm1(double x);			float expm1f(float x);
double log(double x);			float logf(float x);
double log10(double x);			float log10f(float x);
double log1p(double x);			float log1pf(float x);
double log2(double x);			float log2f(float x);
double logb(double x);			float logbf(float x);
int    ilogb(double x);			int   ilogbf(float x);
double frexp(double x, int *e);		float frexpf(float x, int *e);
double ldexp(double x, int e);		float ldexpf(float x, int e);
double scalbn(double x, int e);		float scalbnf(float x, int e);
double scalbln(double x, long e);	float scalblnf(float x, long e);
double modf(double x, double *whole);	float modff(float x, float *whole);

double cbrt(double x);			float cbrtf(float x);
double fabs(double x);			float fabsf(float x);
double hypot(double x, double y);	float hypotf(float x, float y);
double pow(double x, double y);		float powf(float x, float y);
double sqrt(double x);			float sqrtf(float x);

double erf(double x);			float erff(float x);
double erfc(double x);			float erfcf(float x);
double lgamma(double x);		float lgammaf(float x);
double tgamma(double x);		float tgammaf(float x);

double ceil(double x);			float ceilf(float x);
double floor(double x);			float floorf(float x);
double nearbyint(double x);		float nearbyintf(float x);
double rint(double x);			float rintf(float x);
double round(double x);			float roundf(float x);
double trunc(double x);			float truncf(float x);
long   lrint(double x);			long  lrintf(float x);
long   lround(double x);		long  lroundf(float x);
long long llrint(double x);		long long llrintf(float x);
long long llround(double x);		long long llroundf(float x);

double fmod(double x, double y);	float fmodf(float x, float y);
double remainder(double x, double y);	float remainderf(float x, float y);
double remquo(double x, double y, int *q);
float  remquof(float x, float y, int *q);

double copysign(double x, double y);	float copysignf(float x, float y);
double nan(const char *tag);		float nanf(const char *tag);
double nextafter(double x, double y);	float nextafterf(float x, float y);

double fdim(double x, double y);	float fdimf(float x, float y);
double fma(double x, double y, double z);
float  fmaf(float x, float y, float z);
double fmax(double x, double y);	float fmaxf(float x, float y);
double fmin(double x, double y);	float fminf(float x, float y);

/* From System V: the sign of the gamma function, whose logarithm lgamma gives. */
extern int signgam;
double lgamma_r(double x, int *sign);

#define M_E         2.7182818284590452354
#define M_LOG2E     1.4426950408889634074
#define M_LOG10E    0.43429448190325182765
#define M_LN2       0.69314718055994530942
#define M_LN10      2.30258509299404568402
#define M_PI        3.14159265358979323846
#define M_PI_2      1.57079632679489661923
#define M_PI_4      0.78539816339744830962
#define M_1_PI      0.31830988618379067154
#define M_2_PI      0.63661977236758134308
#define M_2_SQRTPI  1.12837916709551257390
#define M_SQRT2     1.41421356237309504880
#define M_SQRT1_2   0.70710678118654752440
#define MAXFLOAT    3.40282346638528859812e+38F

#endif /* _MATH_H */
