/**
 *  파일 : USB/ehciQHqTD.h
 *
 *  전체 기능 : EHCI의 큐 머리(QH), 전송 조각(qTD), 등시 전송 조각(iTD) 구조체와 함수 선언
 */
#ifndef EHCI_QH_QTD_H
#define EHCI_QH_QTD_H

#include "ehci.h"
#include "../Types.h"

typedef struct
{
    uint8_t status;

    // [비트] 비트 필드: 이름 뒤의 수는 그 값이 차지하는 비트 수다 (아래 비트부터 차례로)
    uint8_t  pid          :  2;
    uint8_t  errorCounter :  2;
    uint8_t  currPage     :  3;
    uint8_t  interrupt    :  1;
    uint16_t bytes        : 15;
    uint16_t dataToggle   :  1;
} __attribute__((packed)) ehci_qtdToken_t;

typedef struct
{
    uint32_t        next;
    uint32_t        nextAlt;
    ehci_qtdToken_t token;
    uint32_t        buffer0;
    uint32_t        buffer1;
    uint32_t        buffer2;
    uint32_t        buffer3;
    uint32_t        buffer4;
    uint32_t        extend0; // 64-bit data structures as documented in appendix B
    uint32_t        extend1;
    uint32_t        extend2;
    uint32_t        extend3;
    uint32_t        extend4;
} __attribute__((packed)) ehci_qtd_t;

typedef struct ehci_qhd
{
    uint32_t   horizontalPointer;
    // [비트] 비트 필드(이름과 비트 번호, 비트 0이 가장 아래): deviceAddress 0~6, inactive 7, endpoint 8~11, endpointSpeed 12~13, dataToggleControl 14, H 15,
    //        maxPacketLength 16~26, controlEndpointFlag 27, nakCountReload 28~31
    uint32_t   deviceAddress       :  7;
    uint32_t   inactive            :  1;
    uint32_t   endpoint            :  4;
    uint32_t   endpointSpeed       :  2;
    uint32_t   dataToggleControl   :  1;
    uint32_t   H                   :  1;
    uint32_t   maxPacketLength     : 11;
    uint32_t   controlEndpointFlag :  1;
    uint32_t   nakCountReload      :  4;
    uint8_t    interruptScheduleMask;
    uint8_t    splitCompletionMask;
    // [비트] 비트 필드(이름과 비트 번호, 비트 0이 가장 아래): hubAddr 0~6, portNumber 7~13, mult 14~15
    uint16_t   hubAddr             :  7;
    uint16_t   portNumber          :  7;
    uint16_t   mult                :  2;
    uint32_t   current;
    ehci_qtd_t qtd; // transfer overlay
} __attribute__((packed)) ehci_qhd_t;

typedef struct
{
    ehci_qtd_t* qTD;
    void*       qTDBuffer;
    uint16_t    length;    // requested bytes
} ehci_transaction_t;

#define EHCI_PAGE        4096U              // buffer pointers of qTD and iTD select 4 KiB pages
#define EHCI_ITD_BUFFER  (7U * EHCI_PAGE)   // data of one iTD (8 * 3072 bytes)



/////////////////////////////
// periodic list           //
/////////////////////////////

// Isochronous data streams are managed using Isochronous Transaction Descriptors (iTD)
// Isochronous split-transaction data streams are managed with Split-transaction Isochronous Transfer Descriptors (siTD)
// Interrupt data streams are managed via QH and qTD

typedef struct
{
    // [비트] 비트 필드(이름과 비트 번호, 비트 0이 가장 아래): transactionOffset 0~11, PageSelect 12~14, IOC 15, transactionLength 16~27, status_TransactionError 28,
    //        status_Babble 29, status_DataBufferError 30, status_Active 31
    uint32_t transactionOffset              : 12; // offset in bytes, from buffer start. This field is concatenated onto the buffer page pointer (PageSelect)
    uint32_t PageSelect                     :  3; // selects buffer ptr, valid values: 0 to 6
    uint32_t IOC                            :  1; // interrupt on complete
    uint32_t transactionLength              : 12; // The maximum value this field may contain is 0xC00 (3072)
    uint32_t status_TransactionError        :  1;
    uint32_t status_Babble                  :  1;
    uint32_t status_DataBufferError         :  1;
    uint32_t status_Active                  :  1;
} __attribute__((packed)) ehci_iTDStatusControl_t;

typedef struct
{
    uint32_t                nextLP;    // Next Link Pointer: 32-bit hardware descriptor pointer
    ehci_iTDStatusControl_t tsc[8];    // control and status for one uframe's worth of transactions for a single hispeed-isochronous endpoint
    uint32_t                buffer[7]; // cf. Figure 3-4. Isochronous Transaction Descriptor (iTD), 3.3.3 iTD Buffer Page Pointer List (Plus)
                                       // physical memory pointers to data buffers that are 4K aligned
                                       // Endpoint capabilities: This area utilizes the unused low-order 12 bits of the buffer page pointer array
    uint32_t                extend[7];
    uint32_t                padding;   // 92 ==> 96 byte for 32 byte alignment
} __attribute__((packed)) ehci_iTD_t;

typedef struct
{
    uint16_t times;
    uint16_t numChain;
    ehci_iTD_t* iTD;
    void* iTDvirtBuffer0;
    void* iTDblock;          // heap block that contains iTDvirtBuffer0
    size_t length;           // size of the caller's buffer
    ehci_iTD_t* veryLast_iTD;
} ehci_iTDchainTransfer_t;


void ehci_createQH(ehci_qhd_t* head, uint32_t horizPtr, ehci_qtd_t* firstQTD, uint8_t H, uint32_t device, uint8_t endpoint, uint32_t packetSize, uint8_t s_mask);
ehci_qtd_t* ehci_createQTD_SETUP(uintptr_t next, bool toggle, uint8_t type, uint8_t req, uint8_t hiVal, uint8_t loVal, uint16_t index, uint16_t length, void** buffer);
ehci_qtd_t* ehci_createQTD_IO(uintptr_t next, uint8_t direction, bool toggle, uint16_t tokenBytes, void** buffer);

void ehci_createiTD(ehci_t* e, ehci_iTD_t* iTD, uint8_t devNum, uint8_t epAddr, uint16_t packetSize, void* virtBuffer0);
void ehci_createiTDchain(usb_transfer_t* transfer, ehci_iTDchainTransfer_t* iTDchainTransfer);

void ehci_initializeAsyncScheduler(ehci_t* e);
void ehci_addToAsyncScheduler(ehci_t* e, usb_transfer_t* transfer);
void ehci_removeInterruptQH(ehci_t* e, ehci_qhd_t* qh);

void ehci_initializePeriodicList(ehci_t* e);
void ehci_addToPeriodicScheduler(ehci_t* e, usb_transfer_t* transfer);

uint8_t ehci_showStatusbyteQTD(const ehci_qtd_t* qTD);
uint8_t ehci_getNakCounter(const ehci_qhd_t* qh);

void ehci_show_iTD(ehci_iTD_t* iTD);


#endif
