#include "Power.h"
#include "ACPI.h"
#include "AcpiAml.h"
#include "AssemblyUtility.h"
#include "DebugLog.h"
#include "Notify.h"
#include "PCI.h"
#include "Task.h"
#include "UserSettings.h"
#include "Utility.h"
#include "Window.h"
#include "DriverManager.h"
#include "Graphics.h"

#define MAX_BATTERY     3

static POWERSTATE gs_stState = { FALSE, FALSE, TRUE, FALSE, 0, -1, -1, FALSE, -1 };
static AMLNODE* gs_vpstBattery[ MAX_BATTERY ];
static int gs_iBatteries = 0;
static AMLNODE* gs_pstAC = NULL;
static AMLNODE* gs_pstLid = NULL;
static AMLNODE* gs_pstEC = NULL;
static AMLNODE* gs_pstPanel = NULL;         // display with _BCL and _BCM
static WORD gs_wPm1Event[ 2 ], gs_wPm1Control;
static BYTE gs_bPm1EventLength = 4;
static BOOL gs_bAcpiMode = FALSE;
static BOOL gs_bRefresh = TRUE;             // the firmware reported a change of the battery

static volatile BYTE* gs_pbGpu = NULL;      // registers of the Intel graphics
static BOOL gs_bCnpPwm = FALSE;             // Cannon Lake and later: other registers
static DWORD gs_dwPwmMax = 0;
static int gs_iBrightness = -1;             // what the hardware has now
static QWORD gs_vqwLevels[ 101 ];           // levels of _BCL
static int gs_iLevels = 0;
static volatile int gs_iKeySteps = 0;       // brightness keys, handled by the task

static volatile BOOL gs_bSleepRequest = FALSE, gs_bAsleep = FALSE, gs_bWake = FALSE;
static volatile QWORD gs_qwLastInput = 0, gs_qwSleepTick = 0;

void Power_GetState( POWERSTATE* pst ) { *pst = gs_stState; }
BOOL Power_IsAsleep( void ) { return gs_bAsleep; }

// =============================================================================
// Brightness
// =============================================================================
#define PWM_CTL1        0xC8250     // bit 31 = on
#define PWM_CTL2        0xC8254     // up to Kaby Lake: upper half = maximum, lower half = level. Later: maximum
#define PWM_DUTY        0xC8258     // Cannon Lake and later: level

static DWORD GpuRead( DWORD dw ) { return *( volatile DWORD* )( gs_pbGpu + dw ); }
static void GpuWrite( DWORD dw, DWORD v ) { *( volatile DWORD* )( gs_pbGpu + dw ) = v; ( void ) GpuRead( dw ); }

