// What mbelib (mbe_*.c, ISC, see MBELIB-COPYRIGHT) takes from the C library, made small for the radio: no libm and no stdio here.
// cosf by a polynomial after reducing to -pi..pi (error below 2e-6); powf as exp2f(y * log2f(x)) with polynomials good to about
// 1e-6 relative; rand a small LCG; strtol for base 2 to 10. printf and sprintf print nothing.
#ifndef MBE_SYS_H
#define MBE_SYS_H
#include <stdint.h>
#include <stddef.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#ifndef M_E
#define M_E 2.71828182845904523536
#endif
#ifndef M_SQRT2
#define M_SQRT2 1.41421356237309504880
#endif
#define RAND_MAX 0x7FFF
#define printf(...) ((void)0)
#define sprintf(...) ((void)0)

static inline int rand(void)
{
	static uint32_t s = 1u;                              // the same numbers as Microsoft's C library, so a PC test can compare
	s = s * 214013u + 2531011u;
	return (int)(s >> 16 & 0x7FFFu);
}

static inline long strtol(const char *t, char **end, int base)   // as mbelib uses it: digits in base 2 to 10
{
	long v = 0;
	while (*t >= '0' && *t < '0' + base)
		v = v * base + (*t++ - '0');
	if (end)
		*end = (char *)t;
	return v;
}

static inline float fabsf(float x) { return x < 0 ? -x : x; }

static inline float cosf(float x)
{
	float k = x * 0.159154943f;                          // turns
	int n = (int)(k >= 0 ? k + 0.5f : k - 0.5f);
	float y = x - (float)n * 6.28318531f, z;             // -pi..pi
	if (y > 1.57079633f)                                 // cos(y) = -cos(pi - y)
		y = 3.14159265f - y, z = -1;
	else if (y < -1.57079633f)
		y = -3.14159265f - y, z = -1;
	else
		z = 1;
	y = y * y;                                           // even series on -pi/2..pi/2
	return z * (1.0f + y * (-0.5f + y * (0.0416666418f + y * (-0.00138867637f + y * (0.0000244331570f + y * -0.000000271810387f)))));
}

static inline float sqrtf(float x)
{
	if (x <= 0)
		return 0;
	union { float f; uint32_t u; } v = { x };
	v.u = (v.u >> 1) + 0x1FC00000u;                      // a first guess, then Newton three times
	float r = v.f;
	r = 0.5f * (r + x / r);
	r = 0.5f * (r + x / r);
	r = 0.5f * (r + x / r);
	return r;
}

static inline float exp2f(float x)
{
	if (x < -126)
		return 0;
	if (x > 127)
		x = 127;
	int i = (int)(x >= 0 ? x : x - 1);                   // floor
	float f = x - (float)i, p;
	p = 1.0f + f * (0.693147182f + f * (0.240226507f + f * (0.0555041087f + f * (0.00961812911f + f * (0.00133335581f + f * 0.000154035304f)))));
	union { float f; uint32_t u; } v = { p };
	v.u += (uint32_t)i << 23;
	return v.f;
}

static inline float log2f(float x)
{
	if (x <= 0)
		return -127;
	union { float f; uint32_t u; } v = { x };
	int e = (int)(v.u >> 23 & 0xFFu) - 127;
	v.u = (v.u & 0x007FFFFFu) | 0x3F800000u;             // 1..2
	float m = v.f;
	if (m > 1.41421356f)
		m *= 0.5f, e++;
	float t = (m - 1) / (m + 1), t2 = t * t;              // log2(m) = 2/ln2 (t + t^3/3 + ...)
	return (float)e + 2.88539008f * t * (1.0f + t2 * (0.333333333f + t2 * (0.2f + t2 * (0.142857143f + t2 * 0.111111111f))));
}

static inline float powf(float x, float y)
{
	if (x == 2.0f)
		return exp2f(y);
	if (x <= 0)
		return 0;
	return exp2f(y * log2f(x));
}

static inline double exp(double x) { return (double)exp2f((float)x * 1.44269504f); }
static inline double log(double x) { return (double)(log2f((float)x) * 0.693147181f); }
#endif
