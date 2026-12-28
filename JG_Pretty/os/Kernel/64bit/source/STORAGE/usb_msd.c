/**
 *  파일 : STORAGE/usb_msd.c
 *
 *  전체 기능 : USB 저장장치(USB 메모리, 외장 디스크) 드라이버
 *    SCSI 명령을 USB로 감싸 보낸다: CBW(명령 31바이트) → 데이터 → CSW(결과 13바이트)
 *    플로피처럼 오래된 장치는 UFI 방식(명령 12바이트를 제어 전송으로)을 쓴다
 *    오류가 나면 "Reset Recovery"로 장치를 되돌리고 세 번까지 다시 시도한다
 *
 *  이 파일을 쓰는 곳 : ConsoleShell.c, USB/usb.c, FAT32/fat_access.c, DebugLog.c, FS/vfs.c
 */
#include "usb_msd.h"
#include "../USB/usb_hc.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../FS/vfs.h"
#include "../DebugLog.h"


static const uint32_t CSWMagicNotOK = 0x01010101;
static const uint32_t CSWMagicOK    = 0x53425355; // USBS
static const uint32_t CBWMagic      = 0x43425355; // USBC


static uint32_t showResultsRequestSense(const void* addr);
static void     usb_bulkReset(usb_msd_t* msd);
static void     usb_resetRecoveryMSD(usb_msd_t* msd);
static bool     usb_sendSCSICommand(usb_msd_t* msd, uint8_t SCSIcommand, uint32_t LBA, uint16_t TransferLength, void* dataBuffer, void* statusBuffer);


/**
 *  USB 저장장치를 꽂았을 때 준비하기
 *
 *  기능   : 엔드포인트를 찾고, 크기를 읽고, 드라이브로 등록한다
 *  입력   : interface (usb_interface_t*) - USB 인터페이스
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) deviceManager_checkDrives() → usb_hubWatchdog() → hc_setupHubChildDevice() → usb_setupDevice() → usb_setupMSD()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → usb_setupMSD()
 *  호출하는 곳 : usb_setupDevice()
 *  호출하는 함수 : printf(), AllocateMemory(), memset(), usb_getStringDescriptor(), usb_getUnicodeStringDescriptor(), usb_sendSCSICommand(), Sleep(), htonl(), DebugLog_Write(), VFS_AttachUSBDisk()
 */
void usb_setupMSD(usb_interface_t* interface)
{
	printf("usb_setupMSD called \n");
	usb_msd_t* msd = AllocateMemory(sizeof(usb_msd_t));
    if (!msd) return;
    memset(msd, 0, sizeof(*msd));
    interface->data = msd;
    msd->interface = interface;

    // Get endpoints
    element* el = interface->device->endpoints.head;
    for (el = interface->device->endpoints.head; el; el = el->next)
    {
        usb_endpoint_t* ep = el->data;
        // USB 3 disks also list the UASP pipes, they must not replace the Bulk-Only ones
        if (ep->interface != interface)
            continue;
        if (ep->type == EP_INTERRUPT)
            msd->endpointInterruptMSD = ep;
        else if (ep->type == EP_BULK)
        {
            if (ep->dir == EP_OUT)
                msd->endpointOutMSD = ep;
            else if(ep->dir == EP_IN)
                msd->endpointInMSD = ep;
        }
    }

    // Disk
    interface->device->port->insertedDisk = &msd->disk;
    msd->disk.port            = interface->device->port;
    msd->disk.type            = &USB_MSD;
    msd->disk.sectorSize      = 512;
    msd->disk.data            = msd;
    msd->disk.accessRemaining = 0;
    msd->disk.BIOS_driveNum   = 0;
    msd->disk.headCount       = 0;

    bool UFI = interface->descriptor.interfaceSubclass == 0x04;
    if (UFI)
    {
        msd->disk.optAccSecCount  = 18;
        msd->disk.alignedAccess   = true;
    }
    else
    {
        msd->disk.optAccSecCount  = 64;
        msd->disk.alignedAccess   = false;
    }

    msd->disk.secPerTrack     = 0;
//    memset(msd->disk.partition, 0, sizeof(partition_t*) * PARTITIONARRAYSIZE);

//    beep(800, 100);
//    beep(1000, 100);

    usb_getStringDescriptor(interface->device);

    uint8_t loop = UFI?2:4;
    uint8_t i;
    for (i = 1; i<loop; i++) // fetch 3 strings
    {
        usb_getUnicodeStringDescriptor(interface->device, i);
    }

    // Query device readiness and capacity via SCSI so VFS knows disk geometry
    if (msd->endpointOutMSD && msd->endpointInMSD)
    {
        msd->endpointOutMSD->toggle = false;
        msd->endpointInMSD->toggle = false;
        char statusBuffer[13];
        char senseBuf[18];
        int tries;
        for (tries = 0; tries < 3; tries++)
        {
            if (usb_sendSCSICommand(msd, 0x00, 0, 0, 0, statusBuffer)) // TEST UNIT READY
                break;
            usb_sendSCSICommand(msd, 0x03, 0, 18, senseBuf, 0); // REQUEST SENSE (clear Unit Attention)
            Sleep(20);
        }
        uint32_t capacityBuffer[2];
        for (tries = 0; tries < 5 && msd->disk.size == 0 && !interface->device->gone; tries++)
        {
            memset(capacityBuffer, 0, sizeof(capacityBuffer));
            if (!usb_sendSCSICommand(msd, 0x25, 0, 8, capacityBuffer, 0)) // READ CAPACITY (10)
            {
                usb_sendSCSICommand(msd, 0x03, 0, 18, senseBuf, 0); // REQUEST SENSE (clear Unit Attention)
                Sleep(100); // drives that spin up answer "not ready" at first
                continue;
            }
            capacityBuffer[0] = htonl(capacityBuffer[0]);
            capacityBuffer[1] = htonl(capacityBuffer[1]);
            msd->disk.sectorSize = (capacityBuffer[1] != 0) ? capacityBuffer[1] : 512;
            msd->disk.size = (((uint64_t)capacityBuffer[0]) + 1) * msd->disk.sectorSize;
            DebugLog_Write("USBMSD", "READY sizeMB=%u secSize=%u totalSec=%lu",
                           (uint32_t)(msd->disk.size / (1024ULL * 1024ULL)),
                           (uint32_t)msd->disk.sectorSize,
                           (QWORD)capacityBuffer[0] + 1ULL);
            printf("\n[USB-MSD] Disk Ready: %u MB (%u bytes/sector)\n",
                   (uint32_t)(msd->disk.size / (1024ULL * 1024ULL)), (uint32_t)msd->disk.sectorSize);
        }
    }

    // A disk of size 0 would show up as a drive that fails on every access
    if (msd->disk.size == 0)
    {
        DebugLog_Write("USBMSD", "NO_CAPACITY not attached (no medium or not ready)");
        printf("\n[USB-MSD] No medium or not ready, drive not attached\n");
        return;
    }
    VFS_AttachUSBDisk(&msd->disk);
}

char buffer[515];
/**
 *  첫 번째 USB 디스크의 1번 섹터를 읽어 출력 (시험용)
 *
 *  입력   : index (int) - 쓰지 않음
 *  반환   : 없음
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : printf(), GetDisk(), usb_readSectors()
 */
void UsbReadSector2( int index )
{
    // 맨 윗줄은 디버깅 용으로 사용하므로 화면을 지운 후, 라인 1로 커서 이동
    //ClearScreen();

	printf("UsbReadSector Called usb_msd_count [%d]\n",index);

    buffer[513] = 0;

    disk_t *disk = GetDisk(0);
    if(disk == 0)
    	return;

    printf("disk 0 Addr = %q\n",disk);
    printf("disk 0 Sector Size = %q\n",disk->size);
    printf("disk 0 Sector Name = %s\n",disk->port->name);

    usb_readSectors(1,buffer,1,disk);

    printf("buff %s\n",buffer);
}