static void FindIntelBacklight( void )
{
    pciDev_t* pstGpu = NULL;
    WORD wBridge = 0;
    for( element* el = pci_devices.head ; el ; el = el->next )
    {
        pciDev_t* d = ( pciDev_t* ) el->data;
        if( d == NULL || d->vendorID != 0x8086 ) continue;
        if( d->classID == 0x03 && d->bus == 0 && d->device == 2 && d->func == 0 ) pstGpu = d;
        if( d->bus == 0 && d->device == 0x1F && d->func == 0 ) wBridge = d->deviceID & 0xFF80;
    }
    if( pstGpu == NULL || pstGpu->bar[ 0 ].baseAddress == 0 || pstGpu->bar[ 0 ].memoryType != PCI_MMIO ) return;
    switch( wBridge )
    {
    case 0x8C00: case 0x9C00: case 0x8C80: case 0x9C80:     // Lynx Point, Wildcat Point
    case 0xA100: case 0x9D00: case 0xA280:                  // Sunrise Point, Union Point
        break;
    case 0xA300: case 0x9D80: case 0x0280: case 0x0680: case 0x3480: case 0xA080:   // Cannon Point .. Tiger Point
        gs_bCnpPwm = TRUE;
        break;
    default:
        DebugLog_Write( "POWER", "Backlight: unknown Intel chipset %X", ( DWORD ) wBridge );
        return;
    }
    pci_mapMMIO( ( uintptr_t ) pstGpu->bar[ 0 ].baseAddress, 0x200000 );
    gs_pbGpu = ( volatile BYTE* )( uintptr_t ) pstGpu->bar[ 0 ].baseAddress;
    DWORD dwCtl = GpuRead( PWM_CTL1 ), dwFreq = GpuRead( PWM_CTL2 ), dwDuty = gs_bCnpPwm ? GpuRead( PWM_DUTY ) : ( dwFreq & 0xFFFF );
    DebugLog_Write( "POWER", "Backlight: chipset=%X ctl=%X freq=%X duty=%X", ( DWORD ) wBridge, dwCtl, dwFreq, dwDuty );
    gs_dwPwmMax = gs_bCnpPwm ? dwFreq : dwFreq >> 16;
    // Only when the firmware uses this signal for the panel. 0xFFFFFFFF = the registers do not answer.
    if( dwCtl == 0xFFFFFFFFU || ( dwCtl & 0x80000000U ) == 0 || gs_dwPwmMax < 20 || dwDuty > gs_dwPwmMax )
    {
        gs_pbGpu = NULL;
        return;
    }
    gs_iBrightness = ( int )( ( ( QWORD ) dwDuty * 100 + gs_dwPwmMax / 2 ) / gs_dwPwmMax );
    if( gs_iBrightness < 5 ) gs_iBrightness = 5;
}

// The firmware knows how to set the brightness: _BCL lists the levels, _BCM sets one
static void FindAcpiBacklight( void )
{
    for( AMLNODE* d = AML_NextDevice( NULL ) ; d ; d = AML_NextDevice( d ) )
    {
        AMLVALUE v;
        QWORD q;
        if( AML_Find( d, "_BCL" ) == NULL || AML_Find( d, "_BCM" ) == NULL ) continue;
        // Firmware describes several graphics cards. Take the one that exists.
        AMLNODE* pstCard = AML_Parent( d );
        QWORD qwAddress = 0;
        if( AML_EvaluateInt( pstCard, "_ADR", &qwAddress ) == FALSE ) continue;
        BOOL bFound = FALSE;
        for( element* el = pci_devices.head ; el ; el = el->next )
        {
            pciDev_t* p = ( pciDev_t* ) el->data;
            if( p && p->classID == 0x03 && p->bus == 0 && p->device == ( qwAddress >> 16 ) && p->func == ( qwAddress & 7 ) ) bFound = TRUE;
        }
        if( bFound == FALSE || AML_Evaluate( AML_Find( d, "_BCL" ), 0, NULL, &v ) == FALSE ) continue;
        gs_iLevels = 0;
        for( DWORD i = 2 ; i < v.dwLen && gs_iLevels < 101 ; i++ )      // the first two: with and without power supply
            if( AML_PackageInt( &v, i, &q ) && q <= 100 )
            {
                int k = gs_iLevels++;
                while( k > 0 && gs_vqwLevels[ k - 1 ] > q ) { gs_vqwLevels[ k ] = gs_vqwLevels[ k - 1 ]; k--; }
                gs_vqwLevels[ k ] = q;
            }
        if( gs_iLevels < 2 ) continue;
        gs_pstPanel = d;
        gs_iBrightness = AML_EvaluateInt( d, "_BQC", &q ) && q <= 100 ? ( int ) q : ( int ) gs_vqwLevels[ gs_iLevels - 1 ];
        if( gs_iBrightness < 5 ) gs_iBrightness = 5;
        return;
    }
}

