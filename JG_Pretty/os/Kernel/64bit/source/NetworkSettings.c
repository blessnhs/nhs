/**
 *  파일 : NetworkSettings.c
 *
 *  전체 기능 : 네트워크 설정 창 (eth0 카드): IPv4와 IPv6의 주소, 게이트웨이, DNS
 *    "자동으로 받기"(DHCP, IPv6는 SLAAC)와 "직접 넣기"를 고를 수 있고, 적용한 뒤 연결을 시험해 결과를 보여 준다
 *
 *  이 파일을 쓰는 곳 : SettingsApp.c
 */
#include "NetworkSettings.h"
#include "Window.h"
#include "Font.h"
#include "Keyboard.h"
#include "Task.h"
#include "DynamicMemory.h"
#include "Utility.h"
#include "NETPROTOCOL/if.h"
#include "NETPROTOCOL/ip.h"
#include "NETPROTOCOL/arp.h"
#include "NETPROTOCOL/ndp.h"
#include "NETPROTOCOL/icmp.h"
#include "NETPROTOCOL/dhcp.h"
#include "NETPROTOCOL/dns.h"
#include "NETPROTOCOL/socket.h"

#define NS_WIN_WIDTH         500
#define NS_WIN_HEIGHT        530

#define NS_COLOR_BG          RGB( 240, 240, 240 )
#define NS_COLOR_WHITE       RGB( 255, 255, 255 )
#define NS_COLOR_DISABLED_BG RGB( 240, 240, 240 )
#define NS_COLOR_BORDER      RGB( 173, 173, 173 )
#define NS_COLOR_GROUP_LINE  RGB( 212, 212, 212 )
#define NS_COLOR_ACCENT      RGB( 0, 120, 215 )
#define NS_COLOR_ACCENT_LT   RGB( 225, 240, 254 )
#define NS_COLOR_BTN_BG      RGB( 225, 225, 225 )
#define NS_COLOR_TEXT        RGB( 20, 20, 20 )
#define NS_COLOR_TEXT_DIM    RGB( 125, 125, 125 )
#define NS_COLOR_OK          RGB( 12, 130, 50 )
#define NS_COLOR_ERR         RGB( 190, 35, 35 )

/* 5 IPv4 4-octet fields: 0=IP, 1=Mask, 2=GW, 3=DNS1, 4=DNS2 */
#define NS_V4_FIELD_IP       0
#define NS_V4_FIELD_MASK     1
#define NS_V4_FIELD_GW       2
#define NS_V4_FIELD_DNS1     3
#define NS_V4_FIELD_DNS2     4
#define NS_V4_FIELD_COUNT    5

/* 3 IPv6 text fields: 0=IPv6, 1=PrefixLen, 2=GW6 */
#define NS_V6_FIELD_IP       0
#define NS_V6_FIELD_PREFIX   1
#define NS_V6_FIELD_GW       2
#define NS_V6_FIELD_COUNT    3

typedef struct
{
    QWORD   qwWindowID;
    int     activeTab;          /* 0 = TCP/IPv4, 1 = TCP/IPv6 */

    /* IPv4 state */
    BOOL    v4ManualIP;         /* FALSE = DHCP, TRUE = Static IP */
    BOOL    v4ManualDNS;        /* FALSE = Auto DNS, TRUE = Static DNS */
    BOOL    validateOnApply;    /* Validate settings upon apply/connect */
    char    v4Octets[ NS_V4_FIELD_COUNT ][ 4 ][ 4 ]; /* 5 fields x 4 octets x "255\0" */
    int     v4FocusField;       /* 0..4, or -1 */
    int     v4FocusOctet;       /* 0..3 */

    /* IPv6 state */
    BOOL    v6ManualIP;         /* FALSE = SLAAC, TRUE = Static IPv6 */
    char    v6Text[ NS_V6_FIELD_COUNT ][ 48 ];
    int     v6FocusField;       /* 0..2, or -1 */

    /* Live status lines */
    char    statusLine1[ 96 ];
    char    statusLine2[ 96 ];
    COLOR   statusColor;

    /* Interactive hit rectangles */
    RECT    tabRects[ 2 ];
    RECT    v4RadioAutoIP;
    RECT    v4RadioManualIP;
    RECT    v4RadioAutoDNS;
    RECT    v4RadioManualDNS;
    RECT    v4FieldRects[ NS_V4_FIELD_COUNT ];
    RECT    v4OctetRects[ NS_V4_FIELD_COUNT ][ 4 ];
    RECT    chkValidateRect;

    RECT    v6RadioAutoIP;
    RECT    v6RadioManualIP;
    RECT    v6FieldRects[ NS_V6_FIELD_COUNT ];

    RECT    btnTestRect;
    RECT    btnApplyRect;
    RECT    btnCancelRect;
} NS_STATE;

/**
 *  IPv4 주소를 글자 네 칸으로 나누기
 *
 *  입력   : ip (net_ipv4) - 주소 (첫 번째 숫자가 가장 아래 바이트)
 *  출력   : octets (char[ 4 ][ 4 ]) - 숫자 글자 네 개
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) SettingsAppTask() → Click() → (태스크) NetworkSettingsTask() → ns_load_from_netif() → ns_ipv4_to_octets()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → … → [gs_vstPrograms] SettingsAppTask() → Click() → (태스크) NetworkSettingsTask() → ns_load_from_netif() → ns_ipv4_to_octets()
 *  호출하는 곳 : ns_load_from_netif()
 *  호출하는 함수 : sprintf()
 */
static void ns_ipv4_to_octets( net_ipv4 ip, char octets[ 4 ][ 4 ] )
{
    // [비트] 아래 바이트부터 한 바이트씩 꺼낸다
    sprintf( octets[ 0 ], "%d", ( int ) ( ip & 0xff ) );
    sprintf( octets[ 1 ], "%d", ( int ) ( ( ip >> 8 ) & 0xff ) );
    sprintf( octets[ 2 ], "%d", ( int ) ( ( ip >> 16 ) & 0xff ) );
    sprintf( octets[ 3 ], "%d", ( int ) ( ( ip >> 24 ) & 0xff ) );
}

/**
 *  글자 네 칸을 IPv4 주소로 합치기
 *
 *  입력   : octets (char[ 4 ][ 4 ]) - 숫자 글자 네 개
 *           allowEmpty (BOOL) - TRUE면 모두 비어 있어도 된다 (주소 0)
 *  출력   : outIP (net_ipv4*) - 주소
 *  반환   : BOOL - 올바르면 TRUE, 빈칸이 있거나 0~255가 아니면 FALSE
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) SettingsAppTask() → Click() → (태스크) NetworkSettingsTask() → ns_apply_and_connect() → ns_octets_to_ipv4()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → … → [gs_vstPrograms] SettingsAppTask() → Click() → (태스크) NetworkSettingsTask() → ns_apply_and_connect() → ns_octets_to_ipv4()
 *  호출하는 곳 : ns_apply_and_connect()
 *  호출하는 함수 : atoi()
 */
