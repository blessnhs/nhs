// BtRealtek.h - Bluetooth chips of Realtek start with a small program in ROM and need the rest from a file.
// This finds the right file and the part of it that belongs to the chip. Used by Bluetooth.c. No other part of the
// system is needed, so it can be tested on any computer.
#ifndef __BTREALTEK_H__
#define __BTREALTEK_H__

// The first part of the file name, NULL = no file needed (it is loaded already) or an unknown chip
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

static DWORD BtRtl_16( const BYTE* p ) { return p[ 0 ] | p[ 1 ] << 8; }
static DWORD BtRtl_32( const BYTE* p ) { return BtRtl_16( p ) | BtRtl_16( p + 2 ) << 16; }

// Takes the program for the chip version rom out of the file. Returns its size, 0 = not in this file.
// out must hold n bytes.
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
            MemCpy( out, f + at, len );
            MemCpy( out + len - 4, f + 8, 4 );              // the end is the version of the file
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
                        MemCpy( out + size, f + p + 8, bytes );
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
