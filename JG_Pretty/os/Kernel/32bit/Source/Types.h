/**
 *  파일 : Types.h
 *
 *  전체 기능 : 옛 BIOS 부팅용 32비트 커널의 자료형. 이 파일을 쓰는 곳 : Page.h, Util.h, Change64Mode.h
 */


#ifndef __TYPES_H__
#define __TYPES_H__

////////////////////////////////////////////////////////////////////////////////
//
// 매크로
//
////////////////////////////////////////////////////////////////////////////////
#define BYTE    unsigned char
#define WORD    unsigned short
#define DWORD   unsigned int
#define QWORD   unsigned long
#define BOOL    unsigned char

#define TRUE    1
#define FALSE   0
#define NULL    0


////////////////////////////////////////////////////////////////////////////////
//
// 구조체
//
////////////////////////////////////////////////////////////////////////////////
#pragma pack( push, 1 )

// 비디오 모드 중 텍스트 모드 화면을 구성하는 자료구조
typedef struct kCharactorStruct
{
    // 화면에 나올 글자
    BYTE bCharactor;
    // [비트] 비트 0~3 글자색, 4~6 바탕색, 7 깜빡임
    BYTE bAttribute;
} CHARACTER;

#pragma pack( pop )

#endif /*__TYPES_H__*/
