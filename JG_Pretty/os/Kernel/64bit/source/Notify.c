#include "Notify.h"
#include "Window.h"
#include "Graphics.h"
#include "Font.h"
#include "Task.h"
#include "Utility.h"
#include "Synchronization.h"
#include "RTC.h"
#include "Panel.h"
#include "UserSettings.h"
#include "DebugLog.h"
#include "FS/vfs.h"
#include "FS/smb.h"
#include "AUDIO/hda.h"
#include "AUDIO/ac97.h"
#include "USB/usb_audio.h"
#include "WIN32/Win32API.h"
#include "PixelArt.h"

#define NOTIFY_KEEP     12      // messages in the list
#define NOTIFY_TOASTS   3       // on the screen at the same time
#define NOTIFY_MS       7000
#define TOAST_W         344
#define TOAST_H         84
#define LIST_W          384
#define LIST_ROW        52
#define LIST_HEAD       34

typedef struct
{
    QWORD qwNumber;             // counts up, 0 = empty
    QWORD qwWindow;             // window to bring to the front
    char  vcTitle[ 64 ];        // Korean in two bytes, as the font draws it
    char  vcText[ 160 ];
    char  vcExe[ 32 ];
    BYTE  bHour, bMinute;
} NOTIFYITEM;

typedef struct
{
    QWORD qwWindowID;           // WINDOW_INVALIDID = free
    QWORD qwEndTick;
    NOTIFYITEM stItem;
} TOAST;

static NOTIFYITEM gs_vstItem[ NOTIFY_KEEP ];    // message n is in slot n % NOTIFY_KEEP
static volatile QWORD gs_qwPosted = 0;
static QWORD gs_qwShown = 0, gs_qwRead = 0, gs_qwCleared = 0;
static SPINLOCK gs_stLock;
static TOAST gs_vstToast[ NOTIFY_TOASTS ] =
    { { WINDOW_INVALIDID }, { WINDOW_INVALIDID }, { WINDOW_INVALIDID } };
static QWORD gs_qwList = WINDOW_INVALIDID;
static QWORD gs_vqwListed[ NOTIFY_KEEP ];
static int gs_iListed = 0;

static void CopyText( char* pcOut, const char* pcIn, int iCapacity )
{
    int i = 0;
    for( ; pcIn && pcIn[ i ] && i < iCapacity - 1 ; i++ )
        pcOut[ i ] = ( pcIn[ i ] == '\n' || pcIn[ i ] == '\r' || pcIn[ i ] == '\t' ) ? ' ' : pcIn[ i ];
    pcOut[ i ] = '\0';
}

static void Post( const char* pcTitleKr, const char* pcTextKr, const char* pcExe, QWORD qwWindowID )
{
    NOTIFYITEM stItem;
    BYTE bSecond;
    MemSet( &stItem, 0, sizeof( stItem ) );
    CopyText( stItem.vcTitle, pcTitleKr, sizeof( stItem.vcTitle ) );
    CopyText( stItem.vcText, pcTextKr, sizeof( stItem.vcText ) );
    CopyText( stItem.vcExe, pcExe, sizeof( stItem.vcExe ) );
    stItem.qwWindow = qwWindowID;
    ReadRTCTime( &stItem.bHour, &stItem.bMinute, &bSecond );
    LockForSpinLock( &gs_stLock );
    stItem.qwNumber = gs_qwPosted + 1;
    gs_vstItem[ stItem.qwNumber % NOTIFY_KEEP ] = stItem;
    gs_qwPosted++;
    UnlockForSpinLock( &gs_stLock );
}

void Notify_Post( const char* pcTitle, const char* pcText, const char* pcExe, QWORD qwWindowID )
{
    char vcTitle[ 96 ], vcText[ 240 ];
    Post( Win32_Utf8ToKr( pcTitle ? pcTitle : "", vcTitle, sizeof( vcTitle ) ),
          Win32_Utf8ToKr( pcText ? pcText : "", vcText, sizeof( vcText ) ), pcExe, qwWindowID );
}

static BOOL GetItem( QWORD qwNumber, NOTIFYITEM* pstOut )
{
    LockForSpinLock( &gs_stLock );
    *pstOut = gs_vstItem[ qwNumber % NOTIFY_KEEP ];
    UnlockForSpinLock( &gs_stLock );
    return pstOut->qwNumber == qwNumber;
}