/**
 *  USB 저장장치가 빠졌을 때 정리하기
 *
 *  입력   : interface (usb_interface_t*) - USB 인터페이스
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) deviceManager_checkDrives() → usb_hubWatchdog() → hc_detachHubChildDevice() → usb_destroyDevice() → usb_destroyMSD()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → hc_detachHubChildDevice() → usb_destroyDevice() → usb_destroyMSD()
 *  호출하는 곳 : usb_destroyDevice()
 *  호출하는 함수 : printf(), DebugLog_Write(), VFS_DetachUSBDisk(), FreeMemory()
 */
void usb_destroyMSD(usb_interface_t* interface)
{
    printf("usb_destroyMSD called \n");

    usb_msd_t* msd = interface->data;
    if (msd)
    {
        DebugLog_Write("USBMSD", "DESTROY sizeMB=%u", (uint32_t)(msd->disk.size / (1024ULL * 1024ULL)));
        VFS_DetachUSBDisk(&msd->disk);
        interface->data = 0;
        FreeMemory(msd);
    }
}

// Bulk-Only Mass Storage get maximum number of Logical Units
/*static uint8_t usb_getMaxLUN(usb_msd_t* msd) // only for bulk-only
{
  #ifdef _USB_DIAGNOSIS_
    textColor(LIGHT_CYAN);
    printf("\nUSB2: usbTransferBulkOnlyGetMaxLUN, dev: %X interface: %u", device, numInterface);
    textColor(TEXT);
  #endif

    uint8_t maxLUN;

    usb_transfer_t transfer;
    usb_constructTransfer(msd->device, &transfer, USB_CONTROL, msd->device->endpoints.head->data);

    // bmRequestType bRequest  wValue wIndex    wLength   Data
    // 10100001b     11111110b 0000h  Interface 0001h     1 byte
    usb_setupTransaction(&transfer, 0xA1, 0xFE, 0, 0, msd->interface->interfaceNumber, 1);
    usb_inTransaction(&transfer, false, &maxLUN, 1);
    usb_outTransaction(&transfer, true, 0, 0); // handshake

    usb_scheduleTransfer(&transfer);
    usb_waitForTransfer(&transfer);
    usb_destructTransfer(&transfer);

    return maxLUN;
}*/

/**
 *  저장장치 초기화 요청 보내기 (Bulk-Only Mass Storage Reset)
 *
 *  입력   : msd (usb_msd_t*) - USB 저장장치
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → USB_MSD_Flush() → usb_sendSCSICommand() → checkSCSICommand() → usb_resetRecoveryMSD() → usb_bulkReset()
 *           또는 부트로더 → START → Main() → … → testMSD() → usb_sendSCSICommand() → checkSCSICommand() → usb_resetRecoveryMSD() → usb_bulkReset()
 *  호출하는 곳 : usb_resetRecoveryMSD()
 *  호출하는 함수 : printf(), usb_controlSet()
 */
static void usb_bulkReset(usb_msd_t* msd)  // only for bulk-only
{
  #ifdef _USB_FUNCTION_DIAGNOSIS_
    textColor(LIGHT_CYAN);
    printf("\nusbTransferBulkOnlyMassStorageReset");
    textColor(TEXT);
  #endif

    // bmRequestType bRequest  wValue wIndex    wLength   Data
    // 00100001b     11111111b 0000h  Interface 0000h     none
    usb_controlSet(msd->interface->device, 0x21, 0xFF, 0, 0, msd->interface->descriptor.interfaceNumber);
}

/**
 *  명령을 CBW 모양으로 만들기
 *
 *  입력   : SCSIcommand (uint8_t) - SCSI 명령 번호 (0x28 = 읽기, 0x2A = 쓰기, 0x25 = 크기, 0x00 = 준비 확인)
 *           LBA (uint32_t) - 시작 섹터
 *           TransferLength (uint16_t) - 데이터의 바이트 수
 *           msd (usb_msd_t*) - USB 저장장치
 *  출력   : cbw (struct usb_CommandBlockWrapper*) - 31바이트 명령
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → USB_MSD_Flush() → usb_sendSCSICommand() → formatSCSICommand()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] FormatHDD() → testMSD() → usb_sendSCSICommand() → formatSCSICommand()
 *  호출하는 곳 : usb_sendSCSICommand(), usb_sendSCSICommand_out()
 *  호출하는 함수 : printf(), memset()
 */
static void formatSCSICommand(uint8_t SCSIcommand, struct usb_CommandBlockWrapper* cbw, uint32_t LBA, uint16_t TransferLength, usb_msd_t* msd)
{
  #ifdef _USB_FUNCTION_DIAGNOSIS_
    printf("\nSCSICommand Bulk-only: %u LBA %q TransferLength: %u", SCSIcommand, LBA, TransferLength);
  #endif

    memset(cbw, 0, sizeof(struct usb_CommandBlockWrapper));
    cbw->CBWSignature  = CBWMagic;                      // magic
    // A new tag for each command: the late CSW of an aborted command must not pass for this one
    cbw->CBWTag        = ++msd->tag;                    // device echoes this field in the CSWTag field of the associated CSW
    cbw->CBWDataTransferLength = TransferLength;        // Transfer length in bytes (only data)
    cbw->commandByte[0]        = SCSIcommand;           // Operation code
    switch (SCSIcommand)
    {
        case 0x00: // test unit ready(6)
            cbw->CBWFlags              = 0x00;          // Out: 0x00  In: 0x80
            cbw->CBWCBLength           = 6;             // only bits 4:0
            break;
        case 0x03: // Request Sense(6)
            cbw->CBWFlags              = 0x80;          // Out: 0x00  In: 0x80
            cbw->CBWCBLength           = 6;             // only bits 4:0
            cbw->commandByte[4]        = 18;            // Allocation length (max. bytes)
            break;
        case 0x12: // Inquiry(6)
            cbw->CBWFlags              = 0x80;          // Out: 0x00  In: 0x80
            cbw->CBWCBLength           = 6;             // only bits 4:0
            cbw->commandByte[4]        = 36;            // Allocation length (max. bytes)
            break;
        case 0x25: // read capacity(10)
            cbw->CBWFlags              = 0x80;          // Out: 0x00  In: 0x80
            cbw->CBWCBLength           = 10;            // only bits 4:0
            cbw->commandByte[2]        = BYTE4(LBA);    // LBA MSB
            cbw->commandByte[3]        = BYTE3(LBA);    // LBA
            cbw->commandByte[4]        = BYTE2(LBA);    // LBA
            cbw->commandByte[5]        = BYTE1(LBA);    // LBA LSB
            break;
        case 0x35: // SYNCHRONIZE CACHE(10), no data stage
            cbw->CBWCBLength = 10;
            break;
        case 0x28: // read(10)
            cbw->CBWFlags               = 0x80;                  // Out: 0x00  In: 0x80
            cbw->CBWCBLength            = 10;                    // only bits 4:0
            cbw->commandByte[2]         = BYTE4(LBA);            // LBA MSB
            cbw->commandByte[3]         = BYTE3(LBA);            // LBA
            cbw->commandByte[4]         = BYTE2(LBA);            // LBA
            cbw->commandByte[5]         = BYTE1(LBA);            // LBA LSB
            cbw->commandByte[7]         = BYTE2(TransferLength/msd->disk.sectorSize); // MSB <--- blocks not byte!
            cbw->commandByte[8]         = BYTE1(TransferLength/msd->disk.sectorSize); // LSB
            break;
        case 0x2A: // write(10)
            cbw->CBWFlags               = 0x00;                  // Out: 0x00  In: 0x80
            cbw->CBWCBLength            = 10;                    // only bits 4:0
            cbw->commandByte[2]         = BYTE4(LBA);            // LBA MSB
            cbw->commandByte[3]         = BYTE3(LBA);            // LBA
            cbw->commandByte[4]         = BYTE2(LBA);            // LBA
            cbw->commandByte[5]         = BYTE1(LBA);            // LBA LSB
            cbw->commandByte[7]         = BYTE2(TransferLength/msd->disk.sectorSize); // MSB <--- blocks not byte!
            cbw->commandByte[8]         = BYTE1(TransferLength/msd->disk.sectorSize); // LSB
            break;
    }
}

