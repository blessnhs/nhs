/**
 *  파일 : SettingsApp.c
 *
 *  전체 기능 : 설정 창: 마우스, 키보드와 한글, 화면과 시계, 전원과 절전, 소리, 네트워크, 블루투스, 장치와 드라이버, 시스템 정보
 *    화면을 그릴 때 누를 수 있는 자리(HOTSPOT)와 할 일을 함께 적어 둔다. 그래서 보이는 자리와 눌리는 자리가 늘 같다
 *    값은 UserSettings.c가 디스크에 저장한다
 *
 *  이 파일을 쓰는 곳 : Panel.c
 */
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

#include "DriverManager.h"
#include "NetworkSettings.h"
#include "Panel.h"
#include "UserSettings.h"
#include "Power.h"
#include "Bluetooth.h"
#include "Mouse.h"
#include "WIN32/Win32API.h"

#define SETTINGS_WIN_W      800
#define SETTINGS_WIN_H      548
#define SETTINGS_SIDE_W     150

enum { PAGE_MOUSE, PAGE_KEYBOARD, PAGE_DISPLAY, PAGE_POWER, PAGE_SOUND, PAGE_NETWORK, PAGE_BLUETOOTH, PAGE_DEVICE, PAGE_SYSTEM, PAGE_COUNT };

static const char* const gs_vpcPages[ PAGE_COUNT ] = {
    "마우스", "키보드와 한글", "화면과 시계", "전원과 절전", "소리", "네트워크", "블루투스", "장치와 드라이버", "시스템 정보"
};

// Everything that can be clicked is noted while the page is drawn, so the drawing and the clicks always agree
enum
{
    ACT_PAGE = 1,       // value: page
    ACT_SET,            // *target = value
    ACT_SLIDER,         // *target = min + steps of the position
    ACT_VOLUME, ACT_MUTE, ACT_THEME, ACT_IME, ACT_LAUNCH, ACT_NETSETTINGS,
    ACT_DHCP, ACT_BEEP, ACT_CHIME, ACT_RESCAN, ACT_DEFAULT, ACT_DBLTEST,
    ACT_BRIGHTNESS, ACT_SLEEP,
    ACT_BLUETOOTH       // value: request * 100 + number
};
typedef struct
{
    RECT stArea;
    int iAction, iValue;
    int* piTarget;
    int iMin, iStep, iSteps;
    const char* pcExe;
} HOTSPOT;

typedef struct
{
    QWORD qwWinID;
    int iPage;
    HOTSPOT vstSpot[ 72 ];
    int iSpots;
    int iDragSpot;                      // slider that is being moved, -1 = none
    char vcText[ 128 ];                 // typing test
    int iTextLength;
    HANGUL_IME_STATE stIME;
    char vcStatus[ 160 ];               // result of the last button
    QWORD qwLastClick;
    int iDoubleClicks;
    COLOR stText, stSub, stAccent, stCard, stBorder, stButton;
} SETTINGSWINDOW;

/**
 *  소리 내 보기: 쓸 수 있는 소리 장치(HDA → AC97 → USB)를 골라 낸다
 *
 *  입력   : freqHz (DWORD) - 높이 (Hz)
 *           durMs (DWORD) - 길이 (ms)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → Click() → PlayUnifiedTone()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] SettingsAppTask() → Click() → PlayUnifiedTone()
 *  호출하는 곳 : Click()
 *  호출하는 함수 : HDA_IsAvailable(), HDA_PlayTone(), AC97_IsAvailable(), AC97_PlayTone(), USB_Audio_IsAvailable(), USB_Audio_PlayTone()
 */
static void PlayUnifiedTone( DWORD freqHz, DWORD durMs )
{
    if( HDA_IsAvailable() )
        HDA_PlayTone( freqHz, durMs );
    else if( AC97_IsAvailable() )
        AC97_PlayTone( freqHz, durMs );
    else if( USB_Audio_IsAvailable() )
        USB_Audio_PlayTone( freqHz, durMs );
}

/**
 *  IP 주소를 글자로 바꾸기
 *
 *  입력   : ip (DWORD) - 주소
 *  출력   : out (char*) - 글자
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → DrawSettingsUI() → FormatIPv4()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] SettingsAppTask() → DrawSettingsUI() → FormatIPv4()
 *  호출하는 곳 : DrawSettingsUI()
 *  호출하는 함수 : sprintf()
 */
static void FormatIPv4( DWORD ip, char* out )
{
    sprintf( out, "%d.%d.%d.%d",
             // [비트] 아래 바이트부터 한 바이트씩 꺼낸다
             ( int )( ip & 0xFF ),
             ( int )( ( ip >> 8 ) & 0xFF ),
             ( int )( ( ip >> 16 ) & 0xFF ),
             ( int )( ( ip >> 24 ) & 0xFF ) );
}

/**
 *  누를 수 있는 자리 하나 적어 두기
 *
 *  입력   : s (SETTINGSWINDOW*) - 설정 창의 상태
 *           x1 (int) - 왼쪽
 *           y1 (int) - 위쪽
 *           x2 (int) - 오른쪽
 *           y2 (int) - 아래쪽
 *           iAction (int) - 눌렀을 때 할 일 (ACT_…)
 *           iValue (int) - 할 일에 쓸 값
 *  반환   : HOTSPOT* - 적어 둔 자리. 더 넣을 값이 있으면 여기에 쓴다
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → DrawSettingsUI() → AddSpot()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] SettingsAppTask() → DrawSettingsUI() → AddSpot()
 *  호출하는 곳 : Button(), SliderRow(), DrawSettingsUI()
 *  호출하는 함수 : memset(), SetRectangleData()
 */
static HOTSPOT* AddSpot( SETTINGSWINDOW* s, int x1, int y1, int x2, int y2, int iAction, int iValue )
{
    static HOTSPOT s_stNone;
    HOTSPOT* h = &s_stNone;
    if( s->iSpots < ( int )( sizeof( s->vstSpot ) / sizeof( s->vstSpot[ 0 ] ) ) ) h = &s->vstSpot[ s->iSpots++ ];
    memset( h, 0, sizeof( *h ) );
    SetRectangleData( x1, y1, x2, y2, &h->stArea );
    h->iAction = iAction;
    h->iValue = iValue;
    return h;
}

/**
 *  글자 쓰기
 *
 *  입력   : s (SETTINGSWINDOW*) - 설정 창의 상태
 *           x (int) - 가로 위치
 *           y (int) - 세로 위치
 *           stColor (COLOR) - 글자색
 *           pcText (const char*) - 글자 (UTF-8)
 *  반환   : int - 글자의 가로 크기
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → DrawSettingsUI() → Text()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] SettingsAppTask() → DrawSettingsUI() → Text()
 *  호출하는 곳 : SliderRow(), ChoiceRow(), DrawBluetooth(), DrawSettingsUI()
 *  호출하는 함수 : strlen(), Win32_Utf8ToKr(), DrawText()
 */
static int Text( SETTINGSWINDOW* s, int x, int y, COLOR stColor, const char* pcText )
{
    char vcKr[ 160 ];
    int iLength = strlen( Win32_Utf8ToKr( pcText, vcKr, sizeof( vcKr ) ) );
    DrawText( s->qwWinID, x, y, stColor, COLOR_TRANSPARENT, vcKr, iLength );
    return iLength * FONT_ENGLISHWIDTH;
}

