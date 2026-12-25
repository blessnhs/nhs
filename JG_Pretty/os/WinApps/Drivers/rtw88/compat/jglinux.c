/*
 * jglinux.c - jglinux.h에서 선언한 함수: 메모리, 시간, 작업 스레드, 인터럽트, 패킷 버퍼
 */

#include "jglinux_os.h"

/* ---------------------------------------------------------------------------
 * 메모리와 문자열
 * ------------------------------------------------------------------------- */
#define POOL_TAG 0x38387472                                 /* 'rt88' */

void* kzalloc( size_t size, gfp_t flags )
{
    void* p = ExAllocatePoolWithTag( NonPagedPoolNx, size, POOL_TAG );
    if( p ) memset( p, 0, size );
    return p;
}

void kfree( const void* p ) { if( p ) ExFreePoolWithTag( ( void* )p, POOL_TAG ); }

void* kmemdup( const void* p, size_t size, gfp_t flags )
{
    void* copy = kzalloc( size, flags );
    if( copy ) memcpy( copy, p, size );
    return copy;
}

int memcmp( const void* a, const void* b, size_t n )
{
    const u8 *x = a, *y = b;
    for( ; n ; n--, x++, y++ )
        if( *x != *y ) return *x - *y;
    return 0;
}

int scnprintf( char* out, size_t size, const char* format, ... )    /* 진단용 글자를 만드는 곳에서만 쓴다 */
{
    if( size ) out[ 0 ] = 0;
    return 0;
}

/* ---------------------------------------------------------------------------
 * 시간
 * ------------------------------------------------------------------------- */
static BOOLEAN can_sleep( void )
{
    u64 flags;
    __asm__ volatile( "pushfq\n\tpopq %0" : "=r"( flags ) );
    return ( flags & 0x200 ) != 0;
}

u64 jg_microseconds( void )
{
    LARGE_INTEGER frequency, now = KeQueryPerformanceCounter( &frequency );
    return ( u64 )now.QuadPart / ( ( u64 )frequency.QuadPart / 1000000 );
}

unsigned long jg_jiffies( void ) { return ( unsigned long )( jg_microseconds() / 1000 ); }

void msleep( unsigned int ms )
{
    LARGE_INTEGER interval;
    interval.QuadPart = -( LONGLONG )ms * 10000;
    if( can_sleep() ) KeDelayExecutionThread( KernelMode, FALSE, &interval );
    else mdelay( ms );
}

void usleep_range( unsigned long from, unsigned long to )
{
    if( from >= 1000 ) msleep( from / 1000 );
    else udelay( from );
}

unsigned long wait_for_completion_timeout( struct completion* c, unsigned long timeout )
{
    unsigned long start = jiffies, passed = 0;
    while( !c->done && passed < timeout )
    {
        msleep( 1 );
        passed = jiffies - start;
    }
    if( !c->done ) return 0;
    if( c->done == 1 ) c->done = 0;                         /* complete()는 한 번만 깨운다 */
    return passed < timeout ? timeout - passed : 1;
}

/* ---------------------------------------------------------------------------
 * 작업과 타이머: 스레드 하나가 시각이 된 것부터 실행한다
 * ------------------------------------------------------------------------- */
static struct
{
    spinlock_t                      lock;
    struct list_head                pending;
    struct work_struct* volatile    running;
    KEVENT                          wake;
    PVOID                           thread;
    volatile BOOLEAN                stop;
} worker;

void jg_init_work( struct work_struct* work, void ( *func )( struct work_struct* ) )
{
    INIT_LIST_HEAD( &work->entry );
    work->func = func;
    work->pending = false;
}

bool jg_queue( struct work_struct* work, unsigned long delay, bool replace )
{
    bool queued = false;
    spin_lock( &worker.lock );
    if( ( !work->pending || replace ) && !worker.stop )
    {
        list_del_init( &work->entry );
        work->due = jiffies + delay;
        work->pending = true;
        list_add_tail( &work->entry, &worker.pending );
        queued = true;
    }
    spin_unlock( &worker.lock );
    if( queued ) KeSetEvent( &worker.wake, 0, FALSE );
    return queued;
}

bool cancel_work_sync( struct work_struct* work )
{
    bool pending;
    if( !work->func ) return false;
    spin_lock( &worker.lock );
    pending = work->pending;
    list_del_init( &work->entry );
    work->pending = false;
    spin_unlock( &worker.lock );
    while( worker.running == work ) msleep( 1 );
    return pending;
}

