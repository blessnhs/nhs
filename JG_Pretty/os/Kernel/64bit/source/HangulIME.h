/**
 *  파일 : HangulIME.h
 *
 *  전체 기능 : 한글 입력기(HangulIME.c)의 조합 상태와 함수
 */
#ifndef __HANGULIME_H__
#define __HANGULIME_H__

#include "Types.h"

// 2-beolsik Korean IME composition state (outputs KS X 1001 2-byte EUC-KR for JG OS HangulFont)
typedef struct
{
    int  iCho;        // 0..18, or -1 if none
    int  iJung;       // 0..20, or -1 if none
    int  iJong;       // 0..27 (0 = none)
    BOOL bHasComp;    // TRUE if currently composing a syllable in buffer
    int  iCompPos;    // Byte offset in caller buffer where composing 2-byte char sits
    int  iCompBytes;  // 0 or 2
} HANGUL_IME_STATE;

// Global Korean / English input mode
BOOL HangulIME_IsKorean( void );
void HangulIME_SetKorean( BOOL bKorean );
BOOL HangulIME_Toggle( void );

// Convert Unicode Hangul syllable (0xAC00..0xD7A3) or Jamo to KS X 1001 2-byte code (0 if unmapped)
WORD HangulIME_UnicodeToKSX1001( WORD wUnicode );
WORD HangulIME_ComposeKSX1001( int iCho, int iJung, int iJong );

// Per-field IME helpers
void HangulIME_Init( HANGUL_IME_STATE* pstState );
void HangulIME_Commit( HANGUL_IME_STATE* pstState );

// High-level text buffer editor: handles 2-beolsik composition, backspace, and ASCII passthrough.
// Returns TRUE if buffer changed.
BOOL HangulIME_EditBuffer( HANGUL_IME_STATE* pstState, char* pcBuf, int iMaxBufLen,
                           int* piLen, BYTE bAscii );

#endif /* __HANGULIME_H__ */
