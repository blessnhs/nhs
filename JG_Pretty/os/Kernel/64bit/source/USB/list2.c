/*
*  license and disclaimer for the use of this source code as per statement below
*  Lizenz und Haftungsausschluss für die Verwendung dieses Sourcecodes siehe unten
*/
/**
 *  파일 : USB/list2.c
 *
 *  전체 기능 : USB 코드가 쓰는 양방향 연결 목록
 *
 *  이 파일을 쓰는 곳 : USB/usb.c, USB/usb_hc.c, USB/ohci.c, USB/irq.c, USB/usb_hub.c, PCI.c, USB/ehci.c, USB/uhci.c, USB/xhci.c, DriverKernel.c
 */

#include "list2.h"
#include "../DynamicMemory.h"
#include "../Utility.h"

/**
 *  목록 비우기
 *
 *  입력   : 없음
 *  출력   : list (list_t*) - 목록
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → pci_scan() → pci_scanBus() → list_construct()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → list_construct()
 *  호출하는 곳 : pci_scanBus(), installHandler(), ohci_allocSchedule(), usb_createDevice(), usb_constructTransfer()
 */
void list_construct(list_t* list)
{
    list->head = 0;
    list->tail = 0;
}

/**
 *  데이터가 붙어 있는 원소 만들기 (0으로 채움)
 *
 *  입력   : size (size_t) - 데이터의 바이트 수
 *           description (const char*) - 쓰지 않음
 *  반환   : element* - 새 원소, 실패하면 0
 *  콜스택 : 부트로더 → START → Main() → pci_scan() → pci_scanBus() → list_alloc_elem()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_outTransaction() → list_alloc_elem()
 *  호출하는 곳 : pci_scanBus(), ehci_install(), installHandler(), ohci_install(), uhci_install(), usb_createDevice(), usb_getConfigDescriptor(), usb_setupTransaction() 외 3곳
 *  호출하는 함수 : AllocateMemory(), memset()
 */
element* list_alloc_elem(size_t size, const char* description)
{
    element* newElement = AllocateMemory(sizeof(element) + size);
    if (newElement)
    {
        // Callers rely on zeroed payloads (e.g. usb_transaction_t.data stays 0 when the
        // device is already gone); garbage here ended up in FreeMemory().
        memset(newElement, 0, (int)(sizeof(element) + size));
        newElement->data = newElement + 1;
    }
    return newElement;
}

/**
 *  맨 뒤에 값 넣기
 *
 *  입력   : list (list_t*) - 목록
 *           data (void*) - 넣을 값 (주소)
 *  반환   : element* - 새 원소, 실패하면 0
 *  콜스택 : 부트로더 → START → Main() → pci_scan() → pci_scanBus() → list_append()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_scheduleTransfer() → ohci_scheduleTransfer() → list_insert() → list_append()
 *  호출하는 곳 : list_insert(), pci_scanBus(), usb_startInterruptInTransfer(), usb_setupHub()
 *  호출하는 함수 : AllocateMemory(), list_append_elem()
 */
element* list_append(list_t* list, void* data)
{
    element* newElement = AllocateMemory(sizeof(element));
    if (newElement)
    {
        newElement->data = data;
        list_append_elem(list, newElement);
    }
    return newElement;
}

/**
 *  이미 있는 원소를 맨 뒤에 넣기
 *
 *  입력   : list (list_t*) - 목록
 *           elem (element*) - 목록의 원소
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → pci_scan() → pci_scanBus() → list_append_elem()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_outTransaction() → list_append_elem()
 *  호출하는 곳 : list_append(), pci_scanBus(), ehci_install(), installHandler(), ohci_install(), uhci_install(), usb_createDevice(), usb_getConfigDescriptor() 외 4곳
 */
void list_append_elem(list_t* list, element* elem)
{
    elem->next = 0;
    elem->prev = list->tail;

    if (list->head == 0)
    {
        list->head = elem;
    }
    else
    {
        list->tail->next = elem;
    }
    list->tail = elem;
}

/**
 *  원소 앞에 값 넣기
 *
 *  입력   : list (list_t*) - 목록
 *           next (element*) - 이 원소 앞에 넣는다. 0이면 맨 뒤
 *           data (void*) - 넣을 값 (주소)
 *  반환   : element* - 새 원소, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_scheduleTransfer() → ohci_scheduleTransfer() → list_insert()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_scheduleTransfer() → ohci_scheduleTransfer() → list_insert()
 *  호출하는 곳 : ohci_scheduleTransfer()
 *  호출하는 함수 : list_append(), AllocateMemory()
 */
element* list_insert(list_t* list, element* next, void* data)
{
    if (next == 0)
    {
        return (list_append(list, data));
    }

    element* newElement = AllocateMemory(sizeof(element));
    if (newElement)
    {
        newElement->data = data;

        if (next == list->head)
        {
            newElement->next = list->head;
            newElement->prev = 0;
            list->head->prev = newElement;
            list->head       = newElement;
        }
        else
        {
            newElement->prev = next->prev;
            newElement->next = next;
            next->prev->next = newElement;
            next->prev       = newElement;
        }

        return newElement;
    }

    return (0);
}

