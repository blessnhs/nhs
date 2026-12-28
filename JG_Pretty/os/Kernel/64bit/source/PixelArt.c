/**
 *  파일 : PixelArt.c
 *
 *  전체 기능 : "도트 모험" 테마의 그림: 작은 도트 그림들(글자로 적어 둔다), 숲 풍경, 창틀, 버튼, 막대
 *    그림은 파일이 아니라 이 소스의 글자표에서 나온다. 글자 하나가 점 하나이고, '.'은 빈 곳이다
 *    숲은 화면 크기에 맞춰 계산으로 그린다. 같은 크기면 늘 같은 숲이 나온다 (난수 대신 자리로 만든 해시를 쓴다)
 *
 *  이 파일을 쓰는 곳 : PanelPixel.h, Window.c, Notify.c, Panel.c
 */
#include "PixelArt.h"
#include "DynamicMemory.h"

// =============================================================================
// Small pictures. One letter is one dot, '.' is empty; the dark line around them is added when they are drawn
// =============================================================================
/**
 *  그림 글자표의 글자를 색으로 바꾸기
 *
 *  입력   : c (char) - 글자 (k 검정, w 흰색, r 빨강, y 노랑, g 초록, b 파랑 …)
 *  반환   : COLOR - 색
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SetConsoleTitleA() → DrawWindowTitle() → Px_Sprite() → DrawDots() → ColorOf()
 *           또는 부트로더 → START → Main() → … → CreateWindow() → DrawWindowTitle() → Px_Sprite() → DrawDots() → ColorOf()
 *  호출하는 곳 : DrawDots()
 */
static COLOR ColorOf( char c )
{
    switch( c )
    {
    case 'k': return RGB(  36,  28,  52 );
    case 'w': return RGB( 255, 255, 255 );
    case 'W': return RGB( 214, 224, 240 );
    case 's': return RGB( 152, 164, 192 );
    case 'S': return RGB(  88,  98, 130 );
    case 'r': return RGB( 232,  72,  80 );
    case 'R': return RGB( 162,  38,  66 );
    case 'p': return RGB( 255, 158, 180 );
    case 'o': return RGB( 250, 150,  56 );
    case 'O': return RGB( 196,  94,  38 );
    case 'y': return RGB( 255, 220,  92 );
    case 'Y': return RGB( 222, 164,  44 );
    case 'g': return RGB( 104, 204,  96 );
    case 'G': return RGB(  46, 138,  80 );
    case 'l': return RGB( 184, 240, 120 );
    case 'b': return RGB(  80, 152, 244 );
    case 'B': return RGB(  42,  86, 180 );
    case 'c': return RGB( 136, 224, 252 );
    case 'C': return RGB(  48, 168, 190 );
    case 'v': return RGB( 164, 116, 236 );
    case 'V': return RGB( 104,  66, 174 );
    case 'n': return RGB( 156,  98,  58 );
    case 'N': return RGB( 104,  60,  42 );
    case 'm': return RGB( 212, 160,  98 );
    case 'f': return RGB( 255, 218, 180 );
    case 'F': return RGB( 236, 174, 136 );
    }
    return COLOR_TRANSPARENT;
}

typedef struct { const char* pcDots; int w, h; } SPRITE;