static BOOL ns_octets_to_ipv4( char octets[ 4 ][ 4 ], net_ipv4* outIP, BOOL allowEmpty )
{
    int i;
    int allEmpty = 1;
    unsigned int parts[ 4 ];

    for( i = 0; i < 4; i++ )
    {
        if( octets[ i ][ 0 ] != '\0' )
            allEmpty = 0;
    }
    if( allEmpty )
    {
        if( allowEmpty )
        {
            *outIP = 0;
            return TRUE;
        }
        return FALSE;
    }

    for( i = 0; i < 4; i++ )
    {
        if( octets[ i ][ 0 ] == '\0' )
            return FALSE;
        int val = atoi( octets[ i ] );
        if( val < 0 || val > 255 )
            return FALSE;
        parts[ i ] = ( unsigned int ) val;
    }

    *outIP = NET_IPV4_TO_ADDR( parts[ 0 ], parts[ 1 ], parts[ 2 ], parts[ 3 ] );
    return TRUE;
}

/**
 *  지금 쓰고 있는 네트워크 설정을 창에 채우기. 카드가 없으면 보기 값을 넣는다
 *
 *  입력   : st (NS_STATE*) - 설정 창의 상태
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → Click() → (태스크) NetworkSettingsTask() → ns_load_from_netif()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → … → InitializeDesktopLauncher() → [gs_vstPrograms] SettingsAppTask() → Click() → (태스크) NetworkSettingsTask() → ns_load_from_netif()
 *  호출하는 곳 : ns_apply_and_connect(), NetworkSettingsTask()
 *  호출하는 함수 : netif_findbyname(), ns_ipv4_to_octets(), dns_addr_get(), dns_addr2_get(), sprintf(), net_proto_ipv6_format(), net_proto_ip_convert2()
 */
static void ns_load_from_netif( NS_STATE* st )
{
    netif_t* eth = netif_findbyname( "eth0" );
    if( !eth )
    {
        st->v4ManualIP = TRUE;
        st->v4ManualDNS = TRUE;
        ns_ipv4_to_octets( NET_IPV4_TO_ADDR( 192, 168, 0, 25 ), st->v4Octets[ NS_V4_FIELD_IP ] );
        ns_ipv4_to_octets( NET_IPV4_TO_ADDR( 255, 255, 255, 0 ), st->v4Octets[ NS_V4_FIELD_MASK ] );
        ns_ipv4_to_octets( NET_IPV4_TO_ADDR( 192, 168, 0, 1 ), st->v4Octets[ NS_V4_FIELD_GW ] );
        ns_ipv4_to_octets( dns_addr_get(), st->v4Octets[ NS_V4_FIELD_DNS1 ] );
        ns_ipv4_to_octets( dns_addr2_get(), st->v4Octets[ NS_V4_FIELD_DNS2 ] );
        sprintf( st->statusLine1, "No network adapter (eth0) detected." );
        sprintf( st->statusLine2, "Showing OS default TCP/IPv4 settings." );
        st->statusColor = NS_COLOR_ERR;
        return;
    }

    st->v4ManualIP = ( eth->cfg == IF_CFG_TYPE_STATIC ) ? TRUE : FALSE;
    st->v4ManualDNS = st->v4ManualIP;

    ns_ipv4_to_octets( eth->ip, st->v4Octets[ NS_V4_FIELD_IP ] );
    ns_ipv4_to_octets( eth->netmask, st->v4Octets[ NS_V4_FIELD_MASK ] );
    ns_ipv4_to_octets( eth->gw, st->v4Octets[ NS_V4_FIELD_GW ] );
    ns_ipv4_to_octets( dns_addr_get(), st->v4Octets[ NS_V4_FIELD_DNS1 ] );
    ns_ipv4_to_octets( dns_addr2_get(), st->v4Octets[ NS_V4_FIELD_DNS2 ] );

    st->v6ManualIP = ( eth->cfgv6 == IF_CFG_TYPE_STATIC ) ? TRUE : FALSE;
    net_proto_ipv6_format( eth->ipv6, st->v6Text[ NS_V6_FIELD_IP ], 48 );
    sprintf( st->v6Text[ NS_V6_FIELD_PREFIX ], "64" );
    net_proto_ipv6_format( eth->gwv6, st->v6Text[ NS_V6_FIELD_GW ], 48 );

    char ipStr[ 20 ], gwStr[ 20 ], dnsStr[ 20 ];
    net_proto_ip_convert2( eth->ip, ipStr );
    net_proto_ip_convert2( eth->gw, gwStr );
    net_proto_ip_convert2( dns_addr_get(), dnsStr );

    sprintf( st->statusLine1, "Active eth0: %s  GW: %s (%s)",
             ipStr, gwStr, eth->cfg == IF_CFG_TYPE_DHCP ? "DHCP" : "Static" );
    sprintf( st->statusLine2, "DNS: %s  |  IPv6: %s (%s)",
             dnsStr, st->v6Text[ NS_V6_FIELD_IP ],
             eth->cfgv6 == IF_CFG_TYPE_RADVERT ? "SLAAC" : "Static" );
    st->statusColor = NS_COLOR_OK;
}

/**
 *  글자를 정한 수까지만 쓰기
 *
 *  입력   : wid (QWORD) - 창 번호
 *           x (int) - 가로 위치
 *           y (int) - 세로 위치
 *           fg (COLOR) - 글자색
 *           bg (COLOR) - 바탕색
 *           s (const char*) - 글자
 *           maxChars (int) - 최대 글자 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) SettingsAppTask() → Click() → (태스크) NetworkSettingsTask() → ns_draw() → ns_draw_text_clip()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → … → [gs_vstPrograms] SettingsAppTask() → Click() → (태스크) NetworkSettingsTask() → ns_draw() → ns_draw_text_clip()
 *  호출하는 곳 : ns_draw_v6_field(), ns_draw()
 *  호출하는 함수 : strlen(), memcpy(), DrawText()
 */
static void ns_draw_text_clip( QWORD wid, int x, int y, COLOR fg, COLOR bg, const char* s, int maxChars )
{
    char buf[ 128 ];
    int len = ( int ) strlen( s );
    if( len > maxChars ) len = maxChars;
    if( len > 127 ) len = 127;
    if( len <= 0 ) return;
    memcpy( buf, s, len );
    buf[ len ] = '\0';
    DrawText( wid, x, y, fg, bg, buf, len );
}

/**
 *  하나만 고르는 동그란 버튼 그리기
 *
 *  입력   : wid (QWORD) - 창 번호
 *           x (int) - 가로 위치
 *           y (int) - 세로 위치
 *           selected (BOOL) - 골라져 있으면 TRUE
 *           enabled (BOOL) - TRUE면 쓸 수 있는 칸, FALSE면 흐리게 그린다
 *           label (const char*) - 칸의 이름
 *  출력   : hitRect (RECT*) - 누를 수 있는 자리
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) SettingsAppTask() → Click() → (태스크) NetworkSettingsTask() → ns_draw() → ns_draw_radio()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → … → [gs_vstPrograms] SettingsAppTask() → Click() → (태스크) NetworkSettingsTask() → ns_draw() → ns_draw_radio()
 *  호출하는 곳 : ns_draw()
 *  호출하는 함수 : DrawRect(), strlen(), DrawText(), SetRectangleData()
 */