/**
 *  원소를 빼고 메모리 풀기
 *
 *  입력   : list (list_t*) - 목록
 *           elem (element*) - 목록의 원소
 *  반환   : element* - 다음 원소, 없으면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_destructTransfer() → usb_removeInterruptTransfer() → list_delete()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_destructTransfer() → usb_removeInterruptTransfer() → list_delete()
 *  호출하는 곳 : irq_uninstallHandler(), ohci_destructTransfer(), usb_removeInterruptTransfer(), usb_destroyHub()
 *  호출하는 함수 : FreeMemory()
 */
element* list_delete(list_t* list, element* elem)
{
    if (list->head == 0 || elem == 0) // nothing to delete, or list_find() found nothing
    {
        return (0);
    }

    if (list->head == list->tail)
    {
    	FreeMemory(elem);
        list->head = list->tail = 0;
        return (0);
    }

    element* temp = elem->next;

    if (elem == list->head)
    {
        list->head       = elem->next;
        list->head->prev = 0;
    }
    else if (elem == list->tail)
    {
        list->tail       = elem->prev;
        list->tail->next = 0;
    }
    else
    {
        elem->prev->next = elem->next;
        elem->next->prev = elem->prev;
    }

    FreeMemory(elem);

    return temp;
}

/**
 *  모든 원소 풀기
 *
 *  입력   : list (list_t*) - 목록
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_destructTransfer() → list_destruct()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_destructTransfer() → list_destruct()
 *  호출하는 곳 : list_FreeMemory(), list_free(), irq_uninstallHandler(), usb_destroyDevice(), usb_destructTransfer()
 *  호출하는 함수 : FreeMemory()
 */
void list_destruct(list_t* list)
{
    element* cur = list->head;

    while (cur)
    {
        element* nex = cur->next;
        FreeMemory(cur);
        cur = nex;
    }
    list->head = list->tail = 0;
}

/**
 *  모든 원소와 목록 자체를 풀기
 *
 *  입력   : list (list_t*) - 목록
 *  반환   : 없음
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : list_destruct(), FreeMemory()
 */
void list_FreeMemory(list_t* list)
{
    list_destruct(list);
    FreeMemory(list);
}

/**
 *  모든 원소와 목록 자체를 풀기 (list_FreeMemory와 같다)
 *
 *  입력   : list (list_t*) - 목록
 *  반환   : 없음
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : list_destruct(), FreeMemory()
 */
void list_free(list_t* list)
{
    list_destruct(list);
    FreeMemory(list);
}

/**
 *  몇 번째 원소 얻기
 *
 *  입력   : list (list_t*) - 목록
 *           number (uint32_t) - 순번 (0부터)
 *  반환   : element* - 원소, 없으면 0
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
element* list_getElement(list_t* list, uint32_t number)
{
    element* cur = list->head;
    while (true)
    {
        if (number == 0 || cur == 0)
        {
            return (cur);
        }

        --number;
        cur = cur->next;
    }
}

/**
 *  값이 같은 원소 찾기
 *
 *  입력   : list (const list_t*) - 목록
 *           data (void*) - 넣을 값 (주소)
 *  반환   : element* - 원소, 없으면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_destructTransfer() → usb_removeInterruptTransfer() → list_find()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → usb_destructTransfer() → usb_removeInterruptTransfer() → list_find()
 *  호출하는 곳 : ohci_destructTransfer(), usb_removeInterruptTransfer(), usb_destroyHub()
 */
element* list_find(const list_t* list, void* data)
{
    element* cur = list->head;
    while (cur && cur->data != data)
    {
        cur = cur->next;
    }

    return (cur);
}

/**
 *  원소 수
 *
 *  입력   : list (const list_t*) - 목록
 *  반환   : size_t - 원소 수
 *  콜스택 : 드라이버(.sys) → [gs_jgExports] dk_JgUsbGetDevice() → list_getCount()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_scheduleTransfer() → ohci_scheduleTransfer() → list_getCount()
 *  호출하는 곳 : dk_JgUsbGetDevice(), ohci_scheduleTransfer(), usb_printDeviceList()
 */
size_t list_getCount(const list_t* list)
{
    size_t count = 0;
    element* e;
    for (e = list->head; e; e = e->next)
    {
        count++;
    }
    return (count);
}

/**
 *  비었는가
 *
 *  입력   : list (const list_t*) - 목록
 *  반환   : bool - 비었으면 true
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
bool list_isEmpty(const list_t* list)
{
    return (list->head == 0);
}

/**
 *  원소들의 주소 출력 (디버그용)
 *
 *  입력   : list (const list_t*) - 목록
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) deviceManager_checkDrives() → usb_hubWatchdog() → hc_detachHubChildDevice() → usb_destroyHub() → list_show()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → hc_detachHubChildDevice() → usb_destroyHub() → list_show()
 *  호출하는 곳 : usb_setupHub(), usb_destroyHub()
 *  호출하는 함수 : printf()
 */
void list_show(const list_t* list)
{
    printf("\nlist element->data: ");
    element* e;
    for (e = list->head; e; e = e->next)
    {
        printf("\ndata: %X", e->data);
    }
    return;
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