/**
 *  버튼 하나 그리고 누를 자리 적어 두기
 *
 *  입력   : s (SETTINGSWINDOW*) - 설정 창의 상태
 *           x (int) - 가로 위치
 *           y (int) - 세로 위치
 *           w (int) - 가로 크기
 *           pcText (const char*) - 글자 (UTF-8)
 *           bOn (BOOL) - TRUE면 골라진 모양
 *           iAction (int) - 눌렀을 때 할 일 (ACT_…)
 *           iValue (int) - 할 일에 쓸 값
 *  반환   : HOTSPOT* - 적어 둔 자리
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → DrawSettingsUI() → Button()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] SettingsAppTask() → DrawSettingsUI() → Button()
 *  호출하는 곳 : AppButton(), ChoiceRow(), DrawBluetooth(), DrawSettingsUI()
 *  호출하는 함수 : strlen(), Win32_Utf8ToKr(), GetGUITheme(), DrawPixelButton(), DrawRect(), DrawText(), AddSpot()
 */
static HOTSPOT* Button( SETTINGSWINDOW* s, int x, int y, int w, const char* pcText, BOOL bOn, int iAction, int iValue )
{
    char vcKr[ 96 ];
    int iWidth = strlen( Win32_Utf8ToKr( pcText, vcKr, sizeof( vcKr ) ) ) * FONT_ENGLISHWIDTH;
    if( GetGUITheme() == GUI_THEME_PIXEL )
        DrawPixelButton( s->qwWinID, x, y - 1, x + w, y + 29, bOn ? RGB( 84, 172, 96 ) : RGB( 226, 234, 246 ), FALSE );
    else
    {
        DrawRect( s->qwWinID, x, y, x + w, y + 28, bOn ? s->stButton : s->stCard, TRUE );
        DrawRect( s->qwWinID, x, y, x + w, y + 28, bOn ? s->stAccent : s->stBorder, FALSE );
    }
    DrawText( s->qwWinID, x + ( w - iWidth ) / 2, y + 7, bOn ? RGB( 255, 255, 255 ) : s->stText, COLOR_TRANSPARENT, vcKr, strlen( vcKr ) );
    return AddSpot( s, x, y, x + w, y + 28, iAction, iValue );
}

/**
 *  앱을 실행하는 버튼
 *
 *  입력   : s (SETTINGSWINDOW*) - 설정 창의 상태
 *           x (int) - 가로 위치
 *           y (int) - 세로 위치
 *           w (int) - 가로 크기
 *           pcText (const char*) - 글자 (UTF-8)
 *           pcExe (const char*) - 실행 파일 이름
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → DrawSettingsUI() → AppButton()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] SettingsAppTask() → DrawSettingsUI() → AppButton()
 *  호출하는 곳 : DrawSettingsUI()
 *  호출하는 함수 : Button()
 */
static void AppButton( SETTINGSWINDOW* s, int x, int y, int w, const char* pcText, const char* pcExe )
{
    Button( s, x, y, w, pcText, TRUE, ACT_LAUNCH, 0 )->pcExe = pcExe;
}

#define ROW_CONTROL 190     // the controls of a row start here
#define SLIDER_W    240

/**
 *  밀어서 값을 정하는 줄 그리기
 *
 *  입력   : s (SETTINGSWINDOW*) - 설정 창의 상태
 *           x (int) - 가로 위치
 *           y (int) - 세로 위치
 *           pcName (const char*) - 줄의 이름
 *           piTarget (int*) - 바꿀 설정 값의 자리
 *           iNow (int) - 지금 값
 *           iMin (int) - 가장 작은 값
 *           iStep (int) - 한 칸의 값
 *           iSteps (int) - 칸의 수
 *           pcValue (const char*) - 오른쪽에 보일 값
 *           iAction (int) - 눌렀을 때 할 일 (ACT_…)
 *  반환   : int - 다음 줄의 세로 위치
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → DrawSettingsUI() → SliderRow()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] SettingsAppTask() → DrawSettingsUI() → SliderRow()
 *  호출하는 곳 : DrawSettingsUI()
 *  호출하는 함수 : Text(), DrawRect(), GetGUITheme(), DrawPixelButton(), AddSpot()
 */
static int SliderRow( SETTINGSWINDOW* s, int x, int y, const char* pcName, int* piTarget, int iNow,
                      int iMin, int iStep, int iSteps, const char* pcValue, int iAction )
{
    int bx = x + ROW_CONTROL, by = y + 6;
    int iPos = ( iNow - iMin ) / iStep;
    if( iPos < 0 ) iPos = 0;
    if( iPos > iSteps ) iPos = iSteps;
    int kx = bx + iPos * SLIDER_W / iSteps;
    Text( s, x, y, s->stText, pcName );
    DrawRect( s->qwWinID, bx, by, bx + SLIDER_W, by + 5, s->stBorder, TRUE );
    DrawRect( s->qwWinID, bx, by, kx, by + 5, s->stAccent, TRUE );
    if( GetGUITheme() == GUI_THEME_PIXEL )
        DrawPixelButton( s->qwWinID, kx - 6, by - 7, kx + 7, by + 12, RGB( 255, 214, 92 ), FALSE );
    else
    {
        DrawRect( s->qwWinID, kx - 5, by - 6, kx + 5, by + 11, RGB( 245, 250, 255 ), TRUE );
        DrawRect( s->qwWinID, kx - 5, by - 6, kx + 5, by + 11, s->stButton, FALSE );
    }
    Text( s, bx + SLIDER_W + 24, y, s->stSub, pcValue );
    HOTSPOT* h = AddSpot( s, bx - 8, y - 6, bx + SLIDER_W + 8, y + 22, iAction, 0 );
    h->piTarget = piTarget;
    h->iMin = iMin;
    h->iStep = iStep;
    h->iSteps = iSteps;
    return y + 40;
}

/**
 *  둘 가운데 하나를 고르는 줄 그리기
 *
 *  입력   : s (SETTINGSWINDOW*) - 설정 창의 상태
 *           x (int) - 가로 위치
 *           y (int) - 세로 위치
 *           pcName (const char*) - 줄의 이름
 *           piTarget (int*) - 바꿀 설정 값의 자리
 *           pcOff (const char*) - 값이 0일 때의 버튼 글자
 *           pcOn (const char*) - 값이 1일 때의 버튼 글자
 *  반환   : int - 다음 줄의 세로 위치
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → DrawSettingsUI() → ChoiceRow()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] SettingsAppTask() → DrawSettingsUI() → ChoiceRow()
 *  호출하는 곳 : DrawBluetooth(), DrawSettingsUI()
 *  호출하는 함수 : Text(), Button()
 */
static int ChoiceRow( SETTINGSWINDOW* s, int x, int y, const char* pcName, int* piTarget, const char* pcOff, const char* pcOn )
{
    Text( s, x, y + 7, s->stText, pcName );
    Button( s, x + ROW_CONTROL, y, 116, pcOff, *piTarget == 0, ACT_SET, 0 )->piTarget = piTarget;
    Button( s, x + ROW_CONTROL + 124, y, 116, pcOn, *piTarget != 0, ACT_SET, 1 )->piTarget = piTarget;
    return y + 42;
}