static void ns_draw_radio( QWORD wid, int x, int y, BOOL selected, BOOL enabled, const char* label, RECT* hitRect )
{
    COLOR outer = enabled ? ( selected ? NS_COLOR_ACCENT : RGB( 110, 110, 110 ) ) : RGB( 175, 175, 175 );
    COLOR fill  = enabled ? NS_COLOR_WHITE : NS_COLOR_DISABLED_BG;
    COLOR textC = enabled ? NS_COLOR_TEXT : NS_COLOR_TEXT_DIM;

    /* Circle approximation (12x12) */
    DrawRect( wid, x + 1, y + 2, x + 11, y + 12, fill, TRUE );
    DrawRect( wid, x + 2, y + 1, x + 10, y + 13, fill, TRUE );
    DrawRect( wid, x + 2, y + 1, x + 10, y + 1, outer, TRUE );
    DrawRect( wid, x + 2, y + 13, x + 10, y + 13, outer, TRUE );
    DrawRect( wid, x + 1, y + 2, x + 1, y + 12, outer, TRUE );
    DrawRect( wid, x + 11, y + 2, x + 11, y + 12, outer, TRUE );

    if( selected )
    {
        COLOR dot = enabled ? NS_COLOR_ACCENT : RGB( 150, 150, 150 );
        DrawRect( wid, x + 4, y + 4, x + 8, y + 10, dot, TRUE );
        DrawRect( wid, x + 3, y + 5, x + 9, y + 9, dot, TRUE );
    }

    int len = ( int ) strlen( label );
    DrawText( wid, x + 18, y, textC, NS_COLOR_WHITE, label, len );
    SetRectangleData( x, y - 2, x + 20 + len * 8, y + 16, hitRect );
}

/**
 *  켜고 끄는 네모 버튼 그리기
 *
 *  입력   : wid (QWORD) - 창 번호
 *           x (int) - 가로 위치
 *           y (int) - 세로 위치
 *           checked (BOOL) - 켜져 있으면 TRUE
 *           label (const char*) - 칸의 이름
 *  출력   : hitRect (RECT*) - 누를 수 있는 자리
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) SettingsAppTask() → Click() → (태스크) NetworkSettingsTask() → ns_draw() → ns_draw_checkbox()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → … → [gs_vstPrograms] SettingsAppTask() → Click() → (태스크) NetworkSettingsTask() → ns_draw() → ns_draw_checkbox()
 *  호출하는 곳 : ns_draw()
 *  호출하는 함수 : DrawRect(), strlen(), DrawText(), SetRectangleData()
 */
static void ns_draw_checkbox( QWORD wid, int x, int y, BOOL checked, const char* label, RECT* hitRect )
{
    COLOR border = checked ? NS_COLOR_ACCENT : RGB( 110, 110, 110 );
    DrawRect( wid, x, y + 1, x + 12, y + 13, checked ? NS_COLOR_ACCENT : NS_COLOR_WHITE, TRUE );
    DrawRect( wid, x, y + 1, x + 12, y + 13, border, FALSE );
    if( checked )
    {
        /* Crisp checkmark */
        DrawRect( wid, x + 3, y + 7, x + 5, y + 10, NS_COLOR_WHITE, TRUE );
        DrawRect( wid, x + 5, y + 9, x + 6, y + 11, NS_COLOR_WHITE, TRUE );
        DrawRect( wid, x + 6, y + 6, x + 8, y + 9, NS_COLOR_WHITE, TRUE );
        DrawRect( wid, x + 8, y + 4, x + 10, y + 6, NS_COLOR_WHITE, TRUE );
    }
    int len = ( int ) strlen( label );
    DrawText( wid, x + 18, y, NS_COLOR_TEXT, NS_COLOR_WHITE, label, len );
    SetRectangleData( x, y - 2, x + 20 + len * 8, y + 16, hitRect );
}

/**
 *  IPv4 주소 칸 그리기: 점으로 나뉜 네 칸 [ 192 . 168 . 0 . 25 ]
 *
 *  입력   : st (NS_STATE*) - 설정 창의 상태
 *           fieldIdx (int) - 칸 번호 (IPv4: 0 IP, 1 마스크, 2 게이트웨이, 3 DNS1, 4 DNS2 / IPv6: 0 주소, 1 앞부분 길이, 2 게이트웨이)
 *           label (const char*) - 칸의 이름
 *           y (int) - 세로 위치
 *           enabled (BOOL) - TRUE면 쓸 수 있는 칸, FALSE면 흐리게 그린다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) SettingsAppTask() → Click() → (태스크) NetworkSettingsTask() → ns_draw() → ns_draw_ipv4_field()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → … → [gs_vstPrograms] SettingsAppTask() → Click() → (태스크) NetworkSettingsTask() → ns_draw() → ns_draw_ipv4_field()
 *  호출하는 곳 : ns_draw()
 *  호출하는 함수 : DrawText(), strlen(), SetRectangleData(), DrawRect()
 */
static void ns_draw_ipv4_field( NS_STATE* st, int fieldIdx, const char* label, int y, BOOL enabled )
{
    QWORD wid = st->qwWindowID;
    COLOR lblColor = enabled ? NS_COLOR_TEXT : NS_COLOR_TEXT_DIM;
    COLOR boxBg    = enabled ? NS_COLOR_WHITE : NS_COLOR_DISABLED_BG;
    COLOR border   = ( enabled && st->v4FocusField == fieldIdx ) ? NS_COLOR_ACCENT : NS_COLOR_BORDER;

    DrawText( wid, 34, y + 4, lblColor, NS_COLOR_WHITE, label, ( int ) strlen( label ) );

    int bx1 = 236;
    int bx2 = 456;
    int by1 = y;
    int by2 = y + 24;
    SetRectangleData( bx1, by1, bx2, by2, &st->v4FieldRects[ fieldIdx ] );

    DrawRect( wid, bx1, by1, bx2, by2, boxBg, TRUE );
    DrawRect( wid, bx1, by1, bx2, by2, border, FALSE );

    int o;
    int cellW = 52;
    for( o = 0; o < 4; o++ )
    {
        int ox1 = bx1 + 4 + o * ( cellW + 2 );
        int ox2 = ox1 + cellW - 4;
        SetRectangleData( ox1, by1 + 2, ox2, by2 - 2, &st->v4OctetRects[ fieldIdx ][ o ] );

        BOOL focused = ( enabled && st->v4FocusField == fieldIdx && st->v4FocusOctet == o );
        COLOR cellBg = focused ? NS_COLOR_ACCENT_LT : boxBg;
        if( focused )
            DrawRect( wid, ox1, by1 + 2, ox2, by2 - 2, cellBg, TRUE );

        const char* val = st->v4Octets[ fieldIdx ][ o ];
        int vlen = ( int ) strlen( val );
        int tx = ox1 + ( ( cellW - 6 ) - vlen * 8 ) / 2;
        if( tx < ox1 + 2 ) tx = ox1 + 2;
        if( vlen > 0 )
            DrawText( wid, tx, by1 + 4, lblColor, cellBg, val, vlen );

        /* Caret indicator */
        if( focused )
        {
            int cx = tx + vlen * 8 + 1;
            if( cx > ox2 - 2 ) cx = ox2 - 2;
            DrawRect( wid, cx, by1 + 4, cx + 1, by2 - 4, NS_COLOR_ACCENT, TRUE );
        }

        /* Dot separator between octets */
        if( o < 3 )
        {
            DrawText( wid, ox2 + 1, by1 + 4, lblColor, boxBg, ".", 1 );
        }
    }
}

