/*
 * js_quickjs.c - Full ES2023 QuickJS Engine Adapter for JG OS webbrowser.exe
 *
 * Implements the exact js_engine.h interface using bellard/quickjs so
 * webbrowser.c requires zero API changes while gaining full ES2023 JS,
 * RegExp, JSON, TypedArray, Map/Set, Promise, and YouTube decipher capability.
 */

#include "js_engine.h"
#include "QuickJS/compat/stdlib.h"
#include "QuickJS/compat/string.h"
#include "QuickJS/compat/stdio.h"
#include "QuickJS/src/quickjs.h"

typedef struct {
    int          active;
    unsigned int fireAtMs;
    JSValue      cb;
} QJS_TIMER;

struct JS_ENGINE {
    JS_HOST    host;
    JSRuntime* rt;
    JSContext* ctx;
    char       consoleBuf[JS_MAX_CONSOLE][JS_CONSOLE_LINE];
    int        consoleLvl[JS_MAX_CONSOLE];
    int        consoleCount;
    int        scriptsExec;
    QJS_TIMER  timers[JS_MAX_TIMERS];
    unsigned int evalDeadlineMs;
    int        hasDeadline;
};

static int qjs_interrupt_handler(JSRuntime* rt, void* opaque)
{
    (void)rt;
    JS_ENGINE* js = (JS_ENGINE*)opaque;
    if (!js || !js->hasDeadline || !js->host.get_tick) return 0;
    unsigned int now = js->host.get_tick(js->host.userCtx);
    return ((int)(now - js->evalDeadlineMs) >= 0) ? 1 : 0;
}

