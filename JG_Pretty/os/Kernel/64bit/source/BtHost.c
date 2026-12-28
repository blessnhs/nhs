/**
 *  파일 : BtHost.c
 *
 *  전체 기능 : 블루투스의 본체: 어댑터에 명령을 보내고 이벤트를 처리해 키보드와 마우스를 찾고, 등록하고, 연결한다
 *    기다리는 곳이 없다. 받은 묶음(BtHost_Event, BtHost_Data)과 1ms마다의 BtHost_Tick()이 상태를 조금씩 앞으로 옮긴다
 *    옛 방식(클래식: L2CAP, SDP, HID)과 새 방식(저전력 LE: ATT/GATT, SMP)을 모두 다룬다
 *    블루투스의 값은 낮은 바이트가 먼저지만 암호 함수는 높은 바이트가 먼저라서, 암호 함수에 넣을 때는 순서를 뒤집는다
 *
 *  이 파일을 쓰는 곳 : Bluetooth.c
 */
// BtHost.c - see BtHost.h
//
// Everything is driven by packets and by BtHost_Tick; nothing waits. Values of Bluetooth are little endian. The
// security functions of the specification work on big endian numbers, so their inputs are turned around.

#include "BtHost.h"
#include "Utility.h"
#include "BtHid.h"
#include "FS/smb_crypto.h"

BTSTATUS g_stBt;

#define LINKS       ( BT_DEVICES + 2 )
#define RXSIZE      2048
#define OUTQ        32
#define CMDQ        24
#define EARLY       12

enum { CH_CTRL, CH_INTR, CH_SDP, CHANNELS };
enum { CH_FREE, CH_ASKED, CH_WAIT, CH_CONFIG, CH_OPEN };        // WAIT: the device asked, but is not secure yet

typedef struct { BYTE bState, bInDone, bOutDone, bAskID; WORD wRemote; } CHANNEL;

typedef struct
{
    BYTE bUsed, bLE, bAddrType, bMaster, bSecure, bAuthAsked, bReadyNoted, bPairing;
    WORD wHandle;
    BYTE vbAddr[ 6 ];                       // as on the air
    int  iDevice;                           // paired device, -1 = none yet
    QWORD qwSince, qwCheck;
    CHANNEL vstCh[ CHANNELS ];
    int  iRx, iRxWant;
    BYTE vbRx[ RXSIZE ];
    BYTE bSigID, bKeyWait;
} LINK;

typedef struct { WORD wLen; BYTE vb[ 258 ]; } COMMAND;
typedef struct { WORD wLen, wHandle; BYTE bLE; BYTE vb[ 260 ]; } OUTPACKET;

static const BTOPS* gs_op;
static QWORD gs_now;
static LINK gs_link[ LINKS ];
static HIDMAP gs_map[ BT_DEVICES ];
static COMMAND gs_cmd[ CMDQ ];
static int gs_cmdHead, gs_cmdCount, gs_cmdCredit, gs_cmdFails;
static QWORD gs_cmdSince;
static OUTPACKET gs_out[ OUTQ ];
static int gs_outHead, gs_outCount;
static int gs_mtu, gs_free, gs_mtuLE, gs_freeLE;                // sizes and free buffers of the adapter
static BOOL gs_shareLE;                                         // Low Energy uses the classic buffers
static BOOL gs_ssp, gs_ecc, gs_started;
static BYTE gs_lamps;

// Data and events come over different pipes of the USB. The first data of a connection may arrive before the event
// that tells about the connection or its encryption, so they wait a moment.
static struct { QWORD at; WORD len; BYTE vb[ 700 ]; } gs_early[ EARLY ];
static int gs_earlyCount;

// The connection that is being built. An adapter does one at a time.
static struct { BOOL on, le, canceled; int device; BYTE addr[ 6 ], type; QWORD since; } gs_call;
static struct { BOOL inquiry, le, want; QWORD since; int naming; } gs_scan;
static struct { BOOL on; BTFOUND who; QWORD since; int retry; } gs_pair;
static BYTE gs_leScan;                                          // 0 off, 1 passive (paired devices), 2 active
static BYTE gs_tried[ BT_DEVICES ];
static QWORD gs_leRetry;
static QWORD gs_forgot[ BT_DEVICES ];                         // when the device refused our key

static struct
{
    int link, step;                     // step 0 = nothing
    BYTE preq[ 7 ], pres[ 7 ], tk[ 16 ], na[ 16 ], nb[ 16 ], cb[ 16 ];      // big endian
    BYTE pka[ 64 ], pkb[ 64 ], dh[ 32 ], mac[ 16 ], ltk[ 16 ];
    BOOL sc, havePka, havePkb, haveDh, passkey, haveEa;
    BYTE ea[ 16 ];
    DWORD code;
    int round, keys;
} gs_smp;

static struct
{
    int link, step;                     // step 0 = nothing
    QWORD since;
    int services, service; WORD from[ 2 ], to[ 2 ], batFrom, batTo;
    int chars, at; struct { WORD handle, value, uuid; BYTE service; } c[ 48 ];
    WORD next, ref, notify; int input;
} gs_gatt;
static int gs_sdpLen; static BYTE gs_sdp[ 4096 ], gs_sdpMore[ 17 ];
static WORD gs_sdpID;

enum { SMP_IDLE, SMP_RESPONSE, SMP_CONFIRM, SMP_RANDOM, SMP_KEYS, SMP_ENCRYPT, SMP_DIST, SMP_CHECK };
enum { GATT_IDLE, GATT_MTU, GATT_HID, GATT_BATTERY, GATT_CHARS, GATT_BATCHARS, GATT_MAP, GATT_DESC, GATT_REF, GATT_ENABLE, GATT_BATENABLE, GATT_BATREAD };

/**
 *  16비트 값 읽기 (낮은 바이트가 먼저)
 *
 *  입력   : p (const BYTE*) - 데이터
 *  반환   : WORD - 값
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event() → Rd16()
 *  호출하는 곳 : Signaling(), Smp(), Attribute(), AdvertisingData(), StartAnswer(), LowEvent(), BtHost_Event(), Fragment(), BtHost_Data()
 */
// [비트] 둘째 바이트를 8비트 위로 올려 합친다
static WORD Rd16( const BYTE* p ) { return ( WORD )( p[ 0 ] | p[ 1 ] << 8 ); }
/**
 *  16비트 값 쓰기 (낮은 바이트가 먼저)
 *
 *  입력   : v (DWORD) - 값
 *  출력   : p (BYTE*) - 쓸 위치
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event() → Wr16()
 *  호출하는 곳 : Command(), Send(), Hangup(), Signal(), OpenChannel(), SendConfig(), AnswerOpen(), SdpDone() 외 11곳
 */
// [비트] 아래 8비트와 위 8비트를 나누어 넣는다
static void Wr16( BYTE* p, DWORD v ) { p[ 0 ] = ( BYTE ) v; p[ 1 ] = ( BYTE )( v >> 8 ); }
/**
 *  두 데이터가 같은가 (걸리는 시간으로 내용을 짐작하지 못하게 끝까지 비교)
 *
 *  입력   : a (const BYTE*) - 첫째 데이터
 *           b (const BYTE*) - 둘째 데이터
 *           n (int) - 바이트 수
 *  반환   : BOOL - 같으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event() → Same()
 *  호출하는 곳 : FindLinkAddr(), IsOurs(), FindDevice(), ScKeys(), Smp(), KeysDone(), Connected(), Found() 외 3곳
 */
// [비트] 다른 비트가 하나라도 있으면 d가 0이 아니게 된다
static BOOL Same( const BYTE* a, const BYTE* b, int n ) { int d = 0; while( n-- ) d |= a[ n ] ^ b[ n ]; return d == 0; }
/**
 *  바이트 순서를 뒤집어 복사
 *
 *  입력   : from (const BYTE*) - 원본
 *           n (int) - 바이트 수
 *  출력   : to (BYTE*) - 복사할 곳
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event() → LowEvent() → Turn()
 *  호출하는 곳 : SmpSend(), Encrypt(), SmpStart(), OurAddress(), TheirAddress(), ScKeys(), Smp(), LowEvent()
 */
static void Turn( BYTE* to, const BYTE* from, int n ) { for( int i = 0 ; i < n ; i++ ) to[ i ] = from[ n - 1 - i ]; }
/**
 *  글 복사 (넘치면 자른다)
 *
 *  입력   : from (const char*) - 원본
 *           cap (int) - to의 크기
 *  출력   : to (char*) - 복사할 곳
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Stop() → PairEnd() → Copy()
 *  호출하는 곳 : PairEnd(), NewDevice(), BtHost_Pair(), StartAnswer()
 */
static void Copy( char* to, const char* from, int cap ) { int i = 0; for( ; i < cap - 1 && from[ i ] ; i++ ) to[ i ] = from[ i ]; to[ i ] = '\0'; }

/**
 *  로그 남기기
 *
 *  입력   : t (const char*) - 글
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event() → Log()
 *  호출하는 곳 : LogHex(), Send(), PairEnd(), SdpDone(), Fail(), StartAnswer(), BtHost_Event()
 */
static void Log( const char* t ) { gs_op->Log( t ); }

/**
 *  글과 16진수 값을 로그에 남기기
 *
 *  입력   : t (const char*) - 글
 *           v (DWORD) - 값
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event() → LogHex()
 *  호출하는 곳 : Command(), CommandAnswer(), BtHost_Event()
 *  호출하는 함수 : Log()
 */
static void LogHex( const char* t, DWORD v )
{
    char s[ 100 ];
    int n = 0;
    while( *t && n < 86 ) s[ n++ ] = *t++;
    // [비트] 위쪽부터 4비트씩 꺼내 16진수 글자로 바꾼다
    for( int i = 28 ; i >= 0 ; i -= 4 ) if( i < 8 || v >> i ) s[ n++ ] = "0123456789abcdef"[ v >> i & 15 ];
    s[ n ] = '\0';
    Log( s );
}

// ---------------------------------------------------------------------------------------------- commands and data

/**
 *  어댑터가 받을 수 있으면 줄 선 명령을 하나 보내기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event() → PumpCommands()
 *  호출하는 곳 : Command(), BtHost_Event(), BtHost_Tick()
 *  호출하는 함수 : Command()
 */
static void PumpCommands( void )
{
    while( gs_cmdCredit > 0 && gs_cmdCount > 0 )
    {
        COMMAND* c = &gs_cmd[ gs_cmdHead ];
        gs_cmdHead = ( gs_cmdHead + 1 ) % CMDQ;
        gs_cmdCount--;
        gs_cmdCredit = 0;               // the answer tells how many more it takes
        gs_cmdSince = gs_now;
        gs_op->Command( c->vb, c->wLen );
    }
}

/**
 *  명령을 줄 세우기
 *
 *  입력   : op (WORD) - 명령 번호
 *           p (const void*) - 명령의 내용
 *           n (int) - 내용의 바이트 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event() → Command()
 *  호출하는 곳 : PumpCommands(), Hangup(), Authenticate(), Signaling(), Encrypt(), ScKeys(), Smp(), StopLowScan() 외 15곳
 *  호출하는 함수 : LogHex(), Wr16(), memcpy(), PumpCommands()
 */
static void Command( WORD op, const void* p, int n )
{
    if( gs_cmdCount >= CMDQ || n > 255 ) { LogHex( "command queue full: ", op ); return; }
    COMMAND* c = &gs_cmd[ ( gs_cmdHead + gs_cmdCount++ ) % CMDQ ];
    Wr16( c->vb, op );
    c->vb[ 2 ] = ( BYTE ) n;
    if( n ) memcpy( c->vb + 3, p, n );
    c->wLen = ( WORD )( n + 3 );
    PumpCommands();
}

/**
 *  어댑터에 빈 버퍼가 있는 만큼 줄 선 데이터 보내기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event() → PumpData()
 *  호출하는 곳 : Send(), BtHost_Event()
 */
static void PumpData( void )
{
    int tries = gs_outCount;
    while( tries-- > 0 )
    {
        OUTPACKET* o = &gs_out[ gs_outHead ];
        int* room = o->bLE && !gs_shareLE ? &gs_freeLE : &gs_free;
        if( *room <= 0 ) return;
        ( *room )--;
        gs_outHead = ( gs_outHead + 1 ) % OUTQ;
        gs_outCount--;
        gs_op->Data( o->vb, o->wLen );
    }
}

/**
 *  L2CAP 묶음 보내기. 어댑터가 받는 크기로 나누어 줄 세운다
 *
 *  기능   : A packet of L2CAP, cut to the size that the adapter takes
 *  입력   : l (LINK*) - 연결
 *           cid (WORD) - 채널의 번호
 *           p (const BYTE*) - 데이터
 *           n (int) - 바이트 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_SetLamps() → Send()
 *  호출하는 곳 : Signal(), AskSdp(), ChannelOpen(), SmpSend(), SmpFail(), SmpStart(), Att(), GattFindService() 외 4곳
 *  호출하는 함수 : Wr16(), memcpy(), Log(), PumpData()
 */
static void Send( LINK* l, WORD cid, const BYTE* p, int n )
{
    static BYTE b[ 700 ];
    int mtu = l->bLE && gs_mtuLE ? gs_mtuLE : gs_mtu, at = 0;
    if( n > ( int ) sizeof( b ) - 4 ) return;
    if( mtu > 255 ) mtu = 255;
    if( mtu < 20 ) return;
    Wr16( b, n ); Wr16( b + 2, cid );
    memcpy( b + 4, p, n );
    n += 4;
    if( gs_outCount + ( n + mtu - 1 ) / mtu > OUTQ ) { Log( "data queue full" ); return; }
    while( at < n )
    {
        OUTPACKET* o = &gs_out[ ( gs_outHead + gs_outCount++ ) % OUTQ ];
        int k = n - at < mtu ? n - at : mtu;
        // [비트] 비트 13~12 = 01이면 앞 조각에 이어지는 조각
        Wr16( o->vb, l->wHandle | ( at ? 0x1000 : 0 ) );
        Wr16( o->vb + 2, k );
        memcpy( o->vb + 4, b + at, k );
        o->wLen = ( WORD )( k + 4 ); o->wHandle = l->wHandle; o->bLE = l->bLE;
        at += k;
    }
    PumpData();
}

/**
 *  연결 번호로 연결 찾기
 *
 *  입력   : handle (WORD) - 연결 번호
 *  반환   : LINK* - 연결, 없으면 NULL
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event() → FindLink()
 *  호출하는 곳 : BtHost_Event(), Fragment(), BtHost_Data()
 */
static LINK* FindLink( WORD handle )
{
    for( int i = 0 ; i < LINKS ; i++ ) if( gs_link[ i ].bUsed && gs_link[ i ].wHandle == handle ) return &gs_link[ i ];
    return NULL;
}
/**
 *  주소로 클래식 연결 찾기
 *
 *  입력   : a (const BYTE*) - 장치의 주소
 *  반환   : LINK* - 연결, 없으면 NULL
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event() → FindLinkAddr()
 *  호출하는 곳 : BtHost_Event()
 *  호출하는 함수 : Same()
 */
static LINK* FindLinkAddr( const BYTE* a )
{
    for( int i = 0 ; i < LINKS ; i++ ) if( gs_link[ i ].bUsed && gs_link[ i ].bLE == 0 && Same( gs_link[ i ].vbAddr, a, 6 ) ) return &gs_link[ i ];
    return NULL;
}
/**
 *  지금 꽂힌 어댑터에 등록한 장치인가 (어댑터마다 키가 다르다)
 *
 *  입력   : d (int) - 등록한 장치 번호
 *  반환   : BOOL - 맞으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Tick() → IsOurs()
 *  호출하는 곳 : FindDevice(), NewDevice(), KeysDone(), Connected(), Advertising(), BtHost_Connect(), PageScan(), StartAnswer(), BtHost_Tick()
 *  호출하는 함수 : Same()
 */
static BOOL IsOurs( int d ) { return g_stBt.vstDevice[ d ].bUsed && Same( g_stBt.vstDevice[ d ].vbLocal, g_stBt.vbLocal, 6 ); }
/**
 *  주소로 등록한 장치 찾기
 *
 *  입력   : a (const BYTE*) - 장치의 주소
 *           le (BOOL) - 저전력(LE) 장치인가
 *  반환   : int - 장치 번호, 없으면 -1
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event() → FindDevice()
 *  호출하는 곳 : NewDevice(), Connected(), BtHost_Pair(), BtHost_Event()
 *  호출하는 함수 : IsOurs(), Same()
 */
static int FindDevice( const BYTE* a, BOOL le )
{
    for( int i = 0 ; i < BT_DEVICES ; i++ ) if( IsOurs( i ) && g_stBt.vstDevice[ i ].bLE == le && Same( g_stBt.vstDevice[ i ].vbAddr, a, 6 ) ) return i;
    return -1;
}
/**
 *  등록한 장치의 연결 찾기
 *
 *  입력   : d (int) - 등록한 장치 번호
 *  반환   : LINK* - 연결, 없으면 NULL
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Tick() → DeviceLink()
 *  호출하는 곳 : NewDevice(), KeysDone(), Advertising(), BtHost_Pair(), BtHost_Connect(), BtHost_Remove(), BtHost_Tick()
 */
static LINK* DeviceLink( int d )
{
    for( int i = 0 ; i < LINKS ; i++ ) if( gs_link[ i ].bUsed && gs_link[ i ].iDevice == d ) return &gs_link[ i ];
    return NULL;
}
/**
 *  연결 끊기
 *
 *  입력   : l (LINK*) - 연결
 *           why (BYTE) - 끊거나 실패한 까닭의 번호
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → DoRequests() → BtHost_Pair() → Hangup()
 *  호출하는 곳 : PairFail(), NewDevice(), Signaling(), KeysDone(), Connected(), BtHost_Pair(), BtHost_Remove()
 *  호출하는 함수 : Wr16(), Command()
 */
static void Hangup( LINK* l, BYTE why ) { BYTE p[ 3 ]; Wr16( p, l->wHandle ); p[ 2 ] = why; Command( 0x0406, p, 3 ); }

/**
 *  저장해 둔 보고 설명으로 입력 해석 표 만들기
 *
 *  입력   : d (int) - 등록한 장치 번호
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) Bluetooth_Task() → BtHost_Event() → CommandAnswer() → StartAnswer() → UseMaps()
 *  호출하는 곳 : SdpDone(), GattSaveDone(), StartAnswer()
 *  호출하는 함수 : memset(), Hid_Parse()
 */
static void UseMaps( int d )
{
    BTDEVICE* v = &g_stBt.vstDevice[ d ];
    memset( &gs_map[ d ], 0, sizeof( HIDMAP ) );
    if( v->vwMapLength[ 0 ] > 1024 || v->vwMapLength[ 1 ] > 1024 - v->vwMapLength[ 0 ] ) { v->vwMapLength[ 0 ] = v->vwMapLength[ 1 ] = 0; v->bReady = 0; }
    Hid_Parse( &gs_map[ d ], v->vbMap, v->vwMapLength[ 0 ], 0 );
    Hid_Parse( &gs_map[ d ], v->vbMap + v->vwMapLength[ 0 ], v->vwMapLength[ 1 ], 1 );
}