/**
 *  블루투스 페이지 그리기: 어댑터, 연결한 기기, 찾기와 연결의 진행 상황
 *
 *  입력   : s (SETTINGSWINDOW*) - 설정 창의 상태
 *           x (int) - 가로 위치
 *           y (int) - 세로 위치
 *           iBottom (int) - 쓸 수 있는 가장 아래
 *           stGood (COLOR) - 연결됨을 나타내는 색
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → DrawSettingsUI() → DrawBluetooth()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] SettingsAppTask() → DrawSettingsUI() → DrawBluetooth()
 *  호출하는 곳 : DrawSettingsUI()
 *  호출하는 함수 : Bluetooth_GetStatus(), ChoiceRow(), Text(), sprintf(), memcmp(), strlen(), Button(), DrawRect()
 */
static void DrawBluetooth( SETTINGSWINDOW* s, int x, int y, int iBottom, COLOR stGood )
{
    static const char* const vpcKind[] = { "기기", "키보드", "마우스", "키보드와 마우스" };
    static BLUETOOTHSTATUS stNow;
    BTSTATUS* b = &stNow.stBt;
    USERSETTINGS* u = &g_stUserSettings;
    char line[ 200 ];
    Bluetooth_GetStatus( &stNow );

    y = ChoiceRow( s, x, y, "블루투스", &u->iBluetooth, "끄기", "켜기" );
    if( stNow.iAdapter == BLUETOOTH_NONE )
    {
        Text( s, x, y, s->stSub, "블루투스 어댑터를 찾지 못했습니다." );
        Text( s, x, y + 22, s->stSub, "내장 블루투스나 USB 동글을 USB 3 컨트롤러(xHCI)에서 쓸 수 있습니다." );
        return;
    }
    if( stNow.iAdapter == BLUETOOTH_OFF ) { Text( s, x, y, s->stSub, "꺼져 있습니다." ); return; }
    sprintf( line, "%s%s", stNow.vcAdapter, stNow.iAdapter == BLUETOOTH_START ? "  준비 중..." : stNow.iAdapter == BLUETOOTH_ON ? "  준비됨" : "" );
    Text( s, x, y, stNow.iAdapter == BLUETOOTH_ON ? stGood : s->stSub, line );
    y += 26;
    if( stNow.iAdapter != BLUETOOTH_ON ) return;

    int iDevices = 0;
    for( int i = 0 ; i < BT_DEVICES ; i++ )
    {
        BTDEVICE* d = &b->vstDevice[ i ];
        if( d->bUsed == 0 || d->bReady == 0 || memcmp( d->vbLocal, b->vbLocal, 6 ) != 0 ) continue;
        if( iDevices++ == 0 ) { Text( s, x, y, s->stAccent, "등록한 기기" ); y += 22; }
        Text( s, x + 8, y + 7, s->stText, d->vcName );
        // [비트] 아래 2비트 = 기기의 종류 (0 기기, 1 키보드, 2 마우스, 3 둘 다)
        sprintf( line, "%s, %s", vpcKind[ d->bKind & 3 ], b->vbConnected[ i ] ? "연결됨" : d->bLE ? "기기를 켜면 연결" : "연결 안 됨" );
        if( b->vbConnected[ i ] && b->vcBattery[ i ] >= 0 ) sprintf( line + strlen( line ), ", 배터리 %d%%", b->vcBattery[ i ] );
        Text( s, x + 226, y + 7, b->vbConnected[ i ] ? stGood : s->stSub, line );
        if( b->vbConnected[ i ] == 0 && d->bLE == 0 ) Button( s, x + 462, y, 60, "연결", TRUE, ACT_BLUETOOTH, BLUETOOTH_CONNECT * 100 + i );
        Button( s, x + 530, y, 60, "지우기", FALSE, ACT_BLUETOOTH, BLUETOOTH_REMOVE * 100 + i );
        y += 32;
    }
    y += iDevices ? 8 : 0;

    if( b->iPairState >= BT_PAIR_CONNECT && b->iPairState <= BT_PAIR_READ )
    {
        sprintf( line, "%s 등록 중", b->vcPairName );
        Text( s, x, y, s->stAccent, line );
        y += 26;
        if( b->iPairState == BT_PAIR_TYPE && b->vcPasskey[ 0 ] )
        {
            Text( s, x + 8, y, s->stText, "새 키보드에서 이 숫자를 치고 Enter를 누르세요." );
            DrawRect( s->qwWinID, x + 8, y + 24, x + 140, y + 62, s->stCard, TRUE );
            DrawRect( s->qwWinID, x + 8, y + 24, x + 140, y + 62, s->stAccent, FALSE );
            sprintf( line, "%c %c %c %c %c %c", b->vcPasskey[ 0 ], b->vcPasskey[ 1 ], b->vcPasskey[ 2 ], b->vcPasskey[ 3 ], b->vcPasskey[ 4 ], b->vcPasskey[ 5 ] );
            Text( s, x + 30, y + 35, s->stText, line );
            y += 72;
        }
        else
        {
            Text( s, x + 8, y, s->stText, b->iPairState == BT_PAIR_CONNECT ? "연결하는 중..." : b->iPairState == BT_PAIR_READ ? "기기 정보를 읽는 중..." : "암호를 정하는 중..." );
            y += 28;
        }
        Button( s, x + 8, y, 116, "취소", FALSE, ACT_BLUETOOTH, BLUETOOTH_CANCEL * 100 );
        return;
    }

    Text( s, x, y + 7, s->stAccent, "새 기기" );
    Button( s, x + ROW_CONTROL, y, 140, b->bScanning ? "찾기 멈추기" : "기기 찾기", !b->bScanning, ACT_BLUETOOTH, BLUETOOTH_SCAN * 100 + ( b->bScanning ? 0 : 1 ) );
    if( b->bScanning ) Text( s, x + ROW_CONTROL + 152, y + 7, s->stSub, "찾는 중..." );
    y += 36;
    if( b->iPairState == BT_PAIR_FAILED ) { Text( s, x + 8, y, s->stText, b->vcError ); y += 24; }
    else if( b->iPairState == BT_PAIR_DONE ) { sprintf( line, "%s 등록을 마쳤습니다.", b->vcPairName ); Text( s, x + 8, y, stGood, line ); y += 24; }
    if( b->iFound == 0 )
    {
        Text( s, x + 8, y, s->stSub, b->bScanning ? "키보드나 마우스를 연결 모드로 두세요 (보통 블루투스 단추를 길게 누름)." : "키보드와 마우스만 쓸 수 있습니다." );
        return;
    }
    for( int i = 0 ; i < b->iFound && y + 30 < iBottom ; i++ )
    {
        BTFOUND* f = &b->vstFound[ i ];
        BOOL bPaired = FALSE;
        for( int k = 0 ; k < BT_DEVICES ; k++ )
            if( b->vstDevice[ k ].bUsed && b->vbConnected[ k ] && b->vstDevice[ k ].bLE == f->bLE && memcmp( b->vstDevice[ k ].vbAddr, f->vbAddr, 6 ) == 0 ) bPaired = TRUE;
        if( bPaired ) continue;
        Text( s, x + 8, y + 7, s->stText, f->vcName[ 0 ] ? f->vcName : "이름 없는 기기" );
        // [비트] 아래 2비트 = 기기의 종류
        sprintf( line, "%s%s", vpcKind[ f->bKind & 3 ], f->bLE ? " (LE)" : "" );
        Text( s, x + 330, y + 7, s->stSub, line );
        Button( s, x + 530, y, 60, "등록", TRUE, ACT_BLUETOOTH, BLUETOOTH_PAIR * 100 + i );
        y += 32;
    }
}

