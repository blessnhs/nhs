/**
 *  file    2DGraphics.h
 *  date    2009/09/5
 *  author  kkamagui 
 *          Copyright(c)2008 All rights reserved by kkamagui
 *  brief   2D Graphic에 대한 헤더 파일
 */
/**
 *  파일 : Graphics.h
 *
 *  전체 기능 : 그림 그리기(Graphics.c)의 색, 사각형, 점, 함수
 */

#ifndef __2DGRAPHICS_H__
#define __2DGRAPHICS_H__

#include "Types.h"

////////////////////////////////////////////////////////////////////////////////
//
// 매크로
//
////////////////////////////////////////////////////////////////////////////////
// 색을 저장하는데 사용할 자료구조, 32비트 TrueColor(0x00RRGGBB, 1677만 색) 사용
typedef DWORD               COLOR;

// 0~255 범위의 R, G, B를 32비트 TrueColor(BGRX8888 / 0x00RRGGBB) 형식으로 변환하는 매크로
// [비트] 비트 16부터의 자리로 올린다
// [비트] 8비트 올린다 (256을 곱한 값)
#define RGB( r, g, b )      ( ( ( ( DWORD )( BYTE )( r ) ) << 16 ) | \
                              ( ( ( DWORD )( BYTE )( g ) ) << 8 )  | \
                              ( ( DWORD )( BYTE )( b ) ) )
#define COLOR_TRANSPARENT   0xFF000000U


////////////////////////////////////////////////////////////////////////////////
//
// 구조체
//
////////////////////////////////////////////////////////////////////////////////
// 사각형의 정보를 담는 자료구조
typedef struct kRectangleStruct
{
    // 왼쪽 위(시작점)의 X 좌표
    int iX1;
    // 왼쪽 위(시작점)의 Y 좌표
    int iY1;
    
    // 오른쪽 아래(끝점)의 X 좌표
    int iX2;
    // 오른쪽 아래(끝점)의 Y좌표
    int iY2;
} RECT;

// 점의 정보를 담는 자료구조
typedef struct kPointStruct
{
    // X와 Y의 좌표
    int iX;
    int iY;
} POINT;

////////////////////////////////////////////////////////////////////////////////
//
// 함수
//
////////////////////////////////////////////////////////////////////////////////
inline void InternalDrawPixel( const RECT* pstMemoryArea, COLOR* pstMemoryAddress, 
        int iX, int iY, COLOR stColor );
void InternalDrawLine( const RECT* pstMemoryArea, COLOR* pstMemoryAddress, 
        int iX1, int iY1, int iX2, int iY2, COLOR stColor );
void InternalDrawRect( const RECT* pstMemoryArea, COLOR* pstMemoryAddress,
        int iX1, int iY1, int iX2, int iY2, COLOR stColor, BOOL bFill );
void InternalDrawCircle( const RECT* pstMemoryArea, COLOR* pstMemoryAddress,
        int iX, int iY, int iRadius, COLOR stColor, BOOL bFill );
void InternalDrawText( const RECT* pstMemoryArea, COLOR* pstMemoryAddress,
        int iX, int iY, COLOR stTextColor, COLOR stBackgroundColor, 
        const char* pcString, int iLength );
void InternalDrawEnglishText( const RECT* pstMemoryArea, COLOR* pstMemoryAddress,
        int iX, int iY, COLOR stTextColor, COLOR stBackgroundColor,
        const char* pcString, int iLength );
void InternalDrawHangulText( const RECT* pstMemoryArea, COLOR* pstMemoryAddress,
        int iX, int iY, COLOR stTextColor, COLOR stBackgroundColor,
        const char* pcString, int iLength );

inline BOOL IsInRectangle( const RECT* pstArea, int iX, int iY );
inline int GetRectangleWidth( const RECT* pstArea );
inline int GetRectangleHeight( const RECT* pstArea );
inline void SetRectangleData( int iX1, int iY1, int iX2, int iY2, RECT* pstRect );
inline BOOL GetOverlappedRectangle( const RECT* pstArea1, const RECT* pstArea2, 
        RECT* pstIntersection  );
inline BOOL IsRectangleOverlapped( const RECT* pstArea1, 
        const RECT* pstArea2 );

#endif /*__2DGRAPHICS_H__*/