// ---------------------------------------------------------------------------------------------- pairing, seen by the user

/**
 *  등록 끝내기
 *
 *  입력   : error (const char*) - 오류 글. NULL이면 성공
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Stop() → PairEnd()
 *  호출하는 곳 : PairFail(), LinkReady(), LinkLost(), CallFailed(), BtHost_CancelPair(), BtHost_Stop()
 *  호출하는 함수 : Copy(), Log()
 */
static void PairEnd( const char* error )
{
    if( gs_pair.on == FALSE ) return;
    gs_pair.on = FALSE;
    g_stBt.vcPasskey[ 0 ] = '\0';
    g_stBt.iPairState = error ? BT_PAIR_FAILED : BT_PAIR_DONE;
    Copy( g_stBt.vcError, error ? error : "", sizeof( g_stBt.vcError ) );
    gs_smp.step = SMP_IDLE;
    if( error ) Log( error );
}

/**
 *  실패 번호를 쉬운 글로 바꾸기
 *
 *  입력   : code (BYTE) - 종류
 *  반환   : const char* - 글
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Stop() → LinkLost() → Reason()
 *  호출하는 곳 : LinkLost(), CallFailed(), SecurityFailed()
 */
static const char* Reason( BYTE code )
{
    switch( code )
    {
    case 0x02: case 0x04: case 0x3E: return "기기가 대답하지 않습니다. 기기를 연결 모드로 두고 다시 하세요.";
    case 0x05: case 0x06: case 0x18: case 0x25: return "기기가 등록을 거절했습니다. 암호를 맞게 쳤는지 확인하세요.";
    case 0x08: case 0x22: return "기기와 연결이 끊어졌습니다.";
    case 0x09: case 0x0D: return "기기를 더 연결할 수 없습니다.";
    }
    return "연결하지 못했습니다.";
}

/**
 *  등록 실패: 반쯤 만든 장치를 지우고 연결 끊기
 *
 *  입력   : l (LINK*) - 연결
 *           error (const char*) - 화면에 보일 오류 글
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event() → PairFail()
 *  호출하는 곳 : Signaling(), SmpFail(), GattFail(), BtHost_CancelPair(), SecurityFailed(), BtHost_Event(), BtHost_Tick()
 *  호출하는 함수 : PairEnd(), Hangup()
 */
static void PairFail( LINK* l, const char* error )
{
    if( gs_pair.on && l->bPairing ) PairEnd( error );
    if( l->bPairing && l->iDevice >= 0 && g_stBt.vstDevice[ l->iDevice ].bReady == 0 )
    {
        g_stBt.vstDevice[ l->iDevice ].bUsed = 0;       // half known devices are of no use
        l->iDevice = -1;
        l->bKeyWait = 0;
        gs_op->Save();
    }
    Hangup( l, 0x13 );
}

/**
 *  등록할 장치의 자리 만들기 (같은 장치가 있으면 그 자리를 쓴다)
 *
 *  입력   : addr (const BYTE*) - 장치의 주소 (6바이트)
 *           le (BOOL) - 저전력(LE) 장치인가
 *           type (BYTE) - 주소의 종류 (0 = 고정, 1 = 임의)
 *  반환   : int - 장치 번호, 자리가 없으면 -1
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event() → NewDevice()
 *  호출하는 곳 : LowSecure(), BtHost_Event()
 *  호출하는 함수 : FindDevice(), IsOurs(), DeviceLink(), Hangup(), memset(), memcpy(), Copy()
 */
static int NewDevice( const BYTE* addr, BOOL le, BYTE type )
{
    int d = FindDevice( addr, le );
    for( int i = 0 ; i < BT_DEVICES && d < 0 ; i++ ) if( g_stBt.vstDevice[ i ].bUsed == 0 ) d = i;
    for( int i = 0 ; i < BT_DEVICES && d < 0 ; i++ ) if( IsOurs( i ) == FALSE ) d = i;
    if( d < 0 ) return -1;
    BTDEVICE* v = &g_stBt.vstDevice[ d ];
    LINK* old = DeviceLink( d );
    if( old ) { old->iDevice = -1; old->bKeyWait = 0; Hangup( old, 0x13 ); }
    memset( v, 0, sizeof( *v ) );
    v->bUsed = 1; v->bLE = ( BYTE ) le; v->bAddrType = type; v->bKind = gs_pair.who.bKind;
    memcpy( v->vbAddr, addr, 6 );
    memcpy( v->vbLocal, g_stBt.vbLocal, 6 );
    Copy( v->vcName, gs_pair.who.vcName[ 0 ] ? gs_pair.who.vcName : "이름 없는 기기", sizeof( v->vcName ) );
    g_stBt.vcBattery[ d ] = -1;
    gs_forgot[ d ] = 0;
    return d;
}

/**
 *  입력을 받을 수 있게 되었다: 상태를 바꾸고 알림을 보이고 불을 맞춘다
 *
 *  기능   : Keys and movements work from now on
 *  입력   : l (LINK*) - 연결
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → Fragment() → Packet() → Attribute() → GattNextInput() → LinkReady()
 *  호출하는 곳 : ChannelOpen(), GattNextInput()
 *  호출하는 함수 : PairEnd(), BtHost_SetLamps()
 */
static void LinkReady( LINK* l )
{
    if( l->bReadyNoted || l->iDevice < 0 ) return;
    BTDEVICE* d = &g_stBt.vstDevice[ l->iDevice ];
    l->bReadyNoted = 1;
    gs_forgot[ l->iDevice ] = 0;
    g_stBt.vbConnected[ l->iDevice ] = 1;
    if( gs_pair.on && l->bPairing ) PairEnd( NULL );
    l->bPairing = 0;
    BtHost_SetLamps( gs_lamps );
    gs_op->Note( BT_NOTE_CONNECTED, d );
}

/**
 *  받은 입력 보고를 풀어 키보드, 마우스, 음량 키로 넘기기
 *
 *  입력   : l (LINK*) - 연결
 *           service (BYTE) - 서비스 번호
 *           id (BYTE) - 보고 번호
 *           p (const BYTE*) - 데이터
 *           n (int) - 바이트 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) Bluetooth_Task() → BtHost_Data() → Fragment() → Packet() → Report()
 *  호출하는 곳 : Attribute(), Packet()
 *  호출하는 함수 : Hid_Decode()
 */
static void Report( LINK* l, BYTE service, BYTE id, const BYTE* p, int n )
{
    HIDINPUT in;
    if( l->iDevice < 0 || l->bSecure == 0 ) return;
    Hid_Decode( &gs_map[ l->iDevice ], service, id, p, n, &in );
    if( in.bKeyboard ) gs_op->Keyboard( in.vbKeyboard );
    if( in.bMouse ) gs_op->Mouse( in.iX, in.iY, in.bButtons, in.iWheel );
    for( int i = 0 ; i < 4 ; i++ ) if( in.vwMedia[ i ] ) gs_op->Media( in.vwMedia[ i ] );
}

/**
 *  배터리 양을 기억하고, 10% 아래로 떨어지면 알리기
 *
 *  입력   : l (LINK*) - 연결
 *           percent (int) - 배터리 양 (%)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → BtHost_Data() → Fragment() → Packet() → Attribute() → Battery()
 *  호출하는 곳 : Attribute()
 */
static void Battery( LINK* l, int percent )
{
    if( l->iDevice < 0 || percent > 100 ) return;
    int old = g_stBt.vcBattery[ l->iDevice ];
    g_stBt.vcBattery[ l->iDevice ] = ( signed char ) percent;
    if( percent <= 10 && ( old < 0 || old > 10 ) ) gs_op->Note( BT_NOTE_BATTERY, &g_stBt.vstDevice[ l->iDevice ] );
}

// ---------------------------------------------------------------------------------------------- classic: L2CAP, SDP, HID

/**
 *  L2CAP의 신호(채널 열기, 설정 등) 보내기
 *
 *  입력   : l (LINK*) - 연결
 *           code (BYTE) - 종류
 *           id (BYTE) - 요청 번호
 *           p (const BYTE*) - 데이터
 *           n (int) - 바이트 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) Bluetooth_Task() → BtHost_Event() → ClassicSecure() → AnswerOpen() → Signal()
 *  호출하는 곳 : OpenChannel(), SendConfig(), AnswerOpen(), SdpDone(), Signaling()
 *  호출하는 함수 : Wr16(), memcpy(), Send()
 */
static void Signal( LINK* l, BYTE code, BYTE id, const BYTE* p, int n )
{
    BYTE b[ 64 ];
    b[ 0 ] = code; b[ 1 ] = id; Wr16( b + 2, n );
    memcpy( b + 4, p, n );
    Send( l, l->bLE ? 5 : 1, b, n + 4 );
}
/**
 *  다음 신호 번호 (0은 쓰지 않는다)
 *
 *  입력   : l (LINK*) - 연결
 *  반환   : BYTE - 번호
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) Bluetooth_Task() → BtHost_Event() → ClassicSecure() → OpenChannel() → NextID()
 *  호출하는 곳 : OpenChannel(), SendConfig(), SdpDone()
 */
static BYTE NextID( LINK* l ) { if( ++l->bSigID == 0 ) l->bSigID = 1; return l->bSigID; }

/**
 *  클래식 장치에 채널 열기 요청하기 (제어, 입력, SDP)
 *
 *  입력   : l (LINK*) - 연결
 *           c (int) - 채널 번호
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event() → ClassicSecure() → OpenChannel()
 *  호출하는 곳 : ChannelOpen(), SdpDone(), ClassicSecure()
 *  호출하는 함수 : memset(), Wr16(), Signal(), NextID()
 */
static void OpenChannel( LINK* l, int c )
{
    static const BYTE psm[ CHANNELS ] = { 0x11, 0x13, 0x01 };
    BYTE p[ 4 ];
    if( l->vstCh[ c ].bState != CH_FREE ) return;
    memset( &l->vstCh[ c ], 0, sizeof( CHANNEL ) );
    l->vstCh[ c ].bState = CH_ASKED;
    Wr16( p, psm[ c ] ); Wr16( p + 2, 0x40 + c );
    Signal( l, 2, NextID( l ), p, 4 );
}

/**
 *  채널 설정 보내기 (받을 수 있는 크기 1024바이트)
 *
 *  입력   : l (LINK*) - 연결
 *           c (int) - 채널 번호
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) Bluetooth_Task() → BtHost_Event() → ClassicSecure() → AnswerOpen() → SendConfig()
 *  호출하는 곳 : AnswerOpen(), Signaling()
 *  호출하는 함수 : Wr16(), Signal(), NextID()
 */
static void SendConfig( LINK* l, int c )
{
    BYTE p[ 8 ];
    Wr16( p, l->vstCh[ c ].wRemote ); Wr16( p + 2, 0 );
    p[ 4 ] = 1; p[ 5 ] = 2; Wr16( p + 6, 1024 );            // the largest packet that we take
    Signal( l, 4, NextID( l ), p, 8 );
}

/**
 *  장치의 채널 열기 요청에 답하기
 *
 *  입력   : l (LINK*) - 연결
 *           c (int) - 채널 번호
 *           result (WORD) - 답 (0 = 받아들임)
 *           status (WORD) - 자세한 상태
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event() → ClassicSecure() → AnswerOpen()
 *  호출하는 곳 : Signaling(), ClassicSecure()
 *  호출하는 함수 : Wr16(), Signal(), SendConfig()
 */
static void AnswerOpen( LINK* l, int c, WORD result, WORD status )
{
    BYTE p[ 8 ];
    Wr16( p, 0x40 + c ); Wr16( p + 2, l->vstCh[ c ].wRemote ); Wr16( p + 4, result ); Wr16( p + 6, status );
    Signal( l, 3, l->vstCh[ c ].bAskID, p, 8 );
    if( result == 0 ) { l->vstCh[ c ].bState = CH_CONFIG; SendConfig( l, c ); }
}

/**
 *  장치의 서비스 정보(SDP) 요청하기 (HID 서비스의 모든 속성)
 *
 *  입력   : l (LINK*) - 연결
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → BtHost_Data() → Fragment() → Packet() → SdpAnswer() → AskSdp()
 *  호출하는 곳 : ChannelOpen(), SdpAnswer()
 *  호출하는 함수 : memcpy(), Send()
 */
static void AskSdp( LINK* l )
{
    BYTE p[ 40 ];
    int n = 5;
    static const BYTE q[] = { 0x35, 3, 0x19, 0x11, 0x24, 0x02, 0x80, 0x35, 5, 0x0A, 0, 0, 0xFF, 0xFF };      // everything about the HID service
    // [비트] SDP는 높은 바이트가 먼저다
    p[ 0 ] = 6; p[ 1 ] = ( BYTE )( ++gs_sdpID >> 8 ); p[ 2 ] = ( BYTE ) gs_sdpID;
    memcpy( p + n, q, sizeof( q ) ); n += sizeof( q );
    memcpy( p + n, gs_sdpMore, gs_sdpMore[ 0 ] + 1 ); n += gs_sdpMore[ 0 ] + 1;
    p[ 3 ] = 0; p[ 4 ] = ( BYTE )( n - 5 );
    Send( l, l->vstCh[ CH_SDP ].wRemote, p, n );
}

/**
 *  채널이 열린 뒤의 일
 *
 *  입력   : l (LINK*) - 연결
 *           c (int) - 채널 번호
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → BtHost_Data() → Fragment() → Packet() → Signaling() → ChannelOpen()
 *  호출하는 곳 : Signaling()
 *  호출하는 함수 : AskSdp(), OpenChannel(), Send(), LinkReady()
 */
static void ChannelOpen( LINK* l, int c )
{
    l->vstCh[ c ].bState = CH_OPEN;
    if( c == CH_SDP ) { gs_sdpLen = 0; gs_sdpMore[ 0 ] = 0; AskSdp( l ); }
    else if( c == CH_CTRL && l->bMaster && l->vstCh[ CH_INTR ].bState == CH_FREE && l->bAuthAsked != 2 ) OpenChannel( l, CH_INTR );
    if( l->vstCh[ CH_CTRL ].bState == CH_OPEN && l->vstCh[ CH_INTR ].bState == CH_OPEN )
    {
        if( l->bReadyNoted == 0 && l->iDevice >= 0 && g_stBt.vstDevice[ l->iDevice ].bInputs )      // no descriptor: ask for boot protocol
        {
            BYTE p = 0x70;
            Send( l, l->vstCh[ CH_CTRL ].wRemote, &p, 1 );
        }
        LinkReady( l );
    }
}

/**
 *  SDP 요소의 크기와 내용의 시작 찾기
 *
 *  기능   : The size of an element of SDP and where its content starts. -1: broken
 *  입력   : p (const BYTE*) - 데이터
 *           n (int) - 바이트 수
 *  출력   : start (int*) - 내용의 시작 위치
 *  반환   : int - 내용의 바이트 수, 잘못됐으면 -1
 *  콜스택 : 부트로더 → START → Main() → … → Fragment() → Packet() → Signaling() → SdpDone() → SdpElement()
 *  호출하는 곳 : SdpDone()
 */
static int SdpElement( const BYTE* p, int n, int* start )
{
    static const BYTE fixed[ 5 ] = { 1, 2, 4, 8, 16 };
    if( n < 1 ) return -1;
    // [비트] 비트 2~0 = 크기의 종류 (0~4는 정해진 크기, 5~7은 뒤에 길이가 온다)
    int s = p[ 0 ] & 7, k = s < 5 ? 0 : s == 5 ? 1 : s == 6 ? 2 : 4, len = 0;
    if( n < 1 + k ) return -1;
    if( s < 5 ) len = p[ 0 ] ? fixed[ s ] : 0;
    // [비트] 높은 바이트가 먼저인 길이를 읽는다
    else for( int i = 0 ; i < k ; i++ ) len = ( len & 0xFFFF ) << 8 | p[ 1 + i ];
    *start = 1 + k;
    return len > n - 1 - k ? -1 : len;
}

/**
 *  SDP 정보에서 보고 설명과 이름을 꺼내 저장하기 (없으면 기본 키보드/마우스로 본다)
 *
 *  입력   : l (LINK*) - 연결
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → BtHost_Data() → Fragment() → Packet() → Signaling() → SdpDone()
 *  호출하는 곳 : SdpAnswer(), Signaling()
 *  호출하는 함수 : SdpElement(), memcpy(), Log(), UseMaps(), Wr16(), Signal(), NextID(), OpenChannel()
 */
static void SdpDone( LINK* l )
{
    // Keyboard with report 1 and mouse with report 2: what boot protocol means, for devices without a descriptor
    static const BYTE boot[] = {
        5,1,9,6,0xA1,1,0x85,1,5,7,0x19,0xE0,0x29,0xE7,0x15,0,0x25,1,0x75,1,0x95,8,0x81,2,0x75,8,0x95,1,0x81,1,
        5,8,0x19,1,0x29,5,0x75,1,0x95,5,0x91,2,0x75,3,0x95,1,0x91,1,5,7,0x19,0,0x29,0xFF,0x26,0xFF,0,0x75,8,0x95,6,0x81,0,0xC0,
        5,1,9,2,0xA1,1,0x85,2,5,9,0x19,1,0x29,8,0x15,0,0x25,1,0x75,1,0x95,8,0x81,2,5,1,9,0x30,9,0x31,9,0x38,0x15,0x81,0x25,0x7F,0x75,8,0x95,3,0x81,6,0xC0 };
    if( l->iDevice < 0 ) return;
    BTDEVICE* d = &g_stBt.vstDevice[ l->iDevice ];
    d->vwMapLength[ 0 ] = 0;
    for( int i = 0 ; i + 5 < gs_sdpLen && d->vwMapLength[ 0 ] == 0 ; i++ )
        if( gs_sdp[ i ] == 0x09 && gs_sdp[ i + 1 ] == 0x02 && gs_sdp[ i + 2 ] == 0x06 )     // attribute 0x0206: { { 0x22, descriptor } }
        {
            int at = i + 3, start, len;
            for( int k = 0 ; k < 2 ; k++ )
            {
                // [비트] 비트 7~3 = 6이면 목록
                if( ( len = SdpElement( gs_sdp + at, gs_sdpLen - at, &start ) ) < 0 || ( gs_sdp[ at ] >> 3 ) != 6 ) { at = -1; break; }
                at += start;
            }
            if( at < 0 || ( len = SdpElement( gs_sdp + at, gs_sdpLen - at, &start ) ) < 0 ) continue;
            at += start + len;
            // [비트] 비트 7~3 = 4면 글자열
            if( ( len = SdpElement( gs_sdp + at, gs_sdpLen - at, &start ) ) <= 0 || ( gs_sdp[ at ] >> 3 ) != 4 || len > ( int ) sizeof( d->vbMap ) ) continue;
            memcpy( d->vbMap, gs_sdp + at + start, len );
            d->vwMapLength[ 0 ] = ( WORD ) len;
        }
    if( d->vwMapLength[ 0 ] == 0 )
    {
        Log( "no report descriptor, using boot protocol" );
        memcpy( d->vbMap, boot, sizeof( boot ) );
        d->vwMapLength[ 0 ] = sizeof( boot );
        d->bInputs = 1;                                     // classic: 1 = boot protocol
    }
    d->bReady = 1;
    UseMaps( l->iDevice );
    gs_op->Save();
    BYTE p[ 4 ];
    Wr16( p, l->vstCh[ CH_SDP ].wRemote ); Wr16( p + 2, 0x40 + CH_SDP );
    Signal( l, 6, NextID( l ), p, 4 );
    OpenChannel( l, CH_CTRL );
}