static void timer_work( struct work_struct* work )
{
    struct timer_list* timer = container_of( work, struct timer_list, work );
    timer->function( timer );
}

void timer_setup( struct timer_list* timer, void ( *function )( struct timer_list* ), unsigned int flags )
{
    jg_init_work( &timer->work, timer_work );
    timer->function = function;
}

static void NTAPI worker_thread( PVOID context )
{
    while( !worker.stop )
    {
        struct work_struct *work, *next = NULL;
        unsigned long now = jiffies, wait = 1000;
        LARGE_INTEGER timeout;
        spin_lock( &worker.lock );
        list_for_each_entry( work, &worker.pending, entry )
        {
            long left = ( long )( work->due - now );
            if( left <= 0 ) { next = work; break; }
            if( ( unsigned long )left < wait ) wait = ( unsigned long )left;
        }
        if( next )
        {
            list_del_init( &next->entry );
            next->pending = false;
            worker.running = next;
        }
        spin_unlock( &worker.lock );
        if( next )
        {
            next->func( next );
            worker.running = NULL;
            continue;
        }
        timeout.QuadPart = -( LONGLONG )wait * 10000;
        KeWaitForSingleObject( &worker.wake, Executive, KernelMode, FALSE, &timeout );
    }
}

/* ---------------------------------------------------------------------------
 * 인터럽트와 NAPI: 인터럽트 처리 함수 다음 단계는 모두 DPC 하나에서 실행한다
 * ------------------------------------------------------------------------- */
static struct
{
    irq_handler_t       handler, thread;
    void*               context;
    ULONG               vector;                             /* 없으면 ~0 */
    PVOID               interrupt;
    KDPC                dpc;
    KSPIN_LOCK          lock;                               /* DPC가 도는 동안 잡는다 */
    struct napi_struct* napi;
    PVOID               poller;
    volatile BOOLEAN    stop;
} irq;

/* 카드가 켜져 있을 때만 건드린다. 꺼진 카드의 레지스터에서는 엉뚱한 값이 읽힌다 */
static BOOLEAN irq_running( void )
{
    struct napi_struct* napi = irq.napi;
    return napi && napi->enabled;
}

static void NTAPI irq_dpc( KDPC* dpc, PVOID context, PVOID arg1, PVOID arg2 )
{
    int rounds = 0;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc( &irq.lock );
    if( irq_running() ) irq.thread( 0, irq.context );
    while( irq.napi && irq.napi->enabled && irq.napi->scheduled && rounds++ < 8 )
    {
        irq.napi->scheduled = false;
        if( irq.napi->poll( irq.napi, 64 ) >= 64 ) irq.napi->scheduled = true;
    }
    KeReleaseSpinLock( &irq.lock, irql );
}

static BOOLEAN NTAPI irq_service( PVOID interrupt, PVOID context )
{
    if( !irq_running() ) return FALSE;
    if( irq.handler( 0, irq.context ) == IRQ_WAKE_THREAD ) KeInsertQueueDpc( &irq.dpc, NULL, NULL );
    return TRUE;
}

/* 인터럽트가 오지 않는 컴퓨터(ACPI의 인터럽트 배선을 커널이 모른다)에서도 동작하도록 카드를 직접 살핀다 */
static void NTAPI irq_poller( PVOID context )
{
    while( !irq.stop )
    {
        if( irq_running() ) KeInsertQueueDpc( &irq.dpc, NULL, NULL );
        msleep( 1 );
    }
}

static NTSTATUS start_thread( PKSTART_ROUTINE routine, PVOID* thread )
{
    HANDLE handle;
    NTSTATUS status = PsCreateSystemThread( &handle, 0, NULL, NULL, NULL, routine, NULL );
    if( !NT_SUCCESS( status ) ) return status;
    ObReferenceObjectByHandle( handle, 0, NULL, KernelMode, thread, NULL );
    ZwClose( handle );
    return STATUS_SUCCESS;
}

static void join_thread( PVOID* thread )
{
    if( !*thread ) return;
    KeWaitForSingleObject( *thread, Executive, KernelMode, FALSE, NULL );
    ObDereferenceObject( *thread );
    *thread = NULL;
}

