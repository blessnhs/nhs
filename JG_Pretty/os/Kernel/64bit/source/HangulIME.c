#include "HangulIME.h"
#include "HangulIME_Table.h"
#include "Utility.h"

static volatile BOOL gs_bKoreanMode = FALSE;

// 19 Choseong -> KS X 1001 standalone Jamo (0xA4A1..0xA4BE)
static const WORD gs_vwChoJamo[ 19 ] = {
    0xA4A1, // ㄱ
    0xA4A2, // ㄲ
    0xA4A4, // ㄴ
    0xA4A7, // ㄷ
    0xA4A8, // ㄸ
    0xA4A9, // ㄹ
    0xA4B1, // ㅁ
    0xA4B2, // ㅂ
    0xA4B3, // ㅃ
    0xA4B5, // ㅅ
    0xA4B6, // ㅆ
    0xA4B7, // ㅇ
    0xA4B8, // ㅈ
    0xA4B9, // ㅉ
    0xA4BA, // ㅊ
    0xA4BB, // ㅋ
    0xA4BC, // ㅌ
    0xA4BD, // ㅍ
    0xA4BE  // ㅎ
};

// 21 Jungseong -> KS X 1001 standalone Jamo (0xA4BF..0xA4D3)
static const WORD gs_vwJungJamo[ 21 ] = {
    0xA4BF, 0xA4C0, 0xA4C1, 0xA4C2, 0xA4C3, 0xA4C4, 0xA4C5,
    0xA4C6, 0xA4C7, 0xA4C8, 0xA4C9, 0xA4CA, 0xA4CB, 0xA4CC,
    0xA4CD, 0xA4CE, 0xA4CF, 0xA4D0, 0xA4D1, 0xA4D2, 0xA4D3
};

// Choseong index (0..18) -> Jongseong index (1..27), or 0 if cannot be jongseong (ㄸ,ㅃ,ㅉ)
static const BYTE gs_vbChoToJong[ 19 ] = {
    1,  // ㄱ -> 1
    2,  // ㄲ -> 2
    4,  // ㄴ -> 4
    7,  // ㄷ -> 7
    0,  // ㄸ -> invalid
    8,  // ㄹ -> 8
    16, // ㅁ -> 16
    17, // ㅂ -> 17
    0,  // ㅃ -> invalid
    19, // ㅅ -> 19
    20, // ㅆ -> 20
    21, // ㅇ -> 21
    22, // ㅈ -> 22
    0,  // ㅉ -> invalid
    23, // ㅊ -> 23
    24, // ㅋ -> 24
    25, // ㅌ -> 25
    26, // ㅍ -> 26
    27  // ㅎ -> 27
};

// Single Jongseong index (1..27) -> Choseong index (0..18), or -1 if compound
static const signed char gs_vcJongToCho[ 28 ] = {
    -1, // 0 none
     0, // 1 ㄱ
     1, // 2 ㄲ
    -1, // 3 ㄳ
     2, // 4 ㄴ
    -1, // 5 ㄵ
    -1, // 6 ㄶ
     3, // 7 ㄷ
     5, // 8 ㄹ
    -1, // 9 ㄺ
    -1, // 10 ㄻ
    -1, // 11 ㄼ
    -1, // 12 ㄽ
    -1, // 13 ㄾ
    -1, // 14 ㄿ
    -1, // 15 ㅀ
     6, // 16 ㅁ
     7, // 17 ㅂ
    -1, // 18 ㅄ
     9, // 19 ㅅ
    10, // 20 ㅆ
    11, // 21 ㅇ
    12, // 22 ㅈ
    14, // 23 ㅊ
    15, // 24 ㅋ
    16, // 25 ㅌ
    17, // 26 ㅍ
    18  // 27 ㅎ
};

BOOL HangulIME_IsKorean( void )
{
    return gs_bKoreanMode;
}

