/**
 *  파일 : AcpiAml.c
 *
 *  전체 기능 : ACPI의 AML 해석기. 펌웨어(DSDT, SSDT)에 든 프로그램을 실행한다
 *    배터리, 밝기, 덮개, 절전처럼 기종마다 다른 기능은 PC 제조사가 AML이라는 바이트 코드로 넣어 둔다.
 *    AML_LoadTable()이 이름들의 트리를 만들고, AML_Evaluate()가 그 안의 값이나 함수를 실행한다
 *      - 임시 값은 1MB 영역(Arena)에 차례로 쌓고, 다음 실행을 시작할 때 한꺼번에 비운다
 *      - 끝나지 않는 프로그램을 막으려고 명령 200만 개, 10초, 호출 40단계로 제한한다
 *    동시에 한 태스크만 쓸 수 있다 (전원 태스크가 쓴다)
 *
 *  이 파일을 쓰는 곳 : Power.c
 */
#include "AcpiAml.h"
#include "AssemblyUtility.h"
#include "Utility.h"
#include "Task.h"
#include "DynamicMemory.h"
#include "PCI.h"

#define AML_ARENA       ( 1024 * 1024 )
#define AML_MAXDEPTH    40          // calls in calls
#define AML_MAXNEST     120         // expressions in expressions
#define AML_MAXSTEPS    2000000     // a program that never ends
#define AML_MAXTIME     10000       // ms
#define AML_MAXBUFFER   ( 256 * 1024 )

struct tagAmlNode
{
    char  vcName[ 4 ];
    BYTE  bType;
    BYTE  bSpace;               // region: address space
    BYTE  bArgs;                // method
    BYTE  b32;                  // method: integers of 32 bits
    BYTE  bAccess;              // field: 1, 2, 4 or 8 bytes
    BYTE  bUpdate;              // field: 0 = keep, 1 = write ones, 2 = write zeros
    struct tagAmlNode* pstParent;
    struct tagAmlNode* pstChild;
    struct tagAmlNode* pstNext;
    struct tagAmlNode* pstTemp; // chain of the names that a method creates
    AMLVALUE stValue;           // name; buffer field: reference to the first byte
    const BYTE* pbCode;         // method
    DWORD dwCode;
    QWORD qwOffset, qwLength;   // region: bytes, field: bits
    struct tagAmlNode* pstRegion;   // field: region or index register
    struct tagAmlNode* pstData;     // index field: data register, bank field: bank register
    QWORD qwBank;
    BYTE  bKind;                // field: 0 = plain, 1 = index, 2 = bank
};

typedef struct
{
    const BYTE* p;
    const BYTE* pbEnd;
    AMLNODE* pstScope;
    AMLVALUE vstLocal[ 8 ];
    AMLVALUE vstArg[ 7 ];
    AMLVALUE stReturn;
    AMLNODE* pstTemp;
    BOOL bLoad;                 // while a table is loaded: unknown names are normal
} AMLFRAME;

#define FLOW_NEXT       0
#define FLOW_BREAK      1
#define FLOW_CONTINUE   2
#define FLOW_RETURN     3
#define FLOW_ERROR      4

typedef struct
{
    BOOL bRoot;
    int iUp, iCount;
    const BYTE* pbSegment;
} AMLPATH;

typedef struct tagAmlFree { struct tagAmlFree* pstNext; } AMLFREE;

static AMLNODE gs_stRoot = { { '\\', '_', '_', '_' }, AMLN_SCOPE };
static BYTE* gs_pbArena = NULL;
static DWORD gs_dwArena = 0;
static AMLFREE* gs_pstFree = NULL;
static AML_NOTIFY gs_pfNotify = NULL;
static WORD gs_wECData = 0x62, gs_wECCommand = 0x66;
static int gs_iDepth = 0, gs_iNest = 0;
static DWORD gs_dwSteps = 0;
static QWORD gs_qwStart = 0;
static BOOL gs_b32 = FALSE;
static const char* gs_pcError = "";
static BYTE gs_bErrorOp = 0;

static int Term( AMLFRAME* f, AMLVALUE* pstOut );
static int Block( AMLFRAME* f, const BYTE* pbEnd );

/**
 *  실행 실패 기록하기
 *
 *  기능   : 첫 번째 원인만 남긴다
 *  입력   : pc (const char*) - 원인
 *  반환   : int - 항상 FLOW_ERROR
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Power_Task() → AML_EvaluateInt() → ToInt() → Fail()
 *  호출하는 곳 : Arena(), NewData(), Copy(), ReadField(), WriteField(), Resolve(), ToInt(), NewBytes() 외 10곳
 */
static int Fail( const char* pc )
{
    if( gs_pcError[ 0 ] == '\0' ) gs_pcError = pc;
    return FLOW_ERROR;
}

/**
 *  마지막 실패의 원인
 *
 *  입력   : 없음
 *  반환   : const char* - 원인을 적은 문자열. 실패가 없으면 빈 문자열
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Power_Task() → StartFirmware() → AML_LastError()
 *  호출하는 곳 : ApplyBrightness(), ReadBattery(), RunInit(), StartFirmware(), PollEC()
 */
const char* AML_LastError( void ) { return gs_pcError; }

// ----------------------------------------------------------------------------- memory
/**
 *  임시 영역에서 메모리 얻기
 *
 *  입력   : dwSize (DWORD) - 바이트 수
 *  반환   : void* - 0으로 채운 메모리, 모자라면 NULL
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) Power_Task() → StartFirmware() → AML_Evaluate() → Call() → Arena()
 *  호출하는 곳 : NewData(), ReadField(), NewBytes(), Call(), TermInner()
 *  호출하는 함수 : Fail(), memset()
 */
static void* Arena( DWORD dwSize )
{
    // [비트] 16의 배수로 올린다
    dwSize = ( dwSize + 15 ) & ~15U;
    if( gs_pbArena == NULL || dwSize > AML_ARENA - gs_dwArena ) { Fail( "memory" ); return NULL; }
    void* pv = gs_pbArena + gs_dwArena;
    gs_dwArena += dwSize;
    memset( pv, 0, dwSize );
    return pv;
}

/**
 *  값에 쓸 메모리 얻기
 *
 *  입력   : bHeap (BOOL) - TRUE면 트리와 함께 오래 남는 메모리, FALSE면 임시 영역
 *           dwSize (DWORD) - 바이트 수
 *  반환   : void* - 메모리, 모자라면 NULL
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) Power_Task() → StartFirmware() → AML_LoadTable() → Create() → NewData()
 *  호출하는 곳 : Copy(), Create()
 *  호출하는 함수 : Arena(), AllocateMemory(), Fail(), memset()
 */
static void* NewData( BOOL bHeap, DWORD dwSize )
{
    if( bHeap == FALSE ) return Arena( dwSize );
    BYTE* pb = ( BYTE* ) AllocateMemory( dwSize + sizeof( AMLFREE ) + 8 );
    if( pb == NULL ) { Fail( "memory" ); return NULL; }
    memset( pb, 0, dwSize + sizeof( AMLFREE ) + 8 );
    return pb + sizeof( AMLFREE );
}

/**
 *  오래 남는 메모리를 버릴 목록에 넣기
 *
 *  기능   : 실행 중인 프로그램이 아직 쓸 수 있어서 다음 실행을 시작할 때 실제로 푼다
 *  입력   : pv (void*) - NewData(TRUE)로 얻은 메모리
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → StartFirmware() → AML_LoadTable() → Create() → Drop() → DropData()
 *  호출하는 곳 : Drop(), Remove()
 */
static void DropData( void* pv )
{
    AMLFREE* pst = ( AMLFREE* )( ( BYTE* ) pv - sizeof( AMLFREE ) );
    pst->pstNext = gs_pstFree;
    gs_pstFree = pst;
}

/**
 *  값을 비우기
 *
 *  입력   : v (AMLVALUE*) - 비울 값. 패키지면 안의 값도 모두 비운다
 *  출력   : v (AMLVALUE*) - 비울 값. 패키지면 안의 값도 모두 비운다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) Power_Task() → StartFirmware() → AML_LoadTable() → Create() → Drop()
 *  호출하는 곳 : Copy(), Create(), Remove()
 *  호출하는 함수 : DropData(), memset()
 */
static void Drop( AMLVALUE* v )
{
    if( v->bHeap && v->u.pb && ( v->bType == AML_STR || v->bType == AML_BUF || v->bType == AML_PKG ) )
    {
        if( v->bType == AML_PKG )
            for( DWORD i = 0 ; i < v->dwLen ; i++ ) Drop( &v->u.pstElement[ i ] );
        DropData( v->u.pb );
    }
    BYTE bHeap = v->bHeap;
    memset( v, 0, sizeof( *v ) );
    v->bHeap = bHeap;
}

/**
 *  값을 복사하기 (문자열, 버퍼, 패키지는 내용까지)
 *
 *  입력   : d (AMLVALUE*) - 대상. 원래 값은 버린다
 *           s (const AMLVALUE*) - 원본
 *           iLevel (int) - 패키지 안의 단계 (12까지)
 *  출력   : d (AMLVALUE*) - 대상. 원래 값은 버린다
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → AML_LoadTable() → Block() → Term() → TermInner() → Copy()
 *  호출하는 곳 : StoreNode(), Store(), TermInner()
 *  호출하는 함수 : Fail(), NewData(), memcpy(), memset(), Drop()
 */
static BOOL Copy( AMLVALUE* d, const AMLVALUE* s, int iLevel )
{
    AMLVALUE n = *s;
    n.bHeap = d->bHeap;
    if( iLevel > 12 ) { Fail( "package depth" ); return FALSE; }
    if( s->bType == AML_STR || s->bType == AML_BUF )
    {
        if( ( n.u.pb = ( BYTE* ) NewData( n.bHeap, s->dwLen + 1 ) ) == NULL ) return FALSE;
        if( s->dwLen ) memcpy( n.u.pb, s->u.pb, s->dwLen );
    }
    else if( s->bType == AML_PKG )
    {
        if( ( n.u.pstElement = ( AMLVALUE* ) NewData( n.bHeap, ( s->dwLen + 1 ) * sizeof( AMLVALUE ) ) ) == NULL ) return FALSE;
        for( DWORD i = 0 ; i < s->dwLen ; i++ )
        {
            n.u.pstElement[ i ].bHeap = n.bHeap;
            if( Copy( &n.u.pstElement[ i ], &s->u.pstElement[ i ], iLevel + 1 ) == FALSE ) return FALSE;
        }
    }
    else if( ( s->bType == AML_REFVALUE || s->bType == AML_REFBYTE ) && n.bHeap )
    {
        // a reference into the memory of one call must not stay in the tree
        memset( &n, 0, sizeof( n ) );
        n.bHeap = 1;
    }
    Drop( d );
    *d = n;
    return TRUE;
}

/**
 *  정수 값 만들기
 *
 *  입력   : v (AMLVALUE*) - 결과 값
 *           q (QWORD) - 넣을 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Power_Task() → StartFirmware() → AML_Evaluate() → SetInt()
 *  호출하는 곳 : ReadField(), Resolve(), StoreNode(), Call(), Extended(), TermInner(), AML_Evaluate()
 *  호출하는 함수 : memset()
 */
static void SetInt( AMLVALUE* v, QWORD q )
{
    memset( v, 0, sizeof( *v ) );
    v->bType = AML_INT;
    // [비트] 32비트 표(ACPI 1.0)의 메서드면 아래 32비트만 쓴다
    v->qwInt = gs_b32 ? ( q & 0xFFFFFFFFULL ) : q;
}

// ----------------------------------------------------------------------------- tree
/**
 *  바로 아래에서 이름 찾기
 *
 *  입력   : pstParent (AMLNODE*) - 부모 노드
 *           pbName (const BYTE*) - 네 글자 이름
 *  반환   : AMLNODE* - 노드, 없으면 NULL
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Power_Task() → StartFirmware() → AML_HasID() → Child()
 *  호출하는 곳 : Lookup(), Create(), StaticInt(), AML_Find(), AML_HasID()
 */
static AMLNODE* Child( AMLNODE* pstParent, const BYTE* pbName )
{
    for( AMLNODE* n = pstParent->pstChild ; n ; n = n->pstNext )
        if( *( const DWORD* ) n->vcName == *( const DWORD* ) pbName ) return n;
    return NULL;
}

/**
 *  경로로 이름 찾기
 *
 *  기능   : 한 단계 이름은 지금 위치에서 없으면 위로 올라가며 찾는다 (ACPI의 규칙)
 *  입력   : pstScope (AMLNODE*) - 지금 위치
 *           p (const AMLPATH*) - ReadPath()로 읽은 경로
 *  반환   : AMLNODE* - 노드, 없으면 NULL
 *  콜스택 : 부트로더 → START → Main() → … → AML_LoadTable() → Block() → Term() → TermInner() → Lookup()
 *  호출하는 곳 : Target(), NamedNode(), Extended(), TermInner()
 *  호출하는 함수 : Child()
 */
static AMLNODE* Lookup( AMLNODE* pstScope, const AMLPATH* p )
{
    AMLNODE* n = p->bRoot ? &gs_stRoot : pstScope;
    for( int i = 0 ; i < p->iUp && n->pstParent ; i++ ) n = n->pstParent;
    if( p->iCount == 1 && !p->bRoot && p->iUp == 0 )
    {
        for( ; n ; n = n->pstParent )
        {
            AMLNODE* c = Child( n, p->pbSegment );
            if( c ) return c;
        }
        return NULL;
    }
    for( int i = 0 ; i < p->iCount && n ; i++ ) n = Child( n, p->pbSegment + i * 4 );
    return n;
}

/**
 *  코드에서 이름 경로 읽기
 *
 *  기능   : '\'(0x5C) = 맨 위부터, '^'(0x5E) = 한 단계 위, 0x2E = 이름 두 개, 0x2F = 이름 여러 개, 0x00 = 이름 없음
 *  입력   : f (AMLFRAME*) - 실행 중인 메서드의 상태 (읽을 위치, 지역 변수, 인자)
 *  출력   : p (AMLPATH*) - 경로
 *  반환   : BOOL - 올바르면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → AML_LoadTable() → Block() → Term() → TermInner() → ReadPath()
 *  호출하는 곳 : Target(), FieldList(), NamedNode(), Definition(), Extended(), TermInner()
 *  호출하는 함수 : memset()
 */
static BOOL ReadPath( AMLFRAME* f, AMLPATH* p )
{
    memset( p, 0, sizeof( *p ) );
    if( f->p < f->pbEnd && *f->p == 0x5C ) { p->bRoot = TRUE; f->p++; }
    while( f->p < f->pbEnd && *f->p == 0x5E ) { p->iUp++; f->p++; }
    if( f->p >= f->pbEnd ) return FALSE;
    if( *f->p == 0x00 ) { f->p++; return TRUE; }
    if( *f->p == 0x2E ) { f->p++; p->iCount = 2; }
    else if( *f->p == 0x2F )
    {
        if( f->p + 1 >= f->pbEnd ) return FALSE;
        p->iCount = f->p[ 1 ];
        f->p += 2;
    }
    else p->iCount = 1;
    p->pbSegment = f->p;
    if( f->pbEnd - f->p < p->iCount * 4 ) return FALSE;
    f->p += p->iCount * 4;
    return TRUE;
}

/**
 *  이름이 시작되는 바이트인가
 *
 *  입력   : b (BYTE) - 바이트
 *  반환   : BOOL - 이름의 시작이면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → AML_LoadTable() → Block() → Term() → TermInner() → IsNameStart()
 *  호출하는 곳 : Target(), FieldList(), Extended(), TermInner()
 */
static BOOL IsNameStart( BYTE b )
{
    return b == 0x5C || b == 0x5E || b == 0x2E || b == 0x2F || b == '_' || ( b >= 'A' && b <= 'Z' );
}

