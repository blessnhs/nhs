/*
 * ai_api.h - one request to the Claude Messages API over HTTPS. The answer comes as a stream of events; its text is
 * passed on while it arrives, and the blocks of the answer are put together again, because the next request has to
 * send them back unchanged. Include after jgnet.h and ai_json.h. Works in a thread, touches no window.
 *
 * The API key is only sent to the host of the settings, and never written into a log.
 */
#ifndef AI_API_H
#define AI_API_H

#define AI_VERSION "2026-10-21"
#define AI_BLOCKS  64

typedef struct {
    char key[256], host[128], model[80], effort[12];
    int  port, secure;
    int  priceIn, priceOut, priceRead, priceWrite;      /* cents for a million tokens */
    int  dayCents;                                      /* the most that may be spent on a day */
} AICFG;

typedef struct { int type; BUF raw, text, sign; char id[80], name[72]; } AIBLOCK;
enum { AB_TEXT, AB_THINK, AB_TOOL, AB_OTHER };

typedef struct {
    AIBLOCK   b[AI_BLOCKS]; int n;
    char      stop[40], served[80];
    long long in, out, read, write;                     /* tokens */
    int       started, done, status, retry;             /* retry: seconds that the server asks for */
    char      error[400];
    BUF       line, errBody;
    volatile int* phase;                                /* what the window shows: 1 waits, 2 thinks, 3 writes, 4 prepares a tool */
    void    (*say)(const char* s, int n);
} AIANSWER;

static void ai_free(AIANSWER* a)
{
    for (int i = 0; i < a->n; ++i) { buf_free(&a->b[i].raw); buf_free(&a->b[i].text); buf_free(&a->b[i].sign); }
    buf_free(&a->line); buf_free(&a->errBody);
    memset(a, 0, sizeof(*a));
}

/* ------------------------------------------------------------------ events */
static void ai_usage(AIANSWER* a, JV u)
{
    a->in = js_num(u, "input_tokens", a->in);
    a->out = js_num(u, "output_tokens", a->out);
    a->read = js_num(u, "cache_read_input_tokens", a->read);
    a->write = js_num(u, "cache_creation_input_tokens", a->write);
}

static void ai_error(AIANSWER* a, JV e)
{
    char type[60], text[300];
    js_copy(e, "type", type, sizeof(type));
    if (!js_copy(e, "message", text, sizeof(text))) str_copy(text, "(내용이 깁니다)", sizeof(text));
    snprintf(a->error, sizeof(a->error), "%s: %s", type, text);
    if (!strcmp(type, "overloaded_error")) a->status = 529;
    else if (!strcmp(type, "rate_limit_error")) a->status = 429;
    else if (!strcmp(type, "api_error")) a->status = 500;
}

static void ai_event(AIANSWER* a, const char* s, int n)
{
    JV v = js_parse(s, n);
    if (!v.n) { if (!a->error[0]) str_copy(a->error, "서버의 답을 읽을 수 없습니다.", sizeof(a->error)); return; }
    if (js_is(v, "type", "message_start"))
    {
        JV m = js_get(v, "message");
        a->started = 1;
        js_copy(m, "model", a->served, sizeof(a->served));
        ai_usage(a, js_get(m, "usage"));
    }
    else if (js_is(v, "type", "content_block_start"))
    {
        JV c = js_get(v, "content_block");
        if (!c.n || *c.p != '{' || a->n == AI_BLOCKS || js_num(v, "index", -1) != a->n) { str_copy(a->error, "답의 짜임을 알 수 없습니다.", sizeof(a->error)); return; }
        AIBLOCK* b = &a->b[a->n++];
        memset(b, 0, sizeof(*b));
        b->type = js_is(c, "type", "text") ? AB_TEXT : js_is(c, "type", "thinking") ? AB_THINK : js_is(c, "type", "tool_use") ? AB_TOOL : AB_OTHER;
        buf_add(&b->raw, c.p, c.n);
        if (b->type == AB_TEXT) { js_text(js_get(c, "text"), &b->text); if (b->text.n && a->say) a->say(b->text.p, b->text.n); }
        if (b->type == AB_THINK) { js_text(js_get(c, "thinking"), &b->text); js_text(js_get(c, "signature"), &b->sign); }
        if (b->type == AB_TOOL) { js_copy(c, "id", b->id, sizeof(b->id)); js_copy(c, "name", b->name, sizeof(b->name)); }
        if (a->phase) *a->phase = b->type == AB_THINK ? 2 : b->type == AB_TOOL ? 4 : 3;
    }
    else if (js_is(v, "type", "content_block_delta"))
    {
        JV d = js_get(v, "delta");
        long long i = js_num(v, "index", -1);
        if (i < 0 || i >= a->n) return;
        AIBLOCK* b = &a->b[i];
        int at = b->text.n;
        if (js_is(d, "type", "text_delta")) { js_text(js_get(d, "text"), &b->text); if (a->say && b->text.n > at) a->say(b->text.p + at, b->text.n - at); }
        else if (js_is(d, "type", "input_json_delta")) js_text(js_get(d, "partial_json"), &b->text);
        else if (js_is(d, "type", "thinking_delta")) js_text(js_get(d, "thinking"), &b->text);
        else if (js_is(d, "type", "signature_delta")) js_text(js_get(d, "signature"), &b->sign);
    }
    else if (js_is(v, "type", "message_delta"))
    {
        js_copy(js_get(v, "delta"), "stop_reason", a->stop, sizeof(a->stop));
        ai_usage(a, js_get(v, "usage"));
    }
    else if (js_is(v, "type", "message_stop")) a->done = 1;
    else if (js_is(v, "type", "error")) ai_error(a, js_get(v, "error"));
}