/**
 *  명령을 UFI 모양으로 만들기
 *
 *  입력   : SCSIcommand (uint8_t) - SCSI 명령 번호 (0x28 = 읽기, 0x2A = 쓰기, 0x25 = 크기, 0x00 = 준비 확인)
 *           LBA (uint32_t) - 시작 섹터
 *           TransferLength (uint16_t) - 데이터의 바이트 수
 *           msd (usb_msd_t*) - USB 저장장치
 *  출력   : cbw (struct usb_CommandBlockWrapperUFI*) - 12바이트 명령
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → USB_MSD_Flush() → usb_sendSCSICommand() → formatSCSICommandUFI()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] FormatHDD() → testMSD() → usb_sendSCSICommand() → formatSCSICommandUFI()
 *  호출하는 곳 : usb_sendSCSICommand(), usb_sendSCSICommand_out()
 *  호출하는 함수 : printf(), memset()
 */
static void formatSCSICommandUFI(uint8_t SCSIcommand, struct usb_CommandBlockWrapperUFI* cbw, uint32_t LBA, uint16_t TransferLength, usb_msd_t* msd)
{
  #ifdef _USB_FUNCTION_DIAGNOSIS_
    printf("\nSCSICommand UFI: %u LBA %u TransferLength: %u", SCSIcommand, LBA, TransferLength);
  #endif

    memset(cbw, 0, sizeof(struct usb_CommandBlockWrapperUFI));
    cbw->commandByte[0]        = SCSIcommand;           // Operation code
    switch (SCSIcommand)
    {
        case 0x00: // test unit ready(6)
            break;
        case 0x03: // Request Sense(6)
            cbw->commandByte[4]        = 18;            // Allocation length (max. bytes)
            break;
        case 0x12: // Inquiry(6)
            cbw->commandByte[4]        = 36;            // Allocation length (max. bytes)
            break;
        case 0x25: // read capacity(10)
            cbw->commandByte[2]        = BYTE4(LBA);    // LBA MSB
            cbw->commandByte[3]        = BYTE3(LBA);    // LBA
            cbw->commandByte[4]        = BYTE2(LBA);    // LBA
            cbw->commandByte[5]        = BYTE1(LBA);    // LBA LSB
            break;
        case 0x28: // read(10)
            cbw->commandByte[2]         = BYTE4(LBA);            // LBA MSB
            cbw->commandByte[3]         = BYTE3(LBA);            // LBA
            cbw->commandByte[4]         = BYTE2(LBA);            // LBA
            cbw->commandByte[5]         = BYTE1(LBA);            // LBA LSB
            cbw->commandByte[7]         = BYTE2(TransferLength/msd->disk.sectorSize); // MSB <--- blocks not byte!
            cbw->commandByte[8]         = BYTE1(TransferLength/msd->disk.sectorSize); // LSB
            break;
        case 0x2A: // write(10)
            cbw->commandByte[2]         = BYTE4(LBA);            // LBA MSB
            cbw->commandByte[3]         = BYTE3(LBA);            // LBA
            cbw->commandByte[4]         = BYTE2(LBA);            // LBA
            cbw->commandByte[5]         = BYTE1(LBA);            // LBA LSB
            cbw->commandByte[7]         = BYTE2(TransferLength/msd->disk.sectorSize); // MSB <--- blocks not byte!
            cbw->commandByte[8]         = BYTE1(TransferLength/msd->disk.sectorSize); // LSB
            break;
    }
}

/**
 *  결과(CSW) 확인하기
 *
 *  입력   : MSDStatus (void*) - 13바이트 결과
 *           msd (usb_msd_t*) - USB 저장장치
 *           TransferLength (uint16_t) - 데이터의 바이트 수
 *           SCSIOpcode (uint8_t) - 보냈던 명령 번호
 *  반환   : int - 0이면 성공, 음수면 오류의 종류
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → USB_MSD_Flush() → usb_sendSCSICommand() → checkSCSICommand()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] FormatHDD() → testMSD() → usb_sendSCSICommand() → checkSCSICommand()
 *  호출하는 곳 : usb_sendSCSICommand(), usb_sendSCSICommand_out()
 *  호출하는 함수 : memshow(), printf(), DebugLog_Write(), usb_resetRecoveryMSD()
 */
static int checkSCSICommand(void* MSDStatus, usb_msd_t* msd, uint16_t TransferLength, uint8_t SCSIOpcode)
{
    // CSW Status
  #ifdef _USB_DIAGNOSIS_
    putch('\n');
    memshow(MSDStatus,13, false);
    putch('\n');
  #endif

    int error = 0;

    // check signature 0x53425355 // DWORD 0 (byte 0:3)
    uint32_t CSWsignature = *(uint32_t*)MSDStatus; // DWORD 0
    if (CSWsignature == CSWMagicOK)
    {
      #ifdef _USB_DIAGNOSIS_
        textColor(SUCCESS);
        printf("\nCSW signature OK    ");
        textColor(TEXT);
      #endif
    }
    else if (CSWsignature == CSWMagicNotOK)
    {
        DebugLog_Write("USBMSD", "CSW_SIG_NOTOK cmd=0x%X sig=0x%X", SCSIOpcode, CSWsignature);
        printf("\nCSW signature wrong (not processed)");
        return -1;
    }
    else
    {
        DebugLog_Write("USBMSD", "CSW_SIG_BAD cmd=0x%X sig=0x%X", SCSIOpcode, CSWsignature);
        printf("\nCSW signature wrong (processed, but wrong value)");
        error = -2;
    }

    // check matching tag
    uint32_t CSWtag = *(((uint32_t*)MSDStatus)+1); // DWORD 1 (byte 4:7)

    if (CSWtag == msd->tag)
    {
      #ifdef _USB_DIAGNOSIS_
        textColor(SUCCESS);
        printf("CSW tag %yh OK    ",BYTE1(CSWtag));
        textColor(TEXT);
      #endif
    }
    else
    {
        DebugLog_Write("USBMSD", "CSW_TAG_BAD cmd=0x%X tag=0x%X", SCSIOpcode, CSWtag);
        printf("\nError: CSW tag wrong");
        error = -3;
    }

    // check CSWDataResidue
    uint32_t CSWDataResidue = *(((uint32_t*)MSDStatus)+2); // DWORD 2 (byte 8:11)
    if (CSWDataResidue == 0)
    {
      #ifdef _USB_DIAGNOSIS_
        textColor(SUCCESS);
        printf("\tCSW data residue OK    ");
        textColor(TEXT);
      #endif
    }
    else
    {
        DebugLog_Write("USBMSD", "CSW_RESIDUE cmd=0x%X res=%u reqLen=%u", SCSIOpcode, CSWDataResidue, TransferLength);
        printf("\nCSW data residue: %u", CSWDataResidue);
    }

    // check status byte // DWORD 3 (byte 12)
    uint8_t CSWstatusByte = *(((uint8_t*)MSDStatus)+12); // byte 12 (last byte of 13 bytes)

    switch (CSWstatusByte)
    {
        case 0x00:
          #ifdef _USB_DIAGNOSIS_
            printf("\tCSW status OK");
          #endif
            break;
        case 0x01:
            DebugLog_Write("USBMSD", "CSW_CMD_FAIL cmd=0x%X res=%u", SCSIOpcode, CSWDataResidue);
            printf("\nCommand %yh failed.", SCSIOpcode);
            return -4;
        case 0x02:
            DebugLog_Write("USBMSD", "CSW_PHASE_ERR cmd=0x%X -> resetRecovery", SCSIOpcode);
            printf("\nPhase Error. ");
            printf("Reset recovery is needed.");
            usb_resetRecoveryMSD(msd);
            return -5;
        default:
            DebugLog_Write("USBMSD", "CSW_STATUS_BAD cmd=0x%X st=0x%X", SCSIOpcode, CSWstatusByte);
            printf("\nCSW status byte: undefined value (error).");
            return -6;
    }

    return error;
}