/**
 *  SDP의 답을 모으고, 다 왔으면 처리하기
 *
 *  입력   : l (LINK*) - 연결
 *           p (const BYTE*) - 데이터
 *           n (int) - 바이트 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) Bluetooth_Task() → BtHost_Data() → Fragment() → Packet() → SdpAnswer()
 *  호출하는 곳 : Packet()
 *  호출하는 함수 : SdpDone(), memcpy(), AskSdp()
 */
static void SdpAnswer( LINK* l, const BYTE* p, int n )
{
    if( n >= 5 && p[ 0 ] == 1 ) { SdpDone( l ); return; }                   // refused
    // [비트] 요청 번호가 맞는 답만 받는다 (높은 바이트가 먼저)
    if( n < 8 || p[ 0 ] != 7 || ( WORD )( p[ 1 ] << 8 | p[ 2 ] ) != gs_sdpID ) return;
    // [비트] 이번 조각의 길이
    int k = p[ 5 ] << 8 | p[ 6 ];
    if( k > n - 8 || gs_sdpLen + k > ( int ) sizeof( gs_sdp ) ) { SdpDone( l ); return; }
    memcpy( gs_sdp + gs_sdpLen, p + 7, k );
    gs_sdpLen += k;
    int more = p[ 7 + k ];
    if( more == 0 || more > 16 || 8 + k + more > n || k == 0 ) { SdpDone( l ); return; }
    memcpy( gs_sdpMore, p + 7 + k, more + 1 );
    AskSdp( l );
}

/**
 *  클래식 연결의 확인(인증) 시작하기
 *
 *  입력   : l (LINK*) - 연결
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Tick() → Authenticate()
 *  호출하는 곳 : Signaling(), Connected(), BtHost_Tick()
 *  호출하는 함수 : Wr16(), Command()
 */
static void Authenticate( LINK* l )
{
    BYTE p[ 2 ];
    if( l->bAuthAsked || l->bSecure ) return;
    l->bAuthAsked = 1;
    Wr16( p, l->wHandle );
    Command( 0x0411, p, 2 );
}

/**
 *  L2CAP의 신호 처리하기 (채널 열기, 설정, 닫기, 정보 요청)
 *
 *  입력   : l (LINK*) - 연결
 *           p (const BYTE*) - 데이터
 *           n (int) - 바이트 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) Bluetooth_Task() → BtHost_Data() → Fragment() → Packet() → Signaling()
 *  호출하는 곳 : Packet()
 *  호출하는 함수 : Rd16(), Wr16(), Signal(), memset(), AnswerOpen(), Authenticate(), SendConfig(), SdpDone(), PairFail(), Hangup() 외 3개
 */
static void Signaling( LINK* l, const BYTE* p, int n )
{
    while( n >= 4 )
    {
        BYTE code = p[ 0 ], id = p[ 1 ], a[ 16 ];
        int len = Rd16( p + 2 );
        const BYTE* d = p + 4;
        if( len > n - 4 ) return;
        int c = -1;
        if( code == 2 && len >= 4 )                         // the device opens a channel
        {
            WORD psm = Rd16( d );
            c = psm == 0x11 ? CH_CTRL : psm == 0x13 ? CH_INTR : -1;
            if( c < 0 || l->iDevice < 0 || ( l->vstCh[ c ].bState != CH_FREE && l->vstCh[ c ].bState != CH_ASKED ) )
            {
                Wr16( a, 0 ); Wr16( a + 2, Rd16( d + 2 ) ); Wr16( a + 4, 2 ); Wr16( a + 6, 0 );
                Signal( l, 3, id, a, 8 );
            }
            else
            {
                memset( &l->vstCh[ c ], 0, sizeof( CHANNEL ) );
                l->vstCh[ c ].wRemote = Rd16( d + 2 );
                l->vstCh[ c ].bAskID = id;
                if( l->bSecure ) AnswerOpen( l, c, 0, 0 );
                else { l->vstCh[ c ].bState = CH_WAIT; AnswerOpen( l, c, 1, 1 ); Authenticate( l ); }
            }
        }
        else if( code == 3 && len >= 8 )
        {
            c = Rd16( d + 2 ) - 0x40;
            if( c >= 0 && c < CHANNELS && l->vstCh[ c ].bState == CH_ASKED )
            {
                if( Rd16( d + 4 ) == 0 ) { l->vstCh[ c ].wRemote = Rd16( d ); l->vstCh[ c ].bState = CH_CONFIG; SendConfig( l, c ); }
                else if( Rd16( d + 4 ) != 1 )
                {
                    l->vstCh[ c ].bState = CH_FREE;
                    if( c == CH_SDP ) SdpDone( l ); else PairFail( l, "기기가 키보드나 마우스로 연결되지 않습니다." );
                }
            }
        }
        else if( code == 4 && len >= 4 )
        {
            c = Rd16( d ) - 0x40;
            if( c >= 0 && c < CHANNELS && l->vstCh[ c ].bState >= CH_CONFIG )
            {
                Wr16( a, l->vstCh[ c ].wRemote ); Wr16( a + 2, 0 ); Wr16( a + 4, 0 );
                Signal( l, 5, id, a, 6 );
                // [비트] 비트 0이 0이면 이어지는 설정이 없다
                if( ( d[ 2 ] & 1 ) == 0 ) l->vstCh[ c ].bInDone = 1;
            }
        }
        else if( code == 5 && len >= 6 )
        {
            c = Rd16( d ) - 0x40;
            if( c >= 0 && c < CHANNELS && l->vstCh[ c ].bState == CH_CONFIG ) l->vstCh[ c ].bOutDone = 1;
        }
        else if( code == 6 && len >= 4 )
        {
            c = Rd16( d ) - 0x40;
            Signal( l, 7, id, d, 4 );
            if( c >= 0 && c < CHANNELS ) l->vstCh[ c ].bState = CH_FREE;
            if( ( c == CH_CTRL || c == CH_INTR ) && l->bReadyNoted ) Hangup( l, 0x13 );
            c = -1;
        }
        else if( code == 7 && len >= 4 )
        {
            c = Rd16( d + 2 ) - 0x40;
            if( c >= 0 && c < CHANNELS ) l->vstCh[ c ].bState = CH_FREE;
        }
        else if( code == 8 ) Signal( l, 9, id, d, len > 40 ? 40 : len );
        else if( code == 10 && len >= 2 )
        {
            Wr16( a, Rd16( d ) ); Wr16( a + 2, Rd16( d ) == 2 ? 0 : 1 ); memset( a + 4, 0, 4 );
            Signal( l, 11, id, a, Rd16( d ) == 2 ? 8 : 4 );
        }
        else if( code == 0x12 && len >= 8 && l->bLE )       // another rhythm of the connection
        {
            BYTE u[ 14 ];
            BOOL ok = Rd16( d ) >= 6 && Rd16( d ) <= Rd16( d + 2 ) && Rd16( d + 2 ) <= 3200 && Rd16( d + 4 ) < 500 && Rd16( d + 6 ) >= 10 && Rd16( d + 6 ) <= 3200;
            Wr16( a, ok ? 0 : 1 );
            Signal( l, 0x13, id, a, 2 );
            Wr16( u, l->wHandle ); memcpy( u + 2, d, 8 ); memset( u + 10, 0, 4 );
            if( ok ) Command( 0x2013, u, 14 );
        }
        else if( code != 1 && code != 9 && code != 11 && code != 0x13 ) { Wr16( a, 0 ); Signal( l, 1, id, a, 2 ); }
        if( c >= 0 && c < CHANNELS && l->vstCh[ c ].bState == CH_CONFIG && l->vstCh[ c ].bInDone && l->vstCh[ c ].bOutDone ) ChannelOpen( l, c );
        p += 4 + len; n -= 4 + len;
    }
}

/**
 *  클래식 연결이 암호화되었다: 기다리던 채널을 열거나 새로 연다
 *
 *  입력   : l (LINK*) - 연결
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event() → ClassicSecure()
 *  호출하는 곳 : BtHost_Event()
 *  호출하는 함수 : AnswerOpen(), OpenChannel()
 */
static void ClassicSecure( LINK* l )
{
    l->bSecure = 1;
    for( int c = 0 ; c < CHANNELS ; c++ ) if( l->vstCh[ c ].bState == CH_WAIT ) AnswerOpen( l, c, 0, 0 );
    if( l->bMaster == 0 || l->iDevice < 0 ) return;         // the device called and opens the channels itself
    if( gs_pair.on && l->bPairing ) g_stBt.iPairState = BT_PAIR_READ;
    if( g_stBt.vstDevice[ l->iDevice ].bReady ) OpenChannel( l, CH_CTRL );
    else OpenChannel( l, CH_SDP );
}

// ---------------------------------------------------------------------------------------------- Low Energy: security

/**
 *  AES-128로 16바이트 암호화하기
 *
 *  입력   : key (const BYTE*) - 키 (16바이트)
 *           b (BYTE*) - 데이터 (암호화한 값으로 바뀐다)
 *  출력   : b (BYTE*) - 데이터 (암호화한 값으로 바뀐다)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → BtHost_Event() → LowEvent() → Advertising() → AddressOf() → Aes()
 *  호출하는 곳 : Cmac(), SmpC1(), SmpS1(), AddressOf()
 *  호출하는 함수 : smb_aes_tables(), smb_aes_key(), smb_aes_block()
 */
static void Aes( const BYTE* key, BYTE* b )
{
    static BOOL ready = FALSE;
    BYTE rk[ 176 ];
    if( ready == FALSE ) { smb_aes_tables(); ready = TRUE; }
    smb_aes_key( key, rk );
    smb_aes_block( rk, b );
}
/**
 *  AES-CMAC 계산하기 (내용이 바뀌지 않았는지 확인하는 값)
 *
 *  입력   : key (const BYTE*) - 키 (16바이트)
 *           p (const BYTE*) - 데이터
 *           n (int) - 바이트 수
 *  출력   : mac (BYTE*) - 결과 (16바이트)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → BtHost_Event() → LowEvent() → ScCheck() → SmpF5() → Cmac()
 *  호출하는 곳 : SmpF4(), SmpF5(), SmpF6()
 *  호출하는 함수 : Aes(), smb_cmac()
 */
static void Cmac( const BYTE* key, const BYTE* p, int n, BYTE* mac ) { BYTE z[ 16 ] = { 0 }; Aes( z, z ); smb_cmac( key, p, n, mac ); }

/**
 *  옛 등록 방식의 확인 값 c1
 *
 *  기능   : c1 and s1 of the older pairing
 *  입력   : k (const BYTE*) - 키 (16바이트)
 *           r (const BYTE*) - 난수
 *           preq (const BYTE*) - 우리의 등록 요청
 *           pres (const BYTE*) - 장치의 등록 답
 *           iat (BYTE) - 거는 쪽 주소의 종류
 *           ia (const BYTE*) - 거는 쪽 주소
 *           rat (BYTE) - 받는 쪽 주소의 종류
 *           ra (const BYTE*) - 받는 쪽 주소
 *           out (BYTE*) - 결과
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → BtHost_Data() → Fragment() → Packet() → Smp() → SmpC1()
 *  호출하는 곳 : Smp()
 *  호출하는 함수 : memcpy(), Aes(), memset()
 */
static void SmpC1( const BYTE* k, const BYTE* r, const BYTE* preq, const BYTE* pres, BYTE iat, const BYTE* ia, BYTE rat, const BYTE* ra, BYTE* out )
{
    BYTE p[ 16 ];
    memcpy( p, pres, 7 ); memcpy( p + 7, preq, 7 ); p[ 14 ] = rat; p[ 15 ] = iat;
    // [비트] 난수와 첫 묶음을 섞는다(XOR)
    for( int i = 0 ; i < 16 ; i++ ) out[ i ] = r[ i ] ^ p[ i ];
    Aes( k, out );
    memset( p, 0, 4 ); memcpy( p + 4, ia, 6 ); memcpy( p + 10, ra, 6 );
    // [비트] 암호화한 값과 둘째 묶음을 섞는다(XOR)
    for( int i = 0 ; i < 16 ; i++ ) out[ i ] ^= p[ i ];
    Aes( k, out );
}
/**
 *  옛 등록 방식의 임시 키 s1
 *
 *  입력   : k (const BYTE*) - 키 (16바이트)
 *           r1 (const BYTE*) - 장치의 난수
 *           r2 (const BYTE*) - 우리의 난수
 *           out (BYTE*) - 결과
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → BtHost_Data() → Fragment() → Packet() → Smp() → SmpS1()
 *  호출하는 곳 : Smp()
 *  호출하는 함수 : memcpy(), Aes()
 */
static void SmpS1( const BYTE* k, const BYTE* r1, const BYTE* r2, BYTE* out ) { memcpy( out, r1 + 8, 8 ); memcpy( out + 8, r2 + 8, 8 ); Aes( k, out ); }

/**
 *  새 등록 방식의 확인 값 f4
 *
 *  입력   : u (const BYTE*) - 첫째 공개 키 (X)
 *           v (const BYTE*) - 둘째 공개 키 (X)
 *           x (const BYTE*) - 난수
 *           z (BYTE) - 암호 숫자의 비트
 *           out (BYTE*) - 결과
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → BtHost_Event() → LowEvent() → ScKeys() → ScRound() → SmpF4()
 *  호출하는 곳 : ScRound(), Smp()
 *  호출하는 함수 : memcpy(), Cmac()
 */
static void SmpF4( const BYTE* u, const BYTE* v, const BYTE* x, BYTE z, BYTE* out )
{
    BYTE m[ 65 ];
    memcpy( m, u, 32 ); memcpy( m + 32, v, 32 ); m[ 64 ] = z;
    Cmac( x, m, 65, out );
}
/**
 *  새 등록 방식의 키 f5: 함께 만든 비밀에서 확인용 키와 장기 키 만들기
 *
 *  입력   : w (const BYTE*) - 함께 만든 비밀 (ECDH)
 *           n1 (const BYTE*) - 우리의 난수
 *           n2 (const BYTE*) - 장치의 난수
 *           a1 (const BYTE*) - 우리의 주소
 *           a2 (const BYTE*) - 장치의 주소
 *  출력   : mac (BYTE*) - 확인용 키
 *           ltk (BYTE*) - 장기 키
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) Bluetooth_Task() → BtHost_Event() → LowEvent() → ScCheck() → SmpF5()
 *  호출하는 곳 : ScCheck()
 *  호출하는 함수 : Cmac(), memcpy()
 */
static void SmpF5( const BYTE* w, const BYTE* n1, const BYTE* n2, const BYTE* a1, const BYTE* a2, BYTE* mac, BYTE* ltk )
{
    static const BYTE salt[ 16 ] = { 0x6C,0x88,0x83,0x91,0xAA,0xF5,0xA5,0x38,0x60,0x37,0x0B,0xDB,0x5A,0x60,0x83,0xBE };
    BYTE t[ 16 ], m[ 53 ] = { 0, 'b', 't', 'l', 'e' };
    Cmac( salt, w, 32, t );
    memcpy( m + 5, n1, 16 ); memcpy( m + 21, n2, 16 ); memcpy( m + 37, a1, 7 ); memcpy( m + 44, a2, 7 ); m[ 51 ] = 1; m[ 52 ] = 0;
    Cmac( t, m, 53, mac );
    m[ 0 ] = 1;
    Cmac( t, m, 53, ltk );
}
/**
 *  새 등록 방식의 마지막 확인 값 f6
 *
 *  입력   : w (const BYTE*) - 확인용 키
 *           n1 (const BYTE*) - 첫째 난수
 *           n2 (const BYTE*) - 둘째 난수
 *           r (const BYTE*) - 암호 숫자
 *           io (const BYTE*) - 입출력 능력
 *           a1 (const BYTE*) - 첫째 주소
 *           a2 (const BYTE*) - 둘째 주소
 *           out (BYTE*) - 결과
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) Bluetooth_Task() → BtHost_Event() → LowEvent() → ScCheck() → SmpF6()
 *  호출하는 곳 : ScCheck(), Smp()
 *  호출하는 함수 : memcpy(), Cmac()
 */
static void SmpF6( const BYTE* w, const BYTE* n1, const BYTE* n2, const BYTE* r, const BYTE* io, const BYTE* a1, const BYTE* a2, BYTE* out )
{
    BYTE m[ 65 ];
    memcpy( m, n1, 16 ); memcpy( m + 16, n2, 16 ); memcpy( m + 32, r, 16 ); memcpy( m + 48, io, 3 ); memcpy( m + 51, a1, 7 ); memcpy( m + 58, a2, 7 );
    Cmac( w, m, 65, out );
}

/**
 *  자주 바뀌는 임의 주소가 등록한 장치의 것인지 알아내기
 *
 *  기능   : TRUE when a private address belongs to the owner of the key
 *  입력   : irk (const BYTE*) - 장치의 신원 키
 *           addr (const BYTE*) - 장치의 주소 (6바이트)
 *  반환   : BOOL - 맞으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) Bluetooth_Task() → BtHost_Event() → LowEvent() → Advertising() → AddressOf()
 *  호출하는 곳 : Advertising()
 *  호출하는 함수 : memset(), Aes()
 */
static BOOL AddressOf( const BYTE* irk, const BYTE* addr )
{
    BYTE b[ 16 ];
    // [비트] 비트 7~6이 01이면 풀 수 있는 임의 주소다
    if( ( addr[ 5 ] & 0xC0 ) != 0x40 ) return FALSE;
    memset( b, 0, 13 );
    b[ 13 ] = addr[ 5 ]; b[ 14 ] = addr[ 4 ]; b[ 15 ] = addr[ 3 ];
    Aes( irk, b );
    return b[ 13 ] == addr[ 2 ] && b[ 14 ] == addr[ 1 ] && b[ 15 ] == addr[ 0 ];
}

/**
 *  등록용 묶음 보내기
 *
 *  입력   : code (BYTE) - 종류
 *           big (const BYTE*) - 보낼 수 (높은 바이트가 먼저라 뒤집어 보낸다)
 *           n (int) - 바이트 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) Bluetooth_Task() → BtHost_Event() → LowEvent() → ScCheck() → SmpSend()
 *  호출하는 곳 : ScRound(), ScCheck(), Smp()
 *  호출하는 함수 : Turn(), Send()
 */
