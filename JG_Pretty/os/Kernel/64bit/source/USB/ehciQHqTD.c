/*
*  license and disclaimer for the use of this source code as per statement below
*  Lizenz und Haftungsausschluss f?r die Verwendung dieses Sourcecodes siehe unten
*/
/**
 *  파일 : USB/ehciQHqTD.c
 *
 *  전체 기능 : EHCI의 전송 목록: 큐 머리(QH), 전송 조각(qTD), 등시 전송 조각(iTD)
 *    비동기 목록은 QH가 원으로 이어진 것이고, 빈 QH 하나를 늘 넣어 둔다. 항목을 뺄 때는 도어벨로 컨트롤러가 더 쓰지 않는지 확인한다
 *    주기 목록은 1024칸(1024ms)이고, 인터럽트 전송은 8칸마다 하나씩 보는 QH 사슬에, 등시 전송은 칸에 직접 넣는다
 *
 *  이 파일을 쓰는 곳 : USB/ehci.c
 */

#include "ehciQHqTD.h"
#include "ehci.h"
#include "usb_hc.h"
#include "../Utility.h"
#include "../DynamicMemory.h"
#include "../DebugLog.h"
/////////////////////
// Queue Head (QH) //
/////////////////////

/**
 *  큐 머리 채우기
 *
 *  입력   : horizPtr (uint32_t) - 다음 QH의 주소
 *           firstQTD (ehci_qtd_t*) - 첫 전송 조각
 *           H (uint8_t) - 1이면 목록의 처음을 나타내는 QH
 *           device (uint32_t) - 장치 주소
 *           endpoint (uint8_t) - 엔드포인트 번호
 *           packetSize (uint32_t) - 최대 패킷 크기
 *           s_mask (uint8_t) - 처리할 마이크로프레임 (인터럽트 전송에서만)
 *  출력   : head (ehci_qhd_t*) - 큐 머리
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_scheduleTransfer() → ehci_scheduleTransfer() → ehci_createQH()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_scheduleTransfer() → ehci_scheduleTransfer() → ehci_createQH()
 *  호출하는 곳 : ehci_initializeAsyncScheduler(), ehci_initializePeriodicList(), ehci_scheduleTransfer()
 *  호출하는 함수 : memset(), paging_getPhysAddr()
 */
void ehci_createQH(ehci_qhd_t* head, uint32_t horizPtr, ehci_qtd_t* firstQTD, uint8_t H, uint32_t device, uint8_t endpoint, uint32_t packetSize, uint8_t s_mask)
{
    memset(head, 0, sizeof(ehci_qhd_t));
                                                  // bit 31:5 Horizontal Link Pointer, bit 4:3 reserved,
    // [비트] 비트 2~1 = 다음 항목의 종류 (01 = QH)
    head->horizontalPointer     = horizPtr | 0x2; // bit 2:1  type:  00b iTD,   01b QH,   10b siTD,   11b FSTN
                                                  // bit 0    T-Bit: is set to zero
    head->deviceAddress         = device;         // The device address
    head->inactive              = 0;
    head->endpoint              = endpoint;       // endpoint 0 contains Device infos such as name
    head->endpointSpeed         = 2;              // 00b = full speed; 01b = low speed; 10b = high speed
    head->dataToggleControl     = 1;              // get the Data Toggle bit out of the included qTD
    head->H                     = H;              // mark a queue head as being the head of the reclaim list
    head->maxPacketLength       = packetSize;     // 64 byte for a control transfer to a high speed device
    head->controlEndpointFlag   = 0;              // only used if endpoint is a control endpoint and not high speed
    head->nakCountReload        = 0;              // this value is used by EHCI to reload the Nak Counter field. 0=ignores NAK counter.
    head->interruptScheduleMask = s_mask;         // 0 for async schedule, non-zero for periodic schedule
    head->splitCompletionMask   = 0;              // unused if not low/full speed && periodic schedule
    head->hubAddr               = 0;              // unused if high speed (Split transfer)
    head->portNumber            = 0;              // unused if high speed (Split transfer)
    head->mult                  = 1;              // 1-3 transaction per micro-frame, 0 means undefined results
    if (firstQTD == 0)
        head->qtd.next = 0x1;
    else
        head->qtd.next = paging_getPhysAddr(firstQTD);
}

/////////////////////////////////////////////
// Queue Element Transfer Descriptor (qTD) //
/////////////////////////////////////////////

/**
 *  빈 전송 조각 만들기
 *
 *  입력   : next (uintptr_t) - 다음 qTD의 주소, 끝이면 1
 *  반환   : ehci_qtd_t* - 전송 조각
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_outTransaction() → ehci_outTransaction() → ehci_createQTD_IO() → allocQTD()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_outTransaction() → ehci_outTransaction() → ehci_createQTD_IO() → allocQTD()
 *  호출하는 곳 : ehci_createQTD_SETUP(), ehci_createQTD_IO()
 *  호출하는 함수 : AllocateMemory(), memset(), paging_getPhysAddr()
 */
static ehci_qtd_t* allocQTD(uintptr_t next)
{
    ehci_qtd_t* td = (ehci_qtd_t*)AllocateMemory(sizeof(ehci_qtd_t)); // can be 32 byte alignment
    memset(td, 0, sizeof(ehci_qtd_t));

    if (next != 0x1)
        td->next = paging_getPhysAddr((void*)next);
    else
        td->next = 0x1;
    td->nextAlt            = 0x1;  // No alternate next, so T-Bit is set to 1
    td->token.status       = 0x80; // This will be filled by the Host Controller. Active bit set
    td->token.errorCounter = 0x3;  // 3 retries. The Host controller aborts if the error counter transitions from 1 to 0 and issues an error interrupt.
    td->token.currPage     = 0x0;  // Written by the Host Controller.
    td->token.interrupt    = 0x0;  // We want an interrupt after complete transfer, but not after each transaction

    return td;
}

