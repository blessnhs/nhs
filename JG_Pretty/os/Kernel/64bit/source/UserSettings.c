/**
 *  파일 : UserSettings.c
 *
 *  전체 기능 : 설정 값(마우스 속도, 키 반복, 밝기, 소리 등)을 파일에 저장하고 읽는다
 *    파일은 X:/WinApps/settings.cfg이고 "이름=값" 한 줄씩이다. 값의 이름과 범위는 gs_vstItems 표에 있다
 *    설정이 바뀌면 1~2초 뒤에 따로 만든 태스크가 저장하므로 화면이 멈추지 않는다
 *
 *  이 파일을 쓰는 곳 : Panel.c, Power.c, SettingsApp.c, WindowManagerTask.c
 */
#include "UserSettings.h"
#include "Utility.h"
#include "Task.h"
#include "Window.h"
#include "Display.h"
#include "AUDIO/hda.h"
#include "FS/vfs.h"
#include "DebugLog.h"

#define USERSETTINGS_FILE   "WinApps/settings.cfg"

USERSETTINGS g_stUserSettings = { 5, 0, 0, 1, 500, 1, 500, 25, 0, 1, 1, 0, 0, 1, 0, 1, 1, 0, 1, 1, 0, 0, 0, 0, 0, 0, 100, 1 };

static char gs_cDrive = 0;              // drive of the settings file
static BOOL gs_bLoaded = FALSE;
static volatile BOOL gs_bSaving = FALSE;
static char gs_vcSaved[ 1024 ];          // text of the file as it was last read or written
static char gs_vcPending[ 1024 ];

// One line per value: name, address, range
typedef struct { const char* pcName; int* piValue; int iMin; int iMax; } SETTINGITEM;
static const SETTINGITEM gs_vstItems[] =
{
    { "mouse_speed",  &g_stUserSettings.iMouseSpeed,    1,   10 },
    { "mouse_accel",  &g_stUserSettings.iMouseAccel,    0,   1 },
    { "mouse_swap",   &g_stUserSettings.iMouseSwap,     0,   1 },
    { "wheel_speed",  &g_stUserSettings.iWheelSpeed,    1,   5 },
    { "double_click", &g_stUserSettings.iDoubleClickMs, 200, 900 },
    { "key_repeat",   &g_stUserSettings.iKeyRepeat,     0,   1 },
    { "key_delay",    &g_stUserSettings.iKeyDelayMs,    200, 1000 },
    { "key_rate",     &g_stUserSettings.iKeyRate,       2,   40 },
    { "clock24",      &g_stUserSettings.iClock24,       0,   1 },
    { "notify",       &g_stUserSettings.iNotify,        0,   1 },
    { "brightness",   &g_stUserSettings.iBrightness,    0, 100 },
    { "sleep_min",    &g_stUserSettings.iSleepMinutes,  0, 240 },
    { "lid_sleep",    &g_stUserSettings.iLidSleep,      0,   1 },
    { "power_button", &g_stUserSettings.iPowerButton,   0,   1 },
    { "acpi",         &g_stUserSettings.iAcpi,          0,   1 },
    { "notify_sound", &g_stUserSettings.iNotifySound,   0,   1 },
    { "bluetooth",    &g_stUserSettings.iBluetooth,     0,   1 },
    { "sound_out",    &g_stUserSettings.iSoundOut,      0,   6 },
    { "desk_anim",    &g_stUserSettings.iDeskAnim,      0,   1 },
    { "disp_mode",    &g_stUserSettings.iDisplayMode,   0,   3 },
    { "disp_side",    &g_stUserSettings.iDisplaySide,   0,   3 },
    { "disp_main",    &g_stUserSettings.iDisplayMain,   0,   1 },
    { "disp_turn1",   &g_stUserSettings.iDisplayRotate1, 0,  3 },
    { "disp_turn2",   &g_stUserSettings.iDisplayRotate2, 0,  3 },
    { "disp_width",   &g_stUserSettings.iDisplayWidth,  0,   4096 },
    { "disp_height",  &g_stUserSettings.iDisplayHeight, 0,   4096 },
    { "mic_gain",     &g_stUserSettings.iMicGain,       25,  800 },
    { "disk_guard",   &g_stUserSettings.iDiskGuard,     0,   2 },
};
#define ITEMCOUNT ( ( int )( sizeof( gs_vstItems ) / sizeof( gs_vstItems[ 0 ] ) ) )

/**
 *  모든 설정을 처음 값으로 되돌리기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → Click() → UserSettings_Default()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] SettingsAppTask() → Click() → UserSettings_Default()
 *  호출하는 곳 : Click()
 */