void HangulIME_SetKorean( BOOL bKorean )
{
    gs_bKoreanMode = bKorean ? TRUE : FALSE;
}

BOOL HangulIME_Toggle( void )
{
    gs_bKoreanMode = gs_bKoreanMode ? FALSE : TRUE;
    return gs_bKoreanMode;
}

WORD HangulIME_UnicodeToKSX1001( WORD wUnicode )
{
    int lo = 0;
    int hi = 2349;
    while( lo <= hi )
    {
        int mid = ( lo + hi ) >> 1;
        WORD v = gs_vwKSX1001Unicode[ mid ];
        if( v == wUnicode )
        {
            int grp = mid / 94;
            int off = mid % 94;
            return ( WORD )( ( ( 0xB0 + grp ) << 8 ) | ( 0xA1 + off ) );
        }
        if( v < wUnicode ) lo = mid + 1;
        else hi = mid - 1;
    }
    return 0;
}

WORD HangulIME_ComposeKSX1001( int iCho, int iJung, int iJong )
{
    if( iCho >= 0 && iCho < 19 && iJung >= 0 && iJung < 21 )
    {
        if( iJong < 0 || iJong > 27 ) iJong = 0;
        WORD uni = ( WORD )( 0xAC00 + ( iCho * 21 + iJung ) * 28 + iJong );
        WORD ks = HangulIME_UnicodeToKSX1001( uni );
        if( ks != 0 )
            return ks;
        // Fallback: if syllable with jongseong is outside KS X 1001, try without jongseong
        if( iJong != 0 )
        {
            uni = ( WORD )( 0xAC00 + ( iCho * 21 + iJung ) * 28 );
            ks = HangulIME_UnicodeToKSX1001( uni );
            if( ks != 0 )
                return ks;
        }
        return gs_vwChoJamo[ iCho ];
    }
    if( iCho >= 0 && iCho < 19 )
        return gs_vwChoJamo[ iCho ];
    if( iJung >= 0 && iJung < 21 )
        return gs_vwJungJamo[ iJung ];
    return 0;
}

// Map ASCII key to 2-beolsik Jamo: returns TRUE if consonant (*pVal = cho 0..18) or vowel (*pIsVowel=TRUE, *pVal = jung 0..20)
static BOOL Map2Beolsik( BYTE ch, BOOL* pbIsVowel, int* piVal )
{
    *pbIsVowel = FALSE;
    switch( ch )
    {
        // Consonants
        case 'r': *piVal = 0;  return TRUE; // ㄱ
        case 'R': *piVal = 1;  return TRUE; // ㄲ
        case 's': case 'S': *piVal = 2;  return TRUE; // ㄴ
        case 'e': *piVal = 3;  return TRUE; // ㄷ
        case 'E': *piVal = 4;  return TRUE; // ㄸ
        case 'f': case 'F': *piVal = 5;  return TRUE; // ㄹ
        case 'a': case 'A': *piVal = 6;  return TRUE; // ㅁ
        case 'q': *piVal = 7;  return TRUE; // ㅂ
        case 'Q': *piVal = 8;  return TRUE; // ㅃ
        case 't': *piVal = 9;  return TRUE; // ㅅ
        case 'T': *piVal = 10; return TRUE; // ㅆ
        case 'd': case 'D': *piVal = 11; return TRUE; // ㅇ
        case 'w': *piVal = 12; return TRUE; // ㅈ
        case 'W': *piVal = 13; return TRUE; // ㅉ
        case 'c': case 'C': *piVal = 14; return TRUE; // ㅊ
        case 'z': case 'Z': *piVal = 15; return TRUE; // ㅋ
        case 'x': case 'X': *piVal = 16; return TRUE; // ㅌ
        case 'v': case 'V': *piVal = 17; return TRUE; // ㅍ
        case 'g': case 'G': *piVal = 18; return TRUE; // ㅎ

        // Vowels
        case 'k': case 'K': *pbIsVowel = TRUE; *piVal = 0;  return TRUE; // ㅏ
        case 'o':           *pbIsVowel = TRUE; *piVal = 1;  return TRUE; // ㅐ
        case 'i': case 'I': *pbIsVowel = TRUE; *piVal = 2;  return TRUE; // ㅑ
        case 'O':           *pbIsVowel = TRUE; *piVal = 3;  return TRUE; // ㅒ
        case 'j': case 'J': *pbIsVowel = TRUE; *piVal = 4;  return TRUE; // ㅓ
        case 'p':           *pbIsVowel = TRUE; *piVal = 5;  return TRUE; // ㅔ
        case 'u': case 'U': *pbIsVowel = TRUE; *piVal = 6;  return TRUE; // ㅕ
        case 'P':           *pbIsVowel = TRUE; *piVal = 7;  return TRUE; // ㅖ
        case 'h': case 'H': *pbIsVowel = TRUE; *piVal = 8;  return TRUE; // ㅗ
        case 'y': case 'Y': *pbIsVowel = TRUE; *piVal = 12; return TRUE; // ㅛ
        case 'n': case 'N': *pbIsVowel = TRUE; *piVal = 13; return TRUE; // ㅜ
        case 'b': case 'B': *pbIsVowel = TRUE; *piVal = 17; return TRUE; // ㅠ
        case 'm': case 'M': *pbIsVowel = TRUE; *piVal = 18; return TRUE; // ㅡ
        case 'l': case 'L': *pbIsVowel = TRUE; *piVal = 20; return TRUE; // ㅣ
        default:
            return FALSE;
    }
}