// Draw up to iLines lines. A Korean character has two bytes and is never cut in the middle.
static void DrawLines( QWORD wid, int x, int y, COLOR stColor, const char* pc, int iColumns, int iLines )
{
    int iLength = kStrLen( pc );
    for( int iLine = 0 ; iLine < iLines && iLength > 0 ; iLine++ )
    {
        int n = 0, iSpace = 0;
        while( n < iLength )
        {
            int iStep = ( ( BYTE ) pc[ n ] >= 0x80 && n + 1 < iLength ) ? 2 : 1;
            if( n + iStep > iColumns ) break;
            n += iStep;
            if( n < iLength && pc[ n ] == ' ' ) iSpace = n;
        }
        if( n < iLength && iSpace > iColumns / 2 && iLine + 1 < iLines ) n = iSpace;
        DrawText( wid, x, y, stColor, COLOR_TRANSPARENT, pc, n );
        while( n < iLength && pc[ n ] == ' ' ) n++;
        pc += n;
        iLength -= n;
        y += 18;
    }
}

static void PlayPing( void )
{
    if( !g_stUserSettings.iNotifySound || HDA_IsMuted() ) return;
    if( HDA_IsAvailable() ) { HDA_PlayTone( 880, 70 ); HDA_PlayTone( 1175, 110 ); }
    else if( AC97_IsAvailable() ) AC97_PlayTone( 988, 120 );
    else if( USB_Audio_IsAvailable() ) USB_Audio_PlayTone( 988, 120 );
}

static void Activate( const NOTIFYITEM* pst )
{
    if( pst->qwWindow != WINDOW_INVALIDID && IsWindowExist( pst->qwWindow ) )
    {
        RestoreWindow( pst->qwWindow );
        MoveWindowToTop( pst->qwWindow );
    }
    else if( pst->vcExe[ 0 ] ) Panel_LaunchWinApp( pst->vcExe );
}

// Window of the pixel theme: frame and a small picture
static void PixelBack( QWORD wid, int iSprite, int x, int y )
{
    WINDOW* pst = GetWindowWithWindowLock( wid );
    if( pst == NULL ) return;
    PXBUF b = { pst->pstWindowBuffer, GetRectangleWidth( &pst->stArea ), GetRectangleHeight( &pst->stArea ) };
    Px_Fill( &b, 0, 0, b.w - 1, b.h - 1, RGB( 48, 54, 92 ) );
    Px_Frame( &b, 0, 0, b.w - 1, b.h - 1, RGB( 238, 244, 252 ) );
    if( iSprite >= 0 ) Px_Sprite( &b, iSprite, x, y, 2, 0 );
    Unlock( &pst->stLock );
}

static void ShowToast( TOAST* pstToast, int iSlot )
{
    RECT stScreen;
    const GUI_THEME_PALETTE* pal = GetGUIThemePalette( GetGUITheme() );
    GetScreenArea( &stScreen );
    int x = GetRectangleWidth( &stScreen ) - TOAST_W - 12;
    int y = GetRectangleHeight( &stScreen ) - APPLICATIONPANEL_HEIGHT - ( iSlot + 1 ) * ( TOAST_H + 8 ) - 4;
    QWORD wid = CreateWindow( x, y, TOAST_W, TOAST_H, WINDOW_FLAGS_OVERLAY, "Notification" );
    pstToast->qwWindowID = wid;
    if( wid == WINDOW_INVALIDID ) return;
    pstToast->qwEndTick = GetTickCount() + NOTIFY_MS;
    if( Panel_IsPixel() )
    {
        BOOL bMove = g_stUserSettings.iDeskAnim != 0;
        PixelBack( wid, PX_BELL, 16, 26 );
        DrawLines( wid, 58, 13, RGB( 84, 76, 180 ), pstToast->stItem.vcTitle, ( TOAST_W - 96 ) / FONT_ENGLISHWIDTH, 1 );
        DrawText( wid, TOAST_W - 24, 11, RGB( 74, 88, 128 ), COLOR_TRANSPARENT, "x", 1 );
        DrawLines( wid, 58, 35, RGB( 48, 54, 92 ), pstToast->stItem.vcText, ( TOAST_W - 72 ) / FONT_ENGLISHWIDTH, 2 );
        if( bMove ) MoveWindow( wid, x, y + 36 );
        ShowWindow( wid, TRUE );
        static const signed char vbStep[] = { 22, 10, 2, -6, -3, 0 };       // it jumps up
        for( int i = 0 ; bMove && i < ( int ) sizeof( vbStep ) ; i++ )
        {
            Sleep( 18 );
            MoveWindow( wid, x, y + vbStep[ i ] );
        }
        return;
    }
    DrawRect( wid, 0, 0, TOAST_W - 1, TOAST_H - 1, pal->stPanelBg, TRUE );
    DrawRect( wid, 0, 0, TOAST_W - 1, TOAST_H - 1, pal->stDesktopAccent, FALSE );
    DrawRect( wid, 0, 0, 4, TOAST_H - 1, pal->stDesktopAccent, TRUE );
    DrawLines( wid, 16, 10, pal->stDesktopAccent, pstToast->stItem.vcTitle, ( TOAST_W - 52 ) / FONT_ENGLISHWIDTH, 1 );
    DrawText( wid, TOAST_W - 20, 8, pal->stPanelText, COLOR_TRANSPARENT, "x", 1 );
    DrawLines( wid, 16, 34, pal->stPanelText, pstToast->stItem.vcText, ( TOAST_W - 28 ) / FONT_ENGLISHWIDTH, 2 );
    ShowWindow( wid, TRUE );
}

