/**
 *  파일 : Keyboard.c
 *
 *  전체 기능 : 키보드 입력. PS/2 키보드 컨트롤러(8042)와 USB 키보드의 키를 하나의 키 큐로 모은다
 *      - PS/2 : 인터럽트(IRQ 1) → 스캔 코드 → 표로 글자 변환(Shift, Caps Lock, Num Lock 반영) → 키 큐
 *      - USB  : USB/HID 드라이버 → keyboard_keyPressedEvent() → 키 큐
 *    키 큐에서 꺼낸 키는 창 관리자 태스크가 맨 위 창에 보낸다. F12를 누르면 멈춤 원인을 찾는 기록을 남긴다
 *    8042의 포트 : 0x60 = 데이터, 0x64 = 상태(읽기) / 명령(쓰기)
 *
 *  이 파일을 쓰는 곳 : Mouse.c, HID/usb_hid.c, InterruptHandler.c, Main.c, ConsoleShell.c, Console.c, WindowManagerTask.c, Bluetooth.c
 */

#include "Types.h"
#include "AssemblyUtility.h"
#include "Keyboard.h"
#include "ACPI.h"
#include "Queue.h"
#include "Synchronization.h"
#include "./HID/keyboard_US.h"
#include "DebugLog.h"

////////////////////////////////////////////////////////////////////////////////
//
// 키보드 컨트롤러 및 키보드 제어에 관련된 함수들 
//
////////////////////////////////////////////////////////////////////////////////
/**
 *  출력 버퍼(포트 0x60)에 수신된 데이터가 있는지 여부를 반환
 *
 *  입력   : 없음
 *  반환   : BOOL - 읽을 데이터가 있으면 TRUE
 *  콜스택 : CPU 인터럽트 → ISRKeyboard → KeyboardHandler() → IsOutputBufferFull()
 *           또는 부트로더 → START → Main() → EnableMouseInterrupt() → IsOutputBufferFull()
 *  호출하는 곳 : WaitForACKAndPutOtherScanCode(), GetKeyboardScanCode(), EnableA20Gate(), KeyboardHandler(), MouseHandler(), ActivateMouse(), EnableMouseInterrupt()
 *  호출하는 함수 : InPortByte
 */
BOOL IsOutputBufferFull( void )
{
    // 상태 레지스터(포트 0x64)에서 읽은 값에 출력 버퍼 상태 비트(비트 0)가
    // 1로 설정되어 있으면 출력 버퍼에 키보드가 전송한 데이터가 존재함
    // [비트] 상태 레지스터의 비트 0 : 출력 버퍼에 데이터가 있다
    if( InPortByte( 0x64 ) & 0x01 )
    {
        return TRUE;
    }
    return FALSE;
}

/**
 *  입력 버퍼(포트 0x60)에 프로세서가 쓴 데이터가 남아있는지 여부를 반환
 *
 *  입력   : 없음
 *  반환   : BOOL - 아직 처리하지 않은 데이터가 있으면 TRUE (더 쓰면 안 된다)
 *  콜스택 : 부트로더 → START → Main() → ChangeKeyboardLED() → IsInputBufferFull()
 *           또는 CPU 인터럽트 → ISRKeyboard → KeyboardHandler() → ConvertScanCodeAndPutQueue() → ConvertScanCodeToASCIICode() → UpdateCombinationKeyStatusAndLED() → ChangeKeyboardLED() → IsInputBufferFull()
 *  호출하는 곳 : ActivateKeyboard(), ChangeKeyboardLED(), EnableA20Gate(), SendMouseCommand(), ActivateMouse(), EnableMouseInterrupt()
 *  호출하는 함수 : InPortByte
 */
BOOL IsInputBufferFull( void )
{
    // 상태 레지스터(포트 0x64)에서 읽은 값에 입력 버퍼 상태 비트(비트 1)가
    // 1로 설정되어 있으면 아직 키보드가 데이터를 가져가지 않았음
    // [비트] 상태 레지스터의 비트 1 : 입력 버퍼가 차 있다
    if( InPortByte( 0x64 ) & 0x02 )
    {
        return TRUE;
    }
    return FALSE;
}

/**
 *  ACK를 기다림
 *
 *  기능   : ACK가 아닌 다른 코드는 키보드 데이터와 마우스 데이터를 구분하여 큐에 삽입
 *  입력   : 없음
 *  반환   : BOOL - ACK(0xFA)를 받았으면 TRUE, 응답이 없거나 재전송 요청이면 FALSE
 *  콜스택 : 부트로더 → START → Main() → ChangeKeyboardLED() → WaitForACKAndPutOtherScanCode()
 *           또는 CPU 인터럽트 → ISRKeyboard → KeyboardHandler() → ConvertScanCodeAndPutQueue() → ConvertScanCodeToASCIICode() → UpdateCombinationKeyStatusAndLED() → ChangeKeyboardLED() → WaitForACKAndPutOtherScanCode()
 *  호출하는 곳 : ActivateKeyboard(), ChangeKeyboardLED(), SendMouseCommand(), ActivateMouse()
 *  호출하는 함수 : InPortByte, IsOutputBufferFull(), IsMouseDataInOutputBuffer(), ConvertScanCodeAndPutQueue(), AccumulateMouseDataAndPutQueue()
 */
BOOL WaitForACKAndPutOtherScanCode( void )
{
    int i, j;
    BYTE bData;
    BOOL bResult = FALSE;
    BOOL bMouseData;

    if( InPortByte( 0x64 ) == 0xFF )
    {
        return FALSE;
    }
    
    // ACK가 오기 전에 키보드 출력 버퍼(포트 0x60)에 키 데이터가 저장되어 있을 수 있으므로
    // 실제 출력 버퍼에 데이터가 도착하는 동안에만 최대 16바이트까지 수신하여 ACK를 확인
    for( j = 0 ; j < 16 ; j++ )
    {
        BOOL bReady = FALSE;
        for( i = 0 ; i < 0x1800 ; i++ )
        {
            if( IsOutputBufferFull() == TRUE )
            {
                bReady = TRUE;
                break;
            }
        }
        // 타임아웃 시 빈 포트(0x60)를 읽어 큐에 쓰레기 데이터를 넣거나 100회 반복하지 않고 즉시 종료!
        if( bReady == FALSE )
        {
            break;
        }
             
        if( IsMouseDataInOutputBuffer() == TRUE )
        {
            bMouseData = TRUE;
        }
        else
        {
            bMouseData = FALSE;
        }
            
        bData = InPortByte( 0x60 );
        if( bData == 0xFA )
        {
            bResult = TRUE;
            break;
        }
        else if( bData == 0xFE || bData == 0xFF )
        {
            break;
        }
        else
        {
            if( bMouseData == FALSE )
            {
                ConvertScanCodeAndPutQueue( bData );
            }
            else
            {
            	AccumulateMouseDataAndPutQueue( bData );
            }
        }
    }
    return bResult;
}

