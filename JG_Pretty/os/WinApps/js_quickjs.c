/*
 * js_quickjs.c - Full ES2023 QuickJS Engine + Browser Web APIs + Live DOM + Canvas 2D
 *
 * Implements js_engine.h using bellard/quickjs plus native C bindings for:
 *   - DOM: getElementById, querySelector/All, getElementsByTagName/ClassName,
 *          createElement, appendChild, remove, attributes, classList, style, innerHTML/textContent/value/checked
 *   - Events: Event, CustomEvent, addEventListener, removeEventListener, dispatchEvent, DOMContentLoaded, load
 *   - Canvas 2D: getContext('2d'), fillRect, strokeRect, clearRect, path/arc/bezier/fill/stroke,
 *                transforms, fillText/measureText, createLinearGradient, getImageData/putImageData
 *   - Web APIs: fetch(), XMLHttpRequest, URL, URLSearchParams, TextEncoder, TextDecoder,
 *               atob/btoa, encodeURI/Component, localStorage, sessionStorage, document.cookie,
 *               crypto.getRandomValues/randomUUID, performance.now, navigator, screen, history,
 *               setTimeout, setInterval, requestAnimationFrame, queueMicrotask, Promise jobs
 */

#include "js_engine.h"
#include "web_html5.h"
#include "QuickJS/compat/stdlib.h"
#include "QuickJS/compat/string.h"
#include "QuickJS/compat/stdio.h"
#include "QuickJS/compat/math.h"
#include "QuickJS/src/quickjs.h"
#include "img_decode.h"
#include "utf8_euckr.h"

#define JS_MAX_LISTENERS 64

typedef struct {
    int          active;
    int          isInterval;
    int          isRaf;
    unsigned int intervalMs;
    unsigned int fireAtMs;
    JSValue      cb;
} QJS_TIMER;

typedef struct {
    int     active;
    char    targetId[32]; /* "__window__", "__document__", or element id */
    char    type[24];
    JSValue fn;
} QJS_LISTENER;

typedef struct {
    int   active;
    char  label[32];
    unsigned int startMs;
} QJS_TIME_LABEL;

struct JS_ENGINE {
    JS_HOST        host;
    JSRuntime*     rt;
    JSContext*     ctx;
    char           consoleBuf[JS_MAX_CONSOLE][JS_CONSOLE_LINE];
    int            consoleLvl[JS_MAX_CONSOLE];
    int            consoleCount;
    int            scriptsExec;
    QJS_TIMER      timers[JS_MAX_TIMERS];
    QJS_LISTENER   listeners[JS_MAX_LISTENERS];
    QJS_TIME_LABEL timeLabels[8];
    unsigned int   startTickMs;
    unsigned int   evalDeadlineMs;
    unsigned int   busyTickMs;          /* start of the run, then the last call of on_busy */
    unsigned int   runStartMs;
    int            runWork;             /* left, see JS_RUN_WORK */
    int            hasDeadline;
    int            runaway;             /* a script of this page was stopped */
    unsigned int   rngState;
    int            dirtyRepaint;
    int            domMode;             /* js_dom.h is in use */
};

static JSClassID g_ctx2dClassId = 0;

/* How long one script, event or timer may run: it is stopped when it used up both the time and the work (calls of
 * the interrupt handler). Pages calculate: signing in to Naver takes work 5000, which is 2 seconds on a fast PC and
 * over a minute in an emulator. A page that was stopped once gets little from then on, or it could hold up the
 * browser again and again. */
#define JS_RUN_MS       20000U
#define JS_RUN_WORK     20000
#define JS_RUN_AGAIN_MS 2000U
#define JS_BUSY_MS      700U            /* from here on the user is told, once in this time */

static void qjs_run_begin(JS_ENGINE* js)
{
    js->hasDeadline = (js->host.get_tick != 0);
    if (!js->hasDeadline) return;
    js->runStartMs = js->busyTickMs = js->host.get_tick(js->host.userCtx);
    js->evalDeadlineMs = js->runStartMs + (js->runaway ? JS_RUN_AGAIN_MS : JS_RUN_MS);
    js->runWork = js->runaway ? 0 : JS_RUN_WORK;
}

static int qjs_interrupt_handler(JSRuntime* rt, void* opaque)
{
    (void)rt;
    JS_ENGINE* js = (JS_ENGINE*)opaque;
    if (!js || !js->hasDeadline || !js->host.get_tick) return 0;
    unsigned int now = js->host.get_tick(js->host.userCtx);
    if (js->runWork > 0) js->runWork--;
    if (js->runWork == 0 && (int)(now - js->evalDeadlineMs) >= 0) { js->runaway = 1; return 1; }
    if (js->host.on_busy && now - js->busyTickMs >= JS_BUSY_MS)
    {
        js->busyTickMs = now;
        js->host.on_busy(js->host.userCtx, now - js->runStartMs);
    }
    return 0;
}

static void qjs_scopy(char* dst, const char* src, int cap)
{
    if (!dst || cap <= 0) return;
    int i = 0;
    if (src) { while (src[i] && i < cap - 1) { dst[i] = src[i]; i++; } }
    dst[i] = '\0';
}

static JS_ENGINE* get_eng(JSContext* ctx)
{
    return (JS_ENGINE*)JS_GetContextOpaque(ctx);
}

static void qjs_flush_jobs(JS_ENGINE* js)
{
    if (!js || !js->rt) return;
    JSContext* pctx = 0;
    int guard = 0;
    while (guard++ < 20000)
    {
        int r = JS_ExecutePendingJob(js->rt, &pctx);
        if (r <= 0) break;
    }
}

void js_console_push(JS_ENGINE* js, int level, const char* msg)
{
    if (!js || !msg) return;
    if (js->consoleCount >= JS_MAX_CONSOLE)
    {
        for (int i = 1; i < JS_MAX_CONSOLE; i++)
        {
            memcpy(js->consoleBuf[i - 1], js->consoleBuf[i], JS_CONSOLE_LINE);
            js->consoleLvl[i - 1] = js->consoleLvl[i];
        }
        js->consoleCount = JS_MAX_CONSOLE - 1;
    }
    qjs_scopy(js->consoleBuf[js->consoleCount], msg, JS_CONSOLE_LINE);
    js->consoleLvl[js->consoleCount] = level;
    js->consoleCount++;
    if (js->host.on_console)
        js->host.on_console(js->host.userCtx, level, msg);
}

/* ============================================================================
 * Console / Dialog / Timer / Performance / Crypto / Base64 Natives
 * ============================================================================ */
static JSValue qjs_console_common(JSContext* ctx, int level, int argc, JSValueConst* argv)
{
    JS_ENGINE* js = get_eng(ctx);
    char line[JS_CONSOLE_LINE];
    int o = 0;
    line[0] = '\0';
    for (int i = 0; i < argc && o < JS_CONSOLE_LINE - 2; i++)
    {
        if (i > 0) line[o++] = ' ';
        const char* s = JS_ToCString(ctx, argv[i]);
        if (s)
        {
            for (int k = 0; s[k] && o < JS_CONSOLE_LINE - 1; k++) line[o++] = s[k];
            JS_FreeCString(ctx, s);
        }
    }
    line[o] = '\0';
    js_console_push(js, level, line);
    return JS_UNDEFINED;
}

static JSValue qjs_console_log(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv) { (void)tv; return qjs_console_common(ctx, 0, argc, argv); }
static JSValue qjs_console_warn(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv) { (void)tv; return qjs_console_common(ctx, 1, argc, argv); }
static JSValue qjs_console_error(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv) { (void)tv; return qjs_console_common(ctx, 2, argc, argv); }
static JSValue qjs_console_clear(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv) { (void)tv; (void)argc; (void)argv; js_console_clear(get_eng(ctx)); return JS_UNDEFINED; }
static JSValue qjs_console_assert(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv)
{
    (void)tv;
    if (argc > 0 && JS_ToBool(ctx, argv[0])) return JS_UNDEFINED;
    return qjs_console_common(ctx, 2, argc > 1 ? argc - 1 : 0, argc > 1 ? argv + 1 : argv);
}
static JSValue qjs_console_time(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv)
{
    (void)tv;
    JS_ENGINE* js = get_eng(ctx);
    const char* lbl = (argc > 0) ? JS_ToCString(ctx, argv[0]) : "default";
    unsigned int now = js->host.get_tick ? js->host.get_tick(js->host.userCtx) : 0;
    for (int i = 0; i < 8; i++)
    {
        if (!js->timeLabels[i].active || strcmp(js->timeLabels[i].label, lbl ? lbl : "default") == 0)
        {
            js->timeLabels[i].active = 1;
            qjs_scopy(js->timeLabels[i].label, lbl ? lbl : "default", 32);
            js->timeLabels[i].startMs = now;
            break;
        }
    }
    if (argc > 0 && lbl) JS_FreeCString(ctx, lbl);
    return JS_UNDEFINED;
}
static JSValue qjs_console_time_end(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv)
{
    (void)tv;
    JS_ENGINE* js = get_eng(ctx);
    const char* lbl = (argc > 0) ? JS_ToCString(ctx, argv[0]) : "default";
    unsigned int now = js->host.get_tick ? js->host.get_tick(js->host.userCtx) : 0;
    for (int i = 0; i < 8; i++)
    {
        if (js->timeLabels[i].active && strcmp(js->timeLabels[i].label, lbl ? lbl : "default") == 0)
        {
            char msg[96];
            snprintf(msg, sizeof(msg), "%s: %ums", js->timeLabels[i].label, now - js->timeLabels[i].startMs);
            js_console_push(js, 0, msg);
            js->timeLabels[i].active = 0;
            break;
        }
    }
    if (argc > 0 && lbl) JS_FreeCString(ctx, lbl);
    return JS_UNDEFINED;
}

