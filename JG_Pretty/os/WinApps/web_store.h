/*
 * web_store.h - localStorage, sessionStorage and the databases of pages (IndexedDB is kept as text by js_dom3.js).
 * Every site (scheme, host and port) has its own values. "local" ones are written to jgos_store.dat.
 * Included by webbrowser.c (single translation unit).
 */
#ifndef __WEB_STORE_H__
#define __WEB_STORE_H__

#define STORE_SITE  (5 * 1024 * 1024)          /* bytes that one site may keep, like other browsers */
#define STORE_DB    (24 * 1024 * 1024)         /* the same for databases */
#define STORE_FILE  (64 * 1024 * 1024)
#define STORE_MAGIC "JGSTORE1"

typedef struct STORE_ITEM { struct STORE_ITEM* next; char *key, *val; DWORD nk, nv; } STORE_ITEM;
typedef struct STORE { struct STORE* next; char site[300]; TAB_STATE* tab; STORE_ITEM* first; DWORD bytes; int count; } STORE;
static STORE* g_stores = 0;
static DWORD  g_storeDirty = 0;                /* tick of the first change that is not in the file */

static STORE* store_of(const char* site, TAB_STATE* tab, int make)
{
    STORE* s;
    for (s = g_stores; s; s = s->next) if (s->tab == tab && strcmp(s->site, site) == 0) return s;
    if (!make || !(s = (STORE*)calloc(1, sizeof(STORE)))) return 0;
    s_copy(s->site, site, sizeof(s->site));
    s->tab = tab; s->next = g_stores; g_stores = s;
    return s;
}
static STORE_ITEM** store_find(STORE* s, const char* key)
{
    STORE_ITEM** p = &s->first;
    while (*p && strcmp((*p)->key, key) != 0) p = &(*p)->next;
    return p;
}
static void store_del(STORE* s, STORE_ITEM** p)
{
    STORE_ITEM* i = *p;
    *p = i->next; s->bytes -= i->nk + i->nv; s->count--;
    free(i->key); free(i->val); free(i);
}
static int store_put(STORE* s, const char* key, DWORD nk, const char* val, DWORD nv, DWORD limit)
{
    STORE_ITEM** p = store_find(s, key); STORE_ITEM* i = *p; char* v;
    if (s->bytes + (i ? 0 : nk) + nv > limit + (i ? i->nv : 0) || !(v = (char*)malloc((size_t)nv + 1))) return 0;
    memcpy(v, val, nv); v[nv] = '\0';
    if (i) { s->bytes += nv - i->nv; free(i->val); i->val = v; i->nv = nv; return 1; }
    i = (STORE_ITEM*)calloc(1, sizeof(STORE_ITEM));
    if (!i || !(i->key = (char*)malloc((size_t)nk + 1))) { if (i) free(i); free(v); return 0; }
    memcpy(i->key, key, nk); i->key[nk] = '\0';
    i->nk = nk; i->val = v; i->nv = nv; *p = i;
    s->bytes += nk + nv; s->count++;
    return 1;
}
static void store_forget_tab(TAB_STATE* t)
{
    for (STORE** p = &g_stores; *p; )
        if ((*p)->tab == t && t) { STORE* s = *p; while (s->first) store_del(s, &s->first); *p = s->next; free(s); }
        else p = &(*p)->next;
}