/**
 *  키보드를 활성화 함
 *
 *  기능   : 키보드 포트를 켜고(0xAE) 키보드에 시작 명령(0xF4)을 보낸다. 키보드 컨트롤러가 없는 PC면 바로 돌아온다
 *  입력   : 없음
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → InitializeKeyboard() → ActivateKeyboard()
 *  호출하는 곳 : InitializeKeyboard()
 *  호출하는 함수 : InPortByte, SetInterruptFlag(), OutPortByte, IsInputBufferFull(), WaitForACKAndPutOtherScanCode()
 */
BOOL ActivateKeyboard( void )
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
    
    // 컨트롤 레지스터(포트 0x64)에 키보드 활성화 커맨드(0xAE)를 전달하여 키보드 디바이스 활성화
    OutPortByte( 0x64, 0xAE );
        
    for( i = 0 ; i < 0x1800 ; i++ )
    {
        if( IsInputBufferFull() == FALSE )
        {
            break;
        }
    }
    // 입력 버퍼(포트 0x60)로 키보드 활성화(0xF4) 커맨드를 전달하여 키보드로 전송
    OutPortByte( 0x60, 0xF4 );
    
    // ACK가 올 때까지 대기함
    bResult = WaitForACKAndPutOtherScanCode();
    
    // 이전 인터럽트 상태 복원
    SetInterruptFlag( bPreviousInterrupt );
    return bResult;
}

/**
 *  출력 버퍼(포트 0x60)에서 키를 읽음
 *
 *  입력   : 없음
 *  반환   : BYTE - 스캔 코드
 *  주의   : 데이터가 올 때까지 계속 돈다
 *  콜스택 : CPU 인터럽트 → ISRKeyboard → KeyboardHandler() → GetKeyboardScanCode()
 *  호출하는 곳 : KeyboardHandler(), MouseHandler()
 *  호출하는 함수 : IsOutputBufferFull(), InPortByte
 */
BYTE GetKeyboardScanCode( void )
{
    // 출력 버퍼(포트 0x60)에 데이터가 있을 때까지 대기
    while( IsOutputBufferFull() == FALSE )
    {
        ;
    }
    return InPortByte( 0x60 );
}

/**
 *  키보드 LED의 ON/OFF를 변경
 *
 *  입력   : bCapsLockOn (BOOL) - Caps Lock LED
 *           bNumLockOn (BOOL) - Num Lock LED
 *           bScrollLockOn (BOOL) - Scroll Lock LED
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → ChangeKeyboardLED()
 *           또는 CPU 인터럽트 → ISRKeyboard → KeyboardHandler() → ConvertScanCodeAndPutQueue() → ConvertScanCodeToASCIICode() → UpdateCombinationKeyStatusAndLED() → ChangeKeyboardLED()
 *  호출하는 곳 : UpdateCombinationKeyStatusAndLED(), Main()
 *  호출하는 함수 : SetInterruptFlag(), IsInputBufferFull(), OutPortByte, WaitForACKAndPutOtherScanCode()
 */
BOOL ChangeKeyboardLED( BOOL bCapsLockOn, BOOL bNumLockOn, BOOL bScrollLockOn )
{
    int i, j;
    BOOL bPreviousInterrupt;
    BOOL bResult;
    BYTE bData;
    
    // 인터럽트 불가
    bPreviousInterrupt = SetInterruptFlag( FALSE );    
        
    // 키보드에 LED 변경 커맨드 전송하고 커맨드가 처리될 때까지 대기
    for( i = 0 ; i < 0xFFFF ; i++ )
    {
        // 출력 버퍼(포트 0x60)가 비었으면 커맨드 전송 가능
        if( IsInputBufferFull() == FALSE )
        {
            break;
        }
    }
    
    // 출력 버퍼(포트 0x60)로 LED 상태 변경 커맨드(0xED) 전송
    OutPortByte( 0x60, 0xED );
    for( i = 0 ; i < 0xFFFF ; i++ )
    {
        // 입력 버퍼(포트 0x60)가 비어있으면 키보드가 커맨드를 가져간 것임
        if( IsInputBufferFull() == FALSE )
        {
            break;
        }
    }
    
    // ACK가 올때까지 대기함
    bResult = WaitForACKAndPutOtherScanCode();

    if( bResult == FALSE )
    {
        // 이전 인터럽트 상태 복원
        SetInterruptFlag( bPreviousInterrupt );
        return FALSE;
    }
    
    // LED 변경 값을 키보드로 전송하고 데이터가 처리가 완료될 때까지 대기
    // [비트] 비트 2 = Caps Lock, 비트 1 = Num Lock, 비트 0 = Scroll Lock
    OutPortByte( 0x60, ( bCapsLockOn << 2 ) | ( bNumLockOn << 1 ) | bScrollLockOn );
    for( i = 0 ; i < 0xFFFF ; i++ )
    {
        // 입력 버퍼(포트 0x60)가 비어있으면 키보드가 LED 데이터를 가져간 것임
        if( IsInputBufferFull() == FALSE )
        {
            break;
        }
    }
    
    // ACK가 올 때까지 대기함
    bResult = WaitForACKAndPutOtherScanCode();

    // 이전 인터럽트 상태 복원
    SetInterruptFlag( bPreviousInterrupt );
    return bResult;
}

/**
 *  A20 게이트를 활성화
 *
 *  기능   : 예전 PC에서 1MB가 넘는 주소를 쓰려고 켜던 선이다. UEFI PC에서는 이미 켜져 있다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : OutPortByte, IsOutputBufferFull(), InPortByte, IsInputBufferFull()
 */
void EnableA20Gate( void )
{
    BYTE bOutputPortData;
    int i;
    
    // 컨트롤 레지스터(포트 0x64)에 키보드 컨트롤러의 출력 포트 값을 읽는 커맨드(0xD0) 전송
    OutPortByte( 0x64, 0xD0 );
    
    // 출력 포트의 데이터를 기다렸다가 읽음
    for( i = 0 ; i < 0xFFFF ; i++ )
    {
        // 출력 버퍼(포트 0x60)가 차있으면 데이터를 읽을 수 있음 
        if( IsOutputBufferFull() == TRUE )
        {
            break;
        }
    }
    // 출력 포트(포트 0x60)에 수신된 키보드 컨트롤러의 출력 포트 값을 읽음
    bOutputPortData = InPortByte( 0x60 );
    
    // A20 게이트 비트 설정
    // [비트] 비트 0(프로세서 리셋)이 0이 되면 PC가 다시 시작하므로 1로 유지한다
    bOutputPortData |= 0x01;
    
    // 입력 버퍼(포트 0x60)에 데이터가 비어있으면 출력 포트에 값을 쓰는 커맨드와 출력 포트 데이터 전송
    for( i = 0 ; i < 0xFFFF ; i++ )
    {
        // 입력 버퍼(포트 0x60)가 비었으면 커맨드 전송 가능
        if( IsInputBufferFull() == FALSE )
        {
            break;
        }
    }
    
    // 커맨드 레지스터(0x64)에 출력 포트 설정 커맨드(0xD1)을 전달
    OutPortByte( 0x64, 0xD1 );
    
    // 입력 버퍼(0x60)에 A20 게이트 비트가 1로 설정된 값을 전달
    OutPortByte( 0x60, bOutputPortData );
}