static const char gs_vcFolder[] =
"................"
".yyyyyy........."
"yYYYYYYy........"
"yYYYYYYYyyyyyy.."
"yYwwwwwwwwwwwY.."
"yYwWWWWWWWWWwY.."
"yYwwwwwwwwwwwY.."
"yyyyyyyyyyyyyyyy"
"ywyyyyyyyyyyyyyY"
"yyyyyyyyyyyyyyyY"
"yyyyyyRRyyyyyyyY"
"yyyyyyRryyyyyyYY"
"yyyyyyyyyyyyyyYY"
"YyyyyyyyyyyyyYYY"
".YYYYYYYYYYYYYY.";
static const char gs_vcScroll[] =
".............ww."
"............wWw."
"...mmmmmmm.wWw.."
"..mffffffmwWwW.."
"..mfffffffWwW..."
"...ffnnnfwWWf..."
"...fffffwWWff..."
"...fnnnfNWfff..."
"...ffffNffnff..."
"...fnnnnnnfff..."
"...fffffffff...."
"...fnnnnnfff...."
"...ffffffffmm..."
"..mmmmmmmmfffm.."
"..mFFFFFFFmffm.."
"...mmmmmmmmmm...";
static const char gs_vcChart[] =
"................"
".SSSSSSSSSSSSSS."
"SssssssssssssssS"
"SskkkkkkkkkkkksS"
"SskkkkkkrkkkkksS"
"SskkkkkrrkkkkksS"
"SskkkkkrkrkkkksS"
"SskrrrrrkrkrrksS"
"SskkkkkkkrrkkksS"
"SskkkkkkkrkkkksS"
"SskkkkkkkkkkkksS"
"SssssssssssslssS"
".SSSSSSSSSSSSSS."
"......SssS......"
"....ssssssss....";
static const char gs_vcShell[] =
"................"
"vvvvvvvvvvvvvvvv"
"vVVVVVVVVVVVrVyv"
"vvvvvvvvvvvvvvvv"
"vkkkkkkkkkkkkkkv"
"vkkllkkkkkkkkkkv"
"vkkkllkkkkkkkkkv"
"vkkkkllkkkkkkkkv"
"vkkkllkkkkkkkkkv"
"vkkllkkkkkkkkkkv"
"vkkkkkkllllkkkkv"
"vkkkkkkkkkkkkkkv"
"vkkkkkkkkkkkkkkv"
"vvvvvvvvvvvvvvvv";
static const char gs_vcPicture[] =
"................"
"mmmmmmmmmmmmmmmm"
"mnnnnnnnnnnnnnnN"
"mnccccccccccccnN"
"mncccccccccyycnN"
"mncccccccccyycnN"
"mnccccgcccccccnN"
"mncccgggcccccccN"
"mnccgggggccgccnN"
"mncgggggggggggnN"
"mngGgggggGggggnN"
"mnGGGgggGGGgggnN"
"mnGGGGGGGGGGGGnN"
"mnnnnnnnnnnnnnnN"
"NNNNNNNNNNNNNNNN";
static const char gs_vcRemote[] =
"................"
"WWWWWWWWWWWWWWW."
"WbbbbbbbbbbbbbW."
"WbcbbbbbbbbbbbW."
"WcbbbbwbbbbbbbW."
"WbbbbwwwwwbbbbW."
"WbbbbbwbbwbbbbW."
"WbbbbbbbbwbbbbW."
"WbbbbwbbwbbbbbW."
"WbbbbwwwwwbbbbW."
"WbbbbbbbwbbbbbW."
"WBBBBBBBBBBBBBW."
"WWWWWWWWWWWWWWW."
"......WWW......."
"....sssssss.....";
static const char gs_vcGear[] =
".......ss......."
"..ss..sWWs..ss.."
".sWWssWWWWssWWs."
".sWWWWWWWWWWWWs."
"..sWWWssssWWWs.."
"..sWWsSSSSsWWs.."
".sWWsSS..SSsWWs."
"sWWWsS....SsWWWs"
"sWWWsS....SsWWWs"
".sWWsSS..SSsWWs."
"..sWWsSSSSsWWs.."
"..sWWWssssWWWs.."
".sWWWWWWWWWWWWs."
".sWWssWWWWssWWs."
"..ss..sWWs..ss.."
".......ss.......";
static const char gs_vcGlobe[] =
".....bbbbbb....."
"...bbccgggbbb..."
"..bccgggggggbb.."
".bccbgggggggbbb."
".bcbbbggggbbbbb."
"bcbbbbbggbbbbgbB"
"bcbbbbbbggbbgggB"
"bbgggbbbbbbbgggB"
"bggggggbbbbbbggB"
"bgggggggbbbbbbgB"
"bbgggggbbbbbbbBB"
".bbggggbbbbbbbB."
".bbbgggbbbggbBB."
"..bbbgbbbbbbBB.."
"...BBbbbbbBBB..."
".....BBBBBB.....";
static const char gs_vcCamera[] =
"................"
".....ssssss....."
"..rr.sWWWWs....."
"SSSSSSSSSSSSSSSS"
"SssssssssssssssS"
"Sssss.kkkk.sswsS"
"SppskkBBBBkksspS"
"SppkBBbbbbBBkppS"
"SppkBbccbbbBkppS"
"SppkBbcbbbbBkppS"
"SppkBbbbbbbBkppS"
"SppkBBbbbbBBkppS"
"SppskkBBBBkksppS"
"SssssskkkkssssSS"
".SSSSSSSSSSSSSS.";
static const char gs_vcHandheld[] =
"................"
"................"
"..VVVVVVVVVVVV.."
".VvvvvvvvvvvvvV."
"VvvkkkkkkkkkkvvV"
"VwvkccbbbbbbkvpV"
"wwwkcbbyybbbkpvp"
"VwvkbbyyyybbkvpV"
"VvvkbggggggbkvvV"
"VvskbGGGGGGbkvcV"
"VvvkkkkkkkkkkvvV"
".VvvvvvvvvvvvvV."
"..VVVVVVVVVVVV..";
static const char gs_vcFilm[] =
"................"
"wwkkwwkkwwkkwwkk"
"kwwkkwwkkwwkkwwk"
"SSSSSSSSSSSSSSSS"
"SrrrrrrrrrrrrrrS"
"SrrrrrwrrrrrrrrS"
"SrrrrrwwrrrrrrrS"
"SrrrrrwwwrrrrrrS"
"SrrrrrwwwwrrrrrS"
"SrrrrrwwwrrrrrrS"
"SrrrrrwwrrrrrrRS"
"SrrrrrwrrrrrrRRS"
"SRRRRRRRRRRRRRRS"
"SSSSSSSSSSSSSSSS";
static const char gs_vcBag[] =
"......nnnn......"
".....n....n....."
".....n....n....."
"...oooooooooo..."
"..oyooooooooOo.."
".oyoooooooooOOo."
".oooooooooooOOo."
".NNNNNNNNNNNNNN."
".ooooooyyoooOOo."
".ooooooyyoooOOo."
"nooooooooooooOon"
"nommmmmmmmmmmOon"
"nomooooooooomOon"
"nomooooooooomOon"
".OmmmmmmmmmmmOO."
"..OOOOOOOOOOOO..";
static const char gs_vcDown[] =
"......llll......"
"......lggG......"
"......lggG......"
"......lggG......"
"......lggG......"
"...llllggGGGG..."
"...lgggggggGG..."
"....lgggggGG...."
".....lgggGG....."
"......lgGG......"
".......GG......."
"yy............yY"
"yyyyyyyyyyyyyyyY"
"yYYYYYYYYYYYYYYY"
".YYYYYYYYYYYYYY.";
static const char gs_vcGlass[] =
".....SSSS......."
"...SSccccSS....."
"..ScwwccccCS...."
".ScwwcccccCCS..."
".ScwccccccCCS..."
"SccccccccccCCS.."
"SccccccccccCCS.."
"SccccccccccCCS.."
".SccccccccCCS..."
".SCccccccCCCS..."
"..SCCCCCCCCS...."
"...SSCCCCSSmm..."
".....SSSS..mnn.."
"............mnn."
".............mnN"
"..............NN";
static const char gs_vcCalc[] =
".WWWWWWWWWWWWW.."
".WsssssssssssS.."
".WsGGGGGGGGGsS.."
".WsGGGGlGllGsS.."
".WsGGGGlGlGGsS.."
".WsssssssssssS.."
".WswwswwsooosS.."
".WswwswwsooosS.."
".WsssssssssssS.."
".WswwswwsrrrsS.."
".WswwswwsrrrsS.."
".WsssssssrrrsS.."
".WswwswwsrrrsS.."
".WswwswwsrrrsS.."
".WsssssssssssS.."
"..SSSSSSSSSSSS..";
static const char gs_vcPalette[] =
"....mmmmmmm..NN."
"..mmffffffmmNNn."
".mffrrffbbffmn.."
"mfffrrffbbfnmm.."
"mffffffffffmffm."
"mfyyfffffnnffgm."
"mfyyffffnmfffgm."
"mffffffnmffffffm"
"mfooffmmffffvvfm"
"mfoofoofffffvvfm"
".mfffooffffffffm"
".mffffffff..fffm"
"..mfffpff....fm."
"...mmfppf...fm.."
".....mmmmmmmm...";
static const char gs_vcHeroBody[] =
"....CCCCC....."
"..CCcccCCCC..."
".CCccCCCCCCC.."
".CcCCCCCCCCCC."
"CCCCCCCCCCCCC."
"CCCCffCffCfCC."
"CCCfkffffkfCC."
".CCfkffffkfC.."
".CCpffffffpC.."
"..CCffffffC..."
"...rrrrrrrr..."
"..bbrrrbbrrr.."
".fbbbyybbbf.r."
".f.bbbbbbb.f.."
"...NNyyNNN...."
"...bBBBBBb....";
static const char gs_vcHero1[] =
"...BB..BB....."
"...NN..NN.....";
static const char gs_vcHero2[] =
"....BBBB......"
"..NN...NN.....";
static const char gs_vcFace[] =
"....CCCCCCC....."
"..CCccccCCCCC..."
".CCcccCCCCCCCC.."
".CccCCCCCCCCCCC."
"CCcCCCCCCCCCCCC."
"CCCCCCCfCCCCCCC."
"CCCCffCffCCfCCC."
"CCCfffffffffCCC."
"CCfkkfffffkkfCC."
"CCfwkfffffwkfCC."
".CfkkfffffkkfC.."
".CpppfffffpppC.."
"..CfffFrFfffC..."
"...FffffffFF...."
"..rrrrrrrrrrr..."
".rrRrrrrrrRrrr..";
static const char gs_vcSlime1[] =
"..............."
"..............."
".....ggggg....."
"...gglllggg...."
"..gllwlggggg..."
".gglwlgggggGg.."
".ggkkgggkkgGg.."
".ggkkgggkkgGg.."
".gpggkkggpgGG.."
".gggggggggGGG.."
"..GGGGGGGGGG...";
static const char gs_vcSlime2[] =
"......ggg......"
"....gglllgg...."
"...gglwlgggg..."
"...glwlgggggg.."
"..gglggggggGg.."
"..ggkkgggkkGg.."
"..ggkkgggkkGg.."
"..gpggkkggpGG.."
"..ggggggggGGG.."
"...ggggggGGG..."
"....GGGGGGG....";
static const char gs_vcFly1[] =
"yy..yy"
"yoyyoy"
".ykky."
".okko."
".o..o.";
static const char gs_vcFly2[] =
".y..y."
".yyyy."
"..kk.."
"..kk.."
"......";
static const char gs_vcFire1[] =
"......r....."
".....rr....."
".....ror...."
"...r.roor..."
"...rroyor..."
"..rroyyor..."
"..royywyor.."
"..royywyor.."
"...rryyor..."
".nNnnnnnnNn."
"NnNNnnnNNnnN"
".NN.NNNN.NN.";
static const char gs_vcFire2[] =
"............"
"....r......."
"....rr.r...."
"...ror.rr..."
"...roorr...."
"..rroyoor..."
"..royyyor..."
"..rywwyor..."
"...ryyyr...."
".nNnnnnnnNn."
"NnNNnnnNNnnN"
".NN.NNNN.NN.";
static const char gs_vcFire3[] =
"............"
".......r...."
"......rr...."
"..r..roor..."
"..rrroyor..."
"...royyoor.."
"..royywyor.."
"..royywwyr.."
"...ryyyyr..."
".nNnnnnnnNn."
"NnNNnnnNNnnN"
".NN.NNNN.NN.";
static const char gs_vcMushroom[] =
"...rrrr..."
".rrwrrrrr."
"rrwwrrwrrR"
"rrrrrrwwrR"
"RRrrrrrRRR"
"...ffff..."
"...fffF..."
"...ffFF...";
static const char gs_vcBigMush[] =
".......yyyyyy......."
".....yywwyyyyyy....."
"...yyywwwyyyyyyyy..."
"..yyyyywyyyyywwyyY.."
".yyyyyyyyyyyywwyyYY."
".ywwyyyyyyyyyyyyyYY."
"yywwyyyyywwyyyyyyYYY"
"yyyyyyyyywwyyyywyYYY"
"YyyyyyyyyyyyyyyyYYYY"
"YYYyyyyyyyyyyYYYYYO."
".OYYYYYYYYYYYYYYOO.."
"...OOOffffffFOOO...."
"......ffffffFF......"
"......ffffffFF......"
"......fffkffkF......"
"......fffkffkF......"
"......fpffffFp......"
".....fffffffFFF....."
".....ffffffFFFF.....";
static const char gs_vcHouse[] =
"......................NNNN...."
"......................nnnN...."
"............rr........nnnN...."
"..........rrrrrr......nnnN...."
"........rrrrrrrrrr....nnnN...."
"......rrrrprrrrrrrrr..nnnN...."
"....rrrrppprrrrprrrrrrnnnN...."
"...rrrrrrrrrrrppprrrrrrrrr...."
"..rrrrprrrrrrrrrrrrrprrrrrRR.."
".rrrrppprrrrprrrrrrppprrrrRRR."
"rrrrrrrrrrrppprrrrrrrrrrrRRRRR"
"RRRRRRRRRRRRRRRRRRRRRRRRRRRRRR"
"..nffffffffffffffffffffffffN.."
"..nfNNNNNNffffffffffNNNNNNfN.."
"..nfNcccyNfffnnnnfffNcccyNfN.."
"..nfNccyyNffnmmmmnffNccyyNfN.."
"..nfNNNNNNffnmmmmnffNNNNNNfN.."
"..nfNcyyyNffnmmmmnffNcyyyNfN.."
"..nfNNNNNNffnmmymnffNNNNNNfN.."
"..nffffffffFnmmmmnFfffffffFN.."
"..nFgFgFFFFFnmmmmnFFFFgFgFFN.."
"..NNGNGNNNNNnmmmmnNNNNGNGNNN..";
static const char gs_vcSign[] =
"..mmmmmmmmm..."
".mnnnnnnnnnm.."
".mnkknknkknnm."
".mnnnnnnnnnnnm"
".mnknkkknknnm."
".mnnnnnnnnnm.."
"..NNNNNNNNN..."
".....nN......."
".....nN......."
".....nN......."
"....gnNg......";
static const char gs_vcChest[] =
".nnnnnnnnnnnn."
"nmmmmmmmmmmmnN"
"nmnnnnnnnnnnnN"
"yyyyyyyyyyyyyY"
"nnnnnyyyynnnnN"
"nmnnnykkynnnnN"
"nmnnnyyyynnnnN"
"nmnnnnnnnnnnnN"
"NNNNNNNNNNNNNN";
static const char gs_vcRock[] =
"....WWWs...."
"..WWWsssss.."
".WWsssssssS."
".WssssSssSS."
"WsssssssSSSS"
"SSssSSSSSSSS";
static const char gs_vcFlower[] =
".w.w."
"wwyww"
".wyw."
"..g.."
".gg..";
static const char gs_vcStar[] =
"...y..."
"...y..."
".yywyy."
"yywwwyy"
".yywyy."
"..yyy.."
".y...y.";
static const char gs_vcSpark[] =
"..w.."
"..w.."
"wwwww"
"..w.."
"..w..";
static const char gs_vcGem[] =
"...ccccc..."
"..cwwccbb.."
".cwwcccbbb."
"cwwcccccbbb"
".cccccbbbB."
"..ccccbbB.."
"...cccbB..."
"....cbB...."
".....B.....";
static const char gs_vcHand[] =
"yy......"
"yyyy...."
"yywyyy.."
"yywwyyyy"
"yywyyyYY"
"yyyyYY.."
"yyYY...."
"YY......";
static const char gs_vcBell[] =
"....yy...."
"...yyyy..."
"..ywyyyY.."
"..ywyyyY.."
"..ywyyyY.."
".yyyyyyYY."
"yyyyyyyyYY"
"...YYY....";