/**
 *  전송 조각에 버퍼 연결하기 (4KB 단위로 다섯 칸)
 *
 *  입력   : td (ehci_qtd_t*) - 전송 조각
 *           buffer (void**) - 버퍼. NULL이면 새로 만든다
 *           size (size_t) - 바이트 수
 *  출력   : td (ehci_qtd_t*) - 전송 조각
 *           buffer (void**) - 버퍼. NULL이면 새로 만든다
 *  반환   : void* - 버퍼
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_outTransaction() → ehci_outTransaction() → ehci_createQTD_IO() → allocQTDbuffer()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_outTransaction() → ehci_outTransaction() → ehci_createQTD_IO() → allocQTDbuffer()
 *  호출하는 곳 : ehci_createQTD_SETUP(), ehci_createQTD_IO()
 *  호출하는 함수 : AllocateMemory(), memset(), paging_getPhysAddr()
 */
static void* allocQTDbuffer(ehci_qtd_t* td, void** buffer, size_t size)
{
    if (size == 0)
        return 0;

    if(*buffer == 0)
    {
        *buffer = AllocateMemory(size);
        memset(*buffer, 0, size);
    }

    // The first pointer has a byte offset, the others are 4 KiB page addresses
    uint32_t addr = (uint32_t)paging_getPhysAddr(*buffer);
    // [비트] 아래 12비트를 지워 4KB 단위의 주소로 만든다
    uint32_t page = addr & ~(EHCI_PAGE - 1);
    td->buffer0 = addr;
    td->buffer1 = page + 1 * EHCI_PAGE;
    td->buffer2 = page + 2 * EHCI_PAGE;
    td->buffer3 = page + 3 * EHCI_PAGE;
    td->buffer4 = page + 4 * EHCI_PAGE;

    return *buffer;
}

/**
 *  SETUP 조각 만들기 (요청 8바이트)
 *
 *  입력   : next (uintptr_t) - 다음 qTD의 주소, 끝이면 1
 *           toggle (bool) - 데이터 순서 (DATA0이면 false, DATA1이면 true)
 *           type (uint8_t) - 요청 종류
 *           req (uint8_t) - 요청 번호
 *           hiVal (uint8_t) - wValue의 위 바이트
 *           loVal (uint8_t) - wValue의 아래 바이트
 *           index (uint16_t) - wIndex
 *           length (uint16_t) - 데이터의 바이트 수
 *  출력   : buffer (void**) - 요청이 든 버퍼
 *  반환   : ehci_qtd_t* - 전송 조각
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbControlTransfer() → usb_controlIn() → usb_setupTransaction() → ehci_setupTransaction() → ehci_createQTD_SETUP()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbControl() → usb_controlSet() → usb_setupTransaction() → ehci_setupTransaction() → ehci_createQTD_SETUP()
 *  호출하는 곳 : ehci_setupTransaction()
 *  호출하는 함수 : allocQTD(), allocQTDbuffer()
 */
ehci_qtd_t* ehci_createQTD_SETUP(uintptr_t next, bool toggle, uint8_t type, uint8_t req, uint8_t hiVal, uint8_t loVal, uint16_t index, uint16_t length, void** buffer)
{
    ehci_qtd_t* td = allocQTD(next);

    td->token.pid        = USB_TT_SETUP; // SETUP = 2
    td->token.bytes      = 8;            // Setup stage transfer length is always 8
    td->token.dataToggle = toggle;       // Should be toggled every list entry

    usb_request_t* request = allocQTDbuffer(td, buffer, 8);
    request->type    = type;
    request->request = req;
    request->valueHi = hiVal;
    request->valueLo = loVal;
    request->index   = index;
    request->length  = length;

    return td;
}

/**
 *  받기나 보내기 조각 만들기
 *
 *  입력   : next (uintptr_t) - 다음 qTD의 주소, 끝이면 1
 *           direction (uint8_t) - 방향
 *           toggle (bool) - 데이터 순서 (DATA0이면 false, DATA1이면 true)
 *           tokenBytes (uint16_t) - 바이트 수
 *           buffer (void**) - 버퍼. NULL이면 새로 만든다
 *  출력   : buffer (void**) - 버퍼. NULL이면 새로 만든다
 *  반환   : ehci_qtd_t* - 전송 조각
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_outTransaction() → ehci_outTransaction() → ehci_createQTD_IO()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_outTransaction() → ehci_outTransaction() → ehci_createQTD_IO()
 *  호출하는 곳 : ehci_inTransaction(), ehci_outTransaction()
 *  호출하는 함수 : allocQTD(), allocQTDbuffer()
 */
ehci_qtd_t* ehci_createQTD_IO(uintptr_t next, uint8_t direction, bool toggle, uint16_t tokenBytes, void** buffer)
{
    ehci_qtd_t* td = allocQTD(next);

    td->token.pid        = direction;  // OUT = 0, IN = 1
    td->token.bytes      = tokenBytes; // dependent on transfer
    td->token.dataToggle = toggle;     // Should be toggled every list entry

    allocQTDbuffer(td, buffer, tokenBytes);

    return td;
}


////////////////////
// analysis tools //
////////////////////

/**
 *  전송 조각의 상태를 글로 출력
 *
 *  입력   : qTD (const ehci_qtd_t*) - 전송 조각
 *  반환   : uint8_t - 상태 값
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : printf()
 */
