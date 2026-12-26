#ifndef __BLUETOOTH_H__
#define __BLUETOOTH_H__

#include "Types.h"
#include "BtHost.h"

// Bluetooth adapters on USB, for keyboards and mice

enum { BLUETOOTH_NONE, BLUETOOTH_OFF, BLUETOOTH_START, BLUETOOTH_ON, BLUETOOTH_ERROR };

typedef struct
{
    int iAdapter;                   // BLUETOOTH_...
    char vcAdapter[ 100 ];          // name and version, or what is wrong
    BTSTATUS stBt;
} BLUETOOTHSTATUS;

enum { BLUETOOTH_SCAN, BLUETOOTH_PAIR, BLUETOOTH_CANCEL, BLUETOOTH_CONNECT, BLUETOOTH_REMOVE };

void Bluetooth_Task( void );
void Bluetooth_Request( int iWhat, int iValue );            // of the user. Scan: 1 = start, 0 = stop
DWORD Bluetooth_GetStatus( BLUETOOTHSTATUS* pst );          // a number that is another one after each change. pst may be NULL

struct usb_interface;
void Bluetooth_Attach( struct usb_interface* pstInterface );    // from the USB driver: an adapter was found

#endif /* __BLUETOOTH_H__ */