/**
 *  IPv6 글자 칸 그리기
 *
 *  입력   : st (NS_STATE*) - 설정 창의 상태
 *           fieldIdx (int) - 칸 번호 (IPv4: 0 IP, 1 마스크, 2 게이트웨이, 3 DNS1, 4 DNS2 / IPv6: 0 주소, 1 앞부분 길이, 2 게이트웨이)
 *           label (const char*) - 칸의 이름
 *           y (int) - 세로 위치
 *           enabled (BOOL) - TRUE면 쓸 수 있는 칸, FALSE면 흐리게 그린다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) SettingsAppTask() → Click() → (태스크) NetworkSettingsTask() → ns_draw() → ns_draw_v6_field()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → … → [gs_vstPrograms] SettingsAppTask() → Click() → (태스크) NetworkSettingsTask() → ns_draw() → ns_draw_v6_field()
 *  호출하는 곳 : ns_draw()
 *  호출하는 함수 : DrawText(), strlen(), SetRectangleData(), DrawRect(), ns_draw_text_clip()
 */
static void ns_draw_v6_field( NS_STATE* st, int fieldIdx, const char* label, int y, BOOL enabled )
{
    QWORD wid = st->qwWindowID;
    COLOR lblColor = enabled ? NS_COLOR_TEXT : NS_COLOR_TEXT_DIM;
    COLOR boxBg    = enabled ? NS_COLOR_WHITE : NS_COLOR_DISABLED_BG;
    BOOL focused   = ( enabled && st->v6FocusField == fieldIdx );
    COLOR border   = focused ? NS_COLOR_ACCENT : NS_COLOR_BORDER;

    DrawText( wid, 34, y + 4, lblColor, NS_COLOR_WHITE, label, ( int ) strlen( label ) );

    int bx1 = 176;
    int bx2 = 456;
    int by1 = y;
    int by2 = y + 24;
    SetRectangleData( bx1, by1, bx2, by2, &st->v6FieldRects[ fieldIdx ] );

    DrawRect( wid, bx1, by1, bx2, by2, focused ? NS_COLOR_ACCENT_LT : boxBg, TRUE );
    DrawRect( wid, bx1, by1, bx2, by2, border, FALSE );

    const char* val = st->v6Text[ fieldIdx ];
    int vlen = ( int ) strlen( val );
    ns_draw_text_clip( wid, bx1 + 6, by1 + 4, lblColor, focused ? NS_COLOR_ACCENT_LT : boxBg, val, 33 );

    if( focused )
    {
        int cx = bx1 + 6 + ( vlen > 33 ? 33 : vlen ) * 8 + 1;
        if( cx < bx2 - 3 )
            DrawRect( wid, cx, by1 + 4, cx + 1, by2 - 4, NS_COLOR_ACCENT, TRUE );
    }
}

/**
 *  창 전체 그리기: 위쪽의 IPv4/IPv6 탭, 고르는 버튼, 주소 칸들, 결과 두 줄, 적용 버튼들
 *
 *  입력   : st (NS_STATE*) - 설정 창의 상태
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → Click() → (태스크) NetworkSettingsTask() → ns_draw()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → … → InitializeDesktopLauncher() → [gs_vstPrograms] SettingsAppTask() → Click() → (태스크) NetworkSettingsTask() → ns_draw()
 *  호출하는 곳 : ns_test_connection(), ns_apply_and_connect(), NetworkSettingsTask()
 *  호출하는 함수 : DrawRect(), SetRectangleData(), DrawText(), strlen(), ns_draw_radio(), ns_draw_ipv4_field(), ns_draw_checkbox(), ns_draw_v6_field(), netif_findbyname(), net_proto_ipv6_format() 외 4개
 */
