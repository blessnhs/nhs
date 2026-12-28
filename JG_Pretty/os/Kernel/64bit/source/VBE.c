/**
 *  file    VBE.h
 *  date    2009/08/29
 *  author  kkamagui 
 *          Copyright(c)2008 All rights reserved by kkamagui
 *  brief   VBE에 관련된 함수를 정의한 소스 파일
 */
/**
 *  파일 : VBE.c
 *
 *  전체 기능 : 부트로더가 저장해 둔 화면 정보(VBE 모드 정보 블록)를 돌려준다
 *    UEFI 부팅에서도 부트로더가 GOP의 값을 같은 모양으로 만들어 둔다
 *
 *  이 파일을 쓰는 곳 : Window.c, ConsoleShell.c, Panel.c
 */

#include "VBE.h"

// 모드 정보 블록 자료구조
static VBEMODEINFOBLOCK* gs_pstVBEModeBlockInfo = 
    ( VBEMODEINFOBLOCK* ) VBE_MODEINFOBLOCKADDRESS;

/**
 *  VBE 모드 정보 블록을 반환
 *
 *  입력   : 없음
 *  반환   : VBEMODEINFOBLOCK* - 화면의 크기, 한 줄의 바이트 수, 색 배치, 프레임 버퍼 주소가 든 구조체
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → GetVBEModeInfoBlock()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → GetVBEModeInfoBlock()
 *  호출하는 곳 : ShowVBEModeInfo(), CreateApplicationPanelWindow(), InitializeGUISystem(), SetDisplayResolution()
 */
inline VBEMODEINFOBLOCK* GetVBEModeInfoBlock( void )
{
    return gs_pstVBEModeBlockInfo;
}