/**
 *  프로세서를 리셋(Reset)
 *
 *  기능   : 돌아오지 않는다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] Shutdown() → Reboot()
 *  호출하는 곳 : Shutdown()
 *  호출하는 함수 : ACPI_Reboot()
 */
void Reboot( void )
{
    ACPI_Reboot();
}

////////////////////////////////////////////////////////////////////////////////
//
// 스캔 코드를 ASCII 코드로 변환하는 기능에 관련된 함수들
//
////////////////////////////////////////////////////////////////////////////////
// 키보드 상태를 관리하는 키보드 매니저
static KEYBOARD_DEVICE gs_stKeyboardManager = { 0, };
// 키를 저장하는 큐와 버퍼 정의
static QUEUE gs_stKeyQueue;
static KEY_DATA gs_vstKeyQueueBuffer[ KEY_MAXQUEUECOUNT ];

// 스캔 코드를 ASCII 코드로 변환하는 테이블
KEY_MAPPING_TABLE gs_vstKeyMappingTable[ KEY_MAPPINGTABLEMAXCOUNT ] =
{
    /*  0   */  {   KEY_NONE        ,   KEY_NONE        },
    /*  1   */  {   KEY_ESC         ,   KEY_ESC         },
    /*  2   */  {   '1'             ,   '!'             },
    /*  3   */  {   '2'             ,   '@'             },
    /*  4   */  {   '3'             ,   '#'             },
    /*  5   */  {   '4'             ,   '$'             },
    /*  6   */  {   '5'             ,   '%'             },
    /*  7   */  {   '6'             ,   '^'             },
    /*  8   */  {   '7'             ,   '&'             },
    /*  9   */  {   '8'             ,   '*'             },
    /*  10  */  {   '9'             ,   '('             },
    /*  11  */  {   '0'             ,   ')'             },
    /*  12  */  {   '-'             ,   '_'             },
    /*  13  */  {   '='             ,   '+'             },
    /*  14  */  {   KEY_BACKSPACE   ,   KEY_BACKSPACE   },
    /*  15  */  {   KEY_TAB         ,   KEY_TAB         },
    /*  16  */  {   'q'             ,   'Q'             },
    /*  17  */  {   'w'             ,   'W'             },
    /*  18  */  {   'e'             ,   'E'             },
    /*  19  */  {   'r'             ,   'R'             },
    /*  20  */  {   't'             ,   'T'             },
    /*  21  */  {   'y'             ,   'Y'             },
    /*  22  */  {   'u'             ,   'U'             },
    /*  23  */  {   'i'             ,   'I'             },
    /*  24  */  {   'o'             ,   'O'             },
    /*  25  */  {   'p'             ,   'P'             },
    /*  26  */  {   '['             ,   '{'             },
    /*  27  */  {   ']'             ,   '}'             },
    /*  28  */  {   '\n'            ,   '\n'            },
    /*  29  */  {   KEY_CTRL        ,   KEY_CTRL        },
    /*  30  */  {   'a'             ,   'A'             },
    /*  31  */  {   's'             ,   'S'             },
    /*  32  */  {   'd'             ,   'D'             },
    /*  33  */  {   'f'             ,   'F'             },
    /*  34  */  {   'g'             ,   'G'             },
    /*  35  */  {   'h'             ,   'H'             },
    /*  36  */  {   'j'             ,   'J'             },
    /*  37  */  {   'k'             ,   'K'             },
    /*  38  */  {   'l'             ,   'L'             },
    /*  39  */  {   ';'             ,   ':'             },
    /*  40  */  {   '\''            ,   '\"'            },
    /*  41  */  {   '`'             ,   '~'             },
    /*  42  */  {   KEY_LSHIFT      ,   KEY_LSHIFT      },
    /*  43  */  {   '\\'            ,   '|'             },
    /*  44  */  {   'z'             ,   'Z'             },
    /*  45  */  {   'x'             ,   'X'             },
    /*  46  */  {   'c'             ,   'C'             },
    /*  47  */  {   'v'             ,   'V'             },
    /*  48  */  {   'b'             ,   'B'             },
    /*  49  */  {   'n'             ,   'N'             },
    /*  50  */  {   'm'             ,   'M'             },
    /*  51  */  {   ','             ,   '<'             },
    /*  52  */  {   '.'             ,   '>'             },
    /*  53  */  {   '/'             ,   '?'             },
    /*  54  */  {   KEY_RSHIFT      ,   KEY_RSHIFT      },
    /*  55  */  {   '*'             ,   '*'             },
    /*  56  */  {   KEY_LALT        ,   KEY_LALT        },
    /*  57  */  {   ' '             ,   ' '             },
    /*  58  */  {   KEY_CAPSLOCK    ,   KEY_CAPSLOCK    },
    /*  59  */  {   KEY_F1          ,   KEY_F1          },
    /*  60  */  {   KEY_F2          ,   KEY_F2          },
    /*  61  */  {   KEY_F3          ,   KEY_F3          },
    /*  62  */  {   KEY_F4          ,   KEY_F4          },
    /*  63  */  {   KEY_F5          ,   KEY_F5          },
    /*  64  */  {   KEY_F6          ,   KEY_F6          },
    /*  65  */  {   KEY_F7          ,   KEY_F7          },
    /*  66  */  {   KEY_F8          ,   KEY_F8          },
    /*  67  */  {   KEY_F9          ,   KEY_F9          },
    /*  68  */  {   KEY_F10         ,   KEY_F10         },
    /*  69  */  {   KEY_NUMLOCK     ,   KEY_NUMLOCK     },
    /*  70  */  {   KEY_SCROLLLOCK  ,   KEY_SCROLLLOCK  },
    
    /*  71  */  {   KEY_HOME        ,   '7'             },
    /*  72  */  {   KEY_UP          ,   '8'             },
    /*  73  */  {   KEY_PAGEUP      ,   '9'             },
    /*  74  */  {   '-'             ,   '-'             },
    /*  75  */  {   KEY_LEFT        ,   '4'             },
    /*  76  */  {   KEY_CENTER      ,   '5'             },
    /*  77  */  {   KEY_RIGHT       ,   '6'             },
    /*  78  */  {   '+'             ,   '+'             },
    /*  79  */  {   KEY_END         ,   '1'             },
    /*  80  */  {   KEY_DOWN        ,   '2'             },
    /*  81  */  {   KEY_PAGEDOWN    ,   '3'             },
    /*  82  */  {   KEY_INS         ,   '0'             },
    /*  83  */  {   KEY_DEL         ,   '.'             },
    /*  84  */  {   KEY_NONE        ,   KEY_NONE        },
    /*  85  */  {   KEY_NONE        ,   KEY_NONE        },
    /*  86  */  {   KEY_NONE        ,   KEY_NONE        },
    /*  87  */  {   KEY_F11         ,   KEY_F11         },
    /*  88  */  {   KEY_F12         ,   KEY_F12         }   
};