uint8_t ehci_showStatusbyteQTD(const ehci_qtd_t* qTD)
{
    if (qTD->token.status != 0x00)
    {
        // [비트] 상태 비트마다 이름을 출력한다
        if (qTD->token.status & BIT(6))
        {
            printf("\nHalted - serious error at the device/endpoint");
            printf("\nError Counter: %u", qTD->token.errorCounter);
        }
        // [비트] 비트 5 = 버퍼를 제때 채우거나 비우지 못했다
        if (qTD->token.status & BIT(5)) { printf("\nData Buffer Error (overrun or underrun)"); }
        // [비트] 비트 4 = 장치가 정해진 것보다 많이 보냈다
        if (qTD->token.status & BIT(4)) { printf("\nBabble - fatal error leads to Halted"); }
        if (qTD->token.status & BIT(3)) { printf("\nTransaction Err - no valid response, e.g. Timeout, CRC, Bad PID, etc."); }
        if (qTD->token.status & BIT(2)) { printf("\nMissed Micro-Frame"); }

      //#ifdef _EHCI_DIAGNOSIS_
       // [비트] 비트 7 = 아직 진행 중
       if (qTD->token.status & BIT(7)) { printf("\nActive - HC transactions enabled"); }
        if (qTD->token.status & BIT(1)) { printf("\nDo Complete Split"); }
        if (qTD->token.status & BIT(0)) { printf("\nDo Ping"); }
      //#endif

     }
    return qTD->token.status;
}

/**
 *  남은 NAK 횟수
 *
 *  입력   : qh (const ehci_qhd_t*) - 큐 머리
 *  반환   : uint8_t - 횟수
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
uint8_t ehci_getNakCounter(const ehci_qhd_t* qh)
{
    // [비트] 비트 4~1에 들어 있다
    return (qh->qtd.nextAlt & 0x1E)>>1;
}

///////////////////////////
// Asynchronous schedule //
///////////////////////////

/**
 *  비동기 목록 켜기
 *
 *  입력   : e (ehci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_scheduleTransfer() → ehci_scheduleTransfer() → ehci_addToAsyncScheduler() → enableAsyncScheduler()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_scheduleTransfer() → ehci_scheduleTransfer() → ehci_addToAsyncScheduler() → enableAsyncScheduler()
 *  호출하는 곳 : ehci_initializeAsyncScheduler(), ehci_addToAsyncScheduler()
 *  호출하는 함수 : usb_delayMs()
 */
static void enableAsyncScheduler(ehci_t* e)
{
    // [비트] 비동기 목록 비트를 켠다
    e->OpRegs->USBCMD |= CMD_ASYNCH_ENABLE;

    // [비트] 정말 켜질 때까지 기다린다
    EHCI_WAIT(e->OpRegs->USBSTS & STS_ASYNC_ENABLED, 20); // wait until it is really on
}

/**
 *  비동기 목록 만들기 (빈 QH 하나)
 *
 *  입력   : e (ehci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_EHCI] ehci_pollDisk() → ehci_start() → ehci_initializeAsyncScheduler()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → [USB_EHCI] ehci_pollDisk() → ehci_start() → ehci_initializeAsyncScheduler()
 *  호출하는 곳 : ehci_start()
 *  호출하는 함수 : AllocateMemory(), memset(), ehci_createQH(), paging_getPhysAddr(), enableAsyncScheduler()
 */
void ehci_initializeAsyncScheduler(ehci_t* e)
{
    if (!e->idleQH)
    {
        e->idleQH = AllocateMemory(sizeof(ehci_qhd_t));
    }
    if (!e->stopQTD)
    {
        ehci_qtd_t* stop = AllocateMemory(sizeof(ehci_qtd_t));
        memset(stop, 0, sizeof(ehci_qtd_t)); // not active
        stop->next = stop->nextAlt = 0x1;
        e->stopQTD = stop;
    }
    ehci_createQH(e->idleQH, paging_getPhysAddr(e->idleQH), 0, 1, 0, 0, 0, 0);
    e->OpRegs->ASYNCLISTADDR = paging_getPhysAddr(e->idleQH);
    enableAsyncScheduler(e);
}

/**
 *  전송이 끝났는가 (모두 끝남, 멈춤, 짧은 패킷으로 일찍 끝남)
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *  반환   : bool - 끝났으면 true
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_scheduleTransfer() → ehci_scheduleTransfer() → ehci_addToAsyncScheduler() → ehci_transferFinished()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_scheduleTransfer() → ehci_scheduleTransfer() → ehci_addToAsyncScheduler() → ehci_transferFinished()
 *  호출하는 곳 : ehci_addToAsyncScheduler()
 */
static bool ehci_transferFinished(usb_transfer_t* transfer)
{
    element* elem;
    for (elem = transfer->transactions.head; elem != 0; elem = elem->next)
    {
        usb_transaction_t* uT = elem->data;
        // [비트] 컨트롤러가 바꾸는 값이라 메모리에서 새로 읽는다
        ehci_qtdToken_t token = *(volatile ehci_qtdToken_t*)&((ehci_transaction_t*)uT->data)->qTD->token;
        // [비트] 비트 7 = 아직 진행 중
        if (token.status & BIT(7))
            return false;
        // [비트] 비트 6 = 멈춤
        if (token.status & BIT(6))
            return true;
        if (uT->type == USB_TT_IN && token.bytes > 0)
        {
            if (transfer->type != USB_CONTROL || elem == transfer->transactions.tail)
                return true;
            uT = transfer->transactions.tail->data; // continues with the status stage
            // [비트] 컨트롤러가 바꾸는 값이라 메모리에서 새로 읽는다
            token = *(volatile ehci_qtdToken_t*)&((ehci_transaction_t*)uT->data)->qTD->token;
            return !(token.status & BIT(7));
        }
    }
    return true;
}