/**
 *  트리에 이름 만들기
 *
 *  기능   : 이미 있으면 장치와 범위는 그대로 쓰고, 나머지는 새 내용으로 바꾼다
 *  입력   : f (AMLFRAME*) - 실행 중인 메서드의 상태 (읽을 위치, 지역 변수, 인자)
 *           p (const AMLPATH*) - 만들 경로
 *           bType (BYTE) - 노드의 종류 (AMLN_...)
 *  반환   : AMLNODE* - 노드, 부모가 없거나 메모리가 모자라면 NULL
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Power_Task() → StartFirmware() → AML_LoadTable() → Create()
 *  호출하는 곳 : FieldList(), Definition(), Extended(), TermInner(), AML_LoadTable()
 *  호출하는 함수 : Child(), Drop(), memset(), NewData()
 */
static AMLNODE* Create( AMLFRAME* f, const AMLPATH* p, BYTE bType )
{
    AMLNODE* pstParent = p->bRoot ? &gs_stRoot : f->pstScope;
    for( int i = 0 ; i < p->iUp && pstParent->pstParent ; i++ ) pstParent = pstParent->pstParent;
    for( int i = 0 ; i < p->iCount - 1 && pstParent ; i++ ) pstParent = Child( pstParent, p->pbSegment + i * 4 );
    if( pstParent == NULL || p->iCount == 0 ) return NULL;
    const BYTE* pbName = p->pbSegment + ( p->iCount - 1 ) * 4;
    AMLNODE* n = Child( pstParent, pbName );
    if( n )
    {
        // The same name again: tables may be loaded twice, devices are opened again
        if( bType == AMLN_DEVICE || bType == AMLN_SCOPE ) return n;
        AMLNODE stKeep = *n;
        Drop( &n->stValue );
        memset( n, 0, sizeof( *n ) );
        *( DWORD* ) n->vcName = *( const DWORD* ) stKeep.vcName;
        n->pstParent = stKeep.pstParent;
        n->pstChild = stKeep.pstChild;
        n->pstNext = stKeep.pstNext;
        n->pstTemp = stKeep.pstTemp;
        n->bType = bType;
        n->stValue.bHeap = 1;
        return n;
    }
    n = ( AMLNODE* ) NewData( TRUE, sizeof( AMLNODE ) );
    if( n == NULL ) return NULL;
    *( DWORD* ) n->vcName = *( const DWORD* ) pbName;
    n->bType = bType;
    n->stValue.bHeap = 1;
    n->pstParent = pstParent;
    AMLNODE** pp = &pstParent->pstChild;
    while( *pp ) pp = &( *pp )->pstNext;
    *pp = n;
    if( f->bLoad == FALSE ) { n->pstTemp = f->pstTemp; f->pstTemp = n; }
    return n;
}

/**
 *  이름을 트리에서 없애기
 *
 *  기능   : 메서드가 끝날 때 그 안에서 만든 이름을 지운다
 *  입력   : n (AMLNODE*) - 이름 트리의 노드
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) Power_Task() → StartFirmware() → AML_Evaluate() → Call() → Remove()
 *  호출하는 곳 : Call()
 *  호출하는 함수 : Drop(), DropData()
 */
static void Remove( AMLNODE* n )
{
    while( n->pstChild ) { AMLNODE* c = n->pstChild; n->pstChild = c->pstNext; c->pstParent = NULL; }
    if( n->pstParent )
        for( AMLNODE** pp = &n->pstParent->pstChild ; *pp ; pp = &( *pp )->pstNext )
            if( *pp == n ) { *pp = n->pstNext; break; }
    Drop( &n->stValue );
    n->bType = AMLN_OTHER;
    DropData( n );
}

// ----------------------------------------------------------------------------- hardware
/**
 *  임베디드 컨트롤러의 상태를 기다리기
 *
 *  입력   : bBit (BYTE) - 볼 비트 (1 = 읽을 값 있음, 2 = 아직 처리 중)
 *           bSet (BOOL) - TRUE면 1이 될 때까지, FALSE면 0이 될 때까지
 *  반환   : BOOL - 시간 안에 되었으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Power_Task() → PollEC() → AML_ECTransfer() → ECWait()
 *  호출하는 곳 : AML_ECTransfer()
 *  호출하는 함수 : InPortByte, OutPortByte, Sleep()
 */
static BOOL ECWait( BYTE bBit, BOOL bSet )
{
    for( int i = 0 ; i < 1000 ; i++ )
    {
        // [비트] 상태 레지스터에서 볼 비트만 골라 원하는 값인지 비교한다
        if( ( ( InPortByte( gs_wECCommand ) & bBit ) != 0 ) == bSet ) return TRUE;
        if( i < 600 ) OutPortByte( 0x80, 0 );       // about 1 us
        else Sleep( 1 );
    }
    return FALSE;
}

/**
 *  임베디드 컨트롤러의 포트 정하기
 *
 *  입력   : wData (WORD) - 데이터 포트 (보통 0x62)
 *           wCommand (WORD) - 명령과 상태 포트 (보통 0x66)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Power_Task() → StartFirmware() → FindECPorts() → AML_SetEC()
 *  호출하는 곳 : FindECPorts()
 */
void AML_SetEC( WORD wData, WORD wCommand ) { gs_wECData = wData; gs_wECCommand = wCommand; }

/**
 *  임베디드 컨트롤러의 상태 읽기
 *
 *  입력   : 없음
 *  반환   : BYTE - 상태 값. 없는 장치(0xFF)면 0
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Power_Task() → PollEC() → AML_ECStatus()
 *  호출하는 곳 : PollEC()
 *  호출하는 함수 : InPortByte
 */
BYTE AML_ECStatus( void )
{
    BYTE b = InPortByte( gs_wECCommand );
    return b == 0xFF ? 0 : b;
}

/**
 *  임베디드 컨트롤러에 명령 보내기
 *
 *  기능   : 배터리, 온도, 키를 맡는 작은 칩이다. 0x80 = 읽기, 0x81 = 쓰기, 0x84 = 사건 번호 묻기
 *  입력   : bCommand (BYTE) - 명령
 *           iAddress (int) - 레지스터 번호, 없으면 -1
 *           iWrite (int) - 쓸 값, 없으면 -1
 *  출력   : pbRead (BYTE*) - 읽은 값, 필요 없으면 NULL
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Power_Task() → PollEC() → AML_ECTransfer()
 *  호출하는 곳 : RegionAccess(), PollEC()
 *  호출하는 함수 : InPortByte, OutPortByte, ECWait()
 */
BOOL AML_ECTransfer( BYTE bCommand, int iAddress, int iWrite, BYTE* pbRead )
{
    // [비트] 비트 0(읽을 값 있음)이 켜져 있으면 남은 값을 먼저 버린다
    for( int i = 0 ; i < 16 && ( InPortByte( gs_wECCommand ) & 1 ) ; i++ ) { InPortByte( gs_wECData ); OutPortByte( 0x80, 0 ); }
    if( !ECWait( 2, FALSE ) ) return FALSE;
    OutPortByte( gs_wECCommand, bCommand );
    if( !ECWait( 2, FALSE ) ) return FALSE;
    if( iAddress >= 0 ) { OutPortByte( gs_wECData, ( BYTE ) iAddress ); if( !ECWait( 2, FALSE ) ) return FALSE; }
    if( iWrite >= 0 ) { OutPortByte( gs_wECData, ( BYTE ) iWrite ); if( !ECWait( 2, FALSE ) ) return FALSE; }
    if( pbRead )
    {
        if( !ECWait( 1, TRUE ) ) return FALSE;
        *pbRead = InPortByte( gs_wECData );
    }
    return TRUE;
}

/**
 *  PCI 설정 공간 읽고 쓰기 (포트 0xCF8, 0xCFC)
 *
 *  입력   : dwBus (DWORD) - 버스 번호
 *           dwDevice (DWORD) - 장치 번호
 *           dwFunction (DWORD) - 기능 번호
 *           dwOffset (DWORD) - 레지스터 위치 (0~255)
 *           iSize (int) - 1, 2, 4 바이트
 *           pqw (QWORD*) - 읽은 값 또는 쓸 값
 *           bWrite (BOOL) - TRUE면 쓰기, FALSE면 읽기
 *  출력   : pqw (QWORD*) - 읽은 값 또는 쓸 값
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → ReadField() → FieldAccess() → UnitAccess() → RegionAccess() → ConfigAccess()
 *  호출하는 곳 : PciAddress(), RegionAccess()
 *  호출하는 함수 : SetInterruptFlag(), OutPortDWord, OutPortByte, OutPortWord, InPortByte, InPortWord, InPortDWord
 */
static BOOL ConfigAccess( DWORD dwBus, DWORD dwDevice, DWORD dwFunction, DWORD dwOffset, int iSize, QWORD* pqw, BOOL bWrite )
{
    if( dwOffset > 255 || dwBus > 255 ) return FALSE;
    BOOL bFlag = SetInterruptFlag( FALSE );
    // [비트] 사용(비트 31) + 버스 << 16 + 장치 << 11 + 기능 << 8 + 4의 배수로 맞춘 레지스터
    OutPortDWord( 0xCF8, 0x80000000U | ( dwBus << 16 ) | ( dwDevice << 11 ) | ( dwFunction << 8 ) | ( dwOffset & 0xFC ) );
    // [비트] 4바이트 안에서의 위치는 데이터 포트에 더한다
    WORD wPort = ( WORD )( 0xCFC + ( dwOffset & 3 ) );
    if( bWrite )
    {
        if( iSize == 1 ) OutPortByte( wPort, ( BYTE ) *pqw );
        else if( iSize == 2 ) OutPortWord( wPort, ( WORD ) *pqw );
        else OutPortDWord( 0xCFC, ( DWORD ) *pqw );
    }
    else *pqw = iSize == 1 ? InPortByte( wPort ) : iSize == 2 ? InPortWord( wPort ) : InPortDWord( 0xCFC );
    SetInterruptFlag( bFlag );
    return TRUE;
}

/**
 *  장치 아래의 이름이 정수로 정해져 있으면 읽기
 *
 *  기능   : 메서드는 실행하지 않는다
 *  입력   : n (AMLNODE*) - 이름 트리의 노드
 *           pcName (const char*) - 이름 (네 글자)
 *  출력   : pq (QWORD*) - 값
 *  반환   : BOOL - 읽었으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → FieldAccess() → UnitAccess() → RegionAccess() → PciAddress() → StaticInt()
 *  호출하는 곳 : PciAddress()
 *  호출하는 함수 : Child()
 */
static BOOL StaticInt( AMLNODE* n, const char* pcName, QWORD* pq )
{
    AMLNODE* c = Child( n, ( const BYTE* ) pcName );
    if( c == NULL || c->bType != AMLN_NAME || c->stValue.bType != AML_INT ) return FALSE;
    *pq = c->stValue.qwInt;
    return TRUE;
}

/**
 *  PCI 설정 영역이 가리키는 장치 찾기
 *
 *  기능   : PCI 루트까지 올라가며 _ADR(장치와 기능 번호)를 모으고, 브리지를 지날 때마다 그 아래 버스 번호를 읽는다
 *  입력   : pstRegion (AMLNODE*) - 영역 노드
 *  출력   : pdwBus (DWORD*) - 버스 번호
 *           pdwDevFn (DWORD*) - 장치 << 8 | 기능
 *  반환   : BOOL - 찾았으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → ReadField() → FieldAccess() → UnitAccess() → RegionAccess() → PciAddress()
 *  호출하는 곳 : RegionAccess()
 *  호출하는 함수 : AML_HasID(), StaticInt(), ConfigAccess()
 */
static BOOL PciAddress( AMLNODE* pstRegion, DWORD* pdwBus, DWORD* pdwDevFn )
{
    AMLNODE* vpst[ 8 ];
    int n = 0;
    QWORD q, qwBus = 0;
    for( AMLNODE* d = pstRegion->pstParent ; d && n < 8 ; d = d->pstParent )
    {
        if( d->bType != AMLN_DEVICE ) continue;
        if( AML_HasID( d, "PNP0A03" ) || AML_HasID( d, "PNP0A08" ) )
        {
            StaticInt( d, "_BBN", &qwBus );
            if( n == 0 ) { *pdwBus = ( DWORD ) qwBus; *pdwDevFn = 0; return TRUE; }
            break;
        }
        if( StaticInt( d, "_ADR", &q ) ) vpst[ n++ ] = d;
    }
    if( n == 0 ) return FALSE;
    while( n-- )
    {
        if( !StaticInt( vpst[ n ], "_ADR", &q ) ) return FALSE;
        *pdwBus = ( DWORD ) qwBus;
        // [비트] _ADR의 위 16비트 = 장치, 아래 16비트 = 기능
        *pdwDevFn = ( ( DWORD )( q >> 16 ) & 31 ) << 8 | ( ( DWORD ) q & 7 );
        if( n )
        {
            QWORD qwNext = 0;
            // [비트] 브리지 레지스터 0x19에 아래 버스 번호가 있다
            ConfigAccess( *pdwBus, *pdwDevFn >> 8, *pdwDevFn & 7, 0x19, 1, &qwNext, FALSE );
            if( qwNext == 0 || qwNext == 0xFF ) return FALSE;
            qwBus = qwNext;
        }
    }
    return TRUE;
}

/**
 *  하드웨어 영역 읽고 쓰기
 *
 *  기능   : 영역의 종류: 0 = 메모리, 1 = I/O 포트, 2 = PCI 설정, 3 = 임베디드 컨트롤러, 5 = CMOS
 *  입력   : r (AMLNODE*) - 영역 노드
 *           qwOffset (QWORD) - 영역 안의 위치
 *           iSize (int) - 1, 2, 4, 8 바이트
 *           pqw (QWORD*) - 읽은 값 또는 쓸 값
 *           bWrite (BOOL) - TRUE면 쓰기, FALSE면 읽기
 *  출력   : pqw (QWORD*) - 읽은 값 또는 쓸 값
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → Resolve() → ReadField() → FieldAccess() → UnitAccess() → RegionAccess()
 *  호출하는 곳 : UnitAccess()
 *  호출하는 함수 : pci_mapMMIO(), OutPortByte, OutPortWord, OutPortDWord, InPortByte, InPortWord, InPortDWord, PciAddress(), ConfigAccess(), AML_ECTransfer(), SetInterruptFlag()
 */