/**
 *  설정 창 전체 그리기: 왼쪽은 페이지 목록, 오른쪽은 고른 페이지
 *
 *  입력   : s (SETTINGSWINDOW*) - 설정 창의 상태
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → DrawSettingsUI()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] SettingsAppTask() → DrawSettingsUI()
 *  호출하는 곳 : MoveSlider(), Click(), SettingsAppTask()
 *  호출하는 함수 : GetWindowArea(), GetRectangleWidth(), GetRectangleHeight(), GetGUIThemePalette(), GetGUITheme(), DrawRect(), DrawPixelButton(), Text(), AddSpot(), sprintf() 외 45개
 */
static void DrawSettingsUI( SETTINGSWINDOW* s )
{
    RECT stArea;
    QWORD qwWinID = s->qwWinID;
    if( GetWindowArea( qwWinID, &stArea ) == FALSE ) return;
    int W = GetRectangleWidth( &stArea );
    int H = GetRectangleHeight( &stArea );
    const GUI_THEME_PALETTE* theme = GetGUIThemePalette( GetGUITheme() );
    BOOL bPixel = ( GetGUITheme() == GUI_THEME_PIXEL );
    BOOL bLight = ( GetGUITheme() == GUI_THEME_LIGHT ) || bPixel;
    COLOR bgMain   = bPixel ? RGB( 212, 224, 240 ) : bLight ? RGB( 242, 246, 252 ) : RGB( 18, 28, 48 );
    COLOR bgCard   = bLight ? RGB( 255, 255, 255 ) : RGB( 26, 40, 68 );
    COLOR txtMain  = bLight ? RGB( 24, 34, 52 )    : RGB( 236, 244, 255 );
    COLOR txtSub   = bLight ? RGB( 84, 102, 128 )  : RGB( 154, 186, 224 );
    COLOR accent   = bPixel ? RGB( 100, 94, 190 ) : bLight ? RGB( 24, 104, 190 )  : theme->stDesktopAccent;
    COLOR good     = bLight ? RGB( 20, 130, 80 )   : RGB( 82, 232, 152 );
    USERSETTINGS* u = &g_stUserSettings;
    char line[ 160 ];

    s->stText = txtMain;
    s->stSub = txtSub;
    s->stAccent = accent;
    s->stCard = bgCard;
    s->stBorder = bLight ? RGB( 186, 200, 220 ) : RGB( 58, 92, 146 );
    s->stButton = theme->stPanelActive;
    s->iSpots = 0;

    DrawRect( qwWinID, 2, WINDOW_TITLEBAR_HEIGHT, W - 3, H - 3, bgMain, TRUE );
    int top = WINDOW_TITLEBAR_HEIGHT + 10;
    for( int i = 0 ; i < PAGE_COUNT ; i++ )
    {
        int y = top + i * 34;
        BOOL bOn = ( i == s->iPage );
        if( bOn )
        {
            if( bPixel ) DrawPixelButton( qwWinID, 8, y - 1, SETTINGS_SIDE_W, y + 30, RGB( 84, 172, 96 ), FALSE );
            else
            {
                DrawRect( qwWinID, 10, y, SETTINGS_SIDE_W, y + 29, s->stButton, TRUE );
                DrawRect( qwWinID, 10, y, 13, y + 29, accent, TRUE );
            }
        }
        Text( s, 22, y + 7, bOn ? RGB( 255, 255, 255 ) : txtMain, gs_vpcPages[ i ] );
        AddSpot( s, 10, y, SETTINGS_SIDE_W, y + 29, ACT_PAGE, i );
    }

    int bodyX2 = W - 13;
    int bodyY2 = H - 14;
    DrawRect( qwWinID, SETTINGS_SIDE_W + 10, top, bodyX2, bodyY2, bgCard, TRUE );
    DrawRect( qwWinID, SETTINGS_SIDE_W + 10, top, bodyX2, bodyY2, s->stBorder, FALSE );
    int x = SETTINGS_SIDE_W + 26;
    int y = top + 14;

    if( s->iPage == PAGE_MOUSE )
    {
        sprintf( line, u->iMouseSpeed == 5 ? "%d (기본)" : "%d", u->iMouseSpeed );
        y = SliderRow( s, x, y + 6, "포인터 이동 속도", &u->iMouseSpeed, u->iMouseSpeed, 1, 1, 9, line, ACT_SLIDER );
        y = ChoiceRow( s, x, y, "빠르게 움직이면 가속", &u->iMouseAccel, "끄기", "켜기" );
        sprintf( line, "%d배", u->iWheelSpeed );
        y = SliderRow( s, x, y + 6, "휠 속도", &u->iWheelSpeed, u->iWheelSpeed, 1, 1, 4, line, ACT_SLIDER );
        y = ChoiceRow( s, x, y, "주로 쓰는 버튼", &u->iMouseSwap, "왼쪽", "오른쪽" );
        sprintf( line, "%d.%d초 안에 두 번", u->iDoubleClickMs / 1000, u->iDoubleClickMs / 100 % 10 );
        y = SliderRow( s, x, y + 6, "두 번 클릭 간격", &u->iDoubleClickMs, u->iDoubleClickMs, 200, 100, 7, line, ACT_SLIDER );
        sprintf( line, "여기를 두 번 클릭: %d회 성공", s->iDoubleClicks );
        // [비트] 두 번 누를 때마다 비트 0이 바뀌어 버튼의 색이 번갈아 바뀐다
        Button( s, x + ROW_CONTROL, y, 248, line, ( s->iDoubleClicks & 1 ) != 0, ACT_DBLTEST, 0 );
        Text( s, x, y + 46, txtSub, "이동 속도는 일반 마우스에 적용됩니다." );
        Text( s, x, y + 66, txtSub, "펜 태블릿과 가상 머신의 마우스는 화면 위치를 직접 보냅니다." );
    }
    else if( s->iPage == PAGE_KEYBOARD )
    {
        y = ChoiceRow( s, x, y, "누르고 있으면 반복", &u->iKeyRepeat, "끄기", "켜기" );
        sprintf( line, "%d.%d초 뒤", u->iKeyDelayMs / 1000, u->iKeyDelayMs / 100 % 10 );
        y = SliderRow( s, x, y + 6, "반복 시작", &u->iKeyDelayMs, u->iKeyDelayMs, 200, 100, 8, line, ACT_SLIDER );
        sprintf( line, "1초에 %d번", u->iKeyRate );
        y = SliderRow( s, x, y + 2, "반복 속도", &u->iKeyRate, u->iKeyRate, 5, 5, 7, line, ACT_SLIDER );
        Text( s, x, y + 7, txtMain, "입력 상태" );
        Button( s, x + ROW_CONTROL, y, 116, "영문", !HangulIME_IsKorean(), ACT_IME, 0 );
        Button( s, x + ROW_CONTROL + 124, y, 116, "한글 두벌식", HangulIME_IsKorean(), ACT_IME, 1 );
        y += 40;
        Text( s, x, y, txtSub, "바꾸는 키: 한/영, 오른쪽 Alt, Shift+Space" );
        y += 34;
        Text( s, x, y, txtMain, "여기에 입력해 보기 (Enter: 지우기)" );
        y += 22;
        DrawRect( qwWinID, x, y, bodyX2 - 16, y + 30, bLight ? RGB( 248, 250, 255 ) : RGB( 14, 22, 38 ), TRUE );
        DrawRect( qwWinID, x, y, bodyX2 - 16, y + 30, accent, FALSE );
        // the test text is Korean in two bytes already
        int iMax = ( bodyX2 - 40 - x ) / FONT_ENGLISHWIDTH;
        int iFrom = 0;
        while( s->iTextLength - iFrom > iMax ) iFrom += ( ( BYTE ) s->vcText[ iFrom ] >= 0x80 ) ? 2 : 1;
        DrawText( qwWinID, x + 8, y + 7, txtMain, COLOR_TRANSPARENT, s->vcText + iFrom, s->iTextLength - iFrom );
        int cx = x + 8 + ( s->iTextLength - iFrom ) * FONT_ENGLISHWIDTH;
        DrawRect( qwWinID, cx, y + 6, cx + 1, y + 24, accent, TRUE );
    }
    else if( s->iPage == PAGE_DISPLAY )
    {
        Text( s, x, y, accent, "창과 메뉴의 색" );
        y += 26;
        int bw = ( bodyX2 - x - 28 ) / 2;
        for( int i = 0 ; i < GUI_THEME_COUNT ; i++ )
        {
            const GUI_THEME_PALETTE* pal = GetGUIThemePalette( i );
            BOOL bOn = ( i == GetGUITheme() );
            int bx1 = x + ( i % 2 ) * ( bw + 12 ), by1 = y + ( i / 2 ) * 48;
            int bx2 = bx1 + bw, by2 = by1 + 38;
            DrawRect( qwWinID, bx1, by1, bx2, by2, pal->stPanelBg, TRUE );
            DrawRect( qwWinID, bx1, by1, bx2, by2, bOn ? RGB( 255, 224, 96 ) : pal->stPanelBorder, FALSE );
            DrawRect( qwWinID, bx1 + 4, by1 + 4, bx1 + 26, by2 - 4, pal->stTitleActive, TRUE );
            DrawRect( qwWinID, bx1 + 28, by1 + 4, bx1 + 36, by2 - 4, pal->stDesktopAccent, TRUE );
            sprintf( line, bOn ? "%s (사용 중)" : "%s", pal->pcName );
            Text( s, bx1 + 46, by1 + 11, pal->stPanelText, line );
            AddSpot( s, bx1, by1, bx2, by2, ACT_THEME, i );
        }
        y += ( GUI_THEME_COUNT + 1 ) / 2 * 48 + 14;
        y = ChoiceRow( s, x, y, "도트 모험 화면의 움직임", &u->iDeskAnim, "끄기", "켜기" );
        y = ChoiceRow( s, x, y, "시계", &u->iClock24, "오전/오후", "24시간" ) + 10;
        WINDOWMANAGER* pstWM = GetWindowManager();
        sprintf( line, "지금 해상도: %d x %d, %d비트 색", GetRectangleWidth( &( pstWM->stScreenArea ) ),
                 GetRectangleHeight( &( pstWM->stScreenArea ) ), ( int ) pstWM->dwBitsPerPixel );
        Text( s, x, y, txtMain, line );
        y += 26;
        AppButton( s, x, y, 180, "해상도 바꾸기", "display.exe" );
        AppButton( s, x + 192, y, 180, "바탕화면 그림", "wallpaper.exe" );
        y += 44;
        y = ChoiceRow( s, x, y, "화면 오른쪽 아래 알림", &u->iNotify, "끄기", "켜기" );
        y = ChoiceRow( s, x, y, "알림 소리", &u->iNotifySound, "끄기", "켜기" );
    }
    else if( s->iPage == PAGE_POWER )
    {
        POWERSTATE stPower;
        int iBright = Power_GetBrightness();
        Power_GetState( &stPower );
        Text( s, x, y, accent, "배터리" );
        y += 24;
        if( stPower.bPresent )
        {
            sprintf( line, "%d%%  %s", stPower.iPercent, stPower.bCharging ? "충전 중" : stPower.bAC ? "전원 연결됨" : "배터리로 동작 중" );
            Text( s, x, y, txtMain, line );
            y += 20;
            line[ 0 ] = '\0';
            if( stPower.iMinutes >= 0 )
                sprintf( line, "%s %d시간 %d분", stPower.bCharging ? "다 찰 때까지 약" : "남은 시간 약", stPower.iMinutes / 60, stPower.iMinutes % 60 );
            if( stPower.iRate > 0 )
                sprintf( line + strlen( line ), "%s%s %d%s", line[ 0 ] ? ",  " : "", stPower.bCharging ? "충전" : "사용", stPower.iRate, stPower.bMilliAmp ? "mA" : "mW" );
            if( stPower.iHealth > 0 )
                sprintf( line + strlen( line ), "%s처음 용량의 %d%%", line[ 0 ] ? ",  " : "", stPower.iHealth );
            Text( s, x, y, txtSub, line );
        }
        else Text( s, x, y, txtSub, stPower.bValid ? "배터리가 꽂혀 있지 않습니다." : "배터리가 없는 컴퓨터이거나, 펌웨어가 알려 주지 않습니다." );
        y += 34;
        Text( s, x, y, accent, "화면" );
        y += 26;
        if( iBright >= 0 )
        {
            sprintf( line, "%d%%", iBright );
            y = SliderRow( s, x, y, "밝기", NULL, iBright, 5, 5, 19, line, ACT_BRIGHTNESS );
        }
        else { Text( s, x, y, txtSub, "이 화면은 밝기를 여기서 바꿀 수 없습니다. 모니터의 단추를 쓰세요." ); y += 30; }
        if( u->iSleepMinutes ) sprintf( line, "%d분 뒤", u->iSleepMinutes );
        else sprintf( line, "끄지 않음" );
        y = SliderRow( s, x, y + 2, "쓰지 않으면 화면 끄기", &u->iSleepMinutes, u->iSleepMinutes, 0, 5, 12, line, ACT_SLIDER );
        y = ChoiceRow( s, x, y, "노트북 덮개를 닫으면", &u->iLidSleep, "그대로", "화면 끄기" );
        y = ChoiceRow( s, x, y, "전원 단추를 누르면", &u->iPowerButton, "컴퓨터 끄기", "화면 끄기" );
        Text( s, x, y + 7, txtMain, "절전" );
        Button( s, x + ROW_CONTROL, y, 116, "지금 절전", TRUE, ACT_SLEEP, 0 );
        Text( s, x + ROW_CONTROL + 128, y + 7, txtSub, "키나 마우스로 다시 켜집니다" );
    }
    else if( s->iPage == PAGE_SOUND )
    {
        sprintf( line, "%d%%", HDA_GetVolume() );
        y = SliderRow( s, x, y + 6, "소리 크기", NULL, HDA_GetVolume(), 0, 5, 20, line, ACT_VOLUME );
        Text( s, x, y + 7, txtMain, "음소거" );
        Button( s, x + ROW_CONTROL, y, 116, "소리 켜기", !HDA_IsMuted(), ACT_MUTE, 0 );
        Button( s, x + ROW_CONTROL + 124, y, 116, "음소거", HDA_IsMuted(), ACT_MUTE, 1 );
        y += 46;
        Text( s, x, y + 7, txtMain, "소리 시험" );
        Button( s, x + ROW_CONTROL, y, 116, "삐 소리", TRUE, ACT_BEEP, 0 );
        Button( s, x + ROW_CONTROL + 124, y, 116, "멜로디", TRUE, ACT_CHIME, 0 );
        y += 50;
        Text( s, x, y, accent, "소리 장치" );
        y += 24;
        sprintf( line, "1. Intel HD Audio (HDA) : %s", HDA_IsAvailable() ? HDA_GetCodecInfo() : "Not detected" );
        DrawText( qwWinID, x, y, HDA_IsAvailable() ? good : txtSub, COLOR_TRANSPARENT, line, strlen( line ) );
        y += 22;
        if( HDA_IsAvailable() )
        {
            sprintf( line, "   HDA PCM Frames Played: %d", ( int ) HDA_GetFramesPlayed() );
            DrawText( qwWinID, x, y, txtSub, COLOR_TRANSPARENT, line, strlen( line ) );
            y += 20;
        }

        sprintf( line, "2. Intel AC'97 Audio    : %s (frames: %d)",
                 AC97_IsAvailable() ? "READY" : "Not detected", ( int ) AC97_GetFramesPlayed() );
        DrawText( qwWinID, x, y, AC97_IsAvailable() ? good : txtSub, COLOR_TRANSPARENT, line, strlen( line ) );
        y += 22;

        sprintf( line, "3. USB Audio (UAC)      : %s (%d device(s))",
                 USB_Audio_IsAvailable() ? "READY" : "Not detected", USB_Audio_GetDeviceCount() );
        DrawText( qwWinID, x, y, USB_Audio_IsAvailable() ? good : txtSub, COLOR_TRANSPARENT, line, strlen( line ) );
        y += 30;
        if( HDA_GetOutputCount() > 0 )
        {
            char vcName[ 64 ];
            HDA_GetOutputName( HDA_GetActiveOutput(), vcName );
            sprintf( line, "소리가 나오는 곳: %s", vcName );
            Text( s, x, y, accent, line );
            y += 26;
            for( int i = 0 ; i <= HDA_GetOutputCount() ; i++ )
            {
                HDA_GetOutputName( i, vcName );
                if( i == 0 ) sprintf( line, "자동" );
                else sprintf( line, "%d. %s", i, vcName );
                // [비트] 비트 0 = 왼쪽 칸(0)인지 오른쪽 칸(1)인지
                Button( s, x + ( i & 1 ) * 300, y + i / 2 * 36, 290, line, u->iSoundOut == i, ACT_SET, i )->piTarget = &u->iSoundOut;
            }
        }

    }
    else if( s->iPage == PAGE_NETWORK )
    {
        AppButton( s, x, y, 160, "무선랜(Wi-Fi) 연결", "wifimgr.exe" );
        Button( s, x + 172, y, 160, "IP 주소 설정", TRUE, ACT_NETSETTINGS, 0 );
        Button( s, x + 344, y, 160, "주소 다시 받기", netif_findbyname( "eth0" ) != NULL, ACT_DHCP, 0 );
        y += 46;
        DrawText( qwWinID, x, y, accent, COLOR_TRANSPARENT, "Network Interface Drivers", 25 );
        y += 24;

        sprintf( line, "Intel e1000/e1000e  : %s", e1000_isAvailable() ? e1000_getInfo() : "Not detected" );
        DrawText( qwWinID, x, y, e1000_isAvailable() ? good : txtSub, COLOR_TRANSPARENT, line, strlen( line ) );
        y += 22;

        sprintf( line, "Realtek PCIe GbE    : %s", rtl8169_isAvailable() ? rtl8169_getInfo() : "Not detected" );
        DrawText( qwWinID, x, y, rtl8169_isAvailable() ? good : txtSub, COLOR_TRANSPARENT, line, strlen( line ) );
        y += 22;
        if( rtl8169_isAvailable() )
        {
            DWORD rTx = 0, rRx = 0, rErr = 0;
            rtl8169_getStats( &rTx, &rRx, &rErr );
            sprintf( line, "   Realtek Link: %s (%d Mbps) | TX=%d RX=%d ERR=%d",
                     rtl8169_isLinkUp() ? "UP" : "DOWN", ( int ) rtl8169_getSpeedMbps(),
                     ( int ) rTx, ( int ) rRx, ( int ) rErr );
            DrawText( qwWinID, x, y, txtSub, COLOR_TRANSPARENT, line, strlen( line ) );
            y += 20;
        }
        y += 10;

        DrawText( qwWinID, x, y, accent, COLOR_TRANSPARENT, "Active Interface (eth0)", 23 );
        y += 24;

        netif_t* nif = netif_findbyname( "eth0" );
        if( nif == NULL )
        {
            DrawText( qwWinID, x, y, txtSub, COLOR_TRANSPARENT, "eth0 is not attached (no supported NIC found).", 46 );
        }
        else
        {
            char ipStr[ 24 ], maskStr[ 24 ], gwStr[ 24 ];
            FormatIPv4( nif->ip, ipStr );
            FormatIPv4( nif->netmask, maskStr );
            FormatIPv4( nif->gw, gwStr );
            sprintf( line, "IPv4 Address : %s", ipStr );
            DrawText( qwWinID, x, y, txtMain, COLOR_TRANSPARENT, line, strlen( line ) ); y += 22;
            sprintf( line, "Subnet Mask  : %s", maskStr );
            DrawText( qwWinID, x, y, txtMain, COLOR_TRANSPARENT, line, strlen( line ) ); y += 22;
            sprintf( line, "Gateway      : %s", gwStr );
            DrawText( qwWinID, x, y, txtMain, COLOR_TRANSPARENT, line, strlen( line ) ); y += 22;
            if( nif->dev != NULL )
            {
                sprintf( line, "MAC Address  : %X:%X:%X:%X:%X:%X",
                         nif->dev->dev_addr[ 0 ], nif->dev->dev_addr[ 1 ],
                         nif->dev->dev_addr[ 2 ], nif->dev->dev_addr[ 3 ],
                         nif->dev->dev_addr[ 4 ], nif->dev->dev_addr[ 5 ] );
                DrawText( qwWinID, x, y, txtSub, COLOR_TRANSPARENT, line, strlen( line ) ); y += 28;
            }
        }
    }
    else if( s->iPage == PAGE_BLUETOOTH ) DrawBluetooth( s, x, y + 6, bodyY2 - 30, good );
    else if( s->iPage == PAGE_DEVICE )
    {
        AppButton( s, x, y, 160, "장치 관리자", "devmgr.exe" );
        Button( s, x + 172, y, 180, "드라이버 다시 찾기", TRUE, ACT_RESCAN, 0 );
        AppButton( s, x + 364, y, 160, "하드웨어 점검", "selftest.exe" );
        y += 42;
        Text( s, x, y, accent, "드라이버 추가" );
        y += 22;
        Text( s, x, y, txtMain, "WinApps/Drivers 폴더에 .inf와 .sys 파일을 넣으면 바로 사용합니다." );
        y += 20;
        Text( s, x, y, txtSub, "폴더째 넣어도 됩니다. 커널을 다시 만들거나 재부팅하지 않습니다." );
        y += 30;
        // Storage Devices
        int devCount = BlockDev_GetCount();
        sprintf( line, "Storage Devices (%d detected, NVMe=%d)", devCount, nvme_getDriveCount() );
        DrawText( qwWinID, x, y, accent, COLOR_TRANSPARENT, line, strlen( line ) );
        y += 22;

        if( devCount == 0 )
        {
            DrawText( qwWinID, x, y, txtSub, COLOR_TRANSPARENT, "No block storage devices detected.", 34 );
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
                sprintf( line, "[%s] %s - %s (%d MB, %dB/sec)",
                         BlockDev_BusName( bd->bus ), bd->name, bd->model, ( int ) mb, ( int ) bd->sectorSize );
                if( strlen( line ) > 74 ) line[ 74 ] = '\0';
                DrawText( qwWinID, x, y, txtMain, COLOR_TRANSPARENT, line, strlen( line ) );
                y += 20;
            }
        }
    }
    else
    {
        DrawText( qwWinID, x, y, accent, COLOR_TRANSPARENT, "CPU & SMP Configuration (Up to 2048 Cores)", 42 );
        y += 24;

        sprintf( line, "Online Cores : %d / Max Supported: %d  (Parked excess: %d)",
                 GetOnlineProcessorCount(), ( int ) MAXPROCESSORCOUNT, ( int ) GetParkedCoreCount() );
        DrawText( qwWinID, x, y, txtMain, COLOR_TRANSPARENT, line, strlen( line ) );
        y += 20;

        sprintf( line, "APIC Mode    : %s  |  Current Core Index: %d (HW APIC ID: %d)",
                 IsX2APICEnabled() ? "x2APIC (32-bit MSR)" : "xAPIC (MMIO)",
                 ( int ) GetAPICID(), ( int ) GetHardwareAPICID() );
        DrawText( qwWinID, x, y, txtSub, COLOR_TRANSPARENT, line, strlen( line ) );
        y += 28;

        // Memory
        QWORD totalMB = GetInstalledRAMSize();
        QWORD dynTotal = 0, dynUsed = 0, highTotal = 0, highUsed = 0, dynStart, dynMeta;
        GetDynamicMemoryInformation( &dynStart, &dynTotal, &dynMeta, &dynUsed );
        GetHighMemoryInformation( &highTotal, &highUsed );
        DrawText( qwWinID, x, y, accent, COLOR_TRANSPARENT, "Memory", 6 );
        y += 22;
        sprintf( line, "Total RAM    : %d MB  |  Below 4GB: %d / %d MB used  |  Above 4GB: %d / %d MB used",
                 // [비트] 바이트를 MB로 바꾼다 (2의 20제곱으로 나누기)
                 ( int ) totalMB, ( int )( dynUsed >> 20 ), ( int )( dynTotal >> 20 ),
                 ( int )( highUsed >> 20 ), ( int )( highTotal >> 20 ) );
        DrawText( qwWinID, x, y, txtMain, COLOR_TRANSPARENT, line, strlen( line ) );
        y += 20;

        y += 4;

        y += 10;
        Button( s, x, y, 220, "이 창의 설정을 처음 값으로", FALSE, ACT_DEFAULT, 0 );
    }

    if( s->vcStatus[ 0 ] ) Text( s, x, bodyY2 - 26, accent, s->vcStatus );
    UpdateScreenByID( qwWinID );
}