/**
 *  스캔 코드가 알파벳 범위인지 여부를 반환
 *
 *  입력   : bScanCode (BYTE) - 스캔 코드 (비트 7을 지운 값)
 *  반환   : BOOL - 알파벳이면 TRUE
 *  콜스택 : CPU 인터럽트 → ISRKeyboard → KeyboardHandler() → ConvertScanCodeAndPutQueue() → ConvertScanCodeToASCIICode() → IsUseCombinedCode() → IsAlphabetScanCode()
 *           또는 부트로더 → START → Main() → ChangeKeyboardLED() → WaitForACKAndPutOtherScanCode() → ConvertScanCodeAndPutQueue() → ConvertScanCodeToASCIICode() → IsUseCombinedCode() → IsAlphabetScanCode()
 *  호출하는 곳 : IsNumberOrSymbolScanCode(), IsUseCombinedCode()
 */
BOOL IsAlphabetScanCode( BYTE bScanCode )
{
    // 변환 테이블을 값을 직접 읽어서 알파벳 범위인지 확인
    if( ( 'a' <= gs_vstKeyMappingTable[ bScanCode ].bNormalCode ) &&
        ( gs_vstKeyMappingTable[ bScanCode ].bNormalCode <= 'z' ) )
    {
        return TRUE;
    }
    return FALSE;
}

/**
 *  숫자 또는 기호 범위인지 여부를 반환
 *
 *  입력   : bScanCode (BYTE) - 키보드가 보낸 스캔 코드 (비트 7이 1이면 키를 뗀 것)
 *  반환   : BOOL - 숫자나 기호 키면 TRUE
 *  콜스택 : CPU 인터럽트 → ISRKeyboard → KeyboardHandler() → ConvertScanCodeAndPutQueue() → ConvertScanCodeToASCIICode() → IsUseCombinedCode() → IsNumberOrSymbolScanCode()
 *           또는 부트로더 → START → Main() → ChangeKeyboardLED() → WaitForACKAndPutOtherScanCode() → ConvertScanCodeAndPutQueue() → ConvertScanCodeToASCIICode() → IsUseCombinedCode() → IsNumberOrSymbolScanCode()
 *  호출하는 곳 : IsUseCombinedCode()
 *  호출하는 함수 : IsAlphabetScanCode()
 */
BOOL IsNumberOrSymbolScanCode( BYTE bScanCode )
{
    // 숫자 패드나 확장 키 범위를 제외한 범위(스캔 코드 2~53)에서 영문자가 아니면
    // 숫자 또는 기호임
    if( ( 2 <= bScanCode ) && ( bScanCode <= 53 ) && 
        ( IsAlphabetScanCode( bScanCode ) == FALSE ) )
    {
        return TRUE;
    }
    
    return FALSE;
}

/**
 *  숫자 패드 범위인지 여부를 반환
 *
 *  입력   : bScanCode (BYTE) - 키보드가 보낸 스캔 코드 (비트 7이 1이면 키를 뗀 것)
 *  반환   : BOOL - 숫자 패드의 키면 TRUE
 *  콜스택 : CPU 인터럽트 → ISRKeyboard → KeyboardHandler() → ConvertScanCodeAndPutQueue() → ConvertScanCodeToASCIICode() → IsUseCombinedCode() → IsNumberPadScanCode()
 *           또는 부트로더 → START → Main() → ChangeKeyboardLED() → WaitForACKAndPutOtherScanCode() → ConvertScanCodeAndPutQueue() → ConvertScanCodeToASCIICode() → IsUseCombinedCode() → IsNumberPadScanCode()
 *  호출하는 곳 : IsUseCombinedCode()
 */
BOOL IsNumberPadScanCode( BYTE bScanCode )
{
    // 숫자 패드는 스캔 코드의 71~83에 있음
    if( ( 71 <= bScanCode ) && ( bScanCode <= 83 ) )
    {
        return TRUE;
    }
    
    return FALSE;
}

/**
 *  조합된 키 값을 사용해야 하는지 여부를 반환
 *
 *  입력   : bScanCode (BOOL) - 키보드가 보낸 스캔 코드 (비트 7이 1이면 키를 뗀 것)
 *  반환   : BOOL - Shift나 Lock 키 때문에 두 번째 글자(대문자, 기호)를 써야 하면 TRUE
 *  콜스택 : CPU 인터럽트 → ISRKeyboard → KeyboardHandler() → ConvertScanCodeAndPutQueue() → ConvertScanCodeToASCIICode() → IsUseCombinedCode()
 *           또는 부트로더 → START → Main() → ChangeKeyboardLED() → WaitForACKAndPutOtherScanCode() → ConvertScanCodeAndPutQueue() → ConvertScanCodeToASCIICode() → IsUseCombinedCode()
 *  호출하는 곳 : ConvertScanCodeToASCIICode()
 *  호출하는 함수 : IsAlphabetScanCode(), IsNumberOrSymbolScanCode(), IsNumberPadScanCode()
 */
BOOL IsUseCombinedCode( BOOL bScanCode )
{
    BYTE bDownScanCode;
    BOOL bUseCombinedKey;
    
    // [비트] 비트 7(뗌 표시)을 지워 키 번호만 남긴다
    bDownScanCode = bScanCode & 0x7F;
    
    // 알파벳 키라면 Shift 키와 Caps Lock의 영향을 받음
    if( IsAlphabetScanCode( bDownScanCode ) == TRUE )
    {
        // 만약 Shift 키와 Caps Lock 키 중에 하나만 눌러져있으면 조합된 키를 되돌려 줌
        // [비트] Shift와 Caps Lock 가운데 하나만 켜져 있을 때 대문자다 (둘 다면 다시 소문자)
        if( gs_stKeyboardManager.bShiftDown ^ gs_stKeyboardManager.bCapsLockOn )
        {
            bUseCombinedKey = TRUE;
        }
        else
        {
            bUseCombinedKey = FALSE;
        }
    }
    // 숫자와 기호 키라면 Shift 키의 영향을 받음
    else if( IsNumberOrSymbolScanCode( bDownScanCode ) == TRUE )
    {
        // Shift 키가 눌러져있으면 조합된 키를 되돌려 줌
        if( gs_stKeyboardManager.bShiftDown == TRUE )
        {
            bUseCombinedKey = TRUE;
        }
        else
        {
            bUseCombinedKey = FALSE;
        }
    }
    // 숫자 패드 키라면 Num Lock 키의 영향을 받음
    // 0xE0만 제외하면 확장 키 코드와 숫자 패드의 코드가 겹치므로, 
    // 확장 키 코드가 수신되지 않았을 때만처리 조합된 코드 사용
    else if( ( IsNumberPadScanCode( bDownScanCode ) == TRUE ) && 
             ( gs_stKeyboardManager.bExtendedCodeIn == FALSE ) )
    {
        // Num Lock 키가 눌러져있으면, 조합된 키를 되돌려 줌
        if( gs_stKeyboardManager.bNumLockOn == TRUE )
        {
            bUseCombinedKey = TRUE;
        }
        else
        {
            bUseCombinedKey = FALSE;
        }
    }

    return bUseCombinedKey;
}