static BOOL RegionAccess( AMLNODE* r, QWORD qwOffset, int iSize, QWORD* pqw, BOOL bWrite )
{
    if( r == NULL || r->bType != AMLN_REGION ) return FALSE;
    if( qwOffset + iSize > r->qwLength ) return FALSE;
    QWORD a = r->qwOffset + qwOffset;
    if( bWrite == FALSE ) *pqw = 0;
    switch( r->bSpace )
    {
    case 0:     // memory
        if( a < 0x1000 ) return FALSE;
        pci_mapMMIO( ( uintptr_t ) a, 8 );
        if( bWrite )
        {
            if( iSize == 1 ) *( volatile BYTE* ) a = ( BYTE ) *pqw;
            else if( iSize == 2 ) *( volatile WORD* ) a = ( WORD ) *pqw;
            else if( iSize == 4 ) *( volatile DWORD* ) a = ( DWORD ) *pqw;
            else *( volatile QWORD* ) a = *pqw;
        }
        else *pqw = iSize == 1 ? *( volatile BYTE* ) a : iSize == 2 ? *( volatile WORD* ) a :
                    iSize == 4 ? *( volatile DWORD* ) a : *( volatile QWORD* ) a;
        return TRUE;
    case 1:     // ports
        if( a > 0xFFFF || iSize == 8 ) return FALSE;
        if( bWrite )
        {
            if( iSize == 1 ) OutPortByte( ( WORD ) a, ( BYTE ) *pqw );
            else if( iSize == 2 ) OutPortWord( ( WORD ) a, ( WORD ) *pqw );
            else OutPortDWord( ( WORD ) a, ( DWORD ) *pqw );
        }
        else *pqw = iSize == 1 ? InPortByte( ( WORD ) a ) : iSize == 2 ? InPortWord( ( WORD ) a ) : InPortDWord( ( WORD ) a );
        return TRUE;
    case 2:     // PCI configuration
    {
        DWORD dwBus, dwDevFn;
        if( iSize == 8 || !PciAddress( r, &dwBus, &dwDevFn ) ) return FALSE;
        // [비트] 묶어 둔 값에서 장치 번호와 기능 번호를 나눈다
        return ConfigAccess( dwBus, dwDevFn >> 8, dwDevFn & 7, ( DWORD ) a, iSize, pqw, bWrite );
    }
    case 3:     // embedded controller
        if( a + iSize > 256 ) return FALSE;
        for( int i = 0 ; i < iSize ; i++ )
        {
            BYTE b = 0;
            if( bWrite )
            {
                // [비트] 낮은 바이트부터 한 바이트씩 쓴다
                if( !AML_ECTransfer( 0x81, ( int ) a + i, ( BYTE )( *pqw >> ( i * 8 ) ), NULL ) ) return FALSE;
            }
            else
            {
                if( !AML_ECTransfer( 0x80, ( int ) a + i, -1, &b ) ) return FALSE;
                // [비트] 읽은 바이트를 제자리에 놓는다
                *pqw |= ( QWORD ) b << ( i * 8 );
            }
        }
        return TRUE;
    case 5:     // CMOS memory
    {
        if( a + iSize > 256 ) return FALSE;
        BOOL bFlag = SetInterruptFlag( FALSE );
        for( int i = 0 ; i < iSize ; i++ )
        {
            WORD wPort = a + i < 128 ? 0x70 : 0x72;
            // [비트] CMOS 주소는 7비트다 (비트 7은 NMI를 끄는 비트)
            OutPortByte( wPort, ( BYTE )( ( a + i ) & 127 ) );
            // [비트] 낮은 바이트부터 쓴다
            if( bWrite ) OutPortByte( wPort + 1, ( BYTE )( *pqw >> ( i * 8 ) ) );
            // [비트] 읽은 바이트를 제자리에 놓는다
            else *pqw |= ( QWORD ) InPortByte( wPort + 1 ) << ( i * 8 );
        }
        SetInterruptFlag( bFlag );
        return TRUE;
    }
    }
    return FALSE;
}

static BOOL FieldAccess( AMLNODE* n, QWORD qwBit, DWORD dwBits, QWORD* pqw, BOOL bWrite, int iLevel );

/**
 *  필드의 단위(1, 2, 4, 8바이트)로 한 번 읽고 쓰기
 *
 *  기능   : 번호 레지스터에 위치를 먼저 쓰는 필드(Index), 구역을 먼저 고르는 필드(Bank)도 처리한다
 *  입력   : n (AMLNODE*) - 이름 트리의 노드
 *           qwUnit (QWORD) - 영역의 시작에서 몇 번째 바이트인지
 *           pqw (QWORD*) - 읽은 값 또는 쓸 값
 *           bWrite (BOOL) - TRUE면 쓰기, FALSE면 읽기
 *           iLevel (int) - 필드가 다른 필드를 부르는 단계 (끝없는 반복 막기)
 *  출력   : pqw (QWORD*) - 읽은 값 또는 쓸 값
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → AML_Evaluate() → Resolve() → ReadField() → FieldAccess() → UnitAccess()
 *  호출하는 곳 : FieldAccess()
 *  호출하는 함수 : FieldAccess(), RegionAccess()
 */
static BOOL UnitAccess( AMLNODE* n, QWORD qwUnit, QWORD* pqw, BOOL bWrite, int iLevel )
{
    if( n->bKind == 1 )
    {
        QWORD q = qwUnit;
        if( n->pstRegion == NULL || n->pstData == NULL ) return FALSE;
        if( !FieldAccess( n->pstRegion, 0, ( DWORD ) n->pstRegion->qwLength, &q, TRUE, iLevel + 1 ) ) return FALSE;
        return FieldAccess( n->pstData, 0, ( DWORD ) n->pstData->qwLength, pqw, bWrite, iLevel + 1 );
    }
    if( n->bKind == 2 )
    {
        QWORD q = n->qwBank;
        if( n->pstData == NULL || !FieldAccess( n->pstData, 0, ( DWORD ) n->pstData->qwLength, &q, TRUE, iLevel + 1 ) ) return FALSE;
    }
    if( n->pstRegion && qwUnit + n->bAccess > n->pstRegion->qwLength && qwUnit < n->pstRegion->qwLength )
    {
        // the last bytes of a region that is not a multiple of the width
        QWORD b;
        if( bWrite == FALSE ) *pqw = 0;
        for( int i = 0 ; qwUnit + i < n->pstRegion->qwLength ; i++ )
        {
            // [비트] 영역 끝에 걸리면 한 바이트씩 나누어 쓴다
            b = ( *pqw >> ( i * 8 ) ) & 0xFF;
            if( !RegionAccess( n->pstRegion, qwUnit + i, 1, &b, bWrite ) ) return FALSE;
            // [비트] 한 바이트씩 읽어 제자리에 놓는다
            if( bWrite == FALSE ) *pqw |= b << ( i * 8 );
        }
        return TRUE;
    }
    return RegionAccess( n->pstRegion, qwUnit, n->bAccess, pqw, bWrite );
}

/**
 *  필드의 비트들을 읽고 쓰기 (64비트까지)
 *
 *  기능   : 필드가 바이트 중간에서 시작하거나 여러 단위에 걸쳐도 필요한 비트만 골라 붙인다
 *  입력   : n (AMLNODE*) - 이름 트리의 노드
 *           qwBit (QWORD) - 필드 안에서 시작할 비트
 *           dwBits (DWORD) - 비트 수 (64까지)
 *           pqw (QWORD*) - 읽은 값 또는 쓸 값
 *           bWrite (BOOL) - TRUE면 쓰기, FALSE면 읽기
 *           iLevel (int) - 필드가 다른 필드를 부르는 단계 (끝없는 반복 막기)
 *  출력   : pqw (QWORD*) - 읽은 값 또는 쓸 값
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → StartFirmware() → AML_Evaluate() → Resolve() → ReadField() → FieldAccess()
 *  호출하는 곳 : UnitAccess(), ReadField(), WriteField()
 *  호출하는 함수 : UnitAccess()
 */
static BOOL FieldAccess( AMLNODE* n, QWORD qwBit, DWORD dwBits, QWORD* pqw, BOOL bWrite, int iLevel )
{
    if( iLevel > 6 || dwBits == 0 ) return FALSE;
    if( dwBits > 64 ) dwBits = 64;
    if( n->bType == AMLN_BUFFIELD )
    {
        QWORD qwStart = n->qwOffset + qwBit, q = 0;
        for( DWORD i = 0 ; i < dwBits ; i++ )
        {
            QWORD k = qwStart + i;
            // [비트] 비트 번호를 8로 나누어(>> 3) 바이트 위치를 얻는다
            if( ( k >> 3 ) >= n->stValue.dwLen ) return FALSE;
            // [비트] 그 비트가 든 바이트
            BYTE* pb = n->stValue.u.pb + ( k >> 3 );
            // [비트] 한 비트를 지운 뒤 새 값의 i번째 비트를 넣는다. k & 7이 바이트 안의 자리다
            if( bWrite ) *pb = ( BYTE )( ( *pb & ~( 1 << ( k & 7 ) ) ) | ( ( ( *pqw >> i ) & 1 ) << ( k & 7 ) ) );
            // [비트] 한 비트를 꺼내 결과의 i번째 자리에 놓는다
            else q |= ( QWORD )( ( *pb >> ( k & 7 ) ) & 1 ) << i;
        }
        if( bWrite == FALSE ) *pqw = q;
        return TRUE;
    }
    if( n->bType != AMLN_FIELD ) return FALSE;

    int iWidth = n->bAccess * 8;
    QWORD qwStart = n->qwOffset + qwBit, qwResult = 0;
    DWORD dwDone = 0;
    while( dwDone < dwBits )
    {
        QWORD qwUnit = ( qwStart + dwDone ) / iWidth;
        int iShift = ( int )( ( qwStart + dwDone ) % iWidth );
        DWORD dwCount = iWidth - iShift;
        if( dwCount > dwBits - dwDone ) dwCount = dwBits - dwDone;
        // [비트] dwCount개의 비트가 모두 1인 값
        QWORD qwMask = dwCount >= 64 ? ~0ULL : ( 1ULL << dwCount ) - 1;
        QWORD q = 0;
        if( bWrite )
        {
            // [비트] 쓸 값에서 이번에 쓸 비트만 꺼낸다
            QWORD qwPart = ( *pqw >> dwDone ) & qwMask;
            if( dwCount < ( DWORD ) iWidth )
            {
                if( n->bUpdate == 0 ) { if( !UnitAccess( n, qwUnit * n->bAccess, &q, FALSE, iLevel ) ) return FALSE; }
                // [비트] 건드리지 않는 비트를 1로 쓰는 방식이다
                else if( n->bUpdate == 1 ) q = ~0ULL;
            }
            // [비트] 바꿀 자리를 비우고 새 비트를 넣는다
            q = ( q & ~( qwMask << iShift ) ) | ( qwPart << iShift );
            if( !UnitAccess( n, qwUnit * n->bAccess, &q, TRUE, iLevel ) ) return FALSE;
        }
        else
        {
            if( !UnitAccess( n, qwUnit * n->bAccess, &q, FALSE, iLevel ) ) return FALSE;
            // [비트] 읽은 비트를 결과의 제자리에 놓는다
            qwResult |= ( ( q >> iShift ) & qwMask ) << dwDone;
        }
        dwDone += dwCount;
    }
    if( bWrite == FALSE ) *pqw = qwResult;
    return TRUE;
}

/**
 *  필드의 값 읽기
 *
 *  기능   : 64비트까지는 정수, 더 길면 버퍼로 만든다
 *  입력   : n (AMLNODE*) - 이름 트리의 노드
 *           v (AMLVALUE*) - 결과 값
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) Power_Task() → StartFirmware() → AML_Evaluate() → Resolve() → ReadField()
 *  호출하는 곳 : Resolve()
 *  호출하는 함수 : FieldAccess(), Fail(), SetInt(), memset(), Arena()
 */
static BOOL ReadField( AMLNODE* n, AMLVALUE* v )
{
    if( n->qwLength <= ( gs_b32 ? 32 : 64 ) )
    {
        QWORD q = 0;
        if( !FieldAccess( n, 0, ( DWORD ) n->qwLength, &q, FALSE, 0 ) ) { Fail( "read of a field" ); return FALSE; }
        SetInt( v, q );
        return TRUE;
    }
    DWORD dwBytes = ( DWORD )( ( n->qwLength + 7 ) / 8 );
    if( dwBytes > AML_MAXBUFFER ) { Fail( "field size" ); return FALSE; }
    memset( v, 0, sizeof( *v ) );
    if( ( v->u.pb = ( BYTE* ) Arena( dwBytes + 1 ) ) == NULL ) return FALSE;
    v->bType = AML_BUF;
    v->dwLen = dwBytes;
    for( QWORD b = 0 ; b < n->qwLength ; b += 64 )
    {
        QWORD q = 0;
        DWORD dwBits = n->qwLength - b > 64 ? 64 : ( DWORD )( n->qwLength - b );
        if( !FieldAccess( n, b, dwBits, &q, FALSE, 0 ) ) { Fail( "read of a field" ); return FALSE; }
        // [비트] 8바이트를 낮은 바이트부터 버퍼에 나누어 담는다
        for( DWORD i = 0 ; i < ( dwBits + 7 ) / 8 ; i++ ) v->u.pb[ b / 8 + i ] = ( BYTE )( q >> ( i * 8 ) );
    }
    return TRUE;
}

static BOOL ToInt( const AMLVALUE* v, QWORD* pq );

/**
 *  필드에 값 쓰기
 *
 *  입력   : n (AMLNODE*) - 이름 트리의 노드
 *           v (const AMLVALUE*) - 쓸 값 (정수, 버퍼, 문자열). 모자라는 비트는 0으로 채운다
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → Block() → Term() → TermInner() → StoreNode() → WriteField()
 *  호출하는 곳 : StoreNode()
 *  호출하는 함수 : FieldAccess(), Fail(), ToInt()
 */
static BOOL WriteField( AMLNODE* n, const AMLVALUE* v )
{
    if( v->bType == AML_BUF || v->bType == AML_STR )
    {
        for( QWORD b = 0 ; b < n->qwLength ; b += 64 )
        {
            QWORD q = 0;
            DWORD dwBits = n->qwLength - b > 64 ? 64 : ( DWORD )( n->qwLength - b );
            // [비트] 버퍼의 바이트 8개를 하나의 64비트 값으로 모은다
            for( DWORD i = 0 ; i < 8 && b / 8 + i < v->dwLen ; i++ ) q |= ( QWORD ) v->u.pb[ b / 8 + i ] << ( i * 8 );
            if( !FieldAccess( n, b, dwBits, &q, TRUE, 0 ) ) { Fail( "write of a field" ); return FALSE; }
        }
        return TRUE;
    }
    QWORD q;
    if( !ToInt( v, &q ) ) return FALSE;
    for( QWORD b = 0 ; b < n->qwLength ; b += 64, q = 0 )
        if( !FieldAccess( n, b, n->qwLength - b > 64 ? 64 : ( DWORD )( n->qwLength - b ), &q, TRUE, 0 ) )
        { Fail( "write of a field" ); return FALSE; }
    return TRUE;
}

// ----------------------------------------------------------------------------- values
// Follow references and names until a value is reached
/**
 *  참조를 따라가 실제 값 얻기
 *
 *  입력   : v (AMLVALUE*) - 참조가 들어 있으면 값으로 바뀐다
 *  출력   : v (AMLVALUE*) - 참조가 들어 있으면 값으로 바뀐다
 *  반환   : BOOL - 성공하면 TRUE, 참조가 끝없이 이어지면 FALSE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Power_Task() → StartFirmware() → AML_Evaluate() → Resolve()
 *  호출하는 곳 : ToInt(), ToBytes(), StoreNode(), Value(), Call(), MatchOne(), TermInner(), AML_Evaluate()
 *  호출하는 함수 : SetInt(), ReadField(), Fail()
 */
static BOOL Resolve( AMLVALUE* v )
{
    for( int i = 0 ; i < 16 ; i++ )
    {
        if( v->bType == AML_REFVALUE ) { AMLVALUE t = *v->u.pstRef; *v = t; continue; }
        if( v->bType == AML_REFBYTE ) { SetInt( v, *v->u.pb ); return TRUE; }
        if( v->bType != AML_REFNODE ) return TRUE;
        AMLNODE* n = v->u.pstNode;
        if( n->bType == AMLN_NAME ) { AMLVALUE t = n->stValue; *v = t; continue; }
        if( n->bType == AMLN_FIELD || n->bType == AMLN_BUFFIELD ) return ReadField( n, v );
        return TRUE;
    }
    Fail( "references" );
    return FALSE;
}

/**
 *  16진수 글자를 숫자로 바꾸기
 *
 *  입력   : c (BYTE) - 글자
 *  반환   : int - 0~15, 16진수가 아니면 -1
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Power_Task() → AML_EvaluateInt() → ToInt() → HexDigit()
 *  호출하는 곳 : ToInt()
 */
static int HexDigit( BYTE c )
{
    if( c >= '0' && c <= '9' ) return c - '0';
    if( c >= 'a' && c <= 'f' ) return c - 'a' + 10;
    if( c >= 'A' && c <= 'F' ) return c - 'A' + 10;
    return -1;
}

