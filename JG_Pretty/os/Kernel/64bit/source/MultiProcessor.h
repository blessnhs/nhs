/**
 *  file    MultiProcessor.h
 *  date    2009/06/29
 *  author  kkamagui 
 *          Copyright(c)2008 All rights reserved by kkamagui
 *  brief   멀티 프로세서 또는 멀티코어 프로세서에 관련된 헤더 파일
 */

#ifndef __MULTIPROCESSOR_H__
#define __MULTIPROCESSOR_H__

#include "Types.h"

////////////////////////////////////////////////////////////////////////////////
//
// 매크로
//
////////////////////////////////////////////////////////////////////////////////
// MultiProcessor 관련 매크로
#define BOOTSTRAPPROCESSOR_FLAGADDRESS      0x7C09
// 지원 가능한 최대 프로세서 또는 코어의 개수 (최대 2048 코어)
#define MAXPROCESSORCOUNT                   2048
#define INVALID_CORE_INDEX                  0xFFFF
// AP 코어당 커널 부팅/유휴 스택(32KB) 및 IST1 인터럽트 스택(16KB)
#define AP_CORE_STACK_SIZE                  ( 32 * 1024 )
#define AP_CORE_IST_SIZE                    ( 16 * 1024 )


////////////////////////////////////////////////////////////////////////////////
//
//  함수
//
////////////////////////////////////////////////////////////////////////////////
BOOL StartUpApplicationProcessor( void );
// 현재 코어의 순차 논리 코어 인덱스 (0 .. MAXPROCESSORCOUNT-1) 반환
WORD GetAPICID( void );
// 현재 코어의 실제 하드웨어 APIC/x2APIC ID (32비트) 반환
DWORD GetHardwareAPICID( void );
// 논리 코어 인덱스 <-> 하드웨어 APIC ID 매핑 등록 및 조회
void RegisterCoreAPICMapping( WORD wCoreIndex, DWORD dwHwAPICID );
DWORD GetHardwareAPICIDOfCore( WORD wCoreIndex );
void SetCoreIndexReady( BOOL bReady );

void RegisterOnlineAPICID( WORD wCoreIndex );
BOOL IsOnlineAPICID( WORD wCoreIndex );
int GetOnlineProcessorCount( void );
WORD GetOnlineAPICIDByIndex( int iIndex );
DWORD GetParkedCoreCount( void );
DWORD GetMaxBootableCores( void );
static BOOL WakeUpApplicationProcessor( void );

#endif /*__MULTIPROCESSOR_H__*/
