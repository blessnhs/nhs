/**
 *  파일 : AppUsage.c
 *
 *  전체 기능 : 컴퓨터를 켠 뒤의 사용 시간과 앱별 사용 시간 세기
 *    작업 표시줄 태스크가 1초마다 AppUsage_Tick()을 부르면, 지난 시간을 맨 앞에 있는 창의 앱에 더한다
 *    웹 브라우저는 보고 있는 사이트(유튜브, 네이버 등)별로 나눈다. 열린 창이 없으면 "바탕화면"이다
 *    화면이 꺼진 절전 동안은 세지 않는다. 디스크에 저장하지 않으므로 다시 켜면 0부터 시작한다
 *    작업 표시줄 태스크 하나만 쓰므로 잠그지 않는다
 *
 *  이 파일을 쓰는 곳 : PanelPixel.h (Panel.c)
 */
#include "AppUsage.h"
#include "Window.h"
#include "Power.h"
#include "Utility.h"
#include "WIN32/Win32API.h"
#include "WIN32/PELoader.h"

typedef struct { const char* pcKey; const char* pcName; int iIcon; } USAGENAME;

// 실행 파일 이름 -> 표시할 이름 (WinApps/app_names.h와 같은 이름)
static const USAGENAME gs_vstExe[] =
{
    { "webbrowser.exe",  "웹 브라우저",   9 },  { "explorer.exe",    "파일 탐색기",  0 },
    { "videoplayer.exe", "동영상 재생",  16 },  { "musicplayer.exe", "음악 재생",   16 },
    { "imageviewer.exe", "이미지 보기",   6 },  { "jgedit.exe",      "문서 편집기",  1 },
    { "jgdoc.exe",       "문서(DOCX)",    1 },  { "jgsheet.exe",     "표(XLSX)",     1 },
    { "pdfviewer.exe",   "PDF 보기",      1 },  { "hexedit.exe",     "헥스 편집기",  1 },
    { "filediff.exe",    "파일 비교",     1 },  { "jgmail.exe",      "메일",         9 },
    { "paint.exe",       "그림판",       21 },  { "calc.exe",        "계산기",      20 },
    { "filefind.exe",    "파일 찾기",    19 },  { "jgtorrent.exe",   "토렌트",      18 },
    { "calendar.exe",    "달력",          1 },  { "clock.exe",       "시계",         8 },
    { "rescue.exe",      "구조 도구",     0 },  { "recorder.exe",    "녹음기",      16 },
    { "backup.exe",      "백업",          0 },  { "zipmgr.exe",      "압축",         0 },
    { "jgai.exe",        "AI 비서",       9 },
    { "netshare.exe",    "공유 폴더",     0 },  { "print.exe",       "인쇄",         1 },
    { "taskmgr.exe",     "작업 관리자",   4 },  { "launcher.exe",    "모든 앱",     17 },
    { "devmgr.exe",      "장치 관리자",   8 },  { "display.exe",     "해상도",       8 },
    { "wallpaper.exe",   "바탕화면 그림", 8 },  { "wifimgr.exe",     "무선랜",       8 },
    { "screenshot.exe",  "화면 캡처",     6 },  { "selftest.exe",    "하드웨어 점검", 4 },
    { "ppsspp.exe",      "PSP 게임",     15 },  { "jgblocks.exe",    "JG 블록 (게임)", 15 },
    { "jgrobot.exe",     "JG 로봇 (게임)", 15 }, { "winsnake.exe",   "뱀 게임",     15 },
    { "starcraft.exe",   "StarCraft: JG (게임)", 15 }, { "kb.exe",   "King's Bounty (게임)", 15 },
};

// 사이트 주소의 끝 -> 표시할 이름. 앞의 것이 먼저다
static const USAGENAME gs_vstSite[] =
{
    { "youtube.com",      "유튜브",      16 }, { "youtu.be",         "유튜브",    16 },
    { "comic.naver.com",  "네이버 웹툰",  6 }, { "mail.naver.com",   "네이버 메일", 9 },
    { "naver.com",        "네이버",       9 }, { "docs.google.com",  "구글 문서",  1 },
    { "drive.google.com", "구글 드라이브", 0 }, { "mail.google.com",  "Gmail",      9 },
    { "google.com",       "구글",         9 }, { "google.co.kr",     "구글",       9 },
};

// 커널에 들어 있는 창의 제목 -> 표시할 이름
static const USAGENAME gs_vstTitle[] =
{
    { "Console Shell for GUI",       "콘솔",          5 },
    { "Remote Desktop (VNC Client)", "원격 데스크톱", 7 },
    { "USB Camera (UVC Live)",       "USB 카메라",   10 },
};

static APPUSAGE gs_vstUsage[ APPUSAGE_MAX ];
static int   gs_iUsageCount = 0, gs_iUsageNow = -1;
static QWORD gs_qwUsageTotal = 0;