static void ApplyBrightness( int iPercent )
{
    if( gs_pbGpu )
    {
        DWORD dw = ( DWORD )( ( ( QWORD ) gs_dwPwmMax * iPercent + 50 ) / 100 );
        if( gs_bCnpPwm ) GpuWrite( PWM_DUTY, dw );
        else GpuWrite( PWM_CTL2, gs_dwPwmMax << 16 | dw );
    }
    else if( gs_pstPanel )
    {
        QWORD q = gs_vqwLevels[ 0 ];
        for( int i = 0 ; i < gs_iLevels ; i++ )
            if( ( gs_vqwLevels[ i ] > iPercent ? gs_vqwLevels[ i ] - iPercent : iPercent - gs_vqwLevels[ i ] ) <
                ( q > iPercent ? q - iPercent : iPercent - q ) ) q = gs_vqwLevels[ i ];
        if( !AML_Evaluate( AML_Find( gs_pstPanel, "_BCM" ), 1, &q, NULL ) )
            DebugLog_Write( "POWER", "_BCM: %s", AML_LastError() );
    }
}

static void SwitchBacklight( BOOL bOn )
{
    if( gs_pbGpu )
    {
        DWORD dw = GpuRead( PWM_CTL1 );
        GpuWrite( PWM_CTL1, bOn ? dw | 0x80000000U : dw & 0x7FFFFFFFU );
        if( bOn ) ApplyBrightness( gs_iBrightness );
    }
    else if( gs_pstPanel ) ApplyBrightness( bOn ? gs_iBrightness : 0 );
}

int Power_GetBrightness( void )
{
    if( gs_pbGpu == NULL && gs_pstPanel == NULL ) return -1;
    return g_stUserSettings.iBrightness ? g_stUserSettings.iBrightness : gs_iBrightness;
}

void Power_SetBrightness( int iPercent )        // the task does the work
{
    g_stUserSettings.iBrightness = iPercent < 5 ? 5 : iPercent > 100 ? 100 : iPercent;
}

const char* Power_GetBrightnessDriver( void ) { return gs_pbGpu ? "Intel" : gs_pstPanel ? "ACPI" : ""; }