/**
 *  조합 키의 상태를 갱신하고 LED 상태도 동기화 함
 *
 *  입력   : bScanCode (BYTE) - 키보드가 보낸 스캔 코드 (비트 7이 1이면 키를 뗀 것)
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRKeyboard → KeyboardHandler() → ConvertScanCodeAndPutQueue() → ConvertScanCodeToASCIICode() → UpdateCombinationKeyStatusAndLED()
 *           또는 부트로더 → START → Main() → ChangeKeyboardLED() → WaitForACKAndPutOtherScanCode() → ConvertScanCodeAndPutQueue() → ConvertScanCodeToASCIICode() → UpdateCombinationKeyStatusAndLED()
 *  호출하는 곳 : ConvertScanCodeToASCIICode()
 *  호출하는 함수 : ChangeKeyboardLED()
 */
void UpdateCombinationKeyStatusAndLED( BYTE bScanCode )
{
    BOOL bDown; 
    BYTE bDownScanCode;
    BOOL bLEDStatusChanged = FALSE;
    
    // 눌림 또는 떨어짐 상태처리, 최상위 비트(비트 7)가 1이면 키가 떨어졌음을 의미하고
    // 0이면 떨어졌음을 의미함
    // [비트] 비트 7이 1이면 키를 뗀 것이다
    if( bScanCode & 0x80 )
    {
        bDown = FALSE;
        // [비트] 비트 7을 지워 키 번호를 얻는다
        bDownScanCode = bScanCode & 0x7F;
    }
    else
    {
        bDown = TRUE;
        bDownScanCode = bScanCode;
    }
    
    // 조합 키 검색
    // Shift 키의 스캔 코드(42 or 54)이면 Shift 키의 상태 갱신
    if( ( bDownScanCode == 42 ) || ( bDownScanCode == 54 ) )
    {
        gs_stKeyboardManager.bShiftDown = bDown;
    }
    // Caps Lock 키의 스캔 코드(58)이면 Caps Lock의 상태 갱신하고 LED 상태 변경
    else if( ( bDownScanCode == 58 ) && ( bDown == TRUE ) )
    {
        // [비트] 누를 때마다 켜짐과 꺼짐을 뒤집는다
        gs_stKeyboardManager.bCapsLockOn ^= TRUE;
        bLEDStatusChanged = TRUE;
    }
    // Num Lock 키의 스캔 코드(69)이면 Num Lock의 상태를 갱신하고 LED 상태 변경
    else if( ( bDownScanCode == 69 ) && ( bDown == TRUE ) )
    {
        // [비트] Num Lock 상태를 뒤집는다
        gs_stKeyboardManager.bNumLockOn ^= TRUE;
        bLEDStatusChanged = TRUE;
    }
    // Scroll Lock 키의 스캔 코드(70)이면 Scroll Lock의 상태를 갱신하고 LED 상태 변경
    else if( ( bDownScanCode == 70 ) && ( bDown == TRUE ) )
    {
        // [비트] Scroll Lock 상태를 뒤집는다
        gs_stKeyboardManager.bScrollLockOn ^= TRUE;
        bLEDStatusChanged = TRUE;
    }
    
    // LED 상태가 변했으면 키보드로 커맨드를 전송하여 LED를 변경
    if( bLEDStatusChanged == TRUE )
    {
        ChangeKeyboardLED( gs_stKeyboardManager.bCapsLockOn, 
            gs_stKeyboardManager.bNumLockOn, gs_stKeyboardManager.bScrollLockOn );
    }
}

/**
 *  스캔 코드를 ASCII 코드로 변환
 *
 *  기능   : 0xE0으로 시작하는 확장 키(방향키 등)는 두 바이트, 0xE1로 시작하는 Pause는 여러 바이트로 오므로 상태를 기억한다
 *  입력   : bScanCode (BYTE) - 키보드가 보낸 스캔 코드 (비트 7이 1이면 키를 뗀 것)
 *  출력   : pbASCIICode (BYTE*) - 글자 코드 또는 KEY_... 값
 *           pbFlags (BOOL*) - KEY_FLAGS_DOWN(눌림), KEY_FLAGS_EXTENDEDKEY(확장 키)
 *  반환   : BOOL - 키 하나가 완성되었으면 TRUE
 *  콜스택 : CPU 인터럽트 → ISRKeyboard → KeyboardHandler() → ConvertScanCodeAndPutQueue() → ConvertScanCodeToASCIICode()
 *           또는 부트로더 → START → Main() → ChangeKeyboardLED() → WaitForACKAndPutOtherScanCode() → ConvertScanCodeAndPutQueue() → ConvertScanCodeToASCIICode()
 *  호출하는 곳 : ConvertScanCodeAndPutQueue()
 *  호출하는 함수 : IsUseCombinedCode(), UpdateCombinationKeyStatusAndLED()
 */
