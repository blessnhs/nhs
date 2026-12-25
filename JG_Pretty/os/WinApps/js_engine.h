#ifndef __WINAPPS_JS_ENGINE_H__
#define __WINAPPS_JS_ENGINE_H__

/*
 * js_engine.h - Full Browser JavaScript (ES2023 QuickJS) + Live DOM + Web APIs
 *
 * Designed for JG Mini Web Browser Pro (WinApps PE64 standalone .exe).
 * Provides QuickJS ES2023, Live DOM manipulation, EventTarget dispatch,
 * HTML5 Canvas 2D, fetch()/XMLHttpRequest, Web Storage, URL, TextEncoder,
 * Crypto, Performance, Timers (setTimeout/setInterval/requestAnimationFrame).
 */

#define JS_STR_CAP         256
#define JS_MAX_VARS        128
#define JS_MAX_FUNCS       48
#define JS_MAX_ARRAYS      32
#define JS_MAX_ARR_ITEMS   64
#define JS_MAX_CONSOLE     64
#define JS_MAX_TIMERS      256
#define JS_CONSOLE_LINE    192

typedef struct JS_ENGINE JS_ENGINE;

/* Host callbacks supplied by webbrowser.c for Live DOM, HTTP, Canvas2D, Storage & Navigation */
typedef struct {
    void* userCtx;
    unsigned int (*get_tick)(void* ctx);
    void (*on_console)(void* ctx, int level, const char* msg); /* 0=log, 1=warn, 2=err */
    void (*on_alert)(void* ctx, const char* msg);
    int  (*on_confirm)(void* ctx, const char* msg);
    int  (*on_prompt)(void* ctx, const char* msg, const char* defVal, char* out, int cap);
    void (*on_doc_write)(void* ctx, const char* html);
    void (*on_get_title)(void* ctx, char* out, int cap);
    void (*on_set_title)(void* ctx, const char* title);
    void (*on_get_url)(void* ctx, char* out, int cap);
    void (*on_navigate)(void* ctx, const char* url);
    int  (*on_elem_get)(void* ctx, const char* id, const char* prop, char* out, int cap);
    int  (*on_elem_set)(void* ctx, const char* id, const char* prop, const char* val);

    /* Extended HTML5 / Web API callbacks (optional, zero-safe) */
    void  (*on_viewport)(void* ctx, int* outW, int* outH, int* outScrollY);
    void  (*on_scroll_to)(void* ctx, int x, int y);
    void  (*on_history_nav)(void* ctx, int delta);
    void  (*on_repaint)(void* ctx);
    void  (*on_busy)(void* ctx, unsigned int ms);              /* a script has been running for ms and goes on */
    int   (*on_http_request)(void* ctx, const char* method, const char* url,
                             const char* reqHdrs, const char* reqBody,
                             int* outStatus, char* outHdrs, int hdrCap,
                             char** outBody, int* outLen);
    int   (*on_dom_query)(void* ctx, const char* query, int mode, char* outIdsCsv, int bufCap);
    int   (*on_dom_create)(void* ctx, const char* tag, const char* parentId, char* outId, int idCap);
    int   (*on_dom_remove)(void* ctx, const char* id);
    int   (*on_elem_attr)(void* ctx, const char* id, int op, const char* attr, const char* setVal, char* outVal, int cap);
    void* (*on_canvas_get)(void* ctx, const char* id, int* outW, int* outH);
    int   (*on_media_cmd)(void* ctx, const char* id, const char* cmd, double val, double* outVal, char* outStr, int cap);
    int   (*on_storage)(void* ctx, int kind, int op, const char* key, const char* val, int len, int idx, char** out, int* outLen);
    /* Modules: puts the address that name means in the module base into outUrl; with body also loads it (malloc'd) */
    int   (*on_module)(void* ctx, const char* base, const char* name, char* outUrl, int cap, char** body, int* len);
    /* Page engine: operation 0 tells if it shows the page. Text results are malloc'd. See web_layout_dom.h */
    int   (*on_canvas_draw)(void* ctx, int node, int kind, const double* s, int ns, const double* path, int np, const char* text, const double* paint, int nq, int srcNode, double* out);
    int   (*on_dom)(void* ctx, int op, int node, int num, const char* a, const char* b, char** out);
    /* Requests that run beside the page. op 0 starts request id, 1 ends it, 2 sends data on a WebSocket. Results come with js_net_event */
    int   (*on_net)(void* ctx, int op, int id, const char* method, const char* url, const char* hdrs, const void* body, int len, int flags);
    int   (*on_cookie)(void* ctx, int isSet, const char* val, char* out, int cap);
} JS_HOST;

/* Lifecycle */
JS_ENGINE* js_create(const JS_HOST* host);
void       js_destroy(JS_ENGINE* js);
void       js_reset(JS_ENGINE* js);

/* Execute a JavaScript source buffer (inline <script>, external <script src>, event handler, or REPL).
 * Flushes microtask queue (Promise jobs) before returning.
 * Returns 1 if executed cleanly, 0 on syntax/runtime exception or timeout. */
int        js_eval(JS_ENGINE* js, const char* code, int codeLen,
                   char* outResult, int outCap);

/* Tick scheduled setTimeout/setInterval/requestAnimationFrame callbacks; returns number fired */
int        js_tick_timers(JS_ENGINE* js, unsigned int nowMs);

/* Dispatch a DOM / Window / Document event ("click", "change", "input", "keydown", "DOMContentLoaded", "load").
 * Returns number of JS listeners invoked. */
int        js_dispatch_event(JS_ENGINE* js, const char* targetId, const char* eventType,
                             int x, int y, int keyCode);

/* Event on a node of the page engine (-1 document, -2 window). Returns 1 if the page prevented the default action. */
int        js_page_event(JS_ENGINE* js, int node, const char* type, int x, int y, int key, int ctrl, int shift);
/* What happened to request id (what: 0 failed, 1 head of the answer, 2 data, 3 end). data is copied. */
void       js_net_event(JS_ENGINE* js, int id, int what, int status, const char* hdrs, const char* url, const void* data, int len);
/* The page engine shows the page of these scripts */
int        js_has_page(const JS_ENGINE* js);
/* <script type="module">; url is its address, or that of the page for a script inside the page */
int        js_eval_module(JS_ENGINE* js, const char* url, const char* code, int codeLen);
/* <script type="importmap"> */
void       js_import_map(JS_ENGINE* js, const char* json);

/* Sets document.currentScript; 0: none */
void       js_current_script(JS_ENGINE* js, int node);

/* Console log inspection helpers */
int        js_console_count(const JS_ENGINE* js);
const char* js_console_line(const JS_ENGINE* js, int idx, int* outLevel);
void       js_console_clear(JS_ENGINE* js);
void       js_console_push(JS_ENGINE* js, int level, const char* msg);

/* Execution statistics for current page */
int        js_scripts_executed(const JS_ENGINE* js);
int        js_has_pending_timers(const JS_ENGINE* js);

#endif /* __WINAPPS_JS_ENGINE_H__ */