/**
 *  장치나 그 장치가 꽂힌 포트가 빠졌는가
 *
 *  입력   : e (ehci_t*) - 컨트롤러
 *           transfer (usb_transfer_t*) - 전송
 *  반환   : bool - 빠졌으면 true
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_scheduleTransfer() → ehci_scheduleTransfer() → ehci_addToAsyncScheduler() → ehci_unplugged()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_scheduleTransfer() → ehci_scheduleTransfer() → ehci_addToAsyncScheduler() → ehci_unplugged()
 *  호출하는 곳 : ehci_addToAsyncScheduler(), ehci_addToPeriodicScheduler()
 */
static bool ehci_unplugged(ehci_t* e, usb_transfer_t* transfer)
{
    if (transfer->device->gone)
        return true;
    uint8_t j;
    for (j = 0; j < e->hc.rootPortCount; j++)
        if (e->hc.ports.data[j] == transfer->device->port->data)
            // [비트] 꽂힘 비트가 0이면 빠진 것이다
            return !(e->OpRegs->PORTSC[j] & PSTS_CONNECTED);
    return false;
}

/**
 *  목록에서 뺀 항목을 컨트롤러가 더 쓰지 않을 때까지 기다리기
 *
 *  입력   : e (ehci_t*) - 컨트롤러
 *  반환   : bool - 답이 오면 true, 시간이 넘으면 false
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_scheduleTransfer() → ehci_scheduleTransfer() → ehci_addToAsyncScheduler() → ehci_ringDoorbell()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_scheduleTransfer() → ehci_scheduleTransfer() → ehci_addToAsyncScheduler() → ehci_ringDoorbell()
 *  호출하는 곳 : ehci_addToAsyncScheduler()
 *  호출하는 함수 : usb_delayMs()
 */
static bool ehci_ringDoorbell(ehci_t* e)
{
    e->OpRegs->USBSTS = STS_ASYNC_INT;
    e->USBasyncIntPending = true;
    // [비트] 도어벨 비트를 켠다
    e->OpRegs->USBCMD |= CMD_ASYNCH_INT_DOORBELL;

    uint32_t loops;
    for (loops = 0; loops < 2100; loops++) // the IRQ clears the flag, or we see the status bit here
    {
        uint32_t sts = e->OpRegs->USBSTS;
        // [비트] 인터럽트 함수가 처리했거나, 답이 왔거나, 컨트롤러가 멈췄으면 끝
        if (!e->USBasyncIntPending || (sts & (STS_ASYNC_INT | STS_HCHALTED)))
        {
            // [비트] 답 표시는 1을 쓰면 지워진다
            if (sts & STS_ASYNC_INT)
                e->OpRegs->USBSTS = STS_ASYNC_INT;
            e->USBasyncIntPending = false;
            return true;
        }
        if (loops >= 2000)
            usb_delayMs(1);
    }
    return false;
}

/**
 *  전송을 비동기 목록에 넣고 끝날 때까지 기다린 뒤 빼기
 *
 *  입력   : e (ehci_t*) - 컨트롤러
 *           transfer (usb_transfer_t*) - 전송
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_scheduleTransfer() → ehci_scheduleTransfer() → ehci_addToAsyncScheduler()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_scheduleTransfer() → ehci_scheduleTransfer() → ehci_addToAsyncScheduler()
 *  호출하는 곳 : ehci_scheduleTransfer()
 *  호출하는 함수 : usb_lock(), enableAsyncScheduler(), paging_getPhysAddr(), usb_unlock(), GetTickCount(), ehci_transferFinished(), ehci_unplugged(), DebugLog_Write(), usb_delayMs(), ehci_ringDoorbell()
 */
void ehci_addToAsyncScheduler(ehci_t* e, usb_transfer_t* transfer)
{
    ehci_qhd_t* qh = transfer->data;

    // The lock only covers the ring, so transfers of different endpoints run in parallel
    usb_lock(&e->lock);
    // [비트] 목록이 꺼져 있으면 켠다
    if (!(e->OpRegs->USBSTS & STS_ASYNC_ENABLED))
        enableAsyncScheduler(e); // Start async scheduler, when it is not running
    qh->horizontalPointer = e->idleQH->horizontalPointer;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    // [비트] 비트 2~1 = 01: 다음 항목이 QH다
    e->idleQH->horizontalPointer = paging_getPhysAddr(qh) | BIT(1);
    usb_unlock(&e->lock);

    QWORD timeoutMs = transfer->timeoutMs ? transfer->timeoutMs : 5000;
    QWORD start = GetTickCount();
    uint32_t loops = 0;
    while (!ehci_transferFinished(transfer))
    {
        if (ehci_unplugged(e, transfer))
            break;
        if (GetTickCount() - start >= timeoutMs || loops >= 2000 + timeoutMs)
        {
            if (timeoutMs >= 1000)
                DebugLog_Write("EHCI", "XFER_TIMEOUT dev=%u ep=%u type=%u", (unsigned)transfer->device->num,
                               (unsigned)transfer->endpoint->address, (unsigned)transfer->type);
            break;
        }
        if (loops++ >= 2000)
            usb_delayMs(1);
        else
            __asm__ volatile("pause");
    }

    usb_lock(&e->lock);
    ehci_qhd_t* prev = e->idleQH;
    uint32_t link = paging_getPhysAddr(qh);
    // [비트] 아래 5비트는 종류 표시라 지우고 주소만 비교한다
    while ((prev->horizontalPointer & ~0x1FU) != link &&
           (prev->horizontalPointer & ~0x1FU) != (uint32_t)paging_getPhysAddr(e->idleQH))
        prev = (ehci_qhd_t*)(uintptr_t)(prev->horizontalPointer & ~0x1FU);
    if ((prev->horizontalPointer & ~0x1FU) == link)
        prev->horizontalPointer = qh->horizontalPointer;
    bool released = ehci_ringDoorbell(e);
    usb_unlock(&e->lock);

    if (!released)
    {
        DebugLog_Write("EHCI", "DOORBELL_TIMEOUT sts=0x%X", e->OpRegs->USBSTS);
        transfer->data = 0; // see ehci_destructTransfer
    }
}