/* Bytes of the body as they come */
static void ai_feed(AIANSWER* a, const char* s, int n)
{
    if (a->status != 200) { if (a->errBody.n < 20000) buf_add(&a->errBody, s, n); return; }
    for (int i = 0; i < n; ++i)
    {
        if (s[i] != '\n') { if (s[i] != '\r') buf_ch(&a->line, s[i]); continue; }
        if (a->line.n > 5 && !memcmp(a->line.p, "data:", 5)) { int k = a->line.p[5] == ' ' ? 6 : 5; ai_event(a, a->line.p + k, a->line.n - k); }
        buf_clear(&a->line);
    }
    if (a->line.bad) str_copy(a->error, "메모리가 부족합니다.", sizeof(a->error));
}

/* The answer as a message of the history. What stands before a switch to another model (a "fallback" block) goes
 * without its thinking and tools, as the API wants it. 0: nothing in it */
static int ai_message(const AIANSWER* a, BUF* out)
{
    int last = -1, count = 0;
    for (int i = 0; i < a->n; ++i) if (a->b[i].type == AB_OTHER && js_is(js_parse(a->b[i].raw.p, a->b[i].raw.n), "type", "fallback")) last = i;
    buf_str(out, "{\"role\":\"assistant\",\"content\":[");
    for (int i = 0; i < a->n; ++i)
    {
        const AIBLOCK* b = &a->b[i];
        if (b->type == AB_TEXT && !b->text.n) continue;
        if (i < last && b->type != AB_TEXT && !js_is(js_parse(b->raw.p, b->raw.n), "type", "fallback")) continue;
        if (count++) buf_ch(out, ',');
        if (b->type == AB_TEXT) { buf_str(out, "{\"type\":\"text\",\"text\":"); buf_json(out, b->text.p, b->text.n); buf_ch(out, '}'); }
        else if (b->type == AB_THINK)
        {
            buf_str(out, "{\"type\":\"thinking\",\"thinking\":"); buf_json(out, b->text.n ? b->text.p : "", b->text.n);
            buf_str(out, ",\"signature\":"); buf_json(out, b->sign.n ? b->sign.p : "", b->sign.n); buf_ch(out, '}');
        }
        else if (b->type == AB_TOOL)
        {
            JV v = js_parse(b->text.n ? b->text.p : "{}", b->text.n ? b->text.n : 2);
            buf_str(out, "{\"type\":\"tool_use\",\"id\":"); buf_jsons(out, b->id);
            buf_str(out, ",\"name\":"); buf_jsons(out, b->name);
            buf_str(out, ",\"input\":"); if (v.n && *v.p == '{') buf_add(out, v.p, v.n); else buf_str(out, "{}"); buf_ch(out, '}');
        }
        else buf_add(out, b->raw.p, b->raw.n);
    }
    buf_str(out, "]}");
    return count;
}

/* -------------------------------------------------------------------- HTTP */
typedef struct { NET* net; char buf[8192]; int at, n; } AIREAD;

/* The next byte, or -1. The server sends a sign of life while the model thinks, so two silent minutes are an error */
static int ai_byte(AIREAD* r)
{
    if (r->at == r->n)
    {
        r->at = 0;
        r->n = net_recv(r->net, r->buf, sizeof(r->buf), 120000);
        if (r->n <= 0) { r->n = 0; return -1; }
    }
    return (BYTE)r->buf[r->at++];
}

