/*
 * jglinux.h - Realtek rtw88 드라이버가 쓰는 Linux 함수를 JG OS 드라이버 함수로 바꾼다
 *
 * rtw88 폴더의 .c/.h는 Linux의 원본 그대로이고, 원본이 포함하는 <linux/...>, <net/...>은 모두 이 파일이 대신한다.
 * 여기 있는 선언은 rtw88이 쓰는 부분만 새로 적은 것이다. 802.11의 상수는 표준에 정해진 값이다.
 *
 * Linux와 다른 점
 *  - 스핀락은 종류에 관계없이 인터럽트를 끈다 (KeAcquireSpinLockRaiseToDpc).
 *  - 작업(work)과 타이머는 드라이버의 작업 스레드 하나가 차례로 실행한다.
 *  - 기다리는 큐(wait queue)는 조건을 1ms마다 다시 확인한다.
 *  - DMA 주소는 실제 주소와 같고 캐시는 하드웨어가 맞춘다.
 */
#ifndef JGLINUX_H
#define JGLINUX_H

#include "../../../../Kernel/64bit/source/DriverKit.h"

/* ---------------------------------------------------------------------------
 * 자료형
 * ------------------------------------------------------------------------- */
typedef unsigned char       u8, __u8, uint8_t;
typedef unsigned short      u16, __u16, uint16_t, __le16, __be16;
typedef unsigned int        u32, __u32, uint32_t, __le32, __be32, gfp_t;
typedef unsigned long long  u64, __u64, uint64_t, __le64, __be64, dma_addr_t, uintptr_t, kernel_ulong_t;
typedef signed char         s8, int8_t;
typedef short               s16, int16_t;
typedef int                 s32, int32_t, irqreturn_t, pci_power_t, netdev_tx_t;
typedef long long           s64, int64_t, ssize_t;
typedef unsigned long long  size_t;
typedef _Bool               bool;
#define true                1
#define false               0

#define U8_MAX              0xFF
#define U16_MAX             0xFFFF
#define S8_MAX              127
#define S8_MIN              ( -128 )
#define __iomem
#define __bitwise
#define __force
#define __rcu
#define __user
#define __init
#define __exit
#define __maybe_unused      __attribute__(( unused ))
#define __packed            __attribute__(( packed ))
#define __aligned( x )      __attribute__(( aligned( x ) ))
#define __printf( a, b )
#define __always_inline     inline __attribute__(( always_inline ))
#define inline              __inline__
#define typeof              __typeof__
#define static_assert( ... ) _Static_assert( __VA_ARGS__, "" )
#define fallthrough         __attribute__(( fallthrough ))
#define likely( x )         ( x )
#define unlikely( x )       ( x )
#define offsetof( t, m )    __builtin_offsetof( t, m )
#define container_of( p, t, m ) ( ( t* )( ( char* )( p ) - offsetof( t, m ) ) )
#define ARRAY_SIZE( a )     ( sizeof( a ) / sizeof( ( a )[ 0 ] ) )
#define BUILD_BUG_ON( c )   _Static_assert( !( c ), "" )
#define BUILD_BUG_ON_ZERO( c ) 0
#define READ_ONCE( x )      ( *( volatile typeof( x )* )&( x ) )
#define WRITE_ONCE( x, v )  ( *( volatile typeof( x )* )&( x ) = ( v ) )

#define EXPORT_SYMBOL( x )      struct jg_unused
#define MODULE_AUTHOR( x )      struct jg_unused
#define MODULE_DESCRIPTION( x ) struct jg_unused
#define MODULE_LICENSE( x )     struct jg_unused
#define MODULE_FIRMWARE( x )    struct jg_unused
#define MODULE_PARM_DESC( a, b ) struct jg_unused
#define MODULE_DEVICE_TABLE( a, b ) struct jg_unused
#define module_param_named( a, b, c, d ) struct jg_unused
#define THIS_MODULE             NULL
#define KBUILD_MODNAME          "rtwlane"

#define EPERM       1
#define ENOENT      2
#define EIO         5
#define EAGAIN      11
#define ENOMEM      12
#define EFAULT      14
#define EBUSY       16
#define ENODEV      19
#define EINVAL      22
#define ENOSPC      28
#define ENODATA     61
#define EALREADY    114
#define ETIMEDOUT   110
#define EOPNOTSUPP  95
#define ENOTSUPP    524