static JSValue qjs_alert(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv)
{
    (void)tv;
    JS_ENGINE* js = get_eng(ctx);
    const char* s = (argc > 0) ? JS_ToCString(ctx, argv[0]) : "";
    if (js && js->host.on_alert && s) js->host.on_alert(js->host.userCtx, s);
    if (argc > 0 && s) JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

static JSValue qjs_confirm(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv)
{
    (void)tv;
    JS_ENGINE* js = get_eng(ctx);
    const char* s = (argc > 0) ? JS_ToCString(ctx, argv[0]) : "";
    int ok = 1;
    if (js && js->host.on_confirm) ok = js->host.on_confirm(js->host.userCtx, s ? s : "");
    else if (js && js->host.on_alert && s) js->host.on_alert(js->host.userCtx, s);
    if (argc > 0 && s) JS_FreeCString(ctx, s);
    return JS_NewBool(ctx, ok);
}

static JSValue qjs_prompt(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv)
{
    (void)tv;
    JS_ENGINE* js = get_eng(ctx);
    const char* msg = (argc > 0) ? JS_ToCString(ctx, argv[0]) : "";
    const char* def = (argc > 1) ? JS_ToCString(ctx, argv[1]) : "";
    char out[256];
    qjs_scopy(out, def ? def : "", sizeof(out));
    int ok = 1;
    if (js && js->host.on_prompt) ok = js->host.on_prompt(js->host.userCtx, msg ? msg : "", def ? def : "", out, sizeof(out));
    if (argc > 0 && msg) JS_FreeCString(ctx, msg);
    if (argc > 1 && def) JS_FreeCString(ctx, def);
    return ok ? JS_NewString(ctx, out) : JS_NULL;
}

static JSValue qjs_perf_now(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv)
{
    (void)tv; (void)argc; (void)argv;
    JS_ENGINE* js = get_eng(ctx);
    unsigned int now = (js && js->host.get_tick) ? js->host.get_tick(js->host.userCtx) : 0;
    return JS_NewFloat64(ctx, (double)(now - js->startTickMs));
}

static JSValue qjs_rand_bytes(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv)
{
    (void)tv;
    if (argc < 1) return JS_UNDEFINED;
    JS_ENGINE* js = get_eng(ctx);
    size_t byteOff = 0, byteLen = 0, bpe = 0;
    JSValue ab = JS_GetTypedArrayBuffer(ctx, argv[0], &byteOff, &byteLen, &bpe);
    if (JS_IsException(ab)) return ab;
    size_t abSize = 0;
    uint8_t* ptr = JS_GetArrayBuffer(ctx, &abSize, ab);
    if (ptr && byteOff + byteLen <= abSize)
    {
        unsigned int x = js->rngState ^ (js->host.get_tick ? js->host.get_tick(js->host.userCtx) : 0x12345678U);
        if (x == 0) x = 0x9E3779B9U;
        for (size_t i = 0; i < byteLen; i++)
        {
            x ^= x << 13; x ^= x >> 17; x ^= x << 5;
            ptr[byteOff + i] = (uint8_t)(x & 0xFFU);
        }
        js->rngState = x;
    }
    JS_FreeValue(ctx, ab);
    return JS_DupValue(ctx, argv[0]);
}

static JSValue qjs_btoa(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv)
{
    (void)tv;
    static const char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    if (argc < 1) return JS_NewString(ctx, "");
    size_t len = 0;
    const char* s = JS_ToCStringLen(ctx, &len, argv[0]);
    if (!s) return JS_NewString(ctx, "");
    char* out = (char*)malloc((len + 3) * 4 / 3 + 4);
    if (!out) { JS_FreeCString(ctx, s); return JS_NULL; }
    size_t o = 0;
    for (size_t i = 0; i < len; i += 3)
    {
        unsigned int v = ((unsigned int)(unsigned char)s[i]) << 16;
        if (i + 1 < len) v |= ((unsigned int)(unsigned char)s[i + 1]) << 8;
        if (i + 2 < len) v |= (unsigned int)(unsigned char)s[i + 2];
        out[o++] = kB64[(v >> 18) & 63];
        out[o++] = kB64[(v >> 12) & 63];
        out[o++] = (i + 1 < len) ? kB64[(v >> 6) & 63] : '=';
        out[o++] = (i + 2 < len) ? kB64[v & 63] : '=';
    }
    out[o] = '\0';
    JS_FreeCString(ctx, s);
    JSValue res = JS_NewStringLen(ctx, out, o);
    free(out);
    return res;
}

static int b64_val(unsigned char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+' || c == '-') return 62;
    if (c == '/' || c == '_') return 63;
    return -1;
}

static JSValue qjs_atob(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv)
{
    (void)tv;
    if (argc < 1) return JS_NewString(ctx, "");
    size_t len = 0;
    const char* s = JS_ToCStringLen(ctx, &len, argv[0]);
    if (!s) return JS_NewString(ctx, "");
    char* out = (char*)malloc(len + 4);
    if (!out) { JS_FreeCString(ctx, s); return JS_NULL; }
    size_t o = 0;
    unsigned int buf = 0; int bits = 0;
    for (size_t i = 0; i < len; i++)
    {
        unsigned char ch = (unsigned char)s[i];
        if (ch == '=') break;
        int v = b64_val(ch);
        if (v < 0) continue;
        buf = (buf << 6) | (unsigned int)v;
        bits += 6;
        if (bits >= 8) { bits -= 8; out[o++] = (char)((buf >> bits) & 0xFF); }
    }
    out[o] = '\0';
    JS_FreeCString(ctx, s);
    JSValue res = JS_NewStringLen(ctx, out, o);
    free(out);
    return res;
}

static JSValue qjs_add_timer_common(JSContext* ctx, int isInterval, int isRaf, int argc, JSValueConst* argv)
{
    JS_ENGINE* js = get_eng(ctx);
    if (!js || argc < 1) return JS_NewInt32(ctx, 0);
    int delayMs = isRaf ? 16 : 0;
    if (!isRaf && argc >= 2) JS_ToInt32(ctx, &delayMs, argv[1]);
    if (delayMs < (isInterval ? 16 : 0)) delayMs = isInterval ? 16 : 0;
    if (delayMs > 60000) delayMs = 60000;
    unsigned int now = js->host.get_tick ? js->host.get_tick(js->host.userCtx) : 0;
    for (int i = 0; i < JS_MAX_TIMERS; i++)
    {
        if (!js->timers[i].active)
        {
            js->timers[i].active = 1;
            js->timers[i].isInterval = isInterval;
            js->timers[i].isRaf = isRaf;
            js->timers[i].intervalMs = (unsigned int)delayMs;
            js->timers[i].fireAtMs = now + (unsigned int)delayMs;
            js->timers[i].cb = JS_DupValue(ctx, argv[0]);
            return JS_NewInt32(ctx, i + 1);
        }
    }
    return JS_NewInt32(ctx, 0);
}

static JSValue qjs_set_timeout(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv) { (void)tv; return qjs_add_timer_common(ctx, 0, 0, argc, argv); }
static JSValue qjs_set_interval(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv) { (void)tv; return qjs_add_timer_common(ctx, 1, 0, argc, argv); }
static JSValue qjs_raf(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv) { (void)tv; return qjs_add_timer_common(ctx, 0, 1, argc, argv); }
static JSValue qjs_clear_timer(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv)
{
    (void)tv;
    JS_ENGINE* js = get_eng(ctx);
    if (!js || argc < 1) return JS_UNDEFINED;
    int id = 0; JS_ToInt32(ctx, &id, argv[0]);
    if (id >= 1 && id <= JS_MAX_TIMERS && js->timers[id - 1].active)
    {
        JS_FreeValue(ctx, js->timers[id - 1].cb);
        js->timers[id - 1].active = 0;
    }
    return JS_UNDEFINED;
}

/* ============================================================================
 * Navigation, History, Viewport, Storage, Cookie, HTTP Sync Native Bindings
 * ============================================================================ */
static JSValue qjs_doc_write(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv)
{
    (void)tv;
    JS_ENGINE* js = get_eng(ctx);
    if (js && js->host.on_doc_write && argc > 0)
    {
        const char* s = JS_ToCString(ctx, argv[0]);
        if (s) { js->host.on_doc_write(js->host.userCtx, s); js->dirtyRepaint = 1; JS_FreeCString(ctx, s); }
    }
    return JS_UNDEFINED;
}

static JSValue qjs_doc_get_title(JSContext* ctx, JSValueConst tv)
{
    (void)tv;
    JS_ENGINE* js = get_eng(ctx);
    char buf[256]; buf[0] = '\0';
    if (js && js->host.on_get_title) js->host.on_get_title(js->host.userCtx, buf, sizeof(buf));
    return JS_NewString(ctx, buf);
}

static JSValue qjs_doc_set_title(JSContext* ctx, JSValueConst tv, JSValueConst val)
{
    (void)tv;
    JS_ENGINE* js = get_eng(ctx);
    const char* s = JS_ToCString(ctx, val);
    if (js && js->host.on_set_title && s) { js->host.on_set_title(js->host.userCtx, s); js->dirtyRepaint = 1; }
    if (s) JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

static JSValue qjs_loc_get_href(JSContext* ctx, JSValueConst tv)
{
    (void)tv;
    JS_ENGINE* js = get_eng(ctx);
    char buf[768]; buf[0] = '\0';
    if (js && js->host.on_get_url) js->host.on_get_url(js->host.userCtx, buf, sizeof(buf));
    return JS_NewString(ctx, buf);
}

static JSValue qjs_loc_set_href(JSContext* ctx, JSValueConst tv, JSValueConst val)
{
    (void)tv;
    JS_ENGINE* js = get_eng(ctx);
    const char* s = JS_ToCString(ctx, val);
    if (js && js->host.on_navigate && s) js->host.on_navigate(js->host.userCtx, s);
    if (s) JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

static JSValue qjs_loc_nav_fn(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv)
{
    (void)tv;
    if (argc > 0) return qjs_loc_set_href(ctx, JS_UNDEFINED, argv[0]);
    JS_ENGINE* js = get_eng(ctx);
    char buf[768]; buf[0] = '\0';
    if (js && js->host.on_get_url && js->host.on_navigate)
    {
        js->host.on_get_url(js->host.userCtx, buf, sizeof(buf));
        if (buf[0]) js->host.on_navigate(js->host.userCtx, buf);
    }
    return JS_UNDEFINED;
}

static JSValue qjs_hist_nav(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv, int magic)
{
    (void)tv;
    JS_ENGINE* js = get_eng(ctx);
    int d = magic;
    if (magic == 0 && argc > 0) JS_ToInt32(ctx, &d, argv[0]);
    if (js && js->host.on_history_nav && d != 0) js->host.on_history_nav(js->host.userCtx, d);
    return JS_UNDEFINED;
}

static JSValue qjs_win_viewport_get(JSContext* ctx, JSValueConst tv, int magic)
{
    (void)tv;
    JS_ENGINE* js = get_eng(ctx);
    int w = 956, h = 610, sy = 0;
    if (js && js->host.on_viewport) js->host.on_viewport(js->host.userCtx, &w, &h, &sy);
    return JS_NewInt32(ctx, (magic == 0) ? w : (magic == 1 ? h : sy));
}

static JSValue qjs_win_scroll_to(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv, int isBy)
{
    (void)tv;
    JS_ENGINE* js = get_eng(ctx);
    int x = 0, y = 0;
    if (argc >= 2) { JS_ToInt32(ctx, &x, argv[0]); JS_ToInt32(ctx, &y, argv[1]); }
    else if (argc == 1 && JS_IsObject(argv[0]))
    {
        JSValue vy = JS_GetPropertyStr(ctx, argv[0], "top");
        if (!JS_IsUndefined(vy)) JS_ToInt32(ctx, &y, vy);
        JS_FreeValue(ctx, vy);
    }
    if (isBy && js && js->host.on_viewport)
    {
        int w = 0, h = 0, sy = 0;
        js->host.on_viewport(js->host.userCtx, &w, &h, &sy);
        y += sy;
    }
    if (js && js->host.on_scroll_to) { js->host.on_scroll_to(js->host.userCtx, x, y); js->dirtyRepaint = 1; }
    return JS_UNDEFINED;
}

static JSValue qjs_storage_op(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv)
{
    (void)tv;
    JS_ENGINE* js = get_eng(ctx);
    if (!js || !js->host.on_storage || argc < 2) return JS_NULL;
    int isSess = 0, op = 0, idx = 0;
    JS_ToInt32(ctx, &isSess, argv[0]);
    JS_ToInt32(ctx, &op, argv[1]);
    size_t n = 0; char* out = 0; int outLen = 0;
    const char* key = (argc > 2 && !JS_IsNull(argv[2]) && !JS_IsUndefined(argv[2])) ? JS_ToCString(ctx, argv[2]) : 0;
    const char* val = (argc > 3 && !JS_IsNull(argv[3]) && !JS_IsUndefined(argv[3])) ? JS_ToCStringLen(ctx, &n, argv[3]) : 0;
    if (argc > 4) JS_ToInt32(ctx, &idx, argv[4]);
    int ok = js->host.on_storage(js->host.userCtx, isSess, op, key ? key : "", val ? val : "", (int)n, idx, &out, &outLen);
    if (key) JS_FreeCString(ctx, key);
    if (val) JS_FreeCString(ctx, val);
    if (op == 5) return JS_NewInt32(ctx, ok); /* length */
    if (!out) return ok ? JS_TRUE : JS_NULL;
    JSValue r = JS_NewStringLen(ctx, out, (size_t)outLen);
    free(out);
    return r;
}

static JSValue qjs_doc_get_cookie(JSContext* ctx, JSValueConst tv)
{
    (void)tv;
    JS_ENGINE* js = get_eng(ctx);
    static char out[16384]; out[0] = '\0';
    if (js && js->host.on_cookie) js->host.on_cookie(js->host.userCtx, 0, "", out, sizeof(out));
    return JS_NewString(ctx, out);
}

static JSValue qjs_doc_set_cookie(JSContext* ctx, JSValueConst tv, JSValueConst val)
{
    (void)tv;
    JS_ENGINE* js = get_eng(ctx);
    const char* s = JS_ToCString(ctx, val);
    if (js && js->host.on_cookie && s) js->host.on_cookie(js->host.userCtx, 1, s, 0, 0);
    if (s) JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

static JSValue qjs_http_sync(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv)
{
    (void)tv;
    JS_ENGINE* js = get_eng(ctx);
    JSValue res = JS_NewObject(ctx);
    if (!js || !js->host.on_http_request || argc < 2)
    {
        JS_SetPropertyStr(ctx, res, "status", JS_NewInt32(ctx, 0));
        JS_SetPropertyStr(ctx, res, "headers", JS_NewString(ctx, ""));
        JS_SetPropertyStr(ctx, res, "body", JS_NewString(ctx, ""));
        JS_SetPropertyStr(ctx, res, "ok", JS_NewBool(ctx, 0));
        return res;
    }
    const char* method = JS_ToCString(ctx, argv[0]);
    const char* url    = JS_ToCString(ctx, argv[1]);
    const char* hdrs   = (argc > 2 && JS_IsString(argv[2])) ? JS_ToCString(ctx, argv[2]) : 0;
    const char* body   = (argc > 3 && JS_IsString(argv[3])) ? JS_ToCString(ctx, argv[3]) : 0;

    int status = 0, outLen = 0;
    static char outHdrs[8192]; outHdrs[0] = '\0';
    char* outBody = 0;
    int ok = js->host.on_http_request(js->host.userCtx, method ? method : "GET", url ? url : "",
                                      hdrs ? hdrs : "", body ? body : "",
                                      &status, outHdrs, sizeof(outHdrs), &outBody, &outLen);
    if (method) JS_FreeCString(ctx, method);
    if (url)    JS_FreeCString(ctx, url);
    if (hdrs)   JS_FreeCString(ctx, hdrs);
    if (body)   JS_FreeCString(ctx, body);

    JS_SetPropertyStr(ctx, res, "ok", JS_NewBool(ctx, ok && status >= 200 && status < 300));
    JS_SetPropertyStr(ctx, res, "status", JS_NewInt32(ctx, status));
    JS_SetPropertyStr(ctx, res, "headers", JS_NewString(ctx, outHdrs));
    if (outBody && outLen > 0)
        JS_SetPropertyStr(ctx, res, "body", JS_NewStringLen(ctx, outBody, (size_t)outLen));
    else
        JS_SetPropertyStr(ctx, res, "body", JS_NewString(ctx, ""));
    if (outBody) free(outBody);
    return res;
}

/* ============================================================================
 * CanvasRenderingContext2D Binding (Native WEB_CANVAS*)
 * ============================================================================ */
typedef struct {
    WEB_CANVAS* cv;
    char        elemId[32];
} QJS_CTX2D;

static void qjs_ctx2d_finalizer(JSRuntime* rt, JSValue val)
{
    (void)rt;
    QJS_CTX2D* d = (QJS_CTX2D*)JS_GetOpaque(val, g_ctx2dClassId);
    if (d) free(d);
}

static QJS_CTX2D* get_c2d(JSContext* ctx, JSValueConst this_val, JS_ENGINE** outJs)
{
    if (outJs) *outJs = get_eng(ctx);
    return (QJS_CTX2D*)JS_GetOpaque(this_val, g_ctx2dClassId);
}

static JSValue qjs_c2d_get_color(JSContext* ctx, JSValueConst tv, int isStroke)
{
    QJS_CTX2D* d = get_c2d(ctx, tv, 0);
    if (!d || !d->cv) return JS_NewString(ctx, "#000000");
    unsigned int c = isStroke ? d->cv->state.strokeArgb : d->cv->state.fillArgb;
    char buf[16];
    snprintf(buf, sizeof(buf), "#%02x%02x%02x", (c >> 16) & 255, (c >> 8) & 255, c & 255);
    return JS_NewString(ctx, buf);
}

static JSValue qjs_c2d_set_fill(JSContext* ctx, JSValueConst tv, JSValueConst val)
{
    JS_ENGINE* js = 0; QJS_CTX2D* d = get_c2d(ctx, tv, &js);
    if (!d || !d->cv) return JS_UNDEFINED;
    if (JS_IsObject(val))
    {
        JSValue gflag = JS_GetPropertyStr(ctx, val, "__isGrad");
        if (JS_ToBool(ctx, gflag))
        {
            WEB_GRADIENT* gr = &d->cv->state.fillGrad;
            double v = 0;
            JSValue p;
            p = JS_GetPropertyStr(ctx, val, "x0"); JS_ToFloat64(ctx, &v, p); gr->x0 = (float)v; JS_FreeValue(ctx, p);
            p = JS_GetPropertyStr(ctx, val, "y0"); JS_ToFloat64(ctx, &v, p); gr->y0 = (float)v; JS_FreeValue(ctx, p);
            p = JS_GetPropertyStr(ctx, val, "x1"); JS_ToFloat64(ctx, &v, p); gr->x1 = (float)v; JS_FreeValue(ctx, p);
            p = JS_GetPropertyStr(ctx, val, "y1"); JS_ToFloat64(ctx, &v, p); gr->y1 = (float)v; JS_FreeValue(ctx, p);
            JSValue stops = JS_GetPropertyStr(ctx, val, "_stops");
            JSValue lenV = JS_GetPropertyStr(ctx, stops, "length");
            int cnt = 0; JS_ToInt32(ctx, &cnt, lenV); JS_FreeValue(ctx, lenV);
            if (cnt > WEB_CANVAS_MAX_STOPS) cnt = WEB_CANVAS_MAX_STOPS;
            gr->stopCount = 0;
            for (int i = 0; i < cnt; i++)
            {
                JSValue st = JS_GetPropertyUint32(ctx, stops, (uint32_t)i);
                JSValue ov = JS_GetPropertyStr(ctx, st, "offset");
                JSValue cv = JS_GetPropertyStr(ctx, st, "color");
                double off = 0; JS_ToFloat64(ctx, &off, ov);
                const char* cs = JS_ToCString(ctx, cv);
                unsigned int argb = 0xFF000000U;
                if (cs) { web_parse_color_argb(cs, &argb); JS_FreeCString(ctx, cs); }
                gr->stops[gr->stopCount].offset = (float)off;
                gr->stops[gr->stopCount].argb = argb;
                gr->stopCount++;
                JS_FreeValue(ctx, ov); JS_FreeValue(ctx, cv); JS_FreeValue(ctx, st);
            }
            gr->active = 1;
            JS_FreeValue(ctx, stops);
            JS_FreeValue(ctx, gflag);
            return JS_UNDEFINED;
        }
        JS_FreeValue(ctx, gflag);
    }
    const char* s = JS_ToCString(ctx, val);
    if (s)
    {
        d->cv->state.fillGrad.active = 0;
        unsigned int col = 0xFF000000U;
        if (web_parse_color_argb(s, &col)) d->cv->state.fillArgb = col;
        JS_FreeCString(ctx, s);
    }
    return JS_UNDEFINED;
}

static JSValue qjs_c2d_set_stroke(JSContext* ctx, JSValueConst tv, JSValueConst val)
{
    QJS_CTX2D* d = get_c2d(ctx, tv, 0);
    if (!d || !d->cv) return JS_UNDEFINED;
    const char* s = JS_ToCString(ctx, val);
    if (s)
    {
        unsigned int col = 0xFF000000U;
        if (web_parse_color_argb(s, &col)) d->cv->state.strokeArgb = col;
        JS_FreeCString(ctx, s);
    }
    return JS_UNDEFINED;
}

static JSValue qjs_c2d_set_num(JSContext* ctx, JSValueConst tv, JSValueConst val, int magic)
{
    QJS_CTX2D* d = get_c2d(ctx, tv, 0);
    if (!d || !d->cv) return JS_UNDEFINED;
    double v = 1.0; JS_ToFloat64(ctx, &v, val);
    if (magic == 0) d->cv->state.lineWidth = (v > 0.0) ? (float)v : 1.0f;
    else if (magic == 1) d->cv->state.globalAlpha = (v < 0.0) ? 0.0f : (v > 1.0 ? 1.0f : (float)v);
    return JS_UNDEFINED;
}

static JSValue qjs_c2d_get_num(JSContext* ctx, JSValueConst tv, int magic)
{
    QJS_CTX2D* d = get_c2d(ctx, tv, 0);
    if (!d || !d->cv) return JS_NewFloat64(ctx, 1.0);
    return JS_NewFloat64(ctx, (magic == 0) ? d->cv->state.lineWidth : d->cv->state.globalAlpha);
}

static JSValue qjs_c2d_set_str(JSContext* ctx, JSValueConst tv, JSValueConst val, int magic)
{
    QJS_CTX2D* d = get_c2d(ctx, tv, 0);
    if (!d || !d->cv) return JS_UNDEFINED;
    const char* s = JS_ToCString(ctx, val);
    if (!s) return JS_UNDEFINED;
    if (magic == 0) /* font e.g. "bold 18px sans-serif" */
    {
        for (const char* p = s; *p; p++)
        {
            if (*p >= '0' && *p <= '9')
            {
                int px = atoi(p);
                if (px >= 6 && px <= 120) { d->cv->state.fontPx = (float)px; break; }
            }
        }
    }
    else if (magic == 1) /* textAlign */
    {
        if (strcmp(s, "center") == 0) d->cv->state.textAlign = 1;
        else if (strcmp(s, "right") == 0 || strcmp(s, "end") == 0) d->cv->state.textAlign = 2;
        else d->cv->state.textAlign = 0;
    }
    else if (magic == 2) /* textBaseline */
    {
        if (strcmp(s, "top") == 0 || strcmp(s, "hanging") == 0) d->cv->state.textBaseline = 1;
        else if (strcmp(s, "middle") == 0) d->cv->state.textBaseline = 2;
        else d->cv->state.textBaseline = 0;
    }
    JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

static double jnum(JSContext* ctx, JSValueConst* argv, int idx, double defVal)
{
    double v = defVal;
    JS_ToFloat64(ctx, &v, argv[idx]);
    return v;
}

static JSValue qjs_c2d_call(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv, int op)
{
    JS_ENGINE* js = 0; QJS_CTX2D* d = get_c2d(ctx, tv, &js);
    if (!d || !d->cv) return JS_UNDEFINED;
    WEB_CANVAS* cv = d->cv;
    switch (op)
    {
        case 1: web_ctx_save(cv); break;
        case 2: web_ctx_restore(cv); break;
        case 3: if (argc >= 2) web_ctx_translate(cv, (float)jnum(ctx,argv,0,0), (float)jnum(ctx,argv,1,0)); break;
        case 4: if (argc >= 2) web_ctx_scale(cv, (float)jnum(ctx,argv,0,1), (float)jnum(ctx,argv,1,1)); break;
        case 5: if (argc >= 1) web_ctx_rotate(cv, (float)jnum(ctx,argv,0,0)); break;
        case 6: if (argc >= 6) web_ctx_set_transform(cv, (float)jnum(ctx,argv,0,1),(float)jnum(ctx,argv,1,0),(float)jnum(ctx,argv,2,0),(float)jnum(ctx,argv,3,1),(float)jnum(ctx,argv,4,0),(float)jnum(ctx,argv,5,0)); break;
        case 7: web_ctx_set_transform(cv, 1,0,0,1,0,0); break;
        case 10: if (argc >= 4) { web_ctx_clear_rect(cv, (float)jnum(ctx,argv,0,0),(float)jnum(ctx,argv,1,0),(float)jnum(ctx,argv,2,0),(float)jnum(ctx,argv,3,0)); js->dirtyRepaint = 1; } break;
        case 11: if (argc >= 4) { web_ctx_fill_rect(cv, (float)jnum(ctx,argv,0,0),(float)jnum(ctx,argv,1,0),(float)jnum(ctx,argv,2,0),(float)jnum(ctx,argv,3,0)); js->dirtyRepaint = 1; } break;
        case 12: if (argc >= 4) { web_ctx_stroke_rect(cv, (float)jnum(ctx,argv,0,0),(float)jnum(ctx,argv,1,0),(float)jnum(ctx,argv,2,0),(float)jnum(ctx,argv,3,0)); js->dirtyRepaint = 1; } break;
        case 20: web_ctx_begin_path(cv); break;
        case 21: web_ctx_close_path(cv); break;
        case 22: if (argc >= 2) web_ctx_move_to(cv, (float)jnum(ctx,argv,0,0),(float)jnum(ctx,argv,1,0)); break;
        case 23: if (argc >= 2) web_ctx_line_to(cv, (float)jnum(ctx,argv,0,0),(float)jnum(ctx,argv,1,0)); break;
        case 24: if (argc >= 4) web_ctx_rect(cv, (float)jnum(ctx,argv,0,0),(float)jnum(ctx,argv,1,0),(float)jnum(ctx,argv,2,0),(float)jnum(ctx,argv,3,0)); break;
        case 25: if (argc >= 5) web_ctx_arc(cv, (float)jnum(ctx,argv,0,0),(float)jnum(ctx,argv,1,0),(float)jnum(ctx,argv,2,0),(float)jnum(ctx,argv,3,0),(float)jnum(ctx,argv,4,0), (argc>=6 && JS_ToBool(ctx,argv[5]))?1:0); break;
        case 26: if (argc >= 4) web_ctx_quad_to(cv, (float)jnum(ctx,argv,0,0),(float)jnum(ctx,argv,1,0),(float)jnum(ctx,argv,2,0),(float)jnum(ctx,argv,3,0)); break;
        case 27: if (argc >= 6) web_ctx_bezier_to(cv, (float)jnum(ctx,argv,0,0),(float)jnum(ctx,argv,1,0),(float)jnum(ctx,argv,2,0),(float)jnum(ctx,argv,3,0),(float)jnum(ctx,argv,4,0),(float)jnum(ctx,argv,5,0)); break;
        case 28: web_ctx_fill(cv); js->dirtyRepaint = 1; break;
        case 29: web_ctx_stroke(cv); js->dirtyRepaint = 1; break;
        case 30:
        case 31:
            if (argc >= 3)
            {
                const char* s = JS_ToCString(ctx, argv[0]);
                if (s) { web_ctx_fill_text(cv, s, (float)jnum(ctx,argv,1,0), (float)jnum(ctx,argv,2,0), (op == 31)); js->dirtyRepaint = 1; JS_FreeCString(ctx, s); }
            }
            break;
        case 32:
        {
            const char* s = (argc >= 1) ? JS_ToCString(ctx, argv[0]) : "";
            float w = web_ctx_measure_text(cv, s ? s : "");
            if (argc >= 1 && s) JS_FreeCString(ctx, s);
            JSValue m = JS_NewObject(ctx);
            JS_SetPropertyStr(ctx, m, "width", JS_NewFloat64(ctx, (double)w));
            return m;
        }
        case 33: /* createLinearGradient(x0,y0,x1,y1) */
        {
            JSValue gr = JS_Eval(ctx, "(function(x0,y0,x1,y1){return {__isGrad:true,x0:x0,y0:y0,x1:x1,y1:y1,_stops:[],addColorStop:function(o,c){this._stops.push({offset:o,color:c});}};})", 143, "<grad>", JS_EVAL_TYPE_GLOBAL);
            JSValue out = JS_Call(ctx, gr, JS_UNDEFINED, argc >= 4 ? 4 : argc, argv);
            JS_FreeValue(ctx, gr);
            return out;
        }
        case 34: /* createImageData(w,h) */
        case 35: /* getImageData(sx,sy,sw,sh) */
        {
            int sx = 0, sy = 0, sw = cv->w, sh = cv->h;
            if (op == 34 && argc >= 2) { sw = (int)jnum(ctx,argv,0,1); sh = (int)jnum(ctx,argv,1,1); }
            else if (op == 35 && argc >= 4) { sx = (int)jnum(ctx,argv,0,0); sy = (int)jnum(ctx,argv,1,0); sw = (int)jnum(ctx,argv,2,1); sh = (int)jnum(ctx,argv,3,1); }
            if (sw < 1) sw = 1; if (sh < 1) sh = 1; if (sw > 4096) sw = 4096; if (sh > 4096) sh = 4096;
            size_t nb = (size_t)sw * (size_t)sh * 4;
            uint8_t* raw = (uint8_t*)calloc(1, nb);
            if (op == 35 && raw && cv->pixels)
            {
                for (int yy = 0; yy < sh; yy++)
                    for (int xx = 0; xx < sw; xx++)
                    {
                        int px = sx + xx, py = sy + yy;
                        unsigned int argb = (px >= 0 && py >= 0 && px < cv->w && py < cv->h) ? cv->pixels[py * cv->w + px] : 0;
                        size_t off = ((size_t)yy * (size_t)sw + (size_t)xx) * 4;
                        unsigned int al = argb >> 24;
                        if (cv->prem && al && al < 255)
                        {
                            unsigned int r = ((argb >> 16 & 255) * 255 + al / 2) / al, g = ((argb >> 8 & 255) * 255 + al / 2) / al, b = ((argb & 255) * 255 + al / 2) / al;
                            argb = al << 24 | (r > 255 ? 255 : r) << 16 | (g > 255 ? 255 : g) << 8 | (b > 255 ? 255 : b);
                        }
                        raw[off + 0] = (uint8_t)((argb >> 16) & 255);
                        raw[off + 1] = (uint8_t)((argb >> 8) & 255);
                        raw[off + 2] = (uint8_t)(argb & 255);
                        raw[off + 3] = (uint8_t)((argb >> 24) & 255);
                    }
            }
            JSValue ab = JS_NewArrayBufferCopy(ctx, raw ? raw : (const uint8_t*)"\0\0\0\0", raw ? nb : 4);
            if (raw) free(raw);
            JSValue u8cls = JS_Eval(ctx, "Uint8ClampedArray", 17, "<u8c>", JS_EVAL_TYPE_GLOBAL);
            JSValue dataArr = JS_CallConstructor(ctx, u8cls, 1, &ab);
            JS_FreeValue(ctx, u8cls); JS_FreeValue(ctx, ab);
            JSValue imgd = JS_NewObject(ctx);
            JS_SetPropertyStr(ctx, imgd, "width", JS_NewInt32(ctx, sw));
            JS_SetPropertyStr(ctx, imgd, "height", JS_NewInt32(ctx, sh));
            JS_SetPropertyStr(ctx, imgd, "data", dataArr);
            return imgd;
        }
        case 36: /* putImageData(imgData, dx, dy) */
        {
            if (argc < 3 || !JS_IsObject(argv[0]) || !cv->pixels) break;
            int dx = (int)jnum(ctx,argv,1,0), dy = (int)jnum(ctx,argv,2,0);
            JSValue vw = JS_GetPropertyStr(ctx, argv[0], "width");
            JSValue vh = JS_GetPropertyStr(ctx, argv[0], "height");
            JSValue vd = JS_GetPropertyStr(ctx, argv[0], "data");
            int sw = 0, sh = 0; JS_ToInt32(ctx, &sw, vw); JS_ToInt32(ctx, &sh, vh);
            size_t bOff = 0, bLen = 0, bpe = 0;
            JSValue ab = JS_GetTypedArrayBuffer(ctx, vd, &bOff, &bLen, &bpe);
            if (!JS_IsException(ab))
            {
                size_t abSz = 0; uint8_t* ptr = JS_GetArrayBuffer(ctx, &abSz, ab);
                if (ptr && bOff + bLen <= abSz)
                {
                    const uint8_t* src = ptr + bOff;
                    for (int yy = 0; yy < sh; yy++)
                        for (int xx = 0; xx < sw; xx++)
                        {
                            size_t off = ((size_t)yy * (size_t)sw + (size_t)xx) * 4;
                            if (off + 3 >= bLen) break;
                            int tx = dx + xx, ty = dy + yy;
                            if (cv->prem && src[off + 3] < 255)
                            {
                                unsigned int al = src[off + 3];
                                if (tx >= 0 && ty >= 0 && tx < cv->w && ty < cv->h) cv->pixels[ty * cv->w + tx] = al << 24 | (src[off] * al + 127) / 255 << 16 | (src[off + 1] * al + 127) / 255 << 8 | (src[off + 2] * al + 127) / 255;
                                continue;
                            }
                            if (tx >= 0 && ty >= 0 && tx < cv->w && ty < cv->h)
                                cv->pixels[ty * cv->w + tx] = ((unsigned int)src[off+3]<<24)|((unsigned int)src[off]<<16)|((unsigned int)src[off+1]<<8)|(unsigned int)src[off+2];
                        }
                    js->dirtyRepaint = 1;
                }
                JS_FreeValue(ctx, ab);
            }
            JS_FreeValue(ctx, vw); JS_FreeValue(ctx, vh); JS_FreeValue(ctx, vd);
            break;
        }
    }
    return JS_UNDEFINED;
}

static JSValue qjs_make_ctx2d(JSContext* ctx, WEB_CANVAS* cv, const char* elemId, JSValueConst canvasObj)
{
    QJS_CTX2D* d = (QJS_CTX2D*)calloc(1, sizeof(QJS_CTX2D));
    if (!d) return JS_NULL;
    d->cv = cv;
    qjs_scopy(d->elemId, elemId ? elemId : "", sizeof(d->elemId));
    JSValue obj = JS_NewObjectClass(ctx, (int)g_ctx2dClassId);
    JS_SetOpaque(obj, d);
    JS_SetPropertyStr(ctx, obj, "canvas", JS_DupValue(ctx, canvasObj));

    JSAtom aFill = JS_NewAtom(ctx, "fillStyle");
    JS_DefinePropertyGetSet(ctx, obj, aFill,
        JS_NewCFunction2(ctx, (JSCFunction*)qjs_c2d_get_color, "get fillStyle", 0, JS_CFUNC_getter_magic, 0),
        JS_NewCFunction2(ctx, (JSCFunction*)qjs_c2d_set_fill, "set fillStyle", 1, JS_CFUNC_setter, 0), JS_PROP_CONFIGURABLE);
    JS_FreeAtom(ctx, aFill);

    JSAtom aStroke = JS_NewAtom(ctx, "strokeStyle");
    JS_DefinePropertyGetSet(ctx, obj, aStroke,
        JS_NewCFunction2(ctx, (JSCFunction*)qjs_c2d_get_color, "get strokeStyle", 0, JS_CFUNC_getter_magic, 1),
        JS_NewCFunction2(ctx, (JSCFunction*)qjs_c2d_set_stroke, "set strokeStyle", 1, JS_CFUNC_setter, 0), JS_PROP_CONFIGURABLE);
    JS_FreeAtom(ctx, aStroke);

    static const char* numProps[2] = { "lineWidth", "globalAlpha" };
    for (int i = 0; i < 2; i++)
    {
        JSAtom a = JS_NewAtom(ctx, numProps[i]);
        JS_DefinePropertyGetSet(ctx, obj, a,
            JS_NewCFunction2(ctx, (JSCFunction*)qjs_c2d_get_num, numProps[i], 0, JS_CFUNC_getter_magic, i),
            JS_NewCFunction2(ctx, (JSCFunction*)qjs_c2d_set_num, numProps[i], 1, JS_CFUNC_setter_magic, i), JS_PROP_CONFIGURABLE);
        JS_FreeAtom(ctx, a);
    }
    static const char* strProps[3] = { "font", "textAlign", "textBaseline" };
    for (int i = 0; i < 3; i++)
    {
        JSAtom a = JS_NewAtom(ctx, strProps[i]);
        JS_DefinePropertyGetSet(ctx, obj, a,
            JS_NewCFunction2(ctx, (JSCFunction*)qjs_c2d_call, strProps[i], 0, JS_CFUNC_generic, 0),
            JS_NewCFunction2(ctx, (JSCFunction*)qjs_c2d_set_str, strProps[i], 1, JS_CFUNC_setter_magic, i), JS_PROP_CONFIGURABLE);
        JS_FreeAtom(ctx, a);
    }

    static const struct { const char* name; int op; int nargs; } kMethods[] = {
        { "save", 1, 0 }, { "restore", 2, 0 }, { "translate", 3, 2 }, { "scale", 4, 2 },
        { "rotate", 5, 1 }, { "setTransform", 6, 6 }, { "resetTransform", 7, 0 },
        { "clearRect", 10, 4 }, { "fillRect", 11, 4 }, { "strokeRect", 12, 4 },
        { "beginPath", 20, 0 }, { "closePath", 21, 0 }, { "moveTo", 22, 2 }, { "lineTo", 23, 2 },
        { "rect", 24, 4 }, { "arc", 25, 6 }, { "quadraticCurveTo", 26, 4 }, { "bezierCurveTo", 27, 6 },
        { "fill", 28, 0 }, { "stroke", 29, 0 },
        { "fillText", 30, 3 }, { "strokeText", 31, 3 }, { "measureText", 32, 1 },
        { "createLinearGradient", 33, 4 }, { "createImageData", 34, 2 },
        { "getImageData", 35, 4 }, { "putImageData", 36, 3 }
    };
    for (int i = 0; i < (int)(sizeof(kMethods) / sizeof(kMethods[0])); i++)
    {
        JS_SetPropertyStr(ctx, obj, kMethods[i].name,
            JS_NewCFunction2(ctx, (JSCFunction*)qjs_c2d_call, kMethods[i].name, kMethods[i].nargs, JS_CFUNC_generic_magic, kMethods[i].op));
    }
    return obj;
}

/* ============================================================================
 * Live DOM Element Wrapper & EventTarget Registry
 * ============================================================================ */
static JSValue qjs_make_elem(JSContext* ctx, const char* id);

static int qjs_register_listener(JS_ENGINE* js, JSContext* ctx, const char* id, const char* type, JSValueConst fn)
{
    if (!js || !id || !type || !JS_IsFunction(ctx, fn)) return 0;
    for (int i = 0; i < JS_MAX_LISTENERS; i++)
    {
        if (!js->listeners[i].active)
        {
            js->listeners[i].active = 1;
            qjs_scopy(js->listeners[i].targetId, id, sizeof(js->listeners[i].targetId));
            qjs_scopy(js->listeners[i].type, type, sizeof(js->listeners[i].type));
            js->listeners[i].fn = JS_DupValue(ctx, fn);
            return 1;
        }
    }
    return 0;
}

static JSValue qjs_ev_add(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv, int targetMagic)
{
    JS_ENGINE* js = get_eng(ctx);
    if (!js || argc < 2) return JS_UNDEFINED;
    const char* evType = JS_ToCString(ctx, argv[0]);
    if (!evType) return JS_UNDEFINED;
    char idBuf[32]; idBuf[0] = '\0';
    if (targetMagic == 1) qjs_scopy(idBuf, "__window__", sizeof(idBuf));
    else if (targetMagic == 2) qjs_scopy(idBuf, "__document__", sizeof(idBuf));
    else
    {
        JSValue vid = JS_GetPropertyStr(ctx, tv, "id");
        const char* s = JS_ToCString(ctx, vid);
        if (s) { qjs_scopy(idBuf, s, sizeof(idBuf)); JS_FreeCString(ctx, s); }
        JS_FreeValue(ctx, vid);
    }
    if (idBuf[0]) qjs_register_listener(js, ctx, idBuf, evType, argv[1]);
    JS_FreeCString(ctx, evType);
    return JS_UNDEFINED;
}

static JSValue qjs_ev_remove(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv, int targetMagic)
{
    (void)tv; (void)targetMagic;
    JS_ENGINE* js = get_eng(ctx);
    if (!js || argc < 2) return JS_UNDEFINED;
    const char* evType = JS_ToCString(ctx, argv[0]);
    if (!evType) return JS_UNDEFINED;
    for (int i = 0; i < JS_MAX_LISTENERS; i++)
    {
        if (js->listeners[i].active && strcmp(js->listeners[i].type, evType) == 0 &&
            JS_VALUE_GET_PTR(js->listeners[i].fn) == JS_VALUE_GET_PTR(argv[1]))
        {
            JS_FreeValue(ctx, js->listeners[i].fn);
            js->listeners[i].active = 0;
        }
    }
    JS_FreeCString(ctx, evType);
    return JS_UNDEFINED;
}

static JSValue qjs_ev_dispatch(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv)
{
    if (argc < 1) return JS_NewBool(ctx, 1);
    JS_ENGINE* js = get_eng(ctx);
    const char* typeStr = 0;
    if (JS_IsObject(argv[0]))
    {
        JSValue vt = JS_GetPropertyStr(ctx, argv[0], "type");
        typeStr = JS_ToCString(ctx, vt);
        JS_FreeValue(ctx, vt);
    }
    else typeStr = JS_ToCString(ctx, argv[0]);
    char idBuf[32]; idBuf[0] = '\0';
    JSValue vid = JS_GetPropertyStr(ctx, tv, "id");
    const char* s = JS_ToCString(ctx, vid);
    if (s) { qjs_scopy(idBuf, s, sizeof(idBuf)); JS_FreeCString(ctx, s); }
    JS_FreeValue(ctx, vid);
    int fired = 0;
    if (js && typeStr && idBuf[0]) fired = js_dispatch_event(js, idBuf, typeStr, 0, 0, 0);
    if (typeStr) JS_FreeCString(ctx, typeStr);
    return JS_NewBool(ctx, fired >= 0);
}

static const char* kElemPropNames[] = {
    "innerHTML", "textContent", "innerText", "value", "checked",
    "disabled", "hidden", "className", "src", "href", "title", "tagName",
    "width", "height"
};

static JSValue qjs_elem_prop_get(JSContext* ctx, JSValueConst tv, int magic)
{
    JS_ENGINE* js = get_eng(ctx);
    JSValue vid = JS_GetPropertyStr(ctx, tv, "id");
    const char* id = JS_ToCString(ctx, vid);
    if (!id || !id[0])
    {
        if (id) JS_FreeCString(ctx, id);
        JS_FreeValue(ctx, vid);
        if (magic <= 2) return JS_GetPropertyStr(ctx, tv, "_pendingText");
        if (magic == 7) return JS_GetPropertyStr(ctx, tv, "_pendingClass");
        return JS_NewString(ctx, "");
    }
    char buf[1024]; buf[0] = '\0';
    int ok = 0;
    if (js && js->host.on_elem_get)
        ok = js->host.on_elem_get(js->host.userCtx, id, kElemPropNames[magic], buf, sizeof(buf));
    JS_FreeCString(ctx, id);
    JS_FreeValue(ctx, vid);
    if (magic == 4 || magic == 5 || magic == 6) return JS_NewBool(ctx, ok && (buf[0] == '1' || strcmp(buf, "true") == 0));
    if (magic == 12 || magic == 13) return JS_NewInt32(ctx, ok ? atoi(buf) : 0);
    return JS_NewString(ctx, ok ? buf : "");
}

static JSValue qjs_elem_prop_set(JSContext* ctx, JSValueConst tv, JSValueConst val, int magic)
{
    JS_ENGINE* js = get_eng(ctx);
    JSValue vid = JS_GetPropertyStr(ctx, tv, "id");
    const char* id = JS_ToCString(ctx, vid);
    const char* sv = 0;
    if (magic == 4 || magic == 5 || magic == 6)
        sv = JS_ToBool(ctx, val) ? "1" : "0";
    else
        sv = JS_ToCString(ctx, val);
    if (!id || !id[0])
    {
        if (sv)
        {
            if (magic <= 2) JS_SetPropertyStr(ctx, tv, "_pendingText", JS_NewString(ctx, sv));
            else if (magic == 7) JS_SetPropertyStr(ctx, tv, "_pendingClass", JS_NewString(ctx, sv));
        }
    }
    else if (js && js->host.on_elem_set && sv)
    {
        js->host.on_elem_set(js->host.userCtx, id, kElemPropNames[magic], sv);
        js->dirtyRepaint = 1;
    }
    if (!(magic == 4 || magic == 5 || magic == 6) && sv) JS_FreeCString(ctx, sv);
    if (id) JS_FreeCString(ctx, id);
    JS_FreeValue(ctx, vid);
    return JS_UNDEFINED;
}

static const char* kStyleProps[] = {
    "color", "backgroundColor", "background", "display",
    "fontWeight", "textDecoration", "textAlign", "borderColor", "width", "height"
};

static JSValue qjs_style_get(JSContext* ctx, JSValueConst tv, int magic)
{
    JS_ENGINE* js = get_eng(ctx);
    JSValue vid = JS_GetPropertyStr(ctx, tv, "_elemId");
    const char* id = JS_ToCString(ctx, vid);
    char propName[48]; snprintf(propName, sizeof(propName), "style.%s", kStyleProps[magic]);
    char buf[128]; buf[0] = '\0';
    int ok = (js && js->host.on_elem_get && id) ? js->host.on_elem_get(js->host.userCtx, id, propName, buf, sizeof(buf)) : 0;
    if (id) JS_FreeCString(ctx, id);
    JS_FreeValue(ctx, vid);
    return JS_NewString(ctx, ok ? buf : "");
}

static JSValue qjs_style_set(JSContext* ctx, JSValueConst tv, JSValueConst val, int magic)
{
    JS_ENGINE* js = get_eng(ctx);
    JSValue vid = JS_GetPropertyStr(ctx, tv, "_elemId");
    const char* id = JS_ToCString(ctx, vid);
    const char* sv = JS_ToCString(ctx, val);
    char propName[48]; snprintf(propName, sizeof(propName), "style.%s", kStyleProps[magic]);
    if (js && js->host.on_elem_set && id && sv)
    {
        js->host.on_elem_set(js->host.userCtx, id, propName, sv);
        js->dirtyRepaint = 1;
    }
    if (sv) JS_FreeCString(ctx, sv);
    if (id) JS_FreeCString(ctx, id);
    JS_FreeValue(ctx, vid);
    return JS_UNDEFINED;
}

static JSValue qjs_elem_attr_op(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv, int op)
{
    JS_ENGINE* js = get_eng(ctx);
    if (!js || !js->host.on_elem_attr || argc < 1) return (op == 3) ? JS_NewBool(ctx, 0) : JS_NULL;
    JSValue vid = JS_GetPropertyStr(ctx, tv, "id");
    const char* id = JS_ToCString(ctx, vid);
    const char* attr = JS_ToCString(ctx, argv[0]);
    const char* sv = (op == 1 && argc > 1) ? JS_ToCString(ctx, argv[1]) : "";
    char out[256]; out[0] = '\0';
    int ok = js->host.on_elem_attr(js->host.userCtx, id ? id : "", op, attr ? attr : "", sv ? sv : "", out, sizeof(out));
    if (op == 1 || op == 2) js->dirtyRepaint = 1;
    if (id) JS_FreeCString(ctx, id);
    if (attr) JS_FreeCString(ctx, attr);
    if (op == 1 && argc > 1 && sv) JS_FreeCString(ctx, sv);
    JS_FreeValue(ctx, vid);
    if (op == 3) return JS_NewBool(ctx, ok);
    if (op == 0) return ok ? JS_NewString(ctx, out) : JS_NULL;
    return JS_UNDEFINED;
}

static JSValue qjs_elem_get_context(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv)
{
    (void)argc; (void)argv;
    JS_ENGINE* js = get_eng(ctx);
    if (!js || !js->host.on_canvas_get) return JS_NULL;
    JSValue vid = JS_GetPropertyStr(ctx, tv, "id");
    const char* id = JS_ToCString(ctx, vid);
    int cw = 0, ch = 0;
    WEB_CANVAS* cv = (WEB_CANVAS*)js->host.on_canvas_get(js->host.userCtx, id ? id : "", &cw, &ch);
    JSValue res = cv ? qjs_make_ctx2d(ctx, cv, id, tv) : JS_NULL;
    if (id) JS_FreeCString(ctx, id);
    JS_FreeValue(ctx, vid);
    return res;
}

static JSValue qjs_elem_append(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv)
{
    if (argc < 1 || !JS_IsObject(argv[0])) return JS_UNDEFINED;
    JS_ENGINE* js = get_eng(ctx);
    if (!js || !js->host.on_dom_create) return JS_DupValue(ctx, argv[0]);

    JSValue pidV = JS_GetPropertyStr(ctx, tv, "id");
    const char* parentId = JS_ToCString(ctx, pidV);
    JSValue tagV = JS_GetPropertyStr(ctx, argv[0], "_pendingTag");
    if (!JS_IsUndefined(tagV))
    {
        const char* tag = JS_ToCString(ctx, tagV);
        char newId[32]; newId[0] = '\0';
        if (tag && js->host.on_dom_create(js->host.userCtx, tag, parentId ? parentId : "body", newId, sizeof(newId)))
        {
            JSValue pTxt = JS_GetPropertyStr(ctx, argv[0], "_pendingText");
            JSValue pId  = JS_GetPropertyStr(ctx, argv[0], "id");
            JSValue pCls = JS_GetPropertyStr(ctx, argv[0], "_pendingClass");
            JSValue pCol = JS_GetPropertyStr(ctx, argv[0], "_pendingColor");
            const char* wantId = JS_IsString(pId) ? JS_ToCString(ctx, pId) : 0;
            if (wantId && wantId[0] && js->host.on_elem_set)
            {
                js->host.on_elem_set(js->host.userCtx, newId, "id", wantId);
                qjs_scopy(newId, wantId, sizeof(newId));
            }
            if (wantId) JS_FreeCString(ctx, wantId);
            JS_SetPropertyStr(ctx, argv[0], "id", JS_NewString(ctx, newId));
            if (JS_IsString(pTxt))
            {
                const char* ts = JS_ToCString(ctx, pTxt);
                if (ts && js->host.on_elem_set) js->host.on_elem_set(js->host.userCtx, newId, "innerHTML", ts);
                if (ts) JS_FreeCString(ctx, ts);
            }
            if (JS_IsString(pCls))
            {
                const char* cs = JS_ToCString(ctx, pCls);
                if (cs && cs[0] && js->host.on_elem_set) js->host.on_elem_set(js->host.userCtx, newId, "className", cs);
                if (cs) JS_FreeCString(ctx, cs);
            }
            if (JS_IsString(pCol))
            {
                const char* col = JS_ToCString(ctx, pCol);
                if (col && col[0] && js->host.on_elem_set) js->host.on_elem_set(js->host.userCtx, newId, "style.color", col);
                if (col) JS_FreeCString(ctx, col);
            }
            JSAtom ap = JS_NewAtom(ctx, "_pendingTag");
            JS_DeleteProperty(ctx, argv[0], ap, 0);
            JS_FreeAtom(ctx, ap);
            JS_FreeValue(ctx, pTxt); JS_FreeValue(ctx, pId); JS_FreeValue(ctx, pCls); JS_FreeValue(ctx, pCol);
            js->dirtyRepaint = 1;
        }
        if (tag) JS_FreeCString(ctx, tag);
    }
    JS_FreeValue(ctx, tagV);
    if (parentId) JS_FreeCString(ctx, parentId);
    JS_FreeValue(ctx, pidV);
    return JS_DupValue(ctx, argv[0]);
}

static JSValue qjs_elem_remove(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv)
{
    (void)argc; (void)argv;
    JS_ENGINE* js = get_eng(ctx);
    JSValue vid = JS_GetPropertyStr(ctx, tv, "id");
    const char* id = JS_ToCString(ctx, vid);
    if (js && js->host.on_dom_remove && id && id[0]) { js->host.on_dom_remove(js->host.userCtx, id); js->dirtyRepaint = 1; }
    if (id) JS_FreeCString(ctx, id);
    JS_FreeValue(ctx, vid);
    return JS_UNDEFINED;
}

static JSValue qjs_elem_media_fn(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv, int magic)
{
    (void)argc; (void)argv;
    JS_ENGINE* js = get_eng(ctx);
    if (!js || !js->host.on_media_cmd) return JS_UNDEFINED;
    JSValue vid = JS_GetPropertyStr(ctx, tv, "id");
    const char* id = JS_ToCString(ctx, vid);
    static const char* cmds[4] = { "play", "pause", "load", "click" };
    js->host.on_media_cmd(js->host.userCtx, id ? id : "", cmds[magic], 0.0, 0, 0, 0);
    if (magic == 3 && id && id[0]) js_dispatch_event(js, id, "click", 0, 0, 0);
    js->dirtyRepaint = 1;
    if (id) JS_FreeCString(ctx, id);
    JS_FreeValue(ctx, vid);
    return JS_UNDEFINED;
}

static JSValue qjs_elem_noop(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv)
{ (void)ctx; (void)tv; (void)argc; (void)argv; return JS_UNDEFINED; }

static JSValue qjs_make_elem(JSContext* ctx, const char* id)
{
    JSValue obj = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, obj, "id", JS_NewString(ctx, id ? id : ""));
    JS_SetPropertyStr(ctx, obj, "nodeType", JS_NewInt32(ctx, 1));

    for (int i = 0; i < (int)(sizeof(kElemPropNames) / sizeof(kElemPropNames[0])); i++)
    {
        JSAtom a = JS_NewAtom(ctx, kElemPropNames[i]);
        JS_DefinePropertyGetSet(ctx, obj, a,
            JS_NewCFunction2(ctx, (JSCFunction*)qjs_elem_prop_get, kElemPropNames[i], 0, JS_CFUNC_getter_magic, i),
            JS_NewCFunction2(ctx, (JSCFunction*)qjs_elem_prop_set, kElemPropNames[i], 1, JS_CFUNC_setter_magic, i),
            JS_PROP_CONFIGURABLE);
        JS_FreeAtom(ctx, a);
    }

    JSValue styleObj = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, styleObj, "_elemId", JS_NewString(ctx, id ? id : ""));
    for (int i = 0; i < (int)(sizeof(kStyleProps) / sizeof(kStyleProps[0])); i++)
    {
        JSAtom a = JS_NewAtom(ctx, kStyleProps[i]);
        JS_DefinePropertyGetSet(ctx, styleObj, a,
            JS_NewCFunction2(ctx, (JSCFunction*)qjs_style_get, kStyleProps[i], 0, JS_CFUNC_getter_magic, i),
            JS_NewCFunction2(ctx, (JSCFunction*)qjs_style_set, kStyleProps[i], 1, JS_CFUNC_setter_magic, i),
            JS_PROP_CONFIGURABLE);
        JS_FreeAtom(ctx, a);
    }
    JS_SetPropertyStr(ctx, obj, "style", styleObj);

    JS_SetPropertyStr(ctx, obj, "addEventListener", JS_NewCFunction2(ctx, (JSCFunction*)qjs_ev_add, "addEventListener", 2, JS_CFUNC_generic_magic, 0));
    JS_SetPropertyStr(ctx, obj, "removeEventListener", JS_NewCFunction2(ctx, (JSCFunction*)qjs_ev_remove, "removeEventListener", 2, JS_CFUNC_generic_magic, 0));
    JS_SetPropertyStr(ctx, obj, "dispatchEvent", JS_NewCFunction(ctx, qjs_ev_dispatch, "dispatchEvent", 1));
    JS_SetPropertyStr(ctx, obj, "getAttribute", JS_NewCFunction2(ctx, (JSCFunction*)qjs_elem_attr_op, "getAttribute", 1, JS_CFUNC_generic_magic, 0));
    JS_SetPropertyStr(ctx, obj, "setAttribute", JS_NewCFunction2(ctx, (JSCFunction*)qjs_elem_attr_op, "setAttribute", 2, JS_CFUNC_generic_magic, 1));
    JS_SetPropertyStr(ctx, obj, "removeAttribute", JS_NewCFunction2(ctx, (JSCFunction*)qjs_elem_attr_op, "removeAttribute", 1, JS_CFUNC_generic_magic, 2));
    JS_SetPropertyStr(ctx, obj, "hasAttribute", JS_NewCFunction2(ctx, (JSCFunction*)qjs_elem_attr_op, "hasAttribute", 1, JS_CFUNC_generic_magic, 3));
    JS_SetPropertyStr(ctx, obj, "getContext", JS_NewCFunction(ctx, qjs_elem_get_context, "getContext", 1));
    JS_SetPropertyStr(ctx, obj, "appendChild", JS_NewCFunction(ctx, qjs_elem_append, "appendChild", 1));
    JS_SetPropertyStr(ctx, obj, "insertBefore", JS_NewCFunction(ctx, qjs_elem_append, "insertBefore", 2));
    JS_SetPropertyStr(ctx, obj, "remove", JS_NewCFunction(ctx, qjs_elem_remove, "remove", 0));
    JS_SetPropertyStr(ctx, obj, "play", JS_NewCFunction2(ctx, (JSCFunction*)qjs_elem_media_fn, "play", 0, JS_CFUNC_generic_magic, 0));
    JS_SetPropertyStr(ctx, obj, "pause", JS_NewCFunction2(ctx, (JSCFunction*)qjs_elem_media_fn, "pause", 0, JS_CFUNC_generic_magic, 1));
    JS_SetPropertyStr(ctx, obj, "load", JS_NewCFunction2(ctx, (JSCFunction*)qjs_elem_media_fn, "load", 0, JS_CFUNC_generic_magic, 2));
    JS_SetPropertyStr(ctx, obj, "click", JS_NewCFunction2(ctx, (JSCFunction*)qjs_elem_media_fn, "click", 0, JS_CFUNC_generic_magic, 3));
    JS_SetPropertyStr(ctx, obj, "focus", JS_NewCFunction(ctx, qjs_elem_noop, "focus", 0));
    JS_SetPropertyStr(ctx, obj, "blur", JS_NewCFunction(ctx, qjs_elem_noop, "blur", 0));

    /* Attach classList helper via QuickJS helper function if already installed */
    JSValue clFn = JS_Eval(ctx, "globalThis.__jgMakeClassList", 26, "<cl>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsFunction(ctx, clFn))
    {
        JSValue cl = JS_Call(ctx, clFn, JS_UNDEFINED, 1, &obj);
        if (!JS_IsException(cl)) JS_SetPropertyStr(ctx, obj, "classList", cl);
        else JS_FreeValue(ctx, cl);
    }
    JS_FreeValue(ctx, clFn);
    return obj;
}

static JSValue qjs_get_elem_by_id(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv)
{
    (void)tv;
    if (argc < 1) return JS_NULL;
    JS_ENGINE* js = get_eng(ctx);
    const char* id = JS_ToCString(ctx, argv[0]);
    if (!id || !id[0]) { if (id) JS_FreeCString(ctx, id); return JS_NULL; }
    char probe[8];
    int exists = 1;
    if (js && js->host.on_elem_get)
        exists = js->host.on_elem_get(js->host.userCtx, id, "__exists", probe, sizeof(probe));
    JSValue res = exists ? qjs_make_elem(ctx, id) : JS_NULL;
    JS_FreeCString(ctx, id);
    return res;
}

static JSValue qjs_dom_query_fn(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv, int magic)
{
    /* magic: 0=querySelector, 1=querySelectorAll, 2=getElementsByTagName, 3=getElementsByClassName */
    (void)tv;
    if (argc < 1) return (magic == 0) ? JS_NULL : JS_NewArray(ctx);
    JS_ENGINE* js = get_eng(ctx);
    const char* q = JS_ToCString(ctx, argv[0]);
    if (!q || !q[0]) { if (q) JS_FreeCString(ctx, q); return (magic == 0) ? JS_NULL : JS_NewArray(ctx); }

    char idsBuf[2048]; idsBuf[0] = '\0';
    int hostMode = (magic <= 1) ? 0 : (magic == 2 ? 1 : 2);
    if (js && js->host.on_dom_query)
        js->host.on_dom_query(js->host.userCtx, q, hostMode, idsBuf, sizeof(idsBuf));
    else if (q[0] == '#' && js && js->host.on_elem_get)
    {
        char probe[8];
        if (js->host.on_elem_get(js->host.userCtx, q + 1, "__exists", probe, sizeof(probe)))
            qjs_scopy(idsBuf, q + 1, sizeof(idsBuf));
    }
    JS_FreeCString(ctx, q);

    if (magic == 0)
    {
        if (!idsBuf[0]) return JS_NULL;
        char* nl = strchr(idsBuf, '\n');
        if (nl) *nl = '\0';
        return qjs_make_elem(ctx, idsBuf);
    }

    JSValue arr = JS_NewArray(ctx);
    uint32_t idx = 0;
    const char* p = idsBuf;
    while (*p)
    {
        const char* e = strchr(p, '\n');
        size_t l = e ? (size_t)(e - p) : strlen(p);
        if (l > 0 && l < 32)
        {
            char one[32]; memcpy(one, p, l); one[l] = '\0';
            JS_SetPropertyUint32(ctx, arr, idx++, qjs_make_elem(ctx, one));
        }
        if (!e) break;
        p = e + 1;
    }
    return arr;
}

static JSValue qjs_doc_create_elem(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv)
{
    (void)tv;
    const char* tag = (argc > 0) ? JS_ToCString(ctx, argv[0]) : "div";
    JSValue el = qjs_make_elem(ctx, "");
    JS_SetPropertyStr(ctx, el, "_pendingTag", JS_NewString(ctx, tag ? tag : "div"));
    JS_SetPropertyStr(ctx, el, "_pendingText", JS_NewString(ctx, ""));
    JS_SetPropertyStr(ctx, el, "_pendingClass", JS_NewString(ctx, ""));
    JS_SetPropertyStr(ctx, el, "_pendingColor", JS_NewString(ctx, ""));
    if (argc > 0 && tag) JS_FreeCString(ctx, tag);
    return el;
}

static JSValue qjs_doc_create_text(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv)
{
    (void)tv;
    const char* txt = (argc > 0) ? JS_ToCString(ctx, argv[0]) : "";
    JSValue node = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, node, "nodeType", JS_NewInt32(ctx, 3));
    JS_SetPropertyStr(ctx, node, "_pendingTag", JS_NewString(ctx, "span"));
    JS_SetPropertyStr(ctx, node, "_pendingText", JS_NewString(ctx, txt ? txt : ""));
    JS_SetPropertyStr(ctx, node, "textContent", JS_NewString(ctx, txt ? txt : ""));
    if (argc > 0 && txt) JS_FreeCString(ctx, txt);
    return node;
}

/* ============================================================================
 * Spec-Compliant Web API JS Bootstrap (URL, TextEncoder, Fetch, XHR, Storage, Event)
 * ============================================================================ */
static const char kWebApiBootstrap[] =
"(function(g){\n"
"g.__jgMakeClassList=function(el){\n"
"  return {\n"
"    _arr:function(){return (el.className||'').trim().split(/\\s+/).filter(Boolean);},\n"
"    add:function(){var a=this._arr();for(var i=0;i<arguments.length;i++){if(a.indexOf(arguments[i])<0)a.push(arguments[i]);}el.className=a.join(' ');},\n"
"    remove:function(){var a=this._arr();for(var i=0;i<arguments.length;i++){var k=a.indexOf(arguments[i]);if(k>=0)a.splice(k,1);}el.className=a.join(' ');},\n"
"    contains:function(c){return this._arr().indexOf(c)>=0;},\n"
"    toggle:function(c){if(this.contains(c)){this.remove(c);return false;}this.add(c);return true;}\n"
"  };\n"
"};\n"
"g.Event=function(type,opts){this.type=String(type);this.bubbles=!!(opts&&opts.bubbles);this.cancelable=!!(opts&&opts.cancelable);this.defaultPrevented=false;this.target=null;this.currentTarget=null;this.timeStamp=g.performance.now();};\n"
"g.Event.prototype.preventDefault=function(){this.defaultPrevented=true;};\n"
"g.Event.prototype.stopPropagation=function(){};\n"
"g.CustomEvent=function(type,opts){g.Event.call(this,type,opts);this.detail=(opts&&opts.detail!==undefined)?opts.detail:null;};\n"
"g.CustomEvent.prototype=Object.create(g.Event.prototype);\n"
"g.URLSearchParams=function(init){\n"
"  this._pairs=[];\n"
"  if(typeof init==='string'){\n"
"    var s=init.charAt(0)==='?'?init.slice(1):init;\n"
"    if(s){var parts=s.split('&');for(var i=0;i<parts.length;i++){var eq=parts[i].indexOf('=');var k=eq>=0?parts[i].slice(0,eq):parts[i];var v=eq>=0?parts[i].slice(eq+1):'';this._pairs.push([decodeURIComponent(k.replace(/\\+/g,' ')),decodeURIComponent(v.replace(/\\+/g,' '))]);}}\n"
"  } else if(init&&typeof init==='object'){for(var k in init)if(Object.prototype.hasOwnProperty.call(init,k))this._pairs.push([k,String(init[k])]);}\n"
"};\n"
"g.URLSearchParams.prototype={\n"
"  get:function(k){for(var i=0;i<this._pairs.length;i++)if(this._pairs[i][0]===k)return this._pairs[i][1];return null;},\n"
"  has:function(k){return this.get(k)!==null;},\n"
"  set:function(k,v){for(var i=this._pairs.length-1;i>=0;i--)if(this._pairs[i][0]===k)this._pairs.splice(i,1);this._pairs.push([String(k),String(v)]);},\n"
"  append:function(k,v){this._pairs.push([String(k),String(v)]);},\n"
"  delete:function(k){for(var i=this._pairs.length-1;i>=0;i--)if(this._pairs[i][0]===k)this._pairs.splice(i,1);},\n"
"  toString:function(){return this._pairs.map(function(p){return encodeURIComponent(p[0])+'='+encodeURIComponent(p[1]);}).join('&');}\n"
"};\n"
"g.URL=function(u,base){\n"
"  var s=String(u||'');if(base&&!/^[a-zA-Z][a-zA-Z0-9+.-]*:/.test(s)){var b=String(base);var m0=b.match(/^([a-zA-Z][a-zA-Z0-9+.-]*:\\/\\/[^/?#]+)/);if(s.charAt(0)==='/'&&m0)s=m0[1]+s;else s=b.replace(/\\/[^/]*$/,'/')+s;}\n"
"  var m=s.match(/^([a-zA-Z][a-zA-Z0-9+.-]*:)(\\/\\/([^\\/?#:]+)(?::(\\d+))?)?([^?#]*)(\\?[^#]*)?(#.*)?$/);\n"
"  this.protocol=m&&m[1]?m[1]:'http:';this.hostname=m&&m[3]?m[3]:'';this.port=m&&m[4]?m[4]:'';\n"
"  this.host=this.port?(this.hostname+':'+this.port):this.hostname;\n"
"  this.pathname=m&&m[5]?m[5]:'/';this.search=m&&m[6]?m[6]:'';this.hash=m&&m[7]?m[7]:'';\n"
"  this.origin=this.hostname?(this.protocol+'//'+this.host):'null';\n"
"  this.searchParams=new g.URLSearchParams(this.search);\n"
"  Object.defineProperty(this,'href',{get:function(){var qs=this.searchParams.toString();var sr=qs?('?'+qs):'';return this.protocol+(this.host?'//'+this.host:'')+this.pathname+sr+this.hash;}});\n"
"};\n"
"g.URL.prototype.toString=function(){return this.href;};\n"
"g.TextEncoder=function(){this.encoding='utf-8';};\n"
"g.TextEncoder.prototype.encode=function(str){\n"
"  var s=unescape(encodeURIComponent(String(str||'')));var a=new Uint8Array(s.length);\n"
"  for(var i=0;i<s.length;i++)a[i]=s.charCodeAt(i);return a;\n"
"};\n"
"g.TextDecoder=function(enc){this.encoding=enc||'utf-8';};\n"
"g.TextDecoder.prototype.decode=function(buf){\n"
"  var u=buf instanceof Uint8Array?buf:new Uint8Array(buf||0);var s='';\n"
"  for(var i=0;i<u.length;i++)s+=String.fromCharCode(u[i]);\n"
"  try{return decodeURIComponent(escape(s));}catch(e){return s;}\n"
"};\n"
"function makeStorage(sess){\n"
"  return {\n"
"    getItem:function(k){return __qjs_storage_op(sess,0,String(k),null,0);},\n"
"    setItem:function(k,v){__qjs_storage_op(sess,1,String(k),String(v),0);},\n"
"    removeItem:function(k){__qjs_storage_op(sess,2,String(k),null,0);},\n"
"    clear:function(){__qjs_storage_op(sess,3,null,null,0);},\n"
"    key:function(i){return __qjs_storage_op(sess,4,null,null,i|0);},\n"
"    get length(){return __qjs_storage_op(sess,5,null,null,0)|0;}\n"
"  };\n"
"}\n"
"g.localStorage=makeStorage(0);g.sessionStorage=makeStorage(1);\n"
"g.Headers=function(init){this._m={};if(init)for(var k in init)if(Object.prototype.hasOwnProperty.call(init,k))this._m[k.toLowerCase()]=String(init[k]);};\n"
"g.Headers.prototype.get=function(k){var v=this._m[String(k).toLowerCase()];return v===undefined?null:v;};\n"
"g.Headers.prototype.set=function(k,v){this._m[String(k).toLowerCase()]=String(v);};\n"
"g.fetch=function(url,opts){\n"
"  return new Promise(function(resolve,reject){\n"
"    try{\n"
"      var m=(opts&&opts.method)?String(opts.method).toUpperCase():'GET';\n"
"      var hdr='';if(opts&&opts.headers)for(var k in opts.headers)hdr+=k+': '+opts.headers[k]+'\\r\\n';\n"
"      var body=(opts&&opts.body!==undefined&&opts.body!==null)?String(opts.body):'';\n"
"      var r=__qjs_http_sync(m,String(url),hdr,body);\n"
"      var hobj=new g.Headers();\n"
"      (r.headers||'').split(/\\r?\\n/).forEach(function(ln){var c=ln.indexOf(':');if(c>0)hobj.set(ln.slice(0,c).trim(),ln.slice(c+1).trim());});\n"
"      resolve({\n"
"        ok:!!r.ok,status:r.status,statusText:r.ok?'OK':'Error',url:String(url),headers:hobj,\n"
"        text:function(){return Promise.resolve(r.body||'');},\n"
"        json:function(){return Promise.resolve(JSON.parse(r.body||'null'));},\n"
"        arrayBuffer:function(){return Promise.resolve(new g.TextEncoder().encode(r.body||'').buffer);}\n"
"      });\n"
"    }catch(e){reject(e);}\n"
"  });\n"
"};\n"
"g.XMLHttpRequest=function(){this.readyState=0;this.status=0;this.responseText='';this.response='';this._hdrs='';this._reqHdrs='';this._listeners={};};\n"
"g.XMLHttpRequest.prototype={\n"
"  open:function(m,u){this._m=String(m||'GET').toUpperCase();this._u=String(u||'');this.readyState=1;if(this.onreadystatechange)this.onreadystatechange();},\n"
"  setRequestHeader:function(k,v){this._reqHdrs+=k+': '+v+'\\r\\n';},\n"
"  addEventListener:function(t,fn){this._listeners[t]=this._listeners[t]||[];this._listeners[t].push(fn);},\n"
"  getAllResponseHeaders:function(){return this._hdrs;},\n"
"  getResponseHeader:function(k){var ls=this._hdrs.split(/\\r?\\n/);k=String(k).toLowerCase();for(var i=0;i<ls.length;i++){var c=ls[i].indexOf(':');if(c>0&&ls[i].slice(0,c).trim().toLowerCase()===k)return ls[i].slice(c+1).trim();}return null;},\n"
"  send:function(body){\n"
"    var r=__qjs_http_sync(this._m||'GET',this._u||'',this._reqHdrs,body?String(body):'');\n"
"    this.status=r.status;this._hdrs=r.headers||'';this.responseText=r.body||'';this.response=this.responseText;this.readyState=4;\n"
"    if(this.onreadystatechange)this.onreadystatechange();\n"
"    if(this.onload)this.onload();\n"
"    var fns=this._listeners['load']||[];for(var i=0;i<fns.length;i++)fns[i].call(this);\n"
"  }\n"
"};\n"
"g.crypto={\n"
"  getRandomValues:function(a){return __qjs_rand_bytes(a);},\n"
"  randomUUID:function(){var b=new Uint8Array(16);__qjs_rand_bytes(b);b[6]=(b[6]&0x0f)|0x40;b[8]=(b[8]&0x3f)|0x80;var h=Array.from(b,function(x){return x.toString(16).padStart(2,'0');}).join('');return h.slice(0,8)+'-'+h.slice(8,12)+'-'+h.slice(12,16)+'-'+h.slice(16,20)+'-'+h.slice(20);}\n"
"};\n"
"})(globalThis);\n";

#include "js_dom.h"

static JSValue qjs_dom(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv)
{
    JS_ENGINE* js = get_eng(ctx); int32_t op = 0, n = 0, m = 0; const char *a = 0, *b = 0; char* out = 0;
    (void)tv;
    if (!js || !js->host.on_dom || argc < 1) return JS_UNDEFINED;
    JS_ToInt32(ctx, &op, argv[0]);
    if (argc > 1) JS_ToInt32(ctx, &n, argv[1]);
    if (argc > 2) JS_ToInt32(ctx, &m, argv[2]);
    if (argc > 3 && !JS_IsNull(argv[3]) && !JS_IsUndefined(argv[3])) a = JS_ToCString(ctx, argv[3]);
    if (argc > 4 && !JS_IsNull(argv[4]) && !JS_IsUndefined(argv[4])) b = JS_ToCString(ctx, argv[4]);
    int r = js->host.on_dom(js->host.userCtx, op, n, m, a, b, &out);
    if (a) JS_FreeCString(ctx, a);
    if (b) JS_FreeCString(ctx, b);
    if (!out) return JS_NewInt32(ctx, r);
    JSValue v = JS_NewString(ctx, out);
    free(out);
    return v;
}
/* ---- bytes for js_dom3.js: text encodings, compression and ciphers, which are slow in a script */
static const uint8_t* bytes_arg(JSContext* ctx, JSValueConst v, size_t* n)
{
    size_t off = 0, each = 0; JSValue ab; uint8_t* p;
    *n = 0;
    if ((p = JS_GetArrayBuffer(ctx, n, v))) return p;
    JS_FreeValue(ctx, JS_GetException(ctx));
    ab = JS_GetTypedArrayBuffer(ctx, v, &off, n, &each);
    if (JS_IsException(ab)) { JS_FreeValue(ctx, JS_GetException(ctx)); *n = 0; return 0; }
    size_t all = 0; p = JS_GetArrayBuffer(ctx, &all, ab);
    JS_FreeValue(ctx, ab);          /* the view keeps it alive */
    return p ? p + off : 0;
}
static char* utf8_put(char* q, unsigned c)
{
    if (c < 0x80) *q++ = (char)c;
    else if (c < 0x800) { *q++ = (char)(0xC0 | c >> 6); *q++ = (char)(0x80 | (c & 63)); }
    else if (c < 0x10000) { *q++ = (char)(0xE0 | c >> 12); *q++ = (char)(0x80 | (c >> 6 & 63)); *q++ = (char)(0x80 | (c & 63)); }
    else { *q++ = (char)(0xF0 | c >> 18); *q++ = (char)(0x80 | (c >> 12 & 63)); *q++ = (char)(0x80 | (c >> 6 & 63)); *q++ = (char)(0x80 | (c & 63)); }
    return q;
}
/* CP949: the Hangul syllables that KS X 1001 does not have follow in the order of Unicode in the gaps of the table */
static unsigned cp949(unsigned a, unsigned b)
{
    static unsigned short ks[94 * 94], ext[8822]; static int ready = 0;
    if (!ready)
    {
        static uint8_t have[11172]; int n = 0;
        for (int i = 0; i < JG_KSX1001_COUNT; i++)
        {
            unsigned e = g_ksx1001Map[i].euckr, u = g_ksx1001Map[i].ucs;
            if ((e >> 8) >= 0xA1 && (e & 255) >= 0xA1) ks[((e >> 8) - 0xA1) * 94 + (e & 255) - 0xA1] = (unsigned short)u;
            if (u >= 0xAC00 && u < 0xAC00 + 11172) have[u - 0xAC00] = 1;
        }
        for (int i = 0; i < 11172 && n < 8822; i++) if (!have[i]) ext[n++] = (unsigned short)(0xAC00 + i);
        ready = 1;
    }
    if (a >= 0xA1 && b >= 0xA1) return ks[(a - 0xA1) * 94 + b - 0xA1];
    int k = b >= 0x41 && b <= 0x5A ? (int)b - 0x41 : b >= 0x61 && b <= 0x7A ? (int)b - 0x61 + 26 : b >= 0x81 && b <= 0xFE ? (int)b - 0x81 + 52 : -1, at;
    if (k < 0 || a < 0x81 || a > 0xC6) return 0;
    at = a <= 0xA0 ? ((int)a - 0x81) * 178 + k : k >= 84 ? -1 : 32 * 178 + ((int)a - 0xA1) * 84 + k;
    return at >= 0 && at < 8822 ? ext[at] : 0;
}
/* __dec(bytes, kind, fatal): text of bytes. kind 0 utf-8, 1 windows-1252, 2 euc-kr, 3 utf-16le, 4 utf-16be; null if it is wrong and fatal */
static JSValue qjs_dec(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv)
{
    static const unsigned short w1252[32] = { 0x20AC, 0x81, 0x201A, 0x192, 0x201E, 0x2026, 0x2020, 0x2021, 0x2C6, 0x2030, 0x160, 0x2039, 0x152, 0x8D, 0x17D, 0x8F,
        0x90, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x2DC, 0x2122, 0x161, 0x203A, 0x153, 0x9D, 0x17E, 0x178 };
    size_t n = 0; int32_t kind = 0; int fatal, bad = 0; const uint8_t* s; char *out, *q; JSValue r;
    (void)tv;
    if (argc < 2) return JS_NULL;
    JS_ToInt32(ctx, &kind, argv[1]);
    fatal = argc > 2 && JS_ToBool(ctx, argv[2]) > 0;
    s = bytes_arg(ctx, argv[0], &n);
    if (!s || !n) return JS_NewString(ctx, "");
    if (!(out = q = (char*)malloc(n * 3 + 8))) return JS_NULL;
    if (kind == 0)
        for (size_t i = 0; i < n; )
        {
            unsigned c = s[i++], need = 0, lo = 0x80, hi = 0xBF, v;
            if (c < 0x80) { *q++ = (char)c; continue; }
            if (c >= 0xC2 && c <= 0xDF) { need = 1; v = c & 31; }
            else if (c >= 0xE0 && c <= 0xEF) { need = 2; v = c & 15; if (c == 0xE0) lo = 0xA0; if (c == 0xED) hi = 0x9F; }
            else if (c >= 0xF0 && c <= 0xF4) { need = 3; v = c & 7; if (c == 0xF0) lo = 0x90; if (c == 0xF4) hi = 0x8F; }
            else { bad = 1; q = utf8_put(q, 0xFFFD); continue; }
            while (need && i < n && s[i] >= lo && s[i] <= hi) { v = v << 6 | (s[i++] & 63); need--; lo = 0x80; hi = 0xBF; }
            if (need) { bad = 1; v = 0xFFFD; }
            q = utf8_put(q, v);
        }
    else if (kind == 1) for (size_t i = 0; i < n; i++) q = utf8_put(q, s[i] >= 0x80 && s[i] < 0xA0 ? w1252[s[i] - 0x80] : s[i]);
    else if (kind == 2)
        for (size_t i = 0; i < n; i++)
        {
            unsigned u;
            if (s[i] < 0x80) { *q++ = (char)s[i]; continue; }
            u = i + 1 < n ? cp949(s[i], s[i + 1]) : 0;
            if (!u) { bad = 1; if (i + 1 < n && s[i + 1] >= 0x80) i++; u = 0xFFFD; } else i++;
            q = utf8_put(q, u);
        }
    else
        for (size_t i = 0; i + 1 < n; i += 2)
        {
            unsigned c = kind == 3 ? s[i] | (unsigned)s[i + 1] << 8 : s[i + 1] | (unsigned)s[i] << 8, d;
            if (c >= 0xD800 && c < 0xDC00 && i + 3 < n)
            {
                d = kind == 3 ? s[i + 2] | (unsigned)s[i + 3] << 8 : s[i + 3] | (unsigned)s[i + 2] << 8;
                if (d >= 0xDC00 && d < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (d - 0xDC00); i += 2; }
            }
            if (c >= 0xD800 && c < 0xE000) { bad = 1; c = 0xFFFD; }
            q = utf8_put(q, c);
        }
    r = bad && fatal ? JS_NULL : JS_NewStringLen(ctx, out, (size_t)(q - out));
    free(out);
    return r;
}
/* __enc(text): UTF-8 bytes; half a pair becomes U+FFFD */
static JSValue qjs_enc(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv)
{
    size_t n = 0; const char* s = argc > 0 ? JS_ToCStringLen(ctx, &n, argv[0]) : 0; JSValue r;
    (void)tv;
    if (!s) return JS_EXCEPTION;
    r = JS_NewArrayBufferCopy(ctx, (const uint8_t*)s, n);
    JS_FreeCString(ctx, s);
    if (JS_IsException(r)) return r;
    size_t m = 0; uint8_t* b = JS_GetArrayBuffer(ctx, &m, r);
    for (size_t i = 0; b && i + 2 < m; i++) if (b[i] == 0xED && b[i + 1] >= 0xA0) { b[i] = 0xEF; b[i + 1] = 0xBF; b[i + 2] = 0xBD; i += 2; }
    return r;
}

/* Deflate with fixed codes and a table of the last place of each 3 bytes */
typedef struct { uint8_t* p; size_t n; unsigned long long bits; int have; } ZOUT;
static void z_bits(ZOUT* z, unsigned v, int n) { z->bits |= (unsigned long long)v << z->have; z->have += n; while (z->have >= 8) { z->p[z->n++] = (uint8_t)z->bits; z->bits >>= 8; z->have -= 8; } }
static unsigned z_rev(unsigned v, int n) { unsigned r = 0; while (n--) { r = r << 1 | (v & 1); v >>= 1; } return r; }
static void z_sym(ZOUT* z, int s)
{
    if (s < 144) z_bits(z, z_rev(0x30 + (unsigned)s, 8), 8); else if (s < 256) z_bits(z, z_rev(0x190 + (unsigned)s - 144, 9), 9);
    else if (s < 280) z_bits(z, z_rev((unsigned)s - 256, 7), 7); else z_bits(z, z_rev(0xC0 + (unsigned)s - 280, 8), 8);
}
static size_t z_deflate(const uint8_t* s, size_t n, uint8_t* out)
{
    static const unsigned short lb[29] = { 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 };
    static const uint8_t le[29] = { 0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0 };
    static const unsigned short db[30] = { 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577 };
    static const uint8_t de[30] = { 0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13 };
    ZOUT z = { out, 0, 0, 0 }; unsigned* last = (unsigned*)calloc(32768, sizeof(unsigned));
    z_bits(&z, 1, 1); z_bits(&z, 1, 2);
    for (size_t i = 0; i < n; )
    {
        size_t len = 0, dist = 0;
        if (last && i + 3 <= n)
        {
            unsigned h = ((unsigned)s[i] * 2654435761U ^ (unsigned)s[i + 1] * 40503U * 97 ^ (unsigned)s[i + 2] * 69069U) >> 5 & 32767, at = last[h];
            last[h] = (unsigned)i + 1;
            if (at && i + 1 - at <= 32768) { size_t a = at - 1; while (len < 258 && i + len < n && s[a + len] == s[i + len]) len++; dist = i - a; }
        }
        if (len < 4) { z_sym(&z, s[i++]); continue; }
        int k = 28, d = 29;
        while (lb[k] > len) k--;
        while (db[d] > dist) d--;
        z_sym(&z, 257 + k); z_bits(&z, (unsigned)(len - lb[k]), le[k]);
        z_bits(&z, z_rev((unsigned)d, 5), 5); z_bits(&z, (unsigned)(dist - db[d]), de[d]);
        i += len;
    }
    z_sym(&z, 256);
    if (z.have) z_bits(&z, 0, 8 - z.have);
    if (last) free(last);
    return z.n;
}
/* __zip(bytes, kind): 0 deflate, 1 inflate (raw); inflate gives null for damaged data. 2: crc32, 3: adler32 */
static JSValue qjs_zip(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv)
{
    size_t n = 0; int32_t kind = 0; const uint8_t* s = argc > 1 ? bytes_arg(ctx, argv[0], &n) : 0; JSValue r = JS_NULL;
    (void)tv;
    if (argc > 1) JS_ToInt32(ctx, &kind, argv[1]);
    if (kind == 2) { unsigned c = ~0u; for (size_t i = 0; i < n; i++) { c ^= s[i]; for (int k = 0; k < 8; k++) c = c & 1 ? c >> 1 ^ 0xEDB88320U : c >> 1; } return JS_NewInt64(ctx, (long long)(~c & 0xFFFFFFFFu)); }
    if (kind == 3) { unsigned a = 1, b = 0; for (size_t i = 0; i < n; i++) { a = (a + s[i]) % 65521; b = (b + a) % 65521; } return JS_NewInt64(ctx, (long long)(b << 16 | a)); }
    if (kind == 0)
    {
        uint8_t* out = (uint8_t*)malloc(n + n / 8 + 64);
        if (out) { r = JS_NewArrayBufferCopy(ctx, out, z_deflate(s ? s : (const uint8_t*)"", n, out)); free(out); }
    }
    else if (s)
    {
        img_u8* out = 0; img_u32 len = 0;
        if (img_inflate_raw(s, (img_u32)n, &out, &len, 64u * 1024 * 1024)) r = JS_NewArrayBufferCopy(ctx, out, len);
        if (out) free(out);
    }
    return r;
}

/* __aes(key, block bytes, mode, iv): mode 0 encrypts blocks, 1 decrypts blocks (each on its own), 2 counter mode with iv as the first counter */
static uint8_t g_sbox[256], g_ibox[256];
static uint8_t gx(uint8_t a) { return (uint8_t)(a << 1 ^ (a >> 7) * 0x1B); }
static uint8_t gm(uint8_t a, uint8_t b) { uint8_t r = 0; while (b) { if (b & 1) r ^= a; a = gx(a); b >>= 1; } return r; }
static void aes_init(void)
{
    uint8_t p = 1, q = 1;
    if (g_sbox[0]) return;
    do
    {
        p = (uint8_t)(p ^ gx(p));
        q ^= (uint8_t)(q << 1); q ^= (uint8_t)(q << 2); q ^= (uint8_t)(q << 4); if (q & 0x80) q ^= 0x09;
        uint8_t x = (uint8_t)(q ^ (q << 1 | q >> 7) ^ (q << 2 | q >> 6) ^ (q << 3 | q >> 5) ^ (q << 4 | q >> 4) ^ 0x63);
        g_sbox[p] = x; g_ibox[x] = p;
    } while (p != 1);
    g_sbox[0] = 0x63; g_ibox[0x63] = 0;
}
static int aes_key(const uint8_t* k, int n, uint8_t* w)
{
    int nk = n / 4, nr = nk + 6; uint8_t rc = 1;
    memcpy(w, k, (size_t)n);
    for (int i = nk; i < 4 * (nr + 1); i++)
    {
        uint8_t t[4]; memcpy(t, w + 4 * (i - 1), 4);
        if (i % nk == 0) { uint8_t a = t[0]; t[0] = (uint8_t)(g_sbox[t[1]] ^ rc); t[1] = g_sbox[t[2]]; t[2] = g_sbox[t[3]]; t[3] = g_sbox[a]; rc = gx(rc); }
        else if (nk > 6 && i % nk == 4) for (int j = 0; j < 4; j++) t[j] = g_sbox[t[j]];
        for (int j = 0; j < 4; j++) w[4 * i + j] = (uint8_t)(w[4 * (i - nk) + j] ^ t[j]);
    }
    return nr;
}
static void aes_enc(const uint8_t* w, int nr, const uint8_t* in, uint8_t* out)
{
    uint8_t s[16], t[16];
    for (int i = 0; i < 16; i++) s[i] = (uint8_t)(in[i] ^ w[i]);
    for (int r = 1; r <= nr; r++)
    {
        for (int c = 0; c < 4; c++) for (int k = 0; k < 4; k++) t[4 * c + k] = g_sbox[s[4 * ((c + k) & 3) + k]];
        if (r < nr)
            for (int c = 0; c < 4; c++)
            {
                uint8_t *a = t + 4 * c, x = (uint8_t)(a[0] ^ a[1] ^ a[2] ^ a[3]), f = a[0];
                a[0] ^= (uint8_t)(x ^ gx((uint8_t)(a[0] ^ a[1]))); a[1] ^= (uint8_t)(x ^ gx((uint8_t)(a[1] ^ a[2])));
                a[2] ^= (uint8_t)(x ^ gx((uint8_t)(a[2] ^ a[3]))); a[3] ^= (uint8_t)(x ^ gx((uint8_t)(a[3] ^ f)));
            }
        for (int i = 0; i < 16; i++) s[i] = (uint8_t)(t[i] ^ w[16 * r + i]);
    }
    memcpy(out, s, 16);
}
static void aes_dec(const uint8_t* w, int nr, const uint8_t* in, uint8_t* out)
{
    uint8_t s[16], t[16];
    for (int i = 0; i < 16; i++) s[i] = (uint8_t)(in[i] ^ w[16 * nr + i]);
    for (int r = nr - 1; r >= 0; r--)
    {
        for (int c = 0; c < 4; c++) for (int k = 0; k < 4; k++) t[4 * ((c + k) & 3) + k] = g_ibox[s[4 * c + k]];
        for (int i = 0; i < 16; i++) t[i] ^= w[16 * r + i];
        if (r) for (int c = 0; c < 4; c++) { uint8_t a[4]; memcpy(a, t + 4 * c, 4); for (int k = 0; k < 4; k++) t[4 * c + k] = (uint8_t)(gm(a[k], 14) ^ gm(a[(k + 1) & 3], 11) ^ gm(a[(k + 2) & 3], 13) ^ gm(a[(k + 3) & 3], 9)); }
        memcpy(s, t, 16);
    }
    memcpy(out, s, 16);
}
static JSValue qjs_aes(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv)
{
    size_t nk = 0, n = 0, ni = 0; int32_t mode = 0; const uint8_t *k, *s, *iv = 0; uint8_t w[240], c[16], b[16], *out; int nr; JSValue r;
    (void)tv;
    if (argc < 3) return JS_NULL;
    k = bytes_arg(ctx, argv[0], &nk); s = bytes_arg(ctx, argv[1], &n); JS_ToInt32(ctx, &mode, argv[2]);
    if (argc > 3) iv = bytes_arg(ctx, argv[3], &ni);
    if (!k || !(nk == 16 || nk == 24 || nk == 32) || (mode < 2 && (n & 15)) || (mode == 2 && ni != 16)) return JS_NULL;
    if (!(out = (uint8_t*)malloc(n + 16))) return JS_NULL;
    aes_init(); nr = aes_key(k, (int)nk, w);
    if (mode == 2)
    {
        memcpy(c, iv, 16);
        for (size_t i = 0; i < n; i++)
        {
            if (!(i & 15)) { aes_enc(w, nr, c, b); for (int j = 15; j >= 0 && !++c[j]; j--) {} }
            out[i] = (uint8_t)(s[i] ^ b[i & 15]);
        }
    }
    else for (size_t i = 0; i < n; i += 16) if (mode) aes_dec(w, nr, s + i, out + i); else aes_enc(w, nr, s + i, out + i);
    r = JS_NewArrayBufferCopy(ctx, out, n);
    free(out);
    return r;
}

/* __sha(bits, bytes): SHA-1 (1), 256, 384, 512; __sha(bits, key, bytes, rounds): HMAC, or PBKDF2 of one block (bytes = salt and number) */
typedef struct { int big, len; unsigned h[8]; unsigned long long q[8]; uint8_t b[128]; size_t n; unsigned long long all; } SHA;
static const unsigned long long k512[80] = {
0x428a2f98d728ae22ULL,0x7137449123ef65cdULL,0xb5c0fbcfec4d3b2fULL,0xe9b5dba58189dbbcULL,0x3956c25bf348b538ULL,0x59f111f1b605d019ULL,0x923f82a4af194f9bULL,0xab1c5ed5da6d8118ULL,0xd807aa98a3030242ULL,0x12835b0145706fbeULL,
0x243185be4ee4b28cULL,0x550c7dc3d5ffb4e2ULL,0x72be5d74f27b896fULL,0x80deb1fe3b1696b1ULL,0x9bdc06a725c71235ULL,0xc19bf174cf692694ULL,0xe49b69c19ef14ad2ULL,0xefbe4786384f25e3ULL,0x0fc19dc68b8cd5b5ULL,0x240ca1cc77ac9c65ULL,
0x2de92c6f592b0275ULL,0x4a7484aa6ea6e483ULL,0x5cb0a9dcbd41fbd4ULL,0x76f988da831153b5ULL,0x983e5152ee66dfabULL,0xa831c66d2db43210ULL,0xb00327c898fb213fULL,0xbf597fc7beef0ee4ULL,0xc6e00bf33da88fc2ULL,0xd5a79147930aa725ULL,
0x06ca6351e003826fULL,0x142929670a0e6e70ULL,0x27b70a8546d22ffcULL,0x2e1b21385c26c926ULL,0x4d2c6dfc5ac42aedULL,0x53380d139d95b3dfULL,0x650a73548baf63deULL,0x766a0abb3c77b2a8ULL,0x81c2c92e47edaee6ULL,0x92722c851482353bULL,
0xa2bfe8a14cf10364ULL,0xa81a664bbc423001ULL,0xc24b8b70d0f89791ULL,0xc76c51a30654be30ULL,0xd192e819d6ef5218ULL,0xd69906245565a910ULL,0xf40e35855771202aULL,0x106aa07032bbd1b8ULL,0x19a4c116b8d2d0c8ULL,0x1e376c085141ab53ULL,
0x2748774cdf8eeb99ULL,0x34b0bcb5e19b48a8ULL,0x391c0cb3c5c95a63ULL,0x4ed8aa4ae3418acbULL,0x5b9cca4f7763e373ULL,0x682e6ff3d6b2b8a3ULL,0x748f82ee5defb2fcULL,0x78a5636f43172f60ULL,0x84c87814a1f0ab72ULL,0x8cc702081a6439ecULL,
0x90befffa23631e28ULL,0xa4506cebde82bde9ULL,0xbef9a3f7b2c67915ULL,0xc67178f2e372532bULL,0xca273eceea26619cULL,0xd186b8c721c0c207ULL,0xeada7dd6cde0eb1eULL,0xf57d4f7fee6ed178ULL,0x06f067aa72176fbaULL,0x0a637dc5a2c898a6ULL,
0x113f9804bef90daeULL,0x1b710b35131c471bULL,0x28db77f523047d84ULL,0x32caab7b40c72493ULL,0x3c9ebe0a15c9bebcULL,0x431d67c49c100d4cULL,0x4cc5d4becb3e42b6ULL,0x597f299cfc657e2aULL,0x5fcb6fab3ad6faecULL,0x6c44198c4a475817ULL };
#define ROR(x, k) ((x) >> (k) | (x) << (32 - (k)))
#define ROQ(x, k) ((x) >> (k) | (x) << (64 - (k)))
static void sha_start(SHA* s, int bits)
{
    static const unsigned long long i512[8] = { 0x6a09e667f3bcc908ULL,0xbb67ae8584caa73bULL,0x3c6ef372fe94f82bULL,0xa54ff53a5f1d36f1ULL,0x510e527fade682d1ULL,0x9b05688c2b3e6c1fULL,0x1f83d9abfb41bd6bULL,0x5be0cd19137e2179ULL };
    static const unsigned long long i384[8] = { 0xcbbb9d5dc1059ed8ULL,0x629a292a367cd507ULL,0x9159015a3070dd17ULL,0x152fecd8f70e5939ULL,0x67332667ffc00b31ULL,0x8eb44a8768581511ULL,0xdb0c2e0d64f98fa7ULL,0x47b5481dbefa4fa4ULL };
    static const unsigned i1[5] = { 0x67452301,0xEFCDAB89,0x98BADCFE,0x10325476,0xC3D2E1F0 };
    memset(s, 0, sizeof(*s));
    s->big = bits > 256 ? 2 : bits == 1 ? 0 : 1; s->len = bits == 1 ? 20 : bits / 8;
    for (int i = 0; i < 8; i++) { s->q[i] = bits == 384 ? i384[i] : i512[i]; s->h[i] = bits == 1 ? (i < 5 ? i1[i] : 0) : (unsigned)(i512[i] >> 32); }
}
static void sha_block(SHA* s, const uint8_t* p)
{
    if (s->big == 2)
    {
        unsigned long long w[80], a[8], x, y;
        for (int i = 0; i < 16; i++) { w[i] = 0; for (int k = 0; k < 8; k++) w[i] = w[i] << 8 | p[i * 8 + k]; }
        for (int i = 16; i < 80; i++) w[i] = (ROQ(w[i - 2], 19) ^ ROQ(w[i - 2], 61) ^ w[i - 2] >> 6) + w[i - 7] + (ROQ(w[i - 15], 1) ^ ROQ(w[i - 15], 8) ^ w[i - 15] >> 7) + w[i - 16];
        memcpy(a, s->q, sizeof(a));
        for (int i = 0; i < 80; i++)
        {
            x = a[7] + (ROQ(a[4], 14) ^ ROQ(a[4], 18) ^ ROQ(a[4], 41)) + ((a[4] & a[5]) ^ (~a[4] & a[6])) + k512[i] + w[i];
            y = (ROQ(a[0], 28) ^ ROQ(a[0], 34) ^ ROQ(a[0], 39)) + ((a[0] & a[1]) ^ (a[0] & a[2]) ^ (a[1] & a[2]));
            a[7] = a[6]; a[6] = a[5]; a[5] = a[4]; a[4] = a[3] + x; a[3] = a[2]; a[2] = a[1]; a[1] = a[0]; a[0] = x + y;
        }
        for (int i = 0; i < 8; i++) s->q[i] += a[i];
        return;
    }
    unsigned w[80], a[8], x, y;
    for (int i = 0; i < 16; i++) w[i] = (unsigned)p[i * 4] << 24 | (unsigned)p[i * 4 + 1] << 16 | (unsigned)p[i * 4 + 2] << 8 | p[i * 4 + 3];
    memcpy(a, s->h, sizeof(a));
    if (!s->big)
    {
        for (int i = 16; i < 80; i++) { x = w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16]; w[i] = x << 1 | x >> 31; }
        for (int i = 0; i < 80; i++)
        {
            y = i < 20 ? ((a[1] & a[2]) | (~a[1] & a[3])) + 0x5A827999 : i < 40 ? (a[1] ^ a[2] ^ a[3]) + 0x6ED9EBA1 : i < 60 ? ((a[1] & a[2]) | (a[1] & a[3]) | (a[2] & a[3])) + 0x8F1BBCDC : (a[1] ^ a[2] ^ a[3]) + 0xCA62C1D6;
            x = (a[0] << 5 | a[0] >> 27) + y + a[4] + w[i];
            a[4] = a[3]; a[3] = a[2]; a[2] = a[1] << 30 | a[1] >> 2; a[1] = a[0]; a[0] = x;
        }
        for (int i = 0; i < 5; i++) s->h[i] += a[i];
        return;
    }
    for (int i = 16; i < 64; i++) w[i] = (ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ w[i - 2] >> 10) + w[i - 7] + (ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ w[i - 15] >> 3) + w[i - 16];
    for (int i = 0; i < 64; i++)
    {
        x = a[7] + (ROR(a[4], 6) ^ ROR(a[4], 11) ^ ROR(a[4], 25)) + ((a[4] & a[5]) ^ (~a[4] & a[6])) + (unsigned)(k512[i] >> 32) + w[i];
        y = (ROR(a[0], 2) ^ ROR(a[0], 13) ^ ROR(a[0], 22)) + ((a[0] & a[1]) ^ (a[0] & a[2]) ^ (a[1] & a[2]));
        a[7] = a[6]; a[6] = a[5]; a[5] = a[4]; a[4] = a[3] + x; a[3] = a[2]; a[2] = a[1]; a[1] = a[0]; a[0] = x + y;
    }
    for (int i = 0; i < 8; i++) s->h[i] += a[i];
}
static void sha_add(SHA* s, const uint8_t* p, size_t n)
{
    size_t B = s->big == 2 ? 128 : 64;
    s->all += n;
    while (n)
    {
        size_t k = B - s->n; if (k > n) k = n;
        memcpy(s->b + s->n, p, k); s->n += k; p += k; n -= k;
        if (s->n == B) { sha_block(s, s->b); s->n = 0; }
    }
}
static void sha_end(SHA* s, uint8_t* out)
{
    size_t B = s->big == 2 ? 128 : 64; unsigned long long bits = s->all * 8; uint8_t one = 0x80, zero = 0, l[8];
    sha_add(s, &one, 1);
    while (s->n != B - 8) sha_add(s, &zero, 1);
    for (int i = 0; i < 8; i++) l[i] = (uint8_t)(bits >> (56 - 8 * i));
    sha_add(s, l, 8);
    for (int i = 0; i < s->len; i++) out[i] = s->big == 2 ? (uint8_t)(s->q[i / 8] >> (56 - 8 * (i % 8))) : (uint8_t)(s->h[i / 4] >> (24 - 8 * (i % 4)));
}
static JSValue qjs_sha(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv)
{
    int32_t bits = 0, rounds = 1; size_t n = 0, m = 0; const uint8_t *a, *b; SHA s; uint8_t out[64], sum[64];
    (void)tv;
    if (argc < 2) return JS_NULL;
    JS_ToInt32(ctx, &bits, argv[0]);
    if (bits != 1 && bits != 256 && bits != 384 && bits != 512) return JS_NULL;
    a = bytes_arg(ctx, argv[1], &n);
    sha_start(&s, bits);
    if (argc < 3) { sha_add(&s, a, a ? n : 0); sha_end(&s, out); return JS_NewArrayBufferCopy(ctx, out, (size_t)s.len); }
    b = bytes_arg(ctx, argv[2], &m);
    if (argc > 3) JS_ToInt32(ctx, &rounds, argv[3]);
    size_t B = bits > 256 ? 128 : 64; uint8_t k[128]; SHA in, ex; int L = s.len;
    memset(k, 0, sizeof(k));
    if (n > B) { sha_add(&s, a, n); sha_end(&s, k); } else if (a) memcpy(k, a, n);
    for (size_t i = 0; i < B; i++) k[i] ^= 0x36;
    sha_start(&in, bits); sha_add(&in, k, B);
    for (size_t i = 0; i < B; i++) k[i] ^= 0x36 ^ 0x5C;
    sha_start(&ex, bits); sha_add(&ex, k, B);
    s = in; sha_add(&s, b, b ? m : 0); sha_end(&s, out);
    s = ex; sha_add(&s, out, (size_t)L); sha_end(&s, out);
    memcpy(sum, out, 64);
    for (int r = 1; r < rounds; r++)
    {
        s = in; sha_add(&s, out, (size_t)L); sha_end(&s, out);
        s = ex; sha_add(&s, out, (size_t)L); sha_end(&s, out);
        for (int i = 0; i < L; i++) sum[i] ^= out[i];
    }
    return JS_NewArrayBufferCopy(ctx, sum, (size_t)L);
}
/* __net(op, id, method, url, headers, body, flags), see on_net */
static JSValue qjs_net(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv)
{
    JS_ENGINE* js = get_eng(ctx); int32_t op = 0, id = 0, flags = 0; const char *s[3] = { 0, 0, 0 }, *text = 0; const void* body = 0; size_t len = 0; int r;
    (void)tv;
    if (!js || !js->host.on_net || argc < 2) return JS_FALSE;
    JS_ToInt32(ctx, &op, argv[0]); JS_ToInt32(ctx, &id, argv[1]);
    for (int i = 0; i < 3; i++) if (argc > 2 + i && JS_IsString(argv[2 + i])) s[i] = JS_ToCString(ctx, argv[2 + i]);
    if (argc > 5 && JS_IsString(argv[5])) body = text = JS_ToCStringLen(ctx, &len, argv[5]);
    else if (argc > 5 && JS_IsObject(argv[5]))
    {
        size_t off = 0, n = 0, each = 0; JSValue ab = JS_GetTypedArrayBuffer(ctx, argv[5], &off, &n, &each);
        if (JS_IsException(ab)) JS_FreeValue(ctx, JS_GetException(ctx));
        else { size_t all = 0; uint8_t* p = JS_GetArrayBuffer(ctx, &all, ab); body = p ? (const void*)(p + off) : (const void*)""; len = p ? n : 0; JS_FreeValue(ctx, ab); }
    }
    if (argc > 6) JS_ToInt32(ctx, &flags, argv[6]);
    r = js->host.on_net(js->host.userCtx, op, id, s[0], s[1], s[2], body, (int)len, flags);
    for (int i = 0; i < 3; i++) if (s[i]) JS_FreeCString(ctx, s[i]);
    if (text) JS_FreeCString(ctx, text);
    return JS_NewBool(ctx, r);
}
/* ---- modules */
/* An error that no script caught: the page hears of it (window.onerror), else it is written down */
static void qjs_log_exception(JS_ENGINE* js)
{
    JSContext* ctx = js->ctx; JSValue exc = JS_GetException(ctx); int told = 0;
    if (js->domMode && !js->runaway)
    {
        JSValue g = JS_GetGlobalObject(ctx), f = JS_GetPropertyStr(ctx, g, "__error");
        if (JS_IsFunction(ctx, f))
        {
            JSValue v = JS_Call(ctx, f, g, 1, &exc);
            if (JS_IsException(v)) JS_FreeValue(ctx, JS_GetException(ctx)); else told = 1;
            JS_FreeValue(ctx, v);
        }
        JS_FreeValue(ctx, f); JS_FreeValue(ctx, g);
    }
    if (!told)
    {
        const char* es = JS_ToCString(ctx, exc);
        if (es) { js_console_push(js, 2, es); JS_FreeCString(ctx, es); }
    }
    JS_FreeValue(ctx, exc);
}
/* A promise failed and nobody waits for it (yet) */
static void qjs_rejected(JSContext* ctx, JSValueConst promise, JSValueConst reason, JS_BOOL handled, void* opaque)
{
    JS_ENGINE* js = (JS_ENGINE*)opaque;
    if (!js->domMode || js->runaway) return;
    JSValue g = JS_GetGlobalObject(ctx), f = JS_GetPropertyStr(ctx, g, "__rejected");
    if (JS_IsFunction(ctx, f))
    {
        JSValueConst a[3] = { promise, reason, JS_NewBool(ctx, handled) }; JSValue v = JS_Call(ctx, f, g, 3, a);
        if (JS_IsException(v)) JS_FreeValue(ctx, JS_GetException(ctx));
        JS_FreeValue(ctx, v);
    }
    JS_FreeValue(ctx, f); JS_FreeValue(ctx, g);
}
static char* qjs_mod_name(JSContext* ctx, const char* base, const char* name, void* opaque)
{
    JS_ENGINE* js = (JS_ENGINE*)opaque; char out[2304]; const char* want = name; const char* mapped = 0; char full[2304];
    if (strncmp(name, "data:", 5) == 0) return js_strdup(ctx, name);
    int bare = !(name[0] == '/' || name[0] == '.' || strstr(name, "://"));
    if (bare)
    {
        /* Import map: the whole name, or the longest entry that ends in '/' */
        JSValue g = JS_GetGlobalObject(ctx), m = JS_GetPropertyStr(ctx, g, "__importmap");
        if (JS_IsObject(m))
        {
            char key[256]; int n = (int)strlen(name); if (n > 255) n = 255;
            for (int k = n; k > 0 && !mapped; k--)
            {
                if (k < n && name[k - 1] != '/') continue;
                memcpy(key, name, (size_t)k); key[k] = '\0';
                JSValue v = JS_GetPropertyStr(ctx, m, key);
                if (JS_IsString(v) && (mapped = JS_ToCString(ctx, v))) { snprintf(full, sizeof(full), "%s%s", mapped, name + k); want = full; }
                JS_FreeValue(ctx, v);
            }
        }
        JS_FreeValue(ctx, m); JS_FreeValue(ctx, g);
        if (!mapped) { JS_ThrowReferenceError(ctx, "module '%s' has no address", name); return 0; }
        JS_FreeCString(ctx, mapped);
    }
    if (!js->host.on_module || !js->host.on_module(js->host.userCtx, bare ? "" : base, want, out, sizeof(out), 0, 0)) { JS_ThrowReferenceError(ctx, "cannot find module '%s'", name); return 0; }
    return js_strdup(ctx, out);
}
static void qjs_mod_meta(JSContext* ctx, JSModuleDef* m, const char* url)
{
    JSValue meta = JS_GetImportMeta(ctx, m);
    if (JS_IsObject(meta)) JS_DefinePropertyValueStr(ctx, meta, "url", JS_NewString(ctx, url), JS_PROP_C_W_E);
    JS_FreeValue(ctx, meta);
}
static JSModuleDef* qjs_mod_load(JSContext* ctx, const char* url, void* opaque)
{
    JS_ENGINE* js = (JS_ENGINE*)opaque; char out[2304]; char* body = 0; int len = 0; JSValue f;
    if (strncmp(url, "data:", 5) == 0)
    {
        /* The script is in the address itself: __dataText() of js_dom4.js reads it */
        JSValue g = JS_GetGlobalObject(ctx), h = JS_GetPropertyStr(ctx, g, "__dataText"), u = JS_NewString(ctx, url), t = JS_Call(ctx, h, g, 1, &u); size_t n = 0;
        const char* s = JS_IsString(t) ? JS_ToCStringLen(ctx, &n, t) : 0;
        if (JS_IsException(t)) JS_FreeValue(ctx, JS_GetException(ctx));
        if (s && (body = (char*)malloc(n + 1))) { memcpy(body, s, n); body[n] = '\0'; len = (int)n; }
        if (s) JS_FreeCString(ctx, s);
        JS_FreeValue(ctx, t); JS_FreeValue(ctx, u); JS_FreeValue(ctx, h); JS_FreeValue(ctx, g);
        if (!body) { JS_ThrowReferenceError(ctx, "cannot read a data: module"); return 0; }
    }
    else if (!js->host.on_module || !js->host.on_module(js->host.userCtx, "", url, out, sizeof(out), &body, &len) || !body) { JS_ThrowReferenceError(ctx, "cannot load module '%s'", url); return 0; }
    qjs_run_begin(js);       /* loading does not count */
    f = JS_Eval(ctx, body, (size_t)len, url, JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    free(body);
    if (JS_IsException(f)) return 0;
    JSModuleDef* m = (JSModuleDef*)JS_VALUE_GET_PTR(f);
    qjs_mod_meta(ctx, m, url);
    JS_FreeValue(ctx, f);
    return m;
}
int js_eval_module(JS_ENGINE* js, const char* url, const char* code, int codeLen)
{
    static int serial = 0; char name[2400]; int ok = 0; char* z;
    if (!js || !js->ctx || !code || codeLen <= 0) return 0;
    if (!(z = (char*)malloc((size_t)codeLen + 1))) return 0;
    memcpy(z, code, (size_t)codeLen); z[codeLen] = '\0';
    js->scriptsExec++;
    qjs_run_begin(js);
    /* Names have to differ, or the second script inside a page would be taken for the first */
    snprintf(name, sizeof(name), "%s#jg%d", url, ++serial);
    JSValue f = JS_Eval(js->ctx, z, (size_t)codeLen, name, JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    free(z);
    if (JS_IsException(f)) qjs_log_exception(js);
    else
    {
        qjs_mod_meta(js->ctx, (JSModuleDef*)JS_VALUE_GET_PTR(f), url);
        JSValue r = JS_EvalFunction(js->ctx, f);        /* a promise */
        if (JS_IsException(r)) qjs_log_exception(js);
        else
        {
            qjs_flush_jobs(js);
            if (JS_IsObject(r) && JS_PromiseState(js->ctx, r) == JS_PROMISE_REJECTED)
            {
                JSValue e = JS_PromiseResult(js->ctx, r); const char* es = JS_ToCString(js->ctx, e);
                if (es) { js_console_push(js, 2, es); JS_FreeCString(js->ctx, es); }
                JS_FreeValue(js->ctx, e);
            }
            else ok = 1;
        }
        JS_FreeValue(js->ctx, r);
    }
    qjs_flush_jobs(js);
    js->hasDeadline = 0;
    if (js->dirtyRepaint && js->host.on_repaint) { js->dirtyRepaint = 0; js->host.on_repaint(js->host.userCtx); }
    return ok;
}
void js_import_map(JS_ENGINE* js, const char* json)
{
    if (!js || !js->ctx || !json) return;
    JSValue v = JS_ParseJSON(js->ctx, json, strlen(json), "<importmap>");
    if (JS_IsException(v)) { qjs_log_exception(js); return; }
    JSValue g = JS_GetGlobalObject(js->ctx), im = JS_GetPropertyStr(js->ctx, v, "imports");
    if (JS_IsObject(im)) JS_SetPropertyStr(js->ctx, g, "__importmap", im); else JS_FreeValue(js->ctx, im);
    JS_FreeValue(js->ctx, g); JS_FreeValue(js->ctx, v);
}
/* __module(url, code): for scripts that a script adds; without code the address is loaded */
static JSValue qjs_page_module(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv)
{
    JS_ENGINE* js = get_eng(ctx); const char *u, *c; char out[2304]; char* body = 0; int len = 0, ok = 0; size_t cl = 0;
    (void)tv;
    if (!js || argc < 2 || !(u = JS_ToCString(ctx, argv[0]))) return JS_FALSE;
    c = JS_IsString(argv[1]) ? JS_ToCStringLen(ctx, &cl, argv[1]) : 0;
    if (c) ok = js_eval_module(js, u, c, (int)cl);
    else if (js->host.on_module && js->host.on_module(js->host.userCtx, "", u, out, sizeof(out), &body, &len) && body) { ok = js_eval_module(js, out, body, len); free(body); }
    if (c) JS_FreeCString(ctx, c);
    JS_FreeCString(ctx, u);
    return JS_NewBool(ctx, ok);
}

static const double* arg_doubles(JSContext* ctx, JSValueConst v, int* n, JSValue* hold)
{
    size_t off = 0, len = 0, one = 0, all = 0; *n = 0; *hold = JS_UNDEFINED;
    if (!JS_IsObject(v)) return 0;
    *hold = JS_GetTypedArrayBuffer(ctx, v, &off, &len, &one);
    if (JS_IsException(*hold)) { JS_FreeValue(ctx, JS_GetException(ctx)); *hold = JS_UNDEFINED; return 0; }
    uint8_t* p = JS_GetArrayBuffer(ctx, &all, *hold);
    if (!p || one != 8 || off + len > all) return 0;
    *n = (int)(len / 8);
    return (const double*)(p + off);
}
/* __cv(canvas, what, state, path or text, paint, picture): see web_layout_canvas.h */
static JSValue qjs_page_cv(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv)
{
    JS_ENGINE* js = get_eng(ctx); int32_t n = 0, kind = 0, src = 0; int ns, np, nq; double out = 0; JSValue h[3]; const char* text = 0;
    (void)tv;
    if (!js || !js->host.on_canvas_draw || argc < 6) return JS_FALSE;
    JS_ToInt32(ctx, &n, argv[0]); JS_ToInt32(ctx, &kind, argv[1]); JS_ToInt32(ctx, &src, argv[5]);
    const double *s = arg_doubles(ctx, argv[2], &ns, &h[0]), *p = arg_doubles(ctx, argv[3], &np, &h[1]), *q = arg_doubles(ctx, argv[4], &nq, &h[2]);
    if (JS_IsString(argv[3])) text = JS_ToCString(ctx, argv[3]);
    int ok = js->host.on_canvas_draw(js->host.userCtx, n, kind, s, ns, p, np, text, q, nq, src, &out);
    if (text) JS_FreeCString(ctx, text);
    for (int i = 0; i < 3; i++) JS_FreeValue(ctx, h[i]);
    if (kind < 6 || kind > 7) js->dirtyRepaint = 1;
    return ok && (kind == 6 || kind == 7) ? JS_NewFloat64(ctx, out) : JS_NewBool(ctx, ok);
}
/* The bytes of a typed array */
static const uint8_t* arg_bytes(JSContext* ctx, JSValueConst v, size_t* n, JSValue* hold)
{
    size_t off = 0, one = 0, all = 0; *n = 0;
    *hold = JS_GetTypedArrayBuffer(ctx, v, &off, n, &one);
    if (JS_IsException(*hold)) { JS_FreeValue(ctx, JS_GetException(ctx)); *hold = JS_UNDEFINED; *n = 0; return 0; }
    uint8_t* p = JS_GetArrayBuffer(ctx, &all, *hold);
    if (!p || off + *n > all) { *n = 0; return 0; }
    return p + off;
}
/* __b64(Uint8Array): text */
static JSValue qjs_page_b64(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv)
{
    static const char k[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"; size_t n = 0, o = 0; JSValue h, r = JS_NULL;
    (void)tv;
    if (argc < 1) return JS_NULL;
    const uint8_t* s = arg_bytes(ctx, argv[0], &n, &h); char* out = (char*)malloc((n + 2) / 3 * 4 + 1);
    if (out)
    {
        for (size_t i = 0; i < n; i += 3)
        {
            unsigned int v = (unsigned int)s[i] << 16 | (i + 1 < n ? (unsigned int)s[i + 1] << 8 : 0) | (i + 2 < n ? s[i + 2] : 0);
            out[o++] = k[v >> 18]; out[o++] = k[v >> 12 & 63]; out[o++] = i + 1 < n ? k[v >> 6 & 63] : '='; out[o++] = i + 2 < n ? k[v & 63] : '=';
        }
        r = JS_NewStringLen(ctx, out, o); free(out);
    }
    JS_FreeValue(ctx, h);
    return r;
}
/* __unb64(text): ArrayBuffer, null when it is not base64 */
static JSValue qjs_page_unb64(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv)
{
    size_t n = 0, o = 0, k = 0; unsigned int v = 0; int pad = 0, bad = 0; JSValue r = JS_NULL;
    (void)tv;
    const char* s = argc > 0 ? JS_ToCStringLen(ctx, &n, argv[0]) : 0;
    if (!s) return JS_NULL;
    uint8_t* out = (uint8_t*)malloc(n / 4 * 3 + 4);
    for (size_t i = 0; out && i < n && !bad; i++)
    {
        char c = s[i]; int d;
        if (c == ' ' || c == '\n' || c == '\r' || c == '\t' || c == '\f') continue;
        if (c == '=') { pad++; continue; }
        d = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
        if (d < 0 || pad) { bad = 1; break; }
        v = (v << 6 | (unsigned int)d) & 0xFFFFFF;
        if ((k++ & 3) == 3) { out[o++] = (uint8_t)(v >> 16); out[o++] = (uint8_t)(v >> 8); out[o++] = (uint8_t)v; }
    }
    if ((k & 3) == 1 || pad > 2) bad = 1;
    if ((k & 3) == 2 && out) out[o++] = (uint8_t)(v >> 4);
    if ((k & 3) == 3 && out) { out[o++] = (uint8_t)(v >> 10); out[o++] = (uint8_t)(v >> 2); }
    if (out && !bad) r = JS_NewArrayBufferCopy(ctx, out, o);
    if (out) free(out);
    JS_FreeCString(ctx, s);
    return r;
}
/* __png(width, height, Uint8ClampedArray): a PNG file, not compressed */
static void png_chunk(uint8_t** w, const char* type, const uint8_t* d, size_t n, const unsigned int* t)
{
    uint8_t* p = *w; unsigned int c = 0xFFFFFFFFU;
    p[0] = (uint8_t)(n >> 24); p[1] = (uint8_t)(n >> 16); p[2] = (uint8_t)(n >> 8); p[3] = (uint8_t)n;
    memcpy(p + 4, type, 4); if (n && d != p + 8) memcpy(p + 8, d, n);
    for (size_t i = 4; i < n + 8; i++) c = t[(c ^ p[i]) & 255] ^ c >> 8;
    c = ~c; p += n + 8; p[0] = (uint8_t)(c >> 24); p[1] = (uint8_t)(c >> 16); p[2] = (uint8_t)(c >> 8); p[3] = (uint8_t)c;
    *w = p + 4;
}
static JSValue qjs_page_png(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv)
{
    static unsigned int t[256]; static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10}; int32_t w = 0, h = 0; size_t n = 0; JSValue hold, r = JS_NULL;
    (void)tv;
    if (argc < 3) return JS_NULL;
    JS_ToInt32(ctx, &w, argv[0]); JS_ToInt32(ctx, &h, argv[1]);
    const uint8_t* s = arg_bytes(ctx, argv[2], &n, &hold);
    if (s && w > 0 && h > 0 && w <= 8192 && h <= 8192 && (size_t)w * (size_t)h * 4 <= n)
    {
        size_t row = (size_t)w * 4 + 1, raw = row * (size_t)h, blocks = (raw + 65534) / 65535, z = raw + blocks * 5 + 6, at = 0, y = 0, x = 0; uint8_t hd[13] = {0}, *out = (uint8_t*)malloc(z + 100), *p = out, *q; unsigned int a = 1, b = 0;
        if (!t[1]) for (unsigned int i = 0; i < 256; i++) { unsigned int c = i; for (int k = 0; k < 8; k++) c = c & 1 ? c >> 1 ^ 0xEDB88320U : c >> 1; t[i] = c; }
        if (out)
        {
            memcpy(p, sig, 8); p += 8;
            hd[0] = (uint8_t)(w >> 24); hd[1] = (uint8_t)(w >> 16); hd[2] = (uint8_t)(w >> 8); hd[3] = (uint8_t)w; hd[4] = (uint8_t)(h >> 24); hd[5] = (uint8_t)(h >> 16); hd[6] = (uint8_t)(h >> 8); hd[7] = (uint8_t)h; hd[8] = 8; hd[9] = 6;
            png_chunk(&p, "IHDR", hd, 13, t);
            q = p + 8; *q++ = 0x78; *q++ = 1;
            while (at < raw)
            {
                size_t l = raw - at > 65535 ? 65535 : raw - at;
                *q++ = at + l == raw; *q++ = (uint8_t)l; *q++ = (uint8_t)(l >> 8); *q++ = (uint8_t)~l; *q++ = (uint8_t)(~l >> 8);
                for (size_t i = 0; i < l; i++) { uint8_t c = x ? s[y * (row - 1) + x - 1] : 0; if (++x == row) { x = 0; y++; } *q++ = c; a += c; if (a >= 65521) a -= 65521; b += a; if (b >= 65521) b -= 65521; }
                at += l;
            }
            *q++ = (uint8_t)(b >> 8); *q++ = (uint8_t)b; *q++ = (uint8_t)(a >> 8); *q++ = (uint8_t)a;
            png_chunk(&p, "IDAT", p + 8, z, t); png_chunk(&p, "IEND", 0, 0, t);
            r = JS_NewArrayBufferCopy(ctx, out, (size_t)(p - out)); free(out);
        }
    }
    JS_FreeValue(ctx, hold);
    return r;
}
static JSValue qjs_page_canvas(JSContext* ctx, JSValueConst tv, int argc, JSValueConst* argv)
{
    JS_ENGINE* js = get_eng(ctx); int32_t n = 0; int w = 0, h = 0; char id[32];
    (void)tv;
    if (!js || !js->host.on_canvas_get || argc < 2) return JS_NULL;
    JS_ToInt32(ctx, &n, argv[0]);
    snprintf(id, sizeof(id), "__w%d", (int)n);
    WEB_CANVAS* cv = (WEB_CANVAS*)js->host.on_canvas_get(js->host.userCtx, id, &w, &h);
    return cv ? qjs_make_ctx2d(ctx, cv, id, argv[1]) : JS_NULL;
}

static void qjs_install_dom(JSContext* ctx)
{
    JSValue global = JS_GetGlobalObject(ctx);

    /* console */
    JSValue cons = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, cons, "log",     JS_NewCFunction(ctx, qjs_console_log,   "log",   1));
    JS_SetPropertyStr(ctx, cons, "info",    JS_NewCFunction(ctx, qjs_console_log,   "info",  1));
    JS_SetPropertyStr(ctx, cons, "debug",   JS_NewCFunction(ctx, qjs_console_log,   "debug", 1));
    JS_SetPropertyStr(ctx, cons, "warn",    JS_NewCFunction(ctx, qjs_console_warn,  "warn",  1));
    JS_SetPropertyStr(ctx, cons, "error",   JS_NewCFunction(ctx, qjs_console_error, "error", 1));
    JS_SetPropertyStr(ctx, cons, "clear",   JS_NewCFunction(ctx, qjs_console_clear, "clear", 0));
    JS_SetPropertyStr(ctx, cons, "assert",  JS_NewCFunction(ctx, qjs_console_assert,"assert", 2));
    JS_SetPropertyStr(ctx, cons, "time",    JS_NewCFunction(ctx, qjs_console_time,  "time",  1));
    JS_SetPropertyStr(ctx, cons, "timeEnd", JS_NewCFunction(ctx, qjs_console_time_end,"timeEnd",1));
    JS_SetPropertyStr(ctx, global, "console", cons);

    /* performance */
    JSValue perf = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, perf, "now", JS_NewCFunction(ctx, qjs_perf_now, "now", 0));
    JS_SetPropertyStr(ctx, global, "performance", perf);

    /* navigator */
    JSValue nav = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, nav, "userAgent", JS_NewString(ctx, "Mozilla/5.0 (JGOS; Win64; x64) JGWebBrowser/6.0 HTML5 QuickJS/2025"));
    JS_SetPropertyStr(ctx, nav, "language", JS_NewString(ctx, "ko-KR"));
    JS_SetPropertyStr(ctx, nav, "platform", JS_NewString(ctx, "Win64"));
    JS_SetPropertyStr(ctx, nav, "onLine", JS_NewBool(ctx, 1));
    JS_SetPropertyStr(ctx, nav, "cookieEnabled", JS_NewBool(ctx, 1));
    JS_SetPropertyStr(ctx, nav, "hardwareConcurrency", JS_NewInt32(ctx, 4));
    JS_SetPropertyStr(ctx, global, "navigator", nav);

    /* screen */
    JSValue scr = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, scr, "width", JS_NewInt32(ctx, 1920));
    JS_SetPropertyStr(ctx, scr, "height", JS_NewInt32(ctx, 1080));
    JS_SetPropertyStr(ctx, scr, "availWidth", JS_NewInt32(ctx, 1920));
    JS_SetPropertyStr(ctx, scr, "availHeight", JS_NewInt32(ctx, 1044));
    JS_SetPropertyStr(ctx, scr, "colorDepth", JS_NewInt32(ctx, 32));
    JS_SetPropertyStr(ctx, scr, "pixelDepth", JS_NewInt32(ctx, 32));
    JS_SetPropertyStr(ctx, global, "screen", scr);

    /* history */
    JSValue hist = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, hist, "back", JS_NewCFunction2(ctx, (JSCFunction*)qjs_hist_nav, "back", 0, JS_CFUNC_generic_magic, -1));
    JS_SetPropertyStr(ctx, hist, "forward", JS_NewCFunction2(ctx, (JSCFunction*)qjs_hist_nav, "forward", 0, JS_CFUNC_generic_magic, 1));
    JS_SetPropertyStr(ctx, hist, "go", JS_NewCFunction2(ctx, (JSCFunction*)qjs_hist_nav, "go", 1, JS_CFUNC_generic_magic, 0));
    JS_SetPropertyStr(ctx, hist, "pushState", JS_NewCFunction(ctx, qjs_elem_noop, "pushState", 3));
    JS_SetPropertyStr(ctx, hist, "replaceState", JS_NewCFunction(ctx, qjs_elem_noop, "replaceState", 3));
    JS_SetPropertyStr(ctx, global, "history", hist);

    /* location */
    JSValue loc = JS_NewObject(ctx);
    JSAtom aHref = JS_NewAtom(ctx, "href");
    JS_DefinePropertyGetSet(ctx, loc, aHref,
        JS_NewCFunction2(ctx, (JSCFunction*)qjs_loc_get_href, "get href", 0, JS_CFUNC_getter, 0),
        JS_NewCFunction2(ctx, (JSCFunction*)qjs_loc_set_href, "set href", 1, JS_CFUNC_setter, 0),
        JS_PROP_CONFIGURABLE);
    JS_FreeAtom(ctx, aHref);
    JS_SetPropertyStr(ctx, loc, "assign",  JS_NewCFunction(ctx, qjs_loc_nav_fn, "assign", 1));
    JS_SetPropertyStr(ctx, loc, "replace", JS_NewCFunction(ctx, qjs_loc_nav_fn, "replace", 1));
    JS_SetPropertyStr(ctx, loc, "reload",  JS_NewCFunction(ctx, qjs_loc_nav_fn, "reload", 0));
    JS_SetPropertyStr(ctx, global, "location", loc);

    /* Internal native helpers consumed by kWebApiBootstrap */
    JS_SetPropertyStr(ctx, global, "__qjs_storage_op", JS_NewCFunction(ctx, qjs_storage_op, "__qjs_storage_op", 5));
    JS_SetPropertyStr(ctx, global, "__qjs_http_sync",  JS_NewCFunction(ctx, qjs_http_sync,  "__qjs_http_sync",  4));
    JS_SetPropertyStr(ctx, global, "__qjs_rand_bytes", JS_NewCFunction(ctx, qjs_rand_bytes, "__qjs_rand_bytes", 1));

    /* Run JS Web API bootstrap first so __jgMakeClassList exists for document.body / elements */
    JSValue boot = JS_Eval(ctx, kWebApiBootstrap, strlen(kWebApiBootstrap), "<webapi>", JS_EVAL_TYPE_GLOBAL);
    JS_FreeValue(ctx, boot);

    /* document */
    JSValue doc = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, doc, "write",                   JS_NewCFunction(ctx, qjs_doc_write, "write", 1));
    JS_SetPropertyStr(ctx, doc, "writeln",                 JS_NewCFunction(ctx, qjs_doc_write, "writeln", 1));
    JS_SetPropertyStr(ctx, doc, "getElementById",          JS_NewCFunction(ctx, qjs_get_elem_by_id, "getElementById", 1));
    JS_SetPropertyStr(ctx, doc, "querySelector",           JS_NewCFunction2(ctx, (JSCFunction*)qjs_dom_query_fn, "querySelector", 1, JS_CFUNC_generic_magic, 0));
    JS_SetPropertyStr(ctx, doc, "querySelectorAll",        JS_NewCFunction2(ctx, (JSCFunction*)qjs_dom_query_fn, "querySelectorAll", 1, JS_CFUNC_generic_magic, 1));
    JS_SetPropertyStr(ctx, doc, "getElementsByTagName",    JS_NewCFunction2(ctx, (JSCFunction*)qjs_dom_query_fn, "getElementsByTagName", 1, JS_CFUNC_generic_magic, 2));
    JS_SetPropertyStr(ctx, doc, "getElementsByClassName",  JS_NewCFunction2(ctx, (JSCFunction*)qjs_dom_query_fn, "getElementsByClassName", 1, JS_CFUNC_generic_magic, 3));
    JS_SetPropertyStr(ctx, doc, "createElement",           JS_NewCFunction(ctx, qjs_doc_create_elem, "createElement", 1));
    JS_SetPropertyStr(ctx, doc, "createTextNode",          JS_NewCFunction(ctx, qjs_doc_create_text, "createTextNode", 1));
    JS_SetPropertyStr(ctx, doc, "addEventListener",        JS_NewCFunction2(ctx, (JSCFunction*)qjs_ev_add, "addEventListener", 2, JS_CFUNC_generic_magic, 2));
    JS_SetPropertyStr(ctx, doc, "removeEventListener",     JS_NewCFunction2(ctx, (JSCFunction*)qjs_ev_remove, "removeEventListener", 2, JS_CFUNC_generic_magic, 2));
    JS_SetPropertyStr(ctx, doc, "readyState",              JS_NewString(ctx, "complete"));

    JSAtom aTitle = JS_NewAtom(ctx, "title");
    JS_DefinePropertyGetSet(ctx, doc, aTitle,
        JS_NewCFunction2(ctx, (JSCFunction*)qjs_doc_get_title, "get title", 0, JS_CFUNC_getter, 0),
        JS_NewCFunction2(ctx, (JSCFunction*)qjs_doc_set_title, "set title", 1, JS_CFUNC_setter, 0), JS_PROP_CONFIGURABLE);
    JS_FreeAtom(ctx, aTitle);

    JSAtom aUrl = JS_NewAtom(ctx, "URL");
    JS_DefinePropertyGetSet(ctx, doc, aUrl,
        JS_NewCFunction2(ctx, (JSCFunction*)qjs_loc_get_href, "get URL", 0, JS_CFUNC_getter, 0),
        JS_UNDEFINED, JS_PROP_CONFIGURABLE);
    JS_FreeAtom(ctx, aUrl);

    JSAtom aCookie = JS_NewAtom(ctx, "cookie");
    JS_DefinePropertyGetSet(ctx, doc, aCookie,
        JS_NewCFunction2(ctx, (JSCFunction*)qjs_doc_get_cookie, "get cookie", 0, JS_CFUNC_getter, 0),
        JS_NewCFunction2(ctx, (JSCFunction*)qjs_doc_set_cookie, "set cookie", 1, JS_CFUNC_setter, 0), JS_PROP_CONFIGURABLE);
    JS_FreeAtom(ctx, aCookie);

    JS_SetPropertyStr(ctx, doc, "body",            qjs_make_elem(ctx, "body"));
    JS_SetPropertyStr(ctx, doc, "head",            qjs_make_elem(ctx, "head"));
    JS_SetPropertyStr(ctx, doc, "documentElement", qjs_make_elem(ctx, "html"));
    JS_SetPropertyStr(ctx, global, "document", doc);

    /* window globals, dialogs, timers, base64, scroll */
    JS_SetPropertyStr(ctx, global, "window",               JS_DupValue(ctx, global));
    JS_SetPropertyStr(ctx, global, "self",                 JS_DupValue(ctx, global));
    JS_SetPropertyStr(ctx, global, "globalThis",           JS_DupValue(ctx, global));
    JS_SetPropertyStr(ctx, global, "alert",                JS_NewCFunction(ctx, qjs_alert, "alert", 1));
    JS_SetPropertyStr(ctx, global, "confirm",              JS_NewCFunction(ctx, qjs_confirm, "confirm", 1));
    JS_SetPropertyStr(ctx, global, "prompt",               JS_NewCFunction(ctx, qjs_prompt, "prompt", 2));
    JS_SetPropertyStr(ctx, global, "atob",                 JS_NewCFunction(ctx, qjs_atob, "atob", 1));
    JS_SetPropertyStr(ctx, global, "btoa",                 JS_NewCFunction(ctx, qjs_btoa, "btoa", 1));
    JS_SetPropertyStr(ctx, global, "setTimeout",           JS_NewCFunction(ctx, qjs_set_timeout, "setTimeout", 2));
    JS_SetPropertyStr(ctx, global, "setInterval",          JS_NewCFunction(ctx, qjs_set_interval, "setInterval", 2));
    JS_SetPropertyStr(ctx, global, "requestAnimationFrame",JS_NewCFunction(ctx, qjs_raf, "requestAnimationFrame", 1));
    JS_SetPropertyStr(ctx, global, "clearTimeout",         JS_NewCFunction(ctx, qjs_clear_timer, "clearTimeout", 1));
    JS_SetPropertyStr(ctx, global, "clearInterval",        JS_NewCFunction(ctx, qjs_clear_timer, "clearInterval", 1));
    JS_SetPropertyStr(ctx, global, "cancelAnimationFrame", JS_NewCFunction(ctx, qjs_clear_timer, "cancelAnimationFrame", 1));
    JS_SetPropertyStr(ctx, global, "addEventListener",     JS_NewCFunction2(ctx, (JSCFunction*)qjs_ev_add, "addEventListener", 2, JS_CFUNC_generic_magic, 1));
    JS_SetPropertyStr(ctx, global, "removeEventListener",  JS_NewCFunction2(ctx, (JSCFunction*)qjs_ev_remove, "removeEventListener", 2, JS_CFUNC_generic_magic, 1));
    JS_SetPropertyStr(ctx, global, "scrollTo",             JS_NewCFunction2(ctx, (JSCFunction*)qjs_win_scroll_to, "scrollTo", 2, JS_CFUNC_generic_magic, 0));
    JS_SetPropertyStr(ctx, global, "scrollBy",             JS_NewCFunction2(ctx, (JSCFunction*)qjs_win_scroll_to, "scrollBy", 2, JS_CFUNC_generic_magic, 1));

    JSAtom aW = JS_NewAtom(ctx, "innerWidth"), aH = JS_NewAtom(ctx, "innerHeight"), aSY = JS_NewAtom(ctx, "scrollY");
    JS_DefinePropertyGetSet(ctx, global, aW, JS_NewCFunction2(ctx, (JSCFunction*)qjs_win_viewport_get, "innerWidth", 0, JS_CFUNC_getter_magic, 0), JS_UNDEFINED, JS_PROP_CONFIGURABLE);
    JS_DefinePropertyGetSet(ctx, global, aH, JS_NewCFunction2(ctx, (JSCFunction*)qjs_win_viewport_get, "innerHeight", 0, JS_CFUNC_getter_magic, 1), JS_UNDEFINED, JS_PROP_CONFIGURABLE);
    JS_DefinePropertyGetSet(ctx, global, aSY, JS_NewCFunction2(ctx, (JSCFunction*)qjs_win_viewport_get, "scrollY", 0, JS_CFUNC_getter_magic, 2), JS_UNDEFINED, JS_PROP_CONFIGURABLE);
    JS_FreeAtom(ctx, aW); JS_FreeAtom(ctx, aH); JS_FreeAtom(ctx, aSY);

    /* Ensure queueMicrotask is available */
    const char* qmt = "if(typeof queueMicrotask==='undefined')globalThis.queueMicrotask=function(fn){Promise.resolve().then(fn);};";
    JSValue qr = JS_Eval(ctx, qmt, strlen(qmt), "<qm>", JS_EVAL_TYPE_GLOBAL);
    JS_FreeValue(ctx, qr);

    JS_ENGINE* js = get_eng(ctx);
    js->domMode = 0;
    if (js->host.on_dom && js->host.on_dom(js->host.userCtx, 0, 0, 0, 0, 0, 0))
    {
        JS_SetPropertyStr(ctx, global, "__dom", JS_NewCFunction(ctx, qjs_dom, "__dom", 5));
        JS_SetPropertyStr(ctx, global, "__dec", JS_NewCFunction(ctx, qjs_dec, "__dec", 3));
        JS_SetPropertyStr(ctx, global, "__enc", JS_NewCFunction(ctx, qjs_enc, "__enc", 1));
        JS_SetPropertyStr(ctx, global, "__zip", JS_NewCFunction(ctx, qjs_zip, "__zip", 2));
        JS_SetPropertyStr(ctx, global, "__aes", JS_NewCFunction(ctx, qjs_aes, "__aes", 4));
        JS_SetPropertyStr(ctx, global, "__sha", JS_NewCFunction(ctx, qjs_sha, "__sha", 4));
        JS_SetPropertyStr(ctx, global, "__net", JS_NewCFunction(ctx, qjs_net, "__net", 7));
        JS_SetPropertyStr(ctx, global, "__module", JS_NewCFunction(ctx, qjs_page_module, "__module", 2));
        JS_SetPropertyStr(ctx, global, "__b64", JS_NewCFunction(ctx, qjs_page_b64, "__b64", 1));
        JS_SetPropertyStr(ctx, global, "__unb64", JS_NewCFunction(ctx, qjs_page_unb64, "__unb64", 1));
        JS_SetPropertyStr(ctx, global, "__png", JS_NewCFunction(ctx, qjs_page_png, "__png", 3));
        JS_SetPropertyStr(ctx, global, "__cv", JS_NewCFunction(ctx, qjs_page_cv, "__cv", 6));
        JS_SetPropertyStr(ctx, global, "__canvas", JS_NewCFunction(ctx, qjs_page_canvas, "__canvas", 2));
        JSValue v = JS_Eval(ctx, kDomBootstrap, sizeof(kDomBootstrap) - 1, "<dom>", JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(v))
        {
            JSValue exc = JS_GetException(ctx); const char* es = JS_ToCString(ctx, exc);
            if (es) { js_console_push(js, 2, es); JS_FreeCString(ctx, es); }
            JS_FreeValue(ctx, exc);
        }
        else { js->domMode = 1; JS_SetHostPromiseRejectionTracker(JS_GetRuntime(ctx), qjs_rejected, js); }
        JS_FreeValue(ctx, v);
    }

    JS_FreeValue(ctx, global);
}

