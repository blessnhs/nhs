/*
 * calc_math.h - the arithmetic of the calculator: functions on the x87 unit, exact printing of a double, and the
 * reading of expressions. No system calls, so that it can be tested alone.
 */
#ifndef CALC_MATH_H
#define CALC_MATH_H

#define M_PI_  3.14159265358979323846
#define M_E_   2.71828182845904523536

static int m_bad(double x) { union { double d; unsigned long long u; } v = {x}; return (v.u >> 52 & 0x7FF) == 0x7FF; }   /* infinite or not a number */
static double m_abs(double x) { return x < 0 ? -x : x; }
static double m_sqrt(double x)  { __asm__("fldl %1; fsqrt; fstpl %0" : "=m"(x) : "m"(x)); return x; }
static double m_fsin(double x)  { __asm__("fldl %1; fsin; fstpl %0" : "=m"(x) : "m"(x)); return x; }
static double m_fcos(double x)  { __asm__("fldl %1; fcos; fstpl %0" : "=m"(x) : "m"(x)); return x; }
static double m_ln(double x)    { __asm__("fldln2; fldl %1; fyl2x; fstpl %0" : "=m"(x) : "m"(x)); return x; }
static double m_log10(double x) { __asm__("fldlg2; fldl %1; fyl2x; fstpl %0" : "=m"(x) : "m"(x)); return x; }
static double m_atan2(double y, double x) { __asm__("fldl %1; fldl %2; fpatan; fstpl %0" : "=m"(y) : "m"(y), "m"(x)); return y; }
static double m_whole(double x) { return m_abs(x) < 9007199254740992.0 ? (double)(long long)x : x; }
static double m_floor(double x) { double w = m_whole(x); return w > x ? w - 1 : w; }

static double m_mod(double a, double b)
{
    unsigned short st;
    __asm__("fldl %2; fldl %3; 1: fprem; fnstsw %%ax; testb $4, %%ah; jnz 1b; fstpl %0; fstp %%st(0)" : "=m"(a), "=a"(st) : "m"(b), "m"(a));
    (void)st;
    return a;
}

/* 2^t with t on the stack: the whole part goes to the exponent (fsubr here is what others call fsub) */
#define TWO_TO "fld %%st(0); frndint; fsubr %%st(0), %%st(1); fxch; f2xm1; fld1; faddp; fscale; fstp %%st(1); fstpl %0"
static double m_exp(double x) { if (x > 710) return 1e308 * 10; if (x < -746) return 0; __asm__("fldl2e; fmull %1; " TWO_TO : "=m"(x) : "m"(x)); return x; }

static double m_pow(double a, double b, const char** err)
{
    double r = 1;
    int whole = m_abs(b) < 1e15 && m_whole(b) == b, neg = 0;
    if (b == 0) return 1;
    if (a == 0) { if (b < 0) *err = "0으로 나눌 수 없습니다"; return 0; }
    if (whole && m_abs(b) <= 64)                        /* exact as long as the result is */
    {
        for (int n = (int)m_abs(b); n; n >>= 1, a *= a) if (n & 1) r *= a;
        return b < 0 ? 1 / r : r;
    }
    if (a < 0)
    {
        if (!whole) { *err = "음수의 소수 거듭제곱은 구할 수 없습니다"; return 0; }
        neg = (long long)b & 1; a = -a;
    }
    double t = m_ln(a) * b;
    if (t > 720) return neg ? -1e308 * 10 : 1e308 * 10;
    if (t < -760) return 0;
    __asm__("fldl %2; fldl %1; fyl2x; " TWO_TO : "=m"(r) : "m"(a), "m"(b));
    return neg ? -r : r;
}

