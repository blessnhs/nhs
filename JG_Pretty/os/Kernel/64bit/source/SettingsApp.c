#include "SettingsApp.h"
#include "Window.h"
#include "Graphics.h"
#include "Font.h"
#include "Utility.h"
#include "Task.h"
#include "MultiProcessor.h"
#include "LocalAPIC.h"
#include "DynamicMemory.h"
#include "FS/blockdev.h"
#include "STORAGE/nvme.h"
#include "AUDIO/hda.h"
#include "AUDIO/ac97.h"
#include "USB/usb_audio.h"
#include "NETWORK/e1000.h"
#include "NETWORK/rtl8169.h"
#include "NETPROTOCOL/if.h"
#include "NETPROTOCOL/net.h"
#include "NETPROTOCOL/dhcp.h"
#include "HangulIME.h"
#include "DebugLog.h"

#define SETTINGS_WIN_W      660
#define SETTINGS_WIN_H      470

#define SETTINGS_TAB_HW     0
#define SETTINGS_TAB_NET    1
#define SETTINGS_TAB_AUDIO  2
#define SETTINGS_TAB_THEME  3
#define SETTINGS_TAB_COUNT  4

static const char* gs_vpcTabNames[ SETTINGS_TAB_COUNT ] = {
    "Hardware", "Network", "Audio", "Theme & IME"
};

static void PlayUnifiedTone( DWORD freqHz, DWORD durMs )
{
    if( HDA_IsAvailable() )
        HDA_PlayTone( freqHz, durMs );
    else if( AC97_IsAvailable() )
        AC97_PlayTone( freqHz, durMs );
    else if( USB_Audio_IsAvailable() )
        USB_Audio_PlayTone( freqHz, durMs );
}

static void FormatIPv4( DWORD ip, char* out )
{
    SPrintf( out, "%d.%d.%d.%d",
             ( int )( ip & 0xFF ),
             ( int )( ( ip >> 8 ) & 0xFF ),
             ( int )( ( ip >> 16 ) & 0xFF ),
             ( int )( ( ip >> 24 ) & 0xFF ) );
}