// =============================================================================
// Battery
// =============================================================================
static void ReadBattery( void )
{
    POWERSTATE st = { FALSE, FALSE, TRUE, FALSE, 0, -1, -1, FALSE, -1 };
    QWORD qwRemain = 0, qwFull = 0, qwDesign = 0, qwRate = 0, q;
    BOOL bDischarging = FALSE, bRate = TRUE;
    static BOOL s_bLogged = FALSE;

    st.bValid = gs_iBatteries > 0;
    if( gs_pstAC && AML_EvaluateInt( gs_pstAC, "_PSR", &q ) ) st.bAC = q != 0;
    for( int i = 0 ; i < gs_iBatteries ; i++ )
    {
        AMLVALUE v;
        QWORD vqw[ 4 ] = { 0, 0, 0, 0 }, qwUnit = 0, qwLast = 0, qwNew = 0;
        AMLNODE* b = gs_vpstBattery[ i ];
        if( AML_Find( b, "_STA" ) && ( AML_EvaluateInt( b, "_STA", &q ) == FALSE || ( q & 0x10 ) == 0 ) ) continue;
        BOOL bInfo = FALSE;
        if( AML_Evaluate( AML_Find( b, "_BIX" ), 0, NULL, &v ) && AML_PackageInt( &v, 3, &qwLast ) )
        {
            AML_PackageInt( &v, 1, &qwUnit );
            AML_PackageInt( &v, 2, &qwNew );
            bInfo = TRUE;
        }
        else if( AML_Evaluate( AML_Find( b, "_BIF" ), 0, NULL, &v ) && AML_PackageInt( &v, 2, &qwLast ) )
        {
            AML_PackageInt( &v, 0, &qwUnit );
            AML_PackageInt( &v, 1, &qwNew );
            bInfo = TRUE;
        }
        BOOL bStatus = AML_Evaluate( AML_Find( b, "_BST" ), 0, NULL, &v );
        for( DWORD k = 0 ; bStatus && k < 4 ; k++ ) AML_PackageInt( &v, k, &vqw[ k ] );
        if( s_bLogged == FALSE )
            DebugLog_Write( "POWER", "battery %d: info=%d unit=%d design=%d full=%d state=%X rate=%d left=%d mV=%d %s", i, bInfo,
                            ( int ) qwUnit, ( int ) qwNew, ( int ) qwLast, ( DWORD ) vqw[ 0 ], ( int ) vqw[ 1 ], ( int ) vqw[ 2 ],
                            ( int ) vqw[ 3 ], bStatus ? "" : AML_LastError() );
        if( bInfo == FALSE || bStatus == FALSE ) continue;
        if( qwLast == 0 || qwLast >= 0x7FFFFFFF ) qwLast = qwNew;
        if( qwLast == 0 || qwLast >= 0x7FFFFFFF || vqw[ 2 ] >= 0x7FFFFFFF ) continue;
        st.bPresent = TRUE;
        st.bMilliAmp = qwUnit != 0;
        qwRemain += vqw[ 2 ];
        qwFull += qwLast;
        if( qwNew < 0x7FFFFFFF ) qwDesign += qwNew;
        if( vqw[ 1 ] >= 0x7FFFFFFF ) bRate = FALSE;
        else if( ( vqw[ 1 ] & 0x8000 ) && vqw[ 1 ] <= 0xFFFF ) qwRate += 0x10000 - vqw[ 1 ];    // negative numbers of 16 bits
        else qwRate += vqw[ 1 ];
        if( vqw[ 0 ] & 1 ) bDischarging = TRUE;
        if( vqw[ 0 ] & 2 ) st.bCharging = TRUE;
    }
    s_bLogged = TRUE;
    if( st.bPresent )
    {
        st.iPercent = ( int )( ( qwRemain * 100 + qwFull / 2 ) / qwFull );
        if( st.iPercent > 100 ) st.iPercent = 100;
        if( gs_pstAC == NULL ) st.bAC = !bDischarging;
        if( bRate && qwRate )
        {
            QWORD m = st.bCharging ? ( qwFull > qwRemain ? ( qwFull - qwRemain ) * 60 / qwRate : 0 ) : bDischarging ? qwRemain * 60 / qwRate : 0;
            st.iRate = ( int ) qwRate;
            if( m > 0 && m < 100 * 60 ) st.iMinutes = ( int ) m;
        }
        if( qwDesign ) st.iHealth = ( int )( qwFull * 100 / qwDesign );
    }
    gs_stState = st;
}

static void BatteryMessages( void )
{
    static int s_iLevel = 100;
    static BOOL s_bFirst = TRUE, s_bAC = TRUE;
    char vc[ 96 ];
    POWERSTATE* p = &gs_stState;
    if( p->bPresent == FALSE ) return;
    if( s_bFirst == FALSE && s_bAC != p->bAC )
    {
        SPrintf( vc, "배터리 %d%%", p->iPercent );
        Notify_Post( p->bAC ? "전원 연결" : "배터리로 동작", vc, NULL, WINDOW_INVALIDID );
    }
    s_bFirst = FALSE;
    s_bAC = p->bAC;
    if( p->bAC || p->bCharging ) { s_iLevel = 100; return; }
    int iLevel = p->iPercent <= 5 ? 5 : p->iPercent <= 10 ? 10 : p->iPercent <= 20 ? 20 : 100;
    if( iLevel < s_iLevel )
    {
        SPrintf( vc, "%d%% 남았습니다. %s", p->iPercent, iLevel == 5 ? "지금 저장하고 충전기를 연결하세요." : "충전기를 연결하세요." );
        Notify_Post( "배터리 부족", vc, NULL, WINDOW_INVALIDID );
    }
    s_iLevel = iLevel;
}

// =============================================================================
// Firmware
// =============================================================================
static void OnNotify( AMLNODE* pstDevice, DWORD dwValue )
{
    if( dwValue == 0x86 ) gs_iKeySteps++;           // brightness keys
    else if( dwValue == 0x87 ) gs_iKeySteps--;
    else gs_bRefresh = TRUE;
}