/* sin(x) or, for add = 1, cos(x). The quarters of the circle are taken off with more digits of pi than the processor uses. */
static double m_circle(double x, int add)
{
    double q = m_floor(x / (M_PI_ / 2) + 0.5), r;
    if (m_abs(q) > 1000000) r = add ? m_fcos(x) : m_fsin(x);
    else
    {
        r = ((x - q * 1.57079632673412561417) - q * 6.07710050630396597660e-11) - q * 2.02226624879595063154e-21;
        int k = ((int)q + add) & 3;
        r = k & 1 ? m_fcos(r) : m_fsin(r);
        if (k & 2) r = -r;
    }
    return m_abs(r) < 4e-16 * m_abs(x) && m_abs(x) > 1 ? 0 : r;     /* sin(pi) */
}

/* The angle in degrees or radians. Whole quarters of the circle give exact results. */
static double m_sin(double x, int deg)
{
    if (!deg) return m_circle(m_abs(x) < 1e15 ? x : m_mod(x, 2 * M_PI_), 0);
    x = m_mod(x, 360);
    if (x < 0) x += 360;
    double sign = 1;
    if (x >= 180) { x -= 180; sign = -1; }
    if (x > 90) x = 180 - x;
    return sign * (x == 30 ? 0.5 : x == 45 ? m_sqrt(0.5) : x <= 45 ? m_fsin(x * M_PI_ / 180) : m_fcos((90 - x) * M_PI_ / 180));
}

static double m_cos(double x, int deg)
{
    if (deg) return m_sin(m_mod(x, 360) + 90, 1);
    return m_circle(m_abs(x) < 1e15 ? x : m_mod(x, 2 * M_PI_), 1);
}

/* 0.1+0.2-0.3: what is left of two nearly equal numbers is only rounding */
static double m_add(double a, double b)
{
    double r = a + b, big = m_abs(a) > m_abs(b) ? m_abs(a) : m_abs(b);
    return m_abs(r) < big * 8.8e-16 ? 0 : r;
}

/* ---------------------------------------------------------------- printing */
/* 15 digits, exactly rounded: the number is written out whole in base 10^9 first */
static void num_text(double v, char* out)
{
    static unsigned int big[140];
    char dig[1300], *o = out;
    union { double d; unsigned long long u; } b = {v};
    int e = (int)(b.u >> 52 & 0x7FF), n = 0, len = 0, nd = 0;
    unsigned long long m = b.u & 0xFFFFFFFFFFFFFULL;
    if (e == 0x7FF) { const char* s = m ? "숫자가 아님" : b.u >> 63 ? "-무한대" : "무한대"; while ((*o++ = *s++) != 0) {} return; }
    if (!e && !m) { out[0] = '0'; out[1] = 0; return; }
    if (e) m |= 1ULL << 52; else e = 1;
    e -= 1075;                                          /* v = m * 2^e */
    while (!(m & 1)) { m >>= 1; ++e; }
    for (; m; m /= 1000000000) big[len++] = (unsigned)(m % 1000000000);
    /* a negative power of two: m / 2^k = m * 5^k / 10^k */
    for (int k = e < 0 ? -e : e, by = e < 0 ? 5 : 2; k > 0; )
    {
        unsigned mul = 1;
        for (int i = 0; i < 12 && k > 0; ++i, --k) mul *= (unsigned)by;
        unsigned long long c = 0;
        for (int i = 0; i < len; ++i) { c += (unsigned long long)big[i] * mul; big[i] = (unsigned)(c % 1000000000); c /= 1000000000; }
        if (c) big[len++] = (unsigned)c;
    }
    for (int i = len - 1; i >= 0; --i)
        for (unsigned d = 100000000; d; d /= 10) { int x = (int)(big[i] / d % 10); if (nd || x) dig[nd++] = (char)x; }
    int point = nd - (e < 0 ? -e : 0);                  /* 0.dig * 10^point */
    if (nd > 15)
    {
        int up = dig[15] > 5;
        if (dig[15] == 5) { for (int i = 16; i < nd; ++i) up |= dig[i] != 0; up |= dig[14] & 1; }
        nd = 15;
        for (int i = 14; up && i >= 0; --i) { if (dig[i] < 9) { ++dig[i]; up = 0; } else dig[i] = 0; }
        if (up) { dig[0] = 1; for (int i = 1; i < 15; ++i) dig[i] = 0; ++point; }
    }
    while (nd > 1 && !dig[nd - 1]) --nd;
    if (b.u >> 63) *o++ = '-';
    if (point > 15 || point < -5)
    {
        int x = point - 1;
        for (n = 0; n < nd; ++n) { *o++ = (char)('0' + dig[n]); if (!n && nd > 1) *o++ = '.'; }
        *o++ = 'E'; *o++ = x < 0 ? '-' : '+';
        if (x < 0) x = -x;
        if (x >= 100) *o++ = (char)('0' + x / 100);
        *o++ = (char)('0' + x / 10 % 10); *o++ = (char)('0' + x % 10);
    }
    else
    {
        if (point <= 0) { *o++ = '0'; *o++ = '.'; for (n = point; n < 0; ++n) *o++ = '0'; }
        for (n = 0; n < nd || n < point; ++n) { if (n && n == point) *o++ = '.'; *o++ = (char)(n < nd ? '0' + dig[n] : '0'); }
    }
    *o = 0;
}

