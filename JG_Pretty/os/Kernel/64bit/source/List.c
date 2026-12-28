/**
 *  file    List.h
 *  date    2009/02/23
 *  author  kkamagui 
 *          Copyright(c)2008 All rights reserved by kkamagui 
 *  brief   리스트에 관련된 함수를 정의한 소스 파일
 */
/**
 *  파일 : List.c
 *
 *  전체 기능 : 커널 전체가 쓰는 단방향 연결 리스트
 *    넣는 데이터는 맨 앞에 LISTLINK(다음 주소, ID)가 있어야 한다. 메모리를 따로 할당하지 않고 데이터 자체를 잇는다
 *    잠금은 하지 않으므로 여러 태스크가 함께 쓰는 리스트는 부르는 쪽에서 잠가야 한다
 *
 *  이 파일을 쓰는 곳 : Window.c, Task.c, ConsoleShell.c
 */

#include "List.h"

/**
 *  리스트를 초기화
 *
 *  입력   : pstList (LIST*) - 리스트
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → InitializeScheduler() → InitializeList()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateThread() → CreateTaskWithStack() → InitializeList()
 *  호출하는 곳 : CreateTaskWithStack(), InitializeScheduler(), InitializeGUISystem()
 */
void InitializeList( LIST* pstList )
{
    pstList->iItemCount = 0;
    pstList->pvHeader = NULL;
    pstList->pvTail = NULL;
}

/**
 *  리스트에 포함된 아이템의 수를 반환
 *
 *  입력   : pstList (const LIST*) - 리스트
 *  반환   : int - 데이터의 수
 *  콜스택 : 부트로더 → START → MainForApplicationProcessor() → IdleTask() → GetListCount()
 *           또는 CPU 인터럽트 → ISRTimer → TimerHandler() → ScheduleInInterrupt() → GetNextTaskToRun() → GetListCount()
 *  호출하는 곳 : ShowTaskList(), GetNextTaskToRun(), GetReadyTaskCount(), GetTaskCount(), CountCoreActiveTasks(), IdleTask()
 */
int GetListCount( const LIST* pstList )
{
    return pstList->iItemCount;
}

/**
 *  리스트에 데이터를 더함
 *
 *  기능   : 맨 뒤에 넣는다. 준비 큐처럼 먼저 들어온 것이 먼저 나가게 할 때 쓴다
 *  입력   : pstList (LIST*) - 리스트
 *           pvItem (void*) - 넣을 데이터. 맨 앞이 LISTLINK다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → MainForApplicationProcessor() → IdleTask() → AddListToTail()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → EndTask() → AddListToTail()
 *  호출하는 곳 : CreateTaskWithStack(), GetNextTaskToRun(), AddTaskToReadyList(), Schedule(), ScheduleInInterrupt(), EndTask(), EndTaskSafely(), IdleTask()
 */
void AddListToTail( LIST* pstList, void* pvItem )
{
    LISTLINK* pstLink;
    
    // 다음 데이터의 어드레스를 없음(NULL)으로 설정
    pstLink = ( LISTLINK* ) pvItem;
    pstLink->pvNext = NULL;
    
    // 리스트가 빈 상태이면 Header와 Tail을 추가한 데이터로 설정
    if( pstList->pvHeader == NULL )
    {
        pstList->pvHeader = pvItem;
        pstList->pvTail = pvItem;
        pstList->iItemCount = 1;

        return ;
    }
    
    // 마지막 데이터의 LISTLINK의 위치를 구하여 다음 데이터를 추가한 데이터로 설정
    pstLink = ( LISTLINK* ) pstList->pvTail;
    pstLink->pvNext = pvItem;

    // 리스트의 마지막 데이터를 추가한 데이터로 변경
    pstList->pvTail = pvItem;
    pstList->iItemCount++;
}