/* ---------------------------------------------------------------------------
 * 계산
 * ------------------------------------------------------------------------- */
#define min( a, b )         ( { typeof( a ) a_ = ( a ); typeof( b ) b_ = ( b ); a_ < b_ ? a_ : b_; } )
#define max( a, b )         ( { typeof( a ) a_ = ( a ); typeof( b ) b_ = ( b ); a_ > b_ ? a_ : b_; } )
#define min3( a, b, c )     min( min( a, b ), c )
#define max3( a, b, c )     max( max( a, b ), c )
#define min_t( t, a, b )    ( { t a_ = ( t )( a ); t b_ = ( t )( b ); a_ < b_ ? a_ : b_; } )
#define max_t( t, a, b )    ( { t a_ = ( t )( a ); t b_ = ( t )( b ); a_ > b_ ? a_ : b_; } )
#define clamp_t( t, v, l, h ) min_t( t, max_t( t, v, l ), h )
#define clamp( v, l, h )    clamp_t( typeof( v ), v, l, h )
#define abs( x )            ( { typeof( x ) x_ = ( x ); x_ < 0 ? -x_ : x_; } )
#define swap( a, b )        do { typeof( a ) t_ = ( a ); ( a ) = ( b ); ( b ) = t_; } while( 0 )
#define DIV_ROUND_UP( n, d ) ( ( ( n ) + ( d ) - 1 ) / ( d ) )
#define roundup( x, y )     ( ( ( ( x ) + ( y ) - 1 ) / ( y ) ) * ( y ) )
#define round_up( x, y )    roundup( x, y )
#define ALIGN( x, a )       ( ( ( x ) + ( a ) - 1 ) & ~( ( typeof( x ) )( a ) - 1 ) )

/* long은 32비트다 (Windows의 LLP64) */
#define BITS_PER_LONG       32
#define BITS_PER_BYTE       8
#define BITS_TO_LONGS( n )  DIV_ROUND_UP( n, BITS_PER_LONG )
#define DECLARE_BITMAP( name, bits ) unsigned long name[ BITS_TO_LONGS( bits ) ]
#define BIT( n )            ( 1UL << ( n ) )
#define BIT_ULL( n )        ( 1ULL << ( n ) )
#define GENMASK( h, l )     ( ( ( ~0UL ) << ( l ) ) & ( ~0UL >> ( BITS_PER_LONG - 1 - ( h ) ) ) )
#define GENMASK_ULL( h, l ) ( ( ( ~0ULL ) << ( l ) ) & ( ~0ULL >> ( 63 - ( h ) ) ) )

static inline unsigned int hweight8( u8 x )     { return ( unsigned int )( ( ( x * 0x0802U & 0x22110U ) | ( x * 0x8020U & 0x88440U ) ) * 0x10101U >> 16 & 0xFF ) ; }
static inline int __ffs( unsigned long x )      { return __builtin_ctzl( x ); }
static inline int __fls( unsigned long x )      { return BITS_PER_LONG - 1 - __builtin_clzl( x ); }
static inline int ffs( int x )                  { return x ? __builtin_ctz( x ) + 1 : 0; }
static inline int fls( unsigned int x )         { return x ? 32 - __builtin_clz( x ) : 0; }
static inline int ilog2( unsigned int x )       { return 31 - __builtin_clz( x ); }