/**
 *  값을 정수로 바꾸기
 *
 *  기능   : 버퍼는 앞 8바이트(32비트 표면 4바이트), 문자열은 16진수로 읽는다
 *  입력   : v (const AMLVALUE*) - 바꿀 값
 *  출력   : pq (QWORD*) - 정수
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Power_Task() → AML_EvaluateInt() → ToInt()
 *  호출하는 곳 : WriteField(), StoreNode(), Store(), Number(), Compare(), TermInner(), AML_EvaluateInt(), AML_PackageInt()
 *  호출하는 함수 : Resolve(), HexDigit(), Fail()
 */
static BOOL ToInt( const AMLVALUE* v, QWORD* pq )
{
    AMLVALUE t = *v;
    if( !Resolve( &t ) ) return FALSE;
    *pq = 0;
    if( t.bType == AML_INT ) *pq = t.qwInt;
    else if( t.bType == AML_BUF )
    {
        // [비트] 낮은 바이트부터 모은다
        for( DWORD i = 0 ; i < t.dwLen && i < ( gs_b32 ? 4U : 8U ) ; i++ ) *pq |= ( QWORD ) t.u.pb[ i ] << ( i * 8 );
    }
    else if( t.bType == AML_STR )
    {
        // [비트] 32(비트 5)를 켜면 대문자도 소문자가 된다. "0x"나 "0X"면 건너뛴다
        DWORD i = ( t.dwLen > 2 && t.u.pb[ 0 ] == '0' && ( t.u.pb[ 1 ] | 32 ) == 'x' ) ? 2 : 0;
        // [비트] 한 자리마다 4비트씩 밀어 올린다
        for( ; i < t.dwLen && HexDigit( t.u.pb[ i ] ) >= 0 ; i++ ) *pq = *pq << 4 | HexDigit( t.u.pb[ i ] );
    }
    else { Fail( "number expected" ); return FALSE; }
    // [비트] 32비트 표면 위쪽을 버린다
    if( gs_b32 ) *pq &= 0xFFFFFFFFULL;
    return TRUE;
}

/**
 *  버퍼나 문자열 값을 새로 만들기
 *
 *  입력   : v (AMLVALUE*) - 결과 값
 *           bType (BYTE) - AML_BUF 또는 AML_STR
 *           dwLen (DWORD) - 바이트 수
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → AML_LoadTable() → Block() → Term() → TermInner() → NewBytes()
 *  호출하는 곳 : ToBytes(), TermInner()
 *  호출하는 함수 : memset(), Fail(), Arena()
 */
static BOOL NewBytes( AMLVALUE* v, BYTE bType, DWORD dwLen )
{
    memset( v, 0, sizeof( *v ) );
    if( dwLen > AML_MAXBUFFER ) { Fail( "buffer size" ); return FALSE; }
    v->bType = bType;
    v->dwLen = dwLen;
    v->u.pb = ( BYTE* ) Arena( dwLen + 1 );
    return v->u.pb != NULL;
}

/**
 *  값을 버퍼나 문자열로 바꾸기
 *
 *  기능   : 비교하거나 이어 붙일 때 쓴다
 *  입력   : v (const AMLVALUE*) - 바꿀 값
 *           bType (BYTE) - AML_BUF 또는 AML_STR
 *  출력   : o (AMLVALUE*) - 바뀐 값
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → AML_LoadTable() → Block() → Term() → TermInner() → ToBytes()
 *  호출하는 곳 : StoreNode(), Compare(), TermInner()
 *  호출하는 함수 : Resolve(), NewBytes(), Fail(), memcpy()
 */
static BOOL ToBytes( const AMLVALUE* v, AMLVALUE* o, BYTE bType )
{
    AMLVALUE t = *v;
    if( !Resolve( &t ) ) return FALSE;
    if( t.bType == AML_INT )
    {
        int n = gs_b32 ? 4 : 8;
        if( bType == AML_STR )
        {
            if( !NewBytes( o, AML_STR, n * 2 ) ) return FALSE;
            // [비트] 4비트씩 위에서부터 16진수 글자로 바꾼다
            for( int i = 0 ; i < n * 2 ; i++ ) o->u.pb[ i ] = "0123456789ABCDEF"[ ( t.qwInt >> ( ( n * 2 - 1 - i ) * 4 ) ) & 15 ];
            return TRUE;
        }
        if( !NewBytes( o, AML_BUF, n ) ) return FALSE;
        // [비트] 낮은 바이트부터 나누어 담는다
        for( int i = 0 ; i < n ; i++ ) o->u.pb[ i ] = ( BYTE )( t.qwInt >> ( i * 8 ) );
        return TRUE;
    }
    if( t.bType != AML_BUF && t.bType != AML_STR ) { Fail( "bytes expected" ); return FALSE; }
    if( bType == AML_STR && t.bType == AML_BUF )
    {
        if( t.dwLen * 3 > AML_MAXBUFFER || !NewBytes( o, AML_STR, t.dwLen ? t.dwLen * 3 - 1 : 0 ) ) return FALSE;
        for( DWORD i = 0 ; i < t.dwLen ; i++ )
        {
            if( i ) o->u.pb[ i * 3 - 1 ] = ' ';
            // [비트] 바이트의 위 4비트를 글자로
            o->u.pb[ i * 3 ] = "0123456789ABCDEF"[ t.u.pb[ i ] >> 4 ];
            // [비트] 바이트의 아래 4비트를 글자로
            o->u.pb[ i * 3 + 1 ] = "0123456789ABCDEF"[ t.u.pb[ i ] & 15 ];
        }
        return TRUE;
    }
    if( bType == AML_BUF && t.bType == AML_STR )        // with the 0 at the end
    {
        if( !NewBytes( o, AML_BUF, t.dwLen + 1 ) ) return FALSE;
        memcpy( o->u.pb, t.u.pb, t.dwLen );
        return TRUE;
    }
    *o = t;
    return TRUE;
}

/**
 *  이름에 값 넣기
 *
 *  입력   : n (AMLNODE*) - 이름 트리의 노드
 *           s (const AMLVALUE*) - 넣을 값
 *           bConvert (BOOL) - TRUE면 원래 있던 값의 종류(정수, 버퍼, 문자열)에 맞춰 바꾸어 넣는다
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → AML_LoadTable() → Block() → Term() → TermInner() → StoreNode()
 *  호출하는 곳 : Store(), TermInner()
 *  호출하는 함수 : Resolve(), WriteField(), ToInt(), SetInt(), ToBytes(), memcpy(), memset(), Copy()
 */
static BOOL StoreNode( AMLNODE* n, const AMLVALUE* s, BOOL bConvert )
{
    AMLVALUE t = *s, b;
    if( n->bType == AMLN_FIELD || n->bType == AMLN_BUFFIELD ) return Resolve( &t ) && WriteField( n, &t );
    if( n->bType != AMLN_NAME ) return TRUE;            // writing to a device has no effect
    if( t.bType == AML_REFNODE && !Resolve( &t ) ) return FALSE;
    AMLVALUE* d = &n->stValue;
    if( bConvert && d->bType == AML_INT && t.bType != AML_INT && ( t.bType == AML_BUF || t.bType == AML_STR ) )
    {
        QWORD q;
        if( !ToInt( &t, &q ) ) return FALSE;
        SetInt( &t, q );
    }
    else if( bConvert && d->bType == AML_BUF && d->dwLen && ( t.bType == AML_INT || t.bType == AML_BUF || t.bType == AML_STR ) )
    {
        if( !ToBytes( &t, &b, AML_BUF ) ) return FALSE;
        DWORD dwCopy = b.dwLen < d->dwLen ? b.dwLen : d->dwLen;
        if( b.u.pb != d->u.pb )
        {
            memcpy( d->u.pb, b.u.pb, dwCopy );
            memset( d->u.pb + dwCopy, 0, d->dwLen - dwCopy );
        }
        return TRUE;
    }
    else if( bConvert && d->bType == AML_STR && ( t.bType == AML_INT || t.bType == AML_BUF ) )
    {
        if( !ToBytes( &t, &b, AML_STR ) ) return FALSE;
        t = b;
    }
    return Copy( d, &t, 0 );
}

/**
 *  정해진 곳에 값 넣기
 *
 *  입력   : pstTarget (const AMLVALUE*) - Target()으로 얻은 대상 (지역 변수, 이름, 버퍼의 한 바이트). AML_NONE이면 아무것도 하지 않는다
 *           s (const AMLVALUE*) - 넣을 값
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → AML_LoadTable() → Block() → Term() → TermInner() → Store()
 *  호출하는 곳 : Index(), Extended(), TermInner()
 *  호출하는 함수 : StoreNode(), ToInt(), Copy()
 */
static BOOL Store( const AMLVALUE* pstTarget, const AMLVALUE* s )
{
    if( pstTarget->bType == AML_NONE ) return TRUE;
    if( pstTarget->bType == AML_REFNODE ) return StoreNode( pstTarget->u.pstNode, s, TRUE );
    if( pstTarget->bType == AML_REFBYTE )
    {
        QWORD q;
        if( !ToInt( s, &q ) ) return FALSE;
        *pstTarget->u.pb = ( BYTE ) q;
        return TRUE;
    }
    AMLVALUE* d = pstTarget->u.pstRef;
    if( pstTarget->qwInt == 1 && d->bType == AML_REFVALUE ) d = d->u.pstRef;    // an argument that is a reference
    else if( pstTarget->qwInt == 1 && d->bType == AML_REFBYTE ) return Store( d, s );
    else if( pstTarget->qwInt == 1 && d->bType == AML_REFNODE && d->dwLen == 1 ) return StoreNode( d->u.pstNode, s, TRUE );
    return Copy( d, s, 0 );
}

// ----------------------------------------------------------------------------- programs
/**
 *  코드에서 값 하나 계산하기
 *
 *  기능   : 참조는 실제 값으로 바꾼다
 *  입력   : f (AMLFRAME*) - 실행 중인 메서드의 상태 (읽을 위치, 지역 변수, 인자)
 *           v (AMLVALUE*) - 결과 값
 *  반환   : int - FLOW_NEXT, 실패하면 FLOW_ERROR
 *  콜스택 : 부트로더 → START → Main() → … → AML_LoadTable() → Block() → Term() → TermInner() → Value()
 *  호출하는 곳 : Number(), Index(), Extended(), TermInner()
 *  호출하는 함수 : Term(), Fail(), Resolve()
 */
static int Value( AMLFRAME* f, AMLVALUE* v )
{
    int r = Term( f, v );
    if( r != FLOW_NEXT ) return r == FLOW_ERROR ? r : Fail( "value expected" );
    if( !Resolve( v ) ) return FLOW_ERROR;
    return FLOW_NEXT;
}

/**
 *  코드에서 정수 하나 계산하기
 *
 *  입력   : f (AMLFRAME*) - 실행 중인 메서드의 상태 (읽을 위치, 지역 변수, 인자)
 *  출력   : pq (QWORD*) - 정수
 *  반환   : int - FLOW_NEXT, 실패하면 FLOW_ERROR
 *  콜스택 : 부트로더 → START → Main() → … → AML_LoadTable() → Block() → Term() → TermInner() → Number()
 *  호출하는 곳 : Index(), Definition(), Extended(), TermInner()
 *  호출하는 함수 : Value(), ToInt()
 */
static int Number( AMLFRAME* f, QWORD* pq )
{
    AMLVALUE v;
    if( Value( f, &v ) || !ToInt( &v, pq ) ) return FLOW_ERROR;
    return FLOW_NEXT;
}

static int Index( AMLFRAME* f, AMLVALUE* v );

/**
 *  결과를 넣을 곳 읽기
 *
 *  기능   : 지역 변수(0x60~0x67), 인자(0x68~0x6E), 이름, 버퍼의 한 칸(Index)을 받는다
 *  입력   : f (AMLFRAME*) - 실행 중인 메서드의 상태 (읽을 위치, 지역 변수, 인자)
 *  출력   : v (AMLVALUE*) - 대상. 0x00이면 AML_NONE(버림)
 *  반환   : int - FLOW_NEXT, 실패하면 FLOW_ERROR
 *  콜스택 : 부트로더 → START → Main() → … → AML_LoadTable() → Block() → Term() → TermInner() → Target()
 *  호출하는 곳 : Index(), Extended(), TermInner()
 *  호출하는 함수 : memset(), Fail(), IsNameStart(), ReadPath(), Lookup(), Term(), Index()
 */
static int Target( AMLFRAME* f, AMLVALUE* v )
{
    memset( v, 0, sizeof( *v ) );
    if( f->p >= f->pbEnd ) return Fail( "end of code" );
    BYTE b = *f->p;
    if( b == 0x00 ) { f->p++; return FLOW_NEXT; }
    if( b >= 0x60 && b <= 0x6E )
    {
        f->p++;
        v->bType = AML_REFVALUE;
        v->u.pstRef = b < 0x68 ? &f->vstLocal[ b - 0x60 ] : &f->vstArg[ b - 0x68 ];
        v->qwInt = b >= 0x68;
        return FLOW_NEXT;
    }
    if( b == 0x5B && f->p + 1 < f->pbEnd && f->p[ 1 ] == 0x31 ) { f->p += 2; return FLOW_NEXT; }     // Debug
    if( IsNameStart( b ) )
    {
        AMLPATH p;
        const BYTE* pbStart = f->p;
        if( !ReadPath( f, &p ) ) return Fail( "name" );
        AMLNODE* n = Lookup( f->pstScope, &p );
        if( n == NULL ) return Fail( "unknown name" );
        if( n->bType == AMLN_METHOD )
        {
            f->p = pbStart;             // a method that returns a reference
            return Term( f, v );
        }
        v->bType = AML_REFNODE;
        v->u.pstNode = n;
        return FLOW_NEXT;
    }
    if( b == 0x88 ) { f->p++; return Index( f, v ); }
    if( b == 0x83 || b == 0x71 )        // DerefOf, RefOf
    {
        f->p++;
        AMLVALUE t;
        int r = b == 0x71 ? Target( f, &t ) : Term( f, &t );
        if( r ) return r;
        if( b == 0x83 && t.bType == AML_REFVALUE && t.u.pstRef->bType >= AML_REFVALUE ) t = *t.u.pstRef;
        *v = t;
        return FLOW_NEXT;
    }
    return Fail( "target" );
}

/**
 *  패키지, 버퍼, 문자열의 몇 번째 칸을 가리키는 참조 만들기
 *
 *  입력   : f (AMLFRAME*) - 실행 중인 메서드의 상태 (읽을 위치, 지역 변수, 인자)
 *  출력   : v (AMLVALUE*) - 참조
 *  반환   : int - FLOW_NEXT, 범위를 벗어나면 FLOW_ERROR
 *  콜스택 : 부트로더 → START → Main() → … → AML_LoadTable() → Block() → Term() → TermInner() → Index()
 *  호출하는 곳 : Target(), TermInner()
 *  호출하는 함수 : Value(), Number(), Target(), memset(), Fail(), Store()
 */
static int Index( AMLFRAME* f, AMLVALUE* v )
{
    AMLVALUE stSource, stTarget;
    QWORD q;
    int r = Value( f, &stSource );
    if( r ) return r;
    if( Number( f, &q ) || Target( f, &stTarget ) ) return FLOW_ERROR;
    memset( v, 0, sizeof( *v ) );
    if( stSource.bType != AML_PKG && stSource.bType != AML_BUF && stSource.bType != AML_STR ) return Fail( "index of a number" );
    if( q >= stSource.dwLen ) return Fail( "index" );
    if( stSource.bType == AML_PKG ) { v->bType = AML_REFVALUE; v->u.pstRef = &stSource.u.pstElement[ q ]; }
    else { v->bType = AML_REFBYTE; v->u.pb = stSource.u.pb + q; }
    if( stTarget.bType != AML_NONE && !Store( &stTarget, v ) ) return FLOW_ERROR;
    return FLOW_NEXT;
}