static void ns_draw( NS_STATE* st )
{
    QWORD wid = st->qwWindowID;

    /* Outer Windows dialog background */
    DrawRect( wid, 1, WINDOW_TITLEBAR_HEIGHT, NS_WIN_WIDTH - 2, NS_WIN_HEIGHT - 2, NS_COLOR_BG, TRUE );

    /* Top Tabs (y = 30..54) */
    SetRectangleData( 14, 30, 174, 54, &st->tabRects[ 0 ] );
    SetRectangleData( 176, 30, 336, 54, &st->tabRects[ 1 ] );

    int t;
    static const char* kTabNames[ 2 ] = { "TCP/IPv4 General", "TCP/IPv6 Dual-Stack" };
    for( t = 0; t < 2; t++ )
    {
        BOOL act = ( st->activeTab == t );
        COLOR bg = act ? NS_COLOR_WHITE : RGB( 228, 228, 228 );
        int yTop = act ? 29 : 32;
        DrawRect( wid, st->tabRects[ t ].iX1, yTop, st->tabRects[ t ].iX2, 55, bg, TRUE );
        DrawRect( wid, st->tabRects[ t ].iX1, yTop, st->tabRects[ t ].iX2, 55, NS_COLOR_BORDER, FALSE );
        if( act )
            DrawRect( wid, st->tabRects[ t ].iX1 + 1, 54, st->tabRects[ t ].iX2 - 1, 55, NS_COLOR_WHITE, TRUE );
        DrawText( wid, st->tabRects[ t ].iX1 + 10, yTop + 6, NS_COLOR_TEXT, bg,
                  kTabNames[ t ], ( int ) strlen( kTabNames[ t ] ) );
    }

    /* Inner white tab sheet (x = 14..486, y = 55..412) */
    DrawRect( wid, 14, 55, NS_WIN_WIDTH - 14, 412, NS_COLOR_WHITE, TRUE );
    DrawRect( wid, 14, 55, NS_WIN_WIDTH - 14, 412, NS_COLOR_BORDER, FALSE );
    /* Seamlessly open active tab bottom edge */
    DrawRect( wid, st->tabRects[ st->activeTab ].iX1 + 1, 55,
              st->tabRects[ st->activeTab ].iX2 - 1, 55, NS_COLOR_WHITE, TRUE );

    if( st->activeTab == 0 )
    {
        /* Explanatory text (matching Windows IPv4 Properties) */
        DrawText( wid, 26, 66, NS_COLOR_TEXT, NS_COLOR_WHITE,
                  "You can get IP settings assigned automatically via DHCP,", 56 );
        DrawText( wid, 26, 84, NS_COLOR_TEXT, NS_COLOR_WHITE,
                  "or enter static IPv4 & DNS settings to connect directly.", 56 );

        /* Radio buttons for IP */
        ns_draw_radio( wid, 26, 112, !st->v4ManualIP, TRUE,
                       "Obtain an IP address automatically (DHCP)", &st->v4RadioAutoIP );
        ns_draw_radio( wid, 26, 134, st->v4ManualIP, TRUE,
                       "Use the following IP address:", &st->v4RadioManualIP );

        /* Static IP group box */
        DrawRect( wid, 26, 154, NS_WIN_WIDTH - 26, 250, NS_COLOR_GROUP_LINE, FALSE );
        ns_draw_ipv4_field( st, NS_V4_FIELD_IP,   "IP address:",      162, st->v4ManualIP );
        ns_draw_ipv4_field( st, NS_V4_FIELD_MASK, "Subnet mask:",     192, st->v4ManualIP );
        ns_draw_ipv4_field( st, NS_V4_FIELD_GW,   "Default gateway:", 222, st->v4ManualIP );

        /* Radio buttons for DNS */
        BOOL canAutoDNS = !st->v4ManualIP;
        ns_draw_radio( wid, 26, 264, !st->v4ManualDNS, canAutoDNS,
                       "Obtain DNS server address automatically", &st->v4RadioAutoDNS );
        ns_draw_radio( wid, 26, 286, st->v4ManualDNS, TRUE,
                       "Use the following DNS server addresses:", &st->v4RadioManualDNS );

        /* Static DNS group box */
        DrawRect( wid, 26, 306, NS_WIN_WIDTH - 26, 372, NS_COLOR_GROUP_LINE, FALSE );
        ns_draw_ipv4_field( st, NS_V4_FIELD_DNS1, "Preferred DNS server:", 314, st->v4ManualDNS );
        ns_draw_ipv4_field( st, NS_V4_FIELD_DNS2, "Alternate DNS server:", 344, st->v4ManualDNS );

        /* Validate settings checkbox */
        ns_draw_checkbox( wid, 26, 384, st->validateOnApply,
                          "Validate network connection upon apply", &st->chkValidateRect );
    }
    else
    {
        /* TCP/IPv6 Configuration Tab */
        DrawText( wid, 26, 66, NS_COLOR_TEXT, NS_COLOR_WHITE,
                  "Configure IPv6 automatically via SLAAC (Router Advert),", 55 );
        DrawText( wid, 26, 84, NS_COLOR_TEXT, NS_COLOR_WHITE,
                  "or specify a static IPv6 address and default gateway.", 53 );

        ns_draw_radio( wid, 26, 114, !st->v6ManualIP, TRUE,
                       "Obtain an IPv6 address automatically (SLAAC)", &st->v6RadioAutoIP );
        ns_draw_radio( wid, 26, 138, st->v6ManualIP, TRUE,
                       "Use the following IPv6 address:", &st->v6RadioManualIP );

        DrawRect( wid, 26, 160, NS_WIN_WIDTH - 26, 264, NS_COLOR_GROUP_LINE, FALSE );
        ns_draw_v6_field( st, NS_V6_FIELD_IP,     "IPv6 address:",    170, st->v6ManualIP );
        ns_draw_v6_field( st, NS_V6_FIELD_PREFIX, "Prefix length:",   202, st->v6ManualIP );
        ns_draw_v6_field( st, NS_V6_FIELD_GW,     "Default gateway:", 234, st->v6ManualIP );

        /* Link-Local & MAC read-only info box */
        DrawRect( wid, 26, 282, NS_WIN_WIDTH - 26, 366, NS_COLOR_GROUP_LINE, FALSE );
        DrawText( wid, 36, 290, NS_COLOR_TEXT_DIM, NS_COLOR_WHITE, "Adapter Link-Local & Dual-Stack Info:", 37 );
        netif_t* eth = netif_findbyname( "eth0" );
        if( eth && eth->dev )
        {
            char llStr[ 48 ], info1[ 80 ];
            net_proto_ipv6_format( eth->ipv6_ll, llStr, sizeof( llStr ) );
            sprintf( info1, "Link-Local: %s/64", llStr );
            ns_draw_text_clip( wid, 36, 314, NS_COLOR_TEXT, NS_COLOR_WHITE, info1, 52 );

            sprintf( info1, "Dual-Stack: AF_INET6 supports ::ffff:a.b.c.d" );
            ns_draw_text_clip( wid, 36, 338, NS_COLOR_TEXT_DIM, NS_COLOR_WHITE, info1, 52 );
        }

        ns_draw_checkbox( wid, 26, 384, st->validateOnApply,
                          "Validate network connection upon apply", &st->chkValidateRect );
    }

    /* Live Connection Status Box (x = 14..486, y = 420..474) */
    DrawRect( wid, 14, 420, NS_WIN_WIDTH - 14, 474, NS_COLOR_WHITE, TRUE );
    DrawRect( wid, 14, 420, NS_WIN_WIDTH - 14, 474, NS_COLOR_BORDER, FALSE );
    ns_draw_text_clip( wid, 22, 428, st->statusColor, NS_COLOR_WHITE, st->statusLine1, 56 );
    ns_draw_text_clip( wid, 22, 450, NS_COLOR_TEXT_DIM, NS_COLOR_WHITE, st->statusLine2, 56 );

    /* Bottom Action Buttons (y = 486..514) */
    SetRectangleData( 14, 486, 152, 514, &st->btnTestRect );
    SetRectangleData( 256, 486, 376, 514, &st->btnApplyRect );
    SetRectangleData( 386, 486, 486, 514, &st->btnCancelRect );

    DrawButton( wid, &st->btnTestRect, NS_COLOR_BTN_BG, "Test Conn", NS_COLOR_TEXT );
    DrawButton( wid, &st->btnApplyRect, NS_COLOR_ACCENT_LT, "OK / Connect", NS_COLOR_TEXT );
    DrawRect( wid, st->btnApplyRect.iX1, st->btnApplyRect.iY1,
              st->btnApplyRect.iX2, st->btnApplyRect.iY2, NS_COLOR_ACCENT, FALSE );
    DrawButton( wid, &st->btnCancelRect, NS_COLOR_BTN_BG, "Cancel", NS_COLOR_TEXT );

    UpdateScreenByID( wid );
}

/**
 *  연결 시험: 게이트웨이에 ping(IPv4, IPv6)을 보내고, DNS로 이름 하나를 찾아 본다
 *
 *  입력   : st (NS_STATE*) - 설정 창의 상태
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → Click() → (태스크) NetworkSettingsTask() → ns_test_connection()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → … → InitializeDesktopLauncher() → [gs_vstPrograms] SettingsAppTask() → Click() → (태스크) NetworkSettingsTask() → ns_test_connection()
 *  호출하는 곳 : ns_apply_and_connect(), NetworkSettingsTask()
 *  호출하는 함수 : netif_findbyname(), sprintf(), ns_draw(), net_proto_ip_convert2(), dns_addr_get(), GetTickCount(), net_proto_icmp_ping(), net_proto_ipv6_is_unspecified(), net_proto_icmp6_ping(), dns_send_request()
 */