/**
 *  마우스 아래의 누를 자리 찾기
 *
 *  입력   : s (SETTINGSWINDOW*) - 설정 창의 상태
 *           mx (int) - 마우스의 가로 위치
 *           my (int) - 마우스의 세로 위치
 *  반환   : int - 번호, 없으면 -1
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → FindSpot()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] SettingsAppTask() → FindSpot()
 *  호출하는 곳 : SettingsAppTask()
 *  호출하는 함수 : IsInRectangle()
 */
static int FindSpot( SETTINGSWINDOW* s, int mx, int my )
{
    for( int i = 0 ; i < s->iSpots ; i++ )
        if( IsInRectangle( &s->vstSpot[ i ].stArea, mx, my ) ) return i;
    return -1;
}

/**
 *  미는 막대를 마우스 자리로 옮기고 값 바꾸기 (밝기, 소리는 바로 적용한다)
 *
 *  입력   : s (SETTINGSWINDOW*) - 설정 창의 상태
 *           iSpot (int) - 막대의 번호
 *           mx (int) - 마우스의 가로 위치
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → MoveSlider()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] SettingsAppTask() → MoveSlider()
 *  호출하는 곳 : Click(), SettingsAppTask()
 *  호출하는 함수 : Power_GetBrightness(), Power_SetBrightness(), HDA_GetVolume(), HDA_SetVolume(), DrawSettingsUI()
 */