static void CloseToast( TOAST* pstToast )
{
    DeleteWindow( pstToast->qwWindowID );
    pstToast->qwWindowID = WINDOW_INVALIDID;
}

BOOL Notify_HasUnread( void ) { return gs_qwPosted > gs_qwRead; }
BOOL Notify_IsListOpen( void ) { return gs_qwList != WINDOW_INVALIDID; }

void Notify_CloseList( void )
{
    if( gs_qwList == WINDOW_INVALIDID ) return;
    DeleteWindow( gs_qwList );
    gs_qwList = WINDOW_INVALIDID;
}

static void OpenList( void )
{
    RECT stScreen;
    char vcLine[ 96 ], vcKr[ 96 ];
    NOTIFYITEM stItem;
    const GUI_THEME_PALETTE* pal = GetGUIThemePalette( GetGUITheme() );

    gs_iListed = 0;
    for( QWORD n = gs_qwPosted ; n > gs_qwCleared && gs_iListed < NOTIFY_KEEP - 1 ; n-- )
        if( GetItem( n, &stItem ) ) gs_vqwListed[ gs_iListed++ ] = n;
    gs_qwRead = gs_qwPosted;

    int h = LIST_HEAD + ( gs_iListed ? gs_iListed : 1 ) * LIST_ROW + 6;
    GetScreenArea( &stScreen );
    if( h > GetRectangleHeight( &stScreen ) - APPLICATIONPANEL_HEIGHT - 8 )
    {
        gs_iListed = ( GetRectangleHeight( &stScreen ) - APPLICATIONPANEL_HEIGHT - 8 - LIST_HEAD - 6 ) / LIST_ROW;
        h = LIST_HEAD + gs_iListed * LIST_ROW + 6;
    }
    gs_qwList = CreateWindow( GetRectangleWidth( &stScreen ) - LIST_W - 6,
                              GetRectangleHeight( &stScreen ) - APPLICATIONPANEL_HEIGHT - h - 4, LIST_W, h, 0, "Notifications" );
    if( gs_qwList == WINDOW_INVALIDID ) return;
    COLOR stHead = pal->stDesktopAccent, stText = pal->stPanelText;
    if( Panel_IsPixel() )
    {
        stHead = RGB( 84, 76, 180 );
        stText = RGB( 48, 54, 92 );
        PixelBack( gs_qwList, -1, 0, 0 );
    }
    else
    {
        DrawRect( gs_qwList, 0, 0, LIST_W - 1, h - 1, pal->stPanelBg, TRUE );
        DrawRect( gs_qwList, 0, 0, LIST_W - 1, h - 1, pal->stPanelBorder, FALSE );
    }
    Win32_Utf8ToKr( "알림", vcKr, sizeof( vcKr ) );
    DrawText( gs_qwList, 14, Panel_IsPixel() ? 13 : 10, stHead, COLOR_TRANSPARENT, vcKr, kStrLen( vcKr ) );
    Win32_Utf8ToKr( gs_iListed ? "모두 지우기" : "", vcKr, sizeof( vcKr ) );
    DrawText( gs_qwList, LIST_W - 102, Panel_IsPixel() ? 13 : 10, stText, COLOR_TRANSPARENT, vcKr, kStrLen( vcKr ) );
    if( gs_iListed == 0 )
    {
        Win32_Utf8ToKr( "새 알림이 없습니다", vcKr, sizeof( vcKr ) );
        DrawText( gs_qwList, 14, LIST_HEAD + 14, stText, COLOR_TRANSPARENT, vcKr, kStrLen( vcKr ) );
    }
    for( int i = 0 ; i < gs_iListed ; i++ )
    {
        int y = LIST_HEAD + i * LIST_ROW;
        if( GetItem( gs_vqwListed[ i ], &stItem ) == FALSE ) continue;
        DrawLine( gs_qwList, 12, y, LIST_W - 13, y, pal->stPanelBorder );
        SPrintf( vcLine, "%d%d:%d%d", stItem.bHour / 10, stItem.bHour % 10, stItem.bMinute / 10, stItem.bMinute % 10 );
        DrawText( gs_qwList, LIST_W - 54, y + 8, stText, COLOR_TRANSPARENT, vcLine, 5 );
        DrawLines( gs_qwList, 14, y + 8, stHead, stItem.vcTitle, ( LIST_W - 76 ) / FONT_ENGLISHWIDTH, 1 );
        DrawLines( gs_qwList, 14, y + 28, stText, stItem.vcText, ( LIST_W - 28 ) / FONT_ENGLISHWIDTH, 1 );
    }
    ShowWindow( gs_qwList, TRUE );
    MoveWindowToTop( gs_qwList );
}