static void DrawSettingsUI( QWORD qwWinID, int iActiveTab,
                            const char* pcTestText, const char* pcAudioStatus )
{
    RECT stArea;
    if( GetWindowArea( qwWinID, &stArea ) == FALSE ) return;
    int W = GetRectangleWidth( &stArea );
    int H = GetRectangleHeight( &stArea );

    const GUI_THEME_PALETTE* theme = GetGUIThemePalette( GetGUITheme() );
    BOOL bLight = ( GetGUITheme() == GUI_THEME_LIGHT );
    COLOR bgMain   = bLight ? RGB( 242, 246, 252 ) : RGB( 18, 28, 48 );
    COLOR bgCard   = bLight ? RGB( 255, 255, 255 ) : RGB( 26, 40, 68 );
    COLOR border   = bLight ? RGB( 186, 200, 220 ) : RGB( 58, 92, 146 );
    COLOR txtMain  = bLight ? RGB( 24, 34, 52 )    : RGB( 236, 244, 255 );
    COLOR txtSub   = bLight ? RGB( 84, 102, 128 )  : RGB( 154, 186, 224 );
    COLOR accent   = theme->stDesktopAccent;

    // Client background
    DrawRect( qwWinID, 2, WINDOW_TITLEBAR_HEIGHT, W - 3, H - 3, bgMain, TRUE );

    // Top tab bar
    int tabY1 = WINDOW_TITLEBAR_HEIGHT + 8;
    int tabY2 = tabY1 + 28;
    int tabW = ( W - 32 ) / SETTINGS_TAB_COUNT;
    for( int t = 0 ; t < SETTINGS_TAB_COUNT ; t++ )
    {
        int x1 = 12 + t * ( tabW + 4 );
        int x2 = x1 + tabW - 2;
        COLOR tbg = ( t == iActiveTab ) ? theme->stPanelActive : bgCard;
        COLOR ttxt = ( t == iActiveTab ) ? RGB( 255, 255, 255 ) : txtMain;
        DrawRect( qwWinID, x1, tabY1, x2, tabY2, tbg, TRUE );
        DrawRect( qwWinID, x1, tabY1, x2, tabY2, ( t == iActiveTab ) ? accent : border, FALSE );
        int len = kStrLen( gs_vpcTabNames[ t ] );
        int tx = x1 + ( ( x2 - x1 ) - len * FONT_ENGLISHWIDTH ) / 2;
        DrawText( qwWinID, tx, tabY1 + 6, ttxt, tbg, gs_vpcTabNames[ t ], len );
    }

    int bodyX1 = 12;
    int bodyY1 = tabY2 + 10;
    int bodyX2 = W - 13;
    int bodyY2 = H - 14;
    DrawRect( qwWinID, bodyX1, bodyY1, bodyX2, bodyY2, bgCard, TRUE );
    DrawRect( qwWinID, bodyX1, bodyY1, bodyX2, bodyY2, border, FALSE );

    char line[ 128 ];
    int y = bodyY1 + 14;
    int x = bodyX1 + 16;

    if( iActiveTab == SETTINGS_TAB_HW )
    {
        DrawText( qwWinID, x, y, accent, bgCard, "CPU & SMP Configuration (Up to 2048 Cores)", 42 );
        y += 24;

        SPrintf( line, "Online Cores : %d / Max Supported: %d  (Parked excess: %d)",
                 GetOnlineProcessorCount(), ( int ) MAXPROCESSORCOUNT, ( int ) GetParkedCoreCount() );
        DrawText( qwWinID, x, y, txtMain, bgCard, line, kStrLen( line ) );
        y += 20;

        SPrintf( line, "APIC Mode    : %s  |  Current Core Index: %d (HW APIC ID: %d)",
                 IsX2APICEnabled() ? "x2APIC (32-bit MSR)" : "xAPIC (MMIO)",
                 ( int ) GetAPICID(), ( int ) GetHardwareAPICID() );
        DrawText( qwWinID, x, y, txtSub, bgCard, line, kStrLen( line ) );
        y += 28;

        // Memory
        QWORD totalMB = GetTotalRAMSize();
        QWORD dynTotal = 0, dynUsed = 0;
        GetDynamicMemoryInformation( NULL, &dynTotal, NULL, &dynUsed );
        DrawText( qwWinID, x, y, accent, bgCard, "Memory", 6 );
        y += 22;
        SPrintf( line, "Total RAM    : %d MB  |  Kernel Heap: %d MB used / %d MB total",
                 ( int ) totalMB, ( int )( dynUsed / ( 1024 * 1024 ) ), ( int )( dynTotal / ( 1024 * 1024 ) ) );
        DrawText( qwWinID, x, y, txtMain, bgCard, line, kStrLen( line ) );
        y += 20;

        WINDOWMANAGER* pstWM = GetWindowManager();
        SPrintf( line, "Display      : %dx%d %d-bit TrueColor | DirectDraw/GDI: 16-bit RGB565 & 32-bit",
                 GetRectangleWidth( &( pstWM->stScreenArea ) ),
                 GetRectangleHeight( &( pstWM->stScreenArea ) ),
                 ( int ) pstWM->dwBitsPerPixel );
        DrawText( qwWinID, x, y, txtSub, bgCard, line, kStrLen( line ) );
        y += 24;

        // Storage Devices
        int devCount = BlockDev_GetCount();
        SPrintf( line, "Storage Devices (%d detected, NVMe=%d)", devCount, nvme_getDriveCount() );
        DrawText( qwWinID, x, y, accent, bgCard, line, kStrLen( line ) );
        y += 22;

        if( devCount == 0 )
        {
            DrawText( qwWinID, x, y, txtSub, bgCard, "No block storage devices detected.", 34 );
        }
        else
        {
            int maxShow = ( bodyY2 - y - 10 ) / 20;
            if( maxShow > devCount ) maxShow = devCount;
            for( int i = 0 ; i < maxShow ; i++ )
            {
                BLOCKDEV* bd = BlockDev_Get( i );
                if( bd == NULL ) continue;
                QWORD mb = ( bd->totalSectors * ( QWORD )( bd->sectorSize ? bd->sectorSize : 512 ) ) / ( 1024ULL * 1024ULL );
                SPrintf( line, "[%s] %s - %s (%d MB, %dB/sec)",
                         BlockDev_BusName( bd->bus ), bd->name, bd->model, ( int ) mb, ( int ) bd->sectorSize );
                if( kStrLen( line ) > 74 ) line[ 74 ] = '\0';
                DrawText( qwWinID, x, y, txtMain, bgCard, line, kStrLen( line ) );
                y += 20;
            }
        }
    }
    else if( iActiveTab == SETTINGS_TAB_NET )
    {
        DrawText( qwWinID, x, y, accent, bgCard, "Network Interface Drivers", 25 );
        y += 24;

        SPrintf( line, "Intel e1000/e1000e  : %s", e1000_isAvailable() ? e1000_getInfo() : "Not detected" );
        DrawText( qwWinID, x, y, e1000_isAvailable() ? RGB( 82, 232, 152 ) : txtSub, bgCard, line, kStrLen( line ) );
        y += 22;

        SPrintf( line, "Realtek PCIe GbE    : %s", rtl8169_isAvailable() ? rtl8169_getInfo() : "Not detected" );
        DrawText( qwWinID, x, y, rtl8169_isAvailable() ? RGB( 82, 232, 152 ) : txtSub, bgCard, line, kStrLen( line ) );
        y += 22;
        if( rtl8169_isAvailable() )
        {
            DWORD rTx = 0, rRx = 0, rErr = 0;
            rtl8169_getStats( &rTx, &rRx, &rErr );
            SPrintf( line, "   Realtek Link: %s (%d Mbps) | TX=%d RX=%d ERR=%d",
                     rtl8169_isLinkUp() ? "UP" : "DOWN", ( int ) rtl8169_getSpeedMbps(),
                     ( int ) rTx, ( int ) rRx, ( int ) rErr );
            DrawText( qwWinID, x, y, txtSub, bgCard, line, kStrLen( line ) );
            y += 20;
        }
        y += 10;

        DrawText( qwWinID, x, y, accent, bgCard, "Active Interface (eth0)", 23 );
        y += 24;

        netif_t* nif = netif_findbyname( "eth0" );
        if( nif == NULL )
        {
            DrawText( qwWinID, x, y, txtSub, bgCard, "eth0 is not attached (no supported NIC found).", 46 );
        }
        else
        {
            char ipStr[ 24 ], maskStr[ 24 ], gwStr[ 24 ];
            FormatIPv4( nif->ip, ipStr );
            FormatIPv4( nif->netmask, maskStr );
            FormatIPv4( nif->gw, gwStr );
            SPrintf( line, "IPv4 Address : %s", ipStr );
            DrawText( qwWinID, x, y, txtMain, bgCard, line, kStrLen( line ) ); y += 22;
            SPrintf( line, "Subnet Mask  : %s", maskStr );
            DrawText( qwWinID, x, y, txtMain, bgCard, line, kStrLen( line ) ); y += 22;
            SPrintf( line, "Gateway      : %s", gwStr );
            DrawText( qwWinID, x, y, txtMain, bgCard, line, kStrLen( line ) ); y += 22;
            if( nif->dev != NULL )
            {
                SPrintf( line, "MAC Address  : %X:%X:%X:%X:%X:%X",
                         nif->dev->dev_addr[ 0 ], nif->dev->dev_addr[ 1 ],
                         nif->dev->dev_addr[ 2 ], nif->dev->dev_addr[ 3 ],
                         nif->dev->dev_addr[ 4 ], nif->dev->dev_addr[ 5 ] );
                DrawText( qwWinID, x, y, txtSub, bgCard, line, kStrLen( line ) ); y += 28;
            }
            RECT btnDhcp;
            SetRectangleData( x, y, x + 210, y + 32, &btnDhcp );
            DrawButton( qwWinID, &btnDhcp, theme->stPanelActive, "Renew DHCP IP (eth0)", RGB( 255, 255, 255 ) );
        }
    }
    else if( iActiveTab == SETTINGS_TAB_AUDIO )
    {
        DrawText( qwWinID, x, y, accent, bgCard, "Audio Hardware & Unified Output Routing", 39 );
        y += 26;

        SPrintf( line, "1. Intel HD Audio (HDA) : %s", HDA_IsAvailable() ? HDA_GetCodecInfo() : "Not detected" );
        DrawText( qwWinID, x, y, HDA_IsAvailable() ? RGB( 82, 232, 152 ) : txtSub, bgCard, line, kStrLen( line ) );
        y += 22;
        if( HDA_IsAvailable() )
        {
            SPrintf( line, "   HDA PCM Frames Played: %d", ( int ) HDA_GetFramesPlayed() );
            DrawText( qwWinID, x, y, txtSub, bgCard, line, kStrLen( line ) );
            y += 20;
        }

        SPrintf( line, "2. Intel AC'97 Audio    : %s (frames: %d)",
                 AC97_IsAvailable() ? "READY" : "Not detected", ( int ) AC97_GetFramesPlayed() );
        DrawText( qwWinID, x, y, AC97_IsAvailable() ? RGB( 82, 232, 152 ) : txtSub, bgCard, line, kStrLen( line ) );
        y += 22;

        SPrintf( line, "3. USB Audio (UAC)      : %s (%d device(s))",
                 USB_Audio_IsAvailable() ? "READY" : "Not detected", USB_Audio_GetDeviceCount() );
        DrawText( qwWinID, x, y, USB_Audio_IsAvailable() ? RGB( 82, 232, 152 ) : txtSub, bgCard, line, kStrLen( line ) );
        y += 34;

        // Interactive Audio Test Buttons
        RECT btnBeep, btnChime;
        SetRectangleData( x, y, x + 190, y + 34, &btnBeep );
        SetRectangleData( x + 210, y, x + 410, y + 34, &btnChime );
        DrawButton( qwWinID, &btnBeep, theme->stPanelActive, "Test Beep (440Hz)", RGB( 255, 255, 255 ) );
        DrawButton( qwWinID, &btnChime, RGB( 38, 138, 98 ), "Play Chime Melody", RGB( 255, 255, 255 ) );
        y += 48;

        if( pcAudioStatus != NULL && pcAudioStatus[ 0 ] != '\0' )
        {
            DrawText( qwWinID, x, y, accent, bgCard, pcAudioStatus, kStrLen( pcAudioStatus ) );
        }
    }
    else if( iActiveTab == SETTINGS_TAB_THEME )
    {
        DrawText( qwWinID, x, y, accent, bgCard, "Desktop & Window UI Theme (Live Switch)", 39 );
        y += 26;

        int curTheme = GetGUITheme();
        int bw = ( ( bodyX2 - bodyX1 ) - 44 ) / 2;
        for( int i = 0 ; i < GUI_THEME_COUNT ; i++ )
        {
            const GUI_THEME_PALETTE* pal = GetGUIThemePalette( i );
            int col = i % 2;
            int row = i / 2;
            int bx1 = x + col * ( bw + 12 );
            int by1 = y + row * 48;
            int bx2 = bx1 + bw;
            int by2 = by1 + 38;

            DrawRect( qwWinID, bx1, by1, bx2, by2, pal->stPanelBg, TRUE );
            DrawRect( qwWinID, bx1, by1, bx2, by2, ( i == curTheme ) ? RGB( 255, 224, 96 ) : pal->stPanelBorder, FALSE );
            DrawRect( qwWinID, bx1 + 4, by1 + 4, bx1 + 26, by2 - 4, pal->stTitleActive, TRUE );
            DrawRect( qwWinID, bx1 + 28, by1 + 4, bx1 + 36, by2 - 4, pal->stDesktopAccent, TRUE );

            SPrintf( line, "%s%s", pal->pcName, ( i == curTheme ) ? " [ACTIVE]" : "" );
            DrawText( qwWinID, bx1 + 46, by1 + 11, pal->stPanelText, pal->stPanelBg, line, kStrLen( line ) );
        }
        y += 112;

        // 2-Beolsik Korean IME Section
        DrawText( qwWinID, x, y, accent, bgCard, "Korean 2-Beolsik IME (Shift+Space / Right Alt)", 46 );
        y += 26;

        RECT btnIME;
        SetRectangleData( x, y, x + 210, y + 30, &btnIME );
        BOOL bKor = HangulIME_IsKorean();
        DrawButton( qwWinID, &btnIME, bKor ? RGB( 34, 146, 98 ) : theme->stPanelActive,
                    bKor ? "Mode: Korean (2-Beolsik)" : "Mode: English (ASCII)",
                    RGB( 255, 255, 255 ) );
        y += 42;

        DrawText( qwWinID, x, y, txtSub, bgCard, "Type below to test Korean / English input live:", 47 );
        y += 22;

        // Input box
        int ix2 = bodyX2 - 16;
        COLOR inBg = bLight ? RGB( 248, 250, 255 ) : RGB( 14, 22, 38 );
        DrawRect( qwWinID, x, y, ix2, y + 30, inBg, TRUE );
        DrawRect( qwWinID, x, y, ix2, y + 30, accent, FALSE );
        if( pcTestText != NULL && pcTestText[ 0 ] != '\0' )
        {
            DrawText( qwWinID, x + 8, y + 7, txtMain, inBg, pcTestText, kStrLen( pcTestText ) );
        }
        else
        {
            DrawText( qwWinID, x + 8, y + 7, txtSub, inBg, "Click here and type (Shift+Space for Hangul)...", 47 );
        }
    }

    UpdateScreenByID( qwWinID );
}

