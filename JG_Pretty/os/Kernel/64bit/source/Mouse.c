/**
 *  file    Mouse.c
 *  date    2009/09/26
 *  author  kkamagui 
 *          Copyright(c)2008 All rights reserved by kkamagui
 *  brief   마우스 디바이스 드라이버에 관련된 소스 파일
 */

#include "Mouse.h"
#include "Keyboard.h"
#include "Queue.h"
#include "AssemblyUtility.h"

// 마우스 상태를 관리하는 마우스 매니저
static MOUSEMANAGER gs_stMouseManager = { 0, };
static BOOL gs_bPS2HasWheel = FALSE;

// 마우스를 저장하는 큐와 버퍼 정의
static QUEUE gs_stMouseQueue;
static MOUSEDATA gs_vstMouseQueueBuffer[ MOUSE_MAXQUEUECOUNT ];

volatile DWORD g_vdwMouseDiag[ MOUSE_DIAG_COUNT ];

/**
 *  마우스 초기화
 */
BOOL InitializeMouse( void )
{
    // 큐 초기화
    InitializeQueue( &gs_stMouseQueue, gs_vstMouseQueueBuffer, MOUSE_MAXQUEUECOUNT,
            sizeof( MOUSEDATA ) );
    
    // 스핀락 초기화
    InitializeSpinLock( &( gs_stMouseManager.stSpinLock ) );
    

    //당분간 usb 마우스만 처리하기로 함

    // 마우스 활성화
    if( ActivateMouse() == TRUE )
    {
        // 마우스 인터럽트 활성화
        EnableMouseInterrupt();
        return TRUE;
    }
    return FALSE;

}

/**
 *  마우스를 활성화 함
 */
static BOOL SendMouseCommand( BYTE bCmd )
{
    int i;
    OutPortByte( 0x64, 0xD4 );
    for( i = 0 ; i < 0x0FFF ; i++ )
    {
        if( IsInputBufferFull() == FALSE )
            break;
    }
    OutPortByte( 0x60, bCmd );
    return WaitForACKAndPutOtherScanCode();
}

BOOL ActivateMouse( void )
{
    int i;
    BOOL bPreviousInterrupt;
    BOOL bResult;

    if( InPortByte( 0x64 ) == 0xFF )
    {
        return FALSE;
    }
    
    // 인터럽트 불가
    bPreviousInterrupt = SetInterruptFlag( FALSE );
    
    // 컨트롤 레지스터(포트 0x64)에 마우스 활성화 커맨드(0xA8)을 전달하여 마우스 디바이스 활성화
    OutPortByte( 0x64, 0xA8 );
   
    // 컨트롤 레지스터(포트 0x64)에 마우스로 데이터를 전송하는 커맨드(0xD4)를 전달하여 
    // 입력 버퍼(포트 0x60)로 전달된 데이터를 마우스로 전송
    OutPortByte( 0x64, 0xD4 );
    
    for( i = 0 ; i < 0x0FFF ; i++ )
    {
        if( IsInputBufferFull() == FALSE )
        {
            break;
        }
    }
    
    // 입력 버퍼(포트 0x60)로 마우스 활성화(0xF4) 커맨드를 전달하여 마우스로 전송
    OutPortByte( 0x60, 0xF4 );
    
    // ACK가 올 때까지 대기함
    bResult = WaitForACKAndPutOtherScanCode();

    if( bResult == TRUE && SendMouseCommand( 0xF3 ) == TRUE && SendMouseCommand( 200 ) == TRUE )
    {
        // PS/2 IntelliMouse wheel activation sequence: Set Sample Rate 200 -> 100 -> 80, then Get Device ID (0xF2)
        SendMouseCommand( 0xF3 ); SendMouseCommand( 100 );
        SendMouseCommand( 0xF3 ); SendMouseCommand( 80 );
        if( SendMouseCommand( 0xF2 ) == TRUE )
        {
            for( i = 0 ; i < 0x1800 ; i++ )
            {
                if( IsOutputBufferFull() == TRUE )
                {
                    BYTE bId = InPortByte( 0x60 );
                    if( bId == 0x03 || bId == 0x04 )
                        gs_bPS2HasWheel = TRUE;
                    break;
                }
            }
        }
        // PS/2 샘플 레이트 200Hz (기본 100Hz -> 2배 부드러움, 해상도는 기본 1:1 정밀 유지)
        SendMouseCommand( 0xF3 );
        SendMouseCommand( 200 );
    }
    
    // 이전 인터럽트 상태 복원
    SetInterruptFlag( bPreviousInterrupt );
    return bResult;
}