static void SmpSend( BYTE code, const BYTE* big, int n )    // a big endian number
{
    BYTE p[ 65 ];
    p[ 0 ] = code;
    Turn( p + 1, big, n );
    Send( &gs_link[ gs_smp.link ], 6, p, n + 1 );
}

/**
 *  등록 실패를 장치에 알리고 끝내기
 *
 *  입력   : code (BYTE) - 종류
 *           error (const char*) - 화면에 보일 오류 글
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Tick() → SmpFail()
 *  호출하는 곳 : ScKeys(), Smp(), LowSecure(), CommandAnswer(), LowEvent(), BtHost_Tick()
 *  호출하는 함수 : Send(), PairFail()
 */
static void SmpFail( BYTE code, const char* error )
{
    BYTE p[ 2 ] = { 5, code };
    LINK* l = &gs_link[ gs_smp.link ];
    gs_smp.step = SMP_IDLE;
    if( code ) Send( l, 6, p, 2 );
    PairFail( l, error );
}

/**
 *  연결 암호화 시작하기
 *
 *  입력   : l (LINK*) - 연결
 *           ltk (const BYTE*) - 장기 키
 *           ediv (WORD) - 키 찾기 번호
 *           rnd (const BYTE*) - 키 찾기 난수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event() → Connected() → Encrypt()
 *  호출하는 곳 : Smp(), Connected()
 *  호출하는 함수 : Wr16(), memcpy(), Turn(), Command()
 */
static void Encrypt( LINK* l, const BYTE* ltk, WORD ediv, const BYTE* rnd )     // ltk big endian
{
    BYTE p[ 28 ];
    Wr16( p, l->wHandle );
    memcpy( p + 2, rnd, 8 );
    Wr16( p + 10, ediv );
    Turn( p + 12, ltk, 16 );
    Command( 0x2019, p, 28 );
}

/**
 *  저전력 장치의 등록 시작하기
 *
 *  입력   : l (LINK*) - 연결
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event() → Connected() → SmpStart()
 *  호출하는 곳 : Smp(), Connected()
 *  호출하는 함수 : memset(), Turn(), Send()
 */
static void SmpStart( LINK* l )
{
    // [비트] 비트 0 = 키 저장, 비트 2 = 가로채기 방지, 비트 3 = 새 방식 (어댑터가 할 수 있을 때)
    BYTE p[ 7 ] = { 1, 1, 0, ( BYTE )( 0x05 | ( gs_ecc ? 8 : 0 ) ), 16, 0, 3 };     // display and yes/no, bonding, the device sends its keys
    memset( &gs_smp, 0, sizeof( gs_smp ) );
    gs_smp.link = ( int )( l - gs_link );
    gs_smp.step = SMP_RESPONSE;
    Turn( gs_smp.preq, p, 7 );
    g_stBt.iPairState = BT_PAIR_SECURE;
    Send( l, 6, p, 7 );
}

/**
 *  장치에서 칠 여섯 자리 숫자를 만들어 화면에 보이기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event() → SmpShowCode()
 *  호출하는 곳 : Smp(), BtHost_Event()
 */
static void SmpShowCode( void )
{
    DWORD v;
    gs_op->Random( ( BYTE* ) &v, 4 );
    v = v % 1000000;
    gs_smp.code = v;
    gs_smp.passkey = TRUE;
    for( int i = 5 ; i >= 0 ; i-- ) { g_stBt.vcPasskey[ i ] = ( char )( '0' + v % 10 ); v /= 10; }
    g_stBt.vcPasskey[ 6 ] = '\0';
    g_stBt.iPairState = BT_PAIR_TYPE;
    // [비트] 숫자를 네 바이트로 나누어 넣는다 (높은 바이트가 먼저)
    gs_smp.tk[ 12 ] = ( BYTE )( gs_smp.code >> 24 ); gs_smp.tk[ 13 ] = ( BYTE )( gs_smp.code >> 16 ); gs_smp.tk[ 14 ] = ( BYTE )( gs_smp.code >> 8 ); gs_smp.tk[ 15 ] = ( BYTE ) gs_smp.code;
}

/**
 *  우리 주소를 암호 함수에 넣을 모양으로 만들기
 *
 *  입력   : 없음
 *  출력   : a7 (BYTE*) - 종류 1바이트 + 주소 6바이트
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) Bluetooth_Task() → BtHost_Event() → LowEvent() → ScCheck() → OurAddress()
 *  호출하는 곳 : ScCheck(), Smp()
 *  호출하는 함수 : Turn()
 */
static void OurAddress( BYTE* a7 ) { a7[ 0 ] = 0; Turn( a7 + 1, g_stBt.vbLocal, 6 ); }
/**
 *  장치의 주소를 암호 함수에 넣을 모양으로 만들기
 *
 *  입력   : l (const LINK*) - 연결
 *  출력   : a7 (BYTE*) - 종류 1바이트 + 주소 6바이트
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) Bluetooth_Task() → BtHost_Event() → LowEvent() → ScCheck() → TheirAddress()
 *  호출하는 곳 : ScCheck(), Smp()
 *  호출하는 함수 : Turn()
 */
// [비트] 비트 0 = 임의 주소인가
static void TheirAddress( const LINK* l, BYTE* a7 ) { a7[ 0 ] = l->bAddrType & 1; Turn( a7 + 1, l->vbAddr, 6 ); }

/**
 *  여섯 자리 숫자를 비트 하나씩 확인하는 한 차례 시작하기 (20번 되풀이한다)
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) Bluetooth_Task() → BtHost_Event() → LowEvent() → ScKeys() → ScRound()
 *  호출하는 곳 : ScKeys(), Smp()
 *  호출하는 함수 : SmpF4(), SmpSend()
 */
static void ScRound( void )                                 // our half of a round with the passkey
{
    BYTE c[ 16 ];
    gs_op->Random( gs_smp.na, 16 );
    // [비트] 숫자의 비트 하나에 0x80을 더해 넣는다
    SmpF4( gs_smp.pka, gs_smp.pkb, gs_smp.na, ( BYTE )( 0x80 | ( gs_smp.code >> gs_smp.round & 1 ) ), c );
    gs_smp.step = SMP_CONFIRM;
    SmpSend( 3, c, 16 );
}

/**
 *  모든 값이 모였으면 키를 만들고 마지막 확인 값 보내기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event() → LowEvent() → ScCheck()
 *  호출하는 곳 : Smp(), LowEvent()
 *  호출하는 함수 : OurAddress(), TheirAddress(), SmpF5(), SmpF6(), SmpSend()
 */
static void ScCheck( void )                                 // both keys and all numbers are there
{
    BYTE a[ 7 ], b[ 7 ], e[ 16 ];
    if( gs_smp.step != SMP_CHECK || gs_smp.haveDh == FALSE ) return;
    OurAddress( a ); TheirAddress( &gs_link[ gs_smp.link ], b );
    SmpF5( gs_smp.dh, gs_smp.na, gs_smp.nb, a, b, gs_smp.mac, gs_smp.ltk );
    SmpF6( gs_smp.mac, gs_smp.na, gs_smp.nb, gs_smp.tk, gs_smp.preq + 3, a, b, e );
    SmpSend( 13, e, 16 );
}

/**
 *  두 공개 키가 모였으면 함께 쓸 비밀의 계산을 어댑터에 맡기기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event() → LowEvent() → ScKeys()
 *  호출하는 곳 : Smp(), LowEvent()
 *  호출하는 함수 : Same(), SmpFail(), Turn(), Command(), ScRound()
 */
static void ScKeys( void )                                  // both public keys are there
{
    if( gs_smp.havePka == FALSE || gs_smp.havePkb == FALSE ) return;
    BYTE p[ 64 ];
    if( Same( gs_smp.pka, gs_smp.pkb, 32 ) ) { SmpFail( 0x0B, "기기의 등록 방식이 올바르지 않습니다." ); return; }
    Turn( p, gs_smp.pkb, 32 ); Turn( p + 32, gs_smp.pkb + 32, 32 );
    Command( 0x2026, p, 64 );
    if( gs_smp.passkey ) ScRound();
    else gs_smp.step = SMP_CONFIRM;
}

static void KeysDone( LINK* l );

/**
 *  저전력 장치의 등록용 묶음 처리하기
 *
 *  입력   : l (LINK*) - 연결
 *           p (const BYTE*) - 데이터
 *           n (int) - 바이트 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) Bluetooth_Task() → BtHost_Data() → Fragment() → Packet() → Smp()
 *  호출하는 곳 : Packet()
 *  호출하는 함수 : SmpStart(), Turn(), OurAddress(), TheirAddress(), SmpFail(), SmpShowCode(), Command(), SmpC1(), SmpSend(), memcpy() 외 11개
 */
static void Smp( LINK* l, const BYTE* p, int n )
{
    BYTE v[ 16 ], w[ 16 ], a[ 7 ], b[ 7 ];
    if( n < 1 ) return;
    if( p[ 0 ] == 0x0B )                                    // the device wants a secure connection
    {
        if( l->iDevice < 0 && gs_pair.on && l->bPairing && gs_smp.step == SMP_IDLE && l->bSecure == 0 ) SmpStart( l );
        return;
    }
    if( gs_smp.step == SMP_IDLE || gs_smp.link != ( int )( l - gs_link ) ) return;
    if( n >= 17 ) Turn( v, p + 1, 16 );
    OurAddress( a ); TheirAddress( l, b );
    switch( p[ 0 ] )
    {
    case 2:
        if( gs_smp.step != SMP_RESPONSE || n < 7 ) return;
        Turn( gs_smp.pres, p, 7 );
        if( p[ 4 ] < 7 || p[ 4 ] > 16 ) { SmpFail( 6, "기기의 암호화가 너무 약합니다." ); return; }
        // [비트] 비트 3 = 장치도 새 방식을 할 수 있다
        gs_smp.sc = gs_ecc && ( p[ 3 ] & 8 );
        // [비트] 비트 0 = 장기 키, 비트 1 = 신원 키를 장치가 보내 준다
        gs_smp.keys = p[ 6 ] & 3;
        // [비트] 새 방식에서는 장기 키를 함께 계산하므로 신원 키만 받는다
        if( gs_smp.sc ) gs_smp.keys &= 2;
        // A keyboard types a number that we show. All others are accepted without one.
        // [비트] 비트 2 = 가로채기 방지를 원한다. 자판이 있는 장치면 숫자를 치게 한다
        if( ( ( p[ 3 ] & 4 ) || l->bLE ) && ( p[ 1 ] == 2 || ( p[ 1 ] == 4 && gs_smp.sc == FALSE ) ) ) SmpShowCode();
        if( gs_smp.sc ) { gs_smp.step = SMP_KEYS; Command( 0x2025, NULL, 0 ); return; }
        gs_op->Random( gs_smp.na, 16 );
        SmpC1( gs_smp.tk, gs_smp.na, gs_smp.preq, gs_smp.pres, 0, a + 1, b[ 0 ], b + 1, w );
        gs_smp.step = SMP_CONFIRM;
        SmpSend( 3, w, 16 );
        return;
    case 3:
        if( gs_smp.step != SMP_CONFIRM || n < 17 ) return;
        memcpy( gs_smp.cb, v, 16 );
        if( gs_smp.sc && gs_smp.passkey == FALSE ) gs_op->Random( gs_smp.na, 16 );
        gs_smp.step = SMP_RANDOM;
        SmpSend( 4, gs_smp.na, 16 );
        return;
    case 4:
        if( gs_smp.step != SMP_RANDOM || n < 17 ) return;
        memcpy( gs_smp.nb, v, 16 );
        // [비트] 숫자의 비트 하나에 0x80을 더해 넣는다
        if( gs_smp.sc ) SmpF4( gs_smp.pkb, gs_smp.pka, v, gs_smp.passkey ? ( BYTE )( 0x80 | ( gs_smp.code >> gs_smp.round & 1 ) ) : 0, w );
        else SmpC1( gs_smp.tk, v, gs_smp.preq, gs_smp.pres, 0, a + 1, b[ 0 ], b + 1, w );
        if( Same( w, gs_smp.cb, 16 ) == FALSE ) { SmpFail( 4, "숫자가 맞지 않습니다. 다시 하세요." ); return; }
        if( gs_smp.sc == FALSE )
        {
            BYTE stk[ 16 ], zero[ 8 ] = { 0 };
            SmpS1( gs_smp.tk, v, gs_smp.na, stk );
            for( int i = gs_smp.pres[ 2 ] ; i < 16 ; i++ ) stk[ 15 - i ] = 0;       // shorter key
            gs_smp.step = SMP_ENCRYPT;
            Encrypt( l, stk, 0, zero );
            return;
        }
        if( gs_smp.passkey && ++gs_smp.round < 20 ) { ScRound(); return; }
        gs_smp.step = SMP_CHECK;
        ScCheck();
        return;
    case 5:
        SmpFail( 0, n > 1 && p[ 1 ] == 9 ? "기기가 잠시 등록을 막았습니다. 기기를 껐다 켜고 다시 하세요." : "기기가 등록을 거절했습니다. 숫자를 맞게 쳤는지 확인하세요." );
        return;
    case 12:
        if( gs_smp.step != SMP_KEYS || n < 65 ) return;
        Turn( gs_smp.pkb, p + 1, 32 ); Turn( gs_smp.pkb + 32, p + 33, 32 );
        gs_smp.havePkb = TRUE;
        ScKeys();
        return;
    case 13:
        if( gs_smp.step != SMP_CHECK || gs_smp.haveDh == FALSE || n < 17 ) return;
        SmpF6( gs_smp.mac, gs_smp.nb, gs_smp.na, gs_smp.tk, gs_smp.pres + 3, b, a, w );
        if( Same( w, v, 16 ) == FALSE ) { SmpFail( 0x0B, "숫자가 맞지 않습니다. 다시 하세요." ); return; }
        for( int i = gs_smp.pres[ 2 ] ; i < 16 ; i++ ) gs_smp.ltk[ 15 - i ] = 0;
        gs_smp.step = SMP_ENCRYPT;
        memset( v, 0, 8 );
        Encrypt( l, gs_smp.ltk, 0, v );
        return;
    }
    // The keys of the device, sent over the encrypted connection
    if( gs_smp.step != SMP_DIST || l->iDevice < 0 ) return;
    BTDEVICE* d = &g_stBt.vstDevice[ l->iDevice ];
    if( p[ 0 ] == 6 && n >= 17 ) memcpy( d->vbKey, v, 16 );
    // [비트] 장기 키를 받았으니 기다릴 목록에서 뺀다
    else if( p[ 0 ] == 7 && n >= 11 ) { d->wEdiv = Rd16( p + 1 ); memcpy( d->vbRand, p + 3, 8 ); gs_smp.keys &= ~1; }
    else if( p[ 0 ] == 8 && n >= 17 ) memcpy( d->vbIrk, v, 16 );
    else if( p[ 0 ] == 9 && n >= 8 )
    {
        static const BYTE zero[ 16 ];
        d->bHasIrk = Same( d->vbIrk, zero, 16 ) == FALSE;
        // [비트] 비트 0 = 임의 주소인가
        d->bAddrType = p[ 1 ] & 1;
        memcpy( d->vbAddr, p + 2, 6 );
        // [비트] 신원 키를 받았으니 기다릴 목록에서 뺀다
        gs_smp.keys &= ~2;
    }
    if( gs_smp.keys == 0 ) KeysDone( l );
}

// ---------------------------------------------------------------------------------------------- Low Energy: GATT

/**
 *  속성 프로토콜(ATT)의 요청 보내기
 *
 *  입력   : l (LINK*) - 연결
 *           op (BYTE) - 명령 번호
 *           a (WORD) - 첫째 값
 *           b (WORD) - 둘째 값
 *           count (int) - 보낼 값의 수 (1~3)
 *           c (WORD) - 셋째 값
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Tick() → GattStart() → Att()
 *  호출하는 곳 : GattStart(), GattChars(), GattNextInput(), GattDescriptorsRead(), Attribute()
 *  호출하는 함수 : Wr16(), Send()
 */
static void Att( LINK* l, BYTE op, WORD a, WORD b, int count, WORD c )
{
    BYTE p[ 7 ] = { op };
    Wr16( p + 1, a ); Wr16( p + 3, b ); Wr16( p + 5, c );
    gs_gatt.since = gs_now;
    Send( l, 4, p, 1 + count * 2 );
}

/**
 *  장치의 정보를 읽지 못했을 때 끝내기
 *
 *  입력   : l (LINK*) - 연결
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → BtHost_Data() → Fragment() → Packet() → Attribute() → GattFail()
 *  호출하는 곳 : GattSaveDone(), Attribute()
 *  호출하는 함수 : PairFail()
 */
static void GattFail( LINK* l ) { gs_gatt.step = GATT_IDLE; PairFail( l, "기기에서 키보드나 마우스 정보를 읽지 못했습니다." ); }

/**
 *  저전력 장치의 서비스 읽기 시작하기 (이미 읽어 둔 장치면 입력만 켠다)
 *
 *  입력   : l (LINK*) - 연결
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Tick() → GattStart()
 *  호출하는 곳 : KeysDone(), BtHost_Tick()
 *  호출하는 함수 : memset(), Att()
 */
static void GattStart( LINK* l )
{
    if( l->iDevice < 0 ) return;
    memset( &gs_gatt, 0, sizeof( gs_gatt ) );
    gs_gatt.link = ( int )( l - gs_link );
    if( gs_pair.on && l->bPairing ) g_stBt.iPairState = BT_PAIR_READ;
    if( g_stBt.vstDevice[ l->iDevice ].bReady )             // known already: turn the reports on again
    {
        gs_gatt.step = GATT_ENABLE;
        Att( l, 0x02, 185, 0, 1, 0 );
        return;
    }
    gs_gatt.step = GATT_MTU;
    Att( l, 0x02, 185, 0, 1, 0 );
}

/**
 *  서비스 찾기 요청하기
 *
 *  입력   : l (LINK*) - 연결
 *           uuid (WORD) - 서비스 번호 (0x1812 입력 장치, 0x180F 배터리)
 *           from (WORD) - 찾기 시작할 위치
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → BtHost_Data() → Fragment() → Packet() → Attribute() → GattFindService()
 *  호출하는 곳 : Attribute()
 *  호출하는 함수 : Wr16(), Send()
 */
static void GattFindService( LINK* l, WORD uuid, WORD from )
{
    BYTE p[ 9 ] = { 6 };
    Wr16( p + 1, from ); Wr16( p + 3, 0xFFFF ); Wr16( p + 5, 0x2800 ); Wr16( p + 7, uuid );
    gs_gatt.since = gs_now;
    Send( l, 4, p, 9 );
}

static void GattNextInput( LINK* l );

/**
 *  서비스 안의 항목 목록 요청하기
 *
 *  입력   : l (LINK*) - 연결
 *           from (WORD) - 찾기 시작할 위치. 0이면 다음 서비스로
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → BtHost_Data() → Fragment() → Packet() → Attribute() → GattChars()
 *  호출하는 곳 : Attribute()
 *  호출하는 함수 : Att(), GattNextInput()
 */