///////////////////
// Periodic List //
///////////////////

// The periodic frame list is a 4K-page aligned array of Frame List Link pointers. Software must support all possible lenghths: 256, 512, or 1024 elements.
// The programmability of the periodic frame list is exported to system software via the HCCPARAMS register.
// If non-programmable, the length is 1024 elements.
// Programming the number of elements is done by writing the appropriate value into Frame List Size field in the USBCMD register.

// Interrupt Transfers
// System software sets a bit in a QH's S-Mask to indicate which micro-frame with-in a 1 millisecond period a transaction should be executed
// for the QH. Software must ensure that all QH in the periodic schedule have S-Mask set to a non-zero value.

/**
 *  주기 목록 켜기
 *
 *  입력   : e (ehci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_scheduleTransfer() → ehci_scheduleTransfer() → ehci_addToPeriodicScheduler() → enablePeriodicList()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_scheduleTransfer() → ehci_scheduleTransfer() → ehci_addToPeriodicScheduler() → enablePeriodicList()
 *  호출하는 곳 : ehci_addToPeriodicScheduler()
 *  호출하는 함수 : usb_delayMs()
 */
static void enablePeriodicList(ehci_t* e)
{
    // [비트] 주기 목록 비트를 켠다
    e->OpRegs->USBCMD |= CMD_PERIODIC_ENABLE;
    // [비트] 정말 켜질 때까지 기다린다
    EHCI_WAIT(e->OpRegs->USBSTS & STS_PERIODIC_ENABLED, 20); // wait until it is really on
}

/**
 *  주기 목록 칸의 기본값: 8칸마다 하나는 인터럽트 QH, 나머지는 빈 칸
 *
 *  입력   : e (ehci_t*) - 컨트롤러
 *           index (uint32_t) - 칸 번호
 *  반환   : uint32_t - 칸에 넣을 값
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_scheduleTransfer() → ehci_scheduleTransfer() → ehci_addToPeriodicScheduler() → periodicIdleEntry()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_scheduleTransfer() → ehci_scheduleTransfer() → ehci_addToPeriodicScheduler() → periodicIdleEntry()
 *  호출하는 곳 : ehci_initializePeriodicList(), ehci_addToPeriodicScheduler()
 *  호출하는 함수 : paging_getPhysAddr()
 */
static uint32_t periodicIdleEntry(ehci_t* e, uint32_t index)
{
    // [비트] 비트 2~1 = 01: QH, 비트 0 = 1이면 빈 칸
    return (index % 8 == 4) ? (uint32_t)(paging_getPhysAddr(e->intQH) | BIT(1)) : 0x1;
}

/**
 *  인터럽트 QH 사슬에 넣기
 *
 *  입력   : e (ehci_t*) - 컨트롤러
 *           qh (ehci_qhd_t*) - 큐 머리
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_scheduleTransfer() → ehci_scheduleTransfer() → ehci_addToPeriodicScheduler() → ehci_addInterruptQH()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_scheduleTransfer() → ehci_scheduleTransfer() → ehci_addToPeriodicScheduler() → ehci_addInterruptQH()
 *  호출하는 곳 : ehci_addToPeriodicScheduler()
 *  호출하는 함수 : usb_lock(), paging_getPhysAddr(), usb_unlock()
 */
static void ehci_addInterruptQH(ehci_t* e, ehci_qhd_t* qh)
{
    usb_lock(&e->lock);
    qh->horizontalPointer = e->intQH->horizontalPointer;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    // [비트] 비트 2~1 = 01: 다음 항목이 QH다
    e->intQH->horizontalPointer = paging_getPhysAddr(qh) | BIT(1);
    usb_unlock(&e->lock);
}

/**
 *  인터럽트 QH 사슬에서 빼기
 *
 *  입력   : e (ehci_t*) - 컨트롤러
 *           qh (ehci_qhd_t*) - 큐 머리
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_destructTransfer() → ehci_destructTransfer() → ehci_removeInterruptQH()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_destructTransfer() → ehci_destructTransfer() → ehci_removeInterruptQH()
 *  호출하는 곳 : ehci_destructTransfer()
 *  호출하는 함수 : usb_lock(), paging_getPhysAddr(), usb_unlock(), usb_delayMs()
 */