/**
 *  명령을 보내고 데이터 받기
 *
 *  입력   : msd (usb_msd_t*) - USB 저장장치
 *           SCSIcommand (uint8_t) - SCSI 명령 번호 (0x28 = 읽기, 0x2A = 쓰기, 0x25 = 크기, 0x00 = 준비 확인)
 *           LBA (uint32_t) - 시작 섹터
 *           TransferLength (uint16_t) - 데이터의 바이트 수
 *  출력   : dataBuffer (void*) - 받은 데이터. 데이터가 없는 명령이면 0
 *           statusBuffer (void*) - 13바이트 결과. 0이면 넣지 않는다
 *  반환   : bool - 성공하면 true
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → USB_MSD_Flush() → usb_sendSCSICommand()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] FormatHDD() → testMSD() → usb_sendSCSICommand()
 *  호출하는 곳 : usb_setupMSD(), testDeviceReady(), testMSD(), USB_MSD_Flush(), usb_recoverMSD(), usb_transferSectors()
 *  호출하는 함수 : printf(), formatSCSICommand(), usb_constructTransfer(), usb_outTransaction(), usb_scheduleTransfer(), usb_waitForTransfer(), usb_destructTransfer(), formatSCSICommandUFI(), usb_controlOut(), DebugLog_Write() 외 5개
 */
static bool usb_sendSCSICommand(usb_msd_t* msd, uint8_t SCSIcommand, uint32_t LBA, uint16_t TransferLength, void* dataBuffer, void* statusBuffer)
{
  #ifdef _USB_FUNCTION_DIAGNOSIS_
    printf("\nsendSCSICMD OUT part");
  #endif

    if(msd == 0)
    {
    	printf("msd == 0\n");
    	return false;
    }

    bool UFI = msd->interface->descriptor.interfaceSubclass == 0x04;
    usb_transfer_t transfer;

    if(!UFI)
    {
        struct usb_CommandBlockWrapper cbw;
        formatSCSICommand(SCSIcommand, &cbw, LBA, TransferLength, msd);
        usb_constructTransfer(msd->interface->device, &transfer, USB_BULK, msd->endpointOutMSD);
        usb_outTransaction(&transfer, false, &cbw, 31);
        transfer.timeoutMs = msd->timeoutMs;
        usb_scheduleTransfer(&transfer);
        usb_waitForTransfer(&transfer);
        usb_destructTransfer(&transfer);
    }
    else
    {
        struct usb_CommandBlockWrapperUFI cbw;
        formatSCSICommandUFI(SCSIcommand, &cbw, LBA, TransferLength, msd);
        printf("usb_sendSCSICommand formatSCSICommandUFI \n");
        transfer.success = usb_controlOut(msd->interface->device, &cbw, 0x21, 0, 0, 0, msd->interface->descriptor.interfaceNumber, 12);
    }

    if (!transfer.success)
    {
        DebugLog_Write("USBMSD", "IN_CBW_FAIL cmd=0x%X lba=%u len=%u", SCSIcommand, LBA, TransferLength);
        return false;
    }

  /**************************************************************************************************************************************/

  #ifdef _USB_FUNCTION_DIAGNOSIS_
    printf("\nsendSCSICMD IN part");
  #endif

    char tempStatusBuffer[13];
    if (statusBuffer == 0)
        statusBuffer = tempStatusBuffer;

    // [FIX] BBB 규격에 따라 Data IN과 CSW IN을 별도 전송으로 분리한다.
    // 단일 전송에 묶으면 Data IN의 Short Packet/STALL 이벤트가 CSW 완료 전에
    // pendingTransfer를 해제해 버려 이후 전송이 영구히 어긋날 수 있다.
    bool dataOk = true;
    if (TransferLength > 0)
    {
        usb_constructTransfer(msd->interface->device, &transfer, USB_BULK, msd->endpointInMSD);
        usb_inTransaction(&transfer, false, dataBuffer, TransferLength);
        transfer.timeoutMs = msd->timeoutMs;
        usb_scheduleTransfer(&transfer);
        usb_waitForTransfer(&transfer);
        usb_destructTransfer(&transfer);
        dataOk = transfer.success;
        if (!dataOk && !UFI)
        {
            DebugLog_Write("USBMSD", "IN_DATA_FAIL cmd=0x%X lba=%u len=%u", SCSIcommand, LBA, TransferLength);
            usb_clearFeatureHALT(msd->interface->device, msd->endpointInMSD);
        }
    }

    if (!UFI)
    {
        memset(statusBuffer, 0, 13);
        usb_constructTransfer(msd->interface->device, &transfer, USB_BULK, msd->endpointInMSD);
        usb_inTransaction(&transfer, false, statusBuffer, 13);
        transfer.timeoutMs = msd->timeoutMs;
        usb_scheduleTransfer(&transfer);
        usb_waitForTransfer(&transfer);
        usb_destructTransfer(&transfer);
        if (!transfer.success)
        {
            DebugLog_Write("USBMSD", "IN_CSW_RETRY cmd=0x%X lba=%u", SCSIcommand, LBA);
            usb_clearFeatureHALT(msd->interface->device, msd->endpointInMSD);
            usb_constructTransfer(msd->interface->device, &transfer, USB_BULK, msd->endpointInMSD);
            usb_inTransaction(&transfer, false, statusBuffer, 13);
            transfer.timeoutMs = msd->timeoutMs;
            usb_scheduleTransfer(&transfer);
            usb_waitForTransfer(&transfer);
            usb_destructTransfer(&transfer);
            if (!transfer.success)
            {
                DebugLog_Write("USBMSD", "IN_CSW_FAIL cmd=0x%X lba=%u", SCSIcommand, LBA);
                return false;
            }
        }
    }

    if (!dataOk)
        return false;


  #ifdef _USB_DIAGNOSIS_
    if (TransferLength) // byte
    {
        putch('\n');
        memshow(dataBuffer, TransferLength, false);
        putch('\n');

        if ((TransferLength==512) || (TransferLength==36)) // data block (512 byte), inquiry feedback (36 byte)
        {
            memshow(dataBuffer, TransferLength, true); // alphanumeric
            putch('\n');
        }
    }
  #endif

    if (!UFI && checkSCSICommand(statusBuffer, msd, TransferLength, SCSIcommand) != 0)
        return false;
    return true;
}

/**
 *  명령을 보내고 데이터 보내기 (쓰기)
 *
 *  입력   : msd (usb_msd_t*) - USB 저장장치
 *           SCSIcommand (uint8_t) - SCSI 명령 번호 (0x28 = 읽기, 0x2A = 쓰기, 0x25 = 크기, 0x00 = 준비 확인)
 *           LBA (uint32_t) - 시작 섹터
 *           TransferLength (uint16_t) - 데이터의 바이트 수
 *           dataBuffer (const void*) - 보낼 데이터
 *  출력   : statusBuffer (void*) - 13바이트 결과. 0이면 넣지 않는다
 *  반환   : bool - 성공하면 true
 *  콜스택 : 부트로더 → START → Main() → … → [gs_vstCommandTable] UsbReadSector() → usb_readSectors() → usb_readSectorsLocked() → usb_transferSectors() → usb_sendSCSICommand_out()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll() → [USB_MSD] usb_readSectors() → usb_readSectorsLocked() → usb_transferSectors() → usb_sendSCSICommand_out()
 *  호출하는 곳 : usb_transferSectors()
 *  호출하는 함수 : formatSCSICommand(), usb_constructTransfer(), usb_outTransaction(), usb_scheduleTransfer(), usb_waitForTransfer(), usb_destructTransfer(), DebugLog_Write(), usb_clearFeatureHALT(), formatSCSICommandUFI(), usb_controlOut() 외 3개
 */