static void MoveSlider( SETTINGSWINDOW* s, int iSpot, int mx )
{
    HOTSPOT* h = &s->vstSpot[ iSpot ];
    int iPos = ( ( mx - ( h->stArea.iX1 + 8 ) ) * h->iSteps + SLIDER_W / 2 ) / SLIDER_W;
    if( iPos < 0 ) iPos = 0;
    if( iPos > h->iSteps ) iPos = h->iSteps;
    int iValue = h->iMin + iPos * h->iStep;
    if( h->iAction == ACT_BRIGHTNESS )
    {
        if( iValue == Power_GetBrightness() ) return;
        Power_SetBrightness( iValue );
    }
    else if( h->iAction == ACT_VOLUME )
    {
        if( iValue == HDA_GetVolume() ) return;
        HDA_SetVolume( iValue );
    }
    else
    {
        if( iValue == *h->piTarget ) return;
        *h->piTarget = iValue;
    }
    DrawSettingsUI( s );
}

/**
 *  누른 자리에 적혀 있는 일 하기
 *
 *  입력   : s (SETTINGSWINDOW*) - 설정 창의 상태
 *           mx (int) - 마우스의 가로 위치
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → Click()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] SettingsAppTask() → Click()
 *  호출하는 곳 : SettingsAppTask()
 *  호출하는 함수 : MoveSlider(), HDA_SelectOutput(), PlayUnifiedTone(), HDA_SetMute(), SetGUITheme(), Panel_LaunchWinApp(), UserSettings_Default(), sprintf(), HangulIME_IsKorean(), HangulIME_Toggle() 외 10개
 */