static void ns_test_connection( NS_STATE* st )
{
    netif_t* eth = netif_findbyname( "eth0" );
    if( !eth )
    {
        sprintf( st->statusLine1, "FAIL: eth0 interface not found." );
        st->statusLine2[ 0 ] = '\0';
        st->statusColor = NS_COLOR_ERR;
        return;
    }

    sprintf( st->statusLine1, "Testing gateway & DNS connectivity..." );
    sprintf( st->statusLine2, "Please wait..." );
    st->statusColor = NS_COLOR_TEXT;
    ns_draw( st );

    char gw4Str[ 20 ], dnsStr[ 20 ];
    net_proto_ip_convert2( eth->gw, gw4Str );
    net_proto_ip_convert2( dns_addr_get(), dnsStr );

    unsigned long t0 = GetTickCount();
    unsigned gw4_ok = ( eth->gw != 0 ) ? net_proto_icmp_ping( eth, eth->gw ) : 0;
    int gw4_ms = ( int ) ( GetTickCount() - t0 );

    unsigned long t1 = GetTickCount();
    unsigned gw6_ok = ( !net_proto_ipv6_is_unspecified( eth->gwv6 ) )
                        ? net_proto_icmp6_ping( eth, eth->gwv6 ) : 0;
    int gw6_ms = ( int ) ( GetTickCount() - t1 );

    /* Also test primary DNS reachability or external DNS resolve */
    net_ipv4 resolved = 0;
    int dns_ok = dns_send_request( "example.com", &resolved, 4 );
    char resStr[ 20 ];
    if( dns_ok )
        net_proto_ip_convert2( resolved, resStr );

    if( gw4_ok || gw6_ok )
    {
        sprintf( st->statusLine1, "CONNECTED! GW4(%s):%s(%dms) GW6:%s(%dms)",
                 gw4Str, gw4_ok ? "OK" : "NO", gw4_ms,
                 gw6_ok ? "OK" : "NO", gw6_ms );
        if( dns_ok )
            sprintf( st->statusLine2, "Internet DNS(%s) OK -> example.com=%s", dnsStr, resStr );
        else
            sprintf( st->statusLine2, "LAN Gateway reachable | DNS(%s): timeout/offline", dnsStr );
        st->statusColor = NS_COLOR_OK;
    }
    else
    {
        sprintf( st->statusLine1, "UNREACHABLE: GW4(%s) & GW6 ping failed", gw4Str );
        sprintf( st->statusLine2, "Check IP/Mask/Gateway or switch to DHCP." );
        st->statusColor = NS_COLOR_ERR;
    }
}

/**
 *  넣은 설정을 카드에 적용하고, 켜져 있으면 연결도 시험하기
 *
 *  기능   : IPv4 자동: DHCP로 받는다. IPv4 직접: 칸을 검사한 뒤 주소, 마스크, 게이트웨이, DNS를 정하고 게이트웨이를 ARP로 찾는다
 *           IPv6 자동: 공유기에 물어(SLAAC) 최대 0.5초 기다린다. IPv6 직접: 주소와 게이트웨이를 정한다
 *  입력   : st (NS_STATE*) - 설정 창의 상태
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → Click() → (태스크) NetworkSettingsTask() → ns_apply_and_connect()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → … → InitializeDesktopLauncher() → [gs_vstPrograms] SettingsAppTask() → Click() → (태스크) NetworkSettingsTask() → ns_apply_and_connect()
 *  호출하는 곳 : ns_handle_key(), NetworkSettingsTask()
 *  호출하는 함수 : netif_findbyname(), sprintf(), ns_draw(), dhcp_config_if(), ns_octets_to_ipv4(), dns_addr(), dns_addr2(), ns_load_from_netif(), ns_test_connection(), netif_ip_addr() 외 14개
 */
static void ns_apply_and_connect( NS_STATE* st )
{
    netif_t* eth = netif_findbyname( "eth0" );
    if( !eth )
    {
        sprintf( st->statusLine1, "Error: Network interface eth0 not found." );
        st->statusColor = NS_COLOR_ERR;
        return;
    }

    if( st->activeTab == 0 )
    {
        /* Apply IPv4 Configuration */
        if( !st->v4ManualIP )
        {
            sprintf( st->statusLine1, "Requesting IPv4 lease via DHCP..." );
            sprintf( st->statusLine2, "Sending DISCOVER / REQUEST on eth0..." );
            st->statusColor = NS_COLOR_TEXT;
            ns_draw( st );

            int r = dhcp_config_if( eth );
            if( r != 0 )
            {
                sprintf( st->statusLine1, "DHCP failed (err=%d). Keeping previous IP.", r );
                st->statusColor = NS_COLOR_ERR;
                return;
            }

            /* Optional manual DNS override even with DHCP IP */
            if( st->v4ManualDNS )
            {
                net_ipv4 d1 = 0, d2 = 0;
                if( ns_octets_to_ipv4( st->v4Octets[ NS_V4_FIELD_DNS1 ], &d1, FALSE ) )
                    dns_addr( d1 );
                if( ns_octets_to_ipv4( st->v4Octets[ NS_V4_FIELD_DNS2 ], &d2, TRUE ) )
                    dns_addr2( d2 );
            }

            ns_load_from_netif( st );
            if( st->validateOnApply )
                ns_test_connection( st );
        }
        else
        {
            /* Static IPv4 Validation & Apply */
            net_ipv4 ip = 0, mask = 0, gw = 0, dns1 = 0, dns2 = 0;
            if( !ns_octets_to_ipv4( st->v4Octets[ NS_V4_FIELD_IP ], &ip, FALSE ) || ip == 0 )
            {
                sprintf( st->statusLine1, "Invalid IPv4 address (each octet 0..255)." );
                st->statusColor = NS_COLOR_ERR;
                return;
            }
            if( !ns_octets_to_ipv4( st->v4Octets[ NS_V4_FIELD_MASK ], &mask, FALSE ) || mask == 0 )
            {
                sprintf( st->statusLine1, "Invalid Subnet mask (ex: 255.255.255.0)." );
                st->statusColor = NS_COLOR_ERR;
                return;
            }
            if( !ns_octets_to_ipv4( st->v4Octets[ NS_V4_FIELD_GW ], &gw, TRUE ) )
            {
                sprintf( st->statusLine1, "Invalid Default gateway address." );
                st->statusColor = NS_COLOR_ERR;
                return;
            }
            if( !ns_octets_to_ipv4( st->v4Octets[ NS_V4_FIELD_DNS1 ], &dns1, TRUE ) )
            {
                sprintf( st->statusLine1, "Invalid Preferred DNS server address." );
                st->statusColor = NS_COLOR_ERR;
                return;
            }
            if( !ns_octets_to_ipv4( st->v4Octets[ NS_V4_FIELD_DNS2 ], &dns2, TRUE ) )
            {
                sprintf( st->statusLine1, "Invalid Alternate DNS server address." );
                st->statusColor = NS_COLOR_ERR;
                return;
            }

            netif_ip_addr( eth, ip, IF_CFG_TYPE_STATIC );
            netif_mask_addr( eth, mask );
            netif_gw_addr( eth, gw );
            if( dns1 != 0 ) dns_addr( dns1 );
            dns_addr2( dns2 );

            /* Prime ARP for gateway immediately */
            if( gw != 0 )
                arp_send_request( eth, gw );

            char ipStr[ 20 ], gwStr[ 20 ], dnsStr[ 20 ];
            net_proto_ip_convert2( ip, ipStr );
            net_proto_ip_convert2( gw, gwStr );
            net_proto_ip_convert2( dns_addr_get(), dnsStr );

            sprintf( st->statusLine1, "Applied Static IPv4: %s  GW: %s", ipStr, gwStr );
            sprintf( st->statusLine2, "Preferred DNS: %s  Alt DNS applied.", dnsStr );
            st->statusColor = NS_COLOR_OK;

            if( st->validateOnApply )
                ns_test_connection( st );
        }
    }
    else
    {
        /* Apply IPv6 Configuration */
        if( !st->v6ManualIP )
        {
            sprintf( st->statusLine1, "Sending IPv6 Router Solicitation (SLAAC)..." );
            st->statusLine2[ 0 ] = '\0';
            st->statusColor = NS_COLOR_TEXT;
            ns_draw( st );

            eth->cfgv6 = IF_CFG_TYPE_STATIC;
            ndp_send_rrequest( eth );
            int w;
            for( w = 0; w < 50 && eth->cfgv6 != IF_CFG_TYPE_RADVERT; w++ )
                Sleep( 10 );

            ns_load_from_netif( st );
            if( st->validateOnApply )
                ns_test_connection( st );
        }
        else
        {
            net_ipv6 ip6, gw6;
            memset( ip6, 0, sizeof( ip6 ) );
            memset( gw6, 0, sizeof( gw6 ) );

            if( !net_proto_ipv6_convert( ip6, st->v6Text[ NS_V6_FIELD_IP ] ) )
            {
                sprintf( st->statusLine1, "Invalid IPv6 address format (ex: fec0::10)." );
                st->statusColor = NS_COLOR_ERR;
                return;
            }
            if( st->v6Text[ NS_V6_FIELD_GW ][ 0 ] != '\0' )
            {
                if( !net_proto_ipv6_convert( gw6, st->v6Text[ NS_V6_FIELD_GW ] ) )
                {
                    sprintf( st->statusLine1, "Invalid IPv6 gateway format (ex: fec0::2)." );
                    st->statusColor = NS_COLOR_ERR;
                    return;
                }
            }

            netif_ipv6_addr( eth, ip6, IF_CFG_TYPE_STATIC );
            netif_gwv6_addr( eth, gw6 );
            if( !net_proto_ipv6_is_unspecified( gw6 ) )
                ndp_send_nbrequest( eth, gw6 );

            char v6s[ 48 ], gws[ 48 ];
            net_proto_ipv6_format( ip6, v6s, sizeof( v6s ) );
            net_proto_ipv6_format( gw6, gws, sizeof( gws ) );
            sprintf( st->statusLine1, "Applied Static IPv6: %s", v6s );
            sprintf( st->statusLine2, "IPv6 Default Gateway: %s", gws );
            st->statusColor = NS_COLOR_OK;

            if( st->validateOnApply )
                ns_test_connection( st );
        }
    }
}