void UserSettings_Default( void )
{
    USERSETTINGS stDefault = { 5, 0, 0, 1, 500, 1, 500, 25, 0, 1, 1, 0, 0, 1, 0, 1, 1, 0, 1, 1, 0, 0, 0, 0, 0, 0, 100, 1 };
    g_stUserSettings = stDefault;
}

/**
 *  지금 설정을 파일 내용으로 만들기
 *
 *  기능   : 테마, 소리 크기, 바탕화면 모양도 함께 적는다
 *  입력   : 없음
 *  출력   : pcOut (char*) - 만든 글 (512바이트 이상)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → UserSettings_AutoSave() → MakeText()
 *  호출하는 곳 : UserSettings_Load(), UserSettings_AutoSave(), UserSettings_Flush()
 *  호출하는 함수 : sprintf(), GetGUITheme(), HDA_GetVolume(), HDA_IsMuted(), GetDesktopWallpaperStyle()
 */
static void MakeText( char* pcOut )
{
    int n = 0;
    for( int i = 0 ; i < ITEMCOUNT ; i++ )
        n += sprintf( pcOut + n, "%s=%d\n", gs_vstItems[ i ].pcName, *gs_vstItems[ i ].piValue );
    n += sprintf( pcOut + n, "theme=%d\nvol=%d\nmuted=%d\n", GetGUITheme(), HDA_GetVolume(), HDA_IsMuted() ? 1 : 0 );
    // -1 = a picture that a program has set, it is not kept
    int iStyle = GetDesktopWallpaperStyle();
    if( iStyle >= 0 )
        sprintf( pcOut + n, "style=%d\n", iStyle );
}

/**
 *  설정 파일에서 값 찾기
 *
 *  입력   : pcText (const char*) - 설정 파일의 내용
 *           pcName (const char*) - 설정 이름
 *  출력   : piValue (int*) - 값
 *  반환   : BOOL - 찾았으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → UserSettings_Load() → Apply() → FindValue()
 *  호출하는 곳 : Apply()
 *  호출하는 함수 : strlen(), strncmp()
 */
static BOOL FindValue( const char* pcText, const char* pcName, int* piValue )
{
    int iLength = strlen( pcName );
    for( const char* p = pcText ; *p ; )
    {
        if( strncmp( p, pcName, iLength ) == 0 && p[ iLength ] == '=' && p[ iLength + 1 ] >= '0' && p[ iLength + 1 ] <= '9' )
        {
            int v = 0;
            for( p += iLength + 1 ; *p >= '0' && *p <= '9' && v < 100000 ; p++ ) v = v * 10 + ( *p - '0' );
            *piValue = v;
            return TRUE;
        }
        while( *p && *p != '\n' ) p++;
        if( *p ) p++;
    }
    return FALSE;
}

/**
 *  읽은 설정을 적용하기
 *
 *  기능   : 범위를 벗어난 값은 무시한다
 *  입력   : pcText (const char*) - 설정 파일의 내용
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → UserSettings_Load() → Apply()
 *  호출하는 곳 : UserSettings_Load()
 *  호출하는 함수 : FindValue(), GetGUITheme(), SetGUITheme(), HDA_SelectOutput(), HDA_SetVolume(), HDA_SetMute(), GetDesktopWallpaperStyle(), SetDesktopWallpaperStyle()
 */
static void Apply( const char* pcText )
{
    int v;
    for( int i = 0 ; i < ITEMCOUNT ; i++ )
        if( FindValue( pcText, gs_vstItems[ i ].pcName, &v ) && v >= gs_vstItems[ i ].iMin && v <= gs_vstItems[ i ].iMax )
            *gs_vstItems[ i ].piValue = v;
    // a file from before the pixel theme knows nothing about it: the new look stays until another one is chosen
    int iAnim;
    if( FindValue( pcText, "desk_anim", &iAnim ) && FindValue( pcText, "theme", &v ) && v < GUI_THEME_COUNT && v != GetGUITheme() ) SetGUITheme( v );
    HDA_SelectOutput( g_stUserSettings.iSoundOut );
    if( FindValue( pcText, "vol", &v ) && v <= 100 ) HDA_SetVolume( v );
    if( FindValue( pcText, "muted", &v ) ) HDA_SetMute( v ? TRUE : FALSE );
    if( FindValue( pcText, "style", &v ) && v < DESKTOP_WALLPAPER_COUNT && v != GetDesktopWallpaperStyle() )
        SetDesktopWallpaperStyle( v );
}