// _INI of the device and of everything above it, once
static void RunInit( AMLNODE* pstDevice )
{
    static AMLNODE* s_vpstDone[ 48 ];
    static int s_iDone = 0;
    AMLNODE* vpst[ 12 ];
    int n = 0;
    for( ; pstDevice && n < 12 ; pstDevice = AML_Parent( pstDevice ) ) vpst[ n++ ] = pstDevice;
    while( n-- )
    {
        BOOL bDone = FALSE;
        for( int i = 0 ; i < s_iDone ; i++ ) if( s_vpstDone[ i ] == vpst[ n ] ) bDone = TRUE;
        if( bDone || s_iDone == 48 ) continue;
        s_vpstDone[ s_iDone++ ] = vpst[ n ];
        AMLNODE* pstInit = AML_Find( vpst[ n ], "_INI" );
        if( pstInit && !AML_Evaluate( pstInit, 0, NULL, NULL ) )
        {
            char vc[ 100 ];
            AML_PathName( pstInit, vc, sizeof( vc ) );
            DebugLog_Write( "POWER", "%s: %s", vc, AML_LastError() );
        }
    }
}

// Ports of the embedded controller from its resources: data first, then command
static void FindECPorts( void )
{
    AMLVALUE v;
    WORD vw[ 2 ] = { 0, 0 };
    int n = 0;
    const BYTE* pbECDT = ( const BYTE* ) ACPI_GetTable( "ECDT", 0 );
    if( pbECDT && pbECDT[ 48 ] == 1 && pbECDT[ 36 ] == 1 )      // command register at 36, data register at 48
    {
        vw[ 1 ] = ( WORD ) *( const QWORD* )( pbECDT + 40 );
        vw[ 0 ] = ( WORD ) *( const QWORD* )( pbECDT + 52 );
        n = 2;
    }
    else if( AML_Evaluate( AML_Find( gs_pstEC, "_CRS" ), 0, NULL, &v ) && v.bType == AML_BUF )
    {
        for( DWORD i = 0 ; i < v.dwLen && n < 2 ; )
        {
            BYTE b = v.u.pb[ i ];
            DWORD dwLen = ( b & 0x80 ) ? ( i + 2 < v.dwLen ? v.u.pb[ i + 1 ] + v.u.pb[ i + 2 ] * 256 + 3 : 0 ) : ( b & 7 ) + 1;
            if( dwLen == 0 || i + dwLen > v.dwLen || b == 0x79 ) break;
            if( b == 0x47 ) vw[ n++ ] = v.u.pb[ i + 2 ] | v.u.pb[ i + 3 ] << 8;
            else if( b == 0x4B ) vw[ n++ ] = v.u.pb[ i + 1 ] | v.u.pb[ i + 2 ] << 8;
            i += dwLen;
        }
    }
    if( n == 2 && vw[ 0 ] && vw[ 1 ] ) AML_SetEC( vw[ 0 ], vw[ 1 ] );
    else { vw[ 0 ] = 0x62; vw[ 1 ] = 0x66; }
    DebugLog_Write( "POWER", "embedded controller: data=%X command=%X", ( DWORD ) vw[ 0 ], ( DWORD ) vw[ 1 ] );
}

