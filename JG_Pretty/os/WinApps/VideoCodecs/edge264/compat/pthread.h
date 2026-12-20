#ifndef JG_E264_PTHREAD_H
#define JG_E264_PTHREAD_H

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>

#ifdef _WIN32
/* Real SMP Win32 Threading Shim for JG OS edge264 multi-core H.264 decoding */
__declspec(dllimport) void*    CreateThread(void* sec, size_t stackSz, uint32_t (*fn)(void*), void* param, uint32_t flags, uint32_t* tid);
__declspec(dllimport) uint32_t WaitForSingleObject(void* h, uint32_t ms);
__declspec(dllimport) int      CloseHandle(void* h);
__declspec(dllimport) void     Sleep(uint32_t ms);

typedef void* pthread_t;
typedef struct { volatile int locked; } pthread_mutex_t;
typedef struct { volatile unsigned int seq; } pthread_cond_t;

typedef struct {
    void* (*fn)(void*);
    void* arg;
} jg_e264_thr_ctx;

static uint32_t jg_e264_thr_entry(void* p)
{
    jg_e264_thr_ctx* ctx = (jg_e264_thr_ctx*)p;
    void* (*fn)(void*) = ctx->fn;
    void* arg = ctx->arg;
    free(ctx);
    fn(arg);
    return 0;
}

static inline int pthread_mutex_init(pthread_mutex_t *m, const void *a)
{
    (void)a;
    if (m) m->locked = 0;
    return 0;
}
static inline int pthread_mutex_destroy(pthread_mutex_t *m) { (void)m; return 0; }
static inline int pthread_mutex_lock(pthread_mutex_t *m)
{
    if (!m) return 0;
    unsigned int spin = 0;
    while (__sync_lock_test_and_set(&m->locked, 1) != 0)
    {
        if (spin < 4096U) { __asm__ volatile("pause"); spin++; }
        else Sleep(1);
    }
    return 0;
}
static inline int pthread_mutex_unlock(pthread_mutex_t *m)
{
    if (m) __sync_lock_release(&m->locked);
    return 0;
}

static inline int pthread_cond_init(pthread_cond_t *c, const void *a)
{
    (void)a;
    if (c) c->seq = 0;
    return 0;
}
static inline int pthread_cond_destroy(pthread_cond_t *c) { (void)c; return 0; }
static inline int pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m)
{
    if (!c || !m) return 0;
    unsigned int seen = __atomic_load_n(&c->seq, __ATOMIC_ACQUIRE);
    pthread_mutex_unlock(m);
    unsigned int spin = 0;
    while (__atomic_load_n(&c->seq, __ATOMIC_ACQUIRE) == seen)
    {
        if (spin < 2048U) { __asm__ volatile("pause"); spin++; }
        else Sleep(1);
    }
    pthread_mutex_lock(m);
    return 0;
}
static inline int pthread_cond_signal(pthread_cond_t *c)
{
    if (c) __sync_add_and_fetch(&c->seq, 1U);
    return 0;
}
static inline int pthread_cond_broadcast(pthread_cond_t *c)
{
    if (c) __sync_add_and_fetch(&c->seq, 1U);
    return 0;
}
static inline int pthread_create(pthread_t *t, const void *a, void *(*fn)(void*), void *arg)
{
    (void)a;
    if (!t || !fn) return -1;
    jg_e264_thr_ctx* ctx = (jg_e264_thr_ctx*)malloc(sizeof(jg_e264_thr_ctx));
    if (!ctx) return -1;
    ctx->fn = fn;
    ctx->arg = arg;
    void* h = CreateThread(NULL, 0, jg_e264_thr_entry, ctx, 0, NULL);
    if (!h) { free(ctx); return -1; }
    *t = h;
    return 0;
}
static inline int pthread_join(pthread_t t, void **r)
{
    (void)r;
    if (t) { WaitForSingleObject(t, 0xFFFFFFFFU); CloseHandle(t); }
    return 0;
}
#else
typedef int pthread_t;
typedef int pthread_mutex_t;
typedef int pthread_cond_t;
static inline int pthread_mutex_init(pthread_mutex_t *m, const void *a) { (void)m; (void)a; return 0; }
static inline int pthread_mutex_destroy(pthread_mutex_t *m) { (void)m; return 0; }
static inline int pthread_mutex_lock(pthread_mutex_t *m) { (void)m; return 0; }
static inline int pthread_mutex_unlock(pthread_mutex_t *m) { (void)m; return 0; }
static inline int pthread_cond_init(pthread_cond_t *c, const void *a) { (void)c; (void)a; return 0; }
static inline int pthread_cond_destroy(pthread_cond_t *c) { (void)c; return 0; }
static inline int pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m) { (void)c; (void)m; return 0; }
static inline int pthread_cond_signal(pthread_cond_t *c) { (void)c; return 0; }
static inline int pthread_cond_broadcast(pthread_cond_t *c) { (void)c; return 0; }
static inline int pthread_create(pthread_t *t, const void *a, void *(*fn)(void*), void *arg) { (void)t; (void)a; (void)fn; (void)arg; return -1; }
static inline int pthread_join(pthread_t t, void **r) { (void)t; (void)r; return 0; }
#endif
#endif