int devm_request_threaded_irq( struct device* dev, int number, irq_handler_t handler, irq_handler_t thread, unsigned long flags,
                               const char* name, void* context )
{
    irq.handler = handler;
    irq.thread = thread;
    irq.context = context;
    irq.stop = FALSE;
    KeInitializeDpc( &irq.dpc, irq_dpc, NULL );
    irq.interrupt = NULL;
    if( number >= 0 && !NT_SUCCESS( IoConnectInterrupt( &irq.interrupt, irq_service, NULL, NULL, ( ULONG )number, ( KIRQL )number,
                                                        ( KIRQL )number, LevelSensitive, TRUE, 1, FALSE ) ) )
        irq.interrupt = NULL;
    if( !NT_SUCCESS( start_thread( irq_poller, &irq.poller ) ) )
    {
        devm_free_irq( dev, number, context );
        return -ENOMEM;
    }
    return 0;
}

void devm_free_irq( struct device* dev, int number, void* context )
{
    irq.stop = TRUE;
    join_thread( &irq.poller );
    if( irq.interrupt ) IoDisconnectInterrupt( irq.interrupt );
    irq.interrupt = NULL;
    KeFlushQueuedDpcs();
}

void synchronize_irq( int number )
{
    KIRQL irql = KeAcquireSpinLockRaiseToDpc( &irq.lock );
    KeReleaseSpinLock( &irq.lock, irql );
}

void netif_napi_add( struct net_device* dev, struct napi_struct* napi, int ( *poll )( struct napi_struct*, int ) )
{
    napi->poll = poll;
    napi->scheduled = napi->enabled = false;
    irq.napi = napi;
}

void netif_napi_del( struct napi_struct* napi ) { irq.napi = NULL; }
void napi_enable( struct napi_struct* napi ) { napi->enabled = true; }
void napi_disable( struct napi_struct* napi ) { napi->enabled = napi->scheduled = false; synchronize_irq( 0 ); }
void napi_schedule( struct napi_struct* napi ) { napi->scheduled = true; }  /* irq_dpc()가 이어서 실행한다 */

/* ---------------------------------------------------------------------------
 * DMA
 * ------------------------------------------------------------------------- */
void* dma_alloc_coherent( struct device* dev, size_t size, dma_addr_t* dma, gfp_t flags )
{
    PHYSICAL_ADDRESS highest;
    void* p;
    highest.QuadPart = 0xFFFFFFFF;
    p = MmAllocateContiguousMemory( size, highest );
    if( !p ) return NULL;
    memset( p, 0, size );
    *dma = ( dma_addr_t )MmGetPhysicalAddress( p ).QuadPart;
    return p;
}

void dma_free_coherent( struct device* dev, size_t size, void* p, dma_addr_t dma ) { if( p ) MmFreeContiguousMemory( p ); }

/* ---------------------------------------------------------------------------
 * 패킷 버퍼. 자주 쓰는 크기는 모아 두었다가 다시 쓴다
 * ------------------------------------------------------------------------- */
#define SKB_POOL_SIZE   2560
#define SKB_POOL_MAX    128
static struct { spinlock_t lock; struct sk_buff* free; int count; } skbs;

struct sk_buff* alloc_skb( unsigned int size, gfp_t flags )
{
    struct sk_buff* skb = NULL;
    unsigned int capacity = size <= SKB_POOL_SIZE ? SKB_POOL_SIZE : size;
    if( capacity == SKB_POOL_SIZE )
    {
        spin_lock( &skbs.lock );
        skb = skbs.free;
        if( skb )
        {
            skbs.free = skb->next;
            skbs.count--;
        }
        spin_unlock( &skbs.lock );
    }
    if( !skb ) skb = ExAllocatePoolWithTag( NonPagedPoolNx, sizeof( *skb ) + capacity, POOL_TAG );
    if( !skb ) return NULL;
    memset( skb, 0, sizeof( *skb ) );
    skb->head = skb->data = ( u8* )( skb + 1 );
    skb->end = skb->head + capacity;
    return skb;
}

void kfree_skb( struct sk_buff* skb )
{
    if( !skb ) return;
    if( skb->end - skb->head == SKB_POOL_SIZE )
    {
        spin_lock( &skbs.lock );
        if( skbs.count < SKB_POOL_MAX )
        {
            skb->next = skbs.free;
            skbs.free = skb;
            skbs.count++;
            skb = NULL;
        }
        spin_unlock( &skbs.lock );
    }
    kfree( skb );
}

struct sk_buff* skb_copy( const struct sk_buff* skb, gfp_t flags )
{
    unsigned int headroom = ( unsigned int )( skb->data - skb->head );
    struct sk_buff* copy = alloc_skb( headroom + skb->len, flags );
    if( !copy ) return NULL;
    skb_reserve( copy, headroom );
    skb_put_data( copy, skb->data, skb->len );
    copy->queueMapping = skb->queueMapping;
    copy->protocol = skb->protocol;
    copy->priority = skb->priority;
    memcpy( copy->cb, skb->cb, sizeof( copy->cb ) );
    return copy;
}