static bool usb_sendSCSICommand_out(usb_msd_t* msd, uint8_t SCSIcommand, uint32_t LBA, uint16_t TransferLength, const void* dataBuffer, void* statusBuffer)
{

    bool UFI = msd->interface->descriptor.interfaceSubclass == 0x04;
    usb_transfer_t transfer;

    if (!UFI) // bulk-only
    {
        struct usb_CommandBlockWrapper cbw;
        formatSCSICommand(SCSIcommand, &cbw, LBA, TransferLength, msd);

        usb_constructTransfer(msd->interface->device, &transfer, USB_BULK, msd->endpointOutMSD);
        usb_outTransaction(&transfer, false, &cbw, 31);
        transfer.timeoutMs = msd->timeoutMs;
        usb_scheduleTransfer(&transfer);
        usb_waitForTransfer(&transfer);
        usb_destructTransfer(&transfer);
        if (!transfer.success)
        {
            DebugLog_Write("USBMSD", "OUT_CBW_FAIL cmd=0x%X lba=%u len=%u", SCSIcommand, LBA, TransferLength);
            return false;
        }

        if (TransferLength > 0)
        {
            usb_constructTransfer(msd->interface->device, &transfer, USB_BULK, msd->endpointOutMSD);
            usb_outTransaction(&transfer, false, dataBuffer, TransferLength);
            transfer.timeoutMs = msd->timeoutMs;
            usb_scheduleTransfer(&transfer);
            usb_waitForTransfer(&transfer);
            usb_destructTransfer(&transfer);
            if (!transfer.success)
            {
                DebugLog_Write("USBMSD", "OUT_DATA_FAIL cmd=0x%X lba=%u len=%u", SCSIcommand, LBA, TransferLength);
                usb_clearFeatureHALT(msd->interface->device, msd->endpointOutMSD);
                return false;
            }
        }
    }
    else // UFI
    {
        struct usb_CommandBlockWrapperUFI cbw;
        formatSCSICommandUFI(SCSIcommand, &cbw, LBA, TransferLength, msd);
        // control EP
        usb_controlOut(msd->interface->device, &cbw, 0x21, 0, 0, 0, msd->interface->descriptor.interfaceNumber, 12);
        // bulk out EP
        usb_constructTransfer(msd->interface->device, &transfer, USB_BULK, msd->endpointOutMSD);
        usb_outTransaction(&transfer, false, dataBuffer, TransferLength);
        transfer.timeoutMs = msd->timeoutMs;
        usb_scheduleTransfer(&transfer);
        usb_waitForTransfer(&transfer);
        usb_destructTransfer(&transfer);
        return transfer.success;
    }

  /**************************************************************************************************************************************/

    char tempStatusBuffer[13];
    if (statusBuffer == 0)
        statusBuffer = tempStatusBuffer;

    memset(statusBuffer, 0, 13);
    usb_constructTransfer(msd->interface->device, &transfer, USB_BULK, msd->endpointInMSD);
    usb_inTransaction(&transfer, false, statusBuffer, 13);
    transfer.timeoutMs = msd->timeoutMs;
    usb_scheduleTransfer(&transfer);
    usb_waitForTransfer(&transfer);
    usb_destructTransfer(&transfer);
    if (!transfer.success)
    {
        DebugLog_Write("USBMSD", "OUT_CSW_FAIL cmd=0x%X lba=%u", SCSIcommand, LBA);
        usb_clearFeatureHALT(msd->interface->device, msd->endpointInMSD);
        return false;
    }
    return checkSCSICommand(statusBuffer, msd, TransferLength, SCSIcommand) == 0;
}

/**
 *  장치가 준비될 때까지 묻기 (0x00, 0x03 명령)
 *
 *  입력   : msd (usb_msd_t*) - USB 저장장치
 *  반환   : uint8_t - 마지막 상태 값 (0 = 준비됨)
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] FormatHDD() → testMSD() → testDeviceReady()
 *  호출하는 곳 : testMSD()
 *  호출하는 함수 : printf(), usb_sendSCSICommand(), usb_delayMs(), showResultsRequestSense()
 */
static uint8_t testDeviceReady(usb_msd_t* msd)
{
    uint32_t maxTest = 50; // was "uint8_t = 500", which wraps to 244

    bool UFI = msd->interface->descriptor.interfaceSubclass == 0x04;
    if (UFI)
        maxTest = 2;

    uint32_t timeout = maxTest;
    uint8_t statusByte = 0;

    while (timeout != 0)
    {
        timeout--;
        if (msd->interface->device->gone)
            break;

        char statusBuffer[13];

        if (!UFI)
        {
          #ifdef _USB_FUNCTION_DIAGNOSIS_
            printf("\n\nSCSI: test unit ready");
          #endif

            bool success = usb_sendSCSICommand(msd, 0x00, 0, 0, 0, statusBuffer); // dev, cmd, LBA, transfer length

            uint8_t statusByteTestReady = success ? statusBuffer[12] : 0xFF;

            if (timeout >= maxTest/2 && statusByteTestReady != 0)
            {
            	usb_delayMs(20);
                continue;
            }
        }

      #ifdef _USB_FUNCTION_DIAGNOSIS_
        printf("\n\nSCSI: request sense");
      #endif

        char dataBuffer[18];
        if (usb_sendSCSICommand(msd, 0x03, 0, 18, dataBuffer, statusBuffer)) // dev, cmd, LBA, transfer length
        {
            if (!UFI)
                statusByte = statusBuffer[12];

            uint32_t sense = showResultsRequestSense(dataBuffer);
            if (sense == 0 || sense == 6)
            {
                break;
            }
        }
        usb_delayMs(20);
    }
  #ifdef _USB_FUNCTION_DIAGNOSIS_
    waitForKeyStroke();
  #endif

    return statusByte;
}

/**
 *  장치 정보(INQUIRY)에서 이름 꺼내기
 *
 *  입력   : addr (const void*) - 받은 36바이트
 *  반환   : char* - 제품 이름
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] FormatHDD() → testMSD() → analyzeInquiry()
 *  호출하는 곳 : testMSD()
 *  호출하는 함수 : memcpy(), printf()
 */
static char* analyzeInquiry(const void* addr)
{
    // cf. Jan Axelson, USB Mass Storage, page 140
    uint8_t PeripheralDeviceType = getField(addr, 0, 0, 5); // byte, shift, len
 // uint8_t PeripheralQualifier  = getField(addr, 0, 5, 3);
 // uint8_t DeviceTypeModifier   = getField(addr, 1, 0, 7);
    uint8_t RMB                  = getField(addr, 1, 7, 1);
  #ifdef _USB_DIAGNOSIS_
    uint8_t ANSIapprovedVersion  = getField(addr, 2, 0, 3);
  #endif
 // uint8_t ECMAversion          = getField(addr, 2, 3, 3);
 // uint8_t ISOversion           = getField(addr, 2, 6, 2);
    uint8_t ResponseDataFormat   = getField(addr, 3, 0, 4);
    uint8_t HISUP                = getField(addr, 3, 4, 1);
    uint8_t NORMACA              = getField(addr, 3, 5, 1);
 // uint8_t AdditionalLength     = getField(addr, 4, 0, 8);
    uint8_t CmdQue               = getField(addr, 7, 1, 1);
    uint8_t Linked               = getField(addr, 7, 3, 1);

    char vendorID[9];
    memcpy(vendorID, addr+8, 8);
    vendorID[8]=0;

    char productID[17];
    memcpy(productID, addr+16, 16);
    productID[16]=0;

  #ifdef _USB_DIAGNOSIS_
    char productRevisionLevel[5];
    memcpy(productRevisionLevel, addr+32, 4);
    productRevisionLevel[4]=0;
  #endif

    printf("\nVendor ID:  %s", vendorID);
    printf("\nProduct ID: %s", productID);

  #ifdef _USB_DIAGNOSIS_
    printf("\nRevision:   %s", productRevisionLevel);

    // Book of Jan Axelson, "USB Mass Storage", page 140:
    // printf("\nVersion ANSI: %u  ECMA: %u  ISO: %u", ANSIapprovedVersion, ECMAversion, ISOversion);
    printf("\nVersion: %u (4: SPC-2, 5: SPC-3)", ANSIapprovedVersion);
  #endif

    // Jan Axelson, USB Mass Storage, page 140
    if (ResponseDataFormat == 2)
    {
        printf("\nResponse Data Format OK");
    }
    else
    {
        printf("\nResponse Data Format is not OK: %u (should be 2)", ResponseDataFormat);
    }

    printf("\nRemovable device type:            %s", RMB     ? "yes" : "no");
    printf("\nSupports hierarch. addr. support: %s", HISUP   ? "yes" : "no");
    printf("\nSupports normal ACA bit support:  %s", NORMACA ? "yes" : "no");
    printf("\nSupports linked commands:         %s", Linked  ? "yes" : "no");
    printf("\nSupports tagged command queuing:  %s", CmdQue  ? "yes" : "no");

    static const char* const PeripheralDeviceTypes[] =
    {
        "direct-access device (e.g., magnetic disk)",
        "sequential-access device (e.g., magnetic tape)",
        "printer device",
        "processor device",
        "write-once device",
        "CD/DVD device",
        "scanner device",
        "optical memory device (non-CD optical disk)",
        "medium Changer (e.g. jukeboxes)",
        "communications device",
        "defined by ASC IT8 (Graphic arts pre-press devices)",
        "defined by ASC IT8 (Graphic arts pre-press devices)",
        "Storage array controller device (e.g., RAID)",
        "Enclosure services device",
        "Simplified direct-access device (e.g., magnetic disk)",
        "Optical card reader/writer device",
        "Reserved for bridging expanders",
        "Object-based Storage Device",
        "Automation/Drive Interface",
        "Reserved",
        "Reserved",
        "Reduced block command (RBC) direct-access device",
        "Unknown or no device type"
    };
    printf("\n%s", PeripheralDeviceTypes[PeripheralDeviceType]);

    return productID;
}