static void qjs_scopy(char* dst, const char* src, int cap)
{
    if (!dst || cap <= 0) return;
    int i = 0;
    if (src) { while (src[i] && i < cap - 1) { dst[i] = src[i]; i++; } }
    dst[i] = '\0';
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

static JS_ENGINE* get_eng(JSContext* ctx)
{
    return (JS_ENGINE*)JS_GetContextOpaque(ctx);
}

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

static JSValue qjs_console_log(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv)
{ (void)this_val; return qjs_console_common(ctx, 0, argc, argv); }
static JSValue qjs_console_warn(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv)
{ (void)this_val; return qjs_console_common(ctx, 1, argc, argv); }
static JSValue qjs_console_error(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv)
{ (void)this_val; return qjs_console_common(ctx, 2, argc, argv); }

static JSValue qjs_alert(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv)
{
    (void)this_val;
    JS_ENGINE* js = get_eng(ctx);
    const char* s = (argc > 0) ? JS_ToCString(ctx, argv[0]) : "";
    if (js && js->host.on_alert && s) js->host.on_alert(js->host.userCtx, s);
    if (argc > 0 && s) JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

static JSValue qjs_doc_write(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv)
{
    (void)this_val;
    JS_ENGINE* js = get_eng(ctx);
    if (js && js->host.on_doc_write && argc > 0)
    {
        const char* s = JS_ToCString(ctx, argv[0]);
        if (s) { js->host.on_doc_write(js->host.userCtx, s); JS_FreeCString(ctx, s); }
    }
    return JS_UNDEFINED;
}

static JSValue qjs_doc_get_title(JSContext* ctx, JSValueConst this_val)
{
    (void)this_val;
    JS_ENGINE* js = get_eng(ctx);
    char buf[256]; buf[0] = '\0';
    if (js && js->host.on_get_title) js->host.on_get_title(js->host.userCtx, buf, sizeof(buf));
    return JS_NewString(ctx, buf);
}

static JSValue qjs_doc_set_title(JSContext* ctx, JSValueConst this_val, JSValueConst val)
{
    (void)this_val;
    JS_ENGINE* js = get_eng(ctx);
    const char* s = JS_ToCString(ctx, val);
    if (js && js->host.on_set_title && s) js->host.on_set_title(js->host.userCtx, s);
    if (s) JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

static JSValue qjs_loc_get_href(JSContext* ctx, JSValueConst this_val)
{
    (void)this_val;
    JS_ENGINE* js = get_eng(ctx);
    char buf[512]; buf[0] = '\0';
    if (js && js->host.on_get_url) js->host.on_get_url(js->host.userCtx, buf, sizeof(buf));
    return JS_NewString(ctx, buf);
}

static JSValue qjs_loc_set_href(JSContext* ctx, JSValueConst this_val, JSValueConst val)
{
    (void)this_val;
    JS_ENGINE* js = get_eng(ctx);
    const char* s = JS_ToCString(ctx, val);
    if (js && js->host.on_navigate && s) js->host.on_navigate(js->host.userCtx, s);
    if (s) JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

static JSValue qjs_set_timeout(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv)
{
    (void)this_val;
    JS_ENGINE* js = get_eng(ctx);
    if (!js || argc < 1) return JS_NewInt32(ctx, 0);
    int delayMs = 0;
    if (argc >= 2) JS_ToInt32(ctx, &delayMs, argv[1]);
    if (delayMs < 0) delayMs = 0;
    if (delayMs > 60000) delayMs = 60000;
    unsigned int now = js->host.get_tick ? js->host.get_tick(js->host.userCtx) : 0;
    for (int i = 0; i < JS_MAX_TIMERS; i++)
    {
        if (!js->timers[i].active)
        {
            js->timers[i].active = 1;
            js->timers[i].fireAtMs = now + (unsigned int)delayMs;
            js->timers[i].cb = JS_DupValue(ctx, argv[0]);
            return JS_NewInt32(ctx, i + 1);
        }
    }
    return JS_NewInt32(ctx, 0);
}

static JSValue qjs_elem_noop(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv)
{ (void)ctx; (void)this_val; (void)argc; (void)argv; return JS_UNDEFINED; }

static JSValue qjs_get_elem_by_id(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv)
{
    (void)this_val;
    if (argc < 1) return JS_NULL;
    JS_ENGINE* js = get_eng(ctx);
    const char* id = JS_ToCString(ctx, argv[0]);
    if (!id) return JS_NULL;
    JSValue obj = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, obj, "id", JS_NewString(ctx, id));
    char valBuf[256]; valBuf[0] = '\0';
    if (js && js->host.on_elem_get)
    {
        if (js->host.on_elem_get(js->host.userCtx, id, "innerHTML", valBuf, sizeof(valBuf)))
            JS_SetPropertyStr(ctx, obj, "innerHTML", JS_NewString(ctx, valBuf));
        valBuf[0] = '\0';
        if (js->host.on_elem_get(js->host.userCtx, id, "textContent", valBuf, sizeof(valBuf)))
            JS_SetPropertyStr(ctx, obj, "textContent", JS_NewString(ctx, valBuf));
        valBuf[0] = '\0';
        if (js->host.on_elem_get(js->host.userCtx, id, "value", valBuf, sizeof(valBuf)))
            JS_SetPropertyStr(ctx, obj, "value", JS_NewString(ctx, valBuf));
    }
    JS_SetPropertyStr(ctx, obj, "style", JS_NewObject(ctx));
    JS_SetPropertyStr(ctx, obj, "addEventListener", JS_NewCFunction(ctx, qjs_elem_noop, "addEventListener", 2));
    JS_FreeCString(ctx, id);
    return obj;
}

static void qjs_install_dom(JSContext* ctx)
{
    JSValue global = JS_GetGlobalObject(ctx);

    /* console */
    JSValue cons = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, cons, "log",   JS_NewCFunction(ctx, qjs_console_log,   "log",   1));
    JS_SetPropertyStr(ctx, cons, "warn",  JS_NewCFunction(ctx, qjs_console_warn,  "warn",  1));
    JS_SetPropertyStr(ctx, cons, "error", JS_NewCFunction(ctx, qjs_console_error, "error", 1));
    JS_SetPropertyStr(ctx, global, "console", cons);

    /* document */
    JSValue doc = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, doc, "write",          JS_NewCFunction(ctx, qjs_doc_write, "write", 1));
    JS_SetPropertyStr(ctx, doc, "writeln",        JS_NewCFunction(ctx, qjs_doc_write, "writeln", 1));
    JS_SetPropertyStr(ctx, doc, "getElementById", JS_NewCFunction(ctx, qjs_get_elem_by_id, "getElementById", 1));
    JS_SetPropertyStr(ctx, doc, "addEventListener", JS_NewCFunction(ctx, qjs_elem_noop, "addEventListener", 2));
    JS_DefinePropertyGetSet(ctx, doc, JS_NewAtom(ctx, "title"),
                            JS_NewCFunction2(ctx, (JSCFunction*)qjs_doc_get_title, "get title", 0, JS_CFUNC_getter, 0),
                            JS_NewCFunction2(ctx, (JSCFunction*)qjs_doc_set_title, "set title", 1, JS_CFUNC_setter, 0),
                            JS_PROP_CONFIGURABLE);
    JS_SetPropertyStr(ctx, global, "document", doc);

    /* location */
    JSValue loc = JS_NewObject(ctx);
    JS_DefinePropertyGetSet(ctx, loc, JS_NewAtom(ctx, "href"),
                            JS_NewCFunction2(ctx, (JSCFunction*)qjs_loc_get_href, "get href", 0, JS_CFUNC_getter, 0),
                            JS_NewCFunction2(ctx, (JSCFunction*)qjs_loc_set_href, "set href", 1, JS_CFUNC_setter, 0),
                            JS_PROP_CONFIGURABLE);
    JS_SetPropertyStr(ctx, global, "location", loc);

    /* window & globals */
    JS_SetPropertyStr(ctx, global, "window",     JS_DupValue(ctx, global));
    JS_SetPropertyStr(ctx, global, "globalThis", JS_DupValue(ctx, global));
    JS_SetPropertyStr(ctx, global, "alert",      JS_NewCFunction(ctx, qjs_alert, "alert", 1));
    JS_SetPropertyStr(ctx, global, "setTimeout", JS_NewCFunction(ctx, qjs_set_timeout, "setTimeout", 2));
    JS_SetPropertyStr(ctx, global, "clearTimeout", JS_NewCFunction(ctx, qjs_elem_noop, "clearTimeout", 1));
    JS_SetPropertyStr(ctx, global, "addEventListener", JS_NewCFunction(ctx, qjs_elem_noop, "addEventListener", 2));

    JS_FreeValue(ctx, global);
}

static void qjs_init_vm(JS_ENGINE* js)
{
    js->rt = JS_NewRuntime();
    if (!js->rt) return;
    JS_SetMemoryLimit(js->rt, 32U * 1024U * 1024U);
    JS_SetMaxStackSize(js->rt, 512U * 1024U);
    JS_SetInterruptHandler(js->rt, qjs_interrupt_handler, js);
    js->ctx = JS_NewContext(js->rt);
    if (!js->ctx) { JS_FreeRuntime(js->rt); js->rt = 0; return; }
    JS_SetContextOpaque(js->ctx, js);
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
    qjs_init_vm(js);
}

int js_eval(JS_ENGINE* js, const char* code, int codeLen, char* outResult, int outCap)
{
    if (!js || !js->ctx || !code) return 0;
    if (outResult && outCap > 0) outResult[0] = '\0';
    if (codeLen < 0) codeLen = (int)strlen(code);
    if (codeLen <= 0) return 1;

    js->scriptsExec++;
    js->hasDeadline = (js->host.get_tick != 0);
    if (js->hasDeadline)
        js->evalDeadlineMs = js->host.get_tick(js->host.userCtx) + 1500U;

    JSValue val = JS_Eval(js->ctx, code, (size_t)codeLen, "<page>", JS_EVAL_TYPE_GLOBAL);
    js->hasDeadline = 0;

    if (JS_IsException(val))
    {
        JSValue exc = JS_GetException(js->ctx);
        const char* es = JS_ToCString(js->ctx, exc);
        if (es)
        {
            if (outResult && outCap > 0) qjs_scopy(outResult, es, outCap);
            js_console_push(js, 2, es);
            JS_FreeCString(js->ctx, es);
        }
        JS_FreeValue(js->ctx, exc);
        JS_FreeValue(js->ctx, val);
        return 0;
    }

    if (outResult && outCap > 0 && !JS_IsUndefined(val))
    {
        const char* s = JS_ToCString(js->ctx, val);
        if (s) { qjs_scopy(outResult, s, outCap); JS_FreeCString(js->ctx, s); }
    }
    JS_FreeValue(js->ctx, val);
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
            js->timers[i].active = 0;
            if (JS_IsFunction(js->ctx, cb))
            {
                js->hasDeadline = (js->host.get_tick != 0);
                if (js->hasDeadline) js->evalDeadlineMs = nowMs + 800U;
                JSValue ret = JS_Call(js->ctx, cb, JS_UNDEFINED, 0, 0);
                js->hasDeadline = 0;
                JS_FreeValue(js->ctx, ret);
            }
            else if (JS_IsString(cb))
            {
                const char* s = JS_ToCString(js->ctx, cb);
                if (s) { js_eval(js, s, (int)strlen(s), 0, 0); JS_FreeCString(js->ctx, s); }
            }
            JS_FreeValue(js->ctx, cb);
            fired++;
        }
    }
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