static void GattChars( LINK* l, WORD from )
{
    if( gs_gatt.step == GATT_CHARS && from && from <= gs_gatt.to[ gs_gatt.service ] ) { Att( l, 0x08, from, gs_gatt.to[ gs_gatt.service ], 3, 0x2803 ); return; }
    if( gs_gatt.step == GATT_CHARS && ++gs_gatt.service < gs_gatt.services ) { Att( l, 0x08, gs_gatt.from[ gs_gatt.service ], gs_gatt.to[ gs_gatt.service ], 3, 0x2803 ); return; }
    if( gs_gatt.step == GATT_CHARS && gs_gatt.batFrom ) { gs_gatt.step = GATT_BATCHARS; from = gs_gatt.batFrom; }
    if( gs_gatt.step == GATT_BATCHARS && from && from <= gs_gatt.batTo ) { Att( l, 0x08, from, gs_gatt.batTo, 3, 0x2803 ); return; }
    gs_gatt.step = GATT_MAP;
    gs_gatt.at = -1;
    gs_gatt.next = 0;
    GattNextInput( l );
}

/**
 *  읽은 정보를 저장하고 입력을 받기 시작하기
 *
 *  입력   : l (LINK*) - 연결
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → Fragment() → Packet() → Attribute() → GattNextInput() → GattSaveDone()
 *  호출하는 곳 : GattNextInput()
 *  호출하는 함수 : GattFail(), UseMaps(), Hid_Lamps(), GattNextInput()
 */
static void GattSaveDone( LINK* l )
{
    BTDEVICE* d = &g_stBt.vstDevice[ l->iDevice ];
    if( d->bInputs == 0 || d->vwMapLength[ 0 ] == 0 ) { GattFail( l ); return; }
    d->bReady = 1;
    UseMaps( l->iDevice );
    BYTE id = 0, x[ 32 ];
    for( BYTE s = 0 ; s < 2 && d->wLamps ; s++ )
        if( Hid_Lamps( &gs_map[ l->iDevice ], s, &id, 0, x, sizeof( x ) ) > 0 ) { if( s != d->bLampsService || id != d->bLampsID ) d->wLamps = 0; break; }
    gs_op->Save();
    gs_gatt.step = GATT_ENABLE;
    gs_gatt.input = -1;
    GattNextInput( l );
}

/**
 *  다음에 읽을 것 정하기: 보고 설명, 항목의 설명, 보고 번호, 알림 켜기
 *
 *  기능   : The next step that needs a request: descriptors, references, notifications
 *  입력   : l (LINK*) - 연결
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → BtHost_Data() → Fragment() → Packet() → Attribute() → GattNextInput()
 *  호출하는 곳 : GattChars(), GattSaveDone(), GattDescriptorsRead(), Attribute()
 *  호출하는 함수 : Att(), GattSaveDone(), LinkReady()
 */
static void GattNextInput( LINK* l )
{
    BTDEVICE* d = &g_stBt.vstDevice[ l->iDevice ];
    if( gs_gatt.step == GATT_MAP )
    {
        while( ++gs_gatt.at < gs_gatt.chars )
            if( gs_gatt.c[ gs_gatt.at ].uuid == 0x2A4B ) { gs_gatt.next = 0; Att( l, 0x0A, gs_gatt.c[ gs_gatt.at ].value, 0, 1, 0 ); return; }
        gs_gatt.step = GATT_DESC;
        gs_gatt.at = -1;
    }
    if( gs_gatt.step == GATT_DESC || gs_gatt.step == GATT_REF )
    {
        gs_gatt.step = GATT_DESC;
        while( ++gs_gatt.at < gs_gatt.chars )
        {
            WORD u = gs_gatt.c[ gs_gatt.at ].uuid;
            int s = gs_gatt.c[ gs_gatt.at ].service;
            WORD end = s < 2 ? gs_gatt.to[ s ] : gs_gatt.batTo, from = ( WORD )( gs_gatt.c[ gs_gatt.at ].value + 1 );
            if( u != 0x2A4D && u != 0x2A19 ) continue;
            if( gs_gatt.at + 1 < gs_gatt.chars && gs_gatt.c[ gs_gatt.at + 1 ].service == s ) end = ( WORD )( gs_gatt.c[ gs_gatt.at + 1 ].handle - 1 );
            gs_gatt.ref = gs_gatt.notify = 0;
            if( u == 0x2A19 ) d->wBattery = gs_gatt.c[ gs_gatt.at ].value;
            if( from > end || from == 0 ) continue;
            gs_gatt.next = end;
            Att( l, 0x04, from, end, 2, 0 );
            return;
        }
        GattSaveDone( l );
        return;
    }
    if( gs_gatt.step == GATT_ENABLE )
    {
        while( ++gs_gatt.input < d->bInputs && gs_gatt.input < BT_INPUTS )
            if( d->vstInput[ gs_gatt.input ].wNotify ) { Att( l, 0x12, d->vstInput[ gs_gatt.input ].wNotify, 1, 2, 0 ); return; }
        LinkReady( l );
        gs_gatt.step = GATT_BATENABLE;
        if( d->wBatteryNotify ) { Att( l, 0x12, d->wBatteryNotify, 1, 2, 0 ); return; }
    }
    if( gs_gatt.step == GATT_BATENABLE )
    {
        gs_gatt.step = GATT_BATREAD;
        if( d->wBattery ) { Att( l, 0x0A, d->wBattery, 0, 1, 0 ); return; }
    }
    gs_gatt.step = GATT_IDLE;
}

/**
 *  항목의 설명을 읽은 뒤의 일
 *
 *  입력   : l (LINK*) - 연결
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → BtHost_Data() → Fragment() → Packet() → Attribute() → GattDescriptorsRead()
 *  호출하는 곳 : Attribute()
 *  호출하는 함수 : Att(), GattNextInput()
 */
static void GattDescriptorsRead( LINK* l )
{
    BTDEVICE* d = &g_stBt.vstDevice[ l->iDevice ];
    if( gs_gatt.c[ gs_gatt.at ].uuid == 0x2A19 ) d->wBatteryNotify = gs_gatt.notify;
    else if( gs_gatt.ref ) { gs_gatt.step = GATT_REF; Att( l, 0x0A, gs_gatt.ref, 0, 1, 0 ); return; }
    GattNextInput( l );
}

/**
 *  속성 프로토콜(ATT)의 묶음 처리하기 (알림으로 온 입력, 요청에 대한 답)
 *
 *  입력   : l (LINK*) - 연결
 *           p (const BYTE*) - 데이터
 *           n (int) - 바이트 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) Bluetooth_Task() → BtHost_Data() → Fragment() → Packet() → Attribute()
 *  호출하는 곳 : Packet()
 *  호출하는 함수 : Rd16(), Send(), Report(), Battery(), Wr16(), GattFail(), GattFindService(), GattChars(), memcpy(), Att() 외 2개
 */
static void Attribute( LINK* l, const BYTE* p, int n )
{
    BYTE a[ 5 ];
    if( n < 1 || l->iDevice < 0 || l->bSecure == 0 ) return;
    BTDEVICE* d = &g_stBt.vstDevice[ l->iDevice ];
    BYTE op = p[ 0 ];
    if( op == 0x1B || op == 0x1D )
    {
        if( n < 3 ) return;
        WORD h = Rd16( p + 1 );
        if( op == 0x1D ) { a[ 0 ] = 0x1E; Send( l, 4, a, 1 ); }
        for( int i = 0 ; i < d->bInputs && i < BT_INPUTS ; i++ )
            if( d->vstInput[ i ].wHandle == h ) Report( l, d->vstInput[ i ].bService, d->vstInput[ i ].bID, p + 3, n - 3 );
        if( h == d->wBattery && h && n >= 4 ) Battery( l, p[ 3 ] );
        return;
    }
    if( op == 0x02 ) { a[ 0 ] = 3; Wr16( a + 1, 185 ); Send( l, 4, a, 3 ); return; }
    // [비트] 짝수 번호는 장치가 우리에게 묻는 것이다. 없다고 답한다
    if( ( op & 1 ) == 0 && op < 0x1E && op )                // the device asks us: there is nothing to see here
    {
        a[ 0 ] = 1; a[ 1 ] = op; Wr16( a + 2, n >= 3 ? Rd16( p + 1 ) : 0 ); a[ 4 ] = 0x0A;
        Send( l, 4, a, 5 );
        return;
    }
    if( gs_gatt.step == GATT_IDLE || gs_gatt.link != ( int )( l - gs_link ) ) return;
    BOOL error = op == 1;
    if( error && n >= 5 && ( p[ 4 ] == 5 || p[ 4 ] == 0x0F ) && gs_gatt.step < GATT_ENABLE ) { GattFail( l ); return; }
    switch( gs_gatt.step )
    {
    case GATT_MTU:
        gs_gatt.step = GATT_HID;
        GattFindService( l, 0x1812, 1 );
        break;
    case GATT_HID:
        if( op == 7 )
            for( int i = 1 ; i + 4 <= n && gs_gatt.services < 2 ; i += 4 ) { gs_gatt.from[ gs_gatt.services ] = Rd16( p + i ); gs_gatt.to[ gs_gatt.services++ ] = Rd16( p + i + 2 ); }
        else if( gs_gatt.services == 0 ) { GattFail( l ); return; }
        if( op == 7 && gs_gatt.services == 1 && gs_gatt.to[ 0 ] != 0xFFFF ) { GattFindService( l, 0x1812, ( WORD )( gs_gatt.to[ 0 ] + 1 ) ); break; }
        gs_gatt.step = GATT_BATTERY;
        GattFindService( l, 0x180F, 1 );
        break;
    case GATT_BATTERY:
        if( op == 7 && n >= 5 ) { gs_gatt.batFrom = Rd16( p + 1 ); gs_gatt.batTo = Rd16( p + 3 ); }
        gs_gatt.step = GATT_CHARS;
        gs_gatt.service = 0;
        GattChars( l, gs_gatt.from[ 0 ] );
        break;
    case GATT_CHARS: case GATT_BATCHARS:
    {
        WORD last = 0;
        if( op == 9 && n >= 2 && p[ 1 ] >= 7 )
            for( int i = 2 ; i + p[ 1 ] <= n && gs_gatt.chars < 48 ; i += p[ 1 ] )
            {
                last = Rd16( p + i );
                gs_gatt.c[ gs_gatt.chars ].handle = last;
                gs_gatt.c[ gs_gatt.chars ].value = Rd16( p + i + 3 );
                gs_gatt.c[ gs_gatt.chars ].uuid = p[ 1 ] == 7 ? Rd16( p + i + 5 ) : 0;
                gs_gatt.c[ gs_gatt.chars++ ].service = gs_gatt.step == GATT_CHARS ? ( BYTE ) gs_gatt.service : 2;
            }
        GattChars( l, last && last != 0xFFFF && gs_gatt.chars < 48 ? ( WORD )( last + 1 ) : 0 );
        break;
    }
    case GATT_MAP:                                          // in parts
    {
        // [비트] 비트 0 = 두 입력 서비스 가운데 어느 것인가
        int s = gs_gatt.c[ gs_gatt.at ].service & 1, base = s ? d->vwMapLength[ 0 ] : 0, k = error ? 0 : n - 1;
        if( gs_gatt.next + k > ( int ) sizeof( d->vbMap ) - base ) { GattFail( l ); return; }
        memcpy( d->vbMap + base + gs_gatt.next, p + 1, k );
        gs_gatt.next = ( WORD )( gs_gatt.next + k );
        d->vwMapLength[ s ] = gs_gatt.next;
        if( k >= 22 ) { Att( l, 0x0C, gs_gatt.c[ gs_gatt.at ].value, gs_gatt.next, 2, 0 ); break; }
        GattNextInput( l );
        break;
    }
    case GATT_DESC:
    {
        WORD last = 0;
        if( op == 5 && n >= 2 && p[ 1 ] == 1 )
            for( int i = 2 ; i + 4 <= n ; i += 4 )
            {
                last = Rd16( p + i );
                if( Rd16( p + i + 2 ) == 0x2902 ) gs_gatt.notify = last;
                if( Rd16( p + i + 2 ) == 0x2908 ) gs_gatt.ref = last;
            }
        if( last && last < gs_gatt.next ) { Att( l, 0x04, ( WORD )( last + 1 ), gs_gatt.next, 2, 0 ); break; }
        GattDescriptorsRead( l );
        break;
    }
    case GATT_REF:
        if( error == FALSE && n >= 3 )
        {
            if( p[ 2 ] == 1 && gs_gatt.notify && d->bInputs < BT_INPUTS )
            {
                d->vstInput[ d->bInputs ].wHandle = gs_gatt.c[ gs_gatt.at ].value;
                d->vstInput[ d->bInputs ].wNotify = gs_gatt.notify;
                d->vstInput[ d->bInputs ].bID = p[ 1 ];
                d->vstInput[ d->bInputs++ ].bService = gs_gatt.c[ gs_gatt.at ].service;
            }
            if( p[ 2 ] == 2 && d->wLamps == 0 ) { d->wLamps = gs_gatt.c[ gs_gatt.at ].value; d->bLampsID = p[ 1 ]; d->bLampsService = gs_gatt.c[ gs_gatt.at ].service; }
        }
        GattNextInput( l );
        break;
    case GATT_ENABLE:
        if( op == 3 ) gs_gatt.input = -1;                   // was only the size of the packets
        GattNextInput( l );
        break;
    case GATT_BATREAD:
        if( op == 0x0B && n >= 2 ) Battery( l, p[ 1 ] );
        gs_gatt.step = GATT_IDLE;
        break;
    default:
        GattNextInput( l );
    }
}

/**
 *  키를 다 받았다: 저장하고 서비스 읽기 시작하기
 *
 *  입력   : l (LINK*) - 연결
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Tick() → KeysDone()
 *  호출하는 곳 : Smp(), LowSecure(), BtHost_Tick()
 *  호출하는 함수 : IsOurs(), Same(), DeviceLink(), Hangup(), GattStart()
 */
static void KeysDone( LINK* l )
{
    gs_smp.step = SMP_IDLE;
    l->bKeyWait = 0;
    g_stBt.vcPasskey[ 0 ] = '\0';
    if( l->iDevice < 0 ) return;
    // The same device, paired before
    for( int i = 0 ; i < BT_DEVICES ; i++ )
        if( i != l->iDevice && IsOurs( i ) && g_stBt.vstDevice[ i ].bLE && Same( g_stBt.vstDevice[ i ].vbAddr, g_stBt.vstDevice[ l->iDevice ].vbAddr, 6 ) )
        {
            LINK* o = DeviceLink( i );
            if( o ) { o->iDevice = -1; o->bKeyWait = 0; Hangup( o, 0x13 ); }
            g_stBt.vstDevice[ i ].bUsed = 0;
        }
    GattStart( l );
}

/**
 *  저전력 연결이 암호화되었다
 *
 *  입력   : l (LINK*) - 연결
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event() → LowSecure()
 *  호출하는 곳 : BtHost_Event()
 *  호출하는 함수 : NewDevice(), SmpFail(), memcpy(), KeysDone()
 */
static void LowSecure( LINK* l )
{
    l->bSecure = 1;
    if( gs_smp.step == SMP_ENCRYPT && gs_smp.link == ( int )( l - gs_link ) )
    {
        int d = NewDevice( l->vbAddr, TRUE, l->bAddrType );
        if( d < 0 ) { SmpFail( 8, "더 등록할 수 없습니다. 쓰지 않는 기기를 지우세요." ); return; }
        l->iDevice = d;
        memcpy( g_stBt.vstDevice[ d ].vbKey, gs_smp.ltk, 16 );      // the new way: both computed it
        gs_smp.step = SMP_DIST;
        l->bKeyWait = 1;
        l->qwCheck = gs_now + 3000;
        if( gs_smp.keys == 0 ) KeysDone( l );
    }
    else if( l->iDevice >= 0 ) l->bKeyWait = 2;             // GATT starts as soon as it is free
}

// ---------------------------------------------------------------------------------------------- connections

/**
 *  연결이 끊겼을 때 눌린 채였던 키와 버튼 떼기
 *
 *  입력   : d (int) - 등록한 장치 번호
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Stop() → LinkLost() → ReleaseKeys()
 *  호출하는 곳 : LinkLost(), BtHost_Remove()
 *  호출하는 함수 : memset()
 */
static void ReleaseKeys( int d )
{
    static const BYTE none[ 8 ];
    HIDMAP* m = &gs_map[ d ];
    if( g_stBt.vstDevice[ d ].bKind != 2 ) gs_op->Keyboard( none );
    if( m->bButtons ) gs_op->Mouse( 0, 0, 0, 0 );
    m->bButtons = 0;
    memset( m->vstKeys, 0, sizeof( m->vstKeys ) );
    memset( m->vwMedia, 0, sizeof( m->vwMedia ) );
}

/**
 *  연결이 끊어졌을 때 정리하고 알리기
 *
 *  입력   : l (LINK*) - 연결
 *           why (BYTE) - 끊거나 실패한 까닭의 번호
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Stop() → LinkLost()
 *  호출하는 곳 : BtHost_Event(), BtHost_Stop()
 *  호출하는 함수 : ReleaseKeys(), PairEnd(), Reason()
 */
static void LinkLost( LINK* l, BYTE why )
{
    int d = l->iDevice;
    BOOL noted = l->bReadyNoted, pairing = l->bPairing;
    int k = ( int )( l - gs_link );
    if( gs_smp.step != SMP_IDLE && gs_smp.link == k ) gs_smp.step = SMP_IDLE;
    if( gs_gatt.step != GATT_IDLE && gs_gatt.link == k ) gs_gatt.step = GATT_IDLE;
    for( int i = 0, n = gs_outCount ; i < n ; i++ )         // its packets are gone with it
    {
        OUTPACKET o = gs_out[ gs_outHead ];
        gs_outHead = ( gs_outHead + 1 ) % OUTQ;
        gs_outCount--;
        if( o.wHandle != l->wHandle ) gs_out[ ( gs_outHead + gs_outCount++ ) % OUTQ ] = o;
    }
    l->bUsed = 0;
    if( d >= 0 )
    {
        g_stBt.vbConnected[ d ] = 0;
        if( noted )                                         // no key stays down
        {
            ReleaseKeys( d );
            if( g_stBt.vstDevice[ d ].bUsed ) gs_op->Note( BT_NOTE_LOST, &g_stBt.vstDevice[ d ] );
        }
        if( pairing && g_stBt.vstDevice[ d ].bReady == 0 ) { g_stBt.vstDevice[ d ].bUsed = 0; gs_op->Save(); }
    }
    if( pairing ) PairEnd( Reason( why ) );
}