BOOL ConvertScanCodeToASCIICode( BYTE bScanCode, BYTE* pbASCIICode, BOOL* pbFlags )
{
    BOOL bUseCombinedKey;

    // 이전에 Pause 키가 수신되었다면, Pause의 남은 스캔 코드를 무시
    if( gs_stKeyboardManager.iSkipCountForPause > 0 )
    {
        gs_stKeyboardManager.iSkipCountForPause--;
        return FALSE;
    }
    
    // Pause 키는 특별히 처리
    if( bScanCode == 0xE1 )
    {
        *pbASCIICode = KEY_PAUSE;
        *pbFlags = KEY_FLAGS_DOWN;
        gs_stKeyboardManager.iSkipCountForPause = KEY_SKIPCOUNTFORPAUSE;
        return TRUE;
    }
    // 확장 키 코드가 들어왔을 때, 실제 키 값은 다음에 들어오므로 플래그 설정만 하고 종료
    else if( bScanCode == 0xE0 )
    {
        gs_stKeyboardManager.bExtendedCodeIn = TRUE;
        return FALSE;
    }    
    
    // 조합된 키를 반환해야 하는가?
    bUseCombinedKey = IsUseCombinedCode( bScanCode );

    // 키 값 설정
    if( bUseCombinedKey == TRUE )
    {
        // [비트] 비트 7을 지운 키 번호로 두 번째 글자(Shift)를 찾는다
        *pbASCIICode = gs_vstKeyMappingTable[ bScanCode & 0x7F ].bCombinedCode;
    }
    else
    {
        // [비트] 비트 7을 지운 키 번호로 기본 글자를 찾는다
        *pbASCIICode = gs_vstKeyMappingTable[ bScanCode & 0x7F ].bNormalCode;
    }

    // 확장 키 유무 설정
    if( gs_stKeyboardManager.bExtendedCodeIn == TRUE )
    {
        *pbFlags = KEY_FLAGS_EXTENDEDKEY;
        gs_stKeyboardManager.bExtendedCodeIn = FALSE;
    }
    else
    {
        *pbFlags = 0;
    }
    
    // 눌러짐 또는 떨어짐 유무 설정
    // [비트] 비트 7이 0이면 누른 것이다
    if( ( bScanCode & 0x80 ) == 0 )
    {
        // [비트] 눌림 표시를 더한다
        *pbFlags |= KEY_FLAGS_DOWN;
    }
 
    // 조합 키 눌림 또는 떨어짐 상태를 갱신
    UpdateCombinationKeyStatusAndLED( bScanCode );
    return TRUE;
}

/**
 *  키보드 초기화
 *
 *  입력   : 없음
 *  반환   : BOOL - 키보드가 응답하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → InitializeKeyboard()
 *  호출하는 곳 : Main()
 *  호출하는 함수 : InitializeQueue(), InitializeSpinLock(), ActivateKeyboard()
 */
BOOL InitializeKeyboard( void )
{
    // 큐 초기화
    InitializeQueue( &gs_stKeyQueue, gs_vstKeyQueueBuffer, KEY_MAXQUEUECOUNT, 
            sizeof( KEY_DATA ) );
    
    // 스핀락 초기화
    InitializeSpinLock( &( gs_stKeyboardManager.stSpinLock ) );
    
    return ActivateKeyboard();
}

/**
 *  스캔 코드를 내부적으로 사용하는 키 데이터로 바꾼 후 키 큐에 삽입
 *
 *  입력   : bScanCode (BYTE) - 키보드가 보낸 스캔 코드 (비트 7이 1이면 키를 뗀 것)
 *  반환   : BOOL - 큐에 넣었으면 TRUE
 *  콜스택 : CPU 인터럽트 → ISRKeyboard → KeyboardHandler() → ConvertScanCodeAndPutQueue()
 *           또는 부트로더 → START → Main() → ChangeKeyboardLED() → WaitForACKAndPutOtherScanCode() → ConvertScanCodeAndPutQueue()
 *  호출하는 곳 : WaitForACKAndPutOtherScanCode(), KeyboardHandler(), MouseHandler()
 *  호출하는 함수 : ConvertScanCodeToASCIICode(), DebugLog_TriggerFreezeDump(), LockForSpinLock(), PutQueue(), UnlockForSpinLock()
 */
BOOL ConvertScanCodeAndPutQueue( BYTE bScanCode )
{
    KEY_DATA stData;
    BOOL bResult = FALSE;

    stData.bScanCode = bScanCode;
    if( ConvertScanCodeToASCIICode( bScanCode, &( stData.bASCIICode ), 
            &( stData.bFlags ) ) == TRUE )
    {
        // F12 키 눌림: 멈춤/프리징 즉시 진단 덤프 (화면 배너 + JGOSDBG.LOG)
        // [비트] F12를 누른 순간에만 (뗄 때는 하지 않는다)
        if( stData.bASCIICode == KEY_F12 && ( stData.bFlags & KEY_FLAGS_DOWN ) )
        {
            DebugLog_TriggerFreezeDump( "F12_PS2_DUMP" );
        }

        // 임계 영역 시작
        LockForSpinLock( &( gs_stKeyboardManager.stSpinLock ) );
        
        bResult = PutQueue( &gs_stKeyQueue, &stData );

        // 임계 영역 끝
        UnlockForSpinLock( &( gs_stKeyboardManager.stSpinLock ) );
    }    
    return bResult;
}

/**
 *  이미 변환된 키를 키 큐에 넣기 (USB 키보드용)
 *
 *  입력   : bScanCode (BYTE) - 키보드가 보낸 스캔 코드 (비트 7이 1이면 키를 뗀 것)
 *           AsciiCode (BYTE) - 글자 코드 또는 KEY_... 값
 *           KeyDown (bool) - 키 플래그 (KEY_FLAGS_DOWN이면 눌림)
 *  반환   : BOOL - 큐에 넣었으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → [gs_stOps] OpKeyboard() → usb_hidKeyboardInput() → keyboardInput() → keyboard_keyPressedEvent() → ScanCodeAndPutQueue()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → … → usb_setupHID() → (콜백) parseKeyboardReport() → keyboardInput() → keyboard_keyPressedEvent() → ScanCodeAndPutQueue()
 *  호출하는 곳 : keyboard_keyPressedEvent()
 *  호출하는 함수 : LockForSpinLock(), PutQueue(), UnlockForSpinLock()
 */
BOOL ScanCodeAndPutQueue( BYTE bScanCode,BYTE AsciiCode,bool KeyDown )
{
    KEY_DATA stData;
    BOOL bResult = FALSE;

    stData.bScanCode = bScanCode;
    stData.bASCIICode = AsciiCode;
    stData.bFlags = KeyDown;
    {
        // 임계 영역 시작
        LockForSpinLock( &( gs_stKeyboardManager.stSpinLock ) );

        bResult = PutQueue( &gs_stKeyQueue, &stData );

        // 임계 영역 끝
        UnlockForSpinLock( &( gs_stKeyboardManager.stSpinLock ) );
    }
    return bResult;
}


/**
 *  키 큐에서 데이터를 제거
 *
 *  입력   : 없음
 *  출력   : pstData (KEY_DATA*) - 꺼낸 키 (스캔 코드, 글자 코드, 플래그)
 *  반환   : BOOL - 꺼냈으면 TRUE, 비었으면 FALSE
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → GetCh() → GetKeyFromKeyQueue()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_ReadConsoleA() → GetCh() → GetKeyFromKeyQueue()
 *  호출하는 곳 : GetCh(), ProcessKeyData()
 *  호출하는 함수 : LockForSpinLock(), GetQueue(), UnlockForSpinLock()
 */
BOOL GetKeyFromKeyQueue( KEY_DATA* pstData )
{
    BOOL bResult;
    
    // 임계 영역 시작
    LockForSpinLock( &( gs_stKeyboardManager.stSpinLock ) );

    bResult = GetQueue( &gs_stKeyQueue, pstData );

    // 임계 영역 끝
    UnlockForSpinLock( &( gs_stKeyboardManager.stSpinLock ) );
    return bResult;
}



