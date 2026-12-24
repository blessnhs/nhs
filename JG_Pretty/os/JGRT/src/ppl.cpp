/* ppl.cpp - the few functions of the Concurrency Runtime and of ppltasks that programs take from concrt140.dll and msvcp140.dll.
 * Tasks run on the pool of win.cpp; there are no apartments, so the "context" of a task is always the plain one. */
#include "jg.h"
#include <functional>
#include <stdexcept>
int jg_job(void (*f)(void*, void*), void* a, void* b);
#define E __declspec(dllexport)
namespace Concurrency { namespace details {
struct _Threadpool_chore { PTP_WORK _M_work; void (__cdecl* _M_callback)(void*); void* _M_data; };
static void NTAPI run_chore(PTP_CALLBACK_INSTANCE, PVOID p, PTP_WORK) { _Threadpool_chore* c = (_Threadpool_chore*)p; c->_M_callback(c->_M_data); }
extern "C" PTP_WORK WINAPI CreateThreadpoolWork(PTP_WORK_CALLBACK, PVOID, PTP_CALLBACK_ENVIRON); extern "C" void WINAPI SubmitThreadpoolWork(PTP_WORK); extern "C" void WINAPI CloseThreadpoolWork(PTP_WORK);
E int __cdecl _Schedule_chore(_Threadpool_chore* c) { if (!c->_M_work) { c->_M_work = CreateThreadpoolWork(run_chore, c, 0); if (!c->_M_work) return -1; } SubmitThreadpoolWork(c->_M_work); return 0; }
E void __cdecl _Release_chore(_Threadpool_chore* c) { if (c->_M_work) { CloseThreadpoolWork(c->_M_work); c->_M_work = 0; } }
E void __cdecl _ReportUnobservedException() { jg_log("[JGRT] a task ended with an exception that nobody looked at\n"); terminate(); }
namespace platform { E long __cdecl GetCurrentThreadId() { return (long)::GetCurrentThreadId(); } }
class _ContextCallback { union { void* _M_p; size_t _M_m; } _M_context; E void _Capture(); E void _Reset(); E void _Assign(void*); static E bool __cdecl _IsCurrentOriginSTA(); public: E void _CallInContext(std::function<void()> f, bool) const; };
void _ContextCallback::_Capture() { _M_context._M_p = 0; } void _ContextCallback::_Reset() {} void _ContextCallback::_Assign(void*) {} bool __cdecl _ContextCallback::_IsCurrentOriginSTA() { return false; } void _ContextCallback::_CallInContext(std::function<void()> f, bool) const { f(); }
struct _ExceptionHolder { private: E void ReportUnhandledError(); }; void _ExceptionHolder::ReportUnhandledError() {}
struct _TaskEventLogger { E void _LogScheduleTask(bool); E void _LogCancelTask(); E void _LogTaskCompleted(); E void _LogTaskExecutionCompleted(); E void _LogWorkItemStarted(); E void _LogWorkItemCompleted(); };
void _TaskEventLogger::_LogScheduleTask(bool) {} void _TaskEventLogger::_LogCancelTask() {} void _TaskEventLogger::_LogTaskCompleted() {} void _TaskEventLogger::_LogTaskExecutionCompleted() {} void _TaskEventLogger::_LogWorkItemStarted() {} void _TaskEventLogger::_LogWorkItemCompleted() {}

/* bits of a byte the other way round: the hash of concurrent containers */
#define R1(n) n, n + 128, n + 64, n + 192
#define R2(n) R1(n), R1(n + 32), R1(n + 16), R1(n + 48)
#define R3(n) R2(n), R2(n + 8), R2(n + 4), R2(n + 12)
extern E const unsigned char _Byte_reverse_table[256]; const unsigned char _Byte_reverse_table[256] = {R3(0), R3(2), R3(1), R3(3)};

/* The queue: pages with room for some items, chained; one lock. The program's class makes, copies and destroys items and pages */
struct REP;
class _Concurrent_queue_base_v4
{
protected:
    struct _Page { _Page* _Next; size_t _Mask; };
private:
    REP* _My_rep;
protected:
    size_t _Items_per_page, _Item_size;
private:
    virtual void _Move_item(_Page&, size_t, void*) = 0; virtual void _Copy_item(_Page&, size_t, const void*) = 0; virtual void _Assign_and_destroy_item(void*, _Page&, size_t) = 0;
protected:
    E _Concurrent_queue_base_v4(size_t); E virtual ~_Concurrent_queue_base_v4();
    E void _Internal_push(const void*); E void _Internal_move_push(void*); E void _Internal_swap(_Concurrent_queue_base_v4&); E bool _Internal_pop_if_present(void*); E size_t _Internal_size() const; E bool _Internal_empty() const;
    virtual _Page* _Allocate_page() = 0; virtual void _Deallocate_page(_Page*) = 0;
    E void _Internal_finish_clear(); E void _Internal_throw_exception() const;
private:
    void add(const void* c, void* m); friend struct REP;
};
struct REP { SRWLOCK l; _Concurrent_queue_base_v4::_Page *head, *tail; size_t hi, ti; volatile size_t n; };
_Concurrent_queue_base_v4::_Concurrent_queue_base_v4(size_t z) { _Item_size = z; _Items_per_page = z <= 8 ? 32 : z <= 16 ? 16 : z <= 32 ? 8 : z <= 64 ? 4 : z <= 128 ? 2 : 1; _My_rep = (REP*)calloc(1, sizeof(REP)); if (!_My_rep) throw std::bad_alloc(); }
_Concurrent_queue_base_v4::~_Concurrent_queue_base_v4() { free(_My_rep); }
struct HOLD { SRWLOCK* l; HOLD(SRWLOCK* x) : l(x) { AcquireSRWLockExclusive(l); } ~HOLD() { ReleaseSRWLockExclusive(l); } };
void _Concurrent_queue_base_v4::add(const void* c, void* m)
{
    REP* r = _My_rep; HOLD h(&r->l);
    if (!r->tail || r->ti == _Items_per_page) { _Page* p = _Allocate_page(); p->_Next = 0; p->_Mask = 0; if (r->tail) r->tail->_Next = p; else { r->head = p; r->hi = 0; } r->tail = p; r->ti = 0; }
    if (m) _Move_item(*r->tail, r->ti, m); else _Copy_item(*r->tail, r->ti, c);
    ++r->ti; ++r->n;
}
void _Concurrent_queue_base_v4::_Internal_push(const void* p) { add(p, 0); }
void _Concurrent_queue_base_v4::_Internal_move_push(void* p) { add(0, p); }
bool _Concurrent_queue_base_v4::_Internal_pop_if_present(void* d)
{
    REP* r = _My_rep; if (!r->n) return false;
    HOLD h(&r->l); if (!r->n) return false;
    _Page* p = r->head; size_t i = r->hi++; --r->n;
    if (r->hi == _Items_per_page) { r->head = p->_Next; r->hi = 0; if (!r->head) { r->tail = 0; r->ti = 0; } } else p = 0;
    _Assign_and_destroy_item(d, p ? *p : *r->head, i);
    if (p) _Deallocate_page(p);
    return true;
}
size_t _Concurrent_queue_base_v4::_Internal_size() const { return _My_rep->n; }
bool _Concurrent_queue_base_v4::_Internal_empty() const { return _My_rep->n == 0; }
void _Concurrent_queue_base_v4::_Internal_finish_clear() { REP* r = _My_rep; for (_Page* p = r->head; p; ) { _Page* n = p->_Next; _Deallocate_page(p); p = n; } r->head = r->tail = 0; r->hi = r->ti = 0; r->n = 0; }
void _Concurrent_queue_base_v4::_Internal_swap(_Concurrent_queue_base_v4& o) { REP* t = _My_rep; _My_rep = o._My_rep; o._My_rep = t; }
void _Concurrent_queue_base_v4::_Internal_throw_exception() const { throw std::bad_alloc(); }

class _ReentrantBlockingLock { CRITICAL_SECTION c; public: E _ReentrantBlockingLock(); E ~_ReentrantBlockingLock(); E void _Acquire(); E void _Release(); };
_ReentrantBlockingLock::_ReentrantBlockingLock() { InitializeCriticalSection(&c); } _ReentrantBlockingLock::~_ReentrantBlockingLock() {} void _ReentrantBlockingLock::_Acquire() { EnterCriticalSection(&c); } void _ReentrantBlockingLock::_Release() { LeaveCriticalSection(&c); }
}
class task_continuation_context : public details::_ContextCallback { E task_continuation_context(); }; task_continuation_context::task_continuation_context() { memset((void*)this, 0, sizeof(void*)); }
class event { volatile long on; public: E event(); E ~event(); E void set(); E void reset(); E size_t wait(unsigned ms); };
event::event() : on(0) {} event::~event() {} void event::set() { _InterlockedExchange(&on, 1); } void event::reset() { _InterlockedExchange(&on, 0); } size_t event::wait(unsigned ms) { ULONGLONG t = GetTickCount64(); while (!on) { if (ms != INFINITE && GetTickCount64() - t >= ms) return (size_t)-1; Sleep(1); } return 0; }
class reader_writer_lock { SRWLOCK l; public: E reader_writer_lock(); E ~reader_writer_lock(); E void lock(); E bool try_lock(); E void lock_read(); E bool try_lock_read(); E void unlock();
    class scoped_lock { reader_writer_lock& r; public: explicit E scoped_lock(reader_writer_lock&); E ~scoped_lock(); }; class scoped_lock_read { reader_writer_lock& r; public: explicit E scoped_lock_read(reader_writer_lock&); E ~scoped_lock_read(); }; };
reader_writer_lock::reader_writer_lock() { InitializeSRWLock(&l); } reader_writer_lock::~reader_writer_lock() {} void reader_writer_lock::lock() { AcquireSRWLockExclusive(&l); } bool reader_writer_lock::try_lock() { return TryAcquireSRWLockExclusive(&l); } void reader_writer_lock::lock_read() { AcquireSRWLockShared(&l); } bool reader_writer_lock::try_lock_read() { return TryAcquireSRWLockShared(&l); }
void reader_writer_lock::unlock() { if ((LONG64)l.Ptr < 0) ReleaseSRWLockExclusive(&l); else ReleaseSRWLockShared(&l); }
reader_writer_lock::scoped_lock::scoped_lock(reader_writer_lock& x) : r(x) { r.lock(); } reader_writer_lock::scoped_lock::~scoped_lock() { r.unlock(); } reader_writer_lock::scoped_lock_read::scoped_lock_read(reader_writer_lock& x) : r(x) { r.lock_read(); } reader_writer_lock::scoped_lock_read::~scoped_lock_read() { r.unlock(); }
}