/**
 *  마우스 인터럽트를 활성화
 */
void EnableMouseInterrupt( void )
{
    BYTE bOutputPortData;
    int i;
    
    // 커맨드 바이트 읽기
    // 컨트롤 레지스터(포트 0x64)에 키보드 컨트롤러의 커맨드 바이트를 읽는 커맨드(0x20) 전송
    OutPortByte( 0x64, 0x20 );
    
    // 출력 포트의 데이터를 기다렸다가 읽음
    for( i = 0 ; i < 0xFFFF ; i++ )
    {
        // 출력 버퍼(포트 0x60)가 차있으면 데이터를 읽을 수 있음 
        if( IsOutputBufferFull() == TRUE )
        {
            break;
        }
    }
    // 출력 포트(포트 0x60)에 수신된 커맨드 바이트 값을 읽음
    bOutputPortData = InPortByte( 0x60 );
    

    // 마우스 인터럽트 비트 활성화한 뒤 커맨드 바이트 전송
    // 마우스 인터럽트 비트(비트 1) 설정
    bOutputPortData |= 0x02;

    // 커맨드 레지스터(0x64)에 커맨드 바이트를 쓰는 커맨드(0x60)을 전달
    OutPortByte( 0x64, 0x60 );

    // 입력 버퍼(포트 0x60)에 데이터가 비어있으면 출력 포트에 값을 쓰는 커맨드와 커맨드 바이트 전송
    for( i = 0 ; i < 0xFFFF ; i++ )
    {
        // 입력 버퍼(포트 0x60)가 비었으면 커맨드 전송 가능
        if( IsInputBufferFull() == FALSE )
        {
            break;
        }
    }
    
    // 입력 버퍼(0x60)에 마우스 인터럽트 비트가 1로 설정된 값을 전달
    OutPortByte( 0x60, bOutputPortData );
}


/**
 *  마우스 데이터를 모아서 큐에 삽입
 */
BOOL AccumulateMouseDataAndPutQueue( BYTE bMouseData )
{
    BOOL bResult;

    // 수신된 바이트 수에 따라 마우스 데이터를 설정
    switch( gs_stMouseManager.iByteCount )
    {
        // 바이트 1에 데이터 설정 (PS/2 표준: 바이트 0의 비트 3은 항상 1)
    case 0:
        if( ( bMouseData & 0x08 ) == 0 )
        {
            break;
        }
        gs_stMouseManager.stCurrentData.bButtonStatusAndFlag = bMouseData;
        gs_stMouseManager.iByteCount++;
        break;
        
        // 바이트 2에 데이터 설정
    case 1:
        gs_stMouseManager.stCurrentData.bXMovement = bMouseData;
        gs_stMouseManager.iByteCount++;
        break;
        
        // 바이트 3에 데이터 설정
    case 2:
        gs_stMouseManager.stCurrentData.bYMovement = bMouseData;
        gs_stMouseManager.stCurrentData.cWheel = 0;
        gs_stMouseManager.iByteCount++;
        break;

        // 바이트 4: PS/2 IntelliMouse 휠 Z축 (하위 4비트 부호 확장, 위로 굴리면 음수 -> 표준 양수로 반전)
    case 3:
        {
            int z = ( int )( bMouseData & 0x0F );
            if( z & 0x08 ) z |= -16;
            gs_stMouseManager.stCurrentData.cWheel = ( signed char )( -z );
        }
        gs_stMouseManager.iByteCount++;
        break;
        
        // 그 외의 경우는 수신된 바이트 수 초기화
    default:
        gs_stMouseManager.iByteCount = 0;
        break;
    }
    
    // 3바이트(또는 IntelliMouse 4바이트)가 모두 수신되었으면 마우스 큐에 삽입
    int iPacketLen = gs_bPS2HasWheel ? 4 : 3;
    if( gs_stMouseManager.iByteCount >= iPacketLen )
    {
        // 임계 영역 시작
        LockForSpinLock( &( gs_stMouseManager.stSpinLock ) );
        
        gs_stMouseManager.stCurrentData.bUSBMouse = 0;
        // 마우스 큐에 마우스 데이터 삽입
        bResult = PutQueue( &gs_stMouseQueue, &gs_stMouseManager.stCurrentData );
        // 임계 영역 끝
        UnlockForSpinLock( &( gs_stMouseManager.stSpinLock ) );
        g_vdwMouseDiag[ 1 ]++;
        if( bResult == FALSE )
            g_vdwMouseDiag[ 2 ]++;
        // 수신된 바이트 수 초기화
        gs_stMouseManager.iByteCount = 0;
    }
    return bResult;
}