/**
 *  리스트의 첫 부분에 데이터를 더함
 *
 *  입력   : pstList (LIST*) - 리스트
 *           pvItem (void*) - 넣을 데이터. 맨 앞이 LISTLINK다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → CreateWindow() → AddListToHeader()
 *           또는 Win32 앱 → [gs_vGuiExports] w32_CreateWindowExA() → CreateWindow() → AddListToHeader()
 *  호출하는 곳 : CreateWindow(), MoveWindowToTop(), RaiseOverlayWindow()
 */
void AddListToHeader( LIST* pstList, void* pvItem )
{
    LISTLINK* pstLink;
    
    // 다음 데이터의 어드레스를 Header로 설정
    pstLink = ( LISTLINK* ) pvItem;
    pstLink->pvNext = pstList->pvHeader;    
    
    // 리스트가 빈 상태이면 Header와 Tail을 추가한 데이터로 설정
    if( pstList->pvHeader == NULL )
    {
        pstList->pvHeader = pvItem;
        pstList->pvTail = pvItem;
        pstList->iItemCount = 1;
        
        return ;
    }
    
    // 리스트의 첫 번째 데이터를 추가한 데이터로 변경
    pstList->pvHeader = pvItem;
    pstList->iItemCount++;
}

/**
 *  리스트에서 데이터를 제거한 후, 데이터의 포인터를 반환
 *
 *  입력   : pstList (LIST*) - 리스트
 *           qwID (QWORD) - 찾을 데이터의 ID (LISTLINK.qwID)
 *  반환   : void* - 뺀 데이터의 주소, 없으면 NULL (메모리를 해제하지는 않는다)
 *  콜스택 : 부트로더 → START → MainForApplicationProcessor() → IdleTask() → RemoveList()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → EndTask() → RemoveTaskFromReadyList() → RemoveList()
 *  호출하는 곳 : RemoveListFromHeader(), RemoveListFromTail(), RemoveTaskFromReadyList(), IdleTask(), DeleteWindow(), MoveWindowToTop(), RaiseOverlayWindow()
 */
void* RemoveList( LIST* pstList, QWORD qwID )
{
    LISTLINK* pstLink;
    LISTLINK* pstPreviousLink;
    
    pstPreviousLink = ( LISTLINK* ) pstList->pvHeader;
    for( pstLink = pstPreviousLink ; pstLink != NULL ; pstLink = pstLink->pvNext )
    {
        // 일치하는 ID가 있다면 제거
        if( pstLink->qwID == qwID )
        {
            // 만약 데이터가 하나 밖에 없다면 리스트 초기화
            if( ( pstLink == pstList->pvHeader ) && 
                ( pstLink == pstList->pvTail ) )
            {
                pstList->pvHeader = NULL;
                pstList->pvTail = NULL;
            }
            // 만약 리스트의 첫 번째 데이터이면 Header를 두 번째 데이터로 변경
            else if( pstLink == pstList->pvHeader )
            {
                pstList->pvHeader = pstLink->pvNext;
            }
            // 만약 리스트의 마지막 데이터면 Tail을 마지막 이전의 데이터로 변경
            else if( pstLink == pstList->pvTail )
            {
                pstList->pvTail = pstPreviousLink;
                // 앞의 데이터가 빠진 데이터를 계속 가리키면, 그 자리를 다시 쓸 때 리스트가 고리가 된다
                pstPreviousLink->pvNext = NULL;
            }
            else
            {
                pstPreviousLink->pvNext = pstLink->pvNext;
            }
            
            pstList->iItemCount--;
            return pstLink;
        }
        pstPreviousLink = pstLink;
    }
    return NULL;
}