// Without this mode the firmware itself talks to the embedded controller at the same time.
// All events stay disabled as interrupts: the task looks at the status registers.
static void EnterAcpiMode( const BYTE* fadt, BOOL bSwitch )
{
    WORD wGpe0 = ( WORD ) *( const DWORD* )( fadt + 80 ), wGpe1 = ( WORD ) *( const DWORD* )( fadt + 84 );
    DWORD dwSmi = *( const DWORD* )( fadt + 48 );
    gs_wPm1Event[ 0 ] = ( WORD ) *( const DWORD* )( fadt + 56 );
    gs_wPm1Event[ 1 ] = ( WORD ) *( const DWORD* )( fadt + 60 );
    gs_wPm1Control = ( WORD ) *( const DWORD* )( fadt + 64 );
    gs_bPm1EventLength = fadt[ 88 ];
    if( gs_wPm1Control == 0 || gs_wPm1Event[ 0 ] == 0 || gs_bPm1EventLength < 4 ) return;
    BOOL bWas = InPortWord( gs_wPm1Control ) & 1;
    if( bWas == FALSE && bSwitch == FALSE ) return;
    for( int iPass = 0 ; iPass < 2 ; iPass++ )
    {
        for( int i = 0 ; i < 2 ; i++ ) if( gs_wPm1Event[ i ] ) OutPortWord( gs_wPm1Event[ i ] + gs_bPm1EventLength / 2, 0 );
        for( int i = fadt[ 92 ] / 2 ; wGpe0 && i < fadt[ 92 ] ; i++ ) OutPortByte( wGpe0 + i, 0 );
        for( int i = fadt[ 93 ] / 2 ; wGpe1 && i < fadt[ 93 ] ; i++ ) OutPortByte( wGpe1 + i, 0 );
        if( iPass || ( InPortWord( gs_wPm1Control ) & 1 ) || dwSmi == 0 || fadt[ 52 ] == 0 ) continue;
        OutPortByte( ( WORD ) dwSmi, fadt[ 52 ] );
        for( int i = 0 ; i < 300 && ( InPortWord( gs_wPm1Control ) & 1 ) == 0 ; i++ ) Sleep( 10 );
    }
    gs_bAcpiMode = InPortWord( gs_wPm1Control ) & 1;
    if( gs_bAcpiMode ) OutPortWord( gs_wPm1Event[ 0 ], 0x100 );     // forget an old press of the power button
    DebugLog_Write( "POWER", "ACPI mode: before=%d now=%d", bWas, gs_bAcpiMode );
}

static void StartFirmware( void )
{
    const BYTE* fadt = ( const BYTE* ) ACPI_GetTable( "FACP", 0 );
    const void* pvDSDT = ACPI_GetTable( "DSDT", 0 );
    if( fadt == NULL || pvDSDT == NULL ) { DebugLog_Write( "POWER", "no ACPI tables" ); return; }
    QWORD qwStart = GetTickCount();
    AML_SetNotify( OnNotify );
    int iTables = 1;
    if( !AML_LoadTable( pvDSDT ) ) DebugLog_Write( "POWER", "DSDT: %s", AML_LastError() );
    for( int i = 0 ; ; i++ )
    {
        const void* pv = ACPI_GetTable( "SSDT", i );
        if( pv == NULL ) break;
        if( !AML_LoadTable( pv ) ) DebugLog_Write( "POWER", "SSDT %d: %s", i, AML_LastError() );
        iTables++;
    }
    int iDevices = 0;
    for( AMLNODE* d = AML_NextDevice( NULL ) ; d ; d = AML_NextDevice( d ) )
    {
        iDevices++;
        if( AML_HasID( d, "PNP0C09" ) && gs_pstEC == NULL ) gs_pstEC = d;
        else if( AML_HasID( d, "PNP0C0A" ) && gs_iBatteries < MAX_BATTERY ) gs_vpstBattery[ gs_iBatteries++ ] = d;
        else if( AML_HasID( d, "ACPI0003" ) && gs_pstAC == NULL ) gs_pstAC = d;
        else if( AML_HasID( d, "PNP0C0D" ) && gs_pstLid == NULL ) gs_pstLid = d;
    }
    DebugLog_Write( "POWER", "%d tables, %d devices, battery=%d ac=%d lid=%d ec=%d, %d ms", iTables, iDevices, gs_iBatteries,
                    gs_pstAC != NULL, gs_pstLid != NULL, gs_pstEC != NULL, ( int )( GetTickCount() - qwStart ) );
    // A desktop computer needs only the power button, and only if the firmware leaves it to the system
    EnterAcpiMode( fadt, gs_iBatteries || gs_pstLid );
    if( gs_iBatteries == 0 && gs_pstLid == NULL ) return;
    RunInit( AML_Find( NULL, "\\_SB_.PCI0" ) );
    if( gs_pstEC )
    {
        QWORD vqw[ 2 ] = { 3, 1 };
        FindECPorts();
        RunInit( gs_pstEC );
        AMLNODE* pstReg = AML_Find( gs_pstEC, "_REG" );     // "the embedded controller can be used now"
        if( pstReg && !AML_Evaluate( pstReg, 2, vqw, NULL ) ) DebugLog_Write( "POWER", "EC _REG: %s", AML_LastError() );
    }
    for( int i = 0 ; i < gs_iBatteries ; i++ ) RunInit( gs_vpstBattery[ i ] );
    if( gs_pstAC ) RunInit( gs_pstAC );
    if( gs_pstLid ) RunInit( gs_pstLid );
}