void __skb_queue_tail( struct sk_buff_head* h, struct sk_buff* skb )
{
    skb->next = ( struct sk_buff* )h;
    skb->prev = h->prev;
    h->prev->next = skb;
    h->prev = skb;
    h->qlen++;
}

void __skb_unlink( struct sk_buff* skb, struct sk_buff_head* h )
{
    skb->next->prev = skb->prev;
    skb->prev->next = skb->next;
    skb->next = skb->prev = NULL;
    h->qlen--;
}

void skb_queue_tail( struct sk_buff_head* h, struct sk_buff* skb )
{
    spin_lock( &h->lock );
    __skb_queue_tail( h, skb );
    spin_unlock( &h->lock );
}

void skb_unlink( struct sk_buff* skb, struct sk_buff_head* h )
{
    spin_lock( &h->lock );
    __skb_unlink( skb, h );
    spin_unlock( &h->lock );
}

struct sk_buff* skb_dequeue( struct sk_buff_head* h )
{
    struct sk_buff* skb;
    spin_lock( &h->lock );
    skb = h->next == ( struct sk_buff* )h ? NULL : h->next;
    if( skb ) __skb_unlink( skb, h );
    spin_unlock( &h->lock );
    return skb;
}

void skb_queue_purge( struct sk_buff_head* h )
{
    struct sk_buff* skb;
    while( ( skb = skb_dequeue( h ) ) != NULL ) kfree_skb( skb );
}

/* ---------------------------------------------------------------------------
 * 그 밖
 * ------------------------------------------------------------------------- */
void eth_random_addr( u8* a )
{
    static u64 seed;
    int i;
    seed = ( seed ^ jg_microseconds() ) * 6364136223846793005ULL + 1442695040888963407ULL;
    for( i = 0 ; i < ETH_ALEN ; i++ ) a[ i ] = ( u8 )( seed >> ( 16 + i * 8 ) );
    a[ 0 ] = ( u8 )( ( a[ 0 ] & ~1 ) | 2 );
}

/* 802.11n/ac의 물리 계층 속도 (표준의 표와 같은 계산) */
u32 cfg80211_calculate_bitrate( struct rate_info* r )
{
    static const u8 bitsPerCarrier[ 10 ][ 2 ] =             /* 변조 비트 수, 부호율(1/12 단위) */
        { { 1, 6 }, { 2, 6 }, { 2, 9 }, { 4, 6 }, { 4, 9 }, { 6, 8 }, { 6, 9 }, { 6, 10 }, { 8, 9 }, { 8, 10 } };
    u32 carriers = r->bw == RATE_INFO_BW_80 ? 234 : r->bw == RATE_INFO_BW_40 ? 108 : 52;
    u32 streams, mcs, bits;
    if( !( r->flags & ( RATE_INFO_FLAGS_MCS | RATE_INFO_FLAGS_VHT_MCS ) ) ) return r->legacy;
    streams = ( r->flags & RATE_INFO_FLAGS_MCS ) ? r->mcs / 8 + 1 : r->nss;
    mcs = ( r->flags & RATE_INFO_FLAGS_MCS ) ? r->mcs % 8 : r->mcs;
    if( mcs > 9 ) return 0;
    bits = carriers * streams * bitsPerCarrier[ mcs ][ 0 ] * bitsPerCarrier[ mcs ][ 1 ] / 12;   /* 심벌 하나의 비트 */
    return ( r->flags & RATE_INFO_FLAGS_SHORT_GI ) ? bits * 100 / 36 : bits * 10 / 4;           /* 3.6us, 4us */
}

NTSTATUS jg_linux_start( void )
{
    memset( &worker, 0, sizeof( worker ) );
    memset( &irq, 0, sizeof( irq ) );
    INIT_LIST_HEAD( &worker.pending );
    KeInitializeEvent( &worker.wake, SynchronizationEvent, FALSE );
    return start_thread( worker_thread, &worker.thread );
}

void jg_linux_stop( void )
{
    worker.stop = TRUE;
    KeSetEvent( &worker.wake, 0, FALSE );
    join_thread( &worker.thread );
    KeFlushQueuedDpcs();
    while( skbs.free )
    {
        struct sk_buff* skb = skbs.free;
        skbs.free = skb->next;
        kfree( skb );
    }
    skbs.count = 0;
}
