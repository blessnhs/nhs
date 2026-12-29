/**
 *  파일 : AUDIO/driver_audio.c
 *
 *  전체 기능 : 드라이버 파일(.sys)로 동작하는 사운드 카드에 여러 프로그램의 소리를 섞어서 주기
 *    프로그램마다 고리(ring)가 하나씩 있다. 쓰는 쪽은 뮤텍스로 한 명씩 자기 고리의 앞쪽에 쓰고,
 *    카드의 드라이버는 필요할 때(인터럽트에서도) DriverAudio_Read()로 다음 조각을 가져간다. 섞기와 음량은 그때 한다
 *    위치는 처음부터 센 프레임 수(왼쪽과 오른쪽 표본 하나씩)이다
 *    HDA_IsAvailable(), HDA_PlayPCM(), HDA_Stop()이 이 카드를 먼저 쓰므로 소리를 내는 쪽은 바뀌지 않는다
 */
#include "driver_audio.h"
#include "hda.h"
#include "../DynamicMemory.h"
#include "../Synchronization.h"
#include "../Utility.h"

#define DA_SOURCES      8
#define DA_RING         131072U         // 프레임 수. 2의 거듭제곱
#define DA_RATE_MIN     8000U
#define DA_RATE_MAX     96000U

typedef struct
{
    const void*    owner;
    short*         ring;
    volatile QWORD start, write;        // [start, write)에 소리가 있다. write가 읽는 위치보다 뒤면 쉬는 고리다
} DA_SOURCE;

static DA_SOURCE      gs_daSource[ DA_SOURCES ];
static volatile BOOL  gs_daReady = FALSE;
static DWORD          gs_daRate;
static volatile QWORD gs_daAt;          // 카드가 가져간 위치
static char           gs_daName[ 64 ] = "";
static MUTEX_CREATE( gs_daMutex );      // 쓰는 쪽
static SPINLOCK       gs_daLock;        // 읽는 쪽과 시작, 끝

/**
 *  사운드 카드 붙이기
 *
 *  입력   : name (const char*) - 이름
 *           rate (DWORD) - 1초의 프레임 수
 *  반환   : void* - 번호, 이미 카드가 있거나 rate가 맞지 않으면 NULL
 *  콜스택 : 드라이버(.sys) → dk_JgAudioRegisterAdapter() → DriverAudio_Attach()
 */
void* DriverAudio_Attach( const char* name, DWORD rate )
{
    if( rate < DA_RATE_MIN || rate > DA_RATE_MAX ) return NULL;
    Lock( &gs_daMutex );
    BOOL ok = gs_daReady ? FALSE : TRUE;
    if( ok )
    {
        int n = 0;
        for( ; name[ n ] && n < ( int )sizeof( gs_daName ) - 1 ; n++ ) gs_daName[ n ] = name[ n ];
        gs_daName[ n ] = '\0';
        gs_daRate = rate;
        for( int i = 0 ; i < DA_SOURCES ; i++ ) gs_daSource[ i ].start = gs_daSource[ i ].write = 0;
        gs_daAt = 0;
        gs_daReady = TRUE;
    }
    Unlock( &gs_daMutex );
    return ok ? ( void* )gs_daSource : NULL;
}

void DriverAudio_Detach( void* audio )
{
    if( audio != ( void* )gs_daSource ) return;
    Lock( &gs_daMutex );
    LockForSpinLock( &gs_daLock );
    gs_daReady = FALSE;
    UnlockForSpinLock( &gs_daLock );
    Unlock( &gs_daMutex );
}

BOOL DriverAudio_IsAvailable( void ) { return gs_daReady; }
const char* DriverAudio_GetName( void ) { return gs_daName; }
DWORD DriverAudio_GetFrames( void ) { return ( DWORD )gs_daAt; }

/**
 *  카드가 낼 다음 소리 주기
 *
 *  입력   : audio (void*) - 번호
 *           frames (DWORD) - 프레임 수
 *  출력   : out (short*) - 섞고 음량을 맞춘 16비트 스테레오. 소리가 없으면 0
 *  반환   : DWORD - 소리가 있던 마지막 프레임까지의 수 (0이면 조용하다)
 *  콜스택 : 카드의 인터럽트 → 드라이버(.sys) → dk_JgAudioRead() → DriverAudio_Read()
 */
DWORD DriverAudio_Read( void* audio, short* out, DWORD frames )
{
    const DA_SOURCE* in[ DA_SOURCES ];
    DWORD last = 0;
    int n = 0;
    if( audio != ( void* )gs_daSource || !out ) return 0;
    int gain = HDA_GetGain256();
    LockForSpinLock( &gs_daLock );
    if( !gs_daReady ) frames = 0;
    QWORD at = gs_daAt;
    for( int i = 0 ; i < DA_SOURCES ; i++ )
        if( gs_daSource[ i ].write > at && gs_daSource[ i ].start < at + frames ) in[ n++ ] = &gs_daSource[ i ];
    for( DWORD f = 0 ; f < frames ; f++, at++ )
    {
        int l = 0, r = 0;
        // [비트] 고리 안의 자리만 남긴다
        DWORD k = ( DWORD )at & ( DA_RING - 1U );
        for( int i = 0 ; i < n ; i++ )
            if( at >= in[ i ]->start && at < in[ i ]->write )
            {
                l += in[ i ]->ring[ k * 2 ];
                r += in[ i ]->ring[ k * 2 + 1 ];
                last = f + 1;
            }
        // [비트] 음량(0~256)을 곱하고 8비트를 내린다
        l = ( l * gain ) >> 8;
        r = ( r * gain ) >> 8;
        out[ f * 2 ] = ( short )( l > 32767 ? 32767 : l < -32768 ? -32768 : l );
        out[ f * 2 + 1 ] = ( short )( r > 32767 ? 32767 : r < -32768 ? -32768 : r );
    }
    gs_daAt = at;
    UnlockForSpinLock( &gs_daLock );
    return last;
}

