#ifndef __WINAPPS_JS_ENGINE_H__
#define __WINAPPS_JS_ENGINE_H__

/*
 * js_engine.h - Self-contained Freestanding JavaScript + DOM Interpreter
 *
 * Designed for JG Mini Web Browser Pro v5.0 (WinApps PE64 standalone .exe).
 * Zero CRT/OS dependencies beyond malloc/calloc/free/memcpy/memset/strlen/snprintf.
 *
 * Supported Language Features:
 *   - Types: Number (double), String, Boolean, Null, Undefined, Array, DOM Element
 *   - Variables: var / let / const, global & function-local scopes
 *   - Operators: arithmetic (+ - * / %), string concat, comparison (== === != !== < <= > >=),
 *                logical (&& || !), ternary (?:), compound (+= -= *= /=), ++/--
 *   - Control Flow: if/else, while, for, break, continue, function/return, try/catch
 *   - Built-ins: console.log/warn/error, alert, document.write/writeln, document.title,
 *                document.getElementById(id) (.innerHTML/.textContent/.value/.style.*),
 *                window.location.href, setTimeout, Math.*, Date.now, parseInt/parseFloat,
 *                String/Array methods (.length, .push, .pop, .join, .toUpperCase, etc.)
 *   - Safety: Hard step budget & recursion cap so third-party scripts never freeze the UI.
 */

#define JS_STR_CAP         256
#define JS_MAX_VARS        128
#define JS_MAX_FUNCS       48
#define JS_MAX_ARRAYS      32
#define JS_MAX_ARR_ITEMS   64
#define JS_MAX_CONSOLE     64
#define JS_MAX_TIMERS      8
#define JS_CONSOLE_LINE    160

typedef struct JS_ENGINE JS_ENGINE;

/* Host callbacks supplied by webbrowser.c for live DOM & Navigation */
typedef struct {
    void* userCtx;
    unsigned int (*get_tick)(void* ctx);
    void (*on_console)(void* ctx, int level, const char* msg); /* 0=log, 1=warn, 2=err */
    void (*on_alert)(void* ctx, const char* msg);
    void (*on_doc_write)(void* ctx, const char* html);
    void (*on_get_title)(void* ctx, char* out, int cap);
    void (*on_set_title)(void* ctx, const char* title);
    void (*on_get_url)(void* ctx, char* out, int cap);
    void (*on_navigate)(void* ctx, const char* url);
    int  (*on_elem_get)(void* ctx, const char* id, const char* prop, char* out, int cap);
    int  (*on_elem_set)(void* ctx, const char* id, const char* prop, const char* val);
} JS_HOST;

/* Lifecycle */
JS_ENGINE* js_create(const JS_HOST* host);
void       js_destroy(JS_ENGINE* js);
void       js_reset(JS_ENGINE* js);

/* Execute a JavaScript source buffer (inline <script>, onclick="...", or console REPL).
 * If outResult != NULL, stores stringified value of the last expression.
 * Returns 1 if executed cleanly, 0 if aborted (syntax/step limit). */
int        js_eval(JS_ENGINE* js, const char* code, int codeLen,
                   char* outResult, int outCap);

/* Tick scheduled setTimeout() callbacks; returns number of timers fired */
int        js_tick_timers(JS_ENGINE* js, unsigned int nowMs);

/* Console log inspection helpers */
int        js_console_count(const JS_ENGINE* js);
const char* js_console_line(const JS_ENGINE* js, int idx, int* outLevel);
void       js_console_clear(JS_ENGINE* js);
void       js_console_push(JS_ENGINE* js, int level, const char* msg);

/* Execution statistics for current page */
int        js_scripts_executed(const JS_ENGINE* js);
int        js_has_pending_timers(const JS_ENGINE* js);

#endif /* __WINAPPS_JS_ENGINE_H__ */