/**
 *  장치 정보와 크기를 읽고 디스크로 등록하기
 *
 *  입력   : msd (usb_msd_t*) - USB 저장장치
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] FormatHDD() → testMSD()
 *  호출하는 곳 : FormatHDD()
 *  호출하는 함수 : printf(), usb_sendSCSICommand(), analyzeInquiry(), testDeviceReady(), htonl()
 */
void testMSD(usb_msd_t* msd)
{
    // start with correct endpoint toggles and reset interface
    msd->endpointOutMSD->toggle = msd->endpointInMSD->toggle = false;

/*    bool UFI =  msd->interface->descriptor.interfaceSubclass == 0x04;
    if (!UFI)
    {
    	usb_bulkReset(msd); // Reset Interface
    	Sleep(1);
    }
*/
   // send SCSI command "inquiry (opcode: 0x12)"
  #ifdef _USB_FUNCTION_DIAGNOSIS_
    textColor(LIGHT_BLUE);
    printf("\n\nSCSI: inquiry");
    textColor(TEXT);
  #endif

    char inquiryBuffer[36];
    if (usb_sendSCSICommand(msd, 0x12 /*SCSI opcode*/, 0 /*LBA*/, 36 /*Bytes In*/, inquiryBuffer, 0))
       analyzeInquiry(inquiryBuffer);
    else
        printf("\n\nInquiry failed.");


    // send SCSI command "test unit ready(6)"
    testDeviceReady(msd);

    // send SCSI command "read capacity(10)"
  #ifdef _USB_FUNCTION_DIAGNOSIS_
    textColor(LIGHT_BLUE);
    printf("\n\nSCSI: read capacity");
    textColor(TEXT);
  #endif

    uint32_t capacityBuffer[2];
    if (usb_sendSCSICommand(msd, 0x25 /*SCSI opcode*/, 0 /*LBA*/, 8 /*Bytes In*/, capacityBuffer, 0))
    {
        // MSB ... LSB
        capacityBuffer[0] = htonl(capacityBuffer[0]);
        capacityBuffer[1] = htonl(capacityBuffer[1]);

        msd->disk.size = (((uint64_t)capacityBuffer[0]) + 1) * ((uint64_t)capacityBuffer[1]);
        msd->disk.sectorSize = capacityBuffer[1];

        printf("\n\nCapacity: %q, Last LBA: %q, block size: %q\n", msd->disk.size, capacityBuffer[0], msd->disk.sectorSize);

        //msd->disk.sectorSize = msd->disk.size / 512;

        //deviceManager_analyzeDisk(&msd->disk);
    }
    else
        printf("\n\nRead Capacity failed.");
}


/**
 *  첫 번째 USB 디스크 읽기 (옛 하드 디스크 함수와 같은 모양)
 *
 *  입력   : bPrimary (BOOL) - 쓰지 않음
 *           bMaster (BOOL) - 쓰지 않음
 *           dwLBA (DWORD) - 시작 섹터
 *           iSectorCount (int) - 섹터 수
 *  출력   : pcBuffer (char*) - 읽은 데이터
 *  반환   : int - 성공하면 TRUE
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : usb_readSectors(), GetDisk()
 */
int ReadUSBSector( BOOL bPrimary, BOOL bMaster, DWORD dwLBA,int iSectorCount, char* pcBuffer )
{
	int result = usb_readSectors(dwLBA,pcBuffer,iSectorCount,GetDisk(0));
	if(result == 0)
		return TRUE;
	else
		return FALSE;
}

/**
 *  첫 번째 USB 디스크 쓰기 (옛 하드 디스크 함수와 같은 모양)
 *
 *  입력   : bPrimary (BOOL) - 쓰지 않음
 *           bMaster (BOOL) - 쓰지 않음
 *           dwLBA (DWORD) - 시작 섹터
 *           iSectorCount (int) - 섹터 수
 *           pcBuffer (char*) - 쓸 데이터
 *  반환   : int - 성공하면 TRUE
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : usb_writeSectors(), GetDisk(), BlockDev_DropCache()
 */
int WriteUSBSector( BOOL bPrimary, BOOL bMaster, DWORD dwLBA,int iSectorCount, char* pcBuffer )
{
	int result = usb_writeSectors(dwLBA,pcBuffer,iSectorCount,GetDisk(0));
	BlockDev_DropCache();
	if(result == 0)
		return TRUE;
	else
		return FALSE;
}

/**
 *  옛 하드 디스크 함수 표를 맞추기 위한 함수 (할 일 없음)
 *
 *  입력   : dwTotalSectorCount (DWORD) - 쓰지 않음
 *  반환   : BOOL - TRUE
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
BOOL InitializeUSBHDD( DWORD dwTotalSectorCount )
{
    return TRUE;
}

// Flash drives can answer "busy" for seconds in the middle of a write while they erase blocks
#define USB_MSD_IO_TIMEOUT 10000

/**
 *  장치 안의 캐시를 저장하게 하기 (안전하게 빼기 전)
 *
 *  입력   : disk (disk_t*) - 디스크
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → USB_MSD_Flush()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] ShowUSBInfo() → VFS_EjectUSB() → USB_MSD_Flush()
 *  호출하는 곳 : DebugLog_EmergencyFlushFromException(), VFS_EjectUSB()
 *  호출하는 함수 : usb_sendSCSICommand()
 */
BOOL USB_MSD_Flush(disk_t* disk)
{
    usb_msd_t* msd = disk->data;
    if (!msd || !msd->endpointInMSD || !msd->endpointOutMSD ||
        msd->interface->descriptor.interfaceSubclass != 0x06)
        return FALSE;
    msd->timeoutMs = USB_MSD_IO_TIMEOUT;
    bool ok = usb_sendSCSICommand(msd, 0x35, 0, 0, 0, 0);
    msd->timeoutMs = 0;
    return ok;
}

/**
 *  명령 하나로 보낼 섹터 수
 *
 *  기능   : 32KB, 64섹터까지로 한다. 바이트 수를 16비트로 넘기기 때문에 더 크면 넘친다
 *  입력   : secSize (uint32_t) - 섹터 크기
 *  반환   : uint32_t - 섹터 수
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] UsbReadSector() → usb_readSectors() → usb_readSectorsLocked() → usb_maxSectorsPerCommand()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll() → [USB_MSD] usb_readSectors() → usb_readSectorsLocked() → usb_maxSectorsPerCommand()
 *  호출하는 곳 : usb_readSectorsLocked(), usb_writeSectorsLocked()
 */
static uint32_t usb_maxSectorsPerCommand(uint32_t secSize)
{
    uint32_t sectors = 32768U / secSize;
    if (sectors == 0) sectors = 1;
    return (sectors > 64) ? 64 : sectors;
}

