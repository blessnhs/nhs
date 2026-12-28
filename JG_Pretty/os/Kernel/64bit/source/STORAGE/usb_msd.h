/**
 *  파일 : STORAGE/usb_msd.h
 *
 *  전체 기능 : USB 저장장치의 구조체(명령 CBW, 장치 상태)와 함수 선언
 */
#ifndef USB_MSD_H
#define USB_MSD_H

#include "../USB/usb.h"
#include "../Types.h"
#include "../ConsoleShell.h"
#include "../HardDisk.h"

BOOL USB_MSD_Flush(disk_t* disk);

struct usb_CommandBlockWrapper
{
    uint32_t  CBWSignature;
    uint32_t  CBWTag;
    uint32_t  CBWDataTransferLength;
    uint8_t   CBWFlags;
    uint8_t   CBWLUN;           // only bits 3:0
    uint8_t   CBWCBLength;      // only bits 4:0
    uint8_t   commandByte[16];
} __attribute__((packed));

struct usb_CommandBlockWrapperUFI
{
    uint8_t   commandByte[12];
} __attribute__((packed));

typedef struct
{
    disk_t           disk;
    usb_interface_t* interface;

    usb_endpoint_t* endpointInMSD;
    usb_endpoint_t* endpointOutMSD;
    usb_endpoint_t* endpointInterruptMSD; // UFI specific
    uint32_t           tag;          // number of the last command, the CSW has to carry it
    uint16_t           timeoutMs;    // of each phase of the current command, 0 = default
    volatile bool      busy;         // a sector command is under way
    bool               failing;      // the last access failed for good: do not wait long again
} usb_msd_t;

extern usb_msd_t *usb_msd_array[10];
extern int usb_msd_count;

void     testMSD(usb_msd_t* msd);
void     usb_setupMSD(usb_interface_t* interface);
void     usb_destroyMSD(usb_interface_t* interface);

FS_ERROR usb_readSectors (uint32_t sector, void* buffer, uint32_t count, disk_t* device);
FS_ERROR usb_writeSectors(uint32_t sector, const void* buffer, uint32_t count, disk_t* device);

int ReadUSBSector( BOOL bPrimary, BOOL bMaster, DWORD dwLBA,int iSectorCount, char* pcBuffer );
int WriteUSBSector( BOOL bPrimary, BOOL bMaster, DWORD dwLBA,int iSectorCount, char* pcBuffer );
BOOL InitializeUSBHDD( DWORD dwTotalSectorCount );
void UsbReadSector2(int index );
#endif