static void qjs_init_vm(JS_ENGINE* js)
{
    js->rt = JS_NewRuntime();
    if (!js->rt) return;
    if (g_ctx2dClassId == 0) JS_NewClassID(&g_ctx2dClassId);
    static const JSClassDef kCtx2dDef = { "CanvasRenderingContext2D", qjs_ctx2d_finalizer };
    JS_NewClass(js->rt, g_ctx2dClassId, &kCtx2dDef);

    JS_SetMemoryLimit(js->rt, 512U * 1024U * 1024U);
    {
        /* Three quarters of the real stack of this thread (from its TEB) */
        unsigned long long top = 0, low = 0, room;
        __asm__ volatile ("movq %%gs:0x08, %0" : "=r"(top));
        __asm__ volatile ("movq %%gs:0x10, %0" : "=r"(low));
        room = top > low ? (top - low) / 4 * 3 : 96U * 1024U;
        JS_SetMaxStackSize(js->rt, room > 6U * 1024U * 1024U ? 6U * 1024U * 1024U : room);
    }
    JS_SetInterruptHandler(js->rt, qjs_interrupt_handler, js);
    js->runaway = 0;
    JS_SetModuleLoaderFunc(js->rt, qjs_mod_name, qjs_mod_load, js);
    js->ctx = JS_NewContext(js->rt);
    if (!js->ctx) { JS_FreeRuntime(js->rt); js->rt = 0; return; }
    JS_SetContextOpaque(js->ctx, js);
    js->startTickMs = js->host.get_tick ? js->host.get_tick(js->host.userCtx) : 0;
    js->rngState = 0xA5A55A5AU ^ js->startTickMs;
    qjs_install_dom(js->ctx);
}