void ehci_removeInterruptQH(ehci_t* e, ehci_qhd_t* qh)
{
    if (!qh || !e->intQH)
        return;
    usb_lock(&e->lock);
    ehci_qhd_t* prev = e->intQH;
    uint32_t link = paging_getPhysAddr(qh);
    // [비트] 비트 0이 1이면 사슬의 끝이다
    while (!(prev->horizontalPointer & BIT(0)))
    {
        // [비트] 아래 5비트는 종류 표시라 지우고 주소만 비교한다
        if ((prev->horizontalPointer & ~0x1FU) == link)
        {
            prev->horizontalPointer = qh->horizontalPointer;
            break;
        }
        // [비트] 아래 5비트를 지운 다음 QH의 주소
        prev = (ehci_qhd_t*)(uintptr_t)(prev->horizontalPointer & ~0x1FU);
    }
    usb_unlock(&e->lock);
    usb_delayMs(2); // the controller may still work on the current frame
}

/*
static void disablePeriodicList(ehci_t* e)
{
    e->OpRegs->USBCMD &= ~CMD_PERIODIC_ENABLE;
    WAIT_FOR_CONDITION(!(e->OpRegs->USBSTS & STS_PERIODIC_ENABLED), 7, 100, "\nTimeout Error - STS_PERIODIC_ENABLED still set!"); // wait until it is really off
}
*/

/**
 *  주기 목록 만들기 (1024칸)
 *
 *  입력   : e (ehci_t*) - 컨트롤러
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) usb_pollInterruptTransfers() → usb_pollTransfer() → [USB_EHCI] ehci_pollDisk() → ehci_start() → ehci_startHC() → ehci_initializePeriodicList()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → [USB_EHCI] ehci_pollDisk() → ehci_start() → ehci_startHC() → ehci_initializePeriodicList()
 *  호출하는 곳 : ehci_startHC()
 *  호출하는 함수 : usb_allocAligned(), AllocateMemory(), ehci_createQH(), periodicIdleEntry(), paging_getPhysAddr()
 */
void ehci_initializePeriodicList(ehci_t* e)
{
    // [비트] 비트 3~2 = 목록의 크기 (00 = 1024칸)
    e->OpRegs->USBCMD = (e->OpRegs->USBCMD & CMD_FRAMELIST_SIZE) | CMD_FRAMELIST_1024;  // bit 3-2: framelistsize, default: 1024
    if (!e->periodicList) // kept when the controller is restarted
    {
        e->periodicList = usb_allocAligned(sizeof(uint32_t)*1024, EHCI_PAGE);
        e->intQH = AllocateMemory(sizeof(ehci_qhd_t));
    }
    ehci_createQH(e->intQH, BIT(0), 0, 0, 0, 0, 0, BIT(7)); // stays empty, only links the others

    uint32_t index;
    for (index = 0; index < 1024; index++)
        e->periodicList[index] = periodicIdleEntry(e, index);

    e->OpRegs->PERIODICLISTBASE = paging_getPhysAddr(e->periodicList);
}

/**
 *  인터럽트나 등시 전송을 주기 목록에 넣기
 *
 *  기능   : 등시 전송은 지금 위치에서 떨어진 칸에 넣고, 끝날 때까지 기다린 뒤 칸을 되돌린다
 *  입력   : e (ehci_t*) - 컨트롤러
 *           transfer (usb_transfer_t*) - 전송
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_scheduleTransfer() → ehci_scheduleTransfer() → ehci_addToPeriodicScheduler()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_scheduleTransfer() → ehci_scheduleTransfer() → ehci_addToPeriodicScheduler()
 *  호출하는 곳 : ehci_scheduleTransfer()
 *  호출하는 함수 : enablePeriodicList(), ehci_addInterruptQH(), paging_getPhysAddr(), ehci_unplugged(), usb_delayMs(), printf(), periodicIdleEntry()
 */