/**
 *  새 연결의 자리 만들기
 *
 *  입력   : handle (WORD) - 연결 번호
 *           addr (const BYTE*) - 장치의 주소 (6바이트)
 *           le (BOOL) - 저전력(LE) 장치인가
 *           type (BYTE) - 주소의 종류 (0 = 고정, 1 = 임의)
 *  반환   : LINK* - 연결, 자리가 없으면 NULL
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event() → Connected() → NewLink()
 *  호출하는 곳 : Connected()
 *  호출하는 함수 : memset(), memcpy()
 */
static LINK* NewLink( WORD handle, const BYTE* addr, BOOL le, BYTE type )
{
    LINK* l = NULL;
    for( int i = 0 ; i < LINKS && l == NULL ; i++ ) if( gs_link[ i ].bUsed == 0 ) l = &gs_link[ i ];
    if( l == NULL ) return NULL;
    memset( l, 0, sizeof( *l ) );
    l->bUsed = 1; l->wHandle = handle; l->bLE = ( BYTE ) le; l->bAddrType = type; l->iDevice = -1; l->qwSince = gs_now;
    memcpy( l->vbAddr, addr, 6 );
    return l;
}

/**
 *  저전력 장치 찾기 멈추기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Tick() → StopLowScan()
 *  호출하는 곳 : StartLowScan(), Call(), BtHost_Scan(), BtHost_Tick()
 *  호출하는 함수 : Command()
 */
static void StopLowScan( void )
{
    BYTE p[ 2 ] = { 0, 0 };
    if( gs_leScan ) Command( 0x200C, p, 2 );
    gs_leScan = 0;
}

/**
 *  저전력 장치 찾기 시작하기
 *
 *  입력   : kind (BYTE) - 1 = 등록한 장치가 부르는지 듣기만, 2 = 새 장치 찾기
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Tick() → StartLowScan()
 *  호출하는 곳 : BtHost_Scan(), BtHost_Tick()
 *  호출하는 함수 : StopLowScan(), Command()
 */
static void StartLowScan( BYTE kind )
{
    BYTE p[ 7 ] = { ( BYTE )( kind == 2 ), 0x60, 0, 0x30, 0, 0, 0 }, on[ 2 ] = { 1, ( BYTE )( kind == 2 ) };     // half of the time
    if( gs_leScan == kind || g_stBt.bLE == FALSE ) return;
    StopLowScan();
    Command( 0x200B, p, 7 );
    Command( 0x200C, on, 2 );
    gs_leScan = kind;
}

/**
 *  장치에 연결 걸기
 *
 *  입력   : addr (const BYTE*) - 장치의 주소 (6바이트)
 *           le (BOOL) - 저전력(LE) 장치인가
 *           type (BYTE) - 주소의 종류 (0 = 고정, 1 = 임의)
 *           device (int) - 등록한 장치 번호, 새 장치면 -1
 *           pageMode (BYTE) - 부르는 방식 (클래식)
 *           clock (WORD) - 장치의 시계 (빨리 연결하는 데 쓴다)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Tick() → Call()
 *  호출하는 곳 : Advertising(), PairCall(), BtHost_Tick()
 *  호출하는 함수 : memcpy(), Wr16(), StopLowScan(), Command()
 */
static void Call( const BYTE* addr, BOOL le, BYTE type, int device, BYTE pageMode, WORD clock )
{
    gs_call.on = TRUE; gs_call.le = le; gs_call.canceled = FALSE; gs_call.device = device; gs_call.type = type; gs_call.since = gs_now;
    memcpy( gs_call.addr, addr, 6 );
    if( le )
    {
        BYTE p[ 25 ] = { 0x60, 0, 0x60, 0, 0, type };
        memcpy( p + 6, addr, 6 );
        p[ 12 ] = 0; Wr16( p + 13, 6 ); Wr16( p + 15, 12 ); Wr16( p + 17, 0 ); Wr16( p + 19, 300 );     // every 7.5 to 15 ms
        Wr16( p + 21, 0 ); Wr16( p + 23, 0 );
        StopLowScan();
        Command( 0x200D, p, 25 );
    }
    else
    {
        BYTE p[ 13 ];
        memcpy( p, addr, 6 );
        Wr16( p + 6, 0xCC18 ); p[ 8 ] = pageMode; p[ 9 ] = 0; Wr16( p + 10, clock ); p[ 12 ] = 1;
        Command( 0x0405, p, 13 );
    }
}

/**
 *  연결이 안 됐을 때의 일 (등록 중이면 한 번 더 건다)
 *
 *  입력   : why (BYTE) - 끊거나 실패한 까닭의 번호
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Tick() → CallFailed()
 *  호출하는 곳 : Connected(), CommandAnswer(), BtHost_Tick()
 *  호출하는 함수 : PairEnd(), Reason()
 */
static void CallFailed( BYTE why )
{
    if( gs_call.on == FALSE ) return;
    gs_call.on = FALSE;
    if( gs_pair.on && gs_call.device < 0 )
    {
        if( gs_pair.retry++ < 1 && why != 0x02 ) { gs_pair.since = 0; return; }      // once more
        PairEnd( Reason( why ) );
    }
}

/**
 *  연결됐을 때의 일
 *
 *  입력   : status (BYTE) - 결과 (0 = 성공)
 *           handle (WORD) - 연결 번호
 *           addr (const BYTE*) - 장치의 주소 (6바이트)
 *           le (BOOL) - 저전력(LE) 장치인가
 *           type (BYTE) - 주소의 종류 (0 = 고정, 1 = 임의)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event() → Connected()
 *  호출하는 곳 : LowEvent(), BtHost_Event()
 *  호출하는 함수 : Same(), IsOurs(), CallFailed(), NewLink(), Wr16(), Command(), FindDevice(), Hangup(), Authenticate(), Encrypt(), SmpStart()
 */
static void Connected( BYTE status, WORD handle, const BYTE* addr, BOOL le, BYTE type )
{
    BOOL ours = gs_call.on && gs_call.le == le && ( le || Same( gs_call.addr, addr, 6 ) );
    int device = ours ? gs_call.device : -1;
    BOOL pairing = ours && gs_pair.on && device < 0;
    if( device >= 0 && IsOurs( device ) == FALSE ) device = -1;      // removed in the meantime
    if( status ) { if( ours || le ) CallFailed( status ); return; }
    if( ours ) gs_call.on = FALSE;
    LINK* l = NewLink( handle, addr, le, type );
    if( l == NULL ) { BYTE p[ 3 ]; Wr16( p, handle ); p[ 2 ] = 0x13; Command( 0x0406, p, 3 ); return; }
    l->bMaster = ( BYTE ) ours;
    if( device < 0 ) device = FindDevice( addr, le );
    if( pairing ) { l->bPairing = 1; device = -1; g_stBt.iPairState = BT_PAIR_SECURE; }
    l->iDevice = device;
    if( device < 0 && l->bPairing == 0 ) { Hangup( l, 0x13 ); return; }
    if( le == FALSE ) { if( ours ) Authenticate( l ); }
    else if( device >= 0 ) { BTDEVICE* d = &g_stBt.vstDevice[ device ]; Encrypt( l, d->vbKey, d->wEdiv, d->vbRand ); }
    else SmpStart( l );
}

// ---------------------------------------------------------------------------------------------- searching

/**
 *  장치 종류 값에서 키보드인지 마우스인지 알아내기
 *
 *  입력   : c (DWORD) - 장치 종류 값
 *  반환   : BYTE - 0 기타 입력, 1 키보드, 2 마우스, 3 둘 다, 255 입력 장치가 아님
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event() → InquiryFound() → KindOfClass()
 *  호출하는 곳 : InquiryFound()
 */
static BYTE KindOfClass( DWORD c )                          // class of device
{
    // [비트] 비트 12~8 = 5면 입력 장치, 비트 6 = 키보드, 비트 7 = 마우스
    if( ( c >> 8 & 31 ) != 5 || ( c & 0xC0 ) == 0 ) return 255;     // the others are game pads and the like
    // [비트] 두 비트로 종류를 정한다
    return c & 0x40 ? ( c & 0x80 ? 3 : 1 ) : c & 0x80 ? 2 : 0;
}

/**
 *  찾은 장치의 이름 넣기 (넘치면 글자 중간에서 끊기지 않게 자른다)
 *
 *  입력   : f (BTFOUND*) - 찾은 장치
 *           p (const BYTE*) - 이름 (UTF-8)
 *           n (int) - 바이트 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event() → FoundName()
 *  호출하는 곳 : AdvertisingData(), BtHost_Event()
 */
static void FoundName( BTFOUND* f, const BYTE* p, int n )
{
    int k = 0;
    BOOL cut = n > ( int ) sizeof( f->vcName ) - 1;
    if( cut ) n = sizeof( f->vcName ) - 1;
    while( k < n && p[ k ] ) { f->vcName[ k ] = p[ k ] < 32 ? ' ' : ( char ) p[ k ]; k++; }
    if( cut )                                               // not half a letter
    {
        // [비트] 비트 7~6이 10인 바이트는 UTF-8 글자의 중간이다
        while( k > 0 && ( ( BYTE ) f->vcName[ k - 1 ] & 0xC0 ) == 0x80 ) k--;
        // [비트] 비트 7이 1이면 여러 바이트로 된 글자의 처음이다
        if( k > 0 && ( ( BYTE ) f->vcName[ k - 1 ] & 0x80 ) ) k--;
    }
    f->vcName[ k ] = '\0';
    if( k ) f->bNamed = 1;
}

/**
 *  찾은 장치 목록에서 자리 얻기
 *
 *  입력   : addr (const BYTE*) - 장치의 주소 (6바이트)
 *           le (BOOL) - 저전력(LE) 장치인가
 *           type (BYTE) - 주소의 종류 (0 = 고정, 1 = 임의)
 *  반환   : BTFOUND* - 자리, 꽉 찼으면 NULL
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event() → InquiryFound() → Found()
 *  호출하는 곳 : Advertising(), InquiryFound()
 *  호출하는 함수 : Same(), memset(), memcpy()
 */
static BTFOUND* Found( const BYTE* addr, BOOL le, BYTE type )
{
    for( int i = 0 ; i < g_stBt.iFound ; i++ ) if( g_stBt.vstFound[ i ].bLE == le && Same( g_stBt.vstFound[ i ].vbAddr, addr, 6 ) ) return &g_stBt.vstFound[ i ];
    if( g_stBt.iFound >= BT_FOUND ) return NULL;
    BTFOUND* f = &g_stBt.vstFound[ g_stBt.iFound++ ];
    memset( f, 0, sizeof( *f ) );
    memcpy( f->vbAddr, addr, 6 );
    f->bLE = ( BYTE ) le; f->bAddrType = type;
    return f;
}

/**
 *  장치가 알리는 정보 풀기 (서비스 번호, 생김새, 이름)
 *
 *  입력   : f (BTFOUND*) - 찾은 장치
 *           p (const BYTE*) - 데이터
 *           n (int) - 바이트 수
 *  출력   : hid (BOOL*) - 입력 장치면 TRUE를 넣는다
 *           look (int*) - 생김새 번호
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event() → InquiryFound() → AdvertisingData()
 *  호출하는 곳 : Advertising(), InquiryFound()
 *  호출하는 함수 : Rd16(), FoundName()
 */
static void AdvertisingData( BTFOUND* f, const BYTE* p, int n, BOOL* hid, int* look )
{
    for( int i = 0 ; i < n && p[ i ] && i + p[ i ] < n ; i += p[ i ] + 1 )
    {
        const BYTE* d = p + i + 2;
        int k = p[ i ] - 1, t = p[ i + 1 ];
        if( ( t == 2 || t == 3 ) && hid ) for( int j = 0 ; j + 1 < k ; j += 2 ) if( Rd16( d + j ) == 0x1812 ) *hid = TRUE;
        if( t == 0x19 && k >= 2 && look ) *look = Rd16( d );
        if( f && ( t == 9 || ( t == 8 && f->bNamed == 0 ) ) ) FoundName( f, d, k );
    }
}

/**
 *  저전력 장치의 알림 처리하기: 등록한 장치면 연결하고, 찾는 중이면 목록에 넣는다
 *
 *  입력   : p (const BYTE*) - 데이터
 *           n (int) - 바이트 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event() → LowEvent() → Advertising()
 *  호출하는 곳 : LowEvent()
 *  호출하는 함수 : IsOurs(), DeviceLink(), Same(), AddressOf(), Call(), AdvertisingData(), Found()
 */
static void Advertising( const BYTE* p, int n )
{
    int count = n > 0 ? p[ 0 ] : 0, at = 1;
    while( count-- > 0 && at + 9 <= n )
    {
        BYTE event = p[ at ], type = p[ at + 1 ];
        const BYTE *addr = p + at + 2, *data = p + at + 9;
        int len = p[ at + 8 ];
        if( at + 10 + len > n ) return;
        signed char rssi = ( signed char ) data[ len ];
        at += 10 + len;
        // A paired device is awake: connect
        if( event <= 1 && gs_call.on == FALSE && gs_pair.on == FALSE )
            for( int i = 0 ; i < BT_DEVICES ; i++ )
            {
                BTDEVICE* d = &g_stBt.vstDevice[ i ];
                if( IsOurs( i ) == FALSE || d->bLE == 0 || DeviceLink( i ) || ( gs_forgot[ i ] && gs_now - gs_forgot[ i ] < 30000 ) ) continue;
                // [비트] 등록한 주소와 같거나, 신원 키로 풀리는 임의 주소면 연결한다
                if( Same( d->vbAddr, addr, 6 ) || ( type == 1 && d->bHasIrk && AddressOf( d->vbIrk, addr ) ) ) { Call( addr, TRUE, type & 1, i, 0, 0 ); return; }
            }
        if( gs_leScan != 2 || type > 1 ) continue;
        BOOL hid = FALSE;
        int look = 0;
        BTFOUND* f = NULL;
        AdvertisingData( NULL, data, len, &hid, &look );
        for( int i = 0 ; i < g_stBt.iFound ; i++ ) if( g_stBt.vstFound[ i ].bLE && Same( g_stBt.vstFound[ i ].vbAddr, addr, 6 ) ) f = &g_stBt.vstFound[ i ];
        if( f == NULL && ( hid || ( look >= 0x3C0 && look <= 0x3C2 ) ) && look != 0x3C3 && look != 0x3C4 && event != 4 ) f = Found( addr, TRUE, type );
        if( f == NULL ) continue;
        if( look == 0x3C1 ) f->bKind = 1;
        if( look == 0x3C2 ) f->bKind = 2;
        f->cRssi = rssi;
        AdvertisingData( f, data, len, NULL, NULL );
    }
}

/**
 *  클래식 장치를 찾았을 때 목록에 넣기
 *
 *  입력   : addr (const BYTE*) - 장치의 주소 (6바이트)
 *           pageMode (BYTE) - 부르는 방식
 *           cls (const BYTE*) - 장치 종류 (3바이트)
 *           clock (WORD) - 장치의 시계
 *           rssi (signed char) - 신호 세기 (dBm)
 *           eir (const BYTE*) - 이름 등이 든 정보 (없으면 NULL)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event() → InquiryFound()
 *  호출하는 곳 : BtHost_Event()
 *  호출하는 함수 : KindOfClass(), Found(), AdvertisingData()
 */
static void InquiryFound( const BYTE* addr, BYTE pageMode, const BYTE* cls, WORD clock, signed char rssi, const BYTE* eir )
{
    // [비트] 세 바이트를 합친다
    BYTE kind = KindOfClass( cls[ 0 ] | cls[ 1 ] << 8 | ( DWORD ) cls[ 2 ] << 16 );
    if( kind == 255 ) return;
    BTFOUND* f = Found( addr, FALSE, 0 );
    if( f == NULL ) return;
    // [비트] 비트 15 = 시계 값이 있다
    f->bPageMode = pageMode; f->bKind = kind; f->wClock = ( WORD )( clock | 0x8000 ); f->cRssi = rssi;
    if( eir ) AdvertisingData( f, eir, 240, NULL, NULL );
}

/**
 *  이름을 알리지 않은 다음 장치에 이름 물어보기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event() → AskName()
 *  호출하는 곳 : CommandAnswer(), BtHost_Event()
 *  호출하는 함수 : memcpy(), Wr16(), Command()
 */
static void AskName( void )                                 // of the next device that did not tell it
{
    for( int i = 0 ; i < g_stBt.iFound ; i++ )
    {
        BTFOUND* f = &g_stBt.vstFound[ i ];
        BYTE p[ 10 ];
        if( f->bLE || f->bNamed || f->bAsked ) continue;
        f->bAsked = 1;
        gs_scan.naming = i + 1;
        memcpy( p, f->vbAddr, 6 );
        p[ 6 ] = f->bPageMode; p[ 7 ] = 0; Wr16( p + 8, f->wClock );
        Command( 0x0419, p, 10 );
        return;
    }
    gs_scan.naming = 0;
}

/**
 *  클래식 장치 찾기 멈추기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → DoRequests() → BtHost_Scan() → StopInquiry()
 *  호출하는 곳 : BtHost_Scan()
 *  호출하는 함수 : Command()
 */
static void StopInquiry( void )
{
    if( gs_scan.inquiry ) Command( 0x0402, NULL, 0 );
    gs_scan.inquiry = FALSE;
}

/**
 *  장치 찾기 켜고 끄기 (설정 창)
 *
 *  입력   : bOn (BOOL) - TRUE면 찾기 시작
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → DoRequests() → BtHost_Scan()
 *  호출하는 곳 : BtHost_Pair(), BtHost_Tick(), DoRequests()
 *  호출하는 함수 : StopInquiry(), StopLowScan(), Command(), StartLowScan()
 */
void BtHost_Scan( BOOL bOn )
{
    if( g_stBt.iState != BT_READY || gs_pair.on ) return;
    if( bOn == FALSE ) { StopInquiry(); gs_scan.want = FALSE; g_stBt.bScanning = FALSE; StopLowScan(); return; }
    if( g_stBt.bScanning ) return;
    static const BYTE q[ 5 ] = { 0x33, 0x8B, 0x9E, 10, 0 };        // 12.8 seconds
    g_stBt.iFound = 0;
    g_stBt.bScanning = TRUE;
    g_stBt.iPairState = BT_PAIR_NONE;
    gs_scan.want = TRUE; gs_scan.since = gs_now; gs_scan.naming = 0; gs_scan.inquiry = TRUE;
    Command( 0x0401, q, 5 );
    StartLowScan( 2 );
}

// ---------------------------------------------------------------------------------------------- the user

/**
 *  등록할 장치에 연결 걸기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Tick() → PairCall()
 *  호출하는 곳 : BtHost_Tick()
 *  호출하는 함수 : Call()
 */
static void PairCall( void )
{
    gs_pair.since = gs_now;
    g_stBt.iPairState = BT_PAIR_CONNECT;
    Call( gs_pair.who.vbAddr, gs_pair.who.bLE, gs_pair.who.bAddrType, -1, gs_pair.who.bPageMode, gs_pair.who.wClock );
}