/**
 *  그림 번호로 글자표와 크기 찾기 (0~21은 프로그램 그림, 그 위는 주인공, 슬라임, 불, 집 …)
 *
 *  입력   : i (int) - 그림 번호
 *  반환   : SPRITE - 글자표와 가로, 세로 크기
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SetConsoleTitleA() → DrawWindowTitle() → Px_Sprite() → SpriteOf()
 *           또는 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → CreateWindow() → DrawWindowTitle() → Px_Sprite() → SpriteOf()
 *  호출하는 곳 : Px_Width(), Px_Height(), Px_Sprite()
 */
static SPRITE SpriteOf( int i )
{
#define S( n, w ) { SPRITE s = { n, w, ( int )( ( sizeof( n ) - 1 ) / w ) }; return s; }
    switch( i )
    {
    case 0:  S( gs_vcFolder, 16 )
    case 1:  S( gs_vcScroll, 16 )
    case 4:  S( gs_vcChart, 16 )
    case 5:  S( gs_vcShell, 16 )
    case 6:  S( gs_vcPicture, 16 )
    case 7:  S( gs_vcRemote, 16 )
    case 8:  S( gs_vcGear, 16 )
    case 9:  S( gs_vcGlobe, 16 )
    case 10: S( gs_vcCamera, 16 )
    case 15: S( gs_vcHandheld, 16 )
    case 16: S( gs_vcFilm, 16 )
    case 17: S( gs_vcBag, 16 )
    case 18: S( gs_vcDown, 16 )
    case 19: S( gs_vcGlass, 16 )
    case 20: S( gs_vcCalc, 16 )
    case 21: S( gs_vcPalette, 16 )
    case PX_HERO:
    case PX_HERO2:    S( gs_vcHeroBody, 14 )
    case PX_FACE:     S( gs_vcFace, 16 )
    case PX_SLIME:    S( gs_vcSlime1, 15 )
    case PX_SLIME2:   S( gs_vcSlime2, 15 )
    case PX_FLY:      S( gs_vcFly1, 6 )
    case PX_FLY2:     S( gs_vcFly2, 6 )
    case PX_FIRE:     S( gs_vcFire1, 12 )
    case PX_FIRE2:    S( gs_vcFire2, 12 )
    case PX_FIRE3:    S( gs_vcFire3, 12 )
    case PX_MUSHROOM: S( gs_vcMushroom, 10 )
    case PX_BIGMUSH:  S( gs_vcBigMush, 20 )
    case PX_HOUSE:    S( gs_vcHouse, 30 )
    case PX_SIGN:     S( gs_vcSign, 14 )
    case PX_CHEST:    S( gs_vcChest, 14 )
    case PX_ROCK:     S( gs_vcRock, 12 )
    case PX_FLOWER:   S( gs_vcFlower, 5 )
    case PX_STAR:     S( gs_vcStar, 7 )
    case PX_SPARK:    S( gs_vcSpark, 5 )
    case PX_HAND:     S( gs_vcHand, 8 )
    case PX_BELL:     S( gs_vcBell, 10 )
    default:          S( gs_vcGem, 11 )
    }
#undef S
}

/**
 *  그림의 가로 크기
 *
 *  입력   : i (int) - 그림 번호
 *  반환   : int - 점의 수
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → PxTick() → PxLive() → PxPlace() → Px_Width()
 *  호출하는 곳 : PxPlace()
 *  호출하는 함수 : SpriteOf()
 */
int Px_Width( int i )  { return SpriteOf( i ).w; }
/**
 *  그림의 세로 크기 (주인공은 다리 두 줄을 더한다)
 *
 *  입력   : i (int) - 그림 번호
 *  반환   : int - 점의 수
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → PxTick() → PxLive() → PxPlace() → Px_Height()
 *  호출하는 곳 : PxPlace()
 *  호출하는 함수 : SpriteOf()
 */
int Px_Height( int i ) { return SpriteOf( i ).h + ( i == PX_HERO || i == PX_HERO2 ? 2 : 0 ); }

/**
 *  네모를 한 색으로 채우기
 *
 *  입력   : b (PXBUF*) - 그릴 그림 (픽셀 배열, 가로, 세로). 밖으로 나가는 부분은 잘라 낸다
 *           x1 (int) - 왼쪽
 *           y1 (int) - 위쪽
 *           x2 (int) - 오른쪽
 *           y2 (int) - 아래쪽
 *           c (COLOR) - 색
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → PxTick() → PxMenuHead() → Px_Fill()
 *           또는 Win32 앱 → [gs_vGuiExports] w32_MessageBoxA() → DrawButton() → Px_Button() → Px_Fill()
 *  호출하는 곳 : DrawDots(), Tree(), SceneDots(), Px_Scene(), Box(), Px_Ribbon(), Px_Map(), Px_Trail() 외 9곳
 */
void Px_Fill( PXBUF* b, int x1, int y1, int x2, int y2, COLOR c )
{
    if( x1 < 0 ) x1 = 0;
    if( y1 < 0 ) y1 = 0;
    if( x2 >= b->w ) x2 = b->w - 1;
    if( y2 >= b->h ) y2 = b->h - 1;
    for( int y = y1 ; y <= y2 ; y++ )
    {
        COLOR* row = b->p + ( QWORD ) y * b->w;
        for( int x = x1 ; x <= x2 ; x++ ) row[ x ] = c;
    }
}

/**
 *  두 색을 섞기
 *
 *  입력   : a (COLOR) - 첫째 색
 *           b (COLOR) - 둘째 색
 *           w (int) - 둘째 색의 비율 (0~256)
 *  반환   : COLOR - 섞은 색
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_MessageBoxA() → DrawButton() → Px_Button() → Mix()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → DrawButton() → Px_Button() → Mix()
 *  호출하는 곳 : Px_Blend(), Px_Island(), Px_Button(), Px_Bar()
 */
static inline COLOR Mix( COLOR a, COLOR b, int w )
{
    DWORD inv = 256 - w;
    // [비트] 빨강과 파랑을 한 번에, 초록을 따로 계산한 뒤 8비트 밀어 256으로 나누고 합친다
    DWORD rb = ( ( ( a & 0x00FF00FFU ) * inv + ( b & 0x00FF00FFU ) * w ) >> 8 ) & 0x00FF00FFU;
    DWORD g  = ( ( ( a & 0x0000FF00U ) * inv + ( b & 0x0000FF00U ) * w ) >> 8 ) & 0x0000FF00U;
    return rb | g;
}

/**
 *  네모를 반투명한 색으로 덮기
 *
 *  입력   : b (PXBUF*) - 그릴 그림 (픽셀 배열, 가로, 세로). 밖으로 나가는 부분은 잘라 낸다
 *           x1 (int) - 왼쪽
 *           y1 (int) - 위쪽
 *           x2 (int) - 오른쪽
 *           y2 (int) - 아래쪽
 *           c (COLOR) - 색
 *           iAlpha (int) - 진하기 (0~256)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → PxTick() → PxDrawButton() → Px_Blend()
 *  호출하는 곳 : Shadow(), Px_Frame(), Px_Map(), Px_Trail(), PxDrawButton(), PxLive()
 *  호출하는 함수 : Mix()
 */