static void store_path(char* out, int cap) { snprintf(out, (size_t)cap, "%s/jgos_store.dat", g_auth ? g_auth->storageDir : "C:"); }
static void put4(BYTE** p, DWORD v) { (*p)[0] = (BYTE)v; (*p)[1] = (BYTE)(v >> 8); (*p)[2] = (BYTE)(v >> 16); (*p)[3] = (BYTE)(v >> 24); *p += 4; }
static DWORD get4(const BYTE* p) { return p[0] | (DWORD)p[1] << 8 | (DWORD)p[2] << 16 | (DWORD)p[3] << 24; }
static void store_save(void)
{
    DWORD n = 8, wr = 0; BYTE *b, *p; char path[128]; HANDLE h;
    g_storeDirty = 0;
    for (STORE* s = g_stores; s; s = s->next) if (!s->tab) for (STORE_ITEM* i = s->first; i; i = i->next) n += 12 + (DWORD)strlen(s->site) + i->nk + i->nv;
    if (n > STORE_FILE || !(b = (BYTE*)malloc(n))) return;
    memcpy(b, STORE_MAGIC, 8); p = b + 8;
    for (STORE* s = g_stores; s; s = s->next)
        if (!s->tab)
            for (STORE_ITEM* i = s->first; i; i = i->next)
            {
                DWORD ns = (DWORD)strlen(s->site);
                put4(&p, ns); put4(&p, i->nk); put4(&p, i->nv);
                memcpy(p, s->site, ns); p += ns; memcpy(p, i->key, i->nk); p += i->nk; memcpy(p, i->val, i->nv); p += i->nv;
            }
    store_path(path, sizeof(path));
    h = CreateFileA(path, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0);
    if (h != INVALID_HANDLE_VALUE) { WriteFile(h, b, n, &wr, 0); CloseHandle(h); }
    free(b);
}
static void store_load(void)
{
    char path[128], site[300]; HANDLE h; DWORD n, rd = 0, at = 8; BYTE* b;
    store_path(path, sizeof(path));
    h = CreateFileA(path, GENERIC_READ, 0, 0, OPEN_EXISTING, 0, 0);
    if (h == INVALID_HANDLE_VALUE) return;
    n = GetFileSize(h, 0);
    b = n > 8 && n <= STORE_FILE ? (BYTE*)malloc((size_t)n + 1) : 0;
    if (b && ReadFile(h, b, n, &rd, 0) && rd == n && memcmp(b, STORE_MAGIC, 8) == 0)
        while (at + 12 <= n)
        {
            DWORD ns = get4(b + at), nk = get4(b + at + 4), nv = get4(b + at + 8); char* key; STORE* s;
            at += 12;
            if (ns >= sizeof(site) || nk > n || nv > n || ns + nk + nv > n - at || !(key = (char*)malloc((size_t)nk + 1))) break;
            memcpy(site, b + at, ns); site[ns] = '\0';
            memcpy(key, b + at + ns, nk); key[nk] = '\0';
            if ((s = store_of(site, 0, 1))) store_put(s, key, nk, (const char*)b + at + ns + nk, nv, STORE_FILE);
            free(key);
            at += ns + nk + nv;
        }
    if (b) free(b);
    CloseHandle(h);
}
/* From the timer: not more often than every 10 seconds */
static void store_tick(DWORD now)
{
    static DWORD last = 0;
    if (g_storeDirty && now - g_storeDirty >= 3000 && (!last || now - last >= 10000)) { store_save(); last = now ? now : 1; }
}

/* kind: 0 localStorage, 1 sessionStorage, 2 databases.
 * op: 0 get, 1 set, 2 remove, 3 clear, 4 name of item idx, 5 number of items. Texts are malloc'd into *out. */
static int js_cb_storage(void* ctx, int kind, int op, const char* key, const char* val, int len, int idx, char** out, int* outLen)
{
    TAB_STATE* t = (TAB_STATE*)ctx; char site[320]; STORE* s; STORE_ITEM **p = 0, *i; const char* r; DWORD n; TAB_STATE* own;
    if (!t) return 0;
    url_origin(t->url, site, sizeof(site));
    if (!site[0]) s_copy(site, s_istarts(t->url, "file:") ? "file://" : "about:", sizeof(site));
    if (kind == 2) { memmove(site + 3, site, strlen(site) + 1 > sizeof(site) - 3 ? sizeof(site) - 3 : strlen(site) + 1); memcpy(site, "db:", 3); site[sizeof(site) - 1] = '\0'; }
    own = kind == 1 || t->isPrivate ? t : 0;
    if (kind != 1 && own) { memmove(site + 1, site, strlen(site) + 1); site[0] = '!'; }       /* private: apart from the session */
    s = store_of(site, own, op == 1);
    if (!s) return 0;
    if (op == 5) return s->count;
    if (op == 3) { while (s->first) store_del(s, &s->first); if (!own && !g_storeDirty) g_storeDirty = GetTickCount() | 1; return 1; }
    if (op == 4) { for (i = s->first; i && idx > 0; i = i->next) idx--; if (!i || idx < 0) return 0; r = i->key; n = i->nk; }
    else
    {
        p = store_find(s, key);
        if (op == 1)
        {
            if (!store_put(s, key, (DWORD)strlen(key), val, (DWORD)len, kind == 2 ? STORE_DB : STORE_SITE)) return 0;
            if (!own && !g_storeDirty) g_storeDirty = GetTickCount() | 1;
            return 1;
        }
        if (!*p) return 0;
        if (op == 2) { store_del(s, p); if (!own && !g_storeDirty) g_storeDirty = GetTickCount() | 1; return 1; }
        r = (*p)->val; n = (*p)->nv;
    }
    if (!(*out = (char*)malloc((size_t)n + 1))) return 0;
    memcpy(*out, r, n); (*out)[n] = '\0'; *outLen = (int)n;
    return 1;
}
#endif