void SettingsAppTask( void )
{
    if( IsGraphicMode() == FALSE ) return;

    RECT stScr;
    GetScreenArea( &stScr );
    int iX = ( GetRectangleWidth( &stScr ) - SETTINGS_WIN_W ) / 2;
    int iY = ( GetRectangleHeight( &stScr ) - SETTINGS_WIN_H ) / 2 - 16;
    if( iX < 10 ) iX = 10;
    if( iY < 10 ) iY = 10;

    QWORD qwWinID = CreateWindow( iX, iY, SETTINGS_WIN_W, SETTINGS_WIN_H,
                                  WINDOW_FLAGS_DEFAULT | WINDOW_FLAGS_RESIZABLE,
                                  "System Settings" );
    if( qwWinID == WINDOW_INVALIDID ) return;

    int iActiveTab = SETTINGS_TAB_HW;
    char vcTestText[ 128 ];
    int iTestLen = 0;
    vcTestText[ 0 ] = '\0';
    HANGUL_IME_STATE stIME;
    HangulIME_Init( &stIME );
    char vcAudioStatus[ 96 ];
    vcAudioStatus[ 0 ] = '\0';
    BOOL bLastKor = HangulIME_IsKorean();

    DebugLog_Write( "APP", "System Settings opened" );
    DrawSettingsUI( qwWinID, iActiveTab, vcTestText, vcAudioStatus );

    EVENT stEvent;
    while( 1 )
    {
        if( ReceiveEventFromWindowQueue( qwWinID, &stEvent ) == FALSE )
        {
            // Refresh IME pill inside Theme tab if toggled via hotkey
            if( iActiveTab == SETTINGS_TAB_THEME && bLastKor != HangulIME_IsKorean() )
            {
                bLastKor = HangulIME_IsKorean();
                HangulIME_Commit( &stIME );
                DrawSettingsUI( qwWinID, iActiveTab, vcTestText, vcAudioStatus );
            }
            Sleep( 10 );
            continue;
        }

        switch( stEvent.qwType )
        {
        case EVENT_WINDOW_CLOSE:
            DeleteWindow( qwWinID );
            return;

        case EVENT_WINDOW_RESIZE:
            DrawSettingsUI( qwWinID, iActiveTab, vcTestText, vcAudioStatus );
            break;

        case EVENT_MOUSE_LBUTTONDOWN:
        {
            int mx = stEvent.stMouseEvent.stPoint.iX;
            int my = stEvent.stMouseEvent.stPoint.iY;
            RECT stArea;
            GetWindowArea( qwWinID, &stArea );
            int W = GetRectangleWidth( &stArea );

            // Check top tabs
            int tabY1 = WINDOW_TITLEBAR_HEIGHT + 8;
            int tabY2 = tabY1 + 28;
            int tabW = ( W - 32 ) / SETTINGS_TAB_COUNT;
            if( my >= tabY1 && my <= tabY2 )
            {
                for( int t = 0 ; t < SETTINGS_TAB_COUNT ; t++ )
                {
                    int x1 = 12 + t * ( tabW + 4 );
                    int x2 = x1 + tabW - 2;
                    if( mx >= x1 && mx <= x2 )
                    {
                        iActiveTab = t;
                        DrawSettingsUI( qwWinID, iActiveTab, vcTestText, vcAudioStatus );
                        break;
                    }
                }
                break;
            }

            int bodyX1 = 12;
            int bodyY1 = tabY2 + 10;
            int bodyX2 = W - 13;
            int x = bodyX1 + 16;

            if( iActiveTab == SETTINGS_TAB_NET )
            {
                // Renew DHCP IP button area (matches bottom button in Network tab)
                int y = bodyY1 + 14 + 24 + 22 + 22 + ( rtl8169_isAvailable() ? 20 : 0 ) + 10 + 24 + 22 + 22 + 22 + 28;
                if( mx >= x && mx <= x + 210 && my >= y && my <= y + 32 )
                {
                    netif_t* nif = netif_findbyname( "eth0" );
                    if( nif != NULL )
                    {
                        dhcp_config_if( nif );
                        DrawSettingsUI( qwWinID, iActiveTab, vcTestText, vcAudioStatus );
                    }
                }
            }
            else if( iActiveTab == SETTINGS_TAB_AUDIO )
            {
                int y = bodyY1 + 14 + 26 + 22 + ( HDA_IsAvailable() ? 20 : 0 ) + 22 + 34;
                if( my >= y && my <= y + 34 )
                {
                    if( mx >= x && mx <= x + 190 )
                    {
                        SPrintf( vcAudioStatus, "Playing 440Hz tone via %s...",
                                 HDA_IsAvailable() ? "Intel HDA" :
                                 ( AC97_IsAvailable() ? "AC'97" :
                                 ( USB_Audio_IsAvailable() ? "USB Audio" : "No Audio Device" ) ) );
                        DrawSettingsUI( qwWinID, iActiveTab, vcTestText, vcAudioStatus );
                        PlayUnifiedTone( 440, 220 );
                        SPrintf( vcAudioStatus, "Beep complete! (HDA=%d, AC97=%d, USB=%d)",
                                 ( int ) HDA_GetFramesPlayed(), ( int ) AC97_GetFramesPlayed(),
                                 USB_Audio_GetDeviceCount() );
                        DrawSettingsUI( qwWinID, iActiveTab, vcTestText, vcAudioStatus );
                    }
                    else if( mx >= x + 210 && mx <= x + 410 )
                    {
                        SPrintf( vcAudioStatus, "Playing C-E-G-C chime melody..." );
                        DrawSettingsUI( qwWinID, iActiveTab, vcTestText, vcAudioStatus );
                        PlayUnifiedTone( 523, 120 );
                        PlayUnifiedTone( 659, 120 );
                        PlayUnifiedTone( 784, 120 );
                        PlayUnifiedTone( 1046, 200 );
                        SPrintf( vcAudioStatus, "Melody finished! (HDA frames=%d)",
                                 ( int ) HDA_GetFramesPlayed() );
                        DrawSettingsUI( qwWinID, iActiveTab, vcTestText, vcAudioStatus );
                    }
                }
            }
            else if( iActiveTab == SETTINGS_TAB_THEME )
            {
                int y = bodyY1 + 14 + 26;
                int bw = ( ( bodyX2 - bodyX1 ) - 44 ) / 2;
                for( int i = 0 ; i < GUI_THEME_COUNT ; i++ )
                {
                    int col = i % 2;
                    int row = i / 2;
                    int bx1 = x + col * ( bw + 12 );
                    int by1 = y + row * 48;
                    int bx2 = bx1 + bw;
                    int by2 = by1 + 38;
                    if( mx >= bx1 && mx <= bx2 && my >= by1 && my <= by2 )
                    {
                        SetGUITheme( i );
                        DrawSettingsUI( qwWinID, iActiveTab, vcTestText, vcAudioStatus );
                        break;
                    }
                }
                int imeBtnY = y + 112 + 26;
                if( mx >= x && mx <= x + 210 && my >= imeBtnY && my <= imeBtnY + 30 )
                {
                    HangulIME_Toggle();
                    bLastKor = HangulIME_IsKorean();
                    HangulIME_Commit( &stIME );
                    DrawSettingsUI( qwWinID, iActiveTab, vcTestText, vcAudioStatus );
                }
            }
            break;
        }

        case EVENT_KEY_DOWN:
        {
            if( iActiveTab == SETTINGS_TAB_THEME )
            {
                BYTE ch = stEvent.stKeyEvent.bASCIICode;
                if( ch == KEY_ENTER )
                {
                    HangulIME_Commit( &stIME );
                    iTestLen = 0;
                    vcTestText[ 0 ] = '\0';
                    DrawSettingsUI( qwWinID, iActiveTab, vcTestText, vcAudioStatus );
                }
                else if( HangulIME_EditBuffer( &stIME, vcTestText, sizeof( vcTestText ), &iTestLen, ch ) )
                {
                    DrawSettingsUI( qwWinID, iActiveTab, vcTestText, vcAudioStatus );
                }
            }
            break;
        }

        default:
            break;
        }
    }
}