/**
 *  소리 이어 쓰기 (HDA_PlayPCM과 같은 약속)
 *
 *  기능   : 카드의 빠르기로 바꾸어 이 프로그램의 고리에 이어 쓴다. 너무 앞서 가면 버린다
 *  입력   : owner (const void*) - 누구의 소리인가
 *           pcm, bytes, rate, channels, bits - 소리와 그 모양 (8비트 또는 16비트)
 *  반환   : BOOL - 받았으면 TRUE
 *  콜스택 : Win32 앱 → w32_waveOutWrite() → HDA_PlayPCM() → DriverAudio_Play()
 */
BOOL DriverAudio_Play( const void* owner, const void* pcm, DWORD bytes, DWORD rate, WORD channels, WORD bits )
{
    if( !pcm || !bytes ) return FALSE;
    if( !rate ) rate = 48000;
    if( !channels ) channels = 2;
    if( bits != 8 ) bits = 16;
    DWORD inFrames = bytes / ( ( DWORD )channels * ( bits / 8 ) );
    if( !inFrames ) return FALSE;

    Lock( &gs_daMutex );
    if( !gs_daReady ) { Unlock( &gs_daMutex ); return FALSE; }
    DWORD outFrames = ( DWORD )( ( ( QWORD )inFrames * gs_daRate + rate / 2 ) / rate );
    if( outFrames > gs_daRate / 2 ) outFrames = gs_daRate / 2;
    QWORD at = gs_daAt;
    DA_SOURCE *src = NULL, *spare = NULL;
    for( int i = 0 ; i < DA_SOURCES && !src ; i++ )
    {
        DA_SOURCE* s = &gs_daSource[ i ];
        if( s->write > at && s->owner == owner ) src = s;
        else if( s->write <= at && ( !spare || ( !spare->ring && s->ring ) ) ) spare = s;
    }
    if( !src && spare )
    {
        if( !spare->ring ) spare->ring = ( short* )AllocateMemory( DA_RING * 4 );
        if( spare->ring )
        {
            // 읽는 위치보다 80ms 앞에서 시작한다. start를 먼저 옮겨야 전에 쓴 소리가 나지 않는다
            src = spare;
            src->owner = owner;
            src->start = at + gs_daRate * 2 / 25;
            __atomic_store_n( &src->write, src->start, __ATOMIC_RELEASE );
        }
    }
    // 고리가 없거나(프로그램이 너무 많다) 1초 넘게 앞서면 이 조각은 버린다
    if( src && outFrames && src->write - at + outFrames <= gs_daRate * 6 / 5 )
    {
        // [비트] 원래 소리에서 움직일 거리 (소수 부분이 16비트)
        QWORD step = ( ( QWORD )rate << 16 ) / gs_daRate, phase = 0, to = src->write;
        for( DWORD f = 0 ; f < outFrames ; f++, phase += step, to++ )
        {
            // [비트] 위쪽 = 표본 번호, 아래 16비트 = 두 표본 사이의 위치
            DWORD i0 = ( DWORD )( phase >> 16 ), part = ( DWORD )( phase & 0xFFFFU );
            if( i0 >= inFrames ) i0 = inFrames - 1;
            DWORD i1 = i0 + 1 < inFrames ? i0 + 1 : i0;
            // [비트] 고리 안의 자리
            short* o = src->ring + ( ( DWORD )to & ( DA_RING - 1U ) ) * 2;
            for( int c = 0 ; c < 2 ; c++ )
            {
                DWORD k = ( channels >= 2 ) ? ( DWORD )c : 0;
                int a, b;
                if( bits == 8 )
                {
                    // [비트] 8비트(0~255)를 16비트로 넓힌다
                    a = ( ( int )( ( const BYTE* )pcm )[ i0 * channels + k ] - 128 ) << 8;
                    b = ( ( int )( ( const BYTE* )pcm )[ i1 * channels + k ] - 128 ) << 8;
                }
                else
                {
                    a = ( ( const short* )pcm )[ i0 * channels + k ];
                    b = ( ( const short* )pcm )[ i1 * channels + k ];
                }
                // [비트] 두 표본 사이를 위치에 따라 이어 계산한다
                o[ c ] = ( short )( a + ( int )( ( ( long )( b - a ) * ( long )part ) >> 16 ) );
            }
        }
        __atomic_store_n( &src->write, to, __ATOMIC_RELEASE );
    }
    Unlock( &gs_daMutex );
    return TRUE;
}

void DriverAudio_Stop( const void* owner )
{
    Lock( &gs_daMutex );
    LockForSpinLock( &gs_daLock );
    for( int i = 0 ; i < DA_SOURCES ; i++ )
        if( gs_daSource[ i ].owner == owner && gs_daSource[ i ].write > gs_daAt ) gs_daSource[ i ].write = gs_daAt;
    UnlockForSpinLock( &gs_daLock );
    Unlock( &gs_daMutex );
}