static void qjs_free_vm(JS_ENGINE* js)
{
    if (!js) return;
    if (js->ctx)
    {
        for (int i = 0; i < JS_MAX_TIMERS; i++)
        {
            if (js->timers[i].active)
            {
                JS_FreeValue(js->ctx, js->timers[i].cb);
                js->timers[i].active = 0;
            }
        }
        for (int i = 0; i < JS_MAX_LISTENERS; i++)
        {
            if (js->listeners[i].active)
            {
                JS_FreeValue(js->ctx, js->listeners[i].fn);
                js->listeners[i].active = 0;
            }
        }
        JS_FreeContext(js->ctx);
        js->ctx = 0;
    }
    if (js->rt) { JS_FreeRuntime(js->rt); js->rt = 0; }
}

JS_ENGINE* js_create(const JS_HOST* host)
{
    JS_ENGINE* js = (JS_ENGINE*)calloc(1, sizeof(JS_ENGINE));
    if (!js) return 0;
    if (host) js->host = *host;
    qjs_init_vm(js);
    return js;
}

void js_destroy(JS_ENGINE* js)
{
    if (!js) return;
    qjs_free_vm(js);
    free(js);
}

void js_reset(JS_ENGINE* js)
{
    if (!js) return;
    qjs_free_vm(js);
    js->consoleCount = 0;
    js->scriptsExec = 0;
    js->dirtyRepaint = 0;
    qjs_init_vm(js);
}