void Px_Blend( PXBUF* b, int x1, int y1, int x2, int y2, COLOR c, int iAlpha )
{
    if( x1 < 0 ) x1 = 0;
    if( y1 < 0 ) y1 = 0;
    if( x2 >= b->w ) x2 = b->w - 1;
    if( y2 >= b->h ) y2 = b->h - 1;
    for( int y = y1 ; y <= y2 ; y++ )
    {
        COLOR* row = b->p + ( QWORD ) y * b->w;
        for( int x = x1 ; x <= x2 ; x++ ) row[ x ] = Mix( row[ x ], c, iAlpha );
    }
}

/**
 *  글자표 하나를 점으로 그리기. 빈 곳이라도 옆에 점이 있으면 어두운 선을 넣어 둘레를 만든다
 *
 *  입력   : b (PXBUF*) - 그릴 그림 (픽셀 배열, 가로, 세로). 밖으로 나가는 부분은 잘라 낸다
 *           pc (const char*) - 글자표
 *           w (int) - 글자표의 가로 크기
 *           h (int) - 글자표의 세로 크기
 *           x (int) - 가로 위치
 *           y (int) - 세로 위치
 *           s (int) - 점 하나의 크기 (픽셀)
 *           iFlags (int) - PX_FLIP = 좌우를 뒤집기, PX_NOOUTLINE = 둘레의 어두운 선 없이
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SetConsoleTitleA() → DrawWindowTitle() → Px_Sprite() → DrawDots()
 *           또는 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → CreateWindow() → DrawWindowTitle() → Px_Sprite() → DrawDots()
 *  호출하는 곳 : Px_Sprite()
 *  호출하는 함수 : Px_Fill(), ColorOf()
 */
static void DrawDots( PXBUF* b, const char* pc, int w, int h, int x, int y, int s, int iFlags )
{
// [비트] 뒤집기 비트가 1이면 오른쪽 열부터 읽는다
#define DOT( i, j ) ( ( i ) < 0 || ( j ) < 0 || ( i ) >= w || ( j ) >= h ? '.' : pc[ ( j ) * w + ( ( iFlags & PX_FLIP ) ? w - 1 - ( i ) : ( i ) ) ] )
    for( int j = -1 ; j <= h ; j++ )
        for( int i = -1 ; i <= w ; i++ )
        {
            char c = DOT( i, j );
            if( c == '.' )
            {
                // [비트] 둘레 선을 넣지 않는 비트인가
                if( iFlags & PX_NOOUTLINE ) continue;
                if( DOT( i - 1, j ) == '.' && DOT( i + 1, j ) == '.' && DOT( i, j - 1 ) == '.' && DOT( i, j + 1 ) == '.' ) continue;
                c = 'k';
            }
            Px_Fill( b, x + i * s, y + j * s, x + i * s + s - 1, y + j * s + s - 1, ColorOf( c ) );
        }
#undef DOT
}

/**
 *  그림 하나 그리기 (주인공은 몸과 다리를 나누어 그린다)
 *
 *  입력   : b (PXBUF*) - 그릴 그림 (픽셀 배열, 가로, 세로). 밖으로 나가는 부분은 잘라 낸다
 *           i (int) - 그림 번호
 *           x (int) - 가로 위치
 *           y (int) - 세로 위치
 *           s (int) - 점 하나의 크기 (픽셀)
 *           iFlags (int) - PX_FLIP = 좌우를 뒤집기, PX_NOOUTLINE = 둘레의 어두운 선 없이
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SetConsoleTitleA() → DrawWindowTitle() → Px_Sprite()
 *           또는 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → CreateWindow() → DrawWindowTitle() → Px_Sprite()
 *  호출하는 곳 : SceneDots(), PixelBack(), DrawTaskbarContents(), PxStatus(), PxDrawButton(), PxLive(), PxBannerDraw(), PxMenuItem(), DrawWindowTitle()
 *  호출하는 함수 : SpriteOf(), DrawDots()
 */
void Px_Sprite( PXBUF* b, int i, int x, int y, int s, int iFlags )
{
    SPRITE sp = SpriteOf( i );
    if( i == PX_HERO || i == PX_HERO2 )
        DrawDots( b, i == PX_HERO ? gs_vcHero1 : gs_vcHero2, 14, 2, x, y + sp.h * s, s, iFlags );
    DrawDots( b, sp.pcDots, sp.w, sp.h, x, y, s, iFlags );
}

// =============================================================================
// Landscape
// =============================================================================
/**
 *  자리마다 정해진 난수 (같은 자리면 늘 같은 값)
 *
 *  입력   : x (int) - 가로 위치
 *           y (int) - 세로 위치
 *  반환   : DWORD - 32비트 난수
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → PxInit() → Px_Map() → Hash()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → DrawBackgroundImage() → DrawProceduralDesktopWallpaper() → Px_Scene() → SceneDots() → Hash()
 *  호출하는 곳 : Noise(), Tree(), SceneDots(), Px_Map(), Px_Island()
 */
static DWORD Hash( int x, int y )
{
    DWORD h = ( DWORD ) x * 374761393U + ( DWORD ) y * 668265263U + 0x9E37U;
    // [비트] 위쪽 비트를 아래로 내려 섞고 큰 홀수를 곱한다
    h = ( h ^ ( h >> 13 ) ) * 1274126177U;
    // [비트] 위쪽 16비트를 아래쪽에 섞는다
    return h ^ ( h >> 16 );
}

/**
 *  부드럽게 이어지는 난수: 모눈의 네 귀퉁이 값을 거리에 따라 섞는다
 *
 *  입력   : x (int) - 가로 위치
 *           y (int) - 세로 위치
 *           cell (int) - 모눈 한 칸의 크기
 *           seed (int) - 모양을 바꾸는 수
 *  반환   : int - 0~255
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → PxInit() → Px_Map() → Noise()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → DrawBackgroundImage() → DrawProceduralDesktopWallpaper() → Px_Scene() → SceneDots() → Noise()
 *  호출하는 곳 : RoadAt(), PondAt(), SceneDots(), Px_Map()
 *  호출하는 함수 : Hash()
 */
static int Noise( int x, int y, int cell, int seed )
{
    int gx = x / cell, gy = y / cell, fx = ( x % cell ) * 256 / cell, fy = ( y % cell ) * 256 / cell;
    fx = fx * fx / 256 * ( 768 - 2 * fx ) / 256;
    fy = fy * fy / 256 * ( 768 - 2 * fy ) / 256;
    // [비트] 해시의 아래 8비트만 쓴다 (0~255)
    int a = Hash( gx + seed, gy ) & 255, b = Hash( gx + 1 + seed, gy ) & 255;
    int c = Hash( gx + seed, gy + 1 ) & 255, d = Hash( gx + 1 + seed, gy + 1 ) & 255;
    int t = a + ( b - a ) * fx / 256, u = c + ( d - c ) * fx / 256;
    return t + ( u - t ) * fy / 256;
}

static const BYTE gs_vbBayer[ 16 ] = { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };

/**
 *  사인 값 (한 바퀴 = 64)
 *
 *  입력   : i (int) - 각도
 *  반환   : int - -127~127
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → PxInit() → Px_Map() → Sin64()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → DrawBackgroundImage() → DrawProceduralDesktopWallpaper() → Px_Scene() → SceneDots() → RoadAt() → Sin64()
 *  호출하는 곳 : RoadY(), RoadAt(), Px_Map(), Px_Trail()
 */
static int Sin64( int i )
{
    static const signed char v[ 17 ] = { 0, 12, 25, 37, 49, 60, 71, 81, 90, 98, 106, 112, 117, 122, 125, 126, 127 };
    // [비트] 64로 나눈 나머지 = 한 바퀴 안의 각도
    i &= 63;
    // [비트] 아래 5비트 = 반 바퀴 안의 자리. 뒤 반 바퀴는 부호만 바꾼다
    int k = i & 31;
    int a = v[ k <= 16 ? k : 32 - k ];
    return i < 32 ? a : -a;
}

/**
 *  숲의 점 하나를 몇 픽셀로 그릴지
 *
 *  입력   : w (int) - 가로 크기
 *           h (int) - 세로 크기
 *  반환   : int - 3 (세로가 1000 이상일 때) 또는 2
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → PxTick() → PxLive() → Px_SceneScale()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → DrawBackgroundImage() → DrawProceduralDesktopWallpaper() → Px_Scene() → Px_SceneScale()
 *  호출하는 곳 : Px_PathY(), Px_ScenePlaces(), Px_Scene(), PxPlace(), PxLive()
 */
int Px_SceneScale( int w, int h ) { return h >= 1000 ? 3 : 2; }

/**
 *  가로 위치에서 길의 세로 위치 (사인 두 개를 더해 구불구불하게)
 *
 *  입력   : x (int) - 가로 위치
 *           w (int) - 가로 크기
 *           h (int) - 세로 크기
 *  반환   : int - 세로 위치 (숲의 점)
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → PxTick() → PxLive() → Px_PathY() → RoadY()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → DrawBackgroundImage() → DrawProceduralDesktopWallpaper() → Px_Scene() → SceneDots() → RoadAt() → RoadY()
 *  호출하는 곳 : Px_PathY(), RoadAt()
 *  호출하는 함수 : Sin64()
 */
static int RoadY( int x, int w, int h )     // in dots of the landscape
{
    return h * 83 / 100 + Sin64( x * 64 / ( w * 5 / 8 ) ) * 5 / 127 + Sin64( x * 64 / ( w / 3 ) + 9 ) * 3 / 127;
}