/**
 *  길이 필드를 읽어 묶음의 끝 알아내기
 *
 *  입력   : f (AMLFRAME*) - 실행 중인 메서드의 상태 (읽을 위치, 지역 변수, 인자)
 *  출력   : ppbEnd (const BYTE**) - 묶음이 끝나는 위치
 *  반환   : BOOL - 올바르면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → AML_LoadTable() → Block() → Term() → TermInner() → PkgEnd()
 *  호출하는 곳 : Definition(), TermInner()
 */
static BOOL PkgEnd( AMLFRAME* f, const BYTE** ppbEnd )
{
    const BYTE* pbStart = f->p;
    if( f->p >= f->pbEnd ) return FALSE;
    BYTE b = *f->p++;
    // [비트] 첫 바이트의 위 2비트 = 뒤따르는 길이 바이트의 수
    int n = b >> 6;
    // [비트] 뒤따르는 바이트가 있으면 아래 4비트, 없으면 아래 6비트가 길이다
    DWORD dw = n ? ( b & 15 ) : ( b & 63 );
    if( f->pbEnd - f->p < n ) return FALSE;
    // [비트] 뒤따르는 바이트를 4비트 위부터 차례로 붙인다
    for( int i = 0 ; i < n ; i++ ) dw |= ( DWORD ) *f->p++ << ( 4 + i * 8 );
    if( dw > ( DWORD )( f->pbEnd - pbStart ) || pbStart + dw < f->p ) return FALSE;
    *ppbEnd = pbStart + dw;
    return TRUE;
}

/**
 *  메서드 부르기
 *
 *  기능   : 새 상태를 만들어 본문을 실행하고, 끝나면 그 안에서 만든 이름을 지운다
 *  입력   : pstMethod (AMLNODE*) - 메서드 노드
 *           pstArgs (AMLVALUE*) - 인자 7개까지
 *  출력   : pstOut (AMLVALUE*) - 돌려준 값. Return이 없으면 0
 *  반환   : int - FLOW_NEXT, 실패하면 FLOW_ERROR
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Power_Task() → StartFirmware() → AML_Evaluate() → Call()
 *  호출하는 곳 : TermInner(), AML_Evaluate()
 *  호출하는 함수 : Fail(), Arena(), Block(), SetInt(), Resolve(), Remove()
 */
static int Call( AMLNODE* pstMethod, AMLVALUE* pstArgs, AMLVALUE* pstOut )
{
    if( gs_iDepth >= AML_MAXDEPTH ) return Fail( "too many calls" );
    AMLFRAME* f = ( AMLFRAME* ) Arena( sizeof( AMLFRAME ) );
    if( f == NULL ) return FLOW_ERROR;
    BOOL bOld32 = gs_b32;
    gs_b32 = pstMethod->b32;
    f->p = pstMethod->pbCode;
    f->pbEnd = f->p + pstMethod->dwCode;
    f->pstScope = pstMethod;
    for( int i = 0 ; i < pstMethod->bArgs ; i++ ) f->vstArg[ i ] = pstArgs[ i ], f->vstArg[ i ].bHeap = 0;
    gs_iDepth++;
    int r = Block( f, f->pbEnd );
    gs_iDepth--;
    if( r == FLOW_RETURN ) *pstOut = f->stReturn;
    else SetInt( pstOut, 0 );
    // A returned field or name of the method itself must be read before it disappears
    if( r != FLOW_ERROR && f->pstTemp && pstOut->bType == AML_REFNODE && !Resolve( pstOut ) ) r = FLOW_ERROR;
    while( f->pstTemp ) { AMLNODE* n = f->pstTemp; f->pstTemp = n->pstTemp; Remove( n ); }
    gs_b32 = bOld32;
    pstOut->bHeap = 0;
    return r == FLOW_ERROR ? r : FLOW_NEXT;
}

/**
 *  펌웨어가 묻는 운영체제 이름에 예라고 할지 정하기
 *
 *  기능   : 펌웨어는 Windows가 아니면 기능을 끄는 일이 많아 Windows와 같은 이름에 예라고 답한다
 *  입력   : v (const AMLVALUE*) - 이름 문자열
 *  반환   : BOOL - 아는 이름이면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → AML_LoadTable() → Block() → Term() → TermInner() → IsOSI()
 *  호출하는 곳 : TermInner()
 *  호출하는 함수 : strlen(), memcmp()
 */
static BOOL IsOSI( const AMLVALUE* v )
{
    static const char* const vpc[] = { "Windows 2000", "Windows 2001", "Windows 2001 SP1", "Windows 2001 SP2", "Windows 2001.1",
        "Windows 2006", "Windows 2006.1", "Windows 2006 SP1", "Windows 2009", "Windows 2012", "Windows 2013", "Windows 2015",
        "Windows 2016", "Windows 2017", "Windows 2017.2", "Windows 2018", "Windows 2018.2", "Windows 2019",
        "Module Device", "Processor Device", "3.0 Thermal Model", "Extended Address Space Descriptor" };
    if( v->bType != AML_STR ) return FALSE;
    for( DWORD i = 0 ; i < sizeof( vpc ) / sizeof( vpc[ 0 ] ) ; i++ )
        if( ( DWORD ) strlen( vpc[ i ] ) == v->dwLen && memcmp( vpc[ i ], v->u.pb, v->dwLen ) == 0 ) return TRUE;
    return FALSE;
}

/**
 *  필드 목록 읽어 트리에 넣기
 *
 *  기능   : 이름과 비트 수가 차례로 이어진다. 이름이 없는 칸은 건너뛰는 비트다
 *  입력   : f (AMLFRAME*) - 실행 중인 메서드의 상태 (읽을 위치, 지역 변수, 인자)
 *           pbEnd (const BYTE*) - 목록의 끝
 *           pstRegion (AMLNODE*) - 영역, Index 방식이면 번호 레지스터
 *           pstData (AMLNODE*) - Index 방식의 데이터 레지스터 또는 Bank 레지스터
 *           bKind (BYTE) - 0 = 보통, 1 = Index, 2 = Bank
 *           qwBank (QWORD) - Bank 레지스터에 쓸 값
 *  반환   : int - FLOW_NEXT, 실패하면 FLOW_ERROR
 *  콜스택 : 부트로더 → START → Main() → … → Term() → TermInner() → Extended() → Definition() → FieldList()
 *  호출하는 곳 : Definition()
 *  호출하는 함수 : Fail(), IsNameStart(), ReadPath(), Term(), Create()
 */
static int FieldList( AMLFRAME* f, const BYTE* pbEnd, AMLNODE* pstRegion, AMLNODE* pstData, BYTE bKind, QWORD qwBank )
{
    if( f->p >= pbEnd ) return Fail( "field" );
    BYTE bFlags = *f->p++;
    QWORD qwBit = 0;
    static const BYTE s_vbWidth[ 6 ] = { 1, 1, 2, 4, 8, 1 };
    // [비트] 아래 4비트가 한 번에 읽는 크기의 종류다
    BYTE bAccess = ( bFlags & 15 ) < 6 ? s_vbWidth[ bFlags & 15 ] : 1;
    while( f->p < pbEnd )
    {
        const BYTE* q;
        BYTE b = *f->p;
        if( b == 0x01 || b == 0x03 )            // access changes
        {
            if( pbEnd - f->p < 3 ) return Fail( "field" );
            // [비트] 중간에 크기를 바꾸는 항목도 아래 4비트를 본다
            if( ( f->p[ 1 ] & 15 ) < 6 ) bAccess = s_vbWidth[ f->p[ 1 ] & 15 ];
            f->p += b == 0x01 ? 3 : 4;
            continue;
        }
        if( b == 0x02 )                         // a connection: name or buffer
        {
            AMLVALUE v;
            f->p++;
            if( f->p < pbEnd && IsNameStart( *f->p ) ) { AMLPATH p; if( !ReadPath( f, &p ) ) return Fail( "field" ); }
            else if( Term( f, &v ) ) return FLOW_ERROR;
            continue;
        }
        AMLPATH p = { FALSE, 0, 1, f->p };
        if( b == 0x00 ) f->p++;
        else { if( pbEnd - f->p < 5 ) return Fail( "field" ); f->p += 4; }
        // a length, coded as PkgLength but without its own size
        q = f->p;
        // [비트] 비트 수의 첫 바이트 : 위 2비트 = 뒤따르는 바이트의 수
        int n = *q >> 6;
        if( pbEnd - q < n + 1 ) return Fail( "field" );
        // [비트] 아래 4비트 또는 6비트
        DWORD dwBits = n ? ( *q & 15 ) : ( *q & 63 );
        // [비트] 뒤따르는 바이트를 4비트 위부터 붙인다
        for( int i = 0 ; i < n ; i++ ) dwBits |= ( DWORD ) q[ i + 1 ] << ( 4 + i * 8 );
        f->p += n + 1;
        if( b != 0x00 )
        {
            AMLNODE* pst = Create( f, &p, AMLN_FIELD );
            if( pst )
            {
                pst->pstRegion = pstRegion;
                pst->pstData = pstData;
                pst->bKind = bKind;
                pst->qwBank = qwBank;
                pst->bAccess = bAccess;
                // [비트] 비트 6~5 : 건드리지 않는 비트를 그대로 둘지, 1로 쓸지, 0으로 쓸지
                pst->bUpdate = ( bFlags >> 5 ) & 3;
                pst->qwOffset = qwBit;
                pst->qwLength = dwBits;
            }
        }
        qwBit += dwBits;
    }
    return FLOW_NEXT;
}

/**
 *  코드에서 이름을 읽어 노드 찾기
 *
 *  입력   : f (AMLFRAME*) - 실행 중인 메서드의 상태 (읽을 위치, 지역 변수, 인자)
 *  반환   : AMLNODE* - 노드, 없으면 NULL
 *  콜스택 : 부트로더 → START → Main() → … → AML_LoadTable() → Block() → Term() → TermInner() → NamedNode()
 *  호출하는 곳 : Definition(), Extended(), TermInner()
 *  호출하는 함수 : ReadPath(), Lookup()
 */
static AMLNODE* NamedNode( AMLFRAME* f )
{
    AMLPATH p;
    return ReadPath( f, &p ) ? Lookup( f->pstScope, &p ) : NULL;
}

/**
 *  장치, 영역, 필드, 뮤텍스 등을 정의하는 명령 처리
 *
 *  입력   : f (AMLFRAME*) - 실행 중인 메서드의 상태 (읽을 위치, 지역 변수, 인자)
 *           bOp (BYTE) - 0x5B 다음의 명령 바이트
 *  반환   : int - FLOW_NEXT 또는 안의 코드가 끝난 이유
 *  콜스택 : 부트로더 → START → Main() → … → Block() → Term() → TermInner() → Extended() → Definition()
 *  호출하는 곳 : Extended()
 *  호출하는 함수 : PkgEnd(), Fail(), ReadPath(), Create(), Number(), Term(), NamedNode(), FieldList(), Block()
 */
static int Definition( AMLFRAME* f, BYTE bOp )
{
    AMLPATH p;
    AMLNODE* n;
    const BYTE* pbEnd = f->pbEnd;
    if( bOp != 0x80 && bOp != 0x01 && bOp != 0x02 && bOp != 0x88 && !PkgEnd( f, &pbEnd ) ) return Fail( "length" );
    int r = FLOW_NEXT;
    switch( bOp )
    {
    case 0x01: case 0x02:       // Mutex, Event
        if( !ReadPath( f, &p ) ) return Fail( "name" );
        if( bOp == 0x01 ) f->p++;
        Create( f, &p, AMLN_MUTEX );
        return FLOW_NEXT;
    case 0x80:                  // OperationRegion
    {
        QWORD qwOffset, qwLength;
        if( !ReadPath( f, &p ) || f->p >= f->pbEnd ) return Fail( "name" );
        BYTE bSpace = *f->p++;
        if( Number( f, &qwOffset ) || Number( f, &qwLength ) ) return FLOW_ERROR;
        n = Create( f, &p, AMLN_REGION );
        if( n ) { n->bSpace = bSpace; n->qwOffset = qwOffset; n->qwLength = qwLength; }
        return FLOW_NEXT;
    }
    case 0x88:                  // DataTableRegion
    {
        AMLVALUE v;
        if( !ReadPath( f, &p ) || Term( f, &v ) || Term( f, &v ) || Term( f, &v ) ) return FLOW_ERROR;
        Create( f, &p, AMLN_OTHER );
        return FLOW_NEXT;
    }
    case 0x81:                  // Field
        n = NamedNode( f );
        r = FieldList( f, pbEnd, n, NULL, 0, 0 );
        break;
    case 0x86:                  // IndexField
    {
        n = NamedNode( f );
        AMLNODE* pstData = NamedNode( f );
        r = FieldList( f, pbEnd, n, pstData, 1, 0 );
        break;
    }
    case 0x87:                  // BankField
    {
        QWORD qwBank;
        n = NamedNode( f );
        AMLNODE* pstBank = NamedNode( f );
        if( Number( f, &qwBank ) ) return FLOW_ERROR;
        r = FieldList( f, pbEnd, n, pstBank, 2, qwBank );
        break;
    }
    case 0x82: case 0x83: case 0x84: case 0x85:     // Device, Processor, PowerResource, ThermalZone
        if( !ReadPath( f, &p ) ) return Fail( "name" );
        f->p += bOp == 0x83 ? 6 : bOp == 0x84 ? 3 : 0;
        n = Create( f, &p, bOp == 0x82 ? AMLN_DEVICE : AMLN_OTHER );
        if( n && f->p <= pbEnd )
        {
            AMLNODE* pstOld = f->pstScope;
            f->pstScope = n;
            r = Block( f, pbEnd );
            if( r == FLOW_ERROR && f->bLoad ) r = FLOW_NEXT;     // only this part is missing
            f->pstScope = pstOld;
        }
        break;
    }
    f->p = pbEnd;
    return r;
}

/**
 *  두 바이트 명령(0x5B로 시작) 처리
 *
 *  기능   : 이름 있는지 확인, 참조 따라가기, 기다리기(Sleep, Stall), 뮤텍스, 이벤트, 알림 등을 맡는다
 *  입력   : f (AMLFRAME*) - 실행 중인 메서드의 상태 (읽을 위치, 지역 변수, 인자)
 *  출력   : v (AMLVALUE*) - 결과 값
 *  반환   : int - 실행 결과 (FLOW_...)
 *  콜스택 : 부트로더 → START → Main() → … → AML_LoadTable() → Block() → Term() → TermInner() → Extended()
 *  호출하는 곳 : TermInner()
 *  호출하는 함수 : Fail(), Definition(), memset(), IsNameStart(), ReadPath(), Lookup(), memcmp(), Target(), Store(), SetInt() 외 8개
 */