int js_eval(JS_ENGINE* js, const char* code, int codeLen, char* outResult, int outCap)
{
    if (!js || !js->ctx || !code) return 0;
    if (outResult && outCap > 0) outResult[0] = '\0';
    if (codeLen < 0) codeLen = (int)strlen(code);
    if (codeLen <= 0) return 1;

    js->scriptsExec++;
    qjs_run_begin(js);

    JSValue val;
    if (code[codeLen] == '\0')
    {
        val = JS_Eval(js->ctx, code, (size_t)codeLen, "<page>", JS_EVAL_TYPE_GLOBAL);
    }
    else
    {
        char* zbuf = (char*)malloc((size_t)codeLen + 1);
        if (!zbuf) { js->hasDeadline = 0; return 0; }
        memcpy(zbuf, code, (size_t)codeLen);
        zbuf[codeLen] = '\0';
        val = JS_Eval(js->ctx, zbuf, (size_t)codeLen, "<page>", JS_EVAL_TYPE_GLOBAL);
        free(zbuf);
    }
    qjs_flush_jobs(js);
    js->hasDeadline = 0;

    if (JS_IsException(val))
    {
        JSValue exc = JS_GetException(js->ctx);
        const char* es = JS_ToCString(js->ctx, exc);
        if (es)
        {
            if (outResult && outCap > 0) qjs_scopy(outResult, es, outCap);
            JS_FreeCString(js->ctx, es);
        }
        JS_Throw(js->ctx, exc);
        qjs_log_exception(js);
        JS_FreeValue(js->ctx, val);
        if (js->dirtyRepaint && js->host.on_repaint) { js->dirtyRepaint = 0; js->host.on_repaint(js->host.userCtx); }
        return 0;
    }

    if (outResult && outCap > 0 && !JS_IsUndefined(val))
    {
        const char* s = JS_ToCString(js->ctx, val);
        if (s) { qjs_scopy(outResult, s, outCap); JS_FreeCString(js->ctx, s); }
    }
    JS_FreeValue(js->ctx, val);
    if (js->dirtyRepaint && js->host.on_repaint) { js->dirtyRepaint = 0; js->host.on_repaint(js->host.userCtx); }
    return 1;
}