void Notify_ToggleList( void )
{
    if( gs_qwList != WINDOW_INVALIDID ) Notify_CloseList();
    else OpenList();
}

static BOOL ProcessList( void )
{
    EVENT stEvent;
    BOOL bDone = FALSE;
    while( gs_qwList != WINDOW_INVALIDID )
    {
        if( ReceiveEventFromWindowQueue( gs_qwList, &stEvent ) == FALSE )
        {
            if( GetTopWindowID() != gs_qwList ) Notify_CloseList();     // another window was chosen
            break;
        }
        bDone = TRUE;
        if( stEvent.qwType == EVENT_WINDOW_CLOSE || ( stEvent.qwType == EVENT_KEY_DOWN && stEvent.stKeyEvent.bASCIICode == KEY_ESC ) )
            Notify_CloseList();
        else if( stEvent.qwType == EVENT_MOUSE_LBUTTONDOWN )
        {
            NOTIFYITEM stItem;
            int x = stEvent.stMouseEvent.stPoint.iX, y = stEvent.stMouseEvent.stPoint.iY;
            int i = ( y - LIST_HEAD ) / LIST_ROW;
            if( y < LIST_HEAD )
            {
                if( x < LIST_W - 110 ) continue;
                gs_qwCleared = gs_qwPosted;
                Notify_CloseList();
            }
            else if( i < gs_iListed )
            {
                Notify_CloseList();
                if( GetItem( gs_vqwListed[ i ], &stItem ) ) Activate( &stItem );
            }
        }
    }
    return bDone;
}

