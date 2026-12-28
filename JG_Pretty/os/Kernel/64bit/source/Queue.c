/**
 *  file    Queue.h
 *  date    2009/01/25
 *  author  kkamagui 
 *          Copyright(c)2008 All rights reserved by kkamagui
 *  brief   큐에 관련된 함수를 정의한 소스 파일
 */
/**
 *  파일 : Queue.c
 *
 *  전체 기능 : 고정 크기 원형 큐. 키보드, 마우스, 창 이벤트를 쌓아 두는 데 쓴다
 *    버퍼의 끝에 닿으면 처음으로 돌아간다. 넣는 자리와 빼는 자리가 같을 때 가득 찬 것인지 빈 것인지는
 *    마지막에 한 일(bLastOperationPut)로 구분한다. 잠금은 하지 않으므로 부르는 쪽에서 잠가야 한다
 *
 *  이 파일을 쓰는 곳 : Window.c, Mouse.c, Console.c, Keyboard.c
 */

#include "Queue.h"

/**
 *  큐를 초기화
 *
 *  입력   : pvQueueBuffer (void*) - 데이터를 담을 버퍼 (iMaxDataCount * iDataSize 바이트)
 *           iMaxDataCount (int) - 담을 수 있는 데이터의 수
 *           iDataSize (int) - 데이터 하나의 바이트 수
 *  출력   : pstQueue (QUEUE*) - 초기화할 큐
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → InitializeConsole() → InitializeQueue()
 *           또는 Win32 앱 → [gs_vGuiExports] w32_CreateWindowExA() → CreateWindow() → InitializeQueue()
 *  호출하는 곳 : InitializeConsole(), InitializeKeyboard(), InitializeMouse(), InitializeGUISystem(), CreateWindow()
 */
void InitializeQueue( QUEUE* pstQueue, void* pvQueueBuffer, int iMaxDataCount, 
		int iDataSize )
{
    // 큐의 최대 개수와 크기, 그리고 버퍼 어드레스를 저장
	pstQueue->iMaxDataCount = iMaxDataCount;
	pstQueue->iDataSize = iDataSize;
	pstQueue->pvQueueArray = pvQueueBuffer;

    // 큐의 삽입 위치와 제거 위치를 초기화하고 마지막으로 수행된 명령을 제거로
    // 설정하여 큐를 빈 상태로 만듦
	pstQueue->iPutIndex = 0;
	pstQueue->iGetIndex = 0;
	pstQueue->bLastOperationPut = FALSE;
}

/**
 *  큐가 가득 찼는지 여부를 반환
 *
 *  입력   : pstQueue (const QUEUE*) - 큐
 *  반환   : BOOL - 가득 찼으면 TRUE
 *  콜스택 : CPU 인터럽트 → ISRKeyboard → KeyboardHandler() → ConvertScanCodeAndPutQueue() → PutQueue() → IsQueueFull()
 *           또는 부트로더 → START → Main() → ChangeKeyboardLED() → WaitForACKAndPutOtherScanCode() → ConvertScanCodeAndPutQueue() → PutQueue() → IsQueueFull()
 *  호출하는 곳 : PutQueue(), PutKeyToGUIKeyQueue(), SendEventToWindowManager()
 */
BOOL IsQueueFull( const QUEUE* pstQueue )
{
    // 큐의 삽입 인덱스와 제거 인덱스가 같고 마지막으로 수행된 명령이 삽입이면
    // 큐가 가득 찼으므로 삽입할 수 없음
    if( ( pstQueue->iGetIndex == pstQueue->iPutIndex ) &&
        ( pstQueue->bLastOperationPut == TRUE ) )
    {
        return TRUE;
    }
    return FALSE;
}

/**
 *  큐가 비었는지 여부를 반환
 *
 *  입력   : pstQueue (const QUEUE*) - 큐
 *  반환   : BOOL - 비었으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → GetCh() → GetKeyFromGUIKeyQueue() → IsQueueEmpty()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_ReadConsoleA() → ReceiveEventFromWindowQueue() → GetQueue() → IsQueueEmpty()
 *  호출하는 곳 : GetQueue(), GetKeyFromGUIKeyQueue(), GetMouseDataFromMouseQueueWheel(), ReceiveEventFromWindowManagerQueue()
 */