static int ai_line(AIREAD* r, char* out, int cap)       /* one line without its end; longer ones are cut */
{
    int n = 0, c;
    while ((c = ai_byte(r)) != '\n') { if (c < 0) return 0; if (c != '\r' && n < cap - 1) out[n++] = (char)c; }
    out[n] = 0;
    return 1;
}

static int head_is(const char* line, const char* name, const char** value)
{
    while (*name) if (low(*line++) != *name++) return 0;
    while (*line == ' ') ++line;
    *value = line;
    return 1;
}

static int num_of(const char* s) { int v = 0; while (*s >= '0' && *s <= '9' && v < 100000000) v = v * 10 + *s++ - '0'; return v; }

/* Sends body and reads the answer into a. a->error is empty when the whole answer came */
static void ai_request(const AICFG* c, const BUF* body, volatile int* stop, AIANSWER* a)
{
    static NET net;                                     /* only one request at a time */
    static AIREAD r;
    static char line[2048];
    char head[1024];
    const char* v;
    int chunked = 0, left = -1;
    if (a->phase) *a->phase = 1;
    if (!net_open(&net, c->host, c->port, c->secure, stop, a->error, sizeof(a->error))) return;
    snprintf(head, sizeof(head), "POST /v1/messages HTTP/1.1\r\nHost: %s\r\nContent-Type: application/json\r\nAccept: text/event-stream\r\n"
             "x-api-key: %s\r\nanthropic-version: " AI_VERSION "\r\nanthropic-beta: server-side-fallback-2026-07-01\r\n"
             "Content-Length: %d\r\nConnection: close\r\n\r\n", c->host, c->key, body->n);
    int ok = net_send(&net, head, (int)strlen(head)) && net_send(&net, body->p, body->n);
    memset(head, 0, sizeof(head));
    r.net = &net; r.at = r.n = 0;
    if (!ok || !ai_line(&r, line, sizeof(line)) || memcmp(line, "HTTP/1.", 7) || strlen(line) < 12)
    {
        str_copy(a->error, "서버가 답하지 않았습니다.", sizeof(a->error));
        net_close(&net);
        return;
    }
    a->status = num_of(line + 9);
    while (ai_line(&r, line, sizeof(line)) && line[0])
    {
        if (head_is(line, "transfer-encoding:", &v)) chunked = low(*v) == 'c';
        else if (head_is(line, "content-length:", &v)) left = num_of(v);
        else if (head_is(line, "retry-after:", &v)) a->retry = num_of(v);
    }
    while (!a->done && !a->error[0])
    {
        if (chunked)
        {
            if (!ai_line(&r, line, sizeof(line))) break;
            left = 0;
            for (v = line; ; ++v) { char d = low(*v); if (d >= '0' && d <= '9') left = left << 4 | (d - '0'); else if (d >= 'a' && d <= 'f') left = left << 4 | (d - 'a' + 10); else break; if (left > 0x4000000) break; }
            if (!left) break;
        }
        while (left && !a->error[0] && !a->done)
        {
            if (r.at == r.n) { if (ai_byte(&r) < 0) break; --r.at; }
            int k = r.n - r.at;
            if (left > 0 && k > left) k = left;
            ai_feed(a, r.buf + r.at, k);
            r.at += k;
            if (left > 0) left -= k;
        }
        if (left || !chunked || a->done) break;
        if (!ai_line(&r, line, sizeof(line))) break;    /* the empty line behind a chunk */
    }
    net_close(&net);
    if (a->status != 200)
    {
        int status = a->status;
        JV e = js_get(js_parse(a->errBody.n ? a->errBody.p : "", a->errBody.n), "error");
        if (e.n) ai_error(a, e); else snprintf(a->error, sizeof(a->error), "HTTP %d", status);
        a->status = status;
    }
    else if (*stop) str_copy(a->error, "멈췄습니다.", sizeof(a->error));
    else if (!a->done && !a->error[0]) str_copy(a->error, "답이 끝나기 전에 연결이 끊어졌습니다.", sizeof(a->error));
}

/* What the answer cost, in millionths of a dollar */
static long long ai_cost(const AICFG* c, const AIANSWER* a)
{
    return (a->in * c->priceIn + a->out * c->priceOut + a->read * c->priceRead + a->write * c->priceWrite) / 100;
}
#endif