BOOL AccumulateMouseDataAndPutQueueUSBWheel( BYTE x, BYTE y, BYTE status, signed char wheel )
{
	MOUSEDATA stData;
	BOOL bResult;

	static BYTE s_bLastUSBStatus = 0;

	stData.bButtonStatusAndFlag = status;
	stData.bXMovement = x;
	stData.bYMovement = y;
	stData.bUSBMouse  = 1;
	stData.wAbsX      = 0;
	stData.wAbsY      = 0;
	stData.cWheel     = wheel;

	if( ( status ^ s_bLastUSBStatus ) & 0x07 )
	{
		g_vdwMouseDiag[ 0 ]++;
		s_bLastUSBStatus = status;
	}

	LockForSpinLock( &( gs_stMouseManager.stSpinLock ) );
	bResult = PutQueue( &gs_stMouseQueue, &stData );
	UnlockForSpinLock( &( gs_stMouseManager.stSpinLock ) );
	if( bResult == FALSE )
		g_vdwMouseDiag[ 2 ]++;

	return bResult;
}

BOOL AccumulateMouseDataAndPutQueueUSB( BYTE x, BYTE y, BYTE status )
{
	return AccumulateMouseDataAndPutQueueUSBWheel( x, y, status, 0 );
}

BOOL AccumulateMouseDataAndPutQueueAbsoluteWheel( WORD wAbsX, WORD wAbsY, BYTE status, signed char wheel )
{
	MOUSEDATA stData;
	BOOL bResult;

	stData.bButtonStatusAndFlag = status;
	stData.bXMovement = 0;
	stData.bYMovement = 0;
	stData.bUSBMouse  = 2;
	stData.wAbsX      = wAbsX;
	stData.wAbsY      = wAbsY;
	stData.cWheel     = wheel;

	LockForSpinLock( &( gs_stMouseManager.stSpinLock ) );
	bResult = PutQueue( &gs_stMouseQueue, &stData );
	UnlockForSpinLock( &( gs_stMouseManager.stSpinLock ) );

	return bResult;
}

BOOL AccumulateMouseDataAndPutQueueAbsolute( WORD wAbsX, WORD wAbsY, BYTE status )
{
	return AccumulateMouseDataAndPutQueueAbsoluteWheel( wAbsX, wAbsY, status, 0 );
}

/**
 *  마우스 큐에서 마우스 데이터를 꺼냄 (절대좌표/상대좌표/휠 모두 지원)
 */