/* ------------------------------------------------------------- expressions */
typedef struct { const char* p; const char* err; double ans, mem; int deg, depth, percent; } CALC;

static double c_sum(CALC* c);
static void c_skip(CALC* c) { while (*c->p == ' ' || *c->p == ',') ++c->p; }     /* 1,000 */
static double c_fail(CALC* c, const char* why) { if (!c->err) c->err = why; return 0; }
static int c_digit(int ch) { return ch >= '0' && ch <= '9'; }
static int c_letter(int ch) { return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z'); }

static double c_number(CALC* c)
{
    static const double ten[23] = {1, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22};
    const char* p = c->p;
    unsigned long long m = 0;
    int exp = 0, dot = 0, any = 0;
    int base = p[0] == '0' ? (p[1] | 32) == 'x' ? 16 : (p[1] | 32) == 'b' ? 2 : 10 : 10;
    if (base != 10)
    {
        double v = 0;
        for (p += 2; ; ++p, any = 1)
        {
            int d = c_digit(*p) ? *p - '0' : (*p | 32) >= 'a' && (*p | 32) <= 'f' ? (*p | 32) - 'a' + 10 : 99;
            if (d >= base) break;
            v = v * base + d;
        }
        c->p = p;
        return any ? v : c_fail(c, "0x 나 0b 뒤에 숫자가 없습니다");
    }
    for (; c_digit(*p) || (*p == '.' && !dot) || (*p == ',' && any && !dot && c_digit(p[1])); ++p)
    {
        if (*p == ',') continue;
        if (*p == '.') { dot = 1; continue; }
        any = 1;
        if (m < 900000000000000000ULL) { m = m * 10 + (unsigned)(*p - '0'); exp -= dot; }
        else exp += !dot;
    }
    if (!any) return c_fail(c, "숫자가 와야 합니다");
    /* 2e5 and 2E-3; but 2e alone is two times e */
    if ((*p | 32) == 'e' && (c_digit(p[1]) || ((p[1] == '-' || p[1] == '+') && c_digit(p[2]))))
    {
        int neg = p[1] == '-', x = 0;
        for (p += c_digit(p[1]) ? 1 : 2; c_digit(*p); ++p) if (x < 10000) x = x * 10 + *p - '0';
        exp += neg ? -x : x;
    }
    c->p = p;
    while (m && !(m % 10)) { m /= 10; ++exp; }
    double v = (double)m;
    if (!m) return 0;
    if (exp >= -22 && exp <= 22 && m < 1ULL << 63)      /* one rounding, with the 64 bits of the x87 */
    {
        if (exp < 0) __asm__("fildll %1; fdivl %2; fstpl %0" : "=m"(v) : "m"(m), "m"(ten[-exp]));
        else __asm__("fildll %1; fmull %2; fstpl %0" : "=m"(v) : "m"(m), "m"(ten[exp]));
        return v;
    }
    while (exp > 0 && !m_bad(v)) { int k = exp > 22 ? 22 : exp; v *= ten[k]; exp -= k; }
    while (exp < 0 && v != 0) { int k = exp < -22 ? 22 : -exp; v /= ten[k]; exp += k; }
    return v;
}

static double c_function(CALC* c, const char* n, int len, double x)
{
    const double r = c->deg ? 180 / M_PI_ : 1;
    int id = -1;
    static const char* const name[] = {"sin", "cos", "tan", "asin", "acos", "atan", "sinh", "cosh", "tanh", "ln", "log", "exp", "sqrt", "cbrt", "abs", "floor", "ceil", "round", "int"};
    for (int i = 0; i < (int)(sizeof(name) / sizeof(name[0])); ++i)
    {
        int k = 0;
        while (k < len && name[i][k] == (n[k] | 32)) ++k;
        if (k == len && !name[i][k]) id = i;
    }
    switch (id)
    {
        case 0: return m_sin(x, c->deg);
        case 1: return m_cos(x, c->deg);
        case 2:
        {
            double s = m_sin(x, c->deg), k = m_cos(x, c->deg);
            if (k == 0) return c_fail(c, "이 각도의 tan은 없습니다");
            return c->deg && m_abs(s) == m_abs(k) ? s / k : c->deg && m_mod(m_abs(x), 180) == 45 ? 1 : s / k;
        }
        case 3: case 4:
            if (m_abs(x) > 1) return c_fail(c, "-1에서 1 사이여야 합니다");
            if (c->deg && x == 0.5) return id == 3 ? 30 : 60;
            if (c->deg && x == -0.5) return id == 3 ? -30 : 120;
            return r * (id == 3 ? m_atan2(x, m_sqrt((1 - x) * (1 + x))) : m_atan2(m_sqrt((1 - x) * (1 + x)), x));
        case 5: return r * m_atan2(x, 1);
        case 6:
            if (m_abs(x) < 0.02) { double q = x * x; return x * (1 + q / 6 * (1 + q / 20 * (1 + q / 42))); }
            return m_abs(x) > 709 ? (x > 0 ? 1 : -1) * m_exp(m_abs(x) - 0.693147180559945309) : (m_exp(x) - m_exp(-x)) / 2;
        case 7: return m_abs(x) > 709 ? m_exp(m_abs(x) - 0.693147180559945309) : (m_exp(x) + m_exp(-x)) / 2;
        case 8:
            if (m_abs(x) > 20) return x > 0 ? 1 : -1;
            if (m_abs(x) < 0.02) { double q = x * x; return x * (1 - q / 3 * (1 - q * 2 / 5 * (1 - q * 17 / 42))); }
            { double a = m_exp(x), b = m_exp(-x); return (a - b) / (a + b); }
        case 9: case 10:
            if (x <= 0) return c_fail(c, "로그는 0보다 큰 수에만 있습니다");
            return id == 9 ? m_ln(x) : m_log10(x);
        case 11: return m_exp(x);
        case 12: return x < 0 ? c_fail(c, "음수의 제곱근은 구할 수 없습니다") : m_sqrt(x);
        case 13:
        {
            if (x == 0) return 0;
            double a = m_abs(x), t = m_exp(m_ln(a) / 3);
            t -= (t * t * t - a) / (3 * t * t);
            double w = m_floor(t + 0.5);
            if (w * w * w == a) t = w;
            return x < 0 ? -t : t;
        }
        case 14: return m_abs(x);
        case 15: return m_floor(x);
        case 16: return -m_floor(-x);
        case 17: return x < 0 ? -m_floor(-x + 0.5) : m_floor(x + 0.5);
        case 18: return m_whole(x);
    }
    return c_fail(c, "모르는 함수입니다");
}

static double c_power(CALC* c);
static double c_sign(CALC* c);

static double c_atom(CALC* c)
{
    c_skip(c);
    if (*c->p == '(')
    {
        ++c->p;
        double v = c_sum(c);
        c_skip(c);
        if (*c->p == ')') ++c->p; else if (*c->p) return c_fail(c, "괄호를 확인하세요");     /* at the end it may be left out */
        c->percent = 0;
        return v;
    }
    if (c_letter(*c->p))
    {
        const char* n = c->p;
        int len = 0;
        while (c_letter(n[len])) ++len;
        c->p += len;
        if (len == 2 && (n[0] | 32) == 'p' && (n[1] | 32) == 'i') return M_PI_;
        if (len == 1 && (n[0] | 32) == 'e') return M_E_;
        if (len == 3 && (n[0] | 32) == 'a' && (n[1] | 32) == 'n' && (n[2] | 32) == 's') return c->ans;
        if (len == 1 && (n[0] | 32) == 'm') return c->mem;
        c_skip(c);
        double x = *c->p == '(' ? c_atom(c) : c_sign(c);    /* sqrt 2, sin 30 */
        return c->err ? 0 : c_function(c, n, len, x);
    }
    if (!*c->p) return c_fail(c, "식이 끝나지 않았습니다");
    if (!c_digit(*c->p) && *c->p != '.') return c_fail(c, "식을 확인하세요");
    return c_number(c);
}

static double c_power(CALC* c)                          /* with ! and % behind, ^ from the right */
{
    double v = c_atom(c);
    for (c_skip(c); *c->p == '!' || *c->p == '%'; c_skip(c))
    {
        if (*c->p++ == '%') { v /= 100; c->percent = 1; continue; }
        if (v < 0 || v > 170 || m_whole(v) != v) return c_fail(c, "계승은 0에서 170까지의 정수만 됩니다");
        double f = 1;
        for (int i = 2; i <= (int)v; ++i) f *= i;
        v = f;
    }
    if (*c->p == '^' && !c->err) { ++c->p; double b = c_sign(c); c->percent = 0; return c->err ? 0 : m_pow(v, b, &c->err); }
    return v;
}

static double c_sign(CALC* c)
{
    if (++c->depth > 100) return c_fail(c, "식이 너무 깊습니다");
    c_skip(c);
    double v;
    if (*c->p == '-') { ++c->p; v = -c_sign(c); }
    else if (*c->p == '+') { ++c->p; v = c_sign(c); }
    else v = c_power(c);
    --c->depth;
    return v;
}

static double c_product(CALC* c)
{
    c->percent = 0;
    double v = c_sign(c);
    while (!c->err)
    {
        c_skip(c);
        char o = *c->p;
        int mod = (o | 32) == 'm' && (c->p[1] | 32) == 'o' && (c->p[2] | 32) == 'd' && !c_letter(c->p[3]);
        if (o == '*' || o == '/') ++c->p;
        else if (mod) c->p += 3;
        else if (o == '(' || c_letter(o)) o = '*';      /* 2pi, 3(4+1) */
        else break;
        double b = c_sign(c);
        c->percent = 0;
        if (c->err) break;
        if ((mod || o == '/') && b == 0) return c_fail(c, "0으로 나눌 수 없습니다");
        if (mod) { v = m_mod(v, b); if (v != 0 && (v < 0) != (b < 0)) v += b; }
        else v = o == '/' ? v / b : v * b;
    }
    return v;
}

static double c_sum(CALC* c)
{
    if (++c->depth > 100) return c_fail(c, "식이 너무 깊습니다");
    double v = c_product(c);
    while (!c->err)
    {
        c_skip(c);
        char o = *c->p;
        if (o != '+' && o != '-') break;
        ++c->p;
        double b = c_product(c);
        if (c->percent) b *= v;                         /* 100+10% is 110 */
        v = m_add(v, o == '-' ? -b : b);
        c->percent = 0;
    }
    --c->depth;
    return v;
}

/* 0 or why it did not work */
static const char* calc_run(CALC* c, const char* s, double* out)
{
    c->p = s; c->err = 0; c->depth = 0; c->percent = 0;
    double v = c_sum(c);
    c_skip(c);
    if (!c->err && *c->p) c->err = *c->p == ')' ? "괄호를 확인하세요" : "식을 확인하세요";
    if (!c->err && m_bad(v)) c->err = "너무 큰 수입니다";
    if (!c->err) *out = v == 0 ? 0 : v;
    return c->err;
}
#endif
