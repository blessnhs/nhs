/**
 *  file    SerialPort.c
 *  date    2009/06/06
 *  author  kkamagui 
 *          Copyright(c)2008 All rights reserved by kkamagui
 *  brief   시리얼 포트 컨트롤러에 관련된 소스 파일
 */
/**
 *  파일 : SerialPort.c
 *
 *  전체 기능 : COM1 시리얼 포트로 보내고 받기 (115200bps, 8비트, 패리티 없음, 1스톱)
 *    인터럽트를 쓰지 않고 상태 레지스터를 직접 확인한다. QEMU의 시리얼 출력과 디버그 로그에 쓴다
 *
 *  이 파일을 쓰는 곳 : SystemCall.c, Main.c
 */

#include "SerialPort.h"
#include "Utility.h"

// 시리얼 포트를 담당하는 자료구조
static SERIALMANAGER gs_stSerialManager;

/**
 *  시리얼 포트 초기화
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → InitializeSerialPort()
 *  호출하는 곳 : Main()
 *  호출하는 함수 : InitializeMutex(), OutPortByte
 */
void InitializeSerialPort( void )
{
    WORD wPortBaseAddress;

    // 뮤텍스 초기화
    InitializeMutex( &( gs_stSerialManager.stLock ) );
    
    // COM1 시리얼 포트(포트 0x3F8)를 선택하여 초기화
    wPortBaseAddress = SERIAL_PORT_COM1;

    // 인터럽트 활성화 레지스터(포트 0x3F9)에 0을 전송하여 모든 인터럽트를 비활성화
    OutPortByte( wPortBaseAddress + SERIAL_PORT_INDEX_INTERRUPTENABLE, 0 );

    // 통신 속도를 115200으로 설정
    // 라인 제어 레지스터(포트 0x3FB)의 DLAB 비트(비트 7)를 1로 설정하여 
    // 제수 래치 레지스터에 접근
    OutPortByte( wPortBaseAddress + SERIAL_PORT_INDEX_LINECONTROL, 
            SERIAL_LINECONTROL_DLAB );
    // LSB 제수 래치 레지스터(포트 0x3F8)에 재수의 하위 8비트를 전송
    OutPortByte( wPortBaseAddress + SERIAL_PORT_INDEX_DIVISORLATCHLSB, 
            SERIAL_DIVISORLATCH_115200 );
    // MSB 제수 래치 레지스터(포트 0x3F9)에 재수의 상위 8비트를 전송
    OutPortByte( wPortBaseAddress + SERIAL_PORT_INDEX_DIVISORLATCHMSB, 
            // [비트] 나눗수의 상위 8비트. 115200은 나눗수가 1이라 0이 들어간다
            SERIAL_DIVISORLATCH_115200 >> 8 );
    
    // 송수신 방법을 설정 
    // 라인 제어 레지스터(포트 0x3FB)에 통신 방법을 8비트, 패러티 없음(No Parity),
    // 1 Stop 비트로 설정하고, 제수 래치 레지스터 사용이 끝났으므로 DLAB 비트를 
    // 0으로 설정
    OutPortByte( wPortBaseAddress + SERIAL_PORT_INDEX_LINECONTROL, 
            // [비트] 8비트 + 패리티 없음 + 1스톱. DLAB(비트 7)이 0이 되어 보통 레지스터로 돌아온다
            SERIAL_LINECONTROL_8BIT | SERIAL_LINECONTROL_NOPARITY | 
            SERIAL_LINECONTROL_1BITSTOP );
    
    // FIFO의 인터럽트 발생 시점을 14바이트로 설정
    OutPortByte( wPortBaseAddress + SERIAL_PORT_INDEX_FIFOCONTROL, 
            // [비트] FIFO 켜기(비트 0) + 14바이트가 모이면 알림(비트 7~6)
            SERIAL_FIFOCONTROL_FIFOENABLE | SERIAL_FIFOCONTROL_14BYTEFIFO );
}