//usb keyboard function
static bool pressedKeys[_USB_KEY_LAST] = {false};
// 내부 비트: BIT(0)=Scroll, BIT(1)=Num, BIT(2)=Caps
// [FIX] 부팅 시 NumLock ON으로 시작 (기존에는 키패드가 NumLock과 무관하게 항상 숫자였으므로
// 같은 동작을 유지하면서 LED도 실제 상태와 맞춘다)
static uint8_t LED = 0x02;

/**
 *  USB HID 출력 리포트 형식(BIT0=Num, BIT1=Caps, BIT2=Scroll)으로 현재 LED 상태를 반환
 *
 *  입력   : 없음
 *  반환   : uint8_t - USB 키보드에 보낼 LED 값
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → keyboard_getHidLedReport()
 *  호출하는 곳 : Bluetooth_Task(), usb_hidLedWorker(), usb_setupHID(), parseKeyboardReport()
 */
uint8_t keyboard_getHidLedReport(void)
{
    uint8_t report = 0;
    // [비트] 내부 비트 1(Num) → 리포트 비트 0
    if (LED & BIT(1)) report |= BIT(0); // Num Lock
    // [비트] 내부 비트 2(Caps) → 리포트 비트 1
    if (LED & BIT(2)) report |= BIT(1); // Caps Lock
    // [비트] 내부 비트 0(Scroll) → 리포트 비트 2
    if (LED & BIT(0)) report |= BIT(2); // Scroll Lock
    return report;
}

/**
 *  [FIX] NumLock OFF일 때 키패드는 탐색 키로 동작 (PC 표준 동작)
 *
 *  입력   : key (KEY_t) - USB 키보드 드라이버의 키 번호 (USB_KEY_...)
 *  반환   : BYTE - Num Lock이 꺼졌을 때의 키(Home, 방향키 등), 없으면 0
 *  콜스택 : 부트로더 → START → Main() → … → [gs_stOps] OpKeyboard() → usb_hidKeyboardInput() → keyboardInput() → keyboard_keyPressedEvent() → usbKeypadNavigationKey()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → … → usb_setupHID() → (콜백) parseKeyboardReport() → keyboardInput() → keyboard_keyPressedEvent() → usbKeypadNavigationKey()
 *  호출하는 곳 : keyboard_keyPressedEvent()
 */
static BYTE usbKeypadNavigationKey(KEY_t key)
{
    switch (key)
    {
        case USB_KEY_KP7:   return KEY_HOME;
        case USB_KEY_KP8:   return KEY_UP;
        case USB_KEY_KP9:   return KEY_PAGEUP;
        case USB_KEY_KP4:   return KEY_LEFT;
        case USB_KEY_KP6:   return KEY_RIGHT;
        case USB_KEY_KP1:   return KEY_END;
        case USB_KEY_KP2:   return KEY_DOWN;
        case USB_KEY_KP3:   return KEY_PAGEDOWN;
        case USB_KEY_KP0:   return KEY_INS;
        case USB_KEY_KPDOT: return KEY_DEL;
        default:            return 0;
    }
}

/**
 *  USB 키 번호를 커널의 KEY_... 값으로 바꾸기
 *
 *  기능   : 글자가 아닌 키(F1~F12, 방향키, Ctrl 등)에 쓴다
 *  입력   : key (KEY_t) - USB 키보드 드라이버의 키 번호 (USB_KEY_...)
 *  반환   : BYTE - KEY_... 값, 없으면 0
 *  콜스택 : 부트로더 → START → Main() → … → [gs_stOps] OpKeyboard() → usb_hidKeyboardInput() → keyboardInput() → keyboard_keyPressedEvent() → usbKeyToMintKeyCode()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → … → usb_setupHID() → (콜백) parseKeyboardReport() → keyboardInput() → keyboard_keyPressedEvent() → usbKeyToMintKeyCode()
 *  호출하는 곳 : keyboard_keyPressedEvent()
 */
static BYTE usbKeyToMintKeyCode(KEY_t key)
{
    switch (key)
    {
        case USB_KEY_ESC:    return KEY_ESC;
        case USB_KEY_ENTER:
        case USB_KEY_KPEN:   return KEY_ENTER;
        case USB_KEY_BACK:   return KEY_BACKSPACE;
        case USB_KEY_TAB:    return KEY_TAB;
        case USB_KEY_LCTRL:
        case USB_KEY_RCTRL:  return KEY_CTRL;
        case USB_KEY_LSHIFT: return KEY_LSHIFT;
        case USB_KEY_RSHIFT: return KEY_RSHIFT;
        case USB_KEY_LALT:
        case USB_KEY_ALTGR:  return KEY_LALT;
        case USB_KEY_CAPS:   return KEY_CAPSLOCK;
        case USB_KEY_KPMIN:  return '-';
        case USB_KEY_KPPLUS: return '+';
        case USB_KEY_NUM:    return KEY_NUMLOCK;
        case USB_KEY_SCROLL: return KEY_SCROLLLOCK;
        case USB_KEY_PRINT:  return KEY_PRINTSCREEN;
        case USB_KEY_PAUSE:  return KEY_PAUSE;
        case USB_KEY_HOME:   return KEY_HOME;
        case USB_KEY_ARRU:   return KEY_UP;
        case USB_KEY_PGUP:   return KEY_PAGEUP;
        case USB_KEY_ARRL:   return KEY_LEFT;
        case USB_KEY_ARRR:   return KEY_RIGHT;
        case USB_KEY_END:    return KEY_END;
        case USB_KEY_ARRD:   return KEY_DOWN;
        case USB_KEY_PGDWN:  return KEY_PAGEDOWN;
        case USB_KEY_INS:    return KEY_INS;
        case USB_KEY_DEL:    return KEY_DEL;
        case USB_KEY_F1:     return KEY_F1;
        case USB_KEY_F2:     return KEY_F2;
        case USB_KEY_F3:     return KEY_F3;
        case USB_KEY_F4:     return KEY_F4;
        case USB_KEY_F5:     return KEY_F5;
        case USB_KEY_F6:     return KEY_F6;
        case USB_KEY_F7:     return KEY_F7;
        case USB_KEY_F8:     return KEY_F8;
        case USB_KEY_F9:     return KEY_F9;
        case USB_KEY_F10:    return KEY_F10;
        case USB_KEY_F11:    return KEY_F11;
        case USB_KEY_F12:    return KEY_F12;
        default:             return 0;
    }
}