static int CombineJung( int j1, int j2 )
{
    if( j1 == 8 ) // ㅗ
    {
        if( j2 == 0 ) return 9;  // ㅘ
        if( j2 == 1 ) return 10; // ㅙ
        if( j2 == 20 ) return 11; // ㅚ
    }
    else if( j1 == 13 ) // ㅜ
    {
        if( j2 == 4 ) return 14; // ㅝ
        if( j2 == 5 ) return 15; // ㅞ
        if( j2 == 20 ) return 16; // ㅟ
    }
    else if( j1 == 18 && j2 == 20 )
    {
        return 19; // ㅢ
    }
    return -1;
}

static BOOL SplitJung( int j, int* pFirst )
{
    switch( j )
    {
        case 9: case 10: case 11: *pFirst = 8;  return TRUE;
        case 14: case 15: case 16: *pFirst = 13; return TRUE;
        case 19: *pFirst = 18; return TRUE;
        default: return FALSE;
    }
}

static int CombineJong( int f1, int f2 )
{
    if( f1 == 1 && f2 == 19 ) return 3;  // ㄳ
    if( f1 == 4 && f2 == 22 ) return 5;  // ㄵ
    if( f1 == 4 && f2 == 27 ) return 6;  // ㄶ
    if( f1 == 8 )
    {
        if( f2 == 1 )  return 9;  // ㄺ
        if( f2 == 16 ) return 10; // ㄻ
        if( f2 == 17 ) return 11; // ㄼ
        if( f2 == 19 ) return 12; // ㄽ
        if( f2 == 25 ) return 13; // ㄾ
        if( f2 == 26 ) return 14; // ㄿ
        if( f2 == 27 ) return 15; // ㅀ
    }
    if( f1 == 17 && f2 == 19 ) return 18; // ㅄ
    return 0;
}