/**
 *  보내기 FIFO가 비었는가
 *
 *  입력   : 없음
 *  반환   : BOOL - 비어 있어 16바이트를 더 보낼 수 있으면 TRUE
 *  콜스택 : 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → SendSerialData() → IsSerialTransmitterBufferEmpty()
 *           또는 부트로더 → START → Main() → InitializeSystemCall() → (콜백) SystemCallEntryPoint → ProcessSystemCall() → SendSerialData() → IsSerialTransmitterBufferEmpty()
 *  호출하는 곳 : SendSerialData()
 *  호출하는 함수 : InPortByte
 */
static BOOL IsSerialTransmitterBufferEmpty( void )
{
    BYTE bData;
    
    // 라인 상태 레지스터(포트 0x3FD)를 읽은 뒤 TBE 비트(비트 1)을 확인하여 
    // 송신 FIFO가 비어있는지 확인
    bData = InPortByte( SERIAL_PORT_COM1 + SERIAL_PORT_INDEX_LINESTATUS );
    // [비트] 라인 상태의 비트 5(THRE)만 골라 본다
    if( ( bData & SERIAL_LINESTATUS_TRANSMITBUFFEREMPTY ) == 
        SERIAL_LINESTATUS_TRANSMITBUFFEREMPTY )
    {
        return TRUE;
    }
    return FALSE;
}

/**
 *  시리얼 포트로 데이터를 송신
 *
 *  기능   : FIFO가 빌 때마다 최대 16바이트씩 넣는다. 모두 보낼 때까지 돌아오지 않는다
 *  입력   : pbBuffer (BYTE*) - 보낼 데이터
 *           iSize (int) - 바이트 수
 *  반환   : 없음
 *  콜스택 : 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → SendSerialData()
 *           또는 부트로더 → START → Main() → InitializeSystemCall() → (콜백) SystemCallEntryPoint → ProcessSystemCall() → SendSerialData()
 *  호출하는 곳 : ProcessSystemCall()
 *  호출하는 함수 : Lock(), IsSerialTransmitterBufferEmpty(), Sleep(), OutPortByte, Unlock()
 */
void SendSerialData( BYTE* pbBuffer, int iSize )
{
    int iSentByte;
    int iTempSize;
    int j;
    
    // 동기화
    Lock( &( gs_stSerialManager.stLock ) );
    
    // 요청한 바이트 수만큼 보낼 때까지 반복
    iSentByte = 0;
    while( iSentByte < iSize )
    {
        // 송신 FIFO에 데이터가 남아있다면 다 전송될 때까지 대기
        while( IsSerialTransmitterBufferEmpty() == FALSE )
        {
            Sleep( 0 );
        }
        
        // 전송할 데이터 중에서 남은 크기와 FIFO의 최대 크기(16 바이트)를 
        // 비교한 후, 작은 것을 선택하여 송신 시리얼 포트를 채움
        iTempSize = MIN( iSize - iSentByte, SERIAL_FIFOMAXSIZE );
        for( j = 0 ; j < iTempSize ; j++ )
        {
            // 송신 버퍼 레지스터(포트 0x3F8)에 한 바이트를 전송
            OutPortByte( SERIAL_PORT_COM1 + SERIAL_PORT_INDEX_TRANSMITBUFFER, 
                    pbBuffer[ iSentByte + j ] );
        }
        iSentByte += iTempSize;
    }

    // 동기화
    Unlock( &( gs_stSerialManager.stLock ) );
}

/**
 *  받은 데이터가 있는가
 *
 *  입력   : 없음
 *  반환   : BOOL - 읽을 바이트가 있으면 TRUE
 *  콜스택 : 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → ReceiveSerialData() → IsSerialReceiveBufferFull()
 *           또는 부트로더 → START → Main() → InitializeSystemCall() → (콜백) SystemCallEntryPoint → ProcessSystemCall() → ReceiveSerialData() → IsSerialReceiveBufferFull()
 *  호출하는 곳 : ReceiveSerialData()
 *  호출하는 함수 : InPortByte
 */
