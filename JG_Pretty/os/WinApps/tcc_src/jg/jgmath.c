/* jgmath.c - mathematics with the x87 unit; see jgcrt.c */
typedef union { double d; unsigned long long u; } D;
#define OP1(name, code) double name(double x) { double r; __asm__ __volatile__("fldl %1\n\t" code "\n\tfstpl %0" : "=m"(r) : "m"(x)); return r; }
#define OP2(name, code) double name(double y, double x) { double r; __asm__ __volatile__("fldl %1\n\tfldl %2\n\t" code "\n\tfstpl %0" : "=m"(r) : "m"(y), "m"(x)); return r; }
double fmod(double a, double b);
double sqrt(double x);
double fabs(double x) { D v; v.d = x; v.u &= ~(1ULL << 63); return v.d; }
int _isnan(double x) { D v; v.d = x; return (v.u & ~(1ULL << 63)) > 0x7FFULL << 52; }
int _finite(double x) { D v; v.d = x; return (v.u >> 52 & 0x7FF) != 0x7FF; }
/* fsin and the others take no angle over 2^63: bring it near 0 first */
static double angle(double x) { return fabs(x) < 1e9 ? x : fmod(x, 6.283185307179586476925286766559); }
static OP1(fsin_, "fsin")
static OP1(fcos_, "fcos")
static OP1(ftan_, "fptan\n\tfstp %%st(0)")
double sin(double x) { return fsin_(angle(x)); }
double cos(double x) { return fcos_(angle(x)); }
double tan(double x) { return ftan_(angle(x)); }
OP2(atan2, "fpatan")
double atan(double x) { return atan2(x, 1.0); }
double asin(double x) { return atan2(x, sqrt((1.0 - x) * (1.0 + x))); }
double acos(double x) { return atan2(sqrt((1.0 - x) * (1.0 + x)), x); }
static OP1(ln_, "fldln2\n\tfxch %%st(1)\n\tfyl2x")
static OP1(lg_, "fldlg2\n\tfxch %%st(1)\n\tfyl2x")
double log(double x) { return ln_(x); }
double log10(double x) { return lg_(x); }
/* 2^st: the whole part goes to the exponent, the rest through f2xm1 */
#define TWO_TO "fld %%st(0)\n\tfrndint\n\tfsubr %%st(0), %%st(1)\n\tfxch %%st(1)\n\tf2xm1\n\tfld1\n\tfaddp\n\tfscale\n\tfstp %%st(1)"
static OP1(exp_, "fldl2e\n\tfmulp\n\t" TWO_TO)
static OP2(pow_, "fyl2x\n\t" TWO_TO)
static double inf(void) { D v; v.u = 0x7FFULL << 52; return v.d; }
double exp(double x)
{
    if (_isnan(x)) return x;
    if (x > 709.8) return inf();
    if (x < -746.0) return 0;
    return exp_(x);
}
double pow(double x, double y)
{
    D v;
    int odd, neg;
    if (y == 0 || x == 1) return 1;
    if (_isnan(x) || _isnan(y)) return x + y;
    odd = fabs(y) < 9007199254740992.0 && fmod(y, 2.0) != 0 && fmod(y, 1.0) == 0;
    v.d = x; neg = (int)(v.u >> 63);
    if (!_finite(y)) { x = fabs(x); return x == 1 ? 1 : (x > 1) == (y > 0) ? inf() : 0; }
    if (x == 0 || !_finite(x)) { double r = (x == 0) == (y > 0) ? 0 : inf(); return neg && odd ? -r : r; }
    if (neg && fmod(y, 1.0) != 0) { v.u = 0x7FF8ULL << 48; return v.d; }
    if (fabs(y) <= 64 && fmod(y, 1.0) == 0)             /* whole powers come out exact when they can */
    {
        double r = 1, b = x;
        for (int n = (int)fabs(y); n; n >>= 1, b *= b) if (n & 1) r *= b;
        if (_finite(r) && r != 0) return y < 0 ? 1 / r : r;
    }
    v.d = log(fabs(x)) * y;
    if (v.d > 709.8) v.d = inf(); else if (v.d < -746) v.d = 0; else v.d = pow_(y, fabs(x));
    return neg && odd ? -v.d : v.d;
}
double sinh(double x) { if (fabs(x) < 1e-3) return x + x * x * x / 6; return (exp(x) - exp(-x)) / 2; }
double cosh(double x) { return (exp(x) + exp(-x)) / 2; }
double tanh(double x) { if (x > 20) return 1; if (x < -20) return -1; return sinh(x) / cosh(x); }
double _hypot(double x, double y) { return sqrt(x * x + y * y); }
double hypot(double x, double y) { return sqrt(x * x + y * y); }
double modf(double x, double* whole) { double f = _finite(x) ? fmod(x, 1.0) : 0; *whole = x - f; return f; }
float modff(float x, float* whole) { double w, f = modf(x, &w); *whole = (float)w; return (float)f; }
#define F1(n) float n##f(float x) { return (float)n(x); }
F1(sin) F1(cos) F1(tan) F1(asin) F1(acos) F1(atan) F1(exp) F1(log) F1(log10) F1(sinh) F1(cosh) F1(tanh)
float powf(float x, float y) { return (float)pow(x, y); }
float atan2f(float y, float x) { return (float)atan2(y, x); }
float fmodf(float x, float y) { return (float)fmod(x, y); }