// Split compound jongseong into (first jongseong, second choseong)
static BOOL SplitJong( int f, int* pFirstJong, int* pSecondCho )
{
    switch( f )
    {
        case 3:  *pFirstJong = 1;  *pSecondCho = 9;  return TRUE; // ㄱ+ㅅ
        case 5:  *pFirstJong = 4;  *pSecondCho = 12; return TRUE; // ㄴ+ㅈ
        case 6:  *pFirstJong = 4;  *pSecondCho = 18; return TRUE; // ㄴ+ㅎ
        case 9:  *pFirstJong = 8;  *pSecondCho = 0;  return TRUE; // ㄹ+ㄱ
        case 10: *pFirstJong = 8;  *pSecondCho = 6;  return TRUE; // ㄹ+ㅁ
        case 11: *pFirstJong = 8;  *pSecondCho = 7;  return TRUE; // ㄹ+ㅂ
        case 12: *pFirstJong = 8;  *pSecondCho = 9;  return TRUE; // ㄹ+ㅅ
        case 13: *pFirstJong = 8;  *pSecondCho = 16; return TRUE; // ㄹ+ㅌ
        case 14: *pFirstJong = 8;  *pSecondCho = 17; return TRUE; // ㄹ+ㅍ
        case 15: *pFirstJong = 8;  *pSecondCho = 18; return TRUE; // ㄹ+ㅎ
        case 18: *pFirstJong = 17; *pSecondCho = 9;  return TRUE; // ㅂ+ㅅ
        default: return FALSE;
    }
}

void HangulIME_Init( HANGUL_IME_STATE* pstState )
{
    if( pstState == NULL ) return;
    pstState->iCho = -1;
    pstState->iJung = -1;
    pstState->iJong = 0;
    pstState->bHasComp = FALSE;
    pstState->iCompPos = 0;
    pstState->iCompBytes = 0;
}

void HangulIME_Commit( HANGUL_IME_STATE* pstState )
{
    if( pstState == NULL ) return;
    pstState->iCho = -1;
    pstState->iJung = -1;
    pstState->iJong = 0;
    pstState->bHasComp = FALSE;
    pstState->iCompBytes = 0;
}

static void WriteKSCharAt( char* pcBuf, int iMaxBufLen, int* piLen, int iPos, WORD wKS )
{
    if( iPos < 0 || iPos + 2 >= iMaxBufLen ) return;
    pcBuf[ iPos ]     = ( char )( ( wKS >> 8 ) & 0xFF );
    pcBuf[ iPos + 1 ] = ( char )( wKS & 0xFF );
    if( *piLen < iPos + 2 )
        *piLen = iPos + 2;
    pcBuf[ *piLen ] = '\0';
}

static void UpdateComposingInBuffer( HANGUL_IME_STATE* st, char* pcBuf, int iMaxBufLen, int* piLen )
{
    WORD wKS = HangulIME_ComposeKSX1001( st->iCho, st->iJung, st->iJong );
    if( wKS == 0 )
    {
        if( st->bHasComp && st->iCompBytes > 0 && st->iCompPos + st->iCompBytes <= *piLen )
        {
            *piLen = st->iCompPos;
            pcBuf[ *piLen ] = '\0';
        }
        st->bHasComp = FALSE;
        st->iCompBytes = 0;
        return;
    }
    if( !st->bHasComp )
    {
        if( *piLen + 2 >= iMaxBufLen ) return;
        st->iCompPos = *piLen;
        st->bHasComp = TRUE;
        st->iCompBytes = 2;
    }
    WriteKSCharAt( pcBuf, iMaxBufLen, piLen, st->iCompPos, wKS );
}