static BOOL IsSerialReceiveBufferFull( void )
{
    BYTE bData;
    
    // 라인 상태 레지스터(포트 0x3FD)를 읽은 뒤 RxRD 비트(비트 0)을 확인하여 
    // 수신 FIFO에 데이터가 있는지 확인
    bData = InPortByte( SERIAL_PORT_COM1 + SERIAL_PORT_INDEX_LINESTATUS );
    // [비트] 라인 상태의 비트 0(RxRD)만 골라 본다
    if( ( bData & SERIAL_LINESTATUS_RECEIVEDDATAREADY ) == 
        SERIAL_LINESTATUS_RECEIVEDDATAREADY )
    {
        return TRUE;
    }
    return FALSE;
}

/**
 *  시리얼 포트에서 데이터를 읽음
 *
 *  기능   : 기다리지 않고 지금 와 있는 만큼만 읽는다
 *  입력   : iSize (int) - 버퍼 크기
 *  출력   : pbBuffer (BYTE*) - 받은 데이터
 *  반환   : int - 읽은 바이트 수
 *  콜스택 : 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → ReceiveSerialData()
 *           또는 부트로더 → START → Main() → InitializeSystemCall() → (콜백) SystemCallEntryPoint → ProcessSystemCall() → ReceiveSerialData()
 *  호출하는 곳 : ProcessSystemCall()
 *  호출하는 함수 : Lock(), IsSerialReceiveBufferFull(), InPortByte, Unlock()
 */
int ReceiveSerialData( BYTE* pbBuffer, int iSize )
{
    int i;
    
    // 동기화
    Lock( &( gs_stSerialManager.stLock ) );
    
    // 루프를 돌면서 현재 버퍼에 있는 데이터를 읽어서 반환
    for( i = 0 ; i < iSize ; i++ )
    {
        // 버퍼에 데이터가 없으면 중지
        if( IsSerialReceiveBufferFull() == FALSE )
        {
            break;
        }
        // 수신 버퍼 레지스터(포트 0x3F8)에서 한 바이트를 읽음
        pbBuffer[ i ] = InPortByte( SERIAL_PORT_COM1 + 
                                     SERIAL_PORT_INDEX_RECEIVEBUFFER );
    }
    
    // 동기화
    Unlock( &( gs_stSerialManager.stLock ) );

    // 읽은 데이터의 개수를 반환
    return i;
}

/**
 *  시리얼 포트 컨트롤러의 FIFO를 초기화
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → ClearSerialFIFO()
 *           또는 부트로더 → START → Main() → InitializeSystemCall() → (콜백) SystemCallEntryPoint → ProcessSystemCall() → ClearSerialFIFO()
 *  호출하는 곳 : ProcessSystemCall()
 *  호출하는 함수 : Lock(), OutPortByte, Unlock()
 */
void ClearSerialFIFO( void )
{
    // 동기화
    Lock( &( gs_stSerialManager.stLock ) );
    
    // 송수신 FIFO를 모두 비우고 버퍼에 데이터가 14바이트 찼을 때 인터럽트가 
    // 발생하도록 FIFO 제어 레지스터(포트 0x3FA)에 설정 값을 전송
    OutPortByte( SERIAL_PORT_COM1 + SERIAL_PORT_INDEX_FIFOCONTROL, 
        // [비트] 두 값의 비트를 합친다
        SERIAL_FIFOCONTROL_FIFOENABLE | SERIAL_FIFOCONTROL_14BYTEFIFO |
        // [비트] SERIAL_FIFOCONTROL_CLEARRECEIVEFIFO, SERIAL_FIFOCONTROL_CLEARTRANSMITFIFO 표시를 함께 쓴다
        SERIAL_FIFOCONTROL_CLEARRECEIVEFIFO | SERIAL_FIFOCONTROL_CLEARTRANSMITFIFO );
    
    // 동기화
    Unlock( &( gs_stSerialManager.stLock ) );
}