static void Click( SETTINGSWINDOW* s, int mx )
{
    HOTSPOT* h = &s->vstSpot[ s->iDragSpot ];
    int iValue = h->iValue;
    if( h->iAction == ACT_SLIDER || h->iAction == ACT_VOLUME || h->iAction == ACT_BRIGHTNESS )
    {
        MoveSlider( s, s->iDragSpot, mx );
        return;
    }
    s->iDragSpot = -1;
    s->vcStatus[ 0 ] = '\0';
    switch( h->iAction )
    {
    case ACT_PAGE:        s->iPage = iValue; break;
    case ACT_SET:
        *h->piTarget = iValue;
        if( h->piTarget == &g_stUserSettings.iSoundOut )
        {
            HDA_SelectOutput( iValue );
            PlayUnifiedTone( 440, 220 );
        }
        break;
    case ACT_MUTE:        HDA_SetMute( iValue ? TRUE : FALSE ); break;
    case ACT_THEME:       SetGUITheme( iValue ); break;
    case ACT_LAUNCH:      Panel_LaunchWinApp( h->pcExe ); break;
    case ACT_DEFAULT:
        UserSettings_Default();
        HDA_SelectOutput( g_stUserSettings.iSoundOut );
        sprintf( s->vcStatus, "마우스, 키보드, 시계, 알림 설정을 처음 값으로 되돌렸습니다." );
        break;
    case ACT_IME:
        if( ( HangulIME_IsKorean() ? 1 : 0 ) != iValue ) HangulIME_Toggle();
        HangulIME_Commit( &s->stIME );
        break;
    case ACT_NETSETTINGS:
        // [비트] 스레드로 만들고, 우선순위는 낮게 한다
        CreateTask( TASK_FLAGS_LOW | TASK_FLAGS_THREAD, 0, 0, ( QWORD ) NetworkSettingsTask, TASK_LOADBALANCINGID );
        break;
    case ACT_DHCP:
    {
        netif_t* nif = netif_findbyname( "eth0" );
        if( nif == NULL ) break;
        dhcp_config_if( nif );
        sprintf( s->vcStatus, "주소를 요청했습니다." );
        break;
    }
    case ACT_BLUETOOTH:   Bluetooth_Request( iValue / 100, iValue % 100 ); break;
    case ACT_SLEEP:
        Power_RequestSleep();
        break;
    case ACT_BEEP:
        PlayUnifiedTone( 440, 220 );
        break;
    case ACT_CHIME:
        PlayUnifiedTone( 523, 120 );
        PlayUnifiedTone( 659, 120 );
        PlayUnifiedTone( 784, 120 );
        PlayUnifiedTone( 1046, 200 );
        break;
    case ACT_RESCAN:
        sprintf( s->vcStatus, "드라이버를 찾는 중입니다..." );
        DrawSettingsUI( s );
        if( DriverManager_Rescan( s->vcStatus, sizeof( s->vcStatus ) ) == FALSE && s->vcStatus[ 0 ] == '\0' )
            sprintf( s->vcStatus, "드라이버 관리자가 응답하지 않습니다." );
        break;
    case ACT_DBLTEST:
    {
        QWORD qwNow = GetTickCount();
        if( qwNow - s->qwLastClick < ( QWORD ) g_stUserSettings.iDoubleClickMs )
        {
            s->iDoubleClicks++;
            s->qwLastClick = 0;
        }
        else s->qwLastClick = qwNow;
        break;
    }
    }
    DrawSettingsUI( s );
}