#define __bf_shf( m )               ( __builtin_ctzll( m ) )
#define FIELD_GET( mask, reg )      ( ( typeof( mask ) )( ( ( reg ) & ( mask ) ) >> __bf_shf( mask ) ) )
#define FIELD_PREP( mask, val )     ( ( ( typeof( mask ) )( val ) << __bf_shf( mask ) ) & ( mask ) )
#define JG_BITFIELD( type, base ) \
    static __always_inline base type##_get_bits( base v, base f )       { return ( base )( ( v & f ) >> __bf_shf( f ) ); } \
    static __always_inline base type##_encode_bits( base v, base f )    { return ( base )( ( ( base )( v << __bf_shf( f ) ) ) & f ); } \
    static __always_inline void type##p_replace_bits( base* p, base v, base f ) \
    { *p = ( base )( ( *p & ~f ) | type##_encode_bits( v, f ) ); }
JG_BITFIELD( u8, u8 )
JG_BITFIELD( u16, u16 )
JG_BITFIELD( u32, u32 )
JG_BITFIELD( u64, u64 )
JG_BITFIELD( le16, u16 )
JG_BITFIELD( le32, u32 )
JG_BITFIELD( le64, u64 )

#define cpu_to_le16( x )    ( ( u16 )( x ) )
#define cpu_to_le32( x )    ( ( u32 )( x ) )
#define cpu_to_le64( x )    ( ( u64 )( x ) )
#define le16_to_cpu( x )    ( ( u16 )( x ) )
#define le32_to_cpu( x )    ( ( u32 )( x ) )
#define le64_to_cpu( x )    ( ( u64 )( x ) )
#define __le16_to_cpu( x )  ( ( u16 )( x ) )
#define __cpu_to_le16( x )  ( ( u16 )( x ) )
#define cpu_to_be16( x )    ( ( u16 )__builtin_bswap16( ( u16 )( x ) ) )
#define __LITTLE_ENDIAN     1234
static inline u8 bcd2bin( u8 x )                { return ( u8 )( ( x & 15 ) + ( x >> 4 ) * 10 ); }

static inline void set_bit( int n, volatile unsigned long* p )              { __atomic_fetch_or( &p[ n / 32 ], 1UL << ( n % 32 ), __ATOMIC_SEQ_CST ); }
static inline void clear_bit( int n, volatile unsigned long* p )            { __atomic_fetch_and( &p[ n / 32 ], ~( 1UL << ( n % 32 ) ), __ATOMIC_SEQ_CST ); }
static inline bool test_bit( int n, const volatile unsigned long* p )       { return ( p[ n / 32 ] >> ( n % 32 ) ) & 1; }
static inline bool test_and_set_bit( int n, volatile unsigned long* p )     { return ( __atomic_fetch_or( &p[ n / 32 ], 1UL << ( n % 32 ), __ATOMIC_SEQ_CST ) >> ( n % 32 ) ) & 1; }
static inline bool test_and_clear_bit( int n, volatile unsigned long* p )   { return ( __atomic_fetch_and( &p[ n / 32 ], ~( 1UL << ( n % 32 ) ), __ATOMIC_SEQ_CST ) >> ( n % 32 ) ) & 1; }
#define __set_bit           set_bit
#define __clear_bit         clear_bit
static inline unsigned long jg_find_bit( const unsigned long* p, unsigned long size, unsigned long from, bool value )
{
    while( from < size && test_bit( ( int )from, p ) != value ) from++;
    return from;
}
#define find_first_bit( p, size )           jg_find_bit( p, size, 0, true )
#define find_next_bit( p, size, from )      jg_find_bit( p, size, from, true )
#define find_first_zero_bit( p, size )      jg_find_bit( p, size, 0, false )
#define find_next_zero_bit( p, size, from ) jg_find_bit( p, size, from, false )
#define for_each_set_bit( bit, p, size )    for( ( bit ) = find_first_bit( p, size ) ; ( bit ) < ( size ) ; ( bit ) = find_next_bit( p, size, ( bit ) + 1 ) )
static inline void bitmap_zero( unsigned long* p, int bits )                { memset( p, 0, BITS_TO_LONGS( bits ) * sizeof( long ) ); }

/* 지수 가중 이동 평균 (weight는 2의 거듭제곱) */
#define DECLARE_EWMA( name, precision, weight ) \
    struct ewma_##name { unsigned long internal; }; \
    static inline void ewma_##name##_init( struct ewma_##name* e ) { e->internal = 0; } \
    static inline unsigned long ewma_##name##_read( struct ewma_##name* e ) { return e->internal >> ( precision ); } \
    static inline void ewma_##name##_add( struct ewma_##name* e, unsigned long val ) \
    { \
        unsigned long v = e->internal; \
        e->internal = v ? ( unsigned long )( ( ( u64 )v * ( ( weight ) - 1 ) + ( ( u64 )val << ( precision ) ) ) / ( weight ) ) : val << ( precision ); \
    }

/* ---------------------------------------------------------------------------
 * 메모리와 문자열
 * ------------------------------------------------------------------------- */
#define GFP_KERNEL  0
#define GFP_ATOMIC  0
#define GFP_DMA     0
#define __GFP_ZERO  0
void* kzalloc( size_t size, gfp_t flags );
void  kfree( const void* p );
#define kmalloc                         kzalloc
#define vmalloc( size )                 kzalloc( size, 0 )
#define vzalloc( size )                 kzalloc( size, 0 )
#define vfree                           kfree
#define kcalloc( n, size, flags )       kzalloc( ( n ) * ( size ), flags )
void* kmemdup( const void* p, size_t size, gfp_t flags );
#define devm_kmemdup( dev, p, size, flags ) kmemdup( p, size, flags )
#define struct_size( p, member, n )     ( sizeof( *( p ) ) + sizeof( ( p )->member[ 0 ] ) * ( n ) )
int   memcmp( const void* a, const void* b, size_t n );
#define memmove                         memcpy
int   scnprintf( char* out, size_t size, const char* format, ... );

struct seq_file;
#define seq_printf( ... )               do {} while( 0 )
#define seq_puts( ... )                 do {} while( 0 )

/* ---------------------------------------------------------------------------
 * 시간
 * ------------------------------------------------------------------------- */
#define HZ                              1000
unsigned long jg_jiffies( void );
#define jiffies                         jg_jiffies()
#define msecs_to_jiffies( ms )          ( ( unsigned long )( ms ) )
#define round_jiffies_relative( j )     ( j )
#define time_after( a, b )              ( ( long )( ( b ) - ( a ) ) < 0 )
#define udelay( us )                    KeStallExecutionProcessor( ( ULONG )( us ) )
#define mdelay( ms )                    KeStallExecutionProcessor( ( ULONG )( ms ) * 1000 )
void msleep( unsigned int ms );
void usleep_range( unsigned long from, unsigned long to );
#define cond_resched()                  do {} while( 0 )

#define JG_POLL( op, val, cond, sleep, timeoutUs, ... ) \
    ( { \
        u64 end_ = jg_microseconds() + ( timeoutUs ); \
        int ret_; \
        for( ;; ) \
        { \
            bool late_ = jg_microseconds() > end_; \
            ( val ) = op( __VA_ARGS__ ); \
            if( cond ) { ret_ = 0; break; } \
            if( late_ ) { ret_ = -ETIMEDOUT; break; } \
            sleep; \
        } \
        ret_; \
    } )
u64 jg_microseconds( void );
#define read_poll_timeout( op, val, cond, sleepUs, timeoutUs, before, ... ) \
    JG_POLL( op, val, cond, usleep_range( ( sleepUs ) / 2, sleepUs ), timeoutUs, __VA_ARGS__ )
#define read_poll_timeout_atomic( op, val, cond, delayUs, timeoutUs, before, ... ) \
    JG_POLL( op, val, cond, udelay( delayUs ), timeoutUs, __VA_ARGS__ )

/* ---------------------------------------------------------------------------
 * 기록
 * ------------------------------------------------------------------------- */
struct device { void* driverData; void* owner; };
#define dev_err( dev, ... )             DbgPrint( __VA_ARGS__ )
#define dev_warn( dev, ... )            DbgPrint( __VA_ARGS__ )
#define dev_info( dev, ... )            DbgPrint( __VA_ARGS__ )
#define dev_dbg( dev, ... )             do {} while( 0 )
#define pr_err( ... )                   DbgPrint( __VA_ARGS__ )
#define WARN( c, ... )                  ( { bool c_ = !!( c ); if( c_ ) DbgPrint( __VA_ARGS__ ); c_; } )
#define WARN_ONCE( c, ... )             ( { static bool once_; bool c_ = !!( c ); if( c_ && !once_ ) { once_ = true; DbgPrint( __VA_ARGS__ ); } c_; } )
#define WARN_ON( c )                    WARN_ONCE( c, "WARN_ON at %s:%d", __FILE_NAME__, __LINE__ )
#define WARN_ON_ONCE( c )               WARN_ON( c )
#define dev_get_drvdata( dev )          ( ( dev )->driverData )
#define dev_coredumpv( dev, data, size, flags ) vfree( data )
#define device_set_wakeup_enable( dev, on ) do {} while( 0 )
struct dentry;

/* ---------------------------------------------------------------------------
 * 연결 리스트
 * ------------------------------------------------------------------------- */
struct list_head { struct list_head *next, *prev; };
static inline void INIT_LIST_HEAD( struct list_head* h )                    { h->next = h->prev = h; }
static inline void jg_list_insert( struct list_head* n, struct list_head* prev, struct list_head* next )
{
    next->prev = n;
    n->next = next;
    n->prev = prev;
    prev->next = n;
}
static inline void list_add( struct list_head* n, struct list_head* h )      { jg_list_insert( n, h, h->next ); }
static inline void list_add_tail( struct list_head* n, struct list_head* h ) { jg_list_insert( n, h->prev, h ); }
static inline void list_del( struct list_head* n )                          { n->next->prev = n->prev; n->prev->next = n->next; }
static inline void list_del_init( struct list_head* n )                     { list_del( n ); INIT_LIST_HEAD( n ); }
static inline bool list_empty( const struct list_head* h )                  { return h->next == h; }
#define list_entry( p, t, m )           container_of( p, t, m )
#define list_first_entry( h, t, m )     list_entry( ( h )->next, t, m )
#define list_first_entry_or_null( h, t, m ) ( list_empty( h ) ? NULL : list_first_entry( h, t, m ) )
#define list_for_each_entry( pos, h, m ) \
    for( pos = list_entry( ( h )->next, typeof( *pos ), m ) ; &pos->m != ( h ) ; pos = list_entry( pos->m.next, typeof( *pos ), m ) )
#define list_for_each_entry_safe( pos, n, h, m ) \
    for( pos = list_entry( ( h )->next, typeof( *pos ), m ), n = list_entry( pos->m.next, typeof( *pos ), m ) ; &pos->m != ( h ) ; \
         pos = n, n = list_entry( n->m.next, typeof( *n ), m ) )

/* ---------------------------------------------------------------------------
 * 동기화
 * ------------------------------------------------------------------------- */
typedef struct { volatile int counter; } atomic_t;
#define atomic_set( a, v )              __atomic_store_n( &( a )->counter, v, __ATOMIC_SEQ_CST )
#define atomic_read( a )                __atomic_load_n( &( a )->counter, __ATOMIC_SEQ_CST )
#define atomic_inc( a )                 ( ( void )__atomic_add_fetch( &( a )->counter, 1, __ATOMIC_SEQ_CST ) )
#define atomic_dec( a )                 ( ( void )__atomic_sub_fetch( &( a )->counter, 1, __ATOMIC_SEQ_CST ) )
#define atomic_inc_return( a )          __atomic_add_fetch( &( a )->counter, 1, __ATOMIC_SEQ_CST )
static inline int atomic_dec_if_positive( atomic_t* a )
{
    int v = atomic_read( a );
    while( v > 0 && !__atomic_compare_exchange_n( &a->counter, &v, v - 1, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST ) ) {}
    return v - 1;
}

typedef struct { KSPIN_LOCK lock; KIRQL irql; } spinlock_t;
static inline void spin_lock_init( spinlock_t* l )                          { l->lock = 0; }
static inline void spin_lock( spinlock_t* l )                               { KIRQL irql = KeAcquireSpinLockRaiseToDpc( &l->lock ); l->irql = irql; }
static inline void spin_unlock( spinlock_t* l )                             { KeReleaseSpinLock( &l->lock, l->irql ); }
#define spin_lock_bh                    spin_lock
#define spin_unlock_bh                  spin_unlock
#define spin_lock_irqsave( l, flags )   do { spin_lock( l ); ( flags ) = 0; } while( 0 )
#define spin_unlock_irqrestore( l, flags ) do { ( void )( flags ); spin_unlock( l ); } while( 0 )
#define lockdep_assert_held( l )        do {} while( 0 )
#define rcu_read_lock()                 do {} while( 0 )
#define rcu_read_unlock()               do {} while( 0 )
#define rcu_dereference( p )            ( p )

struct mutex { KEVENT event; };
static inline void mutex_init( struct mutex* m )                            { KeInitializeEvent( &m->event, SynchronizationEvent, TRUE ); }
static inline void mutex_lock( struct mutex* m )                            { KeWaitForSingleObject( &m->event, Executive, KernelMode, FALSE, NULL ); }
static inline void mutex_unlock( struct mutex* m )                          { KeSetEvent( &m->event, 0, FALSE ); }
#define mutex_destroy( m )              do {} while( 0 )

typedef struct { int unused; } wait_queue_head_t;
#define init_waitqueue_head( w )        do {} while( 0 )
#define wake_up( w )                    do {} while( 0 )
#define wait_event_timeout( w, cond, timeout ) \
    ( { \
        long left_ = ( long )( timeout ); \
        while( !( cond ) && left_ > 0 ) { msleep( 1 ); left_--; } \
        ( cond ) ? max( left_, 1L ) : 0L; \
    } )

struct completion { volatile int done; };
static inline void init_completion( struct completion* c )                  { c->done = 0; }
static inline void reinit_completion( struct completion* c )                { c->done = 0; }
static inline void complete( struct completion* c )                         { c->done = 1; }
static inline void complete_all( struct completion* c )                     { c->done = 2; }
unsigned long wait_for_completion_timeout( struct completion* c, unsigned long timeout );
#define wait_for_completion( c )        ( ( void )wait_for_completion_timeout( c, 60000 ) )

/* 작업과 타이머 */
struct work_struct
{
    struct list_head    entry;
    void ( *func )( struct work_struct* work );
    unsigned long       due;            /* 실행할 시각(jiffies) */
    bool                pending;
};
struct delayed_work { struct work_struct work; };
struct timer_list { struct work_struct work; void ( *function )( struct timer_list* timer ); };
struct workqueue_struct;
void jg_init_work( struct work_struct* work, void ( *func )( struct work_struct* ) );
bool jg_queue( struct work_struct* work, unsigned long delay, bool replace );
bool cancel_work_sync( struct work_struct* work );
void timer_setup( struct timer_list* timer, void ( *function )( struct timer_list* ), unsigned int flags );
#define INIT_WORK( w, f )                       jg_init_work( w, f )
#define INIT_DELAYED_WORK( w, f )               jg_init_work( &( w )->work, f )
#define queue_work( queue, w )                  jg_queue( w, 0, false )
#define cancel_delayed_work_sync( w )           cancel_work_sync( &( w )->work )
#define mod_timer( t, at )                      jg_queue( &( t )->work, ( at ) - jiffies, true )
#define timer_delete_sync( t )                  cancel_work_sync( &( t )->work )
#define from_timer( var, t, field )             container_of( t, typeof( *var ), field )
#define alloc_workqueue( ... )                  ( ( struct workqueue_struct* )1 )
#define destroy_workqueue( q )                  do {} while( 0 )
#define WQ_UNBOUND                              0
#define WQ_HIGHPRI                              0

/* ---------------------------------------------------------------------------
 * 펌웨어 파일
 * ------------------------------------------------------------------------- */
struct firmware { size_t size; const u8* data; };
int  request_firmware_nowait( void* module, bool uevent, const char* name, struct device* dev, gfp_t flags, void* context,
                              void ( *callback )( const struct firmware* firmware, void* context ) );
void release_firmware( const struct firmware* firmware );

/* ---------------------------------------------------------------------------
 * PCI, DMA, 인터럽트
 * ------------------------------------------------------------------------- */
#define PCI_VENDOR_ID_INTEL             0x8086
#define PCI_VENDOR_ID_REALTEK           0x10EC
#define PCI_ANY_ID                      ( ~0U )
#define PCI_EXP_LNKCTL                  0x10
#define PCI_EXP_LNKCTL_ASPM_L1          0x0002
#define PCI_EXP_LNKCTL_CLKREQ_EN        0x0100
#define PCI_EXP_DEVCTL2                 0x28
#define PCI_EXP_DEVCTL2_COMP_TMOUT_DIS  0x0010
#define PCI_D3hot                       3
#define PCI_IRQ_LEGACY                  1
#define PCI_IRQ_MSI                     2
#define IRQF_SHARED                     0
#define IRQ_NONE                        0
#define IRQ_HANDLED                     1
#define IRQ_WAKE_THREAD                 2

struct pci_device_id { u32 vendor, device, subvendor, subdevice; kernel_ulong_t driver_data; };
#define PCI_DEVICE( v, d )              .vendor = ( v ), .device = ( d ), .subvendor = PCI_ANY_ID, .subdevice = PCI_ANY_ID

struct pci_dev
{
    struct device       dev;            /* 맨 앞 */
    u16                 vendor, device;
    u8                  revision;
    int                 irq;
    /* JG OS */
    DEVICE_OBJECT*      lower;          /* 버스 드라이버의 장치. 설정 공간을 읽고 쓴다 */
    volatile u8*        registers;      /* BAR 2 */
    u32                 registerSize;
    struct pci_dev*     bridge;         /* 위쪽 브리지 (제조사 번호만 채운다) */
    u8                  pcieCap;        /* PCI Express 능력의 위치 */
};
struct dev_pm_ops { int ( *suspend )( struct device* ); int ( *resume )( struct device* ); };
#define SIMPLE_DEV_PM_OPS( name, s, r ) const struct dev_pm_ops name = { s, r }
struct device_driver { const struct dev_pm_ops* pm; };
struct pci_driver
{
    const char*                 name;
    const struct pci_device_id* id_table;
    int  ( *probe )( struct pci_dev* dev, const struct pci_device_id* id );
    void ( *remove )( struct pci_dev* dev );
    void ( *shutdown )( struct pci_dev* dev );
    struct device_driver        driver;
};
#define module_pci_driver( d )          struct pci_driver* const jg_pci_driver = &( d )

#define to_pci_dev( d )                 container_of( d, struct pci_dev, dev )
#define pci_get_drvdata( p )            ( ( p )->dev.driverData )
#define pci_set_drvdata( p, d )         ( ( p )->dev.driverData = ( d ) )
#define pci_enable_device( p )          0                       /* 버스 드라이버가 켰다 */
#define pci_disable_device( p )         do {} while( 0 )
#define pci_set_master( p )             do {} while( 0 )
#define pci_request_regions( p, n )     0
#define pci_release_regions( p )        do {} while( 0 )
#define pci_resource_len( p, bar )      ( ( p )->registerSize )
#define pci_iomap( p, bar, len )        ( ( void* )( p )->registers )
#define pci_iounmap( p, m )             do {} while( 0 )
#define pci_upstream_bridge( p )        ( ( p )->bridge )
#define pci_set_power_state( p, s )     do {} while( 0 )
#define pci_alloc_irq_vectors( p, a, b, f ) 1
#define pci_free_irq_vectors( p )       do {} while( 0 )
int pcie_capability_read_word( struct pci_dev* dev, int where, u16* value );
int pcie_capability_set_word( struct pci_dev* dev, int where, u16 bits );

#define readb( p )                      ( *( volatile u8* )( p ) )
#define readw( p )                      ( *( volatile u16* )( p ) )
#define readl( p )                      ( *( volatile u32* )( p ) )
#define writeb( v, p )                  ( *( volatile u8* )( p ) = ( u8 )( v ) )
#define writew( v, p )                  ( *( volatile u16* )( p ) = ( u16 )( v ) )
#define writel( v, p )                  ( *( volatile u32* )( p ) = ( u32 )( v ) )

#define DMA_TO_DEVICE                   1
#define DMA_FROM_DEVICE                 2
void* dma_alloc_coherent( struct device* dev, size_t size, dma_addr_t* dma, gfp_t flags );
void  dma_free_coherent( struct device* dev, size_t size, void* p, dma_addr_t dma );
#define dma_map_single( dev, p, size, dir )             ( ( dma_addr_t )MmGetPhysicalAddress( ( void* )( p ) ).QuadPart )
#define dma_unmap_single( dev, dma, size, dir )         do { ( void )( dma ); } while( 0 )
#define dma_mapping_error( dev, dma )                   ( ( dma ) + 0x10000 > 0xFFFFFFFFULL )
#define dma_sync_single_for_cpu( dev, dma, size, dir )  __asm__ volatile( "" : : : "memory" )
#define dma_sync_single_for_device( dev, dma, size, dir ) __asm__ volatile( "" : : : "memory" )

typedef irqreturn_t ( *irq_handler_t )( int irq, void* context );
int  devm_request_threaded_irq( struct device* dev, int irq, irq_handler_t handler, irq_handler_t thread, unsigned long flags,
                                const char* name, void* context );
void devm_free_irq( struct device* dev, int irq, void* context );
void synchronize_irq( int irq );

struct net_device { int unused; };
struct napi_struct { int ( *poll )( struct napi_struct* napi, int budget ); volatile bool scheduled, enabled; };
#define init_dummy_netdev( n )          do {} while( 0 )
void netif_napi_add( struct net_device* dev, struct napi_struct* napi, int ( *poll )( struct napi_struct*, int ) );
void netif_napi_del( struct napi_struct* napi );
void napi_enable( struct napi_struct* napi );
void napi_disable( struct napi_struct* napi );
void napi_schedule( struct napi_struct* napi );
#define napi_synchronize( n )           do {} while( 0 )        /* napi_disable()이 기다린다 */
#define napi_complete_done( n, done )   do {} while( 0 )

/* ---------------------------------------------------------------------------
 * 패킷 버퍼
 * ------------------------------------------------------------------------- */
struct sk_buff
{
    struct sk_buff *next, *prev;
    u8 *head, *data, *end;
    unsigned int    len;
    u16             queueMapping;
    __be16          protocol;
    u32             priority;
    u8              cb[ 88 ] __aligned( 8 );
};
struct sk_buff_head { struct sk_buff *next, *prev; u32 qlen; spinlock_t lock; };

struct sk_buff* alloc_skb( unsigned int size, gfp_t flags );
void kfree_skb( struct sk_buff* skb );
struct sk_buff* skb_copy( const struct sk_buff* skb, gfp_t flags );
#define dev_alloc_skb( size )           alloc_skb( size, 0 )
#define dev_kfree_skb                   kfree_skb
#define dev_kfree_skb_any               kfree_skb
#define dev_kfree_skb_irq               kfree_skb
#define consume_skb                     kfree_skb
static inline void skb_reserve( struct sk_buff* skb, int n )                { skb->data += n; }
static inline void* skb_put( struct sk_buff* skb, unsigned int n )          { u8* p = skb->data + skb->len; skb->len += n; return p; }
static inline void* skb_put_zero( struct sk_buff* skb, unsigned int n )     { void* p = skb_put( skb, n ); memset( p, 0, n ); return p; }
static inline void* skb_put_data( struct sk_buff* skb, const void* d, unsigned int n ) { void* p = skb_put( skb, n ); memcpy( p, d, n ); return p; }
static inline void* skb_push( struct sk_buff* skb, unsigned int n )         { skb->data -= n; skb->len += n; return skb->data; }
static inline void* skb_pull( struct sk_buff* skb, unsigned int n )         { skb->data += n; skb->len -= n; return skb->data; }
static inline u16 skb_get_queue_mapping( const struct sk_buff* skb )        { return skb->queueMapping; }
static inline void skb_queue_head_init( struct sk_buff_head* h )
{
    h->next = h->prev = ( struct sk_buff* )h;
    h->qlen = 0;
    spin_lock_init( &h->lock );
}
#define skb_queue_len( h )              ( ( h )->qlen )
#define skb_queue_empty( h )            ( ( h )->qlen == 0 )
#define skb_queue_walk_safe( h, skb, tmp ) \
    for( skb = ( h )->next, tmp = skb->next ; skb != ( struct sk_buff* )( h ) ; skb = tmp, tmp = skb->next )
void __skb_queue_tail( struct sk_buff_head* h, struct sk_buff* skb );
void __skb_unlink( struct sk_buff* skb, struct sk_buff_head* h );
void skb_queue_tail( struct sk_buff_head* h, struct sk_buff* skb );
void skb_unlink( struct sk_buff* skb, struct sk_buff_head* h );
struct sk_buff* skb_dequeue( struct sk_buff_head* h );
void skb_queue_purge( struct sk_buff_head* h );

/* ---------------------------------------------------------------------------
 * 이더넷 주소
 * ------------------------------------------------------------------------- */
#define ETH_ALEN    6
#define ETH_P_PAE   0x888E
static inline bool is_multicast_ether_addr( const u8* a )                   { return a[ 0 ] & 1; }
static inline bool is_broadcast_ether_addr( const u8* a )                   { return ( a[ 0 ] & a[ 1 ] & a[ 2 ] & a[ 3 ] & a[ 4 ] & a[ 5 ] ) == 0xFF; }
static inline bool is_zero_ether_addr( const u8* a )                        { return !( a[ 0 ] | a[ 1 ] | a[ 2 ] | a[ 3 ] | a[ 4 ] | a[ 5 ] ); }
static inline bool is_valid_ether_addr( const u8* a )                       { return !is_multicast_ether_addr( a ) && !is_zero_ether_addr( a ); }
static inline bool ether_addr_equal( const u8* a, const u8* b )             { return *( u32* )a == *( u32* )b && *( u16* )( a + 4 ) == *( u16* )( b + 4 ); }
static inline void ether_addr_copy( u8* d, const u8* s )                    { int i; for( i = 0 ; i < ETH_ALEN ; i++ ) d[ i ] = s[ i ]; }
static inline void eth_zero_addr( u8* a )                                   { int i; for( i = 0 ; i < ETH_ALEN ; i++ ) a[ i ] = 0; }
static inline void eth_broadcast_addr( u8* a )                              { int i; for( i = 0 ; i < ETH_ALEN ; i++ ) a[ i ] = 0xFF; }
void eth_random_addr( u8* a );

#include "jg80211.h"

#endif /* JGLINUX_H */