/**
 *  화면의 가로 위치에서 길의 세로 위치
 *
 *  입력   : x (int) - 가로 위치
 *           w (int) - 가로 크기
 *           h (int) - 세로 크기
 *  반환   : int - 세로 위치 (화면 픽셀)
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → PxTick() → PxLive() → Px_PathY()
 *  호출하는 곳 : PxLive()
 *  호출하는 함수 : Px_SceneScale(), RoadY()
 */
int Px_PathY( int x, int w, int h )
{
    int s = Px_SceneScale( w, h );
    return RoadY( x < 0 ? 0 : x / s, w / s, h / s ) * s;
}

/**
 *  이 자리가 길인가
 *
 *  입력   : x (int) - 가로 위치
 *           y (int) - 세로 위치
 *           w (int) - 가로 크기
 *           h (int) - 세로 크기
 *  반환   : int - 0 = 아님, 1 = 길의 가장자리, 2 = 길
 *  콜스택 : 부트로더 → START → Main() → … → DrawBackgroundImage() → DrawProceduralDesktopWallpaper() → Px_Scene() → SceneDots() → RoadAt()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → DrawBackgroundImage() → DrawProceduralDesktopWallpaper() → Px_Scene() → SceneDots() → RoadAt()
 *  호출하는 곳 : SceneDots()
 *  호출하는 함수 : RoadY(), Noise(), Sin64()
 */
static int RoadAt( int x, int y, int w, int h )
{
    int d = y - RoadY( x, w, h ), e = ( int )( Noise( x, y, 5, 77 ) / 64 );
    int d2 = x - ( w * 23 / 100 + Sin64( y * 64 / ( h * 2 / 3 ) ) * 10 / 127 );
    int d3 = x - ( w * 79 / 100 + Sin64( y * 64 / ( h * 3 / 4 ) + 20 ) * 8 / 127 );
    if( d < 0 ) d = -d;
    if( d2 < 0 ) d2 = -d2;
    if( d3 < 0 ) d3 = -d3;
    if( y > RoadY( x, w, h ) ) d2 = 99;
    else d3 = 99;
    d -= 12; d2 -= 9; d3 -= 8;
    if( d2 < d ) d = d2;
    if( d3 < d ) d = d3;
    d += e;
    return d < 0 ? 2 : d < 2 ? 1 : 0;
}

/**
 *  이 자리에서 연못까지의 거리
 *
 *  입력   : x (int) - 가로 위치
 *           y (int) - 세로 위치
 *           w (int) - 가로 크기
 *           h (int) - 세로 크기
 *  반환   : int - 0보다 작으면 물, 0~3은 모래, 더 크면 풀
 *  콜스택 : 부트로더 → START → Main() → … → DrawBackgroundImage() → DrawProceduralDesktopWallpaper() → Px_Scene() → SceneDots() → PondAt()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → DrawBackgroundImage() → DrawProceduralDesktopWallpaper() → Px_Scene() → SceneDots() → PondAt()
 *  호출하는 곳 : SceneDots()
 *  호출하는 함수 : Noise()
 */
static int PondAt( int x, int y, int w, int h )
{
    int rx = w * 9 / 100, ry = h * 10 / 100;
    int dx = ( x - w * 88 / 100 ) * 256 / rx, dy = ( y - h * 22 / 100 ) * 256 / ry;
    int d = ( dx * dx + dy * dy ) / 256;
    return ( d - 256 ) / 14 + ( Noise( x, y, 9, 31 ) - 128 ) / 26;
}

/**
 *  움직이는 것을 놓을 자리: 모닥불과 연못
 *
 *  입력   : w (int) - 가로 크기
 *           h (int) - 세로 크기
 *  출력   : piFireX (int*) - 모닥불의 가로 위치
 *           piFireY (int*) - 모닥불의 세로 위치
 *           piPondX (int*) - 연못의 가로 위치
 *           piPondY (int*) - 연못의 세로 위치
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → PxTick() → PxLive() → Px_ScenePlaces()
 *  호출하는 곳 : PxLive()
 *  호출하는 함수 : Px_SceneScale()
 */
void Px_ScenePlaces( int w, int h, int* piFireX, int* piFireY, int* piPondX, int* piPondY )
{
    int s = Px_SceneScale( w, h );
    *piFireX = w / s * 11 / 100 * s;
    *piFireY = h / s * 66 / 100 * s;
    *piPondX = w / s * 88 / 100 * s;
    *piPondY = h / s * 22 / 100 * s;
}

/**
 *  땅에 타원 모양의 그림자 그리기
 *
 *  입력   : b (PXBUF*) - 그릴 그림 (픽셀 배열, 가로, 세로). 밖으로 나가는 부분은 잘라 낸다
 *           cx (int) - 가운데의 가로 위치
 *           y (int) - 세로 위치
 *           rx (int) - 가로 반지름
 *           ry (int) - 세로 반지름
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → DrawBackgroundImage() → DrawProceduralDesktopWallpaper() → Px_Scene() → SceneDots() → Shadow()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → DrawBackgroundImage() → DrawProceduralDesktopWallpaper() → Px_Scene() → SceneDots() → Shadow()
 *  호출하는 곳 : Tree(), SceneDots()
 *  호출하는 함수 : Px_Blend()
 */
static void Shadow( PXBUF* b, int cx, int y, int rx, int ry )
{
    for( int j = -ry ; j <= ry ; j++ )
        for( int i = -rx ; i <= rx ; i++ )
            if( i * i * ry * ry + j * j * rx * rx <= rx * rx * ry * ry )
                Px_Blend( b, cx + i, y + j, cx + i, y + j, RGB( 14, 40, 48 ), 96 );
}

/**
 *  이 자리가 나뭇잎 안인가
 *
 *  입력   : kind (int) - 0 = 둥근 나무, 1 = 전나무
 *           i (int) - 나무 가운데에서의 가로 거리
 *           j (int) - 나무 밑에서의 세로 거리 (위가 음수)
 *  반환   : BOOL - 안이면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → DrawProceduralDesktopWallpaper() → Px_Scene() → SceneDots() → Tree() → InCrown()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → DrawBackgroundImage() → DrawProceduralDesktopWallpaper() → Px_Scene() → SceneDots() → Tree() → InCrown()
 *  호출하는 곳 : Tree()
 */
static BOOL InCrown( int kind, int i, int j )
{
    static const signed char v[ 5 ][ 3 ] = { { 0, -29, 9 }, { -8, -22, 9 }, { 8, -22, 9 }, { 0, -18, 10 }, { 0, -24, 11 } };
    if( kind )      // fir: three skirts
    {
        int a = i < 0 ? -i : i;
        if( j < -40 || j > -7 ) return FALSE;
        int t = ( j + 40 ) % 11, k = ( j + 40 ) / 11;
        // [비트] 비트 0으로 홀수 열만 한 점 짧게 하여 끝을 들쭉날쭉하게 만든다
        return a <= 1 + k * 3 + t * 5 / 6 - ( t > 8 && ( a & 1 ) ? 1 : 0 );
    }
    for( int k = 0 ; k < 5 ; k++ )
    {
        int dx = i - v[ k ][ 0 ], dy = j - v[ k ][ 1 ];
        if( dx * dx + dy * dy <= v[ k ][ 2 ] * v[ k ][ 2 ] ) return TRUE;
    }
    return FALSE;
}

/**
 *  나무 한 그루 그리기: 그림자, 줄기, 잎(왼쪽 위에서 빛을 받는다)
 *
 *  입력   : b (PXBUF*) - 그릴 그림 (픽셀 배열, 가로, 세로). 밖으로 나가는 부분은 잘라 낸다
 *           x (int) - 가로 위치
 *           y (int) - 세로 위치
 *           kind (int) - 0 = 둥근 나무, 1 = 전나무
 *           seed (DWORD) - 모양을 바꾸는 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → DrawBackgroundImage() → DrawProceduralDesktopWallpaper() → Px_Scene() → SceneDots() → Tree()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → DrawBackgroundImage() → DrawProceduralDesktopWallpaper() → Px_Scene() → SceneDots() → Tree()
 *  호출하는 곳 : SceneDots()
 *  호출하는 함수 : Shadow(), Px_Fill(), InCrown(), Hash()
 */