/**
 *  다음(또는 앞) 숫자 칸으로 옮기기. 쓸 수 없는 칸은 건너뛴다
 *
 *  입력   : st (NS_STATE*) - 설정 창의 상태
 *           dir (int) - 1 = 다음, -1 = 앞
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) SettingsAppTask() → Click() → (태스크) NetworkSettingsTask() → ns_handle_key() → ns_advance_v4_focus()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → … → [gs_vstPrograms] SettingsAppTask() → Click() → (태스크) NetworkSettingsTask() → ns_handle_key() → ns_advance_v4_focus()
 *  호출하는 곳 : ns_handle_key()
 */
static void ns_advance_v4_focus( NS_STATE* st, int dir )
{
    if( st->v4FocusField < 0 )
    {
        st->v4FocusField = st->v4ManualIP ? NS_V4_FIELD_IP : NS_V4_FIELD_DNS1;
        st->v4FocusOctet = 0;
        return;
    }

    int idx = st->v4FocusField * 4 + st->v4FocusOctet + dir;
    int minIdx = st->v4ManualIP ? 0 : ( NS_V4_FIELD_DNS1 * 4 );
    int maxIdx = ( NS_V4_FIELD_COUNT * 4 ) - 1;
    if( idx < minIdx ) idx = maxIdx;
    if( idx > maxIdx ) idx = minIdx;

    st->v4FocusField = idx / 4;
    st->v4FocusOctet = idx % 4;
}

/**
 *  키 처리: 숫자 넣기, 지우기, Tab과 점(다음 칸), Enter(적용)
 *
 *  입력   : st (NS_STATE*) - 설정 창의 상태
 *           key (BYTE) - 누른 키
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → Click() → (태스크) NetworkSettingsTask() → ns_handle_key()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → … → InitializeDesktopLauncher() → [gs_vstPrograms] SettingsAppTask() → Click() → (태스크) NetworkSettingsTask() → ns_handle_key()
 *  호출하는 곳 : NetworkSettingsTask()
 *  호출하는 함수 : ns_apply_and_connect(), strlen(), atoi(), sprintf(), ns_advance_v4_focus()
 */
static void ns_handle_key( NS_STATE* st, BYTE key )
{
    if( st->activeTab == 0 )
    {
        if( key == KEY_ENTER )
        {
            ns_apply_and_connect( st );
            return;
        }
        if( st->v4FocusField < 0 )
            return;

        /* Ensure focused field is editable */
        if( st->v4FocusField <= NS_V4_FIELD_GW && !st->v4ManualIP )
            return;
        if( st->v4FocusField >= NS_V4_FIELD_DNS1 && !st->v4ManualDNS )
            return;

        char* cell = st->v4Octets[ st->v4FocusField ][ st->v4FocusOctet ];
        int len = ( int ) strlen( cell );

        if( key >= '0' && key <= '9' )
        {
            if( len < 3 )
            {
                cell[ len ] = ( char ) key;
                cell[ len + 1 ] = '\0';
                /* Clamp to 255 & auto-advance after 3 digits */
                if( atoi( cell ) > 255 )
                {
                    sprintf( cell, "255" );
                }
                if( strlen( cell ) >= 3 )
                    ns_advance_v4_focus( st, +1 );
            }
        }
        else if( key == '.' || key == KEY_TAB || key == KEY_RIGHT )
        {
            ns_advance_v4_focus( st, +1 );
        }
        else if( key == KEY_LEFT )
        {
            ns_advance_v4_focus( st, -1 );
        }
        else if( key == KEY_UP )
        {
            if( st->v4FocusField > 0 )
            {
                int prevF = st->v4FocusField - 1;
                if( prevF >= NS_V4_FIELD_DNS1 || st->v4ManualIP )
                    st->v4FocusField = prevF;
            }
        }
        else if( key == KEY_DOWN )
        {
            if( st->v4FocusField + 1 < NS_V4_FIELD_COUNT )
            {
                int nextF = st->v4FocusField + 1;
                if( nextF <= NS_V4_FIELD_GW || st->v4ManualDNS )
                    st->v4FocusField = nextF;
            }
        }
        else if( key == KEY_BACKSPACE )
        {
            if( len > 0 )
            {
                cell[ len - 1 ] = '\0';
            }
            else
            {
                ns_advance_v4_focus( st, -1 );
            }
        }
        else if( key == KEY_DEL )
        {
            cell[ 0 ] = '\0';
        }
    }
    else
    {
        if( key == KEY_ENTER )
        {
            ns_apply_and_connect( st );
            return;
        }
        if( !st->v6ManualIP || st->v6FocusField < 0 )
            return;

        char* buf = st->v6Text[ st->v6FocusField ];
        int len = ( int ) strlen( buf );
        int maxLen = ( st->v6FocusField == NS_V6_FIELD_PREFIX ) ? 3 : 44;

        if( key == KEY_TAB || key == KEY_DOWN )
        {
            st->v6FocusField = ( st->v6FocusField + 1 ) % NS_V6_FIELD_COUNT;
        }
        else if( key == KEY_UP )
        {
            st->v6FocusField = ( st->v6FocusField + NS_V6_FIELD_COUNT - 1 ) % NS_V6_FIELD_COUNT;
        }
        else if( key == KEY_BACKSPACE )
        {
            if( len > 0 )
                buf[ len - 1 ] = '\0';
        }
        else if( key == KEY_DEL )
        {
            buf[ 0 ] = '\0';
        }
        else if( ( key >= '0' && key <= '9' ) ||
                 ( st->v6FocusField != NS_V6_FIELD_PREFIX &&
                   ( ( key >= 'a' && key <= 'f' ) || ( key >= 'A' && key <= 'F' ) ||
                     key == ':' || key == '.' ) ) )
        {
            if( len < maxLen )
            {
                buf[ len ] = ( char ) key;
                buf[ len + 1 ] = '\0';
            }
        }
    }
}

