/**
 *  파일 : Mouse.h
 *
 *  전체 기능 : 마우스 버튼, 마우스 데이터의 구조체와 함수 선언
 */

#ifndef __MOUSE_H__
#define __MOUSE_H__

#include "Types.h"
#include "Synchronization.h"

////////////////////////////////////////////////////////////////////////////////
//
// 매크로
//
////////////////////////////////////////////////////////////////////////////////
// 마우스 큐에 대한 매크로
#define MOUSE_MAXQUEUECOUNT 512

// 버튼의 상태를 나타내는 매크로
#define MOUSE_LBUTTONDOWN   0x01
#define MOUSE_RBUTTONDOWN   0x02
#define MOUSE_MBUTTONDOWN   0x04

////////////////////////////////////////////////////////////////////////////////
//
// 구조체
//
////////////////////////////////////////////////////////////////////////////////
// 1바이트로 정렬
#pragma pack( push, 1 )

// PS/2 마우스 패킷을 저장하는 자료구조, 마우스 큐에 삽입하는 데이터
typedef struct kMousePacketStruct
{
    // 버튼 상태와 X, Y 값에 관련된 플래그
    BYTE bButtonStatusAndFlag;    
    // X축 이동거리
    BYTE bXMovement;    
    // Y축 이동거리
    BYTE bYMovement;

    // 0 = PS/2 relative, 1 = USB relative, 2 = USB absolute tablet (0..32767)
    BYTE bUSBMouse;
    WORD wAbsX;
    WORD wAbsY;
    // Scroll wheel delta (+1 = up, -1 = down)
    signed char cWheel;
} MOUSEDATA;

#pragma pack( pop )

// 마우스의 상태를 관리하는 자료구조
typedef struct kMouseManagerStruct
{
    // 자료구조 동기화를 위한 스핀락
    SPINLOCK stSpinLock;    
    // 현재 수신된 데이터의 개수, 마우스 데이터가 3개이므로 0~2의 범위를 계속 반복함
    int iByteCount;
    // 현재 수신 중인 마우스 데이터
    MOUSEDATA stCurrentData;
} MOUSEMANAGER;

////////////////////////////////////////////////////////////////////////////////
//
//  함수
//
////////////////////////////////////////////////////////////////////////////////
BOOL InitializeMouse( void );
BOOL AccumulateMouseDataAndPutQueue( BYTE bMouseData );

BOOL AccumulateMouseDataAndPutQueueUSB( BYTE x, BYTE y, BYTE status);
BOOL AccumulateMouseDataAndPutQueueUSBWheel( BYTE x, BYTE y, BYTE status, signed char wheel );

// [DIAG] 클릭 유실 추적용 카운터 (패널 하단 "M:" 표시)
//  [0] USB 마우스 버튼 상태 변화 수   [1] PS/2 마우스 패킷 수
//  [2] 마우스 큐 overflow 유실 수     [3] WM이 보낸 LBUTTONDOWN 수
//  [4] WM 버튼 이벤트 전송 실패 수    [5] 바탕화면이 받은 LBUTTONDOWN 수
//  [6] 바탕화면 앱 실행(CreateTask) 실패 수
#define MOUSE_DIAG_COUNT 7
extern volatile DWORD g_vdwMouseDiag[ MOUSE_DIAG_COUNT ];
BOOL AccumulateMouseDataAndPutQueueAbsolute( WORD wAbsX, WORD wAbsY, BYTE status );
BOOL AccumulateMouseDataAndPutQueueAbsoluteWheel( WORD wAbsX, WORD wAbsY, BYTE status, signed char wheel );

BOOL ActivateMouse( void );
void EnableMouseInterrupt( void );
BOOL IsMouseDataInOutputBuffer( void );
BOOL GetMouseDataFromMouseQueue( BYTE* pbButtonStatus, int* piRelativeX, 
        int* piRelativeY);
BOOL GetMouseDataFromMouseQueueEx( BYTE* pbButtonStatus, int* piX,
        int* piY, BOOL* pbIsAbsolute );
BOOL GetMouseDataFromMouseQueueWheel( BYTE* pbButtonStatus, int* piX,
        int* piY, BOOL* pbIsAbsolute, int* piWheel );

#endif /*__MOUSE_H__*/