/**
 *  찾은 장치 등록 시작하기 (설정 창)
 *
 *  입력   : i (int) - 찾은 장치 번호
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → DoRequests() → BtHost_Pair()
 *  호출하는 곳 : DoRequests()
 *  호출하는 함수 : BtHost_Scan(), Command(), memset(), Copy(), FindDevice(), DeviceLink(), Hangup()
 */
void BtHost_Pair( int i )
{
    if( g_stBt.iState != BT_READY || gs_pair.on || i < 0 || i >= g_stBt.iFound ) return;
    BTFOUND who = g_stBt.vstFound[ i ];
    BtHost_Scan( FALSE );
    if( gs_call.on && gs_call.canceled == FALSE ) { gs_call.canceled = TRUE; if( gs_call.le ) Command( 0x200E, NULL, 0 ); else Command( 0x0408, gs_call.addr, 6 ); }
    memset( &gs_pair, 0, sizeof( gs_pair ) );
    gs_pair.on = TRUE;
    gs_pair.who = who;
    Copy( g_stBt.vcPairName, who.vcName[ 0 ] ? who.vcName : "이름 없는 기기", sizeof( g_stBt.vcPairName ) );
    g_stBt.vcError[ 0 ] = g_stBt.vcPasskey[ 0 ] = '\0';
    g_stBt.iPairState = BT_PAIR_CONNECT;
    // Pairing again: the old key is of no use any more
    int d = FindDevice( who.vbAddr, who.bLE );
    LINK* l = d >= 0 ? DeviceLink( d ) : NULL;
    if( l ) Hangup( l, 0x13 );
}

/**
 *  등록 취소하기 (설정 창)
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → DoRequests() → BtHost_CancelPair()
 *  호출하는 곳 : DoRequests()
 *  호출하는 함수 : PairEnd(), Command(), PairFail()
 */
void BtHost_CancelPair( void )
{
    if( gs_pair.on == FALSE ) { g_stBt.iPairState = BT_PAIR_NONE; return; }
    PairEnd( "취소했습니다." );
    if( gs_call.on && gs_call.device < 0 && gs_call.canceled == FALSE ) { gs_call.canceled = TRUE; if( gs_call.le ) Command( 0x200E, NULL, 0 ); else Command( 0x0408, gs_call.addr, 6 ); }
    for( int i = 0 ; i < LINKS ; i++ ) if( gs_link[ i ].bUsed && gs_link[ i ].bPairing ) PairFail( &gs_link[ i ], NULL );
}

/**
 *  등록한 장치에 바로 연결해 보게 하기 (설정 창)
 *
 *  입력   : d (int) - 등록한 장치 번호
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → DoRequests() → BtHost_Connect()
 *  호출하는 곳 : DoRequests()
 *  호출하는 함수 : IsOurs(), DeviceLink()
 */
void BtHost_Connect( int d )
{
    if( g_stBt.iState != BT_READY || d < 0 || d >= BT_DEVICES || IsOurs( d ) == FALSE || DeviceLink( d ) ) return;
    if( g_stBt.vstDevice[ d ].bLE == 0 ) gs_tried[ d ] = 0;       // Low Energy devices are found when they wake up
}

/**
 *  등록한 클래식 장치가 있으면 부르는 소리를 듣게 하기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event() → PageScan()
 *  호출하는 곳 : BtHost_Remove(), StartAnswer(), BtHost_Event()
 *  호출하는 함수 : IsOurs(), Command()
 */
static void PageScan( void )                                // paired devices may call us
{
    BYTE on = 0;
    for( int i = 0 ; i < BT_DEVICES ; i++ ) if( IsOurs( i ) && g_stBt.vstDevice[ i ].bLE == 0 ) on = 2;
    Command( 0x0C1A, &on, 1 );
}

/**
 *  등록한 장치 지우기 (설정 창)
 *
 *  입력   : d (int) - 등록한 장치 번호
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → DoRequests() → BtHost_Remove()
 *  호출하는 곳 : Packet(), DoRequests()
 *  호출하는 함수 : DeviceLink(), memset(), Send(), Hangup(), ReleaseKeys(), PageScan()
 */
void BtHost_Remove( int d )
{
    if( d < 0 || d >= BT_DEVICES || g_stBt.vstDevice[ d ].bUsed == 0 ) return;
    LINK* l = DeviceLink( d );
    g_stBt.vstDevice[ d ].bUsed = 0;
    memset( g_stBt.vstDevice[ d ].vbKey, 0, 16 );
    if( l )
    {
        BYTE unplug = 0x15;                                 // classic: the device forgets us too
        if( l->bLE == 0 && l->vstCh[ CH_CTRL ].bState == CH_OPEN ) Send( l, l->vstCh[ CH_CTRL ].wRemote, &unplug, 1 );
        Hangup( l, 0x13 );
        if( l->bReadyNoted && gs_op ) ReleaseKeys( d );
        l->iDevice = -1;                                    // its place may be taken before the connection ends
        l->bKeyWait = 0;
        g_stBt.vbConnected[ d ] = 0;
    }
    if( g_stBt.iState == BT_READY ) PageScan();
    if( gs_op ) gs_op->Save();
}

/**
 *  연결된 키보드의 불 맞추기
 *
 *  입력   : bLamps (BYTE) - 비트 0 Num, 1 Caps, 2 Scroll
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_SetLamps()
 *  호출하는 곳 : LinkReady(), Bluetooth_Task()
 *  호출하는 함수 : Hid_Lamps(), Wr16(), Send()
 */
void BtHost_SetLamps( BYTE bLamps )
{
    gs_lamps = bLamps;
    if( g_stBt.iState != BT_READY ) return;
    for( int i = 0 ; i < LINKS ; i++ )
    {
        LINK* l = &gs_link[ i ];
        BYTE p[ 40 ], id = 0;
        if( l->bUsed == 0 || l->bReadyNoted == 0 || l->iDevice < 0 ) continue;
        BTDEVICE* d = &g_stBt.vstDevice[ l->iDevice ];
        if( l->bLE )
        {
            int n = d->wLamps ? Hid_Lamps( &gs_map[ l->iDevice ], d->bLampsService, &id, bLamps, p + 3, 32 ) : 0;
            if( n == 0 ) continue;
            p[ 0 ] = 0x52; Wr16( p + 1, d->wLamps );
            Send( l, 4, p, n + 3 );
        }
        else if( l->vstCh[ CH_INTR ].bState == CH_OPEN )
        {
            int n = Hid_Lamps( &gs_map[ l->iDevice ], 0, &id, bLamps, p + 2, 32 );
            if( n == 0 ) continue;
            p[ 0 ] = 0xA2;
            if( gs_map[ l->iDevice ].vbHasID[ 0 ] ) { p[ 1 ] = id; n++; } else for( int k = 0 ; k < n ; k++ ) p[ 1 + k ] = p[ 2 + k ];
            Send( l, l->vstCh[ CH_INTR ].wRemote, p, n + 1 );
        }
    }
}

// ---------------------------------------------------------------------------------------------- events of the adapter

/**
 *  어댑터를 쓸 수 없다고 표시하기
 *
 *  입력   : t (const char*) - 까닭
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Tick() → Fail()
 *  호출하는 곳 : StartAnswer(), BtHost_Tick()
 *  호출하는 함수 : Log()
 */
static void Fail( const char* t ) { Log( t ); g_stBt.iState = BT_FAILED; }

/**
 *  시작하는 동안 온 답 처리하기: 능력에 따라 다음 명령을 보낸다
 *
 *  입력   : op (WORD) - 명령 번호
 *           status (BYTE) - 결과 (0 = 성공)
 *           p (const BYTE*) - 데이터
 *           n (int) - 바이트 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event() → CommandAnswer() → StartAnswer()
 *  호출하는 곳 : CommandAnswer()
 *  호출하는 함수 : Fail(), Command(), memcpy(), Rd16(), memset(), Copy(), IsOurs(), UseMaps(), PageScan(), Log()
 */
static void StartAnswer( WORD op, BYTE status, const BYTE* p, int n )
{
    static const BYTE mask[ 8 ] = { 0xFF, 0xFF, 0xFB, 0xFF, 0x07, 0xF8, 0xBF, 0x3D }, maskLE[ 8 ] = { 0x9F, 0x01 }, one = 1, two = 2;
    if( op == 0x0C03 )
    {
        if( status ) { Fail( "adapter does not reset" ); return; }
        Command( 0x1009, NULL, 0 ); Command( 0x1005, NULL, 0 ); Command( 0x1002, NULL, 0 ); Command( 0x1003, NULL, 0 );
    }
    else if( op == 0x1009 && status == 0 && n >= 6 ) memcpy( g_stBt.vbLocal, p, 6 );
    else if( op == 0x1005 && status == 0 && n >= 7 ) { gs_mtu = Rd16( p ); gs_free = Rd16( p + 3 ); }
    // [비트] 비트 1과 2가 모두 1이면 어댑터가 새 등록 방식의 계산을 해 준다
    else if( op == 0x1002 && status == 0 && n >= 35 ) gs_ecc = ( p[ 34 ] & 6 ) == 6;
    else if( op == 0x1003 )
    {
        static const BYTE cls[ 3 ] = { 0x0C, 0x01, 0x00 }, policy[ 2 ] = { 5, 0 }, host[ 2 ] = { 1, 0 };
        BYTE name[ 248 ];
        // [비트] 비트 6 = 저전력(LE)을 할 수 있다
        g_stBt.bLE = status == 0 && n >= 8 && ( p[ 4 ] & 0x40 );
        // [비트] 비트 3 = 간편 등록을 할 수 있다
        gs_ssp = status == 0 && n >= 8 && ( p[ 6 ] & 8 );
        memset( name, 0, sizeof( name ) );
        Copy( ( char* ) name, "JG OS", 16 );
        Command( 0x0C01, mask, 8 );
        if( gs_ssp ) { Command( 0x0C56, &one, 1 ); Command( 0x0C45, &two, 1 ); }
        Command( 0x0C24, cls, 3 ); Command( 0x0C13, name, 248 ); Command( 0x080F, policy, 2 );
        if( g_stBt.bLE ) { Command( 0x0C6D, host, 2 ); Command( 0x2001, maskLE, 8 ); Command( 0x2002, NULL, 0 ); }
        else Command( 0x1009, NULL, 0 );
        gs_started = TRUE;                                  // the last command of the start is on its way
        return;
    }
    if( op == 0x2002 && status == 0 && n >= 3 ) { gs_mtuLE = Rd16( p ); gs_freeLE = p[ 2 ]; if( gs_mtuLE == 0 || gs_freeLE == 0 ) { gs_mtuLE = 0; gs_shareLE = TRUE; } }
    if( gs_started && ( op == 0x2002 || op == 0x1009 ) && g_stBt.iState == BT_STARTING )
    {
        if( gs_mtu < 20 ) { gs_mtu = 27; gs_free = 1; }
        g_stBt.iState = BT_READY;
        for( int i = 0 ; i < BT_DEVICES ; i++ ) if( IsOurs( i ) ) UseMaps( i );
        PageScan();
        Log( gs_ecc ? "adapter ready (LE secure connections)" : g_stBt.bLE ? "adapter ready (LE)" : "adapter ready (classic only)" );
    }
}

/**
 *  명령의 답 처리하기
 *
 *  입력   : op (WORD) - 명령 번호
 *           status (BYTE) - 결과 (0 = 성공)
 *           p (const BYTE*) - 데이터
 *           n (int) - 바이트 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event() → CommandAnswer()
 *  호출하는 곳 : BtHost_Event()
 *  호출하는 함수 : StartAnswer(), LogHex(), CallFailed(), AskName(), SmpFail()
 */
static void CommandAnswer( WORD op, BYTE status, const BYTE* p, int n )
{
    if( g_stBt.iState == BT_STARTING ) StartAnswer( op, status, p, n );
    if( status == 0 ) return;
    // [비트] 명령 번호를 8비트 위로 올리고 결과를 붙인다
    LogHex( "command refused: ", ( DWORD ) op << 8 | status );
    if( op == 0x0405 || op == 0x200D ) CallFailed( status );
    else if( op == 0x0401 ) gs_scan.inquiry = FALSE;
    else if( op == 0x0419 ) AskName();
    else if( op == 0x200C ) gs_leScan = 0;
    else if( op == 0x200E && gs_call.on && gs_call.le ) CallFailed( 0x02 );
    else if( op == 0x0408 && gs_call.on && !gs_call.le ) CallFailed( 0x02 );
    else if( ( op == 0x2025 || op == 0x2026 ) && gs_smp.step != SMP_IDLE ) SmpFail( 8, "어댑터가 암호를 만들지 못했습니다." );
}

/**
 *  확인이나 암호화에 실패했을 때의 일 (장치가 우리를 잊었으면 알린다)
 *
 *  입력   : l (LINK*) - 연결
 *           status (BYTE) - 결과 (0 = 성공)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event() → SecurityFailed()
 *  호출하는 곳 : BtHost_Event()
 *  호출하는 함수 : PairFail(), Reason()
 */
static void SecurityFailed( LINK* l, BYTE status )
{
    BTDEVICE* d = l->iDevice >= 0 ? &g_stBt.vstDevice[ l->iDevice ] : NULL;
    if( d && l->bPairing == 0 && ( status == 0x06 || status == 0x05 || status == 0x3D ) )
    {
        if( gs_forgot[ l->iDevice ] == 0 ) gs_op->Note( BT_NOTE_FORGOTTEN, d );
        gs_forgot[ l->iDevice ] = gs_now;                   // not again and again
    }
    PairFail( l, Reason( status ) );
}

/**
 *  주소가 앞에 붙는 답 보내기
 *
 *  입력   : op (WORD) - 명령 번호
 *           addr (const BYTE*) - 장치의 주소 (6바이트)
 *           more (const void*) - 주소 뒤에 붙일 내용
 *           n (int) - 바이트 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event() → ReplyAddress()
 *  호출하는 곳 : BtHost_Event()
 *  호출하는 함수 : memcpy(), Command()
 */
static void ReplyAddress( WORD op, const BYTE* addr, const void* more, int n )
{
    BYTE p[ 40 ];
    memcpy( p, addr, 6 );
    if( n ) memcpy( p + 6, more, n );
    Command( op, p, 6 + n );
}

/**
 *  저전력 장치의 이벤트 처리하기
 *
 *  입력   : p (const BYTE*) - 데이터
 *           n (int) - 바이트 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event() → LowEvent()
 *  호출하는 곳 : BtHost_Event()
 *  호출하는 함수 : Connected(), Rd16(), Advertising(), Command(), SmpFail(), Turn(), memcpy(), Send(), ScKeys(), ScCheck()
 */
static void LowEvent( const BYTE* p, int n )
{
    if( n < 1 ) return;
    // [비트] 비트 11~0 = 연결 번호
    if( p[ 0 ] == 1 && n >= 19 ) Connected( p[ 1 ], ( WORD )( Rd16( p + 2 ) & 0xFFF ), p + 6, TRUE, p[ 5 ] );
    else if( p[ 0 ] == 2 ) Advertising( p + 1, n - 1 );
    else if( p[ 0 ] == 5 && n >= 13 ) Command( 0x201B, p + 1, 2 );      // we are never the one who is asked for a key
    else if( p[ 0 ] == 8 && n >= 66 && gs_smp.step == SMP_KEYS )
    {
        BYTE k[ 65 ] = { 12 };
        if( p[ 1 ] ) { SmpFail( 8, "어댑터가 암호를 만들지 못했습니다." ); return; }
        Turn( gs_smp.pka, p + 2, 32 ); Turn( gs_smp.pka + 32, p + 34, 32 );
        gs_smp.havePka = TRUE;
        memcpy( k + 1, p + 2, 64 );
        Send( &gs_link[ gs_smp.link ], 6, k, 65 );
        ScKeys();
    }
    else if( p[ 0 ] == 9 && n >= 34 && gs_smp.step != SMP_IDLE )
    {
        if( p[ 1 ] ) { SmpFail( 0x0B, "기기의 등록 방식이 올바르지 않습니다." ); return; }
        Turn( gs_smp.dh, p + 2, 32 );
        gs_smp.haveDh = TRUE;
        ScCheck();
    }
}

/**
 *  어댑터의 이벤트 처리하기 (Bluetooth.c에서 부른다)
 *
 *  입력   : p (const BYTE*) - 데이터
 *           n (int) - 바이트 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Event()
 *  호출하는 곳 : Bluetooth_Task()
 *  호출하는 함수 : AskName(), InquiryFound(), Rd16(), Connected(), FindDevice(), FindLinkAddr(), ReplyAddress(), FindLink(), LogHex(), LinkLost() 외 18개
 */