/**
 *  글자가 같은가 (영문 대소문자는 가리지 않는다)
 *
 *  입력   : a (const char*) - 글자 1
 *           b (const char*) - 글자 2
 *  반환   : BOOL - 같으면 TRUE
 *  콜스택 : (태스크) ApplicationPanelGUITask() → PxTick() → AppUsage_Tick() → UsageIdentify() → UsageSame()
 *  호출하는 곳 : UsageIdentify()
 */
static BOOL UsageSame( const char* a, const char* b )
{
    for( ; ; a++, b++ )
    {
        char x = *a >= 'A' && *a <= 'Z' ? *a + 32 : *a, y = *b >= 'A' && *b <= 'Z' ? *b + 32 : *b;
        if( x != y ) return FALSE;
        if( x == '\0' ) return TRUE;
    }
}

/**
 *  글자를 자리에 맞게 복사하기. 한글이 가운데에서 잘리지 않게 한다
 *
 *  입력   : pcIn (const char*) - UTF-8 글자
 *  출력   : pcOut (char*) - APPUSAGE_NAME 바이트의 버퍼
 *  반환   : 없음
 *  콜스택 : (태스크) ApplicationPanelGUITask() → PxTick() → AppUsage_Tick() → UsageIdentify() → UsageCopy()
 *  호출하는 곳 : UsageIdentify()
 */
static void UsageCopy( char* pcOut, const char* pcIn )
{
    int n = 0;
    while( pcIn[ n ] && n < APPUSAGE_NAME - 1 ) { pcOut[ n ] = pcIn[ n ]; n++; }
    // [비트] 위 2비트가 10이면 UTF-8 글자의 뒷부분이다. 글자의 첫 바이트까지 물러난다
    if( pcIn[ n ] ) while( n > 0 && ( pcIn[ n ] & 0xC0 ) == 0x80 ) n--;
    pcOut[ n ] = '\0';
}

/**
 *  창의 앱 이름과 그림 알아내기
 *
 *  입력   : pstWindow (const WINDOW_SNAPSHOT*) - 맨 앞의 창
 *  출력   : pcName (char*) - 이름 (UTF-8, APPUSAGE_NAME 바이트)
 *           piIcon (int*) - 그림 번호
 *  반환   : 없음
 *  콜스택 : (태스크) ApplicationPanelGUITask() → PxTick() → AppUsage_Tick() → UsageIdentify()
 *  호출하는 곳 : AppUsage_Tick()
 *  호출하는 함수 : Win32_GetTaskApp(), UsageSame(), UsageCopy(), strlen()
 */
static void UsageIdentify( const WINDOW_SNAPSHOT* pstWindow, char* pcName, int* piIcon )
{
    char vcExe[ 64 ], vcSite[ 64 ];
    int i;
    *piIcon = 17;
    if( Win32_GetTaskApp( pstWindow->qwTaskID, vcExe, sizeof( vcExe ), vcSite, sizeof( vcSite ) ) )
    {
        if( vcSite[ 0 ] )       // 웹 브라우저가 알려 준 사이트
        {
            int n = strlen( vcSite );
            for( i = 0 ; i < ( int )( sizeof( gs_vstSite ) / sizeof( gs_vstSite[ 0 ] ) ) ; i++ )
            {
                int k = strlen( gs_vstSite[ i ].pcKey );
                if( n < k || UsageSame( vcSite + n - k, gs_vstSite[ i ].pcKey ) == FALSE ) continue;
                if( n > k && vcSite[ n - k - 1 ] != '.' ) continue;
                UsageCopy( pcName, gs_vstSite[ i ].pcName );
                *piIcon = gs_vstSite[ i ].iIcon;
                return;
            }
            UsageCopy( pcName, memcmp( vcSite, "www.", 4 ) == 0 ? vcSite + 4 : vcSite );
            *piIcon = 9;
            return;
        }
        for( i = 0 ; i < ( int )( sizeof( gs_vstExe ) / sizeof( gs_vstExe[ 0 ] ) ) ; i++ )
            if( UsageSame( vcExe, gs_vstExe[ i ].pcKey ) )
            {
                UsageCopy( pcName, gs_vstExe[ i ].pcName );
                *piIcon = gs_vstExe[ i ].iIcon;
                return;
            }
        UsageCopy( pcName, vcExe );
        return;
    }
    for( i = 0 ; i < ( int )( sizeof( gs_vstTitle ) / sizeof( gs_vstTitle[ 0 ] ) ) ; i++ )
        if( UsageSame( pstWindow->vcTitle, gs_vstTitle[ i ].pcKey ) )
        {
            UsageCopy( pcName, gs_vstTitle[ i ].pcName );
            *piIcon = gs_vstTitle[ i ].iIcon;
            return;
        }
    // 설정 창의 제목은 커널 글자(EUC-KR)로 바뀌어 있다
    char vcKr[ 16 ];
    if( UsageSame( pstWindow->vcTitle, Win32_Utf8ToKr( "설정", vcKr, sizeof( vcKr ) ) ) )
    {
        UsageCopy( pcName, "설정" );
        *piIcon = 8;
        return;
    }
    // [비트] 비트 7이 1이면 영문이 아니다. UTF-8이 아니므로 이름으로 쓰지 않는다
    for( i = 0 ; pstWindow->vcTitle[ i ] ; i++ ) if( pstWindow->vcTitle[ i ] & 0x80 ) break;
    UsageCopy( pcName, i > 0 && pstWindow->vcTitle[ i ] == '\0' ? pstWindow->vcTitle : "그 밖의 창" );
}