/**
 *  드라이브의 설정 파일 읽기
 *
 *  입력   : cDrive (char) - 드라이브 글자
 *           pcFile (const char*) - 드라이브 안의 경로
 *           iCapacity (int) - pcOut의 크기
 *  출력   : pcOut (char*) - 파일의 내용
 *  반환   : BOOL - 읽었으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → UserSettings_Load() → ReadConfig()
 *  호출하는 곳 : UserSettings_Load()
 *  호출하는 함수 : sprintf(), VFS_GetFileSize(), memset(), VFS_ReadFile()
 */
static BOOL ReadConfig( char cDrive, const char* pcFile, char* pcOut, int iCapacity )
{
    char vcPath[ 64 ];
    QWORD qwRead = 0;
    sprintf( vcPath, "%c:/%s", cDrive, pcFile );
    QWORD qwSize = VFS_GetFileSize( vcPath );
    if( qwSize == 0 || qwSize >= ( QWORD ) iCapacity ) return FALSE;
    memset( pcOut, 0, iCapacity );
    return VFS_ReadFile( vcPath, pcOut, qwSize, &qwRead ) && qwRead > 0;
}

/**
 *  설정 파일을 찾아 적용하기 (부팅할 때 한 번)
 *
 *  기능   : USB를 먼저 보고, 없으면 예전 설정 파일과 다른 드라이브도 찾는다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → UserSettings_Load()
 *  호출하는 곳 : ApplicationPanelGUITask()
 *  호출하는 함수 : VFS_CopyVolumeSnapshot(), ReadConfig(), Apply(), sprintf(), VFS_IsDirectory(), MakeText()
 */
void UserSettings_Load( void )
{
    static const char* const vpcFiles[] =
        { USERSETTINGS_FILE, "WinApps/wallpaper/desktop_cfg.ini", "WinApps/desktop_cfg.ini" };
    VFS_VOLUME_INFO vstVolume[ VFS_MAX_VOLUMES ];
    char vcText[ 1024 ];
    int iCount = VFS_CopyVolumeSnapshot( vstVolume );
    BOOL bFound = FALSE;

    // USB drives first, like the search for the programs. The old file of the wallpaper program
    // is read only when there is no settings file yet.
    for( int f = 0 ; f < 3 && !bFound ; f++ )
        for( int iPass = 0 ; iPass < 2 && !bFound ; iPass++ )
            for( int i = 0 ; i < iCount && !bFound ; i++ )
            {
                if( ( vstVolume[ i ].bus == BLOCKDEV_BUS_USB ) != ( iPass == 0 ) ) continue;
                if( ReadConfig( vstVolume[ i ].letter, vpcFiles[ f ], vcText, sizeof( vcText ) ) )
                {
                    bFound = TRUE;
                    gs_cDrive = vstVolume[ i ].letter;
                    Apply( vcText );
                }
            }
    for( int iPass = 0 ; iPass < 2 && gs_cDrive == 0 ; iPass++ )
        for( int i = 0 ; i < iCount && gs_cDrive == 0 ; i++ )
        {
            char vcPath[ 32 ];
            if( ( vstVolume[ i ].bus == BLOCKDEV_BUS_USB ) != ( iPass == 0 ) ) continue;
            if( vstVolume[ i ].fsType == VFS_FS_EXT ) continue;
            sprintf( vcPath, "%c:/WinApps", vstVolume[ i ].letter );
            if( VFS_IsDirectory( vcPath ) ) gs_cDrive = vstVolume[ i ].letter;
        }
    Display_ApplySaved();
    VFS_SetGuard( g_stUserSettings.iDiskGuard );
    MakeText( gs_vcSaved );
    gs_bLoaded = TRUE;
}

/**
 *  설정을 파일에 쓰기 (따로 만든 태스크)
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → UserSettings_AutoSave() → (태스크) SaveTask()
 *  호출하는 곳 : UserSettings_AutoSave()(주소를 넘김), UserSettings_Flush()
 *  호출하는 함수 : sprintf(), VFS_WriteFile(), strlen(), DebugLog_Write()
 */
static void SaveTask( void )
{
    char vcPath[ 64 ];
    sprintf( vcPath, "%c:/%s", gs_cDrive, USERSETTINGS_FILE );
    BOOL bOk = VFS_WriteFile( vcPath, gs_vcPending, strlen( gs_vcPending ) );
    DebugLog_Write( "SETTINGS", "%s %s", vcPath, bOk ? "saved" : "could not be written" );
    __sync_synchronize();
    gs_bSaving = FALSE;
}