BOOL GetMouseDataFromMouseQueueWheel( BYTE* pbButtonStatus, int* piX,
        int* piY, BOOL* pbIsAbsolute, int* piWheel )
{
    MOUSEDATA stData;
    BOOL bResult;

    if( pbIsAbsolute != NULL )
    {
        *pbIsAbsolute = FALSE;
    }
    if( piWheel != NULL )
    {
        *piWheel = 0;
    }

    // 큐가 비어있으면 데이터를 꺼낼 수 없음
    if( IsQueueEmpty( &( gs_stMouseQueue ) ) == TRUE )
    {
        return FALSE;
    }
    
    // 임계 영역 시작
    LockForSpinLock( &( gs_stMouseManager.stSpinLock ) );
    // 큐에서 데이터를 꺼냄
    bResult = GetQueue( &( gs_stMouseQueue ), &stData );    
    // 임계 영역 끝
    UnlockForSpinLock( &( gs_stMouseManager.stSpinLock ) );
    
    // 데이터를 꺼내지 못했으면 실패
    if( bResult == FALSE )
    {
        return FALSE;
    }

    if( piWheel != NULL )
    {
        *piWheel = ( int ) stData.cWheel;
    }

    if( stData.bUSBMouse == 2 )
    {
        *piX = ( int ) stData.wAbsX;
        *piY = ( int ) stData.wAbsY;
        *pbButtonStatus = stData.bButtonStatusAndFlag & 0x07;
        if( pbIsAbsolute != NULL )
        {
            *pbIsAbsolute = TRUE;
        }
        return TRUE;
    }
    
    if(stData.bUSBMouse == 1)
    {
    	if((stData.bXMovement & 0x80) > 0)
        {
    		*piX = stData.bXMovement | ( 0xFFFFFF00 );
        }
        else
        {
        	*piX = stData.bXMovement;
        }

        if((stData.bYMovement & 0x80) > 0)
        {
            *piY = stData.bYMovement | ( 0xFFFFFF00 );
        }
        else
        {
            *piY = stData.bYMovement;
        }

    	*pbButtonStatus = stData.bButtonStatusAndFlag;
    	return TRUE;
    }

    // 마우스 데이터 분석
    // 마우스 버튼 플래그는 첫 번째 바이트의 하위 3비트에 존재함
    *pbButtonStatus = stData.bButtonStatusAndFlag & 0x7;

    // X, Y의 이동거리 설정
    // X의 부호 비트는 비트 4에 있으며 1로 설정되어있으면 음수임
    *piX = stData.bXMovement & 0xFF;
    if( stData.bButtonStatusAndFlag & 0x10 )
    {
        // 음수이므로 아래 8비트에 X 이동거리를 설정한 후 상위 비트를 모두 1로 만들어
        // 부호 비트를 확장함 
        *piX |= ( 0xFFFFFF00 );
    }
    
    // Y의 부호 비트는 비트 5에 있으며, 1로 설정되었으면 음수임
    // 아래 방향으로 갈수록 Y 값이 증가하는 화면 좌표와 달리 마우스는 위쪽 방향으로 갈수록
    // 값이 증가하므로 계산이 끝난 후 부호를 뒤집음
    *piY = stData.bYMovement & 0xFF;
    if( stData.bButtonStatusAndFlag & 0x20 )
    {
        // 음수이므로 아래 8비트에 Y 이동거리를 설정한 후 상위 비트를 모두 1로 만들어
        // 부호 비트를 확장함 
        *piY |= ( 0xFFFFFF00 );
    }

    // 마우스의 Y축 증감 방향은 화면 좌표와 반대이므로 Y 이동거리에 -하여 방향을 바꿈
    *piY = -*piY;
    return TRUE;
}

BOOL GetMouseDataFromMouseQueueEx( BYTE* pbButtonStatus, int* piX,
        int* piY, BOOL* pbIsAbsolute )
{
    return GetMouseDataFromMouseQueueWheel( pbButtonStatus, piX, piY, pbIsAbsolute, NULL );
}

BOOL GetMouseDataFromMouseQueue( BYTE* pbButtonStatus, int* piRelativeX, 
        int* piRelativeY)
{
    return GetMouseDataFromMouseQueueWheel( pbButtonStatus, piRelativeX, piRelativeY, NULL, NULL );
}

/**
 *  마우스 데이터가 출력 버퍼에 있는지를 반환
 */
BOOL IsMouseDataInOutputBuffer( void )
{
    // 출력 버퍼(포트 0x60을 읽기 전에 먼저 상태 레지스터(포트 0x64)를 읽어서
    // 마우스 데이터인가를 확인, 마우스 데이터는 AUXB 비트(비트 5)가 1로 설정됨
    if( InPortByte( 0x64 ) & 0x20 )
    {
        return TRUE;
    }
    return FALSE;
}
