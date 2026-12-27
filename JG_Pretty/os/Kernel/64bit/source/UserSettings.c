#include "UserSettings.h"
#include "Utility.h"
#include "Task.h"
#include "Window.h"
#include "AUDIO/hda.h"
#include "FS/vfs.h"
#include "DebugLog.h"

#define USERSETTINGS_FILE   "WinApps/settings.cfg"

USERSETTINGS g_stUserSettings = { 5, 0, 0, 1, 500, 1, 500, 25, 0, 1, 1, 0, 0, 1, 0, 1, 1, 0, 1 };

static char gs_cDrive = 0;              // drive of the settings file
static BOOL gs_bLoaded = FALSE;
static volatile BOOL gs_bSaving = FALSE;
static char gs_vcSaved[ 512 ];          // text of the file as it was last read or written
static char gs_vcPending[ 512 ];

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
};
#define ITEMCOUNT ( ( int )( sizeof( gs_vstItems ) / sizeof( gs_vstItems[ 0 ] ) ) )

void UserSettings_Default( void )
{
    USERSETTINGS stDefault = { 5, 0, 0, 1, 500, 1, 500, 25, 0, 1, 1, 0, 0, 1, 0, 1, 1, 0, 1 };
    g_stUserSettings = stDefault;
}

static void MakeText( char* pcOut )
{
    int n = 0;
    for( int i = 0 ; i < ITEMCOUNT ; i++ )
        n += SPrintf( pcOut + n, "%s=%d\n", gs_vstItems[ i ].pcName, *gs_vstItems[ i ].piValue );
    n += SPrintf( pcOut + n, "theme=%d\nvol=%d\nmuted=%d\n", GetGUITheme(), HDA_GetVolume(), HDA_IsMuted() ? 1 : 0 );
    // -1 = a picture that a program has set, it is not kept
    int iStyle = GetDesktopWallpaperStyle();
    if( iStyle >= 0 )
        SPrintf( pcOut + n, "style=%d\n", iStyle );
}

static BOOL FindValue( const char* pcText, const char* pcName, int* piValue )
{
    int iLength = kStrLen( pcName );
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

static BOOL ReadConfig( char cDrive, const char* pcFile, char* pcOut, int iCapacity )
{
    char vcPath[ 64 ];
    QWORD qwRead = 0;
    SPrintf( vcPath, "%c:/%s", cDrive, pcFile );
    QWORD qwSize = VFS_GetFileSize( vcPath );
    if( qwSize == 0 || qwSize >= ( QWORD ) iCapacity ) return FALSE;
    MemSet( pcOut, 0, iCapacity );
    return VFS_ReadFile( vcPath, pcOut, qwSize, &qwRead ) && qwRead > 0;
}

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
            SPrintf( vcPath, "%c:/WinApps", vstVolume[ i ].letter );
            if( VFS_IsDirectory( vcPath ) ) gs_cDrive = vstVolume[ i ].letter;
        }
    MakeText( gs_vcSaved );
    gs_bLoaded = TRUE;
}

static void SaveTask( void )
{
    char vcPath[ 64 ];
    SPrintf( vcPath, "%c:/%s", gs_cDrive, USERSETTINGS_FILE );
    BOOL bOk = VFS_WriteFile( vcPath, gs_vcPending, kStrLen( gs_vcPending ) );
    DebugLog_Write( "SETTINGS", "%s %s", vcPath, bOk ? "saved" : "could not be written" );
    __sync_synchronize();
    gs_bSaving = FALSE;
}

void UserSettings_AutoSave( void )
{
    static QWORD s_qwNextCheck = 0;
    static char s_vcSeen[ 512 ];
    char vcNow[ 512 ];
    QWORD qwNow = GetTickCount();
    if( gs_bLoaded == FALSE || gs_cDrive == 0 || gs_bSaving || qwNow < s_qwNextCheck ) return;
    s_qwNextCheck = qwNow + 1000;

    MakeText( vcNow );
    if( strcmp( vcNow, gs_vcSaved ) == 0 ) return;
    // Wait until the value stays the same for a second (volume wheel, several clicks)
    if( strcmp( vcNow, s_vcSeen ) != 0 )
    {
        MemCpy( s_vcSeen, vcNow, sizeof( s_vcSeen ) );
        return;
    }
    // Also after a failed write: not again before the next change
    MemCpy( gs_vcSaved, vcNow, sizeof( gs_vcSaved ) );
    MemCpy( gs_vcPending, vcNow, sizeof( gs_vcPending ) );
    gs_bSaving = TRUE;
    if( CreateTask( TASK_FLAGS_LOW | TASK_FLAGS_THREAD, 0, 0, ( QWORD ) SaveTask, TASK_LOADBALANCINGID ) == NULL )
        gs_bSaving = FALSE;
}

void UserSettings_Flush( void )
{
    if( gs_bLoaded == FALSE || gs_cDrive == 0 ) return;
    for( int i = 0 ; i < 100 && gs_bSaving ; i++ ) Sleep( 10 );
    MakeText( gs_vcPending );
    if( gs_bSaving || strcmp( gs_vcPending, gs_vcSaved ) == 0 ) return;
    MemCpy( gs_vcSaved, gs_vcPending, sizeof( gs_vcSaved ) );
    SaveTask();
}

// Movement of a relative mouse in pixels. The rest of the division is kept, so slow movements are not lost.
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