void BtHost_Event( const BYTE* p, int n )
{
    if( gs_op == NULL || n < 2 || p[ 1 ] > n - 2 ) return;
    BYTE code = p[ 0 ];
    n = p[ 1 ];
    p += 2;
    LINK* l;
    switch( code )
    {
    case 0x01:                                              // the search is over
        gs_scan.inquiry = FALSE;
        if( g_stBt.bScanning ) AskName();
        break;
    case 0x02:
        for( int i = 0 ; n >= 1 && i < p[ 0 ] && 1 + ( i + 1 ) * 14 <= n ; i++ ) { const BYTE* q = p + 1 + i * 14; InquiryFound( q, q[ 6 ], q + 9, Rd16( q + 12 ), 0, NULL ); }
        break;
    case 0x22:
        for( int i = 0 ; n >= 1 && i < p[ 0 ] && 1 + ( i + 1 ) * 14 <= n ; i++ ) { const BYTE* q = p + 1 + i * 14; InquiryFound( q, q[ 6 ], q + 8, Rd16( q + 11 ), ( signed char ) q[ 13 ], NULL ); }
        break;
    case 0x2F:
        if( n >= 255 ) InquiryFound( p + 1, p[ 7 ], p + 9, Rd16( p + 12 ), ( signed char ) p[ 14 ], p + 15 );
        break;
    case 0x03:
        // [비트] 비트 11~0 = 연결 번호
        if( n >= 11 ) Connected( p[ 0 ], ( WORD )( Rd16( p + 1 ) & 0xFFF ), p + 3, FALSE, 0 );
        break;
    case 0x04:                                              // a device calls
        if( n >= 10 )
        {
            int d = FindDevice( p, FALSE );
            BYTE role = 0, no = 0x0F;
            if( d >= 0 && p[ 9 ] == 1 && FindLinkAddr( p ) == NULL ) ReplyAddress( 0x0409, p, &role, 1 );
            else ReplyAddress( 0x040A, p, &no, 1 );
        }
        break;
    case 0x05:
        // [비트] 비트 11~0 = 연결 번호
        if( n >= 4 && p[ 0 ] == 0 && ( l = FindLink( ( WORD )( Rd16( p + 1 ) & 0xFFF ) ) ) != NULL )
        {
            LogHex( "disconnected, reason ", p[ 3 ] );
            LinkLost( l, p[ 3 ] );
        }
        break;
    case 0x06:                                              // the device proved who it is
        // [비트] 비트 11~0 = 연결 번호
        if( n >= 3 && ( l = FindLink( ( WORD )( Rd16( p + 1 ) & 0xFFF ) ) ) != NULL )
        {
            BYTE e[ 3 ];
            if( p[ 0 ] ) { SecurityFailed( l, p[ 0 ] ); break; }
            Wr16( e, l->wHandle ); e[ 2 ] = 1;
            if( l->bSecure == 0 ) Command( 0x0413, e, 3 );
        }
        break;
    case 0x07:
        if( n >= 7 && gs_scan.naming > 0 && gs_scan.naming <= g_stBt.iFound )
        {
            BTFOUND* f = &g_stBt.vstFound[ gs_scan.naming - 1 ];
            if( p[ 0 ] == 0 && Same( f->vbAddr, p + 1, 6 ) ) FoundName( f, p + 7, n - 7 );
            AskName();
        }
        break;
    case 0x08: case 0x30:
        // [비트] 비트 11~0 = 연결 번호
        if( n >= 3 && ( l = FindLink( ( WORD )( Rd16( p + 1 ) & 0xFFF ) ) ) != NULL )
        {
            if( p[ 0 ] || ( code == 0x08 && n >= 4 && p[ 3 ] == 0 ) ) { l->bSecure = 0; SecurityFailed( l, p[ 0 ] ); break; }
            if( l->bSecure ) break;
            if( l->bLE ) LowSecure( l ); else ClassicSecure( l );
        }
        break;
    case 0x0E:
        if( n >= 3 )
        {
            gs_cmdFails = 0;
            if( p[ 0 ] ) gs_cmdCredit = 1;
            if( Rd16( p + 1 ) ) CommandAnswer( Rd16( p + 1 ), n >= 4 ? p[ 3 ] : 0, p + 4, n - 4 );
            PumpCommands();
        }
        break;
    case 0x0F:
        if( n >= 4 )
        {
            gs_cmdFails = 0;
            if( p[ 1 ] ) gs_cmdCredit = 1;
            if( Rd16( p + 2 ) ) CommandAnswer( Rd16( p + 2 ), p[ 0 ], NULL, 0 );
            PumpCommands();
        }
        break;
    case 0x13:
        for( int i = 0 ; n >= 1 && i < p[ 0 ] && 1 + ( i + 1 ) * 4 <= n ; i++ )
        {
            // [비트] 비트 11~0 = 연결 번호
            l = FindLink( ( WORD )( Rd16( p + 1 + i * 4 ) & 0xFFF ) );
            if( l && l->bLE && gs_shareLE == FALSE ) gs_freeLE += Rd16( p + 3 + i * 4 );
            else gs_free += Rd16( p + 3 + i * 4 );
        }
        PumpData();
        break;
    case 0x16:                                              // old devices: a mouse has a fixed number, on a keyboard it is typed
        if( n >= 6 )
        {
            BYTE q[ 17 ];
            l = FindLinkAddr( p );
            memset( q, 0, sizeof( q ) );
            if( l == NULL || l->bPairing == 0 || gs_pair.on == FALSE ) { ReplyAddress( 0x040E, p, NULL, 0 ); break; }
            if( gs_pair.who.bKind == 1 || gs_pair.who.bKind == 3 )
            {
                SmpShowCode();
                gs_smp.passkey = FALSE;
                q[ 0 ] = 6;
                memcpy( q + 1, g_stBt.vcPasskey, 6 );
            }
            else { q[ 0 ] = 4; memcpy( q + 1, "0000", 4 ); }
            ReplyAddress( 0x040D, p, q, 17 );
        }
        break;
    case 0x17:
        if( n >= 6 )
        {
            int d = FindDevice( p, FALSE );
            l = FindLinkAddr( p );
            if( d >= 0 && ( l == NULL || l->bPairing == 0 ) ) ReplyAddress( 0x040B, p, g_stBt.vstDevice[ d ].vbKey, 16 );
            else ReplyAddress( 0x040C, p, NULL, 0 );
        }
        break;
    case 0x18:
        if( n >= 23 && ( l = FindLinkAddr( p ) ) != NULL && ( l->bPairing || l->iDevice >= 0 ) )
        {
            if( l->iDevice < 0 ) l->iDevice = NewDevice( p, FALSE, 0 );
            if( l->iDevice < 0 ) { PairFail( l, "더 등록할 수 없습니다. 쓰지 않는 기기를 지우세요." ); break; }
            memcpy( g_stBt.vstDevice[ l->iDevice ].vbKey, p + 6, 16 );
            g_stBt.vcPasskey[ 0 ] = '\0';
            gs_op->Save();
            PageScan();
        }
        break;
    case 0x31:
        if( n >= 6 )
        {
            l = FindLinkAddr( p );
            BYTE yes[ 3 ] = { 1, 0, ( BYTE )( gs_pair.who.bKind == 2 ? 2 : 3 ) }, no = 0x18;       // keyboards: protected by the number
            if( l && l->bPairing && gs_pair.on ) ReplyAddress( 0x042B, p, yes, 3 );
            else ReplyAddress( 0x0434, p, &no, 1 );
        }
        break;
    case 0x33:
        if( n >= 6 )
        {
            l = FindLinkAddr( p );
            ReplyAddress( l && l->bPairing && gs_pair.on ? 0x042C : 0x042D, p, NULL, 0 );
        }
        break;
    case 0x34: if( n >= 6 ) ReplyAddress( 0x042F, p, NULL, 0 ); break;      // it has no display either
    case 0x35: if( n >= 6 ) ReplyAddress( 0x0433, p, NULL, 0 ); break;
    case 0x3B:
        if( n >= 10 && gs_pair.on )
        {
            // [비트] 16비트 두 개를 합친 여섯 자리 숫자
            DWORD v = Rd16( p + 6 ) | ( DWORD ) Rd16( p + 8 ) << 16;
            for( int i = 5 ; i >= 0 ; i-- ) { g_stBt.vcPasskey[ i ] = ( char )( '0' + v % 10 ); v /= 10; }
            g_stBt.vcPasskey[ 6 ] = '\0';
            g_stBt.iPairState = BT_PAIR_TYPE;
        }
        break;
    case 0x36: g_stBt.vcPasskey[ 0 ] = '\0'; break;
    case 0x3E: LowEvent( p, n ); break;
    case 0x10: Log( "adapter reports a hardware error" ); g_stBt.iState = BT_FAILED; break;
    }
}

/**
 *  완성된 L2CAP 묶음을 채널에 맞는 함수로 넘기기
 *
 *  입력   : l (LINK*) - 연결
 *           cid (WORD) - 채널의 번호
 *           p (const BYTE*) - 데이터
 *           n (int) - 바이트 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Data() → Fragment() → Packet()
 *  호출하는 곳 : Fragment()
 *  호출하는 함수 : Attribute(), Signaling(), Smp(), SdpAnswer(), Report(), BtHost_Remove()
 */
static void Packet( LINK* l, WORD cid, const BYTE* p, int n )
{
    if( l->bLE )
    {
        if( cid == 4 ) Attribute( l, p, n );
        else if( cid == 5 ) Signaling( l, p, n );
        else if( cid == 6 ) Smp( l, p, n );
        return;
    }
    if( cid == 1 ) Signaling( l, p, n );
    else if( cid == 0x40 + CH_SDP && l->vstCh[ CH_SDP ].bState == CH_OPEN ) SdpAnswer( l, p, n );
    else if( cid == 0x40 + CH_INTR && l->vstCh[ CH_INTR ].bState == CH_OPEN && l->iDevice >= 0 && n >= 2 && p[ 0 ] == 0xA1 )
    {
        if( gs_map[ l->iDevice ].vbHasID[ 0 ] ) Report( l, 0, p[ 1 ], p + 2, n - 2 );
        else Report( l, 0, 0, p + 1, n - 1 );
    }
    else if( cid == 0x40 + CH_CTRL && n >= 1 && p[ 0 ] == 0x15 && l->iDevice >= 0 && l->bSecure ) BtHost_Remove( l->iDevice );      // it forgot us
}

/**
 *  조각으로 온 데이터를 모아 묶음 완성하기
 *
 *  입력   : p (const BYTE*) - 데이터
 *           n (int) - 바이트 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Data() → Fragment()
 *  호출하는 곳 : EarlyData(), BtHost_Data()
 *  호출하는 함수 : Rd16(), FindLink(), memcpy(), Packet()
 */
static void Fragment( const BYTE* p, int n )
{
    WORD h = Rd16( p );
    int len = Rd16( p + 2 );
    // [비트] 비트 11~0 = 연결 번호
    LINK* l = FindLink( ( WORD )( h & 0xFFF ) );
    if( l == NULL || len > n - 4 ) return;
    p += 4;
    // [비트] 비트 13~12가 1이면 이어지는 조각, 아니면 첫 조각
    if( ( h >> 12 & 3 ) != 1 )
    {
        l->iRx = l->iRxWant = 0;
        if( len < 4 ) return;
        l->iRxWant = Rd16( p ) + 4;
    }
    if( l->iRxWant == 0 || l->iRxWant > RXSIZE || l->iRx + len > l->iRxWant ) { l->iRx = l->iRxWant = 0; return; }
    memcpy( l->vbRx + l->iRx, p, len );
    l->iRx += len;
    if( l->iRx < l->iRxWant ) return;
    n = l->iRxWant - 4;
    l->iRx = l->iRxWant = 0;
    Packet( l, Rd16( l->vbRx + 2 ), l->vbRx + 4, n );
}

/**
 *  이벤트보다 먼저 온 데이터를 잠시 뒤에 처리하기
 *
 *  입력   : bAll (BOOL) - TRUE면 기다리지 않고 모두 처리한다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Data() → EarlyData()
 *  호출하는 곳 : BtHost_Data(), BtHost_Tick()
 *  호출하는 함수 : memcpy(), Fragment()
 */
static void EarlyData( BOOL bAll )
{
    while( gs_earlyCount > 0 && ( bAll || gs_now - gs_early[ 0 ].at >= 12 ) )
    {
        BYTE vb[ 700 ];
        int n = gs_early[ 0 ].len;
        memcpy( vb, gs_early[ 0 ].vb, n );
        gs_earlyCount--;
        for( int i = 0 ; i < gs_earlyCount ; i++ ) memcpy( &gs_early[ i ], &gs_early[ i + 1 ], sizeof( gs_early[ 0 ] ) );
        Fragment( vb, n );
    }
}

/**
 *  어댑터에서 온 데이터 처리하기 (Bluetooth.c에서 부른다)
 *
 *  기능   : USB에서는 연결 이벤트와 데이터가 다른 길로 와서 순서가 바뀔 수 있다. 모르는 연결의 데이터는 잠시 두었다가 처리한다
 *  입력   : p (const BYTE*) - 데이터
 *           n (int) - 바이트 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Data()
 *  호출하는 곳 : Bluetooth_Task()
 *  호출하는 함수 : FindLink(), Rd16(), EarlyData(), memcpy(), Fragment()
 */
void BtHost_Data( const BYTE* p, int n )
{
    if( gs_op == NULL || n < 4 ) return;
    // [비트] 비트 11~0 = 연결 번호
    LINK* l = FindLink( ( WORD )( Rd16( p ) & 0xFFF ) );
    if( gs_earlyCount || l == NULL || l->bSecure == 0 || gs_smp.step != SMP_IDLE )
    {
        if( gs_earlyCount >= EARLY || n > ( int ) sizeof( gs_early[ 0 ].vb ) ) EarlyData( TRUE );
        if( n <= ( int ) sizeof( gs_early[ 0 ].vb ) )
        {
            gs_early[ gs_earlyCount ].at = gs_now;
            gs_early[ gs_earlyCount ].len = ( WORD ) n;
            memcpy( gs_early[ gs_earlyCount++ ].vb, p, n );
            return;
        }
    }
    Fragment( p, n );
}

// ---------------------------------------------------------------------------------------------- start and time

/**
 *  블루투스 끝내기 (눌린 키를 떼고 모든 연결을 지운다)
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Stop()
 *  호출하는 곳 : BtHost_Start(), Bluetooth_Task()
 *  호출하는 함수 : LinkLost(), PairEnd()
 */
void BtHost_Stop( void )
{
    if( gs_op == NULL ) return;
    for( int i = 0 ; i < LINKS ; i++ ) if( gs_link[ i ].bUsed ) LinkLost( &gs_link[ i ], 0x08 );
    PairEnd( "블루투스 어댑터가 없어졌습니다." );
    g_stBt.bScanning = FALSE;
    g_stBt.iFound = 0;
    gs_op = NULL;
}

/**
 *  블루투스 시작하기 (어댑터를 처음 상태로 만드는 명령부터)
 *
 *  입력   : pstOps (const BTOPS*) - 바깥의 함수 표 (Bluetooth.c)
 *           qwNow (QWORD) - 지금 시각 (ms)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → StartAdapter() → BtHost_Start()
 *  호출하는 곳 : StartAdapter()
 *  호출하는 함수 : BtHost_Stop(), memset(), Command()
 */
void BtHost_Start( const BTOPS* pstOps, QWORD qwNow )
{
    BtHost_Stop();
    gs_op = pstOps;
    gs_now = qwNow;
    memset( gs_link, 0, sizeof( gs_link ) );
    memset( &gs_call, 0, sizeof( gs_call ) ); memset( &gs_scan, 0, sizeof( gs_scan ) ); memset( &gs_pair, 0, sizeof( gs_pair ) );
    memset( &gs_smp, 0, sizeof( gs_smp ) ); memset( &gs_gatt, 0, sizeof( gs_gatt ) );
    memset( gs_tried, 0, sizeof( gs_tried ) );
    memset( gs_forgot, 0, sizeof( gs_forgot ) );
    memset( g_stBt.vbConnected, 0, sizeof( g_stBt.vbConnected ) );
    memset( g_stBt.vcBattery, -1, sizeof( g_stBt.vcBattery ) );
    memset( g_stBt.vbLocal, 0, 6 );
    gs_cmdHead = gs_cmdCount = gs_cmdFails = gs_outHead = gs_outCount = gs_leScan = gs_earlyCount = 0;
    gs_mtu = gs_free = gs_mtuLE = gs_freeLE = 0;
    gs_shareLE = gs_ssp = gs_ecc = gs_started = FALSE;
    gs_leRetry = 0;
    gs_cmdCredit = 1;
    g_stBt.iState = BT_STARTING; g_stBt.bLE = FALSE; g_stBt.bScanning = FALSE; g_stBt.iFound = 0; g_stBt.iPairState = BT_PAIR_NONE;
    Command( 0x0C03, NULL, 0 );
}

/**
 *  시간에 따라 할 일: 응답 시간 초과, 등록 시간 초과, 등록한 장치 다시 연결
 *
 *  입력   : qwNow (QWORD) - 지금 시각 (ms)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_Tick()
 *  호출하는 곳 : Bluetooth_Task()
 *  호출하는 함수 : EarlyData(), Fail(), PumpCommands(), BtHost_Scan(), Command(), CallFailed(), Authenticate(), SmpFail(), KeysDone(), GattStart() 외 8개
 */
void BtHost_Tick( QWORD qwNow )
{
    if( gs_op == NULL ) return;
    gs_now = qwNow;
    EarlyData( FALSE );
    if( gs_cmdCredit == 0 && gs_now - gs_cmdSince > 4000 )          // an answer got lost
    {
        gs_cmdCredit = 1;
        if( ++gs_cmdFails >= 4 || g_stBt.iState == BT_STARTING ) { Fail( "adapter does not answer" ); return; }
        PumpCommands();
    }
    if( g_stBt.iState != BT_READY ) return;

    if( g_stBt.bScanning && gs_scan.inquiry == FALSE && gs_scan.naming == 0 && gs_now - gs_scan.since > 12000 ) BtHost_Scan( FALSE );
    if( g_stBt.bScanning && gs_now - gs_scan.since > 45000 ) BtHost_Scan( FALSE );

    if( gs_call.on && gs_now - gs_call.since > ( gs_call.device < 0 ? 12000 : 6000 ) )
    {
        if( gs_call.canceled == FALSE ) { gs_call.canceled = TRUE; gs_call.since = gs_now; if( gs_call.le ) Command( 0x200E, NULL, 0 ); else Command( 0x0408, gs_call.addr, 6 ); }
        else CallFailed( 0x04 );
    }

    for( int i = 0 ; i < LINKS ; i++ )
    {
        LINK* l = &gs_link[ i ];
        if( l->bUsed == 0 ) continue;
        if( l->bLE == 0 && l->bMaster == 0 && gs_now - l->qwSince > 700 ) Authenticate( l );       // it called and waits for us
        if( l->bKeyWait == 1 && gs_now > l->qwCheck )               // it does not send all keys that it promised
        {
            // [비트] 비트 0 = 아직 장기 키를 받지 못했다
            if( gs_smp.keys & 1 ) SmpFail( 8, "기기가 등록을 끝내지 않았습니다." ); else KeysDone( l );
        }
        if( l->bKeyWait == 2 && gs_gatt.step == GATT_IDLE ) { l->bKeyWait = 0; GattStart( l ); }
        if( l->bReadyNoted == 0 && gs_now - l->qwSince > ( l->bPairing ? 60000 : 20000 ) ) { l->qwSince = gs_now; PairFail( l, "기기가 등록을 끝내지 않았습니다." ); }
    }
    if( gs_gatt.step != GATT_IDLE && gs_now - gs_gatt.since > 10000 )
    {
        LINK* l = &gs_link[ gs_gatt.link ];
        gs_gatt.step = GATT_IDLE;
        if( l->bUsed && l->bReadyNoted == 0 ) PairFail( l, "기기가 대답하지 않습니다." );
    }

    if( gs_pair.on )
    {
        BOOL busy = gs_call.on;
        for( int i = 0 ; i < LINKS ; i++ )
            if( gs_link[ i ].bUsed && ( gs_link[ i ].bPairing || ( gs_link[ i ].iDevice >= 0 && gs_link[ i ].bLE == gs_pair.who.bLE && Same( gs_link[ i ].vbAddr, gs_pair.who.vbAddr, 6 ) ) ) ) busy = TRUE;
        if( busy == FALSE && gs_pair.since == 0 ) PairCall();
        return;
    }
    if( g_stBt.bScanning || gs_call.on ) return;

    // Paired devices that are not connected: call the classic ones once, wait for the others to wake up
    BOOL wait = FALSE;
    for( int i = 0 ; i < BT_DEVICES ; i++ )
    {
        BTDEVICE* d = &g_stBt.vstDevice[ i ];
        if( IsOurs( i ) == FALSE || DeviceLink( i ) ) continue;
        if( d->bLE ) { wait = TRUE; continue; }
        if( gs_tried[ i ] ) continue;
        gs_tried[ i ] = 1;
        StopLowScan();
        Call( d->vbAddr, FALSE, 0, i, 1, 0 );
        return;
    }
    if( wait == FALSE ) StopLowScan();
    else if( gs_leScan == 0 && gs_now - gs_leRetry > 500 ) { gs_leRetry = gs_now; StartLowScan( 1 ); }
}