static void Tree( PXBUF* b, int x, int y, int kind, DWORD seed )
{
    static const COLOR vstLeaf[ 3 ][ 4 ] =
    {
        { RGB( 26, 84, 66 ), RGB( 42, 122, 76 ), RGB( 76, 164, 82 ), RGB( 140, 208, 98 ) },
        { RGB( 22, 72, 74 ), RGB( 32, 102, 88 ), RGB( 54, 138, 100 ), RGB( 104, 184, 120 ) },
        { RGB( 60, 78, 50 ), RGB( 126, 122, 54 ), RGB( 196, 170, 70 ), RGB( 246, 218, 110 ) },
    };
    const COLOR* c = vstLeaf[ kind ? 1 : ( seed % 13 ) == 0 ? 2 : 0 ];
    COLOR line = RGB( 16, 40, 48 );
    Shadow( b, x + 1, y, 13, 4 );
    Px_Fill( b, x - 3, y - 11, x + 3, y + 1, line );
    Px_Fill( b, x - 2, y - 11, x + 2, y, RGB( 126, 80, 52 ) );
    Px_Fill( b, x + 1, y - 11, x + 2, y, RGB( 88, 54, 44 ) );
    for( int j = -42 ; j <= -5 ; j++ )
        for( int i = -20 ; i <= 20 ; i++ )
        {
            BOOL in = InCrown( kind, i, j );
            if( in == FALSE )
            {
                if( InCrown( kind, i - 1, j ) || InCrown( kind, i + 1, j ) || InCrown( kind, i, j - 1 ) || InCrown( kind, i, j + 1 ) )
                    Px_Fill( b, x + i, y + j, x + i, y + j, line );
                continue;
            }
            // light from the upper left, leaves in small clumps
            int l;
            if( kind )
            {
                int t = ( j + 40 ) % 11;
                l = 150 - i * 11 - t * 12;
            }
            else l = 120 - i * 7 - ( j + 24 ) * 8;
            // [비트] 해시의 아래 6비트(0~63)로 잎의 밝기를 조금씩 다르게 한다
            l += ( int )( Hash( ( i + 40 ) / 3 + ( int )( seed & 63 ), ( j + 60 + ( ( i + 40 ) / 3 & 1 ) ) / 2 ) & 63 ) - 32;
            int k = l < 40 ? 0 : l < 118 ? 1 : l < 190 ? 2 : 3;
            Px_Fill( b, x + i, y + j, x + i, y + j, c[ k ] );
        }
}

/**
 *  숲 전체를 작은 그림으로 그리기: 풀밭, 길, 연못 → 풀과 꽃과 돌 → 나무(뒤에서 앞으로) → 집, 상자, 버섯
 *
 *  입력   : b (PXBUF*) - 그릴 그림 (픽셀 배열, 가로, 세로). 밖으로 나가는 부분은 잘라 낸다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawBackgroundImage() → DrawProceduralDesktopWallpaper() → Px_Scene() → SceneDots()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → DrawBackgroundImage() → DrawProceduralDesktopWallpaper() → Px_Scene() → SceneDots()
 *  호출하는 곳 : Px_Scene()
 *  호출하는 함수 : Noise(), RoadAt(), PondAt(), Hash(), Px_Fill(), Tree(), Shadow(), Px_Sprite()
 */
static void SceneDots( PXBUF* b )
{
    static const COLOR vstGrass[ 4 ] = { RGB( 52, 126, 82 ), RGB( 66, 144, 84 ), RGB( 82, 160, 88 ), RGB( 104, 178, 94 ) };
    int w = b->w, h = b->h;
    for( int y = 0 ; y < h ; y++ )
        for( int x = 0 ; x < w ; x++ )
        {
            // [비트] 가로와 세로의 아래 2비트로 4x4 표(디더링)에서 값을 꺼내 색의 경계를 자연스럽게 만든다
            int bay = gs_vbBayer[ ( y & 3 ) * 4 + ( x & 3 ) ];
            int n = ( Noise( x, y, 46, 1 ) * 3 + Noise( x, y, 13, 5 ) ) / 4;
            int k = ( n * 4 + bay * 9 - 64 ) / 256;
            COLOR c = vstGrass[ k < 0 ? 0 : k > 3 ? 3 : k ];
            int road = RoadAt( x, y, w, h ), pond = PondAt( x, y, w, h );
            if( road )
            {
                int m = Noise( x, y, 9, 41 ) + bay * 5;
                c = road == 1 ? RGB( 112, 80, 62 ) : m > 200 ? RGB( 206, 164, 112 ) : m > 110 ? RGB( 188, 144, 98 ) : RGB( 170, 126, 86 );
                if( road == 2 && ( Hash( x / 2, y / 2 ) % 97 ) == 0 ) c = RGB( 142, 104, 76 );
            }
            if( pond < 4 )
            {
                int m = Noise( x, y * 2, 12, 9 ) + bay * 4;
                c = pond >= 1 ? RGB( 226, 204, 142 ) : pond >= 0 ? RGB( 190, 162, 108 ) :
                    pond >= -2 ? RGB( 150, 226, 236 ) : m > 190 ? RGB( 96, 190, 232 ) : m > 90 ? RGB( 70, 162, 220 ) : RGB( 52, 138, 204 );
            }
            b->p[ ( QWORD ) y * w + x ] = c;
        }

    // tufts of grass, flowers, stones
    for( int gy = 0 ; gy < h / 11 ; gy++ )
        for( int gx = 0 ; gx < w / 13 ; gx++ )
        {
            DWORD r = Hash( gx + 500, gy + 90 );
            // [비트] 해시의 여러 자리에서 비트를 꺼내 서로 다른 난수로 쓴다
            int x = gx * 13 + ( int )( r % 10 ), y = gy * 11 + ( int )( ( r >> 8 ) % 8 );
            if( RoadAt( x, y, w, h ) || RoadAt( x + 5, y + 4, w, h ) || PondAt( x, y, w, h ) < 7 ) continue;
            // [비트] 해시의 위 16비트로 종류를 고른다
            int k = ( r >> 16 ) % 23;
            if( k < 9 )
            {
                // [비트] 비트 0으로 어두운 풀과 밝은 풀을 번갈아 쓴다
                COLOR c = ( k & 1 ) ? RGB( 40, 110, 76 ) : RGB( 134, 200, 104 );
                Px_Fill( b, x, y, x, y + 2, c );
                Px_Fill( b, x + 2, y - 1, x + 2, y + 2, c );
                Px_Fill( b, x + 4, y + 1, x + 4, y + 2, c );
            }
            else if( k < 12 )
            {
                COLOR c = k == 9 ? RGB( 255, 236, 130 ) : k == 10 ? RGB( 255, 170, 196 ) : RGB( 240, 246, 255 );
                Px_Fill( b, x, y, x + 2, y, c );
                Px_Fill( b, x + 1, y - 1, x + 1, y + 1, c );
                Px_Fill( b, x + 1, y, x + 1, y, RGB( 236, 150, 60 ) );
                Px_Fill( b, x + 1, y + 2, x + 1, y + 3, RGB( 40, 110, 76 ) );
            }
            else if( k == 12 )
            {
                Px_Fill( b, x, y, x + 3, y + 2, RGB( 84, 96, 122 ) );
                Px_Fill( b, x, y - 1, x + 2, y + 1, RGB( 164, 176, 198 ) );
            }
        }

    // trees from the back to the front: a forest at the edges, single ones inside
    for( int gy = 0 ; gy < h / 15 + 3 ; gy++ )
        for( int gx = -1 ; gx < w / 23 + 1 ; gx++ )
        {
            DWORD r = Hash( gx + 90, gy + 7 );
            // [비트] 비트 0으로 한 줄씩 엇갈리게 놓고, 해시의 비트로 조금씩 흩뜨린다
            int x = gx * 23 + ( gy & 1 ) * 11 + ( int )( r % 9 ), y = gy * 15 + 4 + ( int )( ( r >> 6 ) % 7 );
            int edge = x < w / 2 ? x : w - 1 - x;
            int top = y - 20 < h - y ? y - 20 : h - y + 6;
            if( top < edge ) edge = top;
            int chance = edge < 14 ? 100 : edge < 34 ? 70 : edge < 60 ? 26 : 7;
            // [비트] 해시의 비트 12부터로 심을지 정한다
            if( ( int )( ( r >> 12 ) % 100 ) >= chance ) continue;
            BOOL bFree = TRUE;
            for( int j = -40 ; j <= 6 && bFree ; j += 6 )
                for( int i = -14 ; i <= 14 && bFree ; i += 7 )
                    if( x + i >= 0 && x + i < w && y + j >= 0 && y + j < h &&
                        ( RoadAt( x + i, y + j, w, h ) || PondAt( x + i, y + j, w, h ) < 5 ) ) bFree = FALSE;
            // the clearing with the house and the fire
            if( x > w * 3 / 100 && x < w * 21 / 100 && y > h * 44 / 100 && y < h * 80 / 100 ) bFree = FALSE;
            // [비트] 해시의 비트 20부터로 나무의 종류를, 비트 3부터로 모양을 정한다
            if( bFree ) Tree( b, x, y, ( r >> 20 ) % 5 < 2, r >> 3 );
        }

    int fx = w * 11 / 100, fy = h * 66 / 100;
    Shadow( b, w * 7 / 100 + 9, h * 57 / 100 + 5, 18, 4 );
    Px_Sprite( b, PX_HOUSE, w * 7 / 100 - 6, h * 57 / 100 - 18, 1, 0 );
    Shadow( b, fx + 6, fy + 11, 10, 3 );
    Px_Sprite( b, PX_CHEST, fx + 26, fy + 3, 1, 0 );
    Px_Sprite( b, PX_SIGN, w * 27 / 100, h * 83 / 100 - 34, 1, 0 );
    Px_Sprite( b, PX_BIGMUSH, w * 93 / 100, h * 62 / 100, 1, 0 );
    Px_Sprite( b, PX_BIGMUSH, w * 72 / 100, h * 92 / 100, 1, PX_FLIP );
    Px_Sprite( b, PX_MUSHROOM, w * 90 / 100, h * 68 / 100, 1, 0 );
    Px_Sprite( b, PX_MUSHROOM, w * 34 / 100, h * 94 / 100 - 4, 1, 0 );
    Px_Sprite( b, PX_ROCK, w * 77 / 100, h * 30 / 100, 1, 0 );
    Px_Sprite( b, PX_ROCK, w * 45 / 100, h * 93 / 100, 1, PX_FLIP );
    Px_Sprite( b, PX_FLOWER, w * 80 / 100, h * 34 / 100, 1, 0 );
}