BOOL Notify_Process( void )
{
    EVENT stEvent;
    BOOL bDone = ProcessList();
    QWORD qwNow = GetTickCount();
    int iOpen = 0;

    for( int i = 0 ; i < NOTIFY_TOASTS ; i++ )
    {
        TOAST* pst = &gs_vstToast[ i ];
        while( pst->qwWindowID != WINDOW_INVALIDID && ReceiveEventFromWindowQueue( pst->qwWindowID, &stEvent ) )
        {
            bDone = TRUE;
            if( stEvent.qwType != EVENT_MOUSE_LBUTTONDOWN && stEvent.qwType != EVENT_WINDOW_CLOSE ) continue;
            BOOL bOpen = stEvent.qwType == EVENT_MOUSE_LBUTTONDOWN &&
                         !( stEvent.stMouseEvent.stPoint.iX > TOAST_W - 32 && stEvent.stMouseEvent.stPoint.iY < 28 );
            NOTIFYITEM stItem = pst->stItem;
            CloseToast( pst );
            if( gs_qwRead < stItem.qwNumber && stItem.qwNumber == gs_qwPosted ) gs_qwRead = stItem.qwNumber;
            if( bOpen ) Activate( &stItem );
        }
        if( pst->qwWindowID != WINDOW_INVALIDID && qwNow >= pst->qwEndTick ) { CloseToast( pst ); bDone = TRUE; }
        if( pst->qwWindowID != WINDOW_INVALIDID ) { RaiseOverlayWindow( pst->qwWindowID ); iOpen++; }
    }

    while( gs_qwShown < gs_qwPosted && iOpen < NOTIFY_TOASTS )
    {
        QWORD n = gs_qwShown + 1;
        if( gs_qwPosted - gs_qwShown >= NOTIFY_KEEP ) n = gs_qwPosted - NOTIFY_KEEP + 2;    // too many at once
        gs_qwShown = n;
        if( !g_stUserSettings.iNotify ) continue;       // only in the list
        for( int i = 0 ; i < NOTIFY_TOASTS ; i++ )
        {
            if( gs_vstToast[ i ].qwWindowID != WINDOW_INVALIDID ) continue;
            if( GetItem( n, &gs_vstToast[ i ].stItem ) ) ShowToast( &gs_vstToast[ i ], i );
            iOpen++;
            break;
        }
        PlayPing();
        bDone = TRUE;
    }
    return bDone;
}

// =============================================================================
// Reminders
// =============================================================================
static BOOL TwoDigits( const char* p, int* piOut )
{
    if( p[ 0 ] < '0' || p[ 0 ] > '9' || p[ 1 ] < '0' || p[ 1 ] > '9' ) return FALSE;
    *piOut = ( p[ 0 ] - '0' ) * 10 + ( p[ 1 ] - '0' );
    return TRUE;
}

static char* ReadSmallFile( const char* pcPath )
{
    QWORD qwRead = 0, qwSize = VFS_GetFileSize( pcPath );
    if( qwSize == 0 || qwSize > 512 * 1024 ) return NULL;
    char* pc = ( char* ) AllocateMemory( qwSize + 16 );
    if( pc == NULL ) return NULL;
    MemSet( pc, 0, qwSize + 16 );
    if( VFS_ReadFile( pcPath, pc, qwSize, &qwRead ) == FALSE ) { FreeMemory( pc ); return NULL; }
    return pc;
}

static const char* NextLine( const char* p )
{
    while( *p && *p != '\n' ) p++;
    return *p ? p + 1 : p;
}

// calendar.txt: "2026-12-26 09:30 text". An entry without a time has no reminder.
static void CheckCalendar( const char* pcText, const char* pcDate, int iNow )
{
    for( const char* p = pcText ; *p ; p = NextLine( p ) )
    {
        int h, m, i = 0;
        char vcTitle[ 64 ], vcKr[ 64 ], vcText[ 160 ];
        if( strncmp( p, pcDate, 10 ) != 0 || p[ 10 ] != ' ' ) continue;
        const char* t = p + 11;
        if( t[ 0 ] >= '0' && t[ 0 ] <= '9' && t[ 1 ] == ':' ) { h = t[ 0 ] - '0'; if( !TwoDigits( t + 2, &m ) ) continue; }
        else if( !TwoDigits( t, &h ) || t[ 2 ] != ':' || !TwoDigits( t + 3, &m ) ) continue;
        int iLeft = h * 60 + m - iNow;
        if( iLeft != 0 && iLeft != 10 ) continue;
        for( ; t[ i ] && t[ i ] != '\r' && t[ i ] != '\n' && i < 159 ; i++ ) vcText[ i ] = t[ i ];
        vcText[ i ] = '\0';
        SPrintf( vcTitle, iLeft ? "일정: %d분 뒤" : "일정", iLeft );
        Post( Win32_Utf8ToKr( vcTitle, vcKr, sizeof( vcKr ) ), vcText, "calendar.exe", WINDOW_INVALIDID );
    }
}

// clock_alarms.txt: "07:30 1"
static void CheckAlarms( const char* pcText, int iNow )
{
    for( const char* p = pcText ; *p ; p = NextLine( p ) )
    {
        int h, m;
        char vcText[ 48 ];
        if( !TwoDigits( p, &h ) || p[ 2 ] != ':' || !TwoDigits( p + 3, &m ) || p[ 5 ] != ' ' || p[ 6 ] != '1' ) continue;
        if( h * 60 + m != iNow ) continue;
        SPrintf( vcText, "%d시 %d분입니다.", h, m );
        Notify_Post( "알람", vcText, "clock.exe", WINDOW_INVALIDID );
    }
}

