/**
 *  파일 : PixelArt.h
 *
 *  전체 기능 : 도트 모험 테마의 그림(PixelArt.c)의 그림 번호와 함수
 */
#ifndef __PIXELART_H__
#define __PIXELART_H__

#include "Types.h"
#include "Graphics.h"

// Pictures of the "pixel adventure" theme. All of them are drawn by the code or from the texts in PixelArt.c.
// The functions only write into the memory that they get, positions are clipped.
typedef struct
{
    COLOR* p;
    int    w, h;
} PXBUF;

// 0..21 are the numbers of the program pictures in Panel.c
enum
{
    PX_HERO = 32, PX_HERO2, PX_FACE, PX_SLIME, PX_SLIME2, PX_FLY, PX_FLY2, PX_FIRE, PX_FIRE2, PX_FIRE3,
    PX_MUSHROOM, PX_BIGMUSH, PX_HOUSE, PX_SIGN, PX_CHEST, PX_ROCK, PX_FLOWER, PX_STAR, PX_SPARK, PX_GEM, PX_HAND,
    PX_BELL, PX_COUNT
};
#define PX_FLIP      1
#define PX_NOOUTLINE 2

int  Px_Width( int iSprite );
int  Px_Height( int iSprite );
void Px_Sprite( PXBUF* b, int iSprite, int x, int y, int iScale, int iFlags );
void Px_Fill( PXBUF* b, int x1, int y1, int x2, int y2, COLOR c );
void Px_Blend( PXBUF* b, int x1, int y1, int x2, int y2, COLOR c, int iAlpha256 );

int  Px_SceneScale( int w, int h );             // size of one dot of the landscape
int  Px_PathY( int x, int w, int h );           // where the road is, in screen dots
void Px_Scene( COLOR* pstOut, int w, int h );   // the forest behind the desktop
void Px_ScenePlaces( int w, int h, int* piFireX, int* piFireY, int* piPondX, int* piPondY );

void Px_Frame( PXBUF* b, int x1, int y1, int x2, int y2, COLOR stInside );
void Px_Ribbon( PXBUF* b, int cx, int y, int w );
void Px_Map( PXBUF* b, int x1, int y1, int x2, int y2 );
void Px_Trail( PXBUF* b, int x1, int y1, int x2, int y2 );
void Px_Island( PXBUF* b, int cx, int y, int iScale, BOOL bLight );
void Px_Button( PXBUF* b, int x1, int y1, int x2, int y2, COLOR c, BOOL bPressed );
void Px_Bar( PXBUF* b, int x1, int y1, int x2, int y2, COLOR c, int iPercent );

#endif /* __PIXELART_H__ */