/**
 *  바탕화면의 숲 그리기: 작은 그림을 만든 뒤 2배나 3배로 늘린다. 메모리가 모자라면 초록색만 채운다
 *
 *  입력   : w (int) - 가로 크기
 *           h (int) - 세로 크기
 *  출력   : pstOut (COLOR*) - 화면 크기의 그림
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawBackgroundImage() → DrawProceduralDesktopWallpaper() → Px_Scene()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → DrawBackgroundImage() → DrawProceduralDesktopWallpaper() → Px_Scene()
 *  호출하는 곳 : DrawProceduralDesktopWallpaper()
 *  호출하는 함수 : Px_SceneScale(), AllocateMemory(), Px_Fill(), SceneDots(), FreeMemory()
 */
void Px_Scene( COLOR* pstOut, int w, int h )
{
    int s = Px_SceneScale( w, h );
    PXBUF b;
    b.w = ( w + s - 1 ) / s;
    b.h = ( h + s - 1 ) / s;
    b.p = ( COLOR* ) AllocateMemory( ( QWORD ) b.w * b.h * sizeof( COLOR ) );
    if( b.p == NULL )
    {
        b.p = pstOut; b.w = w; b.h = h;
        Px_Fill( &b, 0, 0, w - 1, h - 1, RGB( 66, 144, 84 ) );
        return;
    }
    SceneDots( &b );
    for( int y = 0 ; y < h ; y++ )
    {
        COLOR* src = b.p + ( QWORD )( y / s ) * b.w;
        COLOR* dst = pstOut + ( QWORD ) y * w;
        for( int x = 0, k = 0, n = 0 ; x < w ; x++ )
        {
            dst[ x ] = src[ k ];
            if( ++n == s ) { n = 0; k++; }
        }
    }
    FreeMemory( b.p );
}

// =============================================================================
// Parts of the windows
// =============================================================================
#define U 2     // size of one dot of the frames

/**
 *  귀퉁이를 계단처럼 깎은 네모
 *
 *  입력   : b (PXBUF*) - 그릴 그림 (픽셀 배열, 가로, 세로). 밖으로 나가는 부분은 잘라 낸다
 *           x1 (int) - 왼쪽
 *           y1 (int) - 위쪽
 *           x2 (int) - 오른쪽
 *           y2 (int) - 아래쪽
 *           n (int) - 깎는 점의 수
 *           c (COLOR) - 색
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_MessageBoxA() → DrawButton() → Px_Button() → Box()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → DrawButton() → Px_Button() → Box()
 *  호출하는 곳 : Px_Frame(), Px_Ribbon(), Px_Button(), Px_Bar()
 *  호출하는 함수 : Px_Fill()
 */
static void Box( PXBUF* b, int x1, int y1, int x2, int y2, int n, COLOR c )
{
    for( int k = 0 ; k < n ; k++ )
    {
        int in = ( n - k ) * U;
        Px_Fill( b, x1 + in, y1 + k * U, x2 - in, y1 + k * U + U - 1, c );
        Px_Fill( b, x1 + in, y2 - k * U - U + 1, x2 - in, y2 - k * U, c );
    }
    Px_Fill( b, x1, y1 + n * U, x2, y2 - n * U, c );
}

/**
 *  창틀 그리기: 그림자, 어두운 선, 밝은 선, 안쪽
 *
 *  입력   : b (PXBUF*) - 그릴 그림 (픽셀 배열, 가로, 세로). 밖으로 나가는 부분은 잘라 낸다
 *           x1 (int) - 왼쪽
 *           y1 (int) - 위쪽
 *           x2 (int) - 오른쪽
 *           y2 (int) - 아래쪽
 *           stInside (COLOR) - 안쪽 색
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → PxInit() → Px_Frame()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → PxInit() → Px_Frame()
 *  호출하는 곳 : PixelBack(), PxInit(), PxBannerDraw(), PxMenuBack()
 *  호출하는 함수 : Px_Blend(), Box()
 */
void Px_Frame( PXBUF* b, int x1, int y1, int x2, int y2, COLOR stInside )
{
    Px_Blend( b, x1 + 6, y2 + 1, x2 + 6, y2 + 6, RGB( 10, 24, 40 ), 110 );
    Px_Blend( b, x2 + 1, y1 + 8, x2 + 6, y2, RGB( 10, 24, 40 ), 110 );
    Box( b, x1, y1, x2, y2, 3, RGB( 48, 54, 92 ) );
    Box( b, x1 + U, y1 + U, x2 - U, y2 - U, 2, RGB( 244, 249, 255 ) );
    Box( b, x1 + 2 * U, y1 + 2 * U, x2 - U, y2 - U, 2, RGB( 158, 178, 210 ) );
    Box( b, x1 + 2 * U, y1 + 2 * U, x2 - 2 * U, y2 - 2 * U, 2, RGB( 212, 224, 240 ) );
    Box( b, x1 + 4 * U, y1 + 4 * U, x2 - 4 * U, y2 - 4 * U, 1, RGB( 112, 128, 168 ) );
    Box( b, x1 + 5 * U, y1 + 5 * U, x2 - 5 * U, y2 - 5 * U, 1, stInside );
}

/**
 *  제목을 쓰는 리본 그리기
 *
 *  입력   : b (PXBUF*) - 그릴 그림 (픽셀 배열, 가로, 세로). 밖으로 나가는 부분은 잘라 낸다
 *           cx (int) - 가운데의 가로 위치
 *           y (int) - 세로 위치
 *           w (int) - 가로 크기
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → PxInit() → Px_Ribbon()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → PxInit() → Px_Ribbon()
 *  호출하는 곳 : PxInit(), PxMenuBack()
 *  호출하는 함수 : Px_Fill(), Box()
 */
void Px_Ribbon( PXBUF* b, int cx, int y, int w )
{
    COLOR line = RGB( 46, 40, 92 ), body = RGB( 110, 104, 196 ), light = RGB( 176, 176, 242 ), dark = RGB( 78, 70, 156 );
    int x1 = cx - w / 2, x2 = cx + w / 2;
    // the two ends behind
    for( int k = 0 ; k < 2 ; k++ )
    {
        int a = k ? x2 - 8 : x1 - 20, e = k ? x2 + 20 : x1 + 8;
        Px_Fill( b, a, y + 8, e, y + 31, line );
        Px_Fill( b, a + ( k ? 0 : 2 ), y + 10, e - ( k ? 2 : 0 ), y + 29, dark );
        for( int j = 0 ; j < 6 ; j++ )      // notch
        {
            int d = j < 3 ? j * 2 + 2 : ( 6 - j ) * 2;
            int yy = y + 14 + j * 2;
            Px_Fill( b, k ? e - d : a, yy, k ? e : a + d, yy + 1, line );
        }
    }
    Box( b, x1, y, x2, y + 27, 2, line );
    Box( b, x1 + U, y + U, x2 - U, y + 25, 1, body );
    Px_Fill( b, x1 + 6, y + 2, x2 - 6, y + 3, light );
    Px_Fill( b, x1 + 6, y + 22, x2 - 6, y + 25, dark );
    for( int k = 0 ; k < 2 ; k++ )          // rivets
    {
        int a = k ? x2 - 14 : x1 + 10;
        Px_Fill( b, a, y + 11, a + 3, y + 14, RGB( 255, 220, 92 ) );
        Px_Fill( b, a, y + 11, a + 1, y + 12, RGB( 255, 255, 255 ) );
    }
}

/**
 *  큰 창 안의 밝은 지도 그리기
 *
 *  입력   : b (PXBUF*) - 그릴 그림 (픽셀 배열, 가로, 세로). 밖으로 나가는 부분은 잘라 낸다
 *           x1 (int) - 왼쪽
 *           y1 (int) - 위쪽
 *           x2 (int) - 오른쪽
 *           y2 (int) - 아래쪽
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → PxInit() → Px_Map()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → PxInit() → Px_Map()
 *  호출하는 곳 : PxInit()
 *  호출하는 함수 : Noise(), Sin64(), Hash(), Px_Fill(), Px_Blend()
 */