/**
 *  네트워크 설정 창 태스크: 창을 만들고, 닫을 때까지 마우스와 키를 처리한다
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → Click() → (태스크) NetworkSettingsTask()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] SettingsAppTask() → Click() → (태스크) NetworkSettingsTask()
 *  호출하는 곳 : Click()(주소를 넘김)
 *  호출하는 함수 : IsGraphicMode(), printf(), AllocateMemory(), memset(), CreateWindow(), FreeMemory(), ns_load_from_netif(), ns_draw(), ShowWindow(), ReceiveEventFromWindowQueue() 외 6개
 */
void NetworkSettingsTask( void )
{
    if( IsGraphicMode() == FALSE )
    {
        printf( "Network Settings requires GUI mode.\n" );
        return;
    }

    NS_STATE* st = ( NS_STATE* ) AllocateMemory( sizeof( NS_STATE ) );
    if( !st )
        return;
    memset( st, 0, sizeof( NS_STATE ) );
    st->activeTab = 0;
    st->validateOnApply = TRUE;
    st->v4FocusField = -1;
    st->v6FocusField = -1;

    st->qwWindowID = CreateWindow( 260, 100, NS_WIN_WIDTH, NS_WIN_HEIGHT,
                                   WINDOW_FLAGS_DEFAULT,
                                   "Internet Protocol (TCP/IPv4 / IPv6) Properties" );
    if( st->qwWindowID == WINDOW_INVALIDID )
    {
        FreeMemory( st );
        return;
    }

    ns_load_from_netif( st );
    ns_draw( st );
    ShowWindow( st->qwWindowID, TRUE );

    EVENT stEvent;
    while( 1 )
    {
        if( ReceiveEventFromWindowQueue( st->qwWindowID, &stEvent ) == FALSE )
        {
            Sleep( 1 );
            continue;
        }

        switch( stEvent.qwType )
        {
        case EVENT_WINDOW_CLOSE:
            DeleteWindow( st->qwWindowID );
            FreeMemory( st );
            return;

        case EVENT_MOUSE_LBUTTONDOWN:
        {
            int mx = stEvent.stMouseEvent.stPoint.iX;
            int my = stEvent.stMouseEvent.stPoint.iY;
            BOOL handled = FALSE;

            /* 1. Tabs */
            if( IsInRectangle( &st->tabRects[ 0 ], mx, my ) )
            {
                st->activeTab = 0;
                handled = TRUE;
            }
            else if( IsInRectangle( &st->tabRects[ 1 ], mx, my ) )
            {
                st->activeTab = 1;
                handled = TRUE;
            }
            /* 2. Bottom Buttons */
            else if( IsInRectangle( &st->btnTestRect, mx, my ) )
            {
                ns_test_connection( st );
                handled = TRUE;
            }
            else if( IsInRectangle( &st->btnApplyRect, mx, my ) )
            {
                ns_apply_and_connect( st );
                handled = TRUE;
            }
            else if( IsInRectangle( &st->btnCancelRect, mx, my ) )
            {
                DeleteWindow( st->qwWindowID );
                FreeMemory( st );
                return;
            }
            /* 3. Validate Checkbox */
            else if( IsInRectangle( &st->chkValidateRect, mx, my ) )
            {
                st->validateOnApply = !st->validateOnApply;
                handled = TRUE;
            }

            /* 4. Tab-specific controls */
            if( !handled && st->activeTab == 0 )
            {
                if( IsInRectangle( &st->v4RadioAutoIP, mx, my ) )
                {
                    st->v4ManualIP = FALSE;
                    st->v4FocusField = -1;
                    handled = TRUE;
                }
                else if( IsInRectangle( &st->v4RadioManualIP, mx, my ) )
                {
                    st->v4ManualIP = TRUE;
                    st->v4ManualDNS = TRUE; /* Standard Windows behavior */
                    st->v4FocusField = NS_V4_FIELD_IP;
                    st->v4FocusOctet = 0;
                    handled = TRUE;
                }
                else if( IsInRectangle( &st->v4RadioAutoDNS, mx, my ) && !st->v4ManualIP )
                {
                    st->v4ManualDNS = FALSE;
                    if( st->v4FocusField >= NS_V4_FIELD_DNS1 )
                        st->v4FocusField = -1;
                    handled = TRUE;
                }
                else if( IsInRectangle( &st->v4RadioManualDNS, mx, my ) )
                {
                    st->v4ManualDNS = TRUE;
                    st->v4FocusField = NS_V4_FIELD_DNS1;
                    st->v4FocusOctet = 0;
                    handled = TRUE;
                }
                else
                {
                    int f, o;
                    for( f = 0; f < NS_V4_FIELD_COUNT && !handled; f++ )
                    {
                        if( IsInRectangle( &st->v4FieldRects[ f ], mx, my ) )
                        {
                            /* Clicking directly inside an IP/DNS box auto-enables manual input */
                            if( f <= NS_V4_FIELD_GW )
                            {
                                st->v4ManualIP = TRUE;
                                st->v4ManualDNS = TRUE;
                            }
                            else
                            {
                                st->v4ManualDNS = TRUE;
                            }
                            st->v4FocusField = f;
                            st->v4FocusOctet = 0;
                            for( o = 0; o < 4; o++ )
                            {
                                if( IsInRectangle( &st->v4OctetRects[ f ][ o ], mx, my ) )
                                {
                                    st->v4FocusOctet = o;
                                    break;
                                }
                            }
                            handled = TRUE;
                        }
                    }
                }
            }
            else if( !handled && st->activeTab == 1 )
            {
                if( IsInRectangle( &st->v6RadioAutoIP, mx, my ) )
                {
                    st->v6ManualIP = FALSE;
                    st->v6FocusField = -1;
                    handled = TRUE;
                }
                else if( IsInRectangle( &st->v6RadioManualIP, mx, my ) )
                {
                    st->v6ManualIP = TRUE;
                    st->v6FocusField = NS_V6_FIELD_IP;
                    handled = TRUE;
                }
                else
                {
                    int f;
                    for( f = 0; f < NS_V6_FIELD_COUNT; f++ )
                    {
                        if( IsInRectangle( &st->v6FieldRects[ f ], mx, my ) )
                        {
                            st->v6ManualIP = TRUE;
                            st->v6FocusField = f;
                            handled = TRUE;
                            break;
                        }
                    }
                }
            }

            if( handled )
                ns_draw( st );
            break;
        }

        case EVENT_KEY_DOWN:
        {
            BYTE key = stEvent.stKeyEvent.bASCIICode;
            if( key == KEY_ESC )
            {
                DeleteWindow( st->qwWindowID );
                FreeMemory( st );
                return;
            }
            ns_handle_key( st, key );
            ns_draw( st );
            break;
        }

        default:
            break;
        }
    }
}
