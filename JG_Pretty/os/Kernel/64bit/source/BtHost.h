/**
 *  파일 : BtHost.h
 *
 *  전체 기능 : 블루투스 본체의 상태 구조체와 함수 선언
 */
// BtHost.h - Bluetooth for keyboards and mice: HCI, L2CAP, SDP and HID for "classic" devices, ATT/GATT, SMP and
// HID over GATT for Low Energy ones. Works on packets only; Bluetooth.c brings them to the adapter.
#ifndef __BTHOST_H__
#define __BTHOST_H__

#include "Types.h"

#define BT_DEVICES      8
#define BT_FOUND        16
#define BT_INPUTS       12

typedef struct                              // a paired device. The file of Bluetooth.c holds this structure.
{
    BYTE bUsed, bLE, bAddrType, bKind;      // kind: 1 keyboard, 2 mouse, 3 both, 0 other
    BYTE vbAddr[ 6 ], vbLocal[ 6 ];         // vbLocal: the adapter it was paired with
    char vcName[ 48 ];
    BYTE vbKey[ 16 ];                       // link key or long term key
    BYTE vbRand[ 8 ];
    WORD wEdiv;
    BYTE bHasIrk, vbIrk[ 16 ];
    BYTE bReady;                            // the fields below are known
    BYTE bInputs;
    struct { WORD wHandle, wNotify; BYTE bID, bService; } vstInput[ BT_INPUTS ];
    WORD wLamps, wBattery, wBatteryNotify;
    BYTE bLampsID, bLampsService;
    WORD vwMapLength[ 2 ];
    BYTE vbMap[ 1024 ];
} BTDEVICE;

typedef struct
{
    BYTE vbAddr[ 6 ], bLE, bAddrType, bKind, bPageMode, bNamed, bAsked;
    WORD wClock;
    signed char cRssi;
    char vcName[ 48 ];
} BTFOUND;

enum { BT_STARTING, BT_READY, BT_FAILED };
enum { BT_PAIR_NONE, BT_PAIR_CONNECT, BT_PAIR_SECURE, BT_PAIR_TYPE, BT_PAIR_READ, BT_PAIR_DONE, BT_PAIR_FAILED };
enum { BT_NOTE_CONNECTED, BT_NOTE_LOST, BT_NOTE_BATTERY, BT_NOTE_FORGOTTEN };

typedef struct
{
    int iState;
    BOOL bLE, bScanning;
    BYTE vbLocal[ 6 ];
    BTFOUND vstFound[ BT_FOUND ];
    int iFound;
    int iPairState;
    char vcPairName[ 48 ], vcPasskey[ 8 ], vcError[ 100 ];
    BTDEVICE vstDevice[ BT_DEVICES ];
    BYTE vbConnected[ BT_DEVICES ];
    signed char vcBattery[ BT_DEVICES ];    // percent, -1 = unknown
} BTSTATUS;

typedef struct
{
    void ( *Command )( const BYTE* p, int n );
    void ( *Data )( const BYTE* p, int n );
    void ( *Random )( BYTE* p, int n );
    void ( *Keyboard )( const BYTE* pbReport );             // 8 bytes, as from a USB keyboard
    void ( *Mouse )( int x, int y, BYTE bButtons, int wheel );
    void ( *Media )( WORD wUsage );
    void ( *Save )( void );                                 // vstDevice changed
    void ( *Note )( int iWhat, const BTDEVICE* d );
    void ( *Log )( const char* pcText );
} BTOPS;

extern BTSTATUS g_stBt;                     // read it with the lock of Bluetooth.c

void BtHost_Start( const BTOPS* pstOps, QWORD qwNow );      // the paired devices in g_stBt stay
void BtHost_Stop( void );                                   // the adapter is gone
void BtHost_Event( const BYTE* p, int n );                  // without the packet type
void BtHost_Data( const BYTE* p, int n );
void BtHost_Tick( QWORD qwNow );                            // milliseconds, often
void BtHost_Scan( BOOL bOn );
void BtHost_Pair( int iFound );
void BtHost_CancelPair( void );
void BtHost_Connect( int iDevice );
void BtHost_Remove( int iDevice );
void BtHost_SetLamps( BYTE bLamps );

#endif /* __BTHOST_H__ */