void Px_Map( PXBUF* b, int x1, int y1, int x2, int y2 )
{
    static const COLOR vst[ 4 ] = { RGB( 116, 172, 92 ), RGB( 136, 188, 98 ), RGB( 160, 204, 108 ), RGB( 188, 218, 126 ) };
    int w = ( x2 - x1 + 1 + U ) / U, h = ( y2 - y1 + 1 + U ) / U;
    for( int y = 0 ; y < h ; y++ )
        for( int x = 0 ; x < w ; x++ )
        {
            // [비트] 가로와 세로의 아래 2비트로 4x4 표(디더링)에서 값을 꺼낸다
            int bay = gs_vbBayer[ ( y & 3 ) * 4 + ( x & 3 ) ];
            int k = ( Noise( x, y, 38, 13 ) * 4 + bay * 14 - 96 ) / 256;
            COLOR c = vst[ k < 0 ? 0 : k > 3 ? 3 : k ];
            int r = y - h * 47 / 100 - Sin64( x * 64 / ( w * 2 / 3 ) + 40 ) * h / 9 / 127 - Sin64( x * 64 / ( w / 4 ) ) * 3 / 127;
            if( r < 0 ) r = -r;
            int e = 8 + Noise( x, 0, 24, 3 ) / 50;
            if( r < e ) c = r >= e - 2 ? RGB( 222, 214, 150 ) : r >= e - 4 ? RGB( 170, 232, 236 ) :
                            ( Noise( x, y * 3, 14, 8 ) + bay * 4 > 170 ) ? RGB( 128, 212, 238 ) : RGB( 102, 192, 230 );
            else if( ( Hash( x / 3, y / 3 ) % 71 ) == 0 && ( x % 3 ) + ( y % 3 ) < 3 ) c = vst[ 0 ];
            int px = x1 + x * U, py = y1 + y * U;
            Px_Fill( b, px, py, px + U - 1 > x2 ? x2 : px + U - 1, py + U - 1 > y2 ? y2 : py + U - 1, c );
        }
    // an inner shadow at the top and on the left
    Px_Blend( b, x1, y1, x2, y1 + 3, RGB( 40, 70, 60 ), 90 );
    Px_Blend( b, x1, y1 + 4, x1 + 3, y2, RGB( 40, 70, 60 ), 90 );
}

/**
 *  두 곳을 잇는 발자국 그리기
 *
 *  입력   : b (PXBUF*) - 그릴 그림 (픽셀 배열, 가로, 세로). 밖으로 나가는 부분은 잘라 낸다
 *           x1 (int) - 왼쪽
 *           y1 (int) - 위쪽
 *           x2 (int) - 오른쪽
 *           y2 (int) - 아래쪽
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → PxInit() → Px_Trail()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → PxInit() → Px_Trail()
 *  호출하는 곳 : PxInit()
 *  호출하는 함수 : Sin64(), Px_Blend(), Px_Fill()
 */
void Px_Trail( PXBUF* b, int x1, int y1, int x2, int y2 )
{
    int dx = x2 - x1, dy = y2 - y1, n = ( ( dx < 0 ? -dx : dx ) + ( dy < 0 ? -dy : dy ) ) / 15;
    for( int k = 1 ; k < n ; k++ )
    {
        int x = x1 + dx * k / n, y = y1 + dy * k / n + Sin64( k * 32 / n ) * 10 / 127;
        Px_Blend( b, x - 3, y, x + 4, y + 5, RGB( 60, 60, 40 ), 120 );
        Px_Fill( b, x - 3, y - 2, x + 4, y + 3, RGB( 150, 116, 76 ) );
        Px_Fill( b, x - 3, y - 2, x + 2, y + 1, RGB( 255, 244, 206 ) );
    }
}

/**
 *  떠 있는 섬 그리기
 *
 *  입력   : b (PXBUF*) - 그릴 그림 (픽셀 배열, 가로, 세로). 밖으로 나가는 부분은 잘라 낸다
 *           cx (int) - 가운데의 가로 위치
 *           y (int) - 세로 위치
 *           s (int) - 점 하나의 크기 (픽셀)
 *           bLight (BOOL) - TRUE면 밝게 (마우스가 올라갔을 때)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → PxTick() → PxDrawButton() → Px_Island()
 *  호출하는 곳 : PxDrawButton()
 *  호출하는 함수 : Hash(), Mix(), Px_Fill()
 */
void Px_Island( PXBUF* b, int cx, int y, int s, BOOL bLight )
{
    static const BYTE vb[ 15 ] = { 6, 10, 12, 13, 14, 14, 14, 13, 12, 10, 9, 7, 5, 3, 1 };
    for( int j = -1 ; j < 16 ; j++ )
    {
        int hw = j < 0 || j > 14 ? 0 : vb[ j ];
        int up = j - 1 < 0 || j - 1 > 14 ? 0 : vb[ j - 1 ], dn = j + 1 > 14 ? 0 : vb[ j + 1 ];
        int o = hw + 1;
        if( up > o ) o = up;
        if( dn > o ) o = dn;
        for( int i = -o ; i < o ; i++ )
        {
            COLOR c;
            int a = i < 0 ? -i - 1 : i;
            if( a >= hw ) c = bLight ? RGB( 255, 246, 176 ) : RGB( 40, 44, 56 );
            else if( j < 6 || ( j < 9 && ( Hash( i + 40, 3 ) % 5 ) >= ( DWORD )( j - 4 ) ) )
            {
                c = RGB( 124, 206, 92 );
                if( j == 0 || ( i < 0 && a >= hw - 2 && j < 4 ) ) c = RGB( 190, 238, 124 );
                else if( j >= 5 || ( i > 0 && a >= hw - 2 ) ) c = RGB( 72, 158, 82 );
                else if( Hash( i + 60, j + 60 ) % 9 == 0 ) c = RGB( 98, 184, 86 );
                if( bLight ) c = Mix( c, RGB( 255, 255, 220 ), 60 );
            }
            else
            {
                c = i > hw / 3 ? RGB( 112, 72, 52 ) : i < -hw / 2 ? RGB( 190, 134, 86 ) : RGB( 154, 102, 66 );
                if( Hash( i / 2 + 30, j / 2 ) % 5 == 0 ) c = RGB( 132, 128, 132 );
            }
            Px_Fill( b, cx + i * s, y + j * s, cx + i * s + s - 1, y + j * s + s - 1, c );
        }
    }
}

/**
 *  버튼 그리기
 *
 *  입력   : b (PXBUF*) - 그릴 그림 (픽셀 배열, 가로, 세로). 밖으로 나가는 부분은 잘라 낸다
 *           x1 (int) - 왼쪽
 *           y1 (int) - 위쪽
 *           x2 (int) - 오른쪽
 *           y2 (int) - 아래쪽
 *           c (COLOR) - 색
 *           bPressed (BOOL) - TRUE면 눌린 모양
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_MessageBoxA() → DrawButton() → Px_Button()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → DrawButton() → Px_Button()
 *  호출하는 곳 : DrawTaskbarPill(), DrawTaskbarContents(), PxStatus(), PxMenuItem(), DrawTitlePillButton(), DrawPixelButton(), DrawButton()
 *  호출하는 함수 : Box(), Mix(), Px_Fill()
 */
void Px_Button( PXBUF* b, int x1, int y1, int x2, int y2, COLOR c, BOOL bPressed )
{
    Box( b, x1, y1, x2, y2, 1, RGB( 24, 28, 56 ) );
    if( bPressed )
    {
        Box( b, x1 + U, y1 + U, x2 - U, y2 - U, 1, Mix( c, RGB( 0, 0, 20 ), 96 ) );
        Px_Fill( b, x1 + 2 * U, y1 + 2 * U + 1, x2 - 2 * U, y2 - U, Mix( c, RGB( 0, 0, 20 ), 40 ) );
        return;
    }
    Box( b, x1 + U, y1 + U, x2 - U, y2 - U, 1, c );
    Px_Fill( b, x1 + 2 * U, y1 + U, x2 - 2 * U, y1 + U + 1, Mix( c, RGB( 255, 255, 255 ), 130 ) );
    Px_Fill( b, x1 + 2 * U, y2 - U - 2, x2 - 2 * U, y2 - U, Mix( c, RGB( 0, 0, 30 ), 90 ) );
}

/**
 *  채워지는 막대 그리기
 *
 *  입력   : b (PXBUF*) - 그릴 그림 (픽셀 배열, 가로, 세로). 밖으로 나가는 부분은 잘라 낸다
 *           x1 (int) - 왼쪽
 *           y1 (int) - 위쪽
 *           x2 (int) - 오른쪽
 *           y2 (int) - 아래쪽
 *           c (COLOR) - 색
 *           iPercent (int) - 채운 비율 (0~100)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → PxTick() → PxBannerTick() → PxBannerDraw() → Px_Bar()
 *  호출하는 곳 : PxStatus(), PxBannerDraw()
 *  호출하는 함수 : Box(), Px_Fill(), Mix()
 */
void Px_Bar( PXBUF* b, int x1, int y1, int x2, int y2, COLOR c, int iPercent )
{
    int full = x2 - x1 - 2 * U;
    int w = full * ( iPercent < 0 ? 0 : iPercent > 100 ? 100 : iPercent ) / 100;
    Box( b, x1, y1, x2, y2, 1, RGB( 24, 28, 56 ) );
    Px_Fill( b, x1 + U, y1 + U, x2 - U, y2 - U, RGB( 62, 66, 98 ) );
    if( w <= 0 ) return;
    Px_Fill( b, x1 + U, y1 + U, x1 + U + w, y2 - U, c );
    Px_Fill( b, x1 + U, y1 + U, x1 + U + w, y1 + U + 2, Mix( c, RGB( 255, 255, 255 ), 120 ) );
    Px_Fill( b, x1 + U, y2 - U - 2, x1 + U + w, y2 - U, Mix( c, RGB( 20, 0, 30 ), 80 ) );
}