/**
 *  지난 시간을 맨 앞에 있는 창의 앱에 더하기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → PxTick() → AppUsage_Tick()
 *  호출하는 곳 : PxTick()
 *  호출하는 함수 : GetTickCount(), Power_IsAsleep(), GetWindowListSnapshot(), UsageIdentify(), strcpy()
 */
void AppUsage_Tick( void )
{
    static QWORD s_qwLast = 0;
    static WINDOW_SNAPSHOT s_vst[ 32 ];
    char vcName[ APPUSAGE_NAME ];
    int iIcon = 17, i, n;
    QWORD qwNow = GetTickCount(), qwPast = s_qwLast ? qwNow - s_qwLast : 0;
    s_qwLast = qwNow;
    if( Power_IsAsleep() ) return;

    UsageCopy( vcName, "바탕화면" );
    n = GetWindowListSnapshot( s_vst, 32 );
    for( i = 0 ; i < n && s_vst[ i ].bIsTop == FALSE ; i++ ) ;
    if( i < n ) UsageIdentify( &s_vst[ i ], vcName, &iIcon );

    for( i = 0 ; i < gs_iUsageCount && strcmp( gs_vstUsage[ i ].vcName, vcName ) != 0 ; i++ ) ;
    if( i == gs_iUsageCount )
    {
        if( gs_iUsageCount < APPUSAGE_MAX )
        {
            // 마지막 한 자리는 "그 밖"으로 남겨 둔다
            if( gs_iUsageCount == APPUSAGE_MAX - 1 ) { UsageCopy( vcName, "그 밖" ); iIcon = 17; }
            strcpy( gs_vstUsage[ i ].vcName, vcName );
            gs_vstUsage[ i ].iIcon = iIcon;
            gs_vstUsage[ i ].qwMs = 0;
            gs_iUsageCount++;
        }
        else i = APPUSAGE_MAX - 1;
    }
    gs_vstUsage[ i ].qwMs += qwPast;
    gs_qwUsageTotal += qwPast;
    gs_iUsageNow = i;
}

/**
 *  켠 뒤 지금까지의 사용 시간 (절전 동안은 뺀다)
 *
 *  입력   : 없음
 *  반환   : QWORD - 1000분의 1초
 *  콜스택 : (태스크) ApplicationPanelGUITask() → PxTick() → PxUsageRow() → AppUsage_TotalMs()
 *  호출하는 곳 : PxUsageRow(), PxUsageDraw()
 */
QWORD AppUsage_TotalMs( void ) { return gs_qwUsageTotal; }

/**
 *  앱별 사용 시간을 오래 쓴 것부터 받기
 *
 *  입력   : iMax (int) - 받을 수 있는 수
 *  출력   : pstOut (APPUSAGE*) - 받을 배열
 *           piNow (int*) - 지금 쓰는 앱의 자리, 배열에 없으면 -1
 *  반환   : int - 받은 수
 *  콜스택 : (태스크) ApplicationPanelGUITask() → PxTick() → PxUsageDraw() → AppUsage_GetList()
 *  호출하는 곳 : PxUsageDraw()
 */
int AppUsage_GetList( APPUSAGE* pstOut, int iMax, int* piNow )
{
    BOOL vbTaken[ APPUSAGE_MAX ] = { FALSE, };
    int n = 0;
    *piNow = -1;
    while( n < iMax && n < gs_iUsageCount )
    {
        int iBest = -1;
        for( int i = 0 ; i < gs_iUsageCount ; i++ )
            if( vbTaken[ i ] == FALSE && ( iBest < 0 || gs_vstUsage[ i ].qwMs > gs_vstUsage[ iBest ].qwMs ) ) iBest = i;
        vbTaken[ iBest ] = TRUE;
        if( iBest == gs_iUsageNow ) *piNow = n;
        pstOut[ n++ ] = gs_vstUsage[ iBest ];
    }
    return n;
}

/**
 *  시간을 "시:분:초"로 쓰기
 *
 *  입력   : qwMs (QWORD) - 1000분의 1초
 *  출력   : pcOut (char*) - 16바이트 이상의 버퍼
 *  반환   : 없음
 *  콜스택 : (태스크) ApplicationPanelGUITask() → PxTick() → PxUsageRow() → AppUsage_Format()
 *  호출하는 곳 : PxUsageRow(), PxUsageDraw()
 *  호출하는 함수 : sprintf()
 */
void AppUsage_Format( QWORD qwMs, char* pcOut )
{
    int s = ( int )( qwMs / 1000 ), m = s / 60 % 60;
    sprintf( pcOut, "%d:%d%d:%d%d", s / 3600, m / 10, m % 10, s % 60 / 10, s % 10 );
}