/**
 *  USB 키가 지금 눌려 있는가
 *
 *  입력   : key (KEY_t) - USB 키보드 드라이버의 키 번호 (USB_KEY_...)
 *  반환   : bool - 눌려 있으면 true
 *  콜스택 : 부트로더 → START → Main() → … → StartAdapter() → [gs_stOps] OpKeyboard() → usb_hidKeyboardInput() → keyboardInput() → keyPressed()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → … → usb_setupDevice() → usb_setupHID() → (콜백) parseKeyboardReport() → keyboardInput() → keyPressed()
 *  호출하는 곳 : parseFlag(), keyboardInput()
 */
bool keyPressed(KEY_t key)
{
    if (key >= _USB_KEY_LAST)
        return false;
    return (pressedKeys[key]);
}

/**
 *  USB 키를 누르거나 뗀 일 처리
 *
 *  기능   : Lock 키의 상태를 바꾸고, 글자나 KEY_... 값으로 바꾸어 키 큐에 넣는다
 *  입력   : key (KEY_t) - USB 키보드 드라이버의 키 번호 (USB_KEY_...)
 *           make (bool) - true면 누름, false면 뗌
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → StartAdapter() → [gs_stOps] OpKeyboard() → usb_hidKeyboardInput() → keyboardInput() → keyboard_keyPressedEvent()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → … → usb_setupDevice() → usb_setupHID() → (콜백) parseKeyboardReport() → keyboardInput() → keyboard_keyPressedEvent()
 *  호출하는 곳 : parseFlag(), keyboardInput()
 *  호출하는 함수 : DebugLog_TriggerFreezeDump(), keyToASCII(), usbKeypadNavigationKey(), ScanCodeAndPutQueue(), usbKeyToMintKeyCode()
 */
void keyboard_keyPressedEvent(KEY_t key, bool make)
{
    if (key == _USB_KEY_INVALID || key >= _USB_KEY_LAST)
    {
        return;
    }

    pressedKeys[key] = make;

    if (make)
    {
        if (key == USB_KEY_F12)
        {
            DebugLog_TriggerFreezeDump( "F12_USB_DUMP" );
        }
        if (key == USB_KEY_CAPS)
        {
            // [비트] Caps Lock 비트를 뒤집는다
            LED ^= BIT(2);
        }
        else if (key == USB_KEY_NUM)
        {
            // [비트] Num Lock 비트를 뒤집는다
            LED ^= BIT(1);
        }
        else if (key == USB_KEY_SCROLL)
        {
            // [비트] Scroll Lock 비트를 뒤집는다
            LED ^= BIT(0);
        }
    }

    BYTE bKeyCode;
    if ((key >= USB_KEY_KP0 && key <= USB_KEY_KP9) || key == USB_KEY_KPDOT)
    {
        // NumLock ON: 숫자/점, OFF: 탐색 키 (KP5는 OFF일 때 입력 없음)
        // [비트] Num Lock이 켜져 있으면 숫자, 꺼져 있으면 탐색 키
        bKeyCode = (LED & BIT(1)) ? (BYTE)keyToASCII(key) : usbKeypadNavigationKey(key);
        if (bKeyCode != 0)
            ScanCodeAndPutQueue((BYTE)key, bKeyCode, make ? KEY_FLAGS_DOWN : KEY_FLAGS_UP);
        return;
    }

    bKeyCode = (BYTE)keyToASCII(key);
    if (bKeyCode == 0)
    {
        bKeyCode = usbKeyToMintKeyCode(key);
    }

    if (bKeyCode != 0)
    {
        ScanCodeAndPutQueue((BYTE)key, bKeyCode, make ? KEY_FLAGS_DOWN : KEY_FLAGS_UP);
    }
}

/**
 *  USB 키 번호를 글자로 바꾸기
 *
 *  기능   : Shift, Caps Lock, AltGr 상태에 맞는 표(HID/keyboard_US.h)를 고른다
 *  입력   : key (KEY_t) - USB 키보드 드라이버의 키 번호 (USB_KEY_...)
 *  반환   : char - 글자, 글자가 아닌 키면 0
 *  콜스택 : 부트로더 → START → Main() → … → [gs_stOps] OpKeyboard() → usb_hidKeyboardInput() → keyboardInput() → keyboard_keyPressedEvent() → keyToASCII()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → … → usb_setupHID() → (콜백) parseKeyboardReport() → keyboardInput() → keyboard_keyPressedEvent() → keyToASCII()
 *  호출하는 곳 : keyboard_keyPressedEvent()
 *  호출하는 함수 : printf()
 */
char keyToASCII(KEY_t key)
{
    char retchar = 0; // The character that returns the scan code to ASCII code

    bool shift = pressedKeys[USB_KEY_LSHIFT] || pressedKeys[USB_KEY_RSHIFT];
    // [비트] Caps Lock이 켜져 있으면 Shift를 뒤집는다
    if (LED & BIT(2)) // Caps-Lock
        shift = !shift;

    // Fallback mechanism
    if (pressedKeys[USB_KEY_ALTGR])
    {
        if (shift)
        {
            retchar = keyToASCII_shiftAltGr[key];
        }
        if (!shift || retchar == 0) // if shift is not pressed or if there is no key specified for ShiftAltGr (so retchar is still 0)
        {
            retchar = keyToASCII_altGr[key];
        }
    }
    if (!pressedKeys[USB_KEY_ALTGR] || retchar == 0) // if AltGr is not pressed or if retchar is still 0
    {
        if (shift)
        {
            retchar = keyToASCII_shift[key];
        }
        if (!shift || retchar == 0) // if shift is not pressed or if retchar is still 0
        {
            retchar = keyToASCII_default[key];
        }
    }

    // filter special key combinations
    if (pressedKeys[USB_KEY_LALT]) // Console-Switching
    {
        if (retchar == 'm')
        {
            return (0);
        }
        if (key == USB_KEY_PGUP)
        {
            return (0);
        }
        if (key == USB_KEY_PGDWN)
        {
            return (0);
        }
        if (retchar == 'f')
        {
            return (0);
        }
/*      if (ctoi(retchar) != -1)
        {
            console_display(ctoi(retchar));
            return (0);
        }
*/
    }
    if (pressedKeys[USB_KEY_RCTRL] || pressedKeys[USB_KEY_LCTRL])
    {
        if (key == USB_KEY_ESC || retchar == 'e')
        {
            return (0);
        }
    }

    static bool PRINT;
    if (key == USB_KEY_PRINT || key == USB_KEY_F12) // Save content of video memory. F12 is alias for PrintScreen due to problems in some emulators
    {
        PRINT = true;
    }
    else if (PRINT)
    {
        PRINT = false;
        switch (retchar)
        {
        case 'f': // Taking a screenshot (Floppy)
            printf("Save screenshot to Floppy.");
            break;
        case 'u': // Taking a screenshot (USB)
            printf("Save screenshot to USB.");
            break;
#ifdef _ENABLE_HDD_
        case 'h': // Taking a screenshot (HDD)
            printf("Save screenshot to HDD.");
            break;
#endif
        }
    }

    return (retchar);
}
