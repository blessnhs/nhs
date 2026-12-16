/*
 * js_engine.c - Self-contained Freestanding JavaScript + DOM Interpreter
 *
 * Compiles cleanly both as:
 *   1. Windows 64-bit freestanding PE object (clang -target x86_64-unknown-windows -ffreestanding)
 *   2. Native Linux ELF unit-test object (gcc -O2)
 */

#include "js_engine.h"

#if defined(_WIN32) && !defined(JS_HOST_TEST)
typedef unsigned long long size_t;
#define JS_DLLIMP __declspec(dllimport)
JS_DLLIMP void*  malloc(size_t sz);
JS_DLLIMP void*  calloc(size_t n, size_t sz);
JS_DLLIMP void   free(void* p);
JS_DLLIMP void*  memcpy(void* d, const void* s, size_t n);
JS_DLLIMP void*  memset(void* d, int v, size_t n);
JS_DLLIMP size_t strlen(const char* s);
JS_DLLIMP int    strcmp(const char* a, const char* b);
JS_DLLIMP int    snprintf(char* buf, size_t cap, const char* fmt, ...);
#else
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#endif

/* ============================================================================
 * Freestanding Math & String Helpers (Zero libm Dependency)
 * ============================================================================ */
static int js_isspace(int c) { return (c == ' ' || c == '\t' || c == '\r' || c == '\n'); }
static int js_isdigit(int c) { return (c >= '0' && c <= '9'); }
static int js_isalpha(int c) { return ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$'); }
static int js_isalnum(int c) { return js_isalpha(c) || js_isdigit(c); }
static int js_tolower(int c) { return (c >= 'A' && c <= 'Z') ? (c + 32) : c; }
static int js_toupper(int c) { return (c >= 'a' && c <= 'z') ? (c - 32) : c; }

static void js_scopy(char* dst, const char* src, int cap)
{
    if (!dst || cap <= 0) return;
    if (!src) { dst[0] = '\0'; return; }
    int i = 0;
    while (i < cap - 1 && src[i]) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

static void js_scat(char* dst, const char* src, int cap)
{
    if (!dst || !src || cap <= 0) return;
    int i = (int)strlen(dst);
    int j = 0;
    while (i < cap - 1 && src[j]) dst[i++] = src[j++];
    dst[i] = '\0';
}

static double js_nan(void)
{
    volatile double z = 0.0;
    return z / z;
}

static int js_isnan(double x)
{
    return (x != x);
}

static double js_abs(double x)
{
    return (x < 0.0) ? -x : x;
}

static double js_floor(double x)
{
    if (js_isnan(x)) return x;
    if (x > 9007199254740992.0 || x < -9007199254740992.0) return x;
    long long i = (long long)x;
    return ((double)i > x) ? (double)(i - 1) : (double)i;
}

static double js_ceil(double x)
{
    if (js_isnan(x)) return x;
    if (x > 9007199254740992.0 || x < -9007199254740992.0) return x;
    long long i = (long long)x;
    return ((double)i < x) ? (double)(i + 1) : (double)i;
}

static double js_round(double x)
{
    return js_floor(x + 0.5);
}

static double js_fmod(double a, double b)
{
    if (b == 0.0 || js_isnan(a) || js_isnan(b)) return js_nan();
    double q = a / b;
    long long qi = (long long)q;
    return a - (double)qi * b;
}

static double js_sqrt(double x)
{
    if (x < 0.0 || js_isnan(x)) return js_nan();
    if (x == 0.0) return 0.0;
    double g = (x > 1.0) ? x * 0.5 : 1.0;
    for (int i = 0; i < 32; i++) g = 0.5 * (g + x / g);
    return g;
}

static double js_pow(double base, double exp)
{
    if (exp == 0.0) return 1.0;
    long long ie = (long long)exp;
    if ((double)ie == exp && ie >= -1024 && ie <= 1024)
    {
        int neg = (ie < 0);
        if (neg) ie = -ie;
        double r = 1.0, b = base;
        while (ie > 0)
        {
            if (ie & 1) r *= b;
            b *= b;
            ie >>= 1;
        }
        return neg ? (1.0 / r) : r;
    }
    return base;
}

static double js_parse_num(const char* s, int* ok)
{
    if (ok) *ok = 0;
    if (!s) return js_nan();
    while (js_isspace((unsigned char)*s)) s++;
    if (!*s) return 0.0;
    int neg = 0;
    if (*s == '-') { neg = 1; s++; }
    else if (*s == '+') s++;

    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
    {
        s += 2;
        double v = 0.0;
        int got = 0;
        while (*s)
        {
            int d = -1;
            if (*s >= '0' && *s <= '9') d = *s - '0';
            else if (*s >= 'a' && *s <= 'f') d = 10 + (*s - 'a');
            else if (*s >= 'A' && *s <= 'F') d = 10 + (*s - 'A');
            else break;
            v = v * 16.0 + (double)d;
            got = 1;
            s++;
        }
        if (!got) return js_nan();
        if (ok) *ok = 1;
        return neg ? -v : v;
    }

    double v = 0.0;
    int got = 0;
    while (js_isdigit((unsigned char)*s)) { v = v * 10.0 + (double)(*s - '0'); got = 1; s++; }
    if (*s == '.')
    {
        s++;
        double frac = 0.1;
        while (js_isdigit((unsigned char)*s)) { v += (double)(*s - '0') * frac; frac *= 0.1; got = 1; s++; }
    }
    if (!got) return js_nan();
    if (*s == 'e' || *s == 'E')
    {
        s++;
        int eneg = 0;
        if (*s == '-') { eneg = 1; s++; }
        else if (*s == '+') s++;
        int ev = 0;
        while (js_isdigit((unsigned char)*s) && ev < 300) { ev = ev * 10 + (*s - '0'); s++; }
        double p10 = js_pow(10.0, (double)ev);
        if (eneg) v /= p10; else v *= p10;
    }
    if (ok) *ok = 1;
    return neg ? -v : v;
}

static void js_num_to_str(double x, char* out, int cap)
{
    if (js_isnan(x)) { js_scopy(out, "NaN", cap); return; }
    if (x == 0.0) { js_scopy(out, "0", cap); return; }
    int neg = 0;
    if (x < 0.0) { neg = 1; x = -x; }
    if (x > 1e15) { js_scopy(out, neg ? "-Infinity" : "Infinity", cap); return; }

    long long whole = (long long)x;
    double frac = x - (double)whole;
    if (frac < 1e-9)
    {
        snprintf(out, (size_t)cap, "%s%lld", neg ? "-" : "", whole);
        return;
    }
    long long f6 = (long long)(frac * 1000000.0 + 0.5);
    if (f6 >= 1000000LL) { whole++; f6 = 0; }
    if (f6 == 0)
    {
        snprintf(out, (size_t)cap, "%s%lld", neg ? "-" : "", whole);
        return;
    }
    char fbuf[32];
    snprintf(fbuf, sizeof(fbuf), "%06lld", f6);
    int fl = (int)strlen(fbuf);
    while (fl > 0 && fbuf[fl - 1] == '0') fbuf[--fl] = '\0';
    snprintf(out, (size_t)cap, "%s%lld.%s", neg ? "-" : "", whole, fbuf);
}

/* ============================================================================
 * Value Types & Engine Structures
 * ============================================================================ */
enum {
    JSV_UNDEF = 0,
    JSV_NULL,
    JSV_BOOL,
    JSV_NUM,
    JSV_STR,
    JSV_ARRAY,
    JSV_ELEM,
    JSV_ELEM_STYLE,
    JSV_BUILTIN /* 1=document, 2=window, 3=console, 4=Math, 5=Date, 6=location */
};

typedef struct {
    int    type;
    double num;
    int    idx; /* array index or builtin id */
    char   str[JS_STR_CAP];
} JS_VAL;

typedef struct {
    char   name[40];
    JS_VAL val;
    int    used;
} JS_VAR;

typedef struct {
    char   name[40];
    char   params[8][32];
    int    paramCount;
    char*  body;
    int    bodyLen;
    int    used;
} JS_FUNC;

typedef struct {
    JS_VAL items[JS_MAX_ARR_ITEMS];
    int    len;
    int    used;
} JS_ARR;

typedef struct {
    int  level;
    char text[JS_CONSOLE_LINE];
} JS_CLOG;

typedef struct {
    int          active;
    unsigned int fireTick;
    char         code[256];
} JS_TIMER;

#define JS_MAX_CALL_DEPTH  16
#define JS_MAX_LOCALS      24
#define JS_STEP_LIMIT      45000

typedef struct {
    JS_VAR locals[JS_MAX_LOCALS];
    int    localCount;
} JS_FRAME;

struct JS_ENGINE {
    JS_HOST  host;
    JS_VAR   globals[JS_MAX_VARS];
    JS_FUNC  funcs[JS_MAX_FUNCS];
    JS_ARR   arrays[JS_MAX_ARRAYS];
    JS_CLOG  console[JS_MAX_CONSOLE];
    int      consoleCount;
    JS_TIMER timers[JS_MAX_TIMERS];
    int      scriptsExecuted;
    unsigned int rngState;

    /* Active execution state */
    const char* src;
    int         srcLen;
    int         pos;
    int         steps;
    int         aborted;
    int         sigReturn;
    int         sigBreak;
    int         sigContinue;
    JS_VAL      retVal;

    JS_FRAME    frames[JS_MAX_CALL_DEPTH];
    int         frameDepth;
};

/* ============================================================================
 * Value Helpers
 * ============================================================================ */
static JS_VAL v_undef(void) { JS_VAL v; memset(&v, 0, sizeof(v)); v.type = JSV_UNDEF; return v; }
static JS_VAL v_null(void)  { JS_VAL v; memset(&v, 0, sizeof(v)); v.type = JSV_NULL; return v; }
static JS_VAL v_bool(int b) { JS_VAL v; memset(&v, 0, sizeof(v)); v.type = JSV_BOOL; v.num = b ? 1.0 : 0.0; return v; }
static JS_VAL v_num(double n) { JS_VAL v; memset(&v, 0, sizeof(v)); v.type = JSV_NUM; v.num = n; return v; }
static JS_VAL v_str(const char* s)
{
    JS_VAL v; memset(&v, 0, sizeof(v));
    v.type = JSV_STR;
    js_scopy(v.str, s ? s : "", JS_STR_CAP);
    return v;
}
static JS_VAL v_builtin(int id) { JS_VAL v; memset(&v, 0, sizeof(v)); v.type = JSV_BUILTIN; v.idx = id; return v; }

static int v_truthy(const JS_VAL* v)
{
    if (!v) return 0;
    if (v->type == JSV_UNDEF || v->type == JSV_NULL) return 0;
    if (v->type == JSV_BOOL) return (v->num != 0.0);
    if (v->type == JSV_NUM)  return (!js_isnan(v->num) && v->num != 0.0);
    if (v->type == JSV_STR)  return (v->str[0] != '\0');
    return 1;
}

static double v_tonum(const JS_VAL* v)
{
    if (!v) return js_nan();
    if (v->type == JSV_NUM)   return v->num;
    if (v->type == JSV_BOOL)  return v->num;
    if (v->type == JSV_NULL)  return 0.0;
    if (v->type == JSV_UNDEF) return js_nan();
    if (v->type == JSV_STR)   return js_parse_num(v->str, 0);
    return js_nan();
}

static void v_tostr(JS_ENGINE* js, const JS_VAL* v, char* out, int cap)
{
    if (!v || cap <= 0) { if (out && cap > 0) out[0] = '\0'; return; }
    switch (v->type)
    {
        case JSV_UNDEF: js_scopy(out, "undefined", cap); break;
        case JSV_NULL:  js_scopy(out, "null", cap); break;
        case JSV_BOOL:  js_scopy(out, v->num != 0.0 ? "true" : "false", cap); break;
        case JSV_NUM:   js_num_to_str(v->num, out, cap); break;
        case JSV_STR:   js_scopy(out, v->str, cap); break;
        case JSV_ELEM:  snprintf(out, (size_t)cap, "[HTMLElement #%s]", v->str); break;
        case JSV_ELEM_STYLE: snprintf(out, (size_t)cap, "[CSSStyle #%s]", v->str); break;
        case JSV_ARRAY:
        {
            out[0] = '\0';
            if (js && v->idx >= 0 && v->idx < JS_MAX_ARRAYS && js->arrays[v->idx].used)
            {
                JS_ARR* a = &js->arrays[v->idx];
                for (int i = 0; i < a->len; i++)
                {
                    char tmp[64];
                    v_tostr(js, &a->items[i], tmp, sizeof(tmp));
                    if (i > 0) js_scat(out, ",", cap);
                    js_scat(out, tmp, cap);
                }
            }
            break;
        }
        default: js_scopy(out, "[object]", cap); break;
    }
}

/* ============================================================================
 * Console & Variable Scope Management
 * ============================================================================ */
void js_console_push(JS_ENGINE* js, int level, const char* msg)
{
    if (!js || !msg) return;
    if (js->consoleCount >= JS_MAX_CONSOLE)
    {
        for (int i = 1; i < JS_MAX_CONSOLE; i++) js->console[i - 1] = js->console[i];
        js->consoleCount = JS_MAX_CONSOLE - 1;
    }
    JS_CLOG* cl = &js->console[js->consoleCount++];
    cl->level = level;
    js_scopy(cl->text, msg, JS_CONSOLE_LINE);
    if (js->host.on_console) js->host.on_console(js->host.userCtx, level, cl->text);
}

int js_console_count(const JS_ENGINE* js) { return js ? js->consoleCount : 0; }

const char* js_console_line(const JS_ENGINE* js, int idx, int* outLevel)
{
    if (!js || idx < 0 || idx >= js->consoleCount) return "";
    if (outLevel) *outLevel = js->console[idx].level;
    return js->console[idx].text;
}

void js_console_clear(JS_ENGINE* js) { if (js) js->consoleCount = 0; }
int  js_scripts_executed(const JS_ENGINE* js) { return js ? js->scriptsExecuted : 0; }
int  js_has_pending_timers(const JS_ENGINE* js)
{
    if (!js) return 0;
    for (int i = 0; i < JS_MAX_TIMERS; i++) if (js->timers[i].active) return 1;
    return 0;
}

static JS_VAR* var_find(JS_ENGINE* js, const char* name, int localOnly)
{
    if (js->frameDepth > 0)
    {
        JS_FRAME* fr = &js->frames[js->frameDepth - 1];
        for (int i = 0; i < fr->localCount; i++)
            if (strcmp(fr->locals[i].name, name) == 0) return &fr->locals[i];
    }
    if (localOnly) return 0;
    for (int i = 0; i < JS_MAX_VARS; i++)
        if (js->globals[i].used && strcmp(js->globals[i].name, name) == 0) return &js->globals[i];
    return 0;
}

static JS_VAR* var_set(JS_ENGINE* js, const char* name, JS_VAL val, int declareLocal)
{
    if (declareLocal && js->frameDepth > 0)
    {
        JS_FRAME* fr = &js->frames[js->frameDepth - 1];
        for (int i = 0; i < fr->localCount; i++)
            if (strcmp(fr->locals[i].name, name) == 0) { fr->locals[i].val = val; return &fr->locals[i]; }
        if (fr->localCount < JS_MAX_LOCALS)
        {
            JS_VAR* v = &fr->locals[fr->localCount++];
            v->used = 1;
            js_scopy(v->name, name, sizeof(v->name));
            v->val = val;
            return v;
        }
    }
    JS_VAR* existing = var_find(js, name, 0);
    if (existing) { existing->val = val; return existing; }
    for (int i = 0; i < JS_MAX_VARS; i++)
    {
        if (!js->globals[i].used)
        {
            js->globals[i].used = 1;
            js_scopy(js->globals[i].name, name, sizeof(js->globals[i].name));
            js->globals[i].val = val;
            return &js->globals[i];
        }
    }
    return 0;
}

static JS_FUNC* func_find(JS_ENGINE* js, const char* name)
{
    for (int i = 0; i < JS_MAX_FUNCS; i++)
        if (js->funcs[i].used && strcmp(js->funcs[i].name, name) == 0) return &js->funcs[i];
    return 0;
}

static int arr_alloc(JS_ENGINE* js)
{
    for (int i = 0; i < JS_MAX_ARRAYS; i++)
    {
        if (!js->arrays[i].used)
        {
            memset(&js->arrays[i], 0, sizeof(JS_ARR));
            js->arrays[i].used = 1;
            return i;
        }
    }
    return -1;
}

/* ============================================================================
 * Lexer Helpers
 * ============================================================================ */
static void skip_ws(JS_ENGINE* js)
{
    while (js->pos < js->srcLen)
    {
        char c = js->src[js->pos];
        if (js_isspace((unsigned char)c)) { js->pos++; continue; }
        if (c == '/' && js->pos + 1 < js->srcLen && js->src[js->pos + 1] == '/')
        {
            js->pos += 2;
            while (js->pos < js->srcLen && js->src[js->pos] != '\n') js->pos++;
            continue;
        }
        if (c == '/' && js->pos + 1 < js->srcLen && js->src[js->pos + 1] == '*')
        {
            js->pos += 2;
            while (js->pos + 1 < js->srcLen && !(js->src[js->pos] == '*' && js->src[js->pos + 1] == '/')) js->pos++;
            if (js->pos + 1 < js->srcLen) js->pos += 2;
            continue;
        }
        break;
    }
}

static int peek_ch(JS_ENGINE* js)
{
    skip_ws(js);
    return (js->pos < js->srcLen) ? (unsigned char)js->src[js->pos] : 0;
}

static int match_str(JS_ENGINE* js, const char* s)
{
    skip_ws(js);
    int n = (int)strlen(s);
    if (js->pos + n > js->srcLen) return 0;
    for (int i = 0; i < n; i++) if (js->src[js->pos + i] != s[i]) return 0;
    js->pos += n;
    return 1;
}

static int match_kw(JS_ENGINE* js, const char* kw)
{
    skip_ws(js);
    int n = (int)strlen(kw);
    if (js->pos + n > js->srcLen) return 0;
    for (int i = 0; i < n; i++) if (js->src[js->pos + i] != kw[i]) return 0;
    if (js->pos + n < js->srcLen && js_isalnum((unsigned char)js->src[js->pos + n])) return 0;
    js->pos += n;
    return 1;
}

static int read_ident(JS_ENGINE* js, char* out, int cap)
{
    skip_ws(js);
    if (js->pos >= js->srcLen || !js_isalpha((unsigned char)js->src[js->pos])) return 0;
    int i = 0;
    while (js->pos < js->srcLen && js_isalnum((unsigned char)js->src[js->pos]))
    {
        if (i < cap - 1) out[i++] = js->src[js->pos];
        js->pos++;
    }
    out[i] = '\0';
    return (i > 0);
}

static int read_string(JS_ENGINE* js, char* out, int cap)
{
    skip_ws(js);
    if (js->pos >= js->srcLen) return 0;
    char q = js->src[js->pos];
    if (q != '"' && q != '\'' && q != '`') return 0;
    js->pos++;
    int o = 0;
    while (js->pos < js->srcLen && js->src[js->pos] != q)
    {
        char c = js->src[js->pos++];
        if (c == '\\' && js->pos < js->srcLen)
        {
            char e = js->src[js->pos++];
            if (e == 'n') c = '\n';
            else if (e == 't') c = '\t';
            else if (e == 'r') c = '\r';
            else c = e;
        }
        if (o < cap - 1) out[o++] = c;
    }
    if (js->pos < js->srcLen && js->src[js->pos] == q) js->pos++;
    out[o] = '\0';
    return 1;
}

/* Skip balanced { ... } or ( ... ) or [ ... ] or single statement */
static void skip_balanced(JS_ENGINE* js, char openCh, char closeCh)
{
    skip_ws(js);
    if (js->pos >= js->srcLen || js->src[js->pos] != openCh) return;
    int depth = 0;
    while (js->pos < js->srcLen)
    {
        char c = js->src[js->pos++];
        if (c == '"' || c == '\'' || c == '`')
        {
            char q = c;
            while (js->pos < js->srcLen && js->src[js->pos] != q)
            {
                if (js->src[js->pos] == '\\') js->pos++;
                if (js->pos < js->srcLen) js->pos++;
            }
            if (js->pos < js->srcLen) js->pos++;
            continue;
        }
        if (c == '/' && js->pos < js->srcLen && js->src[js->pos] == '/')
        {
            while (js->pos < js->srcLen && js->src[js->pos] != '\n') js->pos++;
            continue;
        }
        if (c == '/' && js->pos < js->srcLen && js->src[js->pos] == '*')
        {
            js->pos++;
            while (js->pos + 1 < js->srcLen && !(js->src[js->pos] == '*' && js->src[js->pos + 1] == '/')) js->pos++;
            if (js->pos + 1 < js->srcLen) js->pos += 2;
            continue;
        }
        if (c == openCh) depth++;
        else if (c == closeCh) { depth--; if (depth <= 0) return; }
    }
}

static void skip_stmt(JS_ENGINE* js)
{
    skip_ws(js);
    if (js->pos >= js->srcLen) return;
    if (js->src[js->pos] == '{') { skip_balanced(js, '{', '}'); return; }
    if (match_kw(js, "if"))
    {
        skip_balanced(js, '(', ')');
        skip_stmt(js);
        if (match_kw(js, "else")) skip_stmt(js);
        return;
    }
    if (match_kw(js, "while") || match_kw(js, "for"))
    {
        skip_balanced(js, '(', ')');
        skip_stmt(js);
        return;
    }
    int par = 0, brk = 0;
    while (js->pos < js->srcLen)
    {
        char c = js->src[js->pos];
        if (c == '"' || c == '\'' || c == '`')
        {
            char tmp[JS_STR_CAP];
            read_string(js, tmp, sizeof(tmp));
            continue;
        }
        if (c == '(') par++;
        else if (c == ')') { if (par > 0) par--; }
        else if (c == '[') brk++;
        else if (c == ']') { if (brk > 0) brk--; }
        else if (c == ';' && par == 0 && brk == 0) { js->pos++; return; }
        else if (c == '}' && par == 0 && brk == 0) return;
        else if (c == '{' && par == 0 && brk == 0) { skip_balanced(js, '{', '}'); return; }
        js->pos++;
    }
}

/* ============================================================================
 * Forward Declarations for Recursive-Descent Evaluator
 * ============================================================================ */
static JS_VAL eval_expr(JS_ENGINE* js);
static JS_VAL eval_stmt(JS_ENGINE* js);

/* LValue representation for assignment targets: var, obj.prop, arr[idx], elem.prop */
typedef struct {
    int  kind; /* 0=none, 1=var, 2=elem_prop, 3=elem_style, 4=arr_idx, 5=doc_title, 6=loc_href */
    char name[48];
    char prop[48];
    int  arrIdx;
    int  elemIdx;
} JS_LVAL;

static JS_VAL call_user_func(JS_ENGINE* js, JS_FUNC* fn, JS_VAL* args, int argc)
{
    if (!fn || js->frameDepth >= JS_MAX_CALL_DEPTH || js->aborted) return v_undef();
    JS_FRAME* fr = &js->frames[js->frameDepth++];
    memset(fr, 0, sizeof(JS_FRAME));
    for (int i = 0; i < fn->paramCount && i < JS_MAX_LOCALS; i++)
    {
        JS_VAR* lv = &fr->locals[fr->localCount++];
        lv->used = 1;
        js_scopy(lv->name, fn->params[i], sizeof(lv->name));
        lv->val = (i < argc) ? args[i] : v_undef();
    }

    const char* savedSrc = js->src;
    int savedLen = js->srcLen, savedPos = js->pos;
    int savedBreak = js->sigBreak, savedCont = js->sigContinue;
    js->sigReturn = 0; js->sigBreak = 0; js->sigContinue = 0;
    js->retVal = v_undef();

    js->src = fn->body;
    js->srcLen = fn->bodyLen;
    js->pos = 0;

    while (!js->aborted && !js->sigReturn)
    {
        skip_ws(js);
        if (js->pos >= js->srcLen) break;
        eval_stmt(js);
    }

    JS_VAL result = js->sigReturn ? js->retVal : v_undef();
    js->sigReturn = 0;
    js->sigBreak = savedBreak;
    js->sigContinue = savedCont;
    js->src = savedSrc;
    js->srcLen = savedLen;
    js->pos = savedPos;
    js->frameDepth--;
    return result;
}

static JS_VAL call_builtin_method(JS_ENGINE* js, JS_VAL* base, const char* method, JS_VAL* args, int argc)
{
    /* console.log / warn / error / info */
    if (base->type == JSV_BUILTIN && base->idx == 3)
    {
        char line[JS_CONSOLE_LINE];
        line[0] = '\0';
        for (int i = 0; i < argc; i++)
        {
            char tmp[128];
            v_tostr(js, &args[i], tmp, sizeof(tmp));
            if (i > 0) js_scat(line, " ", sizeof(line));
            js_scat(line, tmp, sizeof(line));
        }
        int lvl = 0;
        if (strcmp(method, "warn") == 0) lvl = 1;
        else if (strcmp(method, "error") == 0) lvl = 2;
        js_console_push(js, lvl, line);
        return v_undef();
    }

    /* document.* */
    if (base->type == JSV_BUILTIN && base->idx == 1)
    {
        if (strcmp(method, "write") == 0 || strcmp(method, "writeln") == 0)
        {
            char buf[JS_STR_CAP];
            buf[0] = '\0';
            for (int i = 0; i < argc; i++)
            {
                char tmp[JS_STR_CAP];
                v_tostr(js, &args[i], tmp, sizeof(tmp));
                js_scat(buf, tmp, sizeof(buf));
            }
            if (strcmp(method, "writeln") == 0) js_scat(buf, "\n", sizeof(buf));
            if (js->host.on_doc_write) js->host.on_doc_write(js->host.userCtx, buf);
            return v_undef();
        }
        if (strcmp(method, "getElementById") == 0 || strcmp(method, "querySelector") == 0)
        {
            if (argc < 1) return v_null();
            char id[JS_STR_CAP];
            v_tostr(js, &args[0], id, sizeof(id));
            const char* p = id;
            if (p[0] == '#') p++;
            JS_VAL el;
            memset(&el, 0, sizeof(el));
            el.type = JSV_ELEM;
            js_scopy(el.str, p, JS_STR_CAP);
            return el;
        }
        return v_undef();
    }

    /* Math.* */
    if (base->type == JSV_BUILTIN && base->idx == 4)
    {
        double a = (argc >= 1) ? v_tonum(&args[0]) : 0.0;
        double b = (argc >= 2) ? v_tonum(&args[1]) : 0.0;
        if (strcmp(method, "floor") == 0) return v_num(js_floor(a));
        if (strcmp(method, "ceil") == 0)  return v_num(js_ceil(a));
        if (strcmp(method, "round") == 0) return v_num(js_round(a));
        if (strcmp(method, "abs") == 0)   return v_num(js_abs(a));
        if (strcmp(method, "sqrt") == 0)  return v_num(js_sqrt(a));
        if (strcmp(method, "pow") == 0)   return v_num(js_pow(a, b));
        if (strcmp(method, "min") == 0)
        {
            if (argc == 0) return v_num(0.0);
            double m = v_tonum(&args[0]);
            for (int i = 1; i < argc; i++) { double t = v_tonum(&args[i]); if (t < m) m = t; }
            return v_num(m);
        }
        if (strcmp(method, "max") == 0)
        {
            if (argc == 0) return v_num(0.0);
            double m = v_tonum(&args[0]);
            for (int i = 1; i < argc; i++) { double t = v_tonum(&args[i]); if (t > m) m = t; }
            return v_num(m);
        }
        if (strcmp(method, "random") == 0)
        {
            js->rngState = js->rngState * 1664525U + 1013904223U;
            return v_num((double)(js->rngState & 0x00FFFFFFU) / 16777216.0);
        }
        return v_undef();
    }

    /* Date.now() */
    if (base->type == JSV_BUILTIN && base->idx == 5)
    {
        if (strcmp(method, "now") == 0)
        {
            unsigned int tk = js->host.get_tick ? js->host.get_tick(js->host.userCtx) : 0;
            return v_num((double)tk);
        }
        return v_undef();
    }

    /* Array methods */
    if (base->type == JSV_ARRAY && base->idx >= 0 && base->idx < JS_MAX_ARRAYS && js->arrays[base->idx].used)
    {
        JS_ARR* a = &js->arrays[base->idx];
        if (strcmp(method, "push") == 0)
        {
            for (int i = 0; i < argc && a->len < JS_MAX_ARR_ITEMS; i++)
                a->items[a->len++] = args[i];
            return v_num((double)a->len);
        }
        if (strcmp(method, "pop") == 0)
        {
            if (a->len <= 0) return v_undef();
            return a->items[--a->len];
        }
        if (strcmp(method, "join") == 0)
        {
            char sep[16];
            if (argc >= 1) v_tostr(js, &args[0], sep, sizeof(sep));
            else js_scopy(sep, ",", sizeof(sep));
            char out[JS_STR_CAP]; out[0] = '\0';
            for (int i = 0; i < a->len; i++)
            {
                char tmp[64];
                v_tostr(js, &a->items[i], tmp, sizeof(tmp));
                if (i > 0) js_scat(out, sep, sizeof(out));
                js_scat(out, tmp, sizeof(out));
            }
            return v_str(out);
        }
        return v_undef();
    }

    /* String methods */
    if (base->type == JSV_STR)
    {
        int slen = (int)strlen(base->str);
        if (strcmp(method, "toUpperCase") == 0)
        {
            char out[JS_STR_CAP]; js_scopy(out, base->str, sizeof(out));
            for (int i = 0; out[i]; i++) out[i] = (char)js_toupper((unsigned char)out[i]);
            return v_str(out);
        }
        if (strcmp(method, "toLowerCase") == 0)
        {
            char out[JS_STR_CAP]; js_scopy(out, base->str, sizeof(out));
            for (int i = 0; out[i]; i++) out[i] = (char)js_tolower((unsigned char)out[i]);
            return v_str(out);
        }
        if (strcmp(method, "trim") == 0)
        {
            int st = 0, ed = slen;
            while (st < ed && js_isspace((unsigned char)base->str[st])) st++;
            while (ed > st && js_isspace((unsigned char)base->str[ed - 1])) ed--;
            char out[JS_STR_CAP]; int k = 0;
            for (int i = st; i < ed && k < JS_STR_CAP - 1; i++) out[k++] = base->str[i];
            out[k] = '\0';
            return v_str(out);
        }
        if (strcmp(method, "indexOf") == 0 || strcmp(method, "includes") == 0)
        {
            char sub[JS_STR_CAP];
            if (argc < 1) return (method[0] == 'i' && method[2] == 'c') ? v_bool(0) : v_num(-1.0);
            v_tostr(js, &args[0], sub, sizeof(sub));
            int subl = (int)strlen(sub);
            int found = -1;
            for (int i = 0; i + subl <= slen; i++)
            {
                int ok = 1;
                for (int j = 0; j < subl; j++) if (base->str[i + j] != sub[j]) { ok = 0; break; }
                if (ok) { found = i; break; }
            }
            if (strcmp(method, "includes") == 0) return v_bool(found >= 0);
            return v_num((double)found);
        }
        if (strcmp(method, "substring") == 0 || strcmp(method, "slice") == 0)
        {
            int a = (argc >= 1) ? (int)v_tonum(&args[0]) : 0;
            int b = (argc >= 2) ? (int)v_tonum(&args[1]) : slen;
            if (a < 0) { a = (method[0] == 's' && method[1] == 'l') ? (slen + a) : 0; if (a < 0) a = 0; }
            if (b < 0) { b = (method[0] == 's' && method[1] == 'l') ? (slen + b) : 0; if (b < 0) b = 0; }
            if (a > slen) a = slen;
            if (b > slen) b = slen;
            if (b < a) { int t = a; a = b; b = t; }
            char out[JS_STR_CAP]; int k = 0;
            for (int i = a; i < b && k < JS_STR_CAP - 1; i++) out[k++] = base->str[i];
            out[k] = '\0';
            return v_str(out);
        }
        if (strcmp(method, "replace") == 0 && argc >= 2)
        {
            char pat[128], rep[128];
            v_tostr(js, &args[0], pat, sizeof(pat));
            v_tostr(js, &args[1], rep, sizeof(rep));
            int pl = (int)strlen(pat);
            if (pl <= 0) return *base;
            for (int i = 0; i + pl <= slen; i++)
            {
                int ok = 1;
                for (int j = 0; j < pl; j++) if (base->str[i + j] != pat[j]) { ok = 0; break; }
                if (ok)
                {
                    char out[JS_STR_CAP]; out[0] = '\0';
                    int k = 0;
                    for (int c = 0; c < i && k < JS_STR_CAP - 1; c++) out[k++] = base->str[c];
                    out[k] = '\0';
                    js_scat(out, rep, sizeof(out));
                    js_scat(out, base->str + i + pl, sizeof(out));
                    return v_str(out);
                }
            }
            return *base;
        }
        return v_undef();
    }

    /* Number.toFixed(n) */
    if (base->type == JSV_NUM && strcmp(method, "toFixed") == 0)
    {
        int d = (argc >= 1) ? (int)v_tonum(&args[0]) : 0;
        if (d < 0) d = 0;
        if (d > 6) d = 6;
        double mult = js_pow(10.0, (double)d);
        double rv = js_round(base->num * mult) / mult;
        char buf[64];
        js_num_to_str(rv, buf, sizeof(buf));
        return v_str(buf);
    }

    return v_undef();
}

static JS_VAL call_global_func(JS_ENGINE* js, const char* name, JS_VAL* args, int argc)
{
    if (strcmp(name, "alert") == 0)
    {
        char msg[JS_STR_CAP];
        if (argc >= 1) v_tostr(js, &args[0], msg, sizeof(msg));
        else js_scopy(msg, "", sizeof(msg));
        char clog[JS_CONSOLE_LINE];
        snprintf(clog, sizeof(clog), "[alert] %s", msg);
        js_console_push(js, 1, clog);
        if (js->host.on_alert) js->host.on_alert(js->host.userCtx, msg);
        return v_undef();
    }
    if (strcmp(name, "parseInt") == 0)
    {
        if (argc < 1) return v_num(js_nan());
        char s[JS_STR_CAP]; v_tostr(js, &args[0], s, sizeof(s));
        int ok = 0;
        double v = js_parse_num(s, &ok);
        return ok ? v_num((double)(long long)v) : v_num(js_nan());
    }
    if (strcmp(name, "parseFloat") == 0 || strcmp(name, "Number") == 0)
    {
        if (argc < 1) return v_num(0.0);
        return v_num(v_tonum(&args[0]));
    }
    if (strcmp(name, "String") == 0)
    {
        if (argc < 1) return v_str("");
        char s[JS_STR_CAP]; v_tostr(js, &args[0], s, sizeof(s));
        return v_str(s);
    }
    if (strcmp(name, "Boolean") == 0)
    {
        return v_bool(argc >= 1 ? v_truthy(&args[0]) : 0);
    }
    if (strcmp(name, "isNaN") == 0)
    {
        if (argc < 1) return v_bool(1);
        return v_bool(js_isnan(v_tonum(&args[0])));
    }
    if (strcmp(name, "setTimeout") == 0 && argc >= 1)
    {
        char code[256];
        v_tostr(js, &args[0], code, sizeof(code));
        /* If user passed function name identifier (which resolved to string or undef), call fn() */
        unsigned int delay = (argc >= 2) ? (unsigned int)v_tonum(&args[1]) : 100U;
        if (delay < 30U) delay = 30U;
        unsigned int now = js->host.get_tick ? js->host.get_tick(js->host.userCtx) : 0;
        for (int i = 0; i < JS_MAX_TIMERS; i++)
        {
            if (!js->timers[i].active)
            {
                js->timers[i].active = 1;
                js->timers[i].fireTick = now + delay;
                js_scopy(js->timers[i].code, code, sizeof(js->timers[i].code));
                return v_num((double)(i + 1));
            }
        }
        return v_num(0.0);
    }

    JS_FUNC* fn = func_find(js, name);
    if (fn) return call_user_func(js, fn, args, argc);
    return v_undef();
}

static void lval_write(JS_ENGINE* js, const JS_LVAL* lv, JS_VAL val)
{
    if (!lv || lv->kind == 0) return;
    if (lv->kind == 1)
    {
        var_set(js, lv->name, val, 0);
    }
    else if (lv->kind == 2) /* elem.prop */
    {
        char s[JS_STR_CAP]; v_tostr(js, &val, s, sizeof(s));
        if (js->host.on_elem_set) js->host.on_elem_set(js->host.userCtx, lv->name, lv->prop, s);
    }
    else if (lv->kind == 3) /* elem.style.prop */
    {
        char s[JS_STR_CAP]; v_tostr(js, &val, s, sizeof(s));
        char sp[64]; snprintf(sp, sizeof(sp), "style.%s", lv->prop);
        if (js->host.on_elem_set) js->host.on_elem_set(js->host.userCtx, lv->name, sp, s);
    }
    else if (lv->kind == 4) /* arr[idx] */
    {
        if (lv->arrIdx >= 0 && lv->arrIdx < JS_MAX_ARRAYS && js->arrays[lv->arrIdx].used &&
            lv->elemIdx >= 0 && lv->elemIdx < JS_MAX_ARR_ITEMS)
        {
            JS_ARR* a = &js->arrays[lv->arrIdx];
            a->items[lv->elemIdx] = val;
            if (lv->elemIdx >= a->len) a->len = lv->elemIdx + 1;
        }
    }
    else if (lv->kind == 5) /* document.title */
    {
        char s[JS_STR_CAP]; v_tostr(js, &val, s, sizeof(s));
        if (js->host.on_set_title) js->host.on_set_title(js->host.userCtx, s);
    }
    else if (lv->kind == 6) /* location.href */
    {
        char s[JS_STR_CAP]; v_tostr(js, &val, s, sizeof(s));
        if (js->host.on_navigate) js->host.on_navigate(js->host.userCtx, s);
    }
}

/* ============================================================================
 * Expression Parser & Evaluator
 * ============================================================================ */
static JS_VAL eval_primary(JS_ENGINE* js, JS_LVAL* outLv)
{
    if (outLv) memset(outLv, 0, sizeof(JS_LVAL));
    if (++js->steps > JS_STEP_LIMIT) { js->aborted = 1; return v_undef(); }

    skip_ws(js);
    if (js->pos >= js->srcLen) return v_undef();
    char c = js->src[js->pos];

    /* Parenthesized expression */
    if (c == '(')
    {
        js->pos++;
        JS_VAL v = eval_expr(js);
        match_str(js, ")");
        return v;
    }

    /* Array literal [a, b, c] */
    if (c == '[')
    {
        js->pos++;
        int aid = arr_alloc(js);
        JS_VAL v; memset(&v, 0, sizeof(v));
        v.type = JSV_ARRAY; v.idx = aid;
        while (!js->aborted && peek_ch(js) != ']' && peek_ch(js) != 0)
        {
            JS_VAL item = eval_expr(js);
            if (aid >= 0 && js->arrays[aid].len < JS_MAX_ARR_ITEMS)
                js->arrays[aid].items[js->arrays[aid].len++] = item;
            if (!match_str(js, ",")) break;
        }
        match_str(js, "]");
        return v;
    }

    /* Object literal { k: v } (skip cleanly so real web scripts don't break) */
    if (c == '{')
    {
        skip_balanced(js, '{', '}');
        return v_builtin(0);
    }

    /* String literal */
    if (c == '"' || c == '\'' || c == '`')
    {
        char buf[JS_STR_CAP];
        read_string(js, buf, sizeof(buf));
        return v_str(buf);
    }

    /* Numeric literal */
    if (js_isdigit((unsigned char)c) || (c == '.' && js->pos + 1 < js->srcLen && js_isdigit((unsigned char)js->src[js->pos + 1])))
    {
        char nbuf[64]; int ni = 0;
        if (c == '0' && js->pos + 1 < js->srcLen && (js->src[js->pos + 1] == 'x' || js->src[js->pos + 1] == 'X'))
        {
            nbuf[ni++] = js->src[js->pos++];
            nbuf[ni++] = js->src[js->pos++];
            while (js->pos < js->srcLen && js_isalnum((unsigned char)js->src[js->pos]) && ni < 60)
                nbuf[ni++] = js->src[js->pos++];
        }
        else
        {
            while (js->pos < js->srcLen && (js_isdigit((unsigned char)js->src[js->pos]) || js->src[js->pos] == '.') && ni < 60)
                nbuf[ni++] = js->src[js->pos++];
            if (js->pos < js->srcLen && (js->src[js->pos] == 'e' || js->src[js->pos] == 'E') && ni < 56)
            {
                nbuf[ni++] = js->src[js->pos++];
                if (js->pos < js->srcLen && (js->src[js->pos] == '+' || js->src[js->pos] == '-'))
                    nbuf[ni++] = js->src[js->pos++];
                while (js->pos < js->srcLen && js_isdigit((unsigned char)js->src[js->pos]) && ni < 60)
                    nbuf[ni++] = js->src[js->pos++];
            }
        }
        nbuf[ni] = '\0';
        return v_num(js_parse_num(nbuf, 0));
    }

    /* Anonymous function() { ... } */
    if (match_kw(js, "function"))
    {
        char tmp[40]; read_ident(js, tmp, sizeof(tmp));
        skip_balanced(js, '(', ')');
        skip_balanced(js, '{', '}');
        return v_undef();
    }

    /* new Constructor(...) */
    if (match_kw(js, "new"))
    {
        char cn[40]; read_ident(js, cn, sizeof(cn));
        if (peek_ch(js) == '(') skip_balanced(js, '(', ')');
        if (strcmp(cn, "Date") == 0) return v_builtin(5);
        if (strcmp(cn, "Array") == 0) { JS_VAL v; memset(&v, 0, sizeof(v)); v.type = JSV_ARRAY; v.idx = arr_alloc(js); return v; }
        return v_builtin(0);
    }

    /* Keywords & Identifiers */
    char id[48];
    if (read_ident(js, id, sizeof(id)))
    {
        if (strcmp(id, "true") == 0)      return v_bool(1);
        if (strcmp(id, "false") == 0)     return v_bool(0);
        if (strcmp(id, "null") == 0)      return v_null();
        if (strcmp(id, "undefined") == 0) return v_undef();
        if (strcmp(id, "NaN") == 0)       return v_num(js_nan());
        if (strcmp(id, "document") == 0)  return v_builtin(1);
        if (strcmp(id, "window") == 0)    return v_builtin(2);
        if (strcmp(id, "console") == 0)   return v_builtin(3);
        if (strcmp(id, "Math") == 0)      return v_builtin(4);
        if (strcmp(id, "Date") == 0)      return v_builtin(5);
        if (strcmp(id, "location") == 0)  return v_builtin(6);

        if (outLv) { outLv->kind = 1; js_scopy(outLv->name, id, sizeof(outLv->name)); }

        /* Direct function call: id(args...) */
        if (peek_ch(js) == '(')
        {
            if (outLv) outLv->kind = 0;
            js->pos++;
            JS_VAL args[8]; int argc = 0;
            while (!js->aborted && peek_ch(js) != ')' && peek_ch(js) != 0)
            {
                JS_VAL av = eval_expr(js);
                if (argc < 8) args[argc++] = av;
                if (!match_str(js, ",")) break;
            }
            match_str(js, ")");
            return call_global_func(js, id, args, argc);
        }

        JS_VAR* v = var_find(js, id, 0);
        if (v) return v->val;
        /* If referencing a function by name (e.g. setTimeout(tick, 1000)), return "tick()" */
        if (func_find(js, id))
        {
            char callCode[64];
            snprintf(callCode, sizeof(callCode), "%s();", id);
            return v_str(callCode);
        }
        return v_undef();
    }

    js->pos++; /* skip unrecognized token safely */
    return v_undef();
}

static JS_VAL eval_postfix(JS_ENGINE* js, JS_LVAL* outLv)
{
    JS_LVAL lv;
    memset(&lv, 0, sizeof(lv));
    JS_VAL cur = eval_primary(js, &lv);

    while (!js->aborted)
    {
        int ch = peek_ch(js);
        if (ch == '.')
        {
            js->pos++;
            char prop[48];
            if (!read_ident(js, prop, sizeof(prop))) break;

            /* Method call: cur.prop(args...) */
            if (peek_ch(js) == '(')
            {
                js->pos++;
                JS_VAL args[8]; int argc = 0;
                while (!js->aborted && peek_ch(js) != ')' && peek_ch(js) != 0)
                {
                    JS_VAL av = eval_expr(js);
                    if (argc < 8) args[argc++] = av;
                    if (!match_str(js, ",")) break;
                }
                match_str(js, ")");
                cur = call_builtin_method(js, &cur, prop, args, argc);
                memset(&lv, 0, sizeof(lv));
                continue;
            }

            /* Property access */
            memset(&lv, 0, sizeof(lv));
            if (cur.type == JSV_BUILTIN && cur.idx == 1) /* document.* */
            {
                if (strcmp(prop, "title") == 0)
                {
                    lv.kind = 5;
                    char tbuf[JS_STR_CAP]; tbuf[0] = '\0';
                    if (js->host.on_get_title) js->host.on_get_title(js->host.userCtx, tbuf, sizeof(tbuf));
                    cur = v_str(tbuf);
                }
                else if (strcmp(prop, "location") == 0) cur = v_builtin(6);
                else cur = v_undef();
            }
            else if (cur.type == JSV_BUILTIN && cur.idx == 2) /* window.* */
            {
                if (strcmp(prop, "document") == 0) cur = v_builtin(1);
                else if (strcmp(prop, "location") == 0) cur = v_builtin(6);
                else if (strcmp(prop, "console") == 0) cur = v_builtin(3);
                else cur = v_undef();
            }
            else if (cur.type == JSV_BUILTIN && cur.idx == 6) /* location.* */
            {
                if (strcmp(prop, "href") == 0)
                {
                    lv.kind = 6;
                    char ubuf[JS_STR_CAP]; ubuf[0] = '\0';
                    if (js->host.on_get_url) js->host.on_get_url(js->host.userCtx, ubuf, sizeof(ubuf));
                    cur = v_str(ubuf);
                }
                else cur = v_undef();
            }
            else if (cur.type == JSV_BUILTIN && cur.idx == 4) /* Math.* */
            {
                if (strcmp(prop, "PI") == 0) cur = v_num(3.141592653589793);
                else if (strcmp(prop, "E") == 0) cur = v_num(2.718281828459045);
                else cur = v_undef();
            }
            else if (cur.type == JSV_ELEM)
            {
                if (strcmp(prop, "style") == 0)
                {
                    JS_VAL st; memset(&st, 0, sizeof(st));
                    st.type = JSV_ELEM_STYLE;
                    js_scopy(st.str, cur.str, JS_STR_CAP);
                    cur = st;
                }
                else
                {
                    lv.kind = 2;
                    js_scopy(lv.name, cur.str, sizeof(lv.name));
                    js_scopy(lv.prop, prop, sizeof(lv.prop));
                    char vbuf[JS_STR_CAP]; vbuf[0] = '\0';
                    if (js->host.on_elem_get && js->host.on_elem_get(js->host.userCtx, cur.str, prop, vbuf, sizeof(vbuf)))
                        cur = v_str(vbuf);
                    else
                        cur = v_str("");
                }
            }
            else if (cur.type == JSV_ELEM_STYLE)
            {
                lv.kind = 3;
                js_scopy(lv.name, cur.str, sizeof(lv.name));
                js_scopy(lv.prop, prop, sizeof(lv.prop));
                cur = v_str("");
            }
            else if (cur.type == JSV_STR && strcmp(prop, "length") == 0)
            {
                cur = v_num((double)strlen(cur.str));
            }
            else if (cur.type == JSV_ARRAY && strcmp(prop, "length") == 0)
            {
                int l = (cur.idx >= 0 && cur.idx < JS_MAX_ARRAYS && js->arrays[cur.idx].used) ? js->arrays[cur.idx].len : 0;
                cur = v_num((double)l);
            }
            else cur = v_undef();
        }
        else if (ch == '[')
        {
            js->pos++;
            JS_VAL iv = eval_expr(js);
            match_str(js, "]");
            int idx = (int)v_tonum(&iv);
            memset(&lv, 0, sizeof(lv));
            if (cur.type == JSV_ARRAY && cur.idx >= 0 && cur.idx < JS_MAX_ARRAYS && js->arrays[cur.idx].used)
            {
                lv.kind = 4; lv.arrIdx = cur.idx; lv.elemIdx = idx;
                JS_ARR* a = &js->arrays[cur.idx];
                cur = (idx >= 0 && idx < a->len) ? a->items[idx] : v_undef();
            }
            else if (cur.type == JSV_STR)
            {
                int sl = (int)strlen(cur.str);
                if (idx >= 0 && idx < sl) { char cs[2] = { cur.str[idx], 0 }; cur = v_str(cs); }
                else cur = v_undef();
            }
            else cur = v_undef();
        }
        else if (match_str(js, "++"))
        {
            double old = v_tonum(&cur);
            lval_write(js, &lv, v_num(old + 1.0));
            cur = v_num(old);
            memset(&lv, 0, sizeof(lv));
        }
        else if (match_str(js, "--"))
        {
            double old = v_tonum(&cur);
            lval_write(js, &lv, v_num(old - 1.0));
            cur = v_num(old);
            memset(&lv, 0, sizeof(lv));
        }
        else break;
    }

    if (outLv) *outLv = lv;
    return cur;
}

static JS_VAL eval_unary(JS_ENGINE* js, JS_LVAL* outLv)
{
    if (outLv) memset(outLv, 0, sizeof(JS_LVAL));
    if (match_str(js, "++"))
    {
        JS_LVAL lv; JS_VAL v = eval_postfix(js, &lv);
        JS_VAL nv = v_num(v_tonum(&v) + 1.0);
        lval_write(js, &lv, nv);
        return nv;
    }
    if (match_str(js, "--"))
    {
        JS_LVAL lv; JS_VAL v = eval_postfix(js, &lv);
        JS_VAL nv = v_num(v_tonum(&v) - 1.0);
        lval_write(js, &lv, nv);
        return nv;
    }
    if (match_str(js, "!")) { JS_VAL v = eval_unary(js, 0); return v_bool(!v_truthy(&v)); }
    if (match_str(js, "-")) { JS_VAL v = eval_unary(js, 0); return v_num(-v_tonum(&v)); }
    if (match_str(js, "+")) { JS_VAL v = eval_unary(js, 0); return v_num(v_tonum(&v)); }
    if (match_kw(js, "typeof"))
    {
        JS_VAL v = eval_unary(js, 0);
        if (v.type == JSV_UNDEF) return v_str("undefined");
        if (v.type == JSV_BOOL)  return v_str("boolean");
        if (v.type == JSV_NUM)   return v_str("number");
        if (v.type == JSV_STR)   return v_str("string");
        return v_str("object");
    }
    return eval_postfix(js, outLv);
}

static JS_VAL eval_mul(JS_ENGINE* js, JS_LVAL* outLv)
{
    JS_VAL l = eval_unary(js, outLv);
    while (!js->aborted)
    {
        int op = 0;
        skip_ws(js);
        if (js->pos < js->srcLen)
        {
            char c = js->src[js->pos];
            char n = (js->pos + 1 < js->srcLen) ? js->src[js->pos + 1] : 0;
            if ((c == '*' || c == '/' || c == '%') && n != '=') { op = c; js->pos++; }
        }
        if (!op) break;
        if (outLv) outLv->kind = 0;
        JS_VAL r = eval_unary(js, 0);
        double a = v_tonum(&l), b = v_tonum(&r);
        if (op == '*') l = v_num(a * b);
        else if (op == '/') l = v_num(b != 0.0 ? a / b : js_nan());
        else l = v_num(js_fmod(a, b));
    }
    return l;
}

static JS_VAL eval_add(JS_ENGINE* js, JS_LVAL* outLv)
{
    JS_VAL l = eval_mul(js, outLv);
    while (!js->aborted)
    {
        int op = 0;
        skip_ws(js);
        if (js->pos < js->srcLen)
        {
            char c = js->src[js->pos];
            char n = (js->pos + 1 < js->srcLen) ? js->src[js->pos + 1] : 0;
            if ((c == '+' || c == '-') && n != '=' && n != c) { op = c; js->pos++; }
        }
        if (!op) break;
        if (outLv) outLv->kind = 0;
        JS_VAL r = eval_mul(js, 0);
        if (op == '+' && (l.type == JSV_STR || r.type == JSV_STR))
        {
            char a[JS_STR_CAP], b[JS_STR_CAP];
            v_tostr(js, &l, a, sizeof(a));
            v_tostr(js, &r, b, sizeof(b));
            js_scat(a, b, sizeof(a));
            l = v_str(a);
        }
        else if (op == '+') l = v_num(v_tonum(&l) + v_tonum(&r));
        else l = v_num(v_tonum(&l) - v_tonum(&r));
    }
    return l;
}

static JS_VAL eval_rel(JS_ENGINE* js, JS_LVAL* outLv)
{
    JS_VAL l = eval_add(js, outLv);
    while (!js->aborted)
    {
        int op = 0;
        if (match_str(js, "<=")) op = 1;
        else if (match_str(js, ">=")) op = 2;
        else if (match_str(js, "<"))  op = 3;
        else if (match_str(js, ">"))  op = 4;
        else break;
        if (outLv) outLv->kind = 0;
        JS_VAL r = eval_add(js, 0);
        if (l.type == JSV_STR && r.type == JSV_STR)
        {
            int c = strcmp(l.str, r.str);
            l = v_bool(op == 1 ? c <= 0 : op == 2 ? c >= 0 : op == 3 ? c < 0 : c > 0);
        }
        else
        {
            double a = v_tonum(&l), b = v_tonum(&r);
            l = v_bool(op == 1 ? a <= b : op == 2 ? a >= b : op == 3 ? a < b : a > b);
        }
    }
    return l;
}

static int val_equals(JS_ENGINE* js, const JS_VAL* a, const JS_VAL* b, int strict)
{
    if (strict && a->type != b->type) return 0;
    if ((a->type == JSV_NULL || a->type == JSV_UNDEF) && (b->type == JSV_NULL || b->type == JSV_UNDEF)) return 1;
    if (a->type == JSV_STR && b->type == JSV_STR) return strcmp(a->str, b->str) == 0;
    if (a->type == JSV_BOOL && b->type == JSV_BOOL) return a->num == b->num;
    if (a->type == JSV_NUM || b->type == JSV_NUM || a->type == JSV_BOOL || b->type == JSV_BOOL)
        return v_tonum(a) == v_tonum(b);
    char sa[JS_STR_CAP], sb[JS_STR_CAP];
    v_tostr(js, a, sa, sizeof(sa));
    v_tostr(js, b, sb, sizeof(sb));
    return strcmp(sa, sb) == 0;
}

static JS_VAL eval_eq(JS_ENGINE* js, JS_LVAL* outLv)
{
    JS_VAL l = eval_rel(js, outLv);
    while (!js->aborted)
    {
        int op = 0;
        if (match_str(js, "===")) op = 1;
        else if (match_str(js, "!==")) op = 2;
        else if (match_str(js, "=="))  op = 3;
        else if (match_str(js, "!="))  op = 4;
        else break;
        if (outLv) outLv->kind = 0;
        JS_VAL r = eval_rel(js, 0);
        int eq = val_equals(js, &l, &r, (op == 1 || op == 2));
        l = v_bool((op == 1 || op == 3) ? eq : !eq);
    }
    return l;
}

static JS_VAL eval_and(JS_ENGINE* js, JS_LVAL* outLv)
{
    JS_VAL l = eval_eq(js, outLv);
    while (!js->aborted && match_str(js, "&&"))
    {
        if (outLv) outLv->kind = 0;
        JS_VAL r = eval_eq(js, 0);
        l = v_truthy(&l) ? r : l;
    }
    return l;
}

static JS_VAL eval_or(JS_ENGINE* js, JS_LVAL* outLv)
{
    JS_VAL l = eval_and(js, outLv);
    while (!js->aborted && match_str(js, "||"))
    {
        if (outLv) outLv->kind = 0;
        JS_VAL r = eval_and(js, 0);
        l = v_truthy(&l) ? l : r;
    }
    return l;
}

static JS_VAL eval_assign(JS_ENGINE* js)
{
    JS_LVAL lv;
    memset(&lv, 0, sizeof(lv));
    JS_VAL l = eval_or(js, &lv);

    /* Ternary cond ? a : b */
    if (!js->aborted && match_str(js, "?"))
    {
        JS_VAL a = eval_assign(js);
        match_str(js, ":");
        JS_VAL b = eval_assign(js);
        return v_truthy(&l) ? a : b;
    }

    int aop = 0;
    if (match_str(js, "+=")) aop = 2;
    else if (match_str(js, "-=")) aop = 3;
    else if (match_str(js, "*=")) aop = 4;
    else if (match_str(js, "/=")) aop = 5;
    else if (match_str(js, "%=")) aop = 6;
    else if (peek_ch(js) == '=')
    {
        /* Ensure it's not == or => */
        int p = js->pos;
        if (p + 1 >= js->srcLen || (js->src[p + 1] != '=' && js->src[p + 1] != '>'))
        {
            js->pos++;
            aop = 1;
        }
    }

    if (aop > 0)
    {
        JS_VAL r = eval_assign(js);
        JS_VAL res = r;
        if (aop == 2)
        {
            if (l.type == JSV_STR || r.type == JSV_STR)
            {
                char a[JS_STR_CAP], b[JS_STR_CAP];
                v_tostr(js, &l, a, sizeof(a));
                v_tostr(js, &r, b, sizeof(b));
                js_scat(a, b, sizeof(a));
                res = v_str(a);
            }
            else res = v_num(v_tonum(&l) + v_tonum(&r));
        }
        else if (aop == 3) res = v_num(v_tonum(&l) - v_tonum(&r));
        else if (aop == 4) res = v_num(v_tonum(&l) * v_tonum(&r));
        else if (aop == 5) { double b = v_tonum(&r); res = v_num(b != 0.0 ? v_tonum(&l) / b : js_nan()); }
        else if (aop == 6) res = v_num(js_fmod(v_tonum(&l), v_tonum(&r)));

        lval_write(js, &lv, res);
        return res;
    }
    return l;
}

static JS_VAL eval_expr(JS_ENGINE* js)
{
    return eval_assign(js);
}

/* ============================================================================
 * Statement Evaluator
 * ============================================================================ */
static JS_VAL eval_stmt(JS_ENGINE* js)
{
    if (++js->steps > JS_STEP_LIMIT) { js->aborted = 1; return v_undef(); }
    skip_ws(js);
    if (js->pos >= js->srcLen || js->aborted) return v_undef();

    if (match_str(js, ";")) return v_undef();

    /* Block { ... } */
    if (match_str(js, "{"))
    {
        JS_VAL last = v_undef();
        while (!js->aborted && !js->sigReturn && !js->sigBreak && !js->sigContinue)
        {
            if (peek_ch(js) == '}' || peek_ch(js) == 0) break;
            last = eval_stmt(js);
        }
        if (js->sigReturn || js->sigBreak || js->sigContinue)
        {
            /* Fast-forward to matching '}' */
            int depth = 1;
            while (js->pos < js->srcLen && depth > 0)
            {
                char c = js->src[js->pos++];
                if (c == '"' || c == '\'' || c == '`')
                {
                    char q = c;
                    while (js->pos < js->srcLen && js->src[js->pos] != q) { if (js->src[js->pos] == '\\') js->pos++; if (js->pos < js->srcLen) js->pos++; }
                    if (js->pos < js->srcLen) js->pos++;
                }
                else if (c == '{') depth++;
                else if (c == '}') depth--;
            }
            return last;
        }
        match_str(js, "}");
        return last;
    }

    /* var / let / const */
    if (match_kw(js, "var") || match_kw(js, "let") || match_kw(js, "const"))
    {
        JS_VAL last = v_undef();
        while (!js->aborted)
        {
            char vn[40];
            if (!read_ident(js, vn, sizeof(vn))) break;
            JS_VAL val = v_undef();
            if (match_str(js, "=")) val = eval_expr(js);
            var_set(js, vn, val, 1);
            last = val;
            if (!match_str(js, ",")) break;
        }
        match_str(js, ";");
        return last;
    }

    /* function name(p1, p2) { body } */
    if (match_kw(js, "function"))
    {
        char fnName[40];
        if (!read_ident(js, fnName, sizeof(fnName)))
        {
            skip_balanced(js, '(', ')');
            skip_balanced(js, '{', '}');
            return v_undef();
        }
        JS_FUNC* fn = func_find(js, fnName);
        if (!fn)
        {
            for (int i = 0; i < JS_MAX_FUNCS; i++)
                if (!js->funcs[i].used) { fn = &js->funcs[i]; break; }
        }
        char params[8][32]; int pc = 0;
        if (match_str(js, "("))
        {
            while (peek_ch(js) != ')' && peek_ch(js) != 0)
            {
                char pn[32];
                if (!read_ident(js, pn, sizeof(pn))) break;
                if (pc < 8) js_scopy(params[pc++], pn, 32);
                if (!match_str(js, ",")) break;
            }
            match_str(js, ")");
        }
        skip_ws(js);
        int bodyStart = js->pos;
        skip_balanced(js, '{', '}');
        int bodyEnd = js->pos;
        if (fn && bodyEnd > bodyStart + 1)
        {
            if (fn->body) free(fn->body);
            int blen = bodyEnd - bodyStart - 2; /* strip outer { } */
            if (blen < 0) blen = 0;
            fn->body = (char*)malloc((size_t)blen + 1);
            if (fn->body)
            {
                memcpy(fn->body, js->src + bodyStart + 1, (size_t)blen);
                fn->body[blen] = '\0';
                fn->bodyLen = blen;
                js_scopy(fn->name, fnName, sizeof(fn->name));
                fn->paramCount = pc;
                for (int i = 0; i < pc; i++) js_scopy(fn->params[i], params[i], 32);
                fn->used = 1;
            }
        }
        return v_undef();
    }

    /* if (cond) stmt [else stmt] */
    if (match_kw(js, "if"))
    {
        match_str(js, "(");
        JS_VAL cond = eval_expr(js);
        match_str(js, ")");
        JS_VAL res = v_undef();
        if (v_truthy(&cond))
        {
            res = eval_stmt(js);
            if (!js->sigReturn && !js->sigBreak && !js->sigContinue && match_kw(js, "else"))
                skip_stmt(js);
        }
        else
        {
            skip_stmt(js);
            if (match_kw(js, "else")) res = eval_stmt(js);
        }
        return res;
    }

    /* while (cond) stmt */
    if (match_kw(js, "while"))
    {
        match_str(js, "(");
        int condPos = js->pos;
        JS_VAL last = v_undef();
        int bodyPos = -1, afterPos = -1;
        while (!js->aborted)
        {
            js->pos = condPos;
            JS_VAL cond = eval_expr(js);
            match_str(js, ")");
            if (bodyPos < 0) bodyPos = js->pos;
            if (!v_truthy(&cond))
            {
                if (afterPos >= 0) js->pos = afterPos;
                else skip_stmt(js);
                break;
            }
            js->pos = bodyPos;
            last = eval_stmt(js);
            afterPos = js->pos;
            if (js->sigReturn) break;
            if (js->sigBreak) { js->sigBreak = 0; js->pos = afterPos; break; }
            if (js->sigContinue) js->sigContinue = 0;
        }
        return last;
    }

    /* for (init; cond; step) stmt */
    if (match_kw(js, "for"))
    {
        match_str(js, "(");
        if (peek_ch(js) != ';') eval_stmt(js);
        else match_str(js, ";");

        int condPos = js->pos;
        while (js->pos < js->srcLen && js->src[js->pos] != ';') js->pos++;
        if (js->pos < js->srcLen) js->pos++;

        int stepPos = js->pos;
        int depth = 1;
        while (js->pos < js->srcLen && depth > 0)
        {
            char c = js->src[js->pos++];
            if (c == '(') depth++;
            else if (c == ')') depth--;
        }
        int bodyPos = js->pos;
        skip_stmt(js);
        int afterPos = js->pos;

        JS_VAL last = v_undef();
        while (!js->aborted)
        {
            js->pos = condPos;
            int condOk = 1;
            if (peek_ch(js) != ';')
            {
                JS_VAL cv = eval_expr(js);
                condOk = v_truthy(&cv);
            }
            if (!condOk) break;

            js->pos = bodyPos;
            last = eval_stmt(js);
            if (js->sigReturn) break;
            if (js->sigBreak) { js->sigBreak = 0; break; }
            if (js->sigContinue) js->sigContinue = 0;

            js->pos = stepPos;
            if (peek_ch(js) != ')') eval_expr(js);
        }
        js->pos = afterPos;
        return last;
    }

    /* return [expr]; */
    if (match_kw(js, "return"))
    {
        int ch = peek_ch(js);
        if (ch != ';' && ch != '}' && ch != 0) js->retVal = eval_expr(js);
        else js->retVal = v_undef();
        match_str(js, ";");
        js->sigReturn = 1;
        return js->retVal;
    }

    if (match_kw(js, "break"))    { match_str(js, ";"); js->sigBreak = 1; return v_undef(); }
    if (match_kw(js, "continue")) { match_str(js, ";"); js->sigContinue = 1; return v_undef(); }

    /* try { ... } catch(e) { ... } */
    if (match_kw(js, "try"))
    {
        JS_VAL r = eval_stmt(js);
        if (match_kw(js, "catch"))
        {
            if (peek_ch(js) == '(') skip_balanced(js, '(', ')');
            skip_stmt(js);
        }
        if (match_kw(js, "finally")) eval_stmt(js);
        return r;
    }

    /* Expression statement */
    int before = js->pos;
    JS_VAL v = eval_expr(js);
    match_str(js, ";");
    if (js->pos == before && js->pos < js->srcLen) js->pos++; /* guaranteed forward progress */
    return v;
}

/* ============================================================================
 * Public API Implementation
 * ============================================================================ */
JS_ENGINE* js_create(const JS_HOST* host)
{
    JS_ENGINE* js = (JS_ENGINE*)calloc(1, sizeof(JS_ENGINE));
    if (!js) return 0;
    if (host) js->host = *host;
    js->rngState = 0x13579BDFU;
    return js;
}

void js_reset(JS_ENGINE* js)
{
    if (!js) return;
    for (int i = 0; i < JS_MAX_FUNCS; i++)
    {
        if (js->funcs[i].body) { free(js->funcs[i].body); js->funcs[i].body = 0; }
        js->funcs[i].used = 0;
    }
    memset(js->globals, 0, sizeof(js->globals));
    memset(js->arrays, 0, sizeof(js->arrays));
    memset(js->timers, 0, sizeof(js->timers));
    js->consoleCount = 0;
    js->scriptsExecuted = 0;
    js->frameDepth = 0;
    if (js->host.get_tick) js->rngState ^= (js->host.get_tick(js->host.userCtx) | 1U);
}

void js_destroy(JS_ENGINE* js)
{
    if (!js) return;
    js_reset(js);
    free(js);
}

int js_eval(JS_ENGINE* js, const char* code, int codeLen, char* outResult, int outCap)
{
    if (outResult && outCap > 0) outResult[0] = '\0';
    if (!js || !code || codeLen <= 0) return 1;

    /* Skip massive minified web bundles (> 32 KB) cleanly without stalling */
    if (codeLen > 32768)
    {
        char msg[JS_CONSOLE_LINE];
        snprintf(msg, sizeof(msg), "[JS] Skipped large external/bundle script (%d bytes)", codeLen);
        js_console_push(js, 1, msg);
        return 1;
    }

    const char* savedSrc = js->src;
    int savedLen = js->srcLen, savedPos = js->pos;

    js->src = code;
    js->srcLen = codeLen;
    js->pos = 0;
    js->steps = 0;
    js->aborted = 0;
    js->sigReturn = 0;
    js->sigBreak = 0;
    js->sigContinue = 0;
    js->scriptsExecuted++;

    JS_VAL last = v_undef();
    while (!js->aborted && !js->sigReturn)
    {
        skip_ws(js);
        if (js->pos >= js->srcLen) break;
        last = eval_stmt(js);
    }

    if (js->aborted)
        js_console_push(js, 1, "[JS] Script stopped (step budget exceeded)");

    if (outResult && outCap > 0)
        v_tostr(js, &last, outResult, outCap);

    js->src = savedSrc;
    js->srcLen = savedLen;
    js->pos = savedPos;
    return !js->aborted;
}

int js_tick_timers(JS_ENGINE* js, unsigned int nowMs)
{
    if (!js) return 0;
    int fired = 0;
    for (int i = 0; i < JS_MAX_TIMERS; i++)
    {
        if (js->timers[i].active && (int)(nowMs - js->timers[i].fireTick) >= 0)
        {
            char code[256];
            js_scopy(code, js->timers[i].code, sizeof(code));
            js->timers[i].active = 0;
            js_eval(js, code, (int)strlen(code), 0, 0);
            fired++;
        }
    }
    return fired;
}