int js_tick_timers(JS_ENGINE* js, unsigned int nowMs)
{
    if (!js || !js->ctx) return 0;
    int fired = 0;
    for (int i = 0; i < JS_MAX_TIMERS; i++)
    {
        if (js->timers[i].active && (int)(nowMs - js->timers[i].fireAtMs) >= 0)
        {
            JSValue cb = js->timers[i].cb;
            int isInt = js->timers[i].isInterval;
            int isRaf = js->timers[i].isRaf;
            if (isInt)
                js->timers[i].fireAtMs = nowMs + js->timers[i].intervalMs;
            else
            {
                js->timers[i].active = 0;
                js->timers[i].cb = JS_UNDEFINED;
            }

            if (JS_IsFunction(js->ctx, cb))
            {
                qjs_run_begin(js);
                JSValue arg = JS_NewFloat64(js->ctx, (double)(nowMs - js->startTickMs));
                JSValue ret = JS_Call(js->ctx, cb, JS_UNDEFINED, isRaf ? 1 : 0, isRaf ? &arg : 0);
                qjs_flush_jobs(js);
                js->hasDeadline = 0;
                JS_FreeValue(js->ctx, arg);
                if (JS_IsException(ret))
                {
                    qjs_log_exception(js);
                }
                JS_FreeValue(js->ctx, ret);
            }
            else if (JS_IsString(cb))
            {
                const char* s = JS_ToCString(js->ctx, cb);
                if (s) { js_eval(js, s, (int)strlen(s), 0, 0); JS_FreeCString(js->ctx, s); }
            }
            if (!isInt) JS_FreeValue(js->ctx, cb);
            fired++;
        }
    }
    if (js->dirtyRepaint && js->host.on_repaint) { js->dirtyRepaint = 0; js->host.on_repaint(js->host.userCtx); }
    return fired;
}