// Events of the embedded controller: it has a number, and the firmware a program with that number
static void PollEC( void )
{
    for( int i = 0 ; i < 8 ; i++ )
    {
        BYTE b = 0;
        char vc[ 5 ] = "_Q00";
        if( ( AML_ECStatus() & 0x20 ) == 0 || AML_ECTransfer( 0x84, -1, -1, &b ) == FALSE || b == 0 ) return;
        vc[ 2 ] = "0123456789ABCDEF"[ b >> 4 ];
        vc[ 3 ] = "0123456789ABCDEF"[ b & 15 ];
        AMLNODE* q = AML_Find( gs_pstEC, vc );
        BOOL bOK = q && AML_Evaluate( q, 0, NULL, NULL );
        static int s_iLogged = 0;
        if( s_iLogged < 40 ) { s_iLogged++; DebugLog_Write( "POWER", "event %s %s", vc, bOK ? "" : q ? AML_LastError() : "(unknown)" ); }
    }
}

static BOOL PowerButton( void )
{
    if( gs_bAcpiMode == FALSE ) return FALSE;
    BOOL bPressed = FALSE;
    for( int i = 0 ; i < 2 ; i++ )
    {
        if( gs_wPm1Event[ i ] == 0 ) continue;
        WORD w = InPortWord( gs_wPm1Event[ i ] );
        if( w == 0xFFFF || ( w & 0x100 ) == 0 ) continue;
        OutPortWord( gs_wPm1Event[ i ], 0x100 );
        bPressed = TRUE;
    }
    return bPressed;
}

// =============================================================================
// Sleep: a black screen, the backlight off
// =============================================================================
void Power_RequestSleep( void ) { gs_bSleepRequest = TRUE; }

QWORD Power_IdleMs( void ) { return GetTickCount() - gs_qwLastInput; }

BOOL Power_OnInput( BOOL bWakes )
{
    gs_qwLastInput = GetTickCount();
    if( gs_bAsleep == FALSE ) return FALSE;
    if( bWakes && gs_qwLastInput - gs_qwSleepTick > 800 ) gs_bWake = TRUE;     // not by the click that sent it to sleep
    return TRUE;
}

static QWORD gs_qwBlack = WINDOW_INVALIDID;

static void GoToSleep( void )
{
    RECT stScreen;
    GetScreenArea( &stScreen );
    UserSettings_Flush();
    DebugLog_Write( "POWER", "sleep" );
    DebugLog_Flush();
    gs_qwBlack = CreateWindow( 0, 0, GetRectangleWidth( &stScreen ), GetRectangleHeight( &stScreen ), WINDOW_FLAGS_OVERLAY, "Sleep" );
    if( gs_qwBlack != WINDOW_INVALIDID )
    {
        DrawRect( gs_qwBlack, 0, 0, GetRectangleWidth( &stScreen ) - 1, GetRectangleHeight( &stScreen ) - 1, RGB( 0, 0, 0 ), TRUE );
        ShowWindow( gs_qwBlack, TRUE );
    }
    SetCursorHiddenArea( &stScreen );
    gs_bWake = FALSE;
    gs_qwSleepTick = GetTickCount();
    gs_bAsleep = TRUE;
    SwitchBacklight( FALSE );
}