/**
 *  오류가 난 장치를 되돌리고 준비될 때까지 기다리기
 *
 *  기능   : 초기화 바로 뒤에 보낸 명령은 끊긴 명령의 나머지로 여겨질 수 있어 확인하며 기다린다
 *  입력   : msd (usb_msd_t*) - USB 저장장치
 *  반환   : bool - 다시 쓸 수 있으면 true
 *  콜스택 : 부트로더 → START → Main() → … → [gs_vstCommandTable] UsbReadSector() → usb_readSectors() → usb_readSectorsLocked() → usb_transferSectors() → usb_recoverMSD()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll() → [USB_MSD] usb_readSectors() → usb_readSectorsLocked() → usb_transferSectors() → usb_recoverMSD()
 *  호출하는 곳 : usb_transferSectors()
 *  호출하는 함수 : GetTickCount(), usb_resetRecoveryMSD(), usb_delayMs(), usb_sendSCSICommand(), DebugLog_Write()
 */
static bool usb_recoverMSD(usb_msd_t* msd)
{
    QWORD start = GetTickCount();
    QWORD limit = msd->failing ? 2000 : 20000;
    unsigned tries = 0;
    msd->timeoutMs = msd->failing ? 1000 : 2000;
    do
    {
        if ((tries++ % 5U) == 0U)
            usb_resetRecoveryMSD(msd);
        usb_delayMs(200);
        char sense[18];
        if (msd->interface->device->gone)
            break;
        if (usb_sendSCSICommand(msd, 0x00, 0, 0, 0, 0)) // TEST UNIT READY
        {
            DebugLog_Write("USBMSD", "RECOVERED tries=%u dt=%lums", tries, GetTickCount() - start);
            return true;
        }
        usb_sendSCSICommand(msd, 0x03, 0, 18, sense, 0); // REQUEST SENSE clears the error
    } while (GetTickCount() - start < limit);
    DebugLog_Write("USBMSD", "RECOVER_FAIL tries=%u dt=%lums", tries, GetTickCount() - start);
    return false;
}

/**
 *  섹터 읽기나 쓰기 명령 (오류가 나면 되돌리고 다시)
 *
 *  입력   : msd (usb_msd_t*) - USB 저장장치
 *           write (bool) - true면 쓰기
 *           lba (uint32_t) - 시작 섹터
 *           length (uint16_t) - 바이트 수
 *           buffer (void*) - 데이터
 *  출력   : buffer (void*) - 데이터
 *  반환   : bool - 성공하면 true
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] UsbReadSector() → usb_readSectors() → usb_readSectorsLocked() → usb_transferSectors()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll() → [USB_MSD] usb_readSectors() → usb_readSectorsLocked() → usb_transferSectors()
 *  호출하는 곳 : usb_readSectorsLocked(), usb_writeSectorsLocked()
 *  호출하는 함수 : GetTickCount(), DebugLog_IsKernelCrashed(), usb_recoverMSD(), DebugLog_Write(), usb_sendSCSICommand_out(), usb_sendSCSICommand()
 */
static bool usb_transferSectors(usb_msd_t* msd, bool write, uint32_t lba, uint16_t length, void* buffer)
{
    bool ok = false;
    QWORD start = GetTickCount();
    // The task that sent the last command died before its end. The drive still waits for the rest
    // and would take the next command for data.
    if (msd->busy && DebugLog_IsKernelCrashed())
        usb_recoverMSD(msd);
    msd->busy = true;
    for (unsigned attempt = 0; attempt < 3 && !ok; attempt++)
    {
        if (attempt > 0)
        {
            DebugLog_Write("USBMSD", "%s lba=%u len=%u try=%u", write ? "WRITE_RETRY" : "READ_RETRY", lba, length, attempt);
            if (!usb_recoverMSD(msd))
                break;
        }
        msd->timeoutMs = msd->failing ? 5000 : USB_MSD_IO_TIMEOUT;
        ok = write ? usb_sendSCSICommand_out(msd, 0x2A, lba, length, buffer, 0)
                   : usb_sendSCSICommand(msd, 0x28, lba, length, buffer, 0);
    }
    msd->busy = false;
    msd->timeoutMs = 0;
    msd->failing = !ok;
    if (ok && GetTickCount() - start >= 2000)
        DebugLog_Write("USBMSD", "SLOW %s lba=%u len=%u dt=%lums", write ? "write" : "read", lba, length, GetTickCount() - start);
    return ok;
}

/**
 *  섹터 읽기 (장치를 잡아 둔 상태에서)
 *
 *  입력   : sector (uint32_t) - 시작 섹터
 *           count (uint32_t) - 섹터 수
 *           device (disk_t*) - 디스크
 *           msd (usb_msd_t*) - USB 저장장치
 *  출력   : buffer (void*) - 읽은 데이터
 *  반환   : FS_ERROR - CE_GOOD이면 성공
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] UsbReadSector() → usb_readSectors() → usb_readSectorsLocked()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll() → [USB_MSD] usb_readSectors() → usb_readSectorsLocked()
 *  호출하는 곳 : usb_readSectors()
 *  호출하는 함수 : DebugLog_Write(), usb_maxSectorsPerCommand(), usb_transferSectors()
 */
static FS_ERROR usb_readSectorsLocked(uint32_t sector, void* buffer, uint32_t count, disk_t* device, usb_msd_t* msd)
{
    uint32_t secSize = (device->sectorSize != 0) ? (uint32_t)device->sectorSize : 512;
    uint64_t totalSectors = device->size / secSize;
    if (totalSectors > 0 && ((uint64_t)sector >= totalSectors || (uint64_t)count > totalSectors - sector))
    {
        DebugLog_Write("USBMSD", "READ_OOB lba=%u cnt=%u total=%lu", sector, count, totalSectors);
        return CE_BAD_SECTOR_READ;
    }

    uint8_t* p = (uint8_t*)buffer;
    uint32_t remain = count;
    uint32_t curLba = sector;
    uint32_t maxChunk = usb_maxSectorsPerCommand(secSize);

    while (remain > 0)
    {
        uint32_t chunk = (remain > maxChunk) ? maxChunk : remain;
        if (!usb_transferSectors(msd, false, curLba, (uint16_t)(chunk * secSize), p))
        {
            DebugLog_Write("USBMSD", "READ_FAIL lba=%u chunk=%u", curLba, chunk);
            return CE_BAD_SECTOR_READ;
        }
        p += chunk * secSize;
        curLba += chunk;
        remain -= chunk;
    }
    return CE_GOOD;
}

/**
 *  섹터 읽기
 *
 *  기능   : 읽는 동안 장치 구조체가 사라지지 않게 잡아 둔다
 *  입력   : sector (uint32_t) - 시작 섹터
 *           count (uint32_t) - 섹터 수
 *           device (disk_t*) - 디스크
 *  출력   : buffer (void*) - 읽은 데이터
 *  반환   : FS_ERROR - CE_GOOD이면 성공
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] UsbReadSector() → usb_readSectors()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll() → [USB_MSD] usb_readSectors()
 *  등록된 표 : USB_MSD
 *  호출하는 곳 : UsbReadSector2(), ReadUSBSector(), UsbReadSector(), usb_diskio_read()
 *  호출하는 함수 : usb_acquireDevicePtr(), usb_readSectorsLocked(), usb_releaseDevice()
 */
FS_ERROR usb_readSectors(uint32_t sector, void* buffer, uint32_t count, disk_t* device)
{
    if (!device || !device->data || !buffer || count == 0)
        return CE_BAD_SECTOR_READ;

    usb_msd_t* msd = device->data;
    usb_device_t* usbDevice = msd->interface->device;
    if (!usb_acquireDevicePtr(usbDevice)) // unplugged
        return CE_BAD_SECTOR_READ;
    FS_ERROR result = usb_readSectorsLocked(sector, buffer, count, device, msd);
    usb_releaseDevice(usbDevice);
    return result;
}