static int Extended( AMLFRAME* f, AMLVALUE* v )
{
    AMLVALUE a;
    QWORD q;
    if( f->p >= f->pbEnd ) return Fail( "end of code" );
    BYTE bOp = *f->p++;
    gs_bErrorOp = bOp;
    switch( bOp )
    {
    case 0x01: case 0x02: case 0x80: case 0x81: case 0x82: case 0x83: case 0x84: case 0x85: case 0x86: case 0x87: case 0x88:
        return Definition( f, bOp );
    case 0x12:                  // CondRefOf
    {
        AMLVALUE stTarget;
        BOOL bFound = TRUE;
        memset( &a, 0, sizeof( a ) );
        if( f->p < f->pbEnd && IsNameStart( *f->p ) )
        {
            AMLPATH p;
            if( !ReadPath( f, &p ) ) return Fail( "name" );
            AMLNODE* n = Lookup( f->pstScope, &p );
            if( n ) { a.bType = AML_REFNODE; a.dwLen = 1; a.u.pstNode = n; }
            else bFound = p.iCount == 1 && memcmp( p.pbSegment, "_OSI", 4 ) == 0;
        }
        else if( Target( f, &a ) ) return FLOW_ERROR;
        else if( a.bType == AML_REFVALUE && a.u.pstRef->bType == AML_NONE ) bFound = FALSE;
        if( Target( f, &stTarget ) ) return FLOW_ERROR;
        if( bFound && a.bType && !Store( &stTarget, &a ) ) return FLOW_ERROR;
        // [비트] AML에서 참은 모든 비트가 1인 값이다
        SetInt( v, bFound ? ~0ULL : 0 );
        return FLOW_NEXT;
    }
    case 0x13:                  // CreateField
    {
        QWORD qwBit, qwBits;
        AMLPATH p;
        if( Value( f, &a ) || Number( f, &qwBit ) || Number( f, &qwBits ) ) return FLOW_ERROR;
        if( !ReadPath( f, &p ) || a.bType != AML_BUF ) return Fail( "CreateField" );
        AMLNODE* n = Create( f, &p, AMLN_BUFFIELD );
        if( n ) { n->stValue.u.pb = a.u.pb; n->stValue.dwLen = a.dwLen; n->qwOffset = qwBit; n->qwLength = qwBits; }
        return FLOW_NEXT;
    }
    case 0x1F:                  // LoadTable
        for( int i = 0 ; i < 6 ; i++ ) if( Term( f, &a ) ) return FLOW_ERROR;
        SetInt( v, 0 );
        return FLOW_NEXT;
    case 0x20:                  // Load: tables for processor speeds, not needed here
        if( NamedNode( f ) == NULL ) { }
        if( Target( f, &a ) ) return FLOW_ERROR;
        SetInt( v, 0 );
        return FLOW_NEXT;
    case 0x21:                  // Stall (us)
        if( Number( f, &q ) ) return FLOW_ERROR;
        for( QWORD i = 0 ; i < q && i < 1000 ; i++ ) OutPortByte( 0x80, 0 );
        return FLOW_NEXT;
    case 0x22:                  // Sleep (ms)
        if( Number( f, &q ) ) return FLOW_ERROR;
        Sleep( q > 2000 ? 2000 : q );
        return FLOW_NEXT;
    case 0x23:                  // Acquire: only one program runs at a time
        if( Target( f, &a ) ) return FLOW_ERROR;
        f->p += 2;
        SetInt( v, 0 );
        return FLOW_NEXT;
    case 0x24: case 0x26: case 0x27: case 0x2A:     // Signal, Reset, Release, Unload
        return Target( f, &a );
    case 0x25:                  // Wait
        if( Target( f, &a ) || Number( f, &q ) ) return FLOW_ERROR;
        SetInt( v, 0 );
        return FLOW_NEXT;
    case 0x28: case 0x29:       // FromBCD, ToBCD
    {
        AMLVALUE stTarget;
        QWORD o = 0;
        if( Number( f, &q ) || Target( f, &stTarget ) ) return FLOW_ERROR;
        for( int i = 0, s = 0 ; i < 16 && q ; i++, s += 4 )
        {
            static const QWORD s_vqwTen[ 16 ] = { 1ULL, 10ULL, 100ULL, 1000ULL, 10000ULL, 100000ULL, 1000000ULL, 10000000ULL,
                100000000ULL, 1000000000ULL, 10000000000ULL, 100000000000ULL, 1000000000000ULL, 10000000000000ULL,
                100000000000000ULL, 1000000000000000ULL };
            // [비트] BCD를 수로 : 4비트씩 꺼내 자리값을 곱한다
            if( bOp == 0x28 ) { o += ( q & 15 ) * s_vqwTen[ i ]; q >>= 4; }
            // [비트] 수를 BCD로 : 10진수 한 자리를 4비트씩 넣는다
            else { o |= ( q % 10 ) << s; q /= 10; }
        }
        SetInt( v, o );
        return Store( &stTarget, v ) ? FLOW_NEXT : FLOW_ERROR;
    }
    case 0x30: SetInt( v, 0x20240322 ); return FLOW_NEXT;
    case 0x31: return FLOW_NEXT;
    case 0x32:                  // Fatal
        f->p += 5;
        Term( f, &a );
        return Fail( "Fatal" );
    case 0x33: SetInt( v, GetTickCount() * 10000ULL ); return FLOW_NEXT;     // 100 ns
    }
    return Fail( "unknown operation 5B" );
}

/**
 *  두 값의 크기 비교
 *
 *  입력   : a (const AMLVALUE*) - 첫 번째 값
 *           b (const AMLVALUE*) - 두 번째 값. 첫 번째 값의 종류로 바꾸어 비교한다
 *  출력   : pi (int*) - -1 = 작다, 0 = 같다, 1 = 크다
 *  반환   : int - FLOW_NEXT, 실패하면 FLOW_ERROR
 *  콜스택 : 부트로더 → START → Main() → … → AML_LoadTable() → Block() → Term() → TermInner() → Compare()
 *  호출하는 곳 : TermInner()
 *  호출하는 함수 : ToInt(), ToBytes()
 */
static int Compare( const AMLVALUE* a, const AMLVALUE* b, int* pi )
{
    if( a->bType == AML_INT || ( a->bType != AML_BUF && a->bType != AML_STR ) )
    {
        QWORD x, y;
        if( !ToInt( a, &x ) || !ToInt( b, &y ) ) return FLOW_ERROR;
        *pi = x < y ? -1 : x > y;
        return FLOW_NEXT;
    }
    AMLVALUE t;
    if( !ToBytes( b, &t, a->bType ) ) return FLOW_ERROR;
    DWORD n = a->dwLen < t.dwLen ? a->dwLen : t.dwLen;
    for( DWORD i = 0 ; i < n ; i++ )
        if( a->u.pb[ i ] != t.u.pb[ i ] ) { *pi = a->u.pb[ i ] < t.u.pb[ i ] ? -1 : 1; return FLOW_NEXT; }
    *pi = a->dwLen < t.dwLen ? -1 : a->dwLen > t.dwLen;
    return FLOW_NEXT;
}

/**
 *  Match 명령의 조건 하나 확인
 *
 *  입력   : e (const AMLVALUE*) - 패키지의 값
 *           bOp (BYTE) - 0 = 항상 참, 1 = 같다, 2 = 작거나 같다, 3 = 작다, 4 = 크거나 같다, 5 = 크다
 *           q (QWORD) - 비교할 수
 *  반환   : BOOL - 맞으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → AML_LoadTable() → Block() → Term() → TermInner() → MatchOne()
 *  호출하는 곳 : TermInner()
 *  호출하는 함수 : Resolve()
 */
static BOOL MatchOne( const AMLVALUE* e, BYTE bOp, QWORD q )
{
    QWORD x;
    AMLVALUE t = *e;
    if( bOp == 0 ) return TRUE;
    if( !Resolve( &t ) || t.bType != AML_INT ) return FALSE;
    x = t.qwInt;
    return bOp == 1 ? x == q : bOp == 2 ? x <= q : bOp == 3 ? x < q : bOp == 4 ? x >= q : x > q;
}

/**
 *  명령 하나를 읽어 실행하기 (해석기의 중심)
 *
 *  기능   : 이름이면 값이나 메서드 호출, 아니면 명령 바이트마다 정해진 일(대입, 계산, 조건, 반복)을 한다
 *  입력   : f (AMLFRAME*) - 실행 중인 메서드의 상태 (읽을 위치, 지역 변수, 인자)
 *  출력   : v (AMLVALUE*) - 결과 값. 문장이면 AML_NONE
 *  반환   : int - FLOW_NEXT, FLOW_BREAK, FLOW_CONTINUE, FLOW_RETURN, FLOW_ERROR
 *  콜스택 : 부트로더 → START → Main() → … → StartFirmware() → AML_LoadTable() → Block() → Term() → TermInner()
 *  호출하는 곳 : Term()
 *  호출하는 함수 : memset(), Fail(), GetTickCount(), IsNameStart(), ReadPath(), Lookup(), memcmp(), Value(), SetInt(), IsOSI() 외 22개
 */