/**
 *  리스트의 첫 번째 데이터를 제거하여 반환
 *
 *  입력   : pstList (LIST*) - 리스트
 *  반환   : void* - 뺀 데이터의 주소, 비어 있으면 NULL
 *  콜스택 : 부트로더 → START → MainForApplicationProcessor() → IdleTask() → RemoveListFromHeader()
 *           또는 CPU 인터럽트 → ISRTimer → TimerHandler() → ScheduleInInterrupt() → GetNextTaskToRun() → RemoveListFromHeader()
 *  호출하는 곳 : GetNextTaskToRun(), IdleTask()
 *  호출하는 함수 : RemoveList()
 */
void* RemoveListFromHeader( LIST* pstList )
{
    LISTLINK* pstLink;
    
    if( pstList->iItemCount == 0 )
    {
        return NULL;
    }

    // 헤더를 제거하고, 반환
    pstLink = ( LISTLINK* ) pstList->pvHeader;
    return RemoveList( pstList, pstLink->qwID );
}

/**
 *  리스트의 마지막 데이터를 제거하여 반환
 *
 *  입력   : pstList (LIST*) - 리스트
 *  반환   : void* - 뺀 데이터의 주소, 비어 있으면 NULL
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : RemoveList()
 */
void* RemoveListFromTail( LIST* pstList )
{
    LISTLINK* pstLink;
    
    if( pstList->iItemCount == 0 )
    {
        return NULL;
    }

    // 테일을 제거하고, 반환
    pstLink = ( LISTLINK* ) pstList->pvTail;
    return RemoveList( pstList, pstLink->qwID );
}


/**
 *  리스트에서 아이템을 찾음
 *
 *  입력   : pstList (const LIST*) - 리스트
 *           qwID (QWORD) - 찾을 데이터의 ID (LISTLINK.qwID)
 *  반환   : void* - 데이터의 주소, 없으면 NULL
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
void* FindList( const LIST* pstList, QWORD qwID )
{
    LISTLINK* pstLink;
    
    for( pstLink = ( LISTLINK* ) pstList->pvHeader ; pstLink != NULL ; 
         pstLink = pstLink->pvNext )
    {
        // 일치하는 게 있다면 반환
        if( pstLink->qwID == qwID )
        {
            return pstLink;
        }
    }
    return NULL;    
}

/**
 *  리스트의 헤더를 반환
 *
 *  입력   : pstList (const LIST*) - 리스트
 *  반환   : void* - 첫 번째 데이터, 비어 있으면 NULL
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → MoveCursor() → RedrawWindowByArea() → GetHeaderFromList()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → GetHeaderFromList()
 *  호출하는 곳 : SetGUITheme(), SetDisplayResolution(), DeleteAllWindowInTaskID(), RedrawWindowByArea(), FindWindowByPoint(), FindWindowByTitle(), GetTopWindowID(), GetBlockingWindow() 외 4곳
 */
void* GetHeaderFromList( const LIST* pstList )
{
    return pstList->pvHeader;
}

/**
 *  리스트의 테일을 반환
 *
 *  입력   : pstList (const LIST*) - 리스트
 *  반환   : void* - 마지막 데이터, 비어 있으면 NULL
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
void* GetTailFromList( const LIST* pstList )
{
    return pstList->pvTail;
}

/**
 *  현재 아이템의 다음 아이템을 반환
 *
 *  입력   : pstList (const LIST*) - 리스트 (쓰지 않는다)
 *           pstCurrent (void*) - 지금 데이터
 *  반환   : void* - 다음 데이터, 마지막이면 NULL
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → MoveCursor() → RedrawWindowByArea() → GetNextFromList()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → GetNextFromList()
 *  호출하는 곳 : SetGUITheme(), SetDisplayResolution(), DeleteAllWindowInTaskID(), RedrawWindowByArea(), FindWindowByPoint(), FindWindowByTitle(), GetTopWindowID(), GetBlockingWindow() 외 4곳
 */
void* GetNextFromList( const LIST* pstList, void* pstCurrent )
{
    LISTLINK* pstLink;
    
    pstLink = ( LISTLINK* ) pstCurrent;

    return pstLink->pvNext;
}