static void CheckDrives( VFS_VOLUME_INFO* pstOld, int* piOld, BOOL bTell )
{
    static VFS_VOLUME_INFO s_vstNow[ VFS_MAX_VOLUMES ];
    int iNow = VFS_CopyVolumeSnapshot( s_vstNow );
    char vcText[ 160 ];
    for( int iPass = 0 ; bTell && iPass < 2 ; iPass++ )
    {
        const VFS_VOLUME_INFO* a = iPass ? pstOld : s_vstNow;
        const VFS_VOLUME_INFO* b = iPass ? s_vstNow : pstOld;
        int na = iPass ? *piOld : iNow, nb = iPass ? iNow : *piOld;
        for( int i = 0 ; i < na ; i++ )
        {
            BOOL bSame = FALSE;
            if( a[ i ].bus != BLOCKDEV_BUS_USB ) continue;
            for( int k = 0 ; k < nb ; k++ )
                if( a[ i ].letter == b[ k ].letter && a[ i ].bus == b[ k ].bus && a[ i ].sizeMB == b[ k ].sizeMB ) bSame = TRUE;
            if( bSame ) continue;
            SPrintf( vcText, iPass ? "%c: 드라이브를 뺐습니다." : "%c: 드라이브 (%dMB). 누르면 엽니다.",
                     a[ i ].letter, ( int ) a[ i ].sizeMB );
            Notify_Post( iPass ? "USB 디스크 분리" : "USB 디스크 연결", vcText, iPass ? NULL : "explorer.exe", WINDOW_INVALIDID );
        }
    }
    for( int i = 0 ; i < iNow ; i++ ) pstOld[ i ] = s_vstNow[ i ];
    *piOld = iNow;
}

void Notify_Task( void )
{
    static VFS_VOLUME_INFO s_vstOld[ VFS_MAX_VOLUMES ];
    int iOld = 0, iLast = -1;
    while( IsBootDevicesReady() == FALSE ) Sleep( 200 );
    Sleep( 3000 );
    CheckDrives( s_vstOld, &iOld, FALSE );
    DWORD dwGeneration = VFS_GetGeneration();
    while( 1 )
    {
        WORD wYear;
        BYTE bMonth, bDay, bWeek, bHour, bMinute, bSecond;
        char vcPath[ 64 ], vcDate[ 16 ];
        Sleep( 1000 );
        SMB_Tick();
        if( dwGeneration != VFS_GetGeneration() )
        {
            Sleep( 500 );
            dwGeneration = VFS_GetGeneration();
            CheckDrives( s_vstOld, &iOld, TRUE );
        }
        ReadRTCTime( &bHour, &bMinute, &bSecond );
        int iNow = bHour * 60 + bMinute;
        if( iNow == iLast ) continue;
        BOOL bFirst = iLast < 0;
        iLast = iNow;
        if( bFirst ) continue;
        ReadRTCDate( &wYear, &bMonth, &bDay, &bWeek );
        SPrintf( vcDate, "%d-%d%d-%d%d", wYear, bMonth / 10, bMonth % 10, bDay / 10, bDay % 10 );
        BOOL bCalendar = FALSE, bAlarm = FALSE;
        for( int iPass = 0 ; iPass < 2 ; iPass++ )      // USB drives first, like the search for the programs
            for( int i = 0 ; i < iOld ; i++ )
            {
                char* pc;
                if( ( s_vstOld[ i ].bus == BLOCKDEV_BUS_USB ) != ( iPass == 0 ) ) continue;
                SPrintf( vcPath, "%c:/WinApps/calendar/calendar.txt", s_vstOld[ i ].letter );
                if( !bCalendar && ( pc = ReadSmallFile( vcPath ) ) != NULL )
                {
                    bCalendar = TRUE;
                    CheckCalendar( pc, vcDate, iNow );
                    FreeMemory( pc );
                }
                SPrintf( vcPath, "%c:/clock_alarms.txt", s_vstOld[ i ].letter );
                if( !bAlarm && ( pc = ReadSmallFile( vcPath ) ) != NULL )
                {
                    bAlarm = TRUE;
                    CheckAlarms( pc, iNow );
                    FreeMemory( pc );
                }
            }
    }
}