static int TermInner( AMLFRAME* f, AMLVALUE* v )
{
    AMLVALUE a, b, stTarget;
    QWORD x, y;
    const BYTE* pbEnd;
    int r;

    memset( v, 0, sizeof( *v ) );
    if( f->p >= f->pbEnd ) return Fail( "end of code" );
    // [비트] 시각을 읽는 데 시간이 걸리므로 64번에 한 번만 확인한다
    if( ++gs_dwSteps > AML_MAXSTEPS || ( ( gs_dwSteps & 63 ) == 0 && GetTickCount() - gs_qwStart > AML_MAXTIME ) )
        return Fail( "runs too long" );
    BYTE bOp = *f->p;
    if( IsNameStart( bOp ) )
    {
        AMLPATH p;
        if( !ReadPath( f, &p ) ) return Fail( "name" );
        AMLNODE* n = Lookup( f->pstScope, &p );
        if( n == NULL )
        {
            if( p.iCount == 1 && memcmp( p.pbSegment, "_OSI", 4 ) == 0 )
            {
                if( Value( f, &a ) ) return FLOW_ERROR;
                // [비트] 참은 모든 비트가 1인 값, 거짓은 0
                SetInt( v, IsOSI( &a ) ? ~0ULL : 0 );
                return FLOW_NEXT;
            }
            if( p.iCount == 1 && memcmp( p.pbSegment, "_REV", 4 ) == 0 ) { SetInt( v, 2 ); return FLOW_NEXT; }
            if( p.iCount == 1 && memcmp( p.pbSegment, "_OS_", 4 ) == 0 )
            {
                if( !NewBytes( v, AML_STR, 20 ) ) return FLOW_ERROR;
                memcpy( v->u.pb, "Microsoft Windows NT", 20 );
                return FLOW_NEXT;
            }
            if( p.iCount == 1 && memcmp( p.pbSegment, "_GL_", 4 ) == 0 ) return FLOW_NEXT;
            return Fail( "unknown name" );
        }
        if( n->bType == AMLN_METHOD )
        {
            AMLVALUE vstArgs[ 7 ];
            for( int i = 0 ; i < n->bArgs ; i++ )
            {
                r = Term( f, &vstArgs[ i ] );
                if( r ) return r == FLOW_ERROR ? r : Fail( "argument" );
                if( vstArgs[ i ].bType == AML_REFNODE && vstArgs[ i ].dwLen == 0 && !Resolve( &vstArgs[ i ] ) ) return FLOW_ERROR;
            }
            return Call( n, vstArgs, v );
        }
        v->bType = AML_REFNODE;
        v->u.pstNode = n;
        return FLOW_NEXT;
    }

    f->p++;
    gs_bErrorOp = bOp;
    if( bOp >= 0x60 && bOp <= 0x6E )
    {
        *v = bOp < 0x68 ? f->vstLocal[ bOp - 0x60 ] : f->vstArg[ bOp - 0x68 ];
        if( v->bType == AML_NONE ) return Fail( "variable without a value" );
        return FLOW_NEXT;
    }
    switch( bOp )
    {
    case 0x00: SetInt( v, 0 ); return FLOW_NEXT;
    case 0x01: SetInt( v, 1 ); return FLOW_NEXT;
    // [비트] Ones : 모든 비트가 1인 값
    case 0xFF: SetInt( v, ~0ULL ); return FLOW_NEXT;
    case 0x0A: case 0x0B: case 0x0C: case 0x0E:
    {
        int n = bOp == 0x0A ? 1 : bOp == 0x0B ? 2 : bOp == 0x0C ? 4 : 8;
        if( f->pbEnd - f->p < n ) return Fail( "end of code" );
        x = 0;
        // [비트] 낮은 바이트부터 모아 정수를 만든다
        for( int i = 0 ; i < n ; i++ ) x |= ( QWORD ) f->p[ i ] << ( i * 8 );
        f->p += n;
        SetInt( v, x );
        return FLOW_NEXT;
    }
    case 0x0D:
    {
        const BYTE* pb = f->p;
        while( f->p < f->pbEnd && *f->p ) f->p++;
        if( f->p >= f->pbEnd || !NewBytes( v, AML_STR, ( DWORD )( f->p - pb ) ) ) return Fail( "string" );
        memcpy( v->u.pb, pb, v->dwLen );
        f->p++;
        return FLOW_NEXT;
    }
    case 0x06:                  // Alias
    {
        AMLNODE* n = NamedNode( f );
        AMLPATH p;
        if( !ReadPath( f, &p ) ) return Fail( "name" );
        AMLNODE* c = n ? Create( f, &p, AMLN_NAME ) : NULL;
        if( c == NULL ) return FLOW_NEXT;
        if( n->bType == AMLN_METHOD ) { c->bType = AMLN_METHOD; c->bArgs = n->bArgs; c->b32 = n->b32; c->pbCode = n->pbCode; c->dwCode = n->dwCode; }
        else { c->stValue.bType = AML_REFNODE; c->stValue.u.pstNode = n; }
        return FLOW_NEXT;
    }
    case 0x08:                  // Name
    {
        AMLPATH p;
        if( !ReadPath( f, &p ) ) return Fail( "name" );
        if( ( r = Term( f, &a ) ) != 0 ) return r;
        if( a.bType == AML_REFNODE && !Resolve( &a ) ) return FLOW_ERROR;
        AMLNODE* n = Create( f, &p, AMLN_NAME );
        if( n == NULL ) return f->bLoad ? FLOW_NEXT : Fail( "Name" );
        return Copy( &n->stValue, &a, 0 ) ? FLOW_NEXT : FLOW_ERROR;
    }
    case 0x10:                  // Scope
    {
        if( !PkgEnd( f, &pbEnd ) ) return Fail( "length" );
        AMLNODE* n = NamedNode( f );
        r = FLOW_NEXT;
        if( n )
        {
            AMLNODE* pstOld = f->pstScope;
            f->pstScope = n;
            r = Block( f, pbEnd );
            if( r == FLOW_ERROR && f->bLoad ) r = FLOW_NEXT;     // only this part is missing
            f->pstScope = pstOld;
        }
        f->p = pbEnd;
        return r;
    }
    case 0x11:                  // Buffer
        if( !PkgEnd( f, &pbEnd ) || Number( f, &x ) ) return Fail( "Buffer" );
        if( f->p > pbEnd ) return Fail( "Buffer" );
        y = ( QWORD )( pbEnd - f->p );
        if( x > AML_MAXBUFFER || y > AML_MAXBUFFER || !NewBytes( v, AML_BUF, ( DWORD )( x > y ? x : y ) ) ) return Fail( "Buffer" );
        memcpy( v->u.pb, f->p, ( DWORD ) y );
        f->p = pbEnd;
        return FLOW_NEXT;
    case 0x12: case 0x13:       // Package
        if( !PkgEnd( f, &pbEnd ) ) return Fail( "length" );
        if( bOp == 0x12 ) { if( f->p >= pbEnd ) return Fail( "Package" ); x = *f->p++; }
        else if( Number( f, &x ) ) return FLOW_ERROR;
        if( x > 8192 ) return Fail( "Package" );
        a.bType = AML_PKG; a.bHeap = 0; a.dwLen = ( DWORD ) x; a.qwInt = 0;
        if( ( a.u.pstElement = ( AMLVALUE* ) Arena( ( DWORD )( x + 1 ) * sizeof( AMLVALUE ) ) ) == NULL ) return FLOW_ERROR;
        for( DWORD i = 0 ; f->p < pbEnd ; i++ )
        {
            if( IsNameStart( *f->p ) )
            {
                AMLPATH p;
                if( !ReadPath( f, &p ) ) return Fail( "name" );
                AMLNODE* n = Lookup( f->pstScope, &p );
                memset( &b, 0, sizeof( b ) );
                if( n ) { b.bType = AML_REFNODE; b.u.pstNode = n; }
            }
            else if( ( r = Term( f, &b ) ) != 0 ) return r;
            b.bHeap = 0;
            if( i < a.dwLen ) a.u.pstElement[ i ] = b;
        }
        f->p = pbEnd;
        *v = a;
        return FLOW_NEXT;
    case 0x14:                  // Method
    {
        AMLPATH p;
        if( !PkgEnd( f, &pbEnd ) || !ReadPath( f, &p ) || f->p >= pbEnd ) return Fail( "Method" );
        AMLNODE* n = Create( f, &p, AMLN_METHOD );
        // [비트] 메서드 플래그의 아래 3비트가 인자의 수다
        if( n ) { n->bArgs = *f->p & 7; n->b32 = ( BYTE ) gs_b32; n->pbCode = f->p + 1; n->dwCode = ( DWORD )( pbEnd - f->p - 1 ); }
        f->p = pbEnd;
        return FLOW_NEXT;
    }
    case 0x15:                  // External
    {
        AMLPATH p;
        if( !ReadPath( f, &p ) ) return Fail( "External" );
        f->p += 2;
        return FLOW_NEXT;
    }
    case 0x5B: return Extended( f, v );
    case 0x70: case 0x9D:       // Store, CopyObject
        if( ( r = Term( f, &a ) ) != 0 ) return r;
        if( a.bType == AML_REFNODE && a.dwLen == 0 && !Resolve( &a ) ) return FLOW_ERROR;
        if( Target( f, &stTarget ) ) return FLOW_ERROR;
        if( bOp == 0x9D && stTarget.bType == AML_REFNODE ) { if( !StoreNode( stTarget.u.pstNode, &a, FALSE ) ) return FLOW_ERROR; }
        else if( !Store( &stTarget, &a ) ) return FLOW_ERROR;
        *v = a;
        return FLOW_NEXT;
    case 0x71:                  // RefOf
        if( Target( f, v ) ) return FLOW_ERROR;
        if( v->bType == AML_REFNODE ) v->dwLen = 1;     // an explicit reference
        return FLOW_NEXT;
    case 0x72: case 0x74: case 0x77: case 0x79: case 0x7A: case 0x7B: case 0x7C: case 0x7D: case 0x7E: case 0x7F: case 0x85:
        if( Number( f, &x ) || Number( f, &y ) || Target( f, &stTarget ) ) return FLOW_ERROR;
        if( bOp == 0x85 && y == 0 ) return Fail( "division by 0" );
        // [비트] 0x79 = 왼쪽으로 밀기 (64비트 이상이면 0)
        x = bOp == 0x72 ? x + y : bOp == 0x74 ? x - y : bOp == 0x77 ? x * y : bOp == 0x79 ? ( y > 63 ? 0 : x << y ) :
            // [비트] 0x7A = 오른쪽으로 밀기, 0x7B = AND, 0x7C = NAND, 0x7D = OR
            bOp == 0x7A ? ( y > 63 ? 0 : x >> y ) : bOp == 0x7B ? ( x & y ) : bOp == 0x7C ? ~( x & y ) : bOp == 0x7D ? ( x | y ) :
            // [비트] 0x7E = NOR, 0x7F = XOR
            bOp == 0x7E ? ~( x | y ) : bOp == 0x7F ? ( x ^ y ) : x % y;
        SetInt( v, x );
        return Store( &stTarget, v ) ? FLOW_NEXT : FLOW_ERROR;
    case 0x78:                  // Divide: remainder, result
        if( Number( f, &x ) || Number( f, &y ) || Target( f, &stTarget ) || Target( f, &b ) ) return FLOW_ERROR;
        if( y == 0 ) return Fail( "division by 0" );
        SetInt( &a, x % y );
        SetInt( v, x / y );
        return Store( &stTarget, &a ) && Store( &b, v ) ? FLOW_NEXT : FLOW_ERROR;
    case 0x75: case 0x76:       // Increment, Decrement
        if( Target( f, &stTarget ) ) return FLOW_ERROR;
        if( !ToInt( &stTarget, &x ) ) return FLOW_ERROR;
        SetInt( v, bOp == 0x75 ? x + 1 : x - 1 );
        return Store( &stTarget, v ) ? FLOW_NEXT : FLOW_ERROR;
    case 0x80: case 0x81: case 0x82:    // Not, FindSetLeftBit, FindSetRightBit
        if( Number( f, &x ) || Target( f, &stTarget ) ) return FLOW_ERROR;
        // [비트] NOT : 모든 비트를 뒤집는다
        if( bOp == 0x80 ) y = ~x;
        // [비트] 가장 높은 1비트의 번호 (1부터)
        else if( bOp == 0x81 ) for( y = 0 ; x ; x >>= 1 ) y++;
        // [비트] 가장 낮은 1비트의 번호 (1부터)
        else { y = 0; if( x ) for( y = 1 ; ( x & 1 ) == 0 ; x >>= 1 ) y++; }
        SetInt( v, y );
        return Store( &stTarget, v ) ? FLOW_NEXT : FLOW_ERROR;
    case 0x73:                  // Concatenate
    {
        if( Value( f, &a ) || Value( f, &b ) || Target( f, &stTarget ) ) return FLOW_ERROR;
        BYTE bType = a.bType == AML_STR ? AML_STR : AML_BUF;
        AMLVALUE stA, stB;
        if( !ToBytes( &a, &stA, bType ) ) return FLOW_ERROR;
        if( b.bType == AML_STR && bType == AML_BUF ) stB = b;
        else if( !ToBytes( &b, &stB, bType ) ) return FLOW_ERROR;
        if( !NewBytes( v, bType, stA.dwLen + stB.dwLen ) ) return FLOW_ERROR;
        memcpy( v->u.pb, stA.u.pb, stA.dwLen );
        memcpy( v->u.pb + stA.dwLen, stB.u.pb, stB.dwLen );
        return Store( &stTarget, v ) ? FLOW_NEXT : FLOW_ERROR;
    }
    case 0x84:                  // ConcatenateResTemplate
        if( Value( f, &a ) || Value( f, &b ) || Target( f, &stTarget ) ) return FLOW_ERROR;
        if( a.bType != AML_BUF || b.bType != AML_BUF ) return Fail( "resources" );
        x = a.dwLen >= 2 ? a.dwLen - 2 : 0;
        if( !NewBytes( v, AML_BUF, ( DWORD ) x + b.dwLen ) ) return FLOW_ERROR;
        memcpy( v->u.pb, a.u.pb, ( DWORD ) x );
        memcpy( v->u.pb + x, b.u.pb, b.dwLen );
        return Store( &stTarget, v ) ? FLOW_NEXT : FLOW_ERROR;
    case 0x83:                  // DerefOf
        if( ( r = Term( f, &a ) ) != 0 ) return r;
        if( a.bType == AML_REFVALUE ) { *v = *a.u.pstRef; v->bHeap = 0; if( v->bType == AML_NONE ) return Fail( "empty element" ); }
        else if( a.bType == AML_REFBYTE ) SetInt( v, *a.u.pb );
        else if( a.bType == AML_STR )
        {
            AMLNODE* n = a.dwLen < 120 ? AML_Find( f->pstScope, ( const char* ) a.u.pb ) : NULL;
            if( n == NULL ) return Fail( "DerefOf" );
            v->bType = AML_REFNODE;
            v->u.pstNode = n;
            if( !Resolve( v ) ) return FLOW_ERROR;
        }
        else
        {
            *v = a;
            if( v->bType == AML_REFNODE ) { v->dwLen = 0; if( !Resolve( v ) ) return FLOW_ERROR; }
            if( v->bType == AML_REFVALUE ) { AMLVALUE t = *v->u.pstRef; *v = t; }
        }
        return FLOW_NEXT;
    case 0x86:                  // Notify
        if( Target( f, &a ) || Number( f, &x ) ) return FLOW_ERROR;
        if( a.bType == AML_REFVALUE ) a = *a.u.pstRef;
        if( a.bType == AML_REFNODE && gs_pfNotify ) gs_pfNotify( a.u.pstNode, ( DWORD ) x );
        return FLOW_NEXT;
    case 0x87:                  // SizeOf
        if( Target( f, &a ) || !Resolve( &a ) ) return FLOW_ERROR;
        if( a.bType != AML_STR && a.bType != AML_BUF && a.bType != AML_PKG ) return Fail( "SizeOf" );
        SetInt( v, a.dwLen );
        return FLOW_NEXT;
    case 0x88: return Index( f, v );
    case 0x89:                  // Match
    {
        BYTE b1, b2;
        QWORD i;
        if( Value( f, &a ) || f->p >= f->pbEnd ) return FLOW_ERROR;
        b1 = *f->p++;
        if( Number( f, &x ) || f->p >= f->pbEnd ) return FLOW_ERROR;
        b2 = *f->p++;
        if( Number( f, &y ) || Number( f, &i ) ) return FLOW_ERROR;
        // [비트] 참 = 모든 비트가 1
        SetInt( v, ~0ULL );
        for( ; a.bType == AML_PKG && i < a.dwLen ; i++ )
            if( MatchOne( &a.u.pstElement[ i ], b1, x ) && MatchOne( &a.u.pstElement[ i ], b2, y ) ) { SetInt( v, i ); break; }
        return FLOW_NEXT;
    }
    case 0x8A: case 0x8B: case 0x8C: case 0x8D: case 0x8F:      // CreateDWordField...
    {
        AMLPATH p;
        if( Value( f, &a ) || Number( f, &x ) || !ReadPath( f, &p ) ) return FLOW_ERROR;
        if( a.bType != AML_BUF && a.bType != AML_STR ) return Fail( "CreateField" );
        AMLNODE* n = Create( f, &p, AMLN_BUFFIELD );
        if( n )
        {
            n->stValue.u.pb = a.u.pb;
            n->stValue.dwLen = a.dwLen;
            n->qwOffset = bOp == 0x8D ? x : x * 8;
            n->qwLength = bOp == 0x8A ? 32 : bOp == 0x8B ? 16 : bOp == 0x8C ? 8 : bOp == 0x8D ? 1 : 64;
        }
        return FLOW_NEXT;
    }
    case 0x8E:                  // ObjectType
    {
        static const BYTE s_vbType[ 9 ] = { 0, 6, 0, 8, 10, 5, 14, 9, 0 };
        if( Target( f, &a ) ) return FLOW_ERROR;
        for( int i = 0 ; i < 8 && ( a.bType == AML_REFVALUE || ( a.bType == AML_REFNODE && a.u.pstNode->bType == AMLN_NAME ) ) ; i++ )
        { AMLVALUE t = a.bType == AML_REFVALUE ? *a.u.pstRef : a.u.pstNode->stValue; a = t; }
        SetInt( v, a.bType <= AML_PKG ? a.bType : a.bType == AML_REFNODE ? s_vbType[ a.u.pstNode->bType ] : 14 );
        return FLOW_NEXT;
    }
    case 0x90: case 0x91:       // LAnd, LOr
        if( Number( f, &x ) || Number( f, &y ) ) return FLOW_ERROR;
        // [비트] 참 = 모든 비트가 1
        SetInt( v, ( bOp == 0x90 ? ( x && y ) : ( x || y ) ) ? ~0ULL : 0 );
        return FLOW_NEXT;
    case 0x92:                  // LNot
        if( Number( f, &x ) ) return FLOW_ERROR;
        // [비트] LNot : 0이면 참
        SetInt( v, x ? 0 : ~0ULL );
        return FLOW_NEXT;
    case 0x93: case 0x94: case 0x95:    // LEqual, LGreater, LLess
    {
        int i = 0;
        if( Value( f, &a ) || Value( f, &b ) || Compare( &a, &b, &i ) ) return FLOW_ERROR;
        // [비트] 비교 결과가 참이면 모든 비트를 1로 한다
        SetInt( v, ( bOp == 0x93 ? i == 0 : bOp == 0x94 ? i > 0 : i < 0 ) ? ~0ULL : 0 );
        return FLOW_NEXT;
    }
    case 0x96: case 0x97: case 0x98: case 0x99:     // ToBuffer, ToDecimalString, ToHexString, ToInteger
        if( Value( f, &a ) || Target( f, &stTarget ) ) return FLOW_ERROR;
        if( bOp == 0x96 ) { if( !ToBytes( &a, v, AML_BUF ) ) return FLOW_ERROR; }
        else if( bOp == 0x99 )
        {
            // [비트] 32(비트 5)를 켜서 'X'와 'x'를 함께 확인한다
            if( a.bType == AML_STR && !( a.dwLen > 1 && ( a.u.pb[ 1 ] | 32 ) == 'x' ) )
            {
                x = 0;
                for( DWORD i = 0 ; i < a.dwLen && a.u.pb[ i ] >= '0' && a.u.pb[ i ] <= '9' ; i++ ) x = x * 10 + a.u.pb[ i ] - '0';
            }
            else if( !ToInt( &a, &x ) ) return FLOW_ERROR;
            SetInt( v, x );
        }
        else if( bOp == 0x97 && a.bType == AML_INT )
        {
            char vc[ 24 ];
            int n = 24;
            x = a.qwInt;
            do vc[ --n ] = ( char )( '0' + x % 10 ), x /= 10; while( x );
            if( !NewBytes( v, AML_STR, 24 - n ) ) return FLOW_ERROR;
            memcpy( v->u.pb, vc + n, 24 - n );
        }
        else if( !ToBytes( &a, v, AML_STR ) ) return FLOW_ERROR;
        return Store( &stTarget, v ) ? FLOW_NEXT : FLOW_ERROR;
    case 0x9C:                  // ToString
        if( Value( f, &a ) || Number( f, &x ) || Target( f, &stTarget ) ) return FLOW_ERROR;
        if( a.bType != AML_BUF && a.bType != AML_STR ) return Fail( "ToString" );
        for( y = 0 ; y < a.dwLen && y < x && a.u.pb[ y ] ; ) y++;
        if( !NewBytes( v, AML_STR, ( DWORD ) y ) ) return FLOW_ERROR;
        memcpy( v->u.pb, a.u.pb, ( DWORD ) y );
        return Store( &stTarget, v ) ? FLOW_NEXT : FLOW_ERROR;
    case 0x9E:                  // Mid
        if( Value( f, &a ) || Number( f, &x ) || Number( f, &y ) || Target( f, &stTarget ) ) return FLOW_ERROR;
        if( a.bType != AML_BUF && a.bType != AML_STR ) return Fail( "Mid" );
        if( x > a.dwLen ) x = a.dwLen;
        if( y > a.dwLen - x ) y = a.dwLen - x;
        if( !NewBytes( v, a.bType, ( DWORD ) y ) ) return FLOW_ERROR;
        memcpy( v->u.pb, a.u.pb + x, ( DWORD ) y );
        return Store( &stTarget, v ) ? FLOW_NEXT : FLOW_ERROR;
    case 0x9F: return FLOW_CONTINUE;
    case 0xA5: return FLOW_BREAK;
    case 0xA3: case 0xCC: return FLOW_NEXT;
    case 0xA0:                  // If, Else
    {
        if( !PkgEnd( f, &pbEnd ) ) return Fail( "length" );
        if( Number( f, &x ) ) return FLOW_ERROR;
        r = FLOW_NEXT;
        if( x ) r = Block( f, pbEnd );
        f->p = pbEnd;
        if( r ) return r;
        if( f->p < f->pbEnd && *f->p == 0xA1 )
        {
            f->p++;
            if( !PkgEnd( f, &pbEnd ) ) return Fail( "length" );
            if( x == 0 ) r = Block( f, pbEnd );
            f->p = pbEnd;
        }
        return r;
    }
    case 0xA1:                  // Else without If
        if( !PkgEnd( f, &pbEnd ) ) return Fail( "length" );
        f->p = pbEnd;
        return FLOW_NEXT;
    case 0xA2:                  // While
    {
        if( !PkgEnd( f, &pbEnd ) ) return Fail( "length" );
        const BYTE* pbStart = f->p;
        r = FLOW_NEXT;
        while( 1 )
        {
            f->p = pbStart;
            if( Number( f, &x ) ) return FLOW_ERROR;
            if( x == 0 ) break;
            r = Block( f, pbEnd );
            if( r == FLOW_BREAK ) { r = FLOW_NEXT; break; }
            if( r == FLOW_CONTINUE ) r = FLOW_NEXT;
            if( r ) break;
        }
        f->p = pbEnd;
        return r;
    }
    case 0xA4:                  // Return
        if( ( r = Term( f, &a ) ) != 0 ) return r;
        if( a.bType == AML_REFNODE && a.dwLen == 0 && !Resolve( &a ) ) return FLOW_ERROR;
        f->stReturn = a;
        return FLOW_RETURN;
    }
    return Fail( "unknown operation" );
}