int js_has_page(const JS_ENGINE* js) { return js && js->ctx && js->domMode; }

static int qjs_page_call(JS_ENGINE* js, const char* fn, int argc, JSValue* argv)
{
    JSValue g = JS_GetGlobalObject(js->ctx), f = JS_GetPropertyStr(js->ctx, g, fn); int r = 0;
    qjs_run_begin(js);
    if (JS_IsFunction(js->ctx, f))
    {
        JSValue v = JS_Call(js->ctx, f, g, argc, argv);
        if (JS_IsException(v))
        {
            qjs_log_exception(js);
        }
        else r = JS_ToBool(js->ctx, v) > 0;
        JS_FreeValue(js->ctx, v);
    }
    qjs_flush_jobs(js);
    js->hasDeadline = 0;
    for (int i = 0; i < argc; i++) JS_FreeValue(js->ctx, argv[i]);
    JS_FreeValue(js->ctx, f);
    JS_FreeValue(js->ctx, g);
    if (js->dirtyRepaint && js->host.on_repaint) { js->dirtyRepaint = 0; js->host.on_repaint(js->host.userCtx); }
    return r;
}
int js_page_event(JS_ENGINE* js, int node, const char* type, int x, int y, int key, int ctrl, int shift)
{
    if (!js_has_page(js)) return 0;
    JSContext* c = js->ctx;
    JSValue a[7] = { JS_NewInt32(c, node), JS_NewString(c, type), JS_NewInt32(c, x), JS_NewInt32(c, y), JS_NewInt32(c, key), JS_NewBool(c, ctrl), JS_NewBool(c, shift) };
    return qjs_page_call(js, "__fire", 7, a);
}
void js_net_event(JS_ENGINE* js, int id, int what, int status, const char* hdrs, const char* url, const void* data, int len)
{
    if (!js_has_page(js)) return;
    JSContext* c = js->ctx;
    JSValue a[6] = { JS_NewInt32(c, id), JS_NewInt32(c, what), JS_NewInt32(c, status), JS_NewString(c, hdrs), JS_NewString(c, url), JS_NewArrayBufferCopy(c, (const uint8_t*)data, (size_t)len) };
    qjs_page_call(js, "__netev", 6, a);
}
void js_current_script(JS_ENGINE* js, int node)
{
    if (!js_has_page(js)) return;
    JSValue a[1] = { JS_NewInt32(js->ctx, node) };
    qjs_page_call(js, "__script", 1, a);
}

