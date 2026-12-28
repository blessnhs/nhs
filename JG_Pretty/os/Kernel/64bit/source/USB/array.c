/*
*  license and disclaimer for the use of this source code as per statement below
*  Lizenz und Haftungsausschluss für die Verwendung dieses Sourcecodes siehe unten
*/
/**
 *  파일 : USB/array.c
 *
 *  전체 기능 : 크기가 늘어나는 배열
 *
 *  이 파일을 쓰는 곳 : USB/usb_hc.c, USB/devicemanager.c
 */

#include "array.h"
#include "../DynamicMemory.h"

typedef struct
{
    void* data;
    size_t size;
    size_t reserved;
} array_t;


/**
 *  새 배열 만들기
 *
 *  입력   : 없음
 *  반환   : void* - 배열
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : AllocateMemory(), array_construct()
 */
void* array_create(void)
{
    array_t* array = AllocateMemory(sizeof(array_t));
    array_construct(array);
    return array;
}

/**
 *  배열 비우기
 *
 *  입력   : 없음
 *  출력   : arr (void*) - 배열
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → usb_hc_install() → xhci_install() → hc_constructRootPorts() → array_construct()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → [USB_OHCI] ohci_pollDisk() → ohci_start() → ohci_setupHC() → hc_constructRootPorts() → array_construct()
 *  호출하는 곳 : array_create(), hc_constructRootPorts()
 */
void array_construct(void* arr)
{
    array_t* array = arr;
    array->data = 0;
    array->reserved = 0;
    array->size = 0;
}

/**
 *  배열의 내용 풀기
 *
 *  입력   : arr (void*) - 배열
 *  반환   : 없음
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : FreeMemory()
 */
void array_destruct(void* arr)
{
    array_t* array = arr;
    array->reserved = 0;
    array->size = 0;
    FreeMemory(array->data);
    array->data = 0;
}

/**
 *  배열의 내용과 배열 자체를 풀기
 *
 *  입력   : arr (void*) - 배열
 *  반환   : 없음
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : FreeMemory()
 */
void array_FreeMemory(void* arr)
{
    array_t* array = arr;
    FreeMemory(array->data);
    FreeMemory(array);
}

/**
 *  배열 크기 바꾸기 (16칸씩 늘린다)
 *
 *  입력   : arr (void*) - 배열
 *           size (size_t) - 새 칸 수
 *           typesize (size_t) - 한 칸의 바이트 수
 *  반환   : 없음
 *  주의   : 늘어난 칸은 0으로 채우지 않는다
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → pci_installDevices() → usb_hc_install() → xhci_install() → hc_constructRootPorts() → array_resize_()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_constructTransfer() → [USB_OHCI] ohci_pollDisk() → ohci_start() → ohci_setupHC() → hc_constructRootPorts() → array_resize_()
 *  호출하는 곳 : deviceManager_attachPort(), deviceManager_attachDisk(), hc_constructRootPorts(), hc_aquirePort()
 *  호출하는 함수 : alignUp(), AllocateMemory(), memcpy(), FreeMemory()
 */
void array_resize_(void* arr, size_t size, size_t typesize)
{
    array_t* array = arr;
    if (size <= array->reserved)
        array->size = size; // Don't shrink memory
    else
    {
        size_t reserve = alignUp(size, 16);
        void* new = AllocateMemory(reserve*typesize);
        memcpy(new, array->data, array->size*typesize);
        FreeMemory(array->data);
        array->data = new;
        array->size = size;
        array->reserved = reserve;
    }
}


/*
* Copyright (c) 2015 The PrettyOS Project. All rights reserved.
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
