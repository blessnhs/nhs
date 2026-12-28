/**
 *  파일 : BtRealtek.h
 *
 *  전체 기능 : Realtek 블루투스 칩의 펌웨어 파일 이름과, 파일에서 칩에 맞는 부분을 꺼내는 함수
 *
 *  이 파일을 쓰는 곳 : Bluetooth.c
 */
// BtRealtek.h - Bluetooth chips of Realtek start with a small program in ROM and need the rest from a file.
// This finds the right file and the part of it that belongs to the chip. Used by Bluetooth.c. No other part of the
// system is needed, so it can be tested on any computer.
#ifndef __BTREALTEK_H__
#define __BTREALTEK_H__

/**
 *  칩에 맞는 펌웨어 파일 이름의 앞부분
 *
 *  기능   : The first part of the file name, NULL = no file needed (it is loaded already) or an unknown chip
 *  입력   : lmp (WORD) - 칩의 LMP 버전
 *           hci (WORD) - 칩의 HCI 버전
 *           version (BYTE) - 블루투스 버전
 *  반환   : const char* - 이름. 필요 없거나 모르는 칩이면 NULL
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → StartAdapter() → StartRealtek() → BtRtl_Name()
 *  호출하는 곳 : StartRealtek()
 */
static const char* BtRtl_Name( WORD lmp, WORD hci, BYTE version )
{
    static const struct { WORD lmp, hci; BYTE version; const char* name; } chip[] = {
        { 0x8723, 0x0B, 6, "rtl8723b" }, { 0x8723, 0x0D, 8, "rtl8723d" }, { 0x8821, 0x0A, 6, "rtl8821a" }, { 0x8821, 0x0C, 8, "rtl8821c" },
        { 0x8761, 0x0A, 6, "rtl8761a" }, { 0x8761, 0x0B, 10, "rtl8761bu" }, { 0x8822, 0x0B, 7, "rtl8822b" }, { 0x8822, 0x0C, 10, "rtl8822cu" },
        { 0x8852, 0x0A, 11, "rtl8852au" }, { 0x8852, 0x0B, 11, "rtl8852bu" }, { 0x8852, 0x0C, 12, "rtl8852cu" }, { 0x8851, 0x0B, 12, "rtl8851bu" } };
    for( DWORD i = 0 ; i < sizeof( chip ) / sizeof( chip[ 0 ] ) ; i++ )
        if( chip[ i ].lmp == lmp && chip[ i ].hci == hci && chip[ i ].version == version ) return chip[ i ].name;
    return NULL;
}

/**
 *  16비트 값 읽기 (낮은 바이트가 먼저)
 *
 *  입력   : p (const BYTE*) - 읽을 위치
 *  반환   : DWORD - 값
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) Bluetooth_Task() → StartAdapter() → StartRealtek() → BtRtl_Program() → BtRtl_16()
 *  호출하는 곳 : BtRtl_32(), BtRtl_Program()
 */
// [비트] 둘째 바이트를 8비트 위로 올려 합친다
static DWORD BtRtl_16( const BYTE* p ) { return p[ 0 ] | p[ 1 ] << 8; }
/**
 *  32비트 값 읽기 (낮은 바이트가 먼저)
 *
 *  입력   : p (const BYTE*) - 읽을 위치
 *  반환   : DWORD - 값
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) Bluetooth_Task() → StartAdapter() → StartRealtek() → BtRtl_Program() → BtRtl_32()
 *  호출하는 곳 : BtRtl_Program()
 *  호출하는 함수 : BtRtl_16()
 */
// [비트] 16비트 두 개를 합친다
static DWORD BtRtl_32( const BYTE* p ) { return BtRtl_16( p ) | BtRtl_16( p + 2 ) << 16; }

/**
 *  파일에서 칩 버전에 맞는 프로그램 꺼내기 (옛 형식과 새 형식)
 *
 *  기능   : Takes the program for the chip version rom out of the file. Returns its size, 0 = not in this file.
 *           out must hold n bytes.
 *  입력   : f (const BYTE*) - 파일 내용
 *           n (int) - 파일의 바이트 수
 *           rom (BYTE) - 칩의 ROM 버전
 *  출력   : out (BYTE*) - 프로그램 (n바이트 이상)
 *  반환   : int - 프로그램의 바이트 수, 없으면 0
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → StartAdapter() → StartRealtek() → BtRtl_Program()
 *  호출하는 곳 : StartRealtek()
 *  호출하는 함수 : BtRtl_16(), BtRtl_32(), memcpy()
 */
static int BtRtl_Program( const BYTE* f, int n, BYTE rom, BYTE* out )
{
    static const char v1[] = "Realtech", v2[] = "RTBTCore";
    BOOL is1 = n > 20, is2 = n > 20;
    for( int i = 0 ; i < 8 && n > 20 ; i++ ) { if( f[ i ] != ( BYTE ) v1[ i ] ) is1 = FALSE; if( f[ i ] != ( BYTE ) v2[ i ] ) is2 = FALSE; }
    if( is1 )
    {
        int count = BtRtl_16( f + 12 );
        if( 14 + count * 8 > n ) return 0;
        for( int i = 0 ; i < count ; i++ )
        {
            DWORD len = BtRtl_16( f + 14 + count * 2 + i * 2 ), at = BtRtl_32( f + 14 + count * 4 + i * 4 );
            if( BtRtl_16( f + 14 + i * 2 ) != ( DWORD ) rom + 1 ) continue;
            if( len < 4 || at > ( DWORD ) n || len > ( DWORD ) n - at ) return 0;
            memcpy( out, f + at, len );
            memcpy( out + len - 4, f + 8, 4 );              // the end is the version of the file
            return ( int ) len;
        }
        return 0;
    }
    if( is2 )
    {
        // Sections with parts. Those for our version, in the order of their priority.
        int sections = ( int ) BtRtl_32( f + 16 ), size = 0;
        for( int prio = 0 ; prio < 256 ; prio++ )
        {
            DWORD at = 20;
            for( int s = 0 ; s < sections && s < 64 && at + 8 <= ( DWORD ) n ; s++ )
            {
                DWORD op = BtRtl_32( f + at ), len = BtRtl_32( f + at + 4 ), p = at + 8;
                if( len > ( DWORD ) n - p ) return 0;
                at = p + len;
                if( ( op != 1 && op != 2 ) || len < 4 ) continue;       // 3: only for chips that check signatures
                int parts = ( int ) BtRtl_16( f + p );
                p += 4;
                for( int k = 0 ; k < parts && p + 8 <= at ; k++ )
                {
                    DWORD bytes = BtRtl_32( f + p + 4 );
                    if( bytes > at - p - 8 ) return 0;
                    if( f[ p ] == ( BYTE )( rom + 1 ) && f[ p + 1 ] == prio )
                    {
                        if( bytes > ( DWORD )( n - size ) ) return 0;
                        memcpy( out + size, f + p + 8, bytes );
                        size += ( int ) bytes;
                    }
                    p += 8 + bytes;
                }
            }
        }
        return size;
    }
    return 0;
}

#endif /* __BTREALTEK_H__ */