/**
 *  설정이 바뀌었으면 저장하기 (계속 불러야 한다)
 *
 *  기능   : 1초마다 비교하고, 바뀐 뒤 1초 동안 그대로일 때 저장한다 (슬라이더를 움직이는 동안 계속 쓰지 않게)
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → UserSettings_AutoSave()
 *  호출하는 곳 : ApplicationPanelGUITask()
 *  호출하는 함수 : GetTickCount(), MakeText(), strcmp(), memcpy(), CreateTask(), SaveTask()(주소를 넘김)
 */
void UserSettings_AutoSave( void )
{
    static QWORD s_qwNextCheck = 0;
    static char s_vcSeen[ 1024 ];
    char vcNow[ 1024 ];
    QWORD qwNow = GetTickCount();
    if( gs_bLoaded == FALSE || gs_cDrive == 0 || gs_bSaving || qwNow < s_qwNextCheck ) return;
    s_qwNextCheck = qwNow + 1000;

    MakeText( vcNow );
    if( strcmp( vcNow, gs_vcSaved ) == 0 ) return;
    // Wait until the value stays the same for a second (volume wheel, several clicks)
    if( strcmp( vcNow, s_vcSeen ) != 0 )
    {
        memcpy( s_vcSeen, vcNow, sizeof( s_vcSeen ) );
        return;
    }
    // Also after a failed write: not again before the next change
    memcpy( gs_vcSaved, vcNow, sizeof( gs_vcSaved ) );
    memcpy( gs_vcPending, vcNow, sizeof( gs_vcPending ) );
    gs_bSaving = TRUE;
    // [비트] 우선순위가 낮은 스레드로 만든다
    if( CreateTask( TASK_FLAGS_LOW | TASK_FLAGS_THREAD, 0, 0, ( QWORD ) SaveTask, TASK_LOADBALANCINGID ) == NULL )
        gs_bSaving = FALSE;
}

/**
 *  바뀐 설정을 바로 저장하기 (전원을 끄기 전)
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Power_Task() → UserSettings_Flush()
 *  호출하는 곳 : RunStartMenuItem(), GoToSleep(), Power_Task()
 *  호출하는 함수 : Sleep(), MakeText(), strcmp(), memcpy(), SaveTask()
 */
void UserSettings_Flush( void )
{
    if( gs_bLoaded == FALSE || gs_cDrive == 0 ) return;
    for( int i = 0 ; i < 100 && gs_bSaving ; i++ ) Sleep( 10 );
    MakeText( gs_vcPending );
    if( gs_bSaving || strcmp( gs_vcPending, gs_vcSaved ) == 0 ) return;
    memcpy( gs_vcSaved, gs_vcPending, sizeof( gs_vcSaved ) );
    SaveTask();
}

/**
 *  마우스 이동량에 속도 설정 적용하기
 *
 *  기능   : 속도(1~10)와 가속(빠르게 움직이면 더 멀리)을 적용한다. 나눗셈의 나머지를 모아 두어 천천히 움직여도 사라지지 않는다
 *  입력   : piX (int*) - 가로 이동량
 *           piY (int*) - 세로 이동량
 *  출력   : piX (int*) - 가로 이동량
 *           piY (int*) - 세로 이동량
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessMouseData() → UserSettings_ScaleMouse()
 *  호출하는 곳 : ProcessMouseData()
 */
void UserSettings_ScaleMouse( int* piX, int* piY )
{
    static const short vwPercent[ 11 ] = { 100, 25, 40, 60, 80, 100, 130, 170, 220, 280, 350 };
    static int s_iRestX = 0, s_iRestY = 0;
    int iPercent = vwPercent[ g_stUserSettings.iMouseSpeed ];
    int iX = *piX, iY = *piY;

    if( g_stUserSettings.iMouseAccel )
    {
        int iFast = ( iX < 0 ? -iX : iX ) > ( iY < 0 ? -iY : iY ) ? ( iX < 0 ? -iX : iX ) : ( iY < 0 ? -iY : iY );
        if( iFast > 6 )
        {
            int iMore = ( iFast - 6 ) * 8;
            iPercent = iPercent * ( 100 + ( iMore > 150 ? 150 : iMore ) ) / 100;
        }
    }
    if( iPercent == 100 )
    {
        s_iRestX = s_iRestY = 0;
        return;
    }
    iX = iX * iPercent + s_iRestX;
    iY = iY * iPercent + s_iRestY;
    *piX = iX / 100;
    *piY = iY / 100;
    s_iRestX = iX % 100;
    s_iRestY = iY % 100;
}