BOOL HangulIME_EditBuffer( HANGUL_IME_STATE* st, char* pcBuf, int iMaxBufLen,
                           int* piLen, BYTE bAscii )
{
    if( st == NULL || pcBuf == NULL || piLen == NULL || iMaxBufLen < 4 )
        return FALSE;

    // Validate composing offset in case caller cleared/changed buffer externally
    if( st->bHasComp && ( st->iCompPos + st->iCompBytes != *piLen ) )
        HangulIME_Commit( st );

    // Backspace handling
    if( bAscii == 0x08 )
    {
        if( st->bHasComp )
        {
            if( st->iJong != 0 )
            {
                int firstJ = 0, secC = 0;
                if( SplitJong( st->iJong, &firstJ, &secC ) )
                    st->iJong = firstJ;
                else
                    st->iJong = 0;
                UpdateComposingInBuffer( st, pcBuf, iMaxBufLen, piLen );
                return TRUE;
            }
            if( st->iJung >= 0 )
            {
                int firstV = 0;
                if( SplitJung( st->iJung, &firstV ) )
                    st->iJung = firstV;
                else
                    st->iJung = -1;
                UpdateComposingInBuffer( st, pcBuf, iMaxBufLen, piLen );
                return TRUE;
            }
            // Only choseong remained -> erase composing char completely
            st->iCho = -1;
            UpdateComposingInBuffer( st, pcBuf, iMaxBufLen, piLen );
            return TRUE;
        }
        if( *piLen > 0 )
        {
            // Delete 2-byte Hangul char or 1-byte ASCII char
            if( *piLen >= 2 && ( ( BYTE ) pcBuf[ *piLen - 1 ] & 0x80 ) &&
                ( ( BYTE ) pcBuf[ *piLen - 2 ] & 0x80 ) )
            {
                *piLen -= 2;
            }
            else
            {
                ( *piLen )--;
            }
            pcBuf[ *piLen ] = '\0';
            return TRUE;
        }
        return FALSE;
    }

    // English mode or non-jamo printable ASCII
    BOOL bIsVowel = FALSE;
    int iVal = -1;
    if( !gs_bKoreanMode || !Map2Beolsik( bAscii, &bIsVowel, &iVal ) )
    {
        HangulIME_Commit( st );
        if( bAscii >= 0x20 && bAscii <= 0x7E )
        {
            if( *piLen + 1 < iMaxBufLen )
            {
                pcBuf[ ( *piLen )++ ] = ( char ) bAscii;
                pcBuf[ *piLen ] = '\0';
                return TRUE;
            }
        }
        return FALSE;
    }

    // Korean 2-beolsik state machine
    if( !bIsVowel )
    {
        // Consonant input (iVal = choseong 0..18)
        if( !st->bHasComp )
        {
            st->iCho = iVal;
            st->iJung = -1;
            st->iJong = 0;
            UpdateComposingInBuffer( st, pcBuf, iMaxBufLen, piLen );
            return TRUE;
        }
        if( st->iCho >= 0 && st->iJung < 0 )
        {
            // Previous was bare consonant -> commit it and start new consonant
            HangulIME_Commit( st );
            st->iCho = iVal;
            st->iJung = -1;
            st->iJong = 0;
            UpdateComposingInBuffer( st, pcBuf, iMaxBufLen, piLen );
            return TRUE;
        }
        if( st->iCho < 0 && st->iJung >= 0 )
        {
            // Previous was bare vowel -> commit it and start new consonant
            HangulIME_Commit( st );
            st->iCho = iVal;
            st->iJung = -1;
            st->iJong = 0;
            UpdateComposingInBuffer( st, pcBuf, iMaxBufLen, piLen );
            return TRUE;
        }
        // Have Cho + Jung
        int jCand = gs_vbChoToJong[ iVal ];
        if( st->iJong == 0 )
        {
            if( jCand != 0 )
            {
                // Verify syllable with this jongseong exists in KS X 1001; if not, commit and start new
                WORD uni = ( WORD )( 0xAC00 + ( st->iCho * 21 + st->iJung ) * 28 + jCand );
                if( HangulIME_UnicodeToKSX1001( uni ) != 0 )
                {
                    st->iJong = jCand;
                    UpdateComposingInBuffer( st, pcBuf, iMaxBufLen, piLen );
                    return TRUE;
                }
            }
            HangulIME_Commit( st );
            st->iCho = iVal;
            st->iJung = -1;
            st->iJong = 0;
            UpdateComposingInBuffer( st, pcBuf, iMaxBufLen, piLen );
            return TRUE;
        }
        else
        {
            // Already has jongseong -> try compound jongseong
            int comb = ( jCand != 0 ) ? CombineJong( st->iJong, jCand ) : 0;
            if( comb != 0 )
            {
                WORD uni = ( WORD )( 0xAC00 + ( st->iCho * 21 + st->iJung ) * 28 + comb );
                if( HangulIME_UnicodeToKSX1001( uni ) != 0 )
                {
                    st->iJong = comb;
                    UpdateComposingInBuffer( st, pcBuf, iMaxBufLen, piLen );
                    return TRUE;
                }
            }
            // Cannot combine -> commit current syllable, start new with this consonant
            HangulIME_Commit( st );
            st->iCho = iVal;
            st->iJung = -1;
            st->iJong = 0;
            UpdateComposingInBuffer( st, pcBuf, iMaxBufLen, piLen );
            return TRUE;
        }
    }
    else
    {
        // Vowel input (iVal = jungseong 0..20)
        if( !st->bHasComp )
        {
            st->iCho = -1;
            st->iJung = iVal;
            st->iJong = 0;
            UpdateComposingInBuffer( st, pcBuf, iMaxBufLen, piLen );
            return TRUE;
        }
        if( st->iCho >= 0 && st->iJung < 0 )
        {
            // Cho + new Jung
            st->iJung = iVal;
            UpdateComposingInBuffer( st, pcBuf, iMaxBufLen, piLen );
            return TRUE;
        }
        if( st->iJong == 0 )
        {
            // Try compound vowel
            int combV = CombineJung( st->iJung, iVal );
            if( combV >= 0 )
            {
                if( st->iCho < 0 )
                {
                    st->iJung = combV;
                    UpdateComposingInBuffer( st, pcBuf, iMaxBufLen, piLen );
                    return TRUE;
                }
                WORD uni = ( WORD )( 0xAC00 + ( st->iCho * 21 + combV ) * 28 );
                if( HangulIME_UnicodeToKSX1001( uni ) != 0 )
                {
                    st->iJung = combV;
                    UpdateComposingInBuffer( st, pcBuf, iMaxBufLen, piLen );
                    return TRUE;
                }
            }
            // Commit current and start bare vowel
            HangulIME_Commit( st );
            st->iCho = -1;
            st->iJung = iVal;
            st->iJong = 0;
            UpdateComposingInBuffer( st, pcBuf, iMaxBufLen, piLen );
            return TRUE;
        }
        else
        {
            // Dokkaebibul! Split jongseong -> move last consonant to next syllable's choseong!
            int firstJ = 0, nextCho = -1;
            if( SplitJong( st->iJong, &firstJ, &nextCho ) )
            {
                st->iJong = firstJ;
                UpdateComposingInBuffer( st, pcBuf, iMaxBufLen, piLen );
                HangulIME_Commit( st );
                st->iCho = nextCho;
                st->iJung = iVal;
                st->iJong = 0;
                UpdateComposingInBuffer( st, pcBuf, iMaxBufLen, piLen );
                return TRUE;
            }
            else if( gs_vcJongToCho[ st->iJong ] >= 0 )
            {
                nextCho = gs_vcJongToCho[ st->iJong ];
                st->iJong = 0;
                UpdateComposingInBuffer( st, pcBuf, iMaxBufLen, piLen );
                HangulIME_Commit( st );
                st->iCho = nextCho;
                st->iJung = iVal;
                st->iJong = 0;
                UpdateComposingInBuffer( st, pcBuf, iMaxBufLen, piLen );
                return TRUE;
            }
            // Fallback
            HangulIME_Commit( st );
            st->iCho = -1;
            st->iJung = iVal;
            st->iJong = 0;
            UpdateComposingInBuffer( st, pcBuf, iMaxBufLen, piLen );
            return TRUE;
        }
    }
}