void ehci_addToPeriodicScheduler(ehci_t* e, usb_transfer_t* transfer)
{
    // serial_log(SER_LOG_EHCI_ITD,"\n\n\nAdd to periodic list: ep: %u mps: %u interval: %u packetsize: %u", transfer->endpoint->address, transfer->endpoint->mps, transfer->endpoint->interval, transfer->packetSize);

    // ehci_show_iTD((ehci_iTD_t*)transfer->data);

    // [비트] 목록이 꺼져 있으면 켠다
    if (!(e->OpRegs->USBSTS & STS_PERIODIC_ENABLED)) //Enable periodic list, when it is not running
    {
        enablePeriodicList(e);
    }

    uint16_t index = 0;

    if (transfer->type == USB_INTERRUPT)
    {
        // Stays linked: ehci_pollTransfer() re-arms it, ehci_destructTransfer() removes it
        ehci_addInterruptQH(e, transfer->data);
    }
    else if (transfer->type == USB_ISOCHRONOUS)
    {
        //serial_log(SER_LOG_EHCI_ITD, "\nslots at periodic list:");
        //serial_log(SER_LOG_EHCI_ITD, "\n-----------------------\n");

        ehci_iTDchainTransfer_t* ehci_iTDchainTransfer = (ehci_iTDchainTransfer_t*)transfer->data;
        if (!ehci_iTDchainTransfer->veryLast_iTD) // out of memory
            return;
        ehci_iTD_t* headOfiTDchain = ehci_iTDchainTransfer->iTD;
        uint16_t chainCounter = 0;

        uint16_t iTD_distance = 1020/ehci_iTDchainTransfer->numChain;

        uint16_t sidesteps = 0;
        // [비트] 비트 12~3 = 지금 칸 번호 (비트 2~0은 마이크로프레임)
        uint16_t frame = (e->OpRegs->FRINDEX & 0x1FF8) >>3;

        index = frame + 10; // which value is the optimum distance behind FRINDEX? Goal: keep first iTD chain at first place to be served!
        while (index < frame+1024)
        {
            if ((e->periodicList[index%1024] == 0x1) &&
               // [비트] 지금 처리 중인 칸 둘레를 피한다
               ((index%1024 > ((((e->OpRegs->FRINDEX & 0x1FF8)>>3) + e->isochronousSchedulingThreshold)%1024)) ||
               ( index%1024 < ((((e->OpRegs->FRINDEX & 0x1FF8)>>3) - e->isochronousSchedulingThreshold)%1024))))
            {
                // current iTD chain
                // [비트] 비트 2~1 = 00: iTD
                e->periodicList[index%1024] = paging_getPhysAddr(headOfiTDchain) | 0x0; // iTD: 00b siTD: 10 FSTN: 11b (bit 2:1 !!!)
                //serial_log(SER_LOG_EHCI_ITD, "\ni: %u\tframe: %u: addr: %X", chainCounter, index%1024, headOfiTDchain);

                // prepare next iTD chain
                headOfiTDchain += ehci_iTDchainTransfer->times;
                chainCounter++;

                if (chainCounter >= ehci_iTDchainTransfer->numChain)
                {
                    break;
                }

                index += iTD_distance;
            }
            else
            {
                index++;
                sidesteps++;
            }
        }

        // [비트] 비트 12~3 = 지금 칸 번호
        uint16_t startFrame = (e->OpRegs->FRINDEX & 0x1FF8) >>3;
        uint32_t timeout = transfer->timeoutMs ? transfer->timeoutMs : 1100; // the list takes 1024 ms
        uint32_t startTimeout = timeout;

        while ((ehci_iTDchainTransfer->veryLast_iTD->tsc[7].status_Active != 0) && (timeout > 0) &&
               !ehci_unplugged(e, transfer))
        {
            timeout--;
            usb_delayMs(1);
        }

        // [비트] 비트 12~3 = 지금 칸 번호
        uint16_t endFrame = (e->OpRegs->FRINDEX & 0x1FF8) >>3;
        printf( "\n\n>>> FRINDEX - PRESTART: %u  START: %u  END: %u  sidesteps: %u <<<", frame, startFrame, endFrame, sidesteps);

        uint16_t deltaFrame = 0;
        if (endFrame > startFrame)
        {
            deltaFrame = endFrame - startFrame;
        }
        else
        {
            deltaFrame = (endFrame + 1024) - startFrame;
        }

        if(deltaFrame > 0)
        {
        	printf( "\nDELTA FRAMES: %u    ===> iTD per frame: %u <===", deltaFrame, ehci_iTDchainTransfer->numChain * ehci_iTDchainTransfer->times/deltaFrame);
        }
        else
        {
        	printf( "\nDELTA FRAMES: %u    ===> iTD per frame: n/a <===", deltaFrame);
        }

        // check timeout
        printf( "\nEHCI Periodic Scheduler: Timeout = %u. Start timeout counter was: %u", timeout, startTimeout);
        printf( "\nlast iTD active Bit: %u nextLP: %X",
                                      ehci_iTDchainTransfer->veryLast_iTD->tsc[7].status_Active, ehci_iTDchainTransfer->veryLast_iTD->nextLP);

        // reset periodic list
        for (index=0; index < 1024; index++)
        {
            e->periodicList[index] = periodicIdleEntry(e, index);
        }
        usb_delayMs(2); // the controller may still work on the current frame
    }
}

/**
 *  등시 전송 조각 하나 채우기 (1ms, 마이크로프레임 8개)
 *
 *  입력   : e (ehci_t*) - 컨트롤러
 *           devNum (uint8_t) - 장치 주소
 *           epAddr (uint8_t) - 엔드포인트 번호
 *           packetSize (uint16_t) - 최대 패킷 크기
 *           virtBuffer0 (void*) - 버퍼
 *  출력   : iTD (ehci_iTD_t*) - 전송 조각
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → ehci_setupTransfer() → ehci_createiTDchain() → ehci_createiTD()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_constructTransfer() → ehci_setupTransfer() → ehci_createiTDchain() → ehci_createiTD()
 *  호출하는 곳 : ehci_createiTDchain()
 *  호출하는 함수 : memset(), paging_getPhysAddr()
 */
void ehci_createiTD(ehci_t* e, ehci_iTD_t* iTD, uint8_t devNum, uint8_t epAddr, uint16_t packetSize, void* virtBuffer0)
{
    //static uint16_t counter = 0;
    //serial_log(SER_LOG_EHCI_ITD, "\nehci_createiTD[ %u ] at %X: devNum=%u ep=%u packetSize=%u virtBuffer=%X", counter, iTD, devNum, epAddr, packetSize, virtBuffer0);
    //counter++;

    memset(iTD, 0, sizeof(ehci_iTD_t));
    iTD->nextLP = 0x01; // 1= Link Pointer field is not valid. bit 2:1 : 0x00 = iTD

    uint32_t totLength = 0; // bytes to be transferred by all transactions

    uint8_t i;
    for (i=0; i<8; i++)
    {
        iTD->tsc[i].transactionLength = 3072;   // min(transfer->packetSize, 3072); // max value: 0xC00 (3*1024=3072)
        iTD->tsc[i].status_Active = 1;          // to be done by periodic list
        iTD->tsc[i].IOC = 0;                    // iTD chain, only last iTD will get IOC=1

        // TODO: calculate PG+Offset for all buffers
        iTD->tsc[i].PageSelect        = totLength / EHCI_PAGE; // 0-6 (bufferPtr)
        iTD->tsc[i].transactionOffset = totLength % EHCI_PAGE; // This field is concatenated onto the buffer page pointer
        totLength += iTD->tsc[i].transactionLength;
        //serial_log(SER_LOG_EHCI_ITD, "\ni=%u, PG=%u, offset=%u", i, iTD->tsc[i].PageSelect, iTD->tsc[i].transactionOffset);
    }

    //serial_log(SER_LOG_EHCI_ITD, "\n");

    for (i=0; i<7; i++)
    {
        iTD->buffer[i] = paging_getPhysAddr((void*)((uintptr_t)virtBuffer0 + (i * EHCI_PAGE)));
        iTD->extend[i] = 0;
        //serial_log(SER_LOG_EHCI_ITD, "\niTD->buffer[%u]=%X", i, iTD->buffer[i]);
    }
    //serial_log(SER_LOG_EHCI_ITD, "\n");

    // [비트] 비트 11~8 = 엔드포인트 번호, 비트 6~0 = 장치 주소
    iTD->buffer[0] |= epAddr << 8 | devNum;
    // [비트] 비트 10~0 = 최대 패킷 크기
    iTD->buffer[1] |= min(packetSize, 1024); // "Software should not set a value larger than 1024"
    // [비트] 비트 1~0 = 마이크로프레임마다 보내는 수 (3)
    iTD->buffer[2] |= 3; // number of transactions to be issued for this endpoint per micro-frame (125us)
}