/**
 *  명령 하나 실행 (겹친 깊이 확인)
 *
 *  입력   : f (AMLFRAME*) - 실행 중인 메서드의 상태 (읽을 위치, 지역 변수, 인자)
 *  출력   : pstOut (AMLVALUE*) - 결과 값
 *  반환   : int - 실행 결과 (FLOW_...)
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) Power_Task() → StartFirmware() → AML_LoadTable() → Block() → Term()
 *  호출하는 곳 : Value(), Target(), FieldList(), Definition(), Extended(), TermInner(), Block()
 *  호출하는 함수 : Fail(), TermInner()
 */
static int Term( AMLFRAME* f, AMLVALUE* pstOut )
{
    if( gs_iNest >= AML_MAXNEST ) return Fail( "too deep" );
    gs_iNest++;
    int r = TermInner( f, pstOut );
    gs_iNest--;
    pstOut->bHeap = 0;
    return r;
}

/**
 *  끝 위치까지 명령을 차례로 실행
 *
 *  입력   : f (AMLFRAME*) - 실행 중인 메서드의 상태 (읽을 위치, 지역 변수, 인자)
 *           pbEnd (const BYTE*) - 끝 위치
 *  반환   : int - FLOW_NEXT, 도중에 멈추면 그 이유
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Power_Task() → StartFirmware() → AML_LoadTable() → Block()
 *  호출하는 곳 : Call(), Definition(), TermInner(), AML_LoadTable()
 *  호출하는 함수 : Term()
 */
static int Block( AMLFRAME* f, const BYTE* pbEnd )
{
    const BYTE* pbOld = f->pbEnd;
    AMLVALUE v;
    int r = FLOW_NEXT;
    f->pbEnd = pbEnd;
    while( f->p < pbEnd && r == FLOW_NEXT ) r = Term( f, &v );
    f->pbEnd = pbOld;
    return r;
}

// ----------------------------------------------------------------------------- interface
/**
 *  새 실행 준비
 *
 *  기능   : 임시 영역과 버릴 목록을 비우고 횟수와 시간 제한을 다시 시작한다
 *  입력   : 없음
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Power_Task() → StartFirmware() → AML_LoadTable() → Begin()
 *  호출하는 곳 : AML_LoadTable(), AML_Evaluate()
 *  호출하는 함수 : AllocateMemory(), FreeMemory(), GetTickCount()
 */
static BOOL Begin( void )
{
    if( gs_pbArena == NULL && ( gs_pbArena = ( BYTE* ) AllocateMemory( AML_ARENA ) ) == NULL ) return FALSE;
    while( gs_pstFree ) { AMLFREE* p = gs_pstFree; gs_pstFree = p->pstNext; FreeMemory( p ); }
    gs_dwArena = 0;
    gs_dwSteps = 0;
    gs_qwStart = GetTickCount();
    gs_iDepth = gs_iNest = 0;
    gs_pcError = "";
    return TRUE;
}

/**
 *  DSDT나 SSDT를 읽어 이름 트리에 더하기
 *
 *  입력   : pvTable (const void*) - 표의 시작 (36바이트 헤더 포함)
 *  반환   : BOOL - 끝까지 읽었으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Power_Task() → StartFirmware() → AML_LoadTable()
 *  호출하는 곳 : StartFirmware()
 *  호출하는 함수 : Begin(), AllocateMemory(), memset(), Create(), Block(), FreeMemory()
 */
BOOL AML_LoadTable( const void* pvTable )
{
    static const char* const vpcScope[] = { "_SB_", "_GPE", "_PR_", "_SI_", "_TZ_" };
    const BYTE* pb = ( const BYTE* ) pvTable;
    DWORD dwLength = *( const DWORD* )( pb + 4 );
    if( dwLength < 36 || dwLength > 16 * 1024 * 1024 || !Begin() ) return FALSE;
    AMLFRAME* f = ( AMLFRAME* ) AllocateMemory( sizeof( AMLFRAME ) );
    if( f == NULL ) return FALSE;
    memset( f, 0, sizeof( *f ) );
    f->bLoad = TRUE;
    f->pstScope = &gs_stRoot;
    for( int i = 0 ; i < 5 ; i++ )
    {
        AMLPATH p = { FALSE, 0, 1, ( const BYTE* ) vpcScope[ i ] };
        Create( f, &p, i == 0 ? AMLN_DEVICE : AMLN_SCOPE );
    }
    f->p = pb + 36;
    f->pbEnd = pb + dwLength;
    // The width of the integers comes from the first table
    static BOOL s_b32 = FALSE, s_bFirst = TRUE;
    if( s_bFirst ) { s_b32 = pb[ 8 ] < 2; s_bFirst = FALSE; }
    gs_b32 = s_b32;
    int r = Block( f, f->pbEnd );
    FreeMemory( f );
    return r != FLOW_ERROR;
}

/**
 *  이름으로 노드 찾기
 *
 *  입력   : pstScope (AMLNODE*) - 시작할 위치. NULL이면 맨 위
 *           pcPath (const char*) - 경로. '\'로 시작하면 맨 위부터, 이름은 '.'으로 나눈다
 *  반환   : AMLNODE* - 노드, 없으면 NULL
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Power_Task() → StartFirmware() → AML_Find()
 *  호출하는 곳 : TermInner(), AML_EvaluateInt(), FindAcpiBacklight(), ApplyBrightness(), ReadBattery(), RunInit(), FindECPorts(), StartFirmware(), PollEC()
 *  호출하는 함수 : Child()
 */
AMLNODE* AML_Find( AMLNODE* pstScope, const char* pcPath )
{
    AMLNODE* n = pstScope;
    if( n == NULL || *pcPath == '\\' ) n = &gs_stRoot;
    if( *pcPath == '\\' ) pcPath++;
    while( *pcPath && n )
    {
        BYTE vb[ 4 ] = { '_', '_', '_', '_' };
        for( int i = 0 ; *pcPath && *pcPath != '.' ; i++, pcPath++ ) if( i < 4 ) vb[ i ] = ( BYTE ) *pcPath;
        if( *pcPath == '.' ) pcPath++;
        n = Child( n, vb );
    }
    return n;
}

/**
 *  값을 읽거나 메서드 실행하기
 *
 *  입력   : pstNode (AMLNODE*) - AML_Find()로 찾은 노드. NULL이면 실패
 *           iArgs (int) - 인자의 수
 *           pqwArgs (const QWORD*) - 정수 인자들
 *  출력   : pstResult (AMLVALUE*) - 결과. 다음 실행 전까지만 쓸 수 있다. NULL이면 버린다
 *  반환   : BOOL - 성공하면 TRUE. 실패 원인은 AML_LastError()로 알 수 있다
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Power_Task() → StartFirmware() → AML_Evaluate()
 *  호출하는 곳 : AML_EvaluateInt(), FindAcpiBacklight(), ApplyBrightness(), ReadBattery(), RunInit(), FindECPorts(), StartFirmware(), PollEC()
 *  호출하는 함수 : Begin(), memset(), SetInt(), Call(), Resolve()
 */
BOOL AML_Evaluate( AMLNODE* pstNode, int iArgs, const QWORD* pqwArgs, AMLVALUE* pstResult )
{
    AMLVALUE vstArgs[ 7 ], stDummy;
    if( pstNode == NULL || !Begin() ) return FALSE;
    if( pstResult == NULL ) pstResult = &stDummy;
    memset( pstResult, 0, sizeof( *pstResult ) );
    gs_b32 = FALSE;
    if( pstNode->bType == AMLN_METHOD )
    {
        for( int i = 0 ; i < 7 ; i++ ) SetInt( &vstArgs[ i ], i < iArgs ? pqwArgs[ i ] : 0 );
        gs_b32 = pstNode->b32;
        if( Call( pstNode, vstArgs, pstResult ) ) return FALSE;
        return Resolve( pstResult );
    }
    pstResult->bType = AML_REFNODE;
    pstResult->u.pstNode = pstNode;
    return Resolve( pstResult );
}

/**
 *  이름의 값을 정수로 읽기
 *
 *  입력   : pstScope (AMLNODE*) - 장치
 *           pcName (const char*) - 이름 (네 글자)
 *  출력   : pqwResult (QWORD*) - 정수
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Power_Task() → AML_EvaluateInt()
 *  호출하는 곳 : FindAcpiBacklight(), ReadBattery(), Power_Task()
 *  호출하는 함수 : AML_Evaluate(), AML_Find(), ToInt()
 */
BOOL AML_EvaluateInt( AMLNODE* pstScope, const char* pcName, QWORD* pqwResult )
{
    AMLVALUE v;
    return AML_Evaluate( AML_Find( pstScope, pcName ), 0, NULL, &v ) && ToInt( &v, pqwResult );
}

/**
 *  패키지의 한 칸을 정수로 읽기
 *
 *  입력   : p (const AMLVALUE*) - 패키지 값
 *           dwIndex (DWORD) - 칸 번호 (0부터)
 *  출력   : pqwResult (QWORD*) - 정수
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Power_Task() → FindAcpiBacklight() → AML_PackageInt()
 *  호출하는 곳 : FindAcpiBacklight(), ReadBattery()
 *  호출하는 함수 : ToInt()
 */
BOOL AML_PackageInt( const AMLVALUE* p, DWORD dwIndex, QWORD* pqwResult )
{
    if( p->bType != AML_PKG || dwIndex >= p->dwLen || p->u.pstElement[ dwIndex ].bType == AML_NONE ) return FALSE;
    return ToInt( &p->u.pstElement[ dwIndex ], pqwResult );
}

/**
 *  다음 장치 찾기 (트리 전체를 차례로)
 *
 *  입력   : n (AMLNODE*) - 지금 장치. NULL이면 처음부터
 *  반환   : AMLNODE* - 다음 장치, 더 없으면 NULL
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Power_Task() → StartFirmware() → AML_NextDevice()
 *  호출하는 곳 : FindAcpiBacklight(), StartFirmware()
 */
AMLNODE* AML_NextDevice( AMLNODE* n )
{
    if( n == NULL ) n = &gs_stRoot;
    while( 1 )
    {
        if( n->pstChild ) n = n->pstChild;
        else
        {
            while( n && n->pstNext == NULL ) n = n->pstParent;
            if( n == NULL ) return NULL;
            n = n->pstNext;
        }
        if( n->bType == AMLN_DEVICE ) return n;
    }
}

/**
 *  부모 노드
 *
 *  입력   : n (AMLNODE*) - 이름 트리의 노드
 *  반환   : AMLNODE* - 부모, 맨 위면 NULL
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Power_Task() → FindAcpiBacklight() → AML_Parent()
 *  호출하는 곳 : FindAcpiBacklight(), RunInit()
 */
AMLNODE* AML_Parent( AMLNODE* n ) { return n->pstParent; }
/**
 *  노드의 종류
 *
 *  입력   : n (AMLNODE*) - 이름 트리의 노드
 *  반환   : int - AMLN_... 값
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
int AML_NodeType( AMLNODE* n ) { return n->bType; }

/**
 *  노드의 전체 경로 만들기
 *
 *  입력   : n (AMLNODE*) - 이름 트리의 노드
 *           iCapacity (int) - pcOut의 크기
 *  출력   : pcOut (char*) - "이름.이름.이름" 모양의 경로
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Power_Task() → StartFirmware() → RunInit() → AML_PathName()
 *  호출하는 곳 : RunInit()
 *  호출하는 함수 : memcpy()
 */
void AML_PathName( AMLNODE* n, char* pcOut, int iCapacity )
{
    AMLNODE* vpst[ 16 ];
    int c = 0, o = 0;
    for( ; n && n->pstParent && c < 16 ; n = n->pstParent ) vpst[ c++ ] = n;
    while( c-- && o + 6 < iCapacity )
    {
        if( o ) pcOut[ o++ ] = '.';
        memcpy( pcOut + o, vpst[ c ]->vcName, 4 );
        o += 4;
    }
    pcOut[ o ] = '\0';
}

/**
 *  값이 하드웨어 ID와 같은가
 *
 *  입력   : v (const AMLVALUE*) - 문자열 또는 압축된 EISA ID(32비트)
 *           pcID (const char*) - "PNP0C0A" 같은 ID
 *  반환   : BOOL - 같으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Power_Task() → StartFirmware() → AML_HasID() → SameID()
 *  호출하는 곳 : AML_HasID()
 *  호출하는 함수 : strlen(), memcmp()
 */
static BOOL SameID( const AMLVALUE* v, const char* pcID )
{
    if( v->bType == AML_STR ) return v->dwLen == ( DWORD ) strlen( pcID ) && memcmp( v->u.pb, pcID, v->dwLen ) == 0;
    if( v->bType != AML_INT ) return FALSE;
    DWORD d = ( DWORD ) v->qwInt;
    // [비트] 바이트 순서를 뒤집는다
    d = ( d >> 24 ) | ( ( d >> 8 ) & 0xFF00 ) | ( ( d << 8 ) & 0xFF0000 ) | ( d << 24 );
    char vc[ 8 ];
    // [비트] 첫 글자 : 비트 30~26의 5비트에 0x40을 더하면 대문자다
    vc[ 0 ] = ( char )( 0x40 + ( ( d >> 26 ) & 31 ) );
    // [비트] 두 번째 글자 : 비트 25~21
    vc[ 1 ] = ( char )( 0x40 + ( ( d >> 21 ) & 31 ) );
    // [비트] 세 번째 글자 : 비트 20~16
    vc[ 2 ] = ( char )( 0x40 + ( ( d >> 16 ) & 31 ) );
    // [비트] 나머지 16비트는 16진수 네 자리다
    for( int i = 0 ; i < 4 ; i++ ) vc[ 3 + i ] = "0123456789ABCDEF"[ ( d >> ( 12 - i * 4 ) ) & 15 ];
    return strlen( pcID ) == 7 && memcmp( vc, pcID, 7 ) == 0;
}

/**
 *  장치의 하드웨어 ID 확인
 *
 *  기능   : _HID와 _CID가 고정된 값일 때만 본다 (메서드는 실행하지 않는다)
 *  입력   : pstDevice (AMLNODE*) - 장치
 *           pcID (const char*) - "PNP0C0A" 같은 ID
 *  반환   : BOOL - 맞으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Power_Task() → StartFirmware() → AML_HasID()
 *  호출하는 곳 : PciAddress(), StartFirmware()
 *  호출하는 함수 : Child(), SameID()
 */
BOOL AML_HasID( AMLNODE* pstDevice, const char* pcID )
{
    AMLNODE* n = Child( pstDevice, ( const BYTE* ) "_HID" );
    if( n && n->bType == AMLN_NAME && SameID( &n->stValue, pcID ) ) return TRUE;
    n = Child( pstDevice, ( const BYTE* ) "_CID" );
    if( n == NULL || n->bType != AMLN_NAME ) return FALSE;
    if( n->stValue.bType == AML_PKG )
    {
        for( DWORD i = 0 ; i < n->stValue.dwLen ; i++ ) if( SameID( &n->stValue.u.pstElement[ i ], pcID ) ) return TRUE;
        return FALSE;
    }
    return SameID( &n->stValue, pcID );
}

/**
 *  펌웨어가 보내는 알림을 받을 함수 정하기
 *
 *  입력   : pfNotify (AML_NOTIFY) - 장치와 알림 번호를 받는 함수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Power_Task() → StartFirmware() → AML_SetNotify()
 *  호출하는 곳 : StartFirmware()
 */
void AML_SetNotify( AML_NOTIFY pfNotify ) { gs_pfNotify = pfNotify; }
