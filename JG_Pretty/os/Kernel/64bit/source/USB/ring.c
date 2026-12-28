/*
*  license and disclaimer for the use of this source code as per statement below
*  Lizenz und Haftungsausschluss f� die Verwendung dieses Sourcecodes siehe unten
*/
/**
 *  파일 : USB/ring.c
 *
 *  전체 기능 : 끝이 처음과 이어진 목록 (EHCI의 큐 관리에 쓴다)
 */

#include "ring.h"
#include "../DynamicMemory.h"

/**
 *  목록 비우기
 *
 *  입력   : 없음
 *  출력   : ring (ring_t*) - 목록
 *  반환   : 없음
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
void ring_construct(ring_t* ring)
{
    ring->current = 0;
    ring->begin   = 0;
}

/**
 *  원소 넣기
 *
 *  입력   : ring (ring_t*) - 목록
 *           prev (slelement_t*) - 앞 원소
 *           elem (slelement_t*) - 넣을 원소
 *  반환   : 없음
 *  콜스택 : 상위 호출이 없는 함수에서만 쓰인다 (지금은 실행되지 않는다)
 *  호출하는 곳 : ring_insert(), ring_move()
 */
static void putIn(ring_t* ring, slelement_t* prev, slelement_t* elem)
{
    if (ring->begin == 0) // Ring is empty
    {
        elem->next    = elem;
        ring->current = elem;
    }
    else
    {
        elem->next = prev->next;
        prev->next = elem;
    }
}

/**
 *  prev의 다음 원소 빼기
 *
 *  입력   : ring (ring_t*) - 목록
 *           prev (slelement_t*) - 앞 원소
 *  반환   : 없음
 *  콜스택 : 상위 호출이 없는 함수에서만 쓰인다 (지금은 실행되지 않는다)
 *  호출하는 곳 : ring_deleteFirst(), ring_move()
 */
static void takeOut(ring_t* ring, slelement_t* prev)
{
    if (prev->next == prev) // Just one element in ring
    {
        ring->begin = 0;
        ring->current = 0;
    }
    else
    {
        if (prev->next == ring->begin)   ring->begin   = prev->next->next;
        if (prev->next == ring->current) ring->current = prev->next->next;
        prev->next = prev->next->next;
    }
}

/**
 *  값 넣기
 *
 *  입력   : ring (ring_t*) - 목록
 *           data (void*) - 값 (주소)
 *           single (bool) - true면 이미 있는 값은 넣지 않는다
 *  반환   : bool - 넣었으면 true
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : AllocateMemory(), putIn()
 */
bool ring_insert(ring_t* ring, void* data, bool single)
{
    if (single && ring->begin != 0) // check if an element with the same data is already in the ring
    {
        slelement_t* current = ring->current;
        slelement_t* begin = current;
        do
        {
            if (current->data == data)
            {
                return (false);
            }
            current = current->next;
        }
        while (current != begin);
    }
    slelement_t* item = AllocateMemory(sizeof(slelement_t));
    if (item)
    {
        item->data = data;
        putIn(ring, ring->current, item);
        return (true);
    }
    return (false);
}

/**
 *  비었는가
 *
 *  입력   : ring (const ring_t*) - 목록
 *  반환   : bool - 비었으면 true
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
bool ring_isEmpty(const ring_t* ring)
{
    return (ring->begin == 0);
}

/**
 *  값이 같은 첫 원소 지우기
 *
 *  입력   : ring (ring_t*) - 목록
 *           data (void*) - 값 (주소)
 *  반환   : bool - 지웠으면 true
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : takeOut(), FreeMemory()
 */
bool ring_deleteFirst(ring_t* ring, void* data)
{
     if (ring->begin == 0) return (false);

    slelement_t* current = ring->current;
    slelement_t* begin = current;
    do
    {
        if (current->next->data == data) // next element will be deleted
        {
            slelement_t* temp = current->next;
            takeOut(ring, current);
            FreeMemory(temp);
            return (true);
        }
        current = current->next;
    }
    while (current != begin);

    return (false);
}

/**
 *  원소를 다른 목록으로 옮기기
 *
 *  입력   : dest (ring_t*) - 받을 목록
 *           source (ring_t*) - 줄 목록
 *           data (void*) - 값 (주소)
 *  출력   : dest (ring_t*) - 받을 목록
 *           source (ring_t*) - 줄 목록
 *  반환   : 없음
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : takeOut(), putIn()
 */
void ring_move(ring_t* dest, ring_t* source, void* data)
{
    if (source == 0 || dest == 0 || source->begin == 0) return;

    slelement_t* prev    = source->begin;
    slelement_t* begin   = prev;
    slelement_t* current = prev->next;

    do
    {
        if (current->data == data) // Found. Take it out.
        {
            takeOut(source, prev);
            break;
        }
        prev    = current;
        current = current->next;
    }
    while (prev != begin);

    // Insert it to dest ring.
    putIn(dest, dest->current, current);
}


/*
* Copyright (c) 2009-2014 The PrettyOS Project. All rights reserved.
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