int js_dispatch_event(JS_ENGINE* js, const char* targetId, const char* eventType, int x, int y, int keyCode)
{
    if (!js || !js->ctx || !targetId || !eventType) return 0;
    if (js->domMode) return !js_page_event(js, strcmp(targetId, "__window__") == 0 ? -2 : -1, eventType, x, y, keyCode, 0, 0);
    int fired = 0;
    JSValue ev = JS_NewObject(js->ctx);
    JS_SetPropertyStr(js->ctx, ev, "type", JS_NewString(js->ctx, eventType));
    JS_SetPropertyStr(js->ctx, ev, "clientX", JS_NewInt32(js->ctx, x));
    JS_SetPropertyStr(js->ctx, ev, "clientY", JS_NewInt32(js->ctx, y));
    JS_SetPropertyStr(js->ctx, ev, "offsetX", JS_NewInt32(js->ctx, x));
    JS_SetPropertyStr(js->ctx, ev, "offsetY", JS_NewInt32(js->ctx, y));
    JS_SetPropertyStr(js->ctx, ev, "keyCode", JS_NewInt32(js->ctx, keyCode));
    JS_SetPropertyStr(js->ctx, ev, "defaultPrevented", JS_NewBool(js->ctx, 0));
    JSValue tgt = (targetId[0] && targetId[0] != '_') ? qjs_make_elem(js->ctx, targetId) : JS_NULL;
    JS_SetPropertyStr(js->ctx, ev, "target", JS_DupValue(js->ctx, tgt));
    JS_SetPropertyStr(js->ctx, ev, "currentTarget", JS_DupValue(js->ctx, tgt));
    JS_SetPropertyStr(js->ctx, ev, "preventDefault", JS_NewCFunction(js->ctx, qjs_elem_noop, "preventDefault", 0));
    JS_SetPropertyStr(js->ctx, ev, "stopPropagation", JS_NewCFunction(js->ctx, qjs_elem_noop, "stopPropagation", 0));

    qjs_run_begin(js);

    for (int i = 0; i < JS_MAX_LISTENERS; i++)
    {
        if (js->listeners[i].active && strcmp(js->listeners[i].targetId, targetId) == 0 &&
            strcmp(js->listeners[i].type, eventType) == 0)
        {
            JSValue ret = JS_Call(js->ctx, js->listeners[i].fn, tgt, 1, &ev);
            if (JS_IsException(ret))
            {
                JSValue exc = JS_GetException(js->ctx);
                const char* es = JS_ToCString(js->ctx, exc);
                if (es) { js_console_push(js, 2, es); JS_FreeCString(js->ctx, es); }
                JS_FreeValue(js->ctx, exc);
            }
            JS_FreeValue(js->ctx, ret);
            fired++;
        }
    }
    /* Also check window.onload = fn if eventType == "load" */
    if (strcmp(targetId, "__window__") == 0 && strcmp(eventType, "load") == 0)
    {
        JSValue g = JS_GetGlobalObject(js->ctx);
        JSValue ol = JS_GetPropertyStr(js->ctx, g, "onload");
        if (JS_IsFunction(js->ctx, ol))
        {
            JSValue ret = JS_Call(js->ctx, ol, g, 1, &ev);
            JS_FreeValue(js->ctx, ret);
            fired++;
        }
        JS_FreeValue(js->ctx, ol);
        JS_FreeValue(js->ctx, g);
    }

    qjs_flush_jobs(js);
    js->hasDeadline = 0;
    JS_FreeValue(js->ctx, tgt);
    JS_FreeValue(js->ctx, ev);
    if (js->dirtyRepaint && js->host.on_repaint) { js->dirtyRepaint = 0; js->host.on_repaint(js->host.userCtx); }
    return fired;
}

int js_console_count(const JS_ENGINE* js) { return js ? js->consoleCount : 0; }
const char* js_console_line(const JS_ENGINE* js, int idx, int* outLevel)
{
    if (!js || idx < 0 || idx >= js->consoleCount) return "";
    if (outLevel) *outLevel = js->consoleLvl[idx];
    return js->consoleBuf[idx];
}
void js_console_clear(JS_ENGINE* js) { if (js) js->consoleCount = 0; }
int js_scripts_executed(const JS_ENGINE* js) { return js ? js->scriptsExec : 0; }
int js_has_pending_timers(const JS_ENGINE* js)
{
    if (!js) return 0;
    for (int i = 0; i < JS_MAX_TIMERS; i++)
        if (js->timers[i].active) return 1;
    return 0;
}