/**
 *  설정 창 태스크: 창을 만들고, 닫을 때까지 마우스와 키보드를 처리한다
 *
 *  기능   : 소리 크기나 배터리처럼 밖에서 바뀌는 값은 수 하나로 묶어 두고, 달라졌을 때만 다시 그린다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] SettingsAppTask()
 *  등록된 표 : gs_vstPrograms
 *  호출하는 곳 : ProcessApplicationPanelWindowEvent()(주소를 넘김)
 *  호출하는 함수 : IsGraphicMode(), GetScreenArea(), GetRectangleWidth(), GetRectangleHeight(), AllocateMemory(), memset(), HangulIME_Init(), CreateWindow(), Win32_Utf8ToKr(), FreeMemory() 외 16개
 */
void SettingsAppTask( void )
{
    if( IsGraphicMode() == FALSE ) return;

    RECT stScr;
    char vcTitle[ 32 ];
    GetScreenArea( &stScr );
    int iX = ( GetRectangleWidth( &stScr ) - SETTINGS_WIN_W ) / 2;
    int iY = ( GetRectangleHeight( &stScr ) - SETTINGS_WIN_H ) / 2 - 16;
    if( iX < 0 ) iX = 0;
    if( iY < 0 ) iY = 0;

    SETTINGSWINDOW* s = ( SETTINGSWINDOW* ) AllocateMemory( sizeof( SETTINGSWINDOW ) );
    if( s == NULL ) return;
    memset( s, 0, sizeof( *s ) );
    s->iDragSpot = -1;
    HangulIME_Init( &s->stIME );
    // [비트] WINDOW_FLAGS_DEFAULT, WINDOW_FLAGS_RESIZABLE 표시를 함께 쓴다
    s->qwWinID = CreateWindow( iX, iY, SETTINGS_WIN_W, SETTINGS_WIN_H, WINDOW_FLAGS_DEFAULT | WINDOW_FLAGS_RESIZABLE,
                               Win32_Utf8ToKr( "설정", vcTitle, sizeof( vcTitle ) ) );
    if( s->qwWinID == WINDOW_INVALIDID )
    {
        FreeMemory( s );
        return;
    }
    DebugLog_Write( "APP", "System Settings opened" );
    if( g_bSettingsPowerPage ) { g_bSettingsPowerPage = FALSE; s->iPage = PAGE_POWER; }
    DrawSettingsUI( s );

    EVENT stEvent;
    DWORD dwShown = 0;
    while( 1 )
    {
        if( ReceiveEventFromWindowQueue( s->qwWinID, &stEvent ) == FALSE )
        {
            // The taskbar and the keyboard change the volume and the input mode too
            // [비트] 비트 7~0 = 소리 크기, 비트 8 = 음소거, 비트 9 = 한글 입력
            DWORD dwNow = ( DWORD ) HDA_GetVolume() | ( HDA_IsMuted() ? 0x100U : 0U ) | ( HangulIME_IsKorean() ? 0x200U : 0U );
            if( s->iPage == PAGE_POWER )
            {
                POWERSTATE stPower;
                Power_GetState( &stPower );
                // [비트] 비트 16~10 = 밝기, 23~17 = 배터리 남은 양, 29~24 = 남은 시간, 30 = 전원 연결, 31 = 충전 중
                dwNow |= ( DWORD )( Power_GetBrightness() & 127 ) << 10 | ( DWORD )( stPower.iPercent & 127 ) << 17 |
                         ( DWORD )( stPower.iMinutes & 63 ) << 24 | ( DWORD ) stPower.bAC << 30 | ( DWORD ) stPower.bCharging << 31;
            }
            if( s->iPage == PAGE_BLUETOOTH ) dwNow = Bluetooth_GetStatus( NULL );
            if( dwNow != dwShown )
            {
                dwShown = dwNow;
                DrawSettingsUI( s );
            }
            Sleep( 10 );
            continue;
        }

        switch( stEvent.qwType )
        {
        case EVENT_WINDOW_CLOSE:
            DeleteWindow( s->qwWinID );
            FreeMemory( s );
            return;

        case EVENT_WINDOW_RESIZE:
            DrawSettingsUI( s );
            break;

        case EVENT_MOUSE_LBUTTONDOWN:
            s->iDragSpot = FindSpot( s, stEvent.stMouseEvent.stPoint.iX, stEvent.stMouseEvent.stPoint.iY );
            if( s->iDragSpot >= 0 ) Click( s, stEvent.stMouseEvent.stPoint.iX );
            break;

        case EVENT_MOUSE_MOVE:
            // [비트] MOUSE_LBUTTONDOWN 표시가 없는지 확인한다
            if( ( stEvent.stMouseEvent.bButtonStatus & MOUSE_LBUTTONDOWN ) == 0 ) s->iDragSpot = -1;
            if( s->iDragSpot >= 0 ) MoveSlider( s, s->iDragSpot, stEvent.stMouseEvent.stPoint.iX );
            break;

        case EVENT_MOUSE_LBUTTONUP:
            s->iDragSpot = -1;
            break;

        case EVENT_KEY_DOWN:
        {
            BYTE ch = stEvent.stKeyEvent.bASCIICode;
            if( s->iPage != PAGE_KEYBOARD ) break;
            if( ch == KEY_ENTER )
            {
                HangulIME_Commit( &s->stIME );
                s->iTextLength = 0;
                s->vcText[ 0 ] = '\0';
                DrawSettingsUI( s );
            }
            else if( HangulIME_EditBuffer( &s->stIME, s->vcText, sizeof( s->vcText ), &s->iTextLength, ch ) )
                DrawSettingsUI( s );
            break;
        }

        default:
            break;
        }
    }
}