BOOL IsQueueEmpty( const QUEUE* pstQueue )
{
    // 큐의 삽입 인덱스와 제거 인덱스가 같고 마지막으로 수행된 명령이 제거이면
    // 큐가 비었으므로 제거할 수 없음
    if( ( pstQueue->iGetIndex == pstQueue->iPutIndex ) &&
        ( pstQueue->bLastOperationPut == FALSE ) )
    {
        return TRUE;
    }
    return FALSE;
}   

/**
 *  큐에 데이터를 삽입
 *
 *  입력   : pstQueue (QUEUE*) - 큐
 *           pvData (const void*) - 넣을 데이터 (iDataSize 바이트를 복사한다)
 *  반환   : BOOL - 넣었으면 TRUE, 가득 찼으면 FALSE
 *  콜스택 : CPU 인터럽트 → ISRKeyboard → KeyboardHandler() → ConvertScanCodeAndPutQueue() → PutQueue()
 *           또는 부트로더 → START → Main() → ChangeKeyboardLED() → WaitForACKAndPutOtherScanCode() → ConvertScanCodeAndPutQueue() → PutQueue()
 *  호출하는 곳 : PutKeyToGUIKeyQueue(), ConvertScanCodeAndPutQueue(), ScanCodeAndPutQueue(), AccumulateMouseDataAndPutQueue(), AccumulateMouseDataAndPutQueueUSBWheel(), AccumulateMouseDataAndPutQueueAbsoluteWheel(), SendEventToWindow(), SendEventToWindowManager()
 *  호출하는 함수 : IsQueueFull(), memcpy()
 */
BOOL PutQueue( QUEUE* pstQueue, const void* pvData )
{
    // 큐가 가득 찼으면 삽입할 수 없음
	if( IsQueueFull( pstQueue ) == TRUE )
	{
	    return FALSE;
	}
	
	// 삽입 인덱스가 가리키는 위치에서 데이터의 크기만큼을 복사
	memcpy( ( char* ) pstQueue->pvQueueArray + ( pstQueue->iDataSize * 
			pstQueue->iPutIndex ), pvData, pstQueue->iDataSize );
	
    // 삽입 인덱스를 변경하고 삽입 동작을 수행했음을 기록
	pstQueue->iPutIndex = ( pstQueue->iPutIndex + 1 ) % pstQueue->iMaxDataCount;
	pstQueue->bLastOperationPut = TRUE;
	return TRUE;
}

/**
 *  큐에서 데이터를 제거
 *
 *  입력   : pstQueue (QUEUE*) - 큐
 *  출력   : pvData (void*) - 꺼낸 데이터 (iDataSize 바이트)
 *  반환   : BOOL - 꺼냈으면 TRUE, 비었으면 FALSE
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → GetCh() → GetKeyFromKeyQueue() → GetQueue()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_ReadConsoleA() → ReceiveEventFromWindowQueue() → GetQueue()
 *  호출하는 곳 : GetKeyFromGUIKeyQueue(), GetKeyFromKeyQueue(), GetMouseDataFromMouseQueueWheel(), ReceiveEventFromWindowQueue(), ReceiveEventFromWindowManagerQueue()
 *  호출하는 함수 : IsQueueEmpty(), memcpy()
 */
BOOL GetQueue( QUEUE* pstQueue, void* pvData )
{
    // 큐가 비었으면 제거할 수 없음
    if( IsQueueEmpty( pstQueue ) == TRUE )
    {
        return FALSE;
    }
	
	// 제거 인덱스가 가리키는 위치에서 데이터의 크기만큼을 복사
	memcpy( pvData, ( char* ) pstQueue->pvQueueArray + ( pstQueue->iDataSize * 
			 pstQueue->iGetIndex ), pstQueue->iDataSize );
	
    // 제거 인덱스를 변경하고 제거 동작을 수행했음을 기록
	pstQueue->iGetIndex = ( pstQueue->iGetIndex + 1 ) % pstQueue->iMaxDataCount;
    pstQueue->bLastOperationPut = FALSE;
	return TRUE;
}