/**
 *  섹터 쓰기 (장치를 잡아 둔 상태에서)
 *
 *  입력   : sector (uint32_t) - 시작 섹터
 *           buffer (const void*) - 쓸 데이터
 *           count (uint32_t) - 섹터 수
 *           device (disk_t*) - 디스크
 *           msd (usb_msd_t*) - USB 저장장치
 *  반환   : FS_ERROR - CE_GOOD이면 성공
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] UsbWriteSector() → usb_writeSectors() → usb_writeSectorsLocked()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll() → [USB_MSD] usb_writeSectors() → usb_writeSectorsLocked()
 *  호출하는 곳 : usb_writeSectors()
 *  호출하는 함수 : DebugLog_Write(), usb_maxSectorsPerCommand(), usb_transferSectors()
 */
static FS_ERROR usb_writeSectorsLocked(uint32_t sector, const void* buffer, uint32_t count, disk_t* device, usb_msd_t* msd)
{
    uint32_t secSize = (device->sectorSize != 0) ? (uint32_t)device->sectorSize : 512;
    uint64_t totalSectors = device->size / secSize;
    if (totalSectors > 0 && ((uint64_t)sector >= totalSectors || (uint64_t)count > totalSectors - sector))
    {
        DebugLog_Write("USBMSD", "WRITE_OOB lba=%u cnt=%u total=%lu", sector, count, totalSectors);
        return CE_WRITE_ERROR;
    }

    const uint8_t* p = (const uint8_t*)buffer;
    uint32_t remain = count;
    uint32_t curLba = sector;
    uint32_t maxChunk = usb_maxSectorsPerCommand(secSize);

    while (remain > 0)
    {
        uint32_t chunk = (remain > maxChunk) ? maxChunk : remain;
        if (!usb_transferSectors(msd, true, curLba, (uint16_t)(chunk * secSize), (void*)p))
        {
            DebugLog_Write("USBMSD", "WRITE_FAIL lba=%u chunk=%u", curLba, chunk);
            return CE_WRITE_ERROR;
        }
        p += chunk * secSize;
        curLba += chunk;
        remain -= chunk;
    }
    return CE_GOOD;
}

/**
 *  섹터 쓰기
 *
 *  기능   : 쓰는 동안 장치 구조체가 사라지지 않게 잡아 둔다
 *  입력   : sector (uint32_t) - 시작 섹터
 *           buffer (const void*) - 쓸 데이터
 *           count (uint32_t) - 섹터 수
 *           device (disk_t*) - 디스크
 *  반환   : FS_ERROR - CE_GOOD이면 성공
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] UsbWriteSector() → usb_writeSectors()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll() → [USB_MSD] usb_writeSectors()
 *  등록된 표 : USB_MSD
 *  호출하는 곳 : WriteUSBSector(), UsbWriteSector(), usb_diskio_write()
 *  호출하는 함수 : usb_acquireDevicePtr(), usb_writeSectorsLocked(), usb_releaseDevice()
 */
FS_ERROR usb_writeSectors(uint32_t sector, const void* buffer, uint32_t count, disk_t* device)
{
    if (!device || !device->data || !buffer || count == 0)
        return CE_WRITE_ERROR;

    usb_msd_t* msd = device->data;
    usb_device_t* usbDevice = msd->interface->device;
    if (!usb_acquireDevicePtr(usbDevice)) // unplugged
        return CE_WRITE_ERROR;
    FS_ERROR result = usb_writeSectorsLocked(sector, buffer, count, device, msd);
    usb_releaseDevice(usbDevice);
    return result;
}

/**
 *  장치와 두 엔드포인트를 처음 상태로 되돌리기 (Reset Recovery)
 *
 *  입력   : msd (usb_msd_t*) - USB 저장장치
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → USB_MSD_Flush() → usb_sendSCSICommand() → checkSCSICommand() → usb_resetRecoveryMSD()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] FormatHDD() → testMSD() → usb_sendSCSICommand() → checkSCSICommand() → usb_resetRecoveryMSD()
 *  호출하는 곳 : checkSCSICommand(), usb_recoverMSD()
 *  호출하는 함수 : DebugLog_Write(), usb_bulkReset(), usb_clearFeatureHALT()
 */
static void usb_resetRecoveryMSD(usb_msd_t* msd)
{
    DebugLog_Write("USBMSD", "RESET_RECOVERY");
    // USB Mass Storage Bulk-Only Transport 5.3.4 Reset Recovery:
    // 1) Bulk-Only Mass Storage Reset, 2) Clear Feature HALT on Bulk-In, 3) Clear Feature HALT on Bulk-Out.
    // Do NOT call SET_CONFIGURATION here (reconfiguring endpoints breaks xHCI ring state).
    usb_bulkReset(msd);
    usb_clearFeatureHALT(msd->interface->device, msd->endpointInMSD);
    usb_clearFeatureHALT(msd->interface->device, msd->endpointOutMSD);
    msd->endpointOutMSD->toggle = false;
    msd->endpointInMSD->toggle = false;
}

/**
 *  오류의 자세한 이유(REQUEST SENSE) 출력
 *
 *  입력   : addr (const void*) - 받은 18바이트
 *  반환   : uint32_t - 오류 종류(Sense Key), 알 수 없으면 0xFFFFFFFF
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] FormatHDD() → testMSD() → testDeviceReady() → showResultsRequestSense()
 *  호출하는 곳 : testDeviceReady()
 *  호출하는 함수 : printf()
 */
static uint32_t showResultsRequestSense(const void* addr)
{
    uint32_t Valid        = getField(addr, 0, 7, 1); // byte 0, bit 7
    uint32_t ResponseCode = getField(addr, 0, 0, 7); // byte 0, bit 6:0
    uint32_t SenseKey     = getField(addr, 2, 0, 4); // byte 2, bit 3:0

    printf("\n\nResults of \"request sense\":\n");
    if (ResponseCode >= 0x70 && ResponseCode <= 0x73)
    {
        printf("Valid:\t\t");
        if (Valid == 0)
        {
            printf("Sense data are not SCSI compliant");
        }
        else
        {
            printf("Sense data are SCSI compliant");
        }
        printf("\nResponse Code:\t");
        switch (ResponseCode)
        {
            case 0x70:
                printf("Current errors, fixed format");
                break;
            case 0x71:
                printf("Deferred errors, fixed format");
                break;
            case 0x72:
                printf("Current error, descriptor format");
                break;
            case 0x73:
                printf("Deferred error, descriptor format");
                break;
            default:
                printf("No valid response code!");
                break;
        }

        static const char* const SenseKeys[] =
        {
            "No Sense",
            "Recovered Error - last command completed with some recovery action",
            "Not Ready - logical unit addressed cannot be accessed",
            "Medium Error - command terminated with a non-recovered error condition",
            "Hardware Error",
            "Illegal Request - illegal parameter in the command descriptor block",
            "Unit Attention - disc drive may have been reset.",
            "Data Protect - command read/write on a protected block",
            "Undefined",
            "Firmware Error",
            "Undefined",
            "Aborted Command - disc drive aborted the command",
            "Equal - SEARCH DATA command has satisfied an equal comparison",
            "Volume Overflow - buffered peripheral device has reached the end of medium partition",
            "Miscompare - source data did not match the data read from the medium",
            "Undefined"
        };
        printf("\nSense Key:\t%s", SenseKeys[SenseKey]);
        return SenseKey;
    }

    printf("No vaild response code!");
    return 0xFFFFFFFF;
}

/*
* Copyright (c) 2010-2017 The PrettyOS Project. All rights reserved.
*
* http://www.prettyos.de
*
* Redistribution and use in source and binary forms, with or without modification,
* are permitted provided that the following conditions are met:
*
* 1. Redistributions of source code must retain the above copyright notice,
*    this list of conditions and the following disclaimer.
*
* 2. Redistributions in binary form must reproduce the above copyright
*    notice, this list of conditions and the following disclaimer in the
*    documentation and/or other materials provided with the distribution.
*
* THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
* ``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED
* TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
* PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDERS OR
* CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
* EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
* PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS;
* OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
* WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR
* OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF
* ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
*/