/**
 *  등시 전송 조각을 필요한 만큼 만들어 잇기
 *
 *  입력   : transfer (usb_transfer_t*) - 전송
 *           iTDchainTransfer (ehci_iTDchainTransfer_t*) - 등시 전송
 *  출력   : iTDchainTransfer (ehci_iTDchainTransfer_t*) - 등시 전송
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → ehci_setupTransfer() → ehci_createiTDchain()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_constructTransfer() → ehci_setupTransfer() → ehci_createiTDchain()
 *  호출하는 곳 : ehci_setupTransfer()
 *  호출하는 함수 : AllocateMemory(), memset(), ehci_createiTD(), paging_getPhysAddr()
 */
void ehci_createiTDchain(usb_transfer_t* transfer, ehci_iTDchainTransfer_t* iTDchainTransfer)
{
    ehci_t* e = (ehci_t*)((hc_port_t*)transfer->device->port->data)->hc;
    ehci_iTD_t* current_iTD = iTDchainTransfer->iTD;

    ehci_iTD_t* old_iTD = 0;

    // Page aligned inside a larger block; the block itself is what gets freed later
    size_t dataSize = (size_t)iTDchainTransfer->numChain * iTDchainTransfer->times * EHCI_ITD_BUFFER;
    iTDchainTransfer->iTDblock = AllocateMemory(dataSize + EHCI_PAGE);
    if (!iTDchainTransfer->iTDblock)
        return;
    memset(iTDchainTransfer->iTDblock, 0, dataSize + EHCI_PAGE);
    iTDchainTransfer->iTDvirtBuffer0 = (void*)(((uintptr_t)iTDchainTransfer->iTDblock + EHCI_PAGE - 1) &
                                               // [비트] 4096의 배수로 올린다
                                               ~(uintptr_t)(EHCI_PAGE - 1));

    uint16_t k=0;
    for (k=0; k<iTDchainTransfer->numChain; k++)
    {
    	uint16_t j=0;
        for (j=0; j<iTDchainTransfer->times; j++)
        {
            void* virtBuffer0 = iTDchainTransfer->iTDvirtBuffer0 + ((k * iTDchainTransfer->times + j ) * EHCI_ITD_BUFFER);
            ehci_createiTD(e, current_iTD, transfer->device->num, transfer->endpoint->address, transfer->packetSize, virtBuffer0);

            old_iTD = current_iTD;
            current_iTD++;

            if (j == (iTDchainTransfer->times-1))
            {
                old_iTD->nextLP = 1; // signals last iTD in chain, no valid link
                //serial_log(SER_LOG_EHCI_ITD, "\nchain %u:\t last iTD: %X", k, old_iTD);
                old_iTD->tsc[7].IOC = 1;
            }
            else
            {
                old_iTD->nextLP = paging_getPhysAddr(current_iTD);
                //serial_log(SER_LOG_EHCI_ITD, "\nchain %u:\t iDT: %X nextLP: %X", k, old_iTD, current_iTD);
            }
        }
    }
    iTDchainTransfer->veryLast_iTD = old_iTD;
}

/**
 *  등시 전송 조각의 내용 출력 (디버그용)
 *
 *  입력   : iTD (ehci_iTD_t*) - 전송 조각
 *  반환   : 없음
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : printf()
 */
void ehci_show_iTD(ehci_iTD_t* iTD)
{
    printf("\n\niTD:");
    printf("\n----");

    printf("\nNext Link Ptr: %X", iTD->nextLP);

    uint8_t i;
    for (i=0; i<8; i++)
    {
        printf("\nT%u: sts: %u %u %u %u len: %u ioc: %u PG: %u off: %u \tlen: %u",
            i,
            iTD->tsc[i].status_Active,
            iTD->tsc[i].status_DataBufferError,
            iTD->tsc[i].status_Babble,
            iTD->tsc[i].status_TransactionError,
            iTD->tsc[i].transactionLength,
            iTD->tsc[i].IOC,
            iTD->tsc[i].PageSelect,
            iTD->tsc[i].transactionOffset,
            iTD->tsc[i].transactionLength);
    }

    for (i=0; i<7; i++)
    {
        printf("\nphys. bufPtr[%u]: %X", i, iTD->buffer[i]);
    }
}

/*
* Copyright (c) 2009-2017 The PrettyOS Project. All rights reserved.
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
