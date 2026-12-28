/**
 *  파일 : Utility.h
 *
 *  전체 기능 : Utility.c의 함수 선언과 바이트 순서, 비트 관련 매크로
 *    WAIT_FOR_CONDITION은 하드웨어의 상태가 바뀌기를 정해진 횟수만 기다릴 때 쓴다 (USB, 랜카드 드라이버)
 *
 *  이 파일을 쓰는 곳 : USB/irq.c, PCI.c
 */
#ifndef __UTILITY_H__
#define __UTILITY_H__

#include <stdarg.h>
#include "Types.h"

////////////////////////////////////////////////////////////////////////////////
//
//  매크로
//
////////////////////////////////////////////////////////////////////////////////
#define MIN( x, y )     ( ( ( x ) < ( y ) ) ? ( x ) : ( y ) )
#define MAX( x, y )     ( ( ( x ) > ( y ) ) ? ( x ) : ( y ) )

////////////////////////////////////////////////////////////////////////////////
//
//  함수
//
////////////////////////////////////////////////////////////////////////////////
void* memset( void* pvDestination, BYTE bData, int iSize );
inline void memsetw( void* pvDestination, WORD wData, int iWordSize );
int memcpy( void* pvDestination, const void* pvSource, int iSize );
int memcmp( const void* pvDestination, const void* pvSource, int iSize );

BOOL SetInterruptFlag( BOOL bEnableInterrupt );
void CheckTotalRAMSize( void );
QWORD GetTotalRAMSize( void );
void ReverseString( char* pcBuffer );
long atoi_radix( const char* pcBuffer, int iRadix );
QWORD HexStringToQword( const char* pcBuffer );
long DecimalStringToLong( const char* pcBuffer );
int itoa( long lValue, char* pcBuffer, int iRadix );
int HexToString( QWORD qwValue, char* pcBuffer );
int DecimalToString( long lValue, char* pcBuffer );
int sprintf( char* pcBuffer, const char* pcFormatString, ... );
int vsprintf( char* pcBuffer, const char* pcFormatString, va_list ap );
QWORD GetTickCount( void );
void Sleep( QWORD qwMillisecond );
BOOL IsGraphicMode( void );
void *memchr(const void *buf, int c, int n);
char* strcpy(char* dest, const char* src);
char* strchr(const char* str, int character);
long int strtol(const char* nptr, char** endptr, int base);
int atoi(const char* nptr);
int isspace(int c);
void memshow(const void* start, size_t count, bool alpha);
char *strstr(char *string, char *substring);
unsigned long long *GetPhysAddr(void *virtualaddr);
unsigned long long *GetEntryLevel(unsigned long long address, int level);
int32_t strcmp(const char* s1, const char* s2);
int strncmp (const char *cs, const char *ct, size_t count);
unsigned int alignUp(unsigned int val, unsigned int alignment);
unsigned int alignDown(unsigned int val, unsigned int alignment);
size_t strlen(const char* str);
int bsr(int val);
uint32_t* memsetl(uint32_t* dest, uint32_t val, size_t dwords);
char* strcat(char* dest, const char* src);

/**
 *  아무 일도 하지 않는 명령 하나 실행
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
static inline void nop(void) { __asm__ volatile ("nop"); } // Do nothing
/**
 *  다음 인터럽트까지 CPU 쉬기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  주의   : 인터럽트가 꺼져 있으면 깨어나지 못한다
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
static inline void hlt(void) { __asm__ volatile ("hlt"); } // Wait until next interrupt
/**
 *  인터럽트 켜기 (인라인)
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → pci_scan() → pci_scanBus() → sti()
 *           또는 드라이버(.sys) → [gs_ntExports] dk_IoConnectInterrupt() → irq_installPCIHandler() → installHandler() → sti()
 *  호출하는 곳 : pci_scanBus(), irq_getNumberOfInterrupts(), installHandler(), irq_uninstallHandler()
 */
static inline void sti(void) { __asm__ volatile ("sti"); } // Enable interrupts
/**
 *  인터럽트 끄기 (인라인)
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → pci_scan() → pci_scanBus() → cli()
 *           또는 드라이버(.sys) → [gs_ntExports] dk_IoConnectInterrupt() → irq_installPCIHandler() → installHandler() → cli()
 *  호출하는 곳 : pci_scanBus(), irq_getNumberOfInterrupts(), installHandler(), irq_uninstallHandler()
 */
static inline void cli(void) { __asm__ volatile ("cli"); } // Disable interrupts

#define WAIT_FOR_CONDITION(condition, runs, wait, message)\
{\
	unsigned int timeout_;\
    for (timeout_ = 0; !(condition); timeout_++) {\
        if (timeout_ >= runs) {\
             printf(message);\
             break;\
        }\
        WaitUsingDirectPIT(wait);\
    }\
}

// [비트] 1을 n칸 밀어 n번 비트만 1인 값을 만든다. BIT(3) = 8
#define BIT(n) (1U<<(n))

// hton = Host To Network
uint16_t htons(uint16_t v);
uint32_t htonl(uint32_t v);

// ntoh = Network To Host
#define ntohs(v) htons(v)
#define ntohl(v) htonl(v)

// [비트] 높은 바이트를 아래로, 낮은 바이트를 위로 옮겨 합친다. 컴파일할 때 값이 정해지는 상수에도 쓸 수 있다
#define swap16(x) ({unsigned _x = (x); (((_x)>>8)&0xff) | (((_x)<<8)&0xff00); })

// swap32 : 네 바이트를 각각 24칸 또는 8칸 밀어 반대쪽 자리로 옮기고, 자리마다 & 마스크로 그 바이트만 남겨 OR로 합친다
// [비트] 비트 23~16을 꺼낸다
// [비트] 비트 23~16만 쓴다, 8비트 올린다 (256을 곱한 값)
// [비트] 비트 31~24만 쓴다, 비트 24부터의 자리로 올린다
#define swap32(x) ({\
	unsigned _x = (x); \
	(((_x)>>24)&0xff)\
	|\
	(((_x)>>8)&0xff00)\
	|\
	(((_x)<<8)&0xff0000)\
	|\
	(((_x)<<24)&0xff000000);\
})

// [비트] 아래 32비트를 뒤집어 위로, 위 32비트를 뒤집어 아래로 옮긴다
#define swap64(_v) (((unsigned long)swap32((unsigned)(_v))<<32)|(unsigned long)swap32((unsigned)((_v)>>32)))
////////////////////////////////////////////////////////////////////////////////
//
//  기타
//
////////////////////////////////////////////////////////////////////////////////
extern volatile QWORD g_qwTickCount;

#endif /*__UTILITY_H__*/