static void WakeUp( void )
{
    SetCursorHiddenArea( NULL );
    if( gs_qwBlack != WINDOW_INVALIDID ) DeleteWindow( gs_qwBlack );
    gs_qwBlack = WINDOW_INVALIDID;
    SwitchBacklight( TRUE );
    gs_bAsleep = FALSE;
    gs_bWake = FALSE;
    gs_qwLastInput = GetTickCount();
    gs_bRefresh = TRUE;
    DebugLog_Write( "POWER", "awake" );
}

void Power_Task( void )
{
    QWORD qwNextBattery = 0, qwNextLid = 0;
    QWORD qwLid = 1;
    while( IsBootDevicesReady() == FALSE ) Sleep( 200 );
    Sleep( 1000 );
    if( g_stUserSettings.iAcpi ) StartFirmware();
    FindIntelBacklight();
    if( gs_pbGpu == NULL && ( gs_iBatteries || gs_pstLid ) ) FindAcpiBacklight();
    DebugLog_Write( "POWER", "brightness: %s %d", Power_GetBrightnessDriver(), gs_iBrightness );
    gs_qwLastInput = GetTickCount();

    while( 1 )
    {
        QWORD qwNow = GetTickCount();
        if( gs_iBatteries && ( gs_bRefresh || qwNow >= qwNextBattery ) )
        {
            gs_bRefresh = FALSE;
            qwNextBattery = qwNow + ( gs_bAsleep ? 60000 : 10000 );
            ReadBattery();
            BatteryMessages();
        }
        if( gs_pstEC && gs_bAcpiMode ) PollEC();

        if( gs_iKeySteps )
        {
            int i = gs_iKeySteps;
            gs_iKeySteps = 0;
            if( Power_GetBrightness() >= 0 && gs_bAsleep == FALSE ) Power_SetBrightness( Power_GetBrightness() + i * 10 );
        }
        int iWanted = Power_GetBrightness();
        if( iWanted >= 5 && iWanted != gs_iBrightness && gs_bAsleep == FALSE )
        {
            gs_iBrightness = iWanted;
            ApplyBrightness( iWanted );
        }

        if( gs_pstLid && qwNow >= qwNextLid )
        {
            QWORD q = 1;
            qwNextLid = qwNow + 1000;
            if( AML_EvaluateInt( gs_pstLid, "_LID", &q ) == FALSE ) gs_pstLid = NULL;
            else if( ( q != 0 ) != ( qwLid != 0 ) )
            {
                qwLid = q;
                if( q == 0 && g_stUserSettings.iLidSleep ) gs_bSleepRequest = TRUE;
                else if( q && gs_bAsleep ) gs_bWake = TRUE;
            }
        }
        if( PowerButton() )
        {
            if( gs_bAsleep ) gs_bWake = TRUE;
            else if( g_stUserSettings.iPowerButton ) gs_bSleepRequest = TRUE;
            else { UserSettings_Flush(); ACPI_Shutdown(); }
        }
        if( g_stUserSettings.iSleepMinutes && gs_bAsleep == FALSE &&
            qwNow - gs_qwLastInput > ( QWORD ) g_stUserSettings.iSleepMinutes * 60000 ) gs_bSleepRequest = TRUE;

        if( gs_bSleepRequest )
        {
            gs_bSleepRequest = FALSE;
            if( gs_bAsleep == FALSE ) GoToSleep();
        }
        else if( gs_bAsleep && gs_bWake ) WakeUp();
        else if( gs_bAsleep && gs_qwBlack != WINDOW_INVALIDID ) RaiseOverlayWindow( gs_qwBlack );
        Sleep( 50 );
    }
}
