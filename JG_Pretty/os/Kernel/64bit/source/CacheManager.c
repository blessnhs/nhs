/**
 *  file    CacheManager.c
 *  date    2009/05/17
 *  author  kkamagui 
 *          Copyright(c)2008 All rights reserved by kkamagui
 *  brief   파일 시스템 캐시에 관련된 소스 파일
 */
/**
 *  파일 : CacheManager.c
 *
 *  전체 기능 : 예전 MINT 파일 시스템의 캐시 버퍼 관리
 *    링크 테이블(512바이트)과 데이터(클러스터 단위)를 따로 관리하고, 자리가 없으면 가장 오래 쓰지 않은 버퍼를 내보낸다
 *    지금 쓰는 파일 시스템(FS 폴더)은 이 캐시를 쓰지 않는다
 */

#include "CacheManager.h"
#include "DynamicMemory.h"
#include "FAT32/fat_defs.h"
// 파일 시스템 캐시 자료구조
static CACHEMANAGER gs_stCacheManager;

/**
 *  파일 시스템 캐시를 초기화
 *
 *  입력   : 없음
 *  반환   : BOOL - 성공하면 TRUE, 메모리가 모자라면 FALSE
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : memset(), AllocateMemory(), FreeMemory()
 */
BOOL InitializeCacheManager( void )
{
    int i;
    
    // 자료구조 초기화
    memset( &gs_stCacheManager, 0, sizeof( gs_stCacheManager ) );
    
    // 접근 시간 초기화
    gs_stCacheManager.vdwAccessTime[ CACHE_CLUSTERLINKTABLEAREA ] = 0;
    gs_stCacheManager.vdwAccessTime[ CACHE_DATAAREA ] = 0;

    // 캐시 버퍼의 최댓값 설정
    gs_stCacheManager.vdwMaxCount[ CACHE_CLUSTERLINKTABLEAREA ] = 
        CACHE_MAXCLUSTERLINKTABLEAREACOUNT;
    gs_stCacheManager.vdwMaxCount[ CACHE_DATAAREA ] = CACHE_MAXDATAAREACOUNT;
    
    // 클러스터 링크 테이블 영역용 메모리 할당, 클러스터 링크 테이블은 512바이트로 관리함
    gs_stCacheManager.vpbBuffer[ CACHE_CLUSTERLINKTABLEAREA ] = 
        ( BYTE* ) AllocateMemory( CACHE_MAXCLUSTERLINKTABLEAREACOUNT * 512 );
    if( gs_stCacheManager.vpbBuffer[ CACHE_CLUSTERLINKTABLEAREA ] == NULL )
    {
        return FALSE;
    }
    
    // 할당 받은 메모리 영역을 나누어서 캐시 버퍼에 등록
    for( i = 0 ; i < CACHE_MAXCLUSTERLINKTABLEAREACOUNT ; i++ )
    {
        // 캐시 버퍼에 메모리 공간 할당
        gs_stCacheManager.vvstCacheBuffer[ CACHE_CLUSTERLINKTABLEAREA ][ i ].
            pbBuffer = gs_stCacheManager.vpbBuffer[ CACHE_CLUSTERLINKTABLEAREA ] 
            + ( i * 512 );
        
        // 태그를 유효하지 않은 것으로 설정하여 빈 것으로 만듦
        gs_stCacheManager.vvstCacheBuffer[ CACHE_CLUSTERLINKTABLEAREA ][ i ].
            dwTag = CACHE_INVALIDTAG;
        
    }
    
    // 데이터 영역용 메모리 할당, 데이터 영역은 클러스터 단위(4 Kbyte)로 관리함
    gs_stCacheManager.vpbBuffer[ CACHE_DATAAREA ] = 
        ( BYTE* ) AllocateMemory( CACHE_MAXDATAAREACOUNT * FILESYSTEM_CLUSTERSIZE );
    if( gs_stCacheManager.vpbBuffer[ CACHE_DATAAREA ] == NULL )
    {
        // 실패하면 이전에 할당 받은 메모리를 해제해야 함
        FreeMemory( gs_stCacheManager.vpbBuffer[ CACHE_CLUSTERLINKTABLEAREA ] );
        return FALSE;
    }
    
    // 할당 받은 메모리 영역을 나누어서 캐시 버퍼에 등록
    for( i = 0 ; i < CACHE_MAXDATAAREACOUNT ; i++ )
    {
        // 캐시 버퍼에 메모리 공간 할당
        gs_stCacheManager.vvstCacheBuffer[ CACHE_DATAAREA ][ i ].pbBuffer = 
            gs_stCacheManager.vpbBuffer[ CACHE_DATAAREA ] + 
            ( i * FILESYSTEM_CLUSTERSIZE );
        
        // 태그를 유효하지 않은 것으로 설정하여 빈 것으로 만듦
        gs_stCacheManager.vvstCacheBuffer[ CACHE_DATAAREA ][ i ].dwTag = 
            CACHE_INVALIDTAG;
    }
    
    return TRUE;
}

/**
 *  캐시 버퍼에서 빈 것을 찾아서 반환
 *
 *  입력   : iCacheTableIndex (int) - 캐시의 종류 (CACHE_CLUSTERLINKTABLEAREA 또는 CACHE_DATAAREA)
 *  반환   : CACHEBUFFER* - 빈 캐시 버퍼, 없으면 NULL
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : CutDownAccessTime()
 */
CACHEBUFFER* AllocateCacheBuffer( int iCacheTableIndex )
{
    CACHEBUFFER* pstCacheBuffer;
    int i;
    
    // 캐시 테이블의 최대 개수를 넘어서면 실패
    if( iCacheTableIndex > CACHE_MAXCACHETABLEINDEX )
    {
        return FALSE;
    }
    
    // 접근 시간 필드가 최대 값까지 가면 전체적으로 접근 시간을 낮춰줌
    CutDownAccessTime( iCacheTableIndex );

    // 최대 개수만큼 검색하여 빈 것을 반환
    pstCacheBuffer = gs_stCacheManager.vvstCacheBuffer[ iCacheTableIndex ];
    for( i = 0 ; i < gs_stCacheManager.vdwMaxCount[ iCacheTableIndex ] ; i++ )
    {
        if( pstCacheBuffer[ i ].dwTag == CACHE_INVALIDTAG )
        {
            // 임시로 캐시 태그를 설정하여 할당된 것으로 만듦
            pstCacheBuffer[ i ].dwTag = CACHE_INVALIDTAG - 1;

            // 접근 시간을 갱신
            pstCacheBuffer[ i ].dwAccessTime = 
                gs_stCacheManager.vdwAccessTime[ iCacheTableIndex ]++;
            
            // [비트] pstCacheBuffer에 해당하는 비트를 확인한다
            return &( pstCacheBuffer[ i ] );
        }
    }
    
    return NULL;
}

/**
 *  캐시 버퍼에서 태그가 일치하는 것을 찾아서 반환
 *
 *  입력   : iCacheTableIndex (int) - 캐시의 종류 (CACHE_CLUSTERLINKTABLEAREA 또는 CACHE_DATAAREA)
 *           dwTag (DWORD) - 찾을 클러스터 번호
 *  반환   : CACHEBUFFER* - 캐시 버퍼, 없으면 NULL
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : CutDownAccessTime()
 */
CACHEBUFFER* FindCacheBuffer( int iCacheTableIndex, DWORD dwTag )
{
    CACHEBUFFER* pstCacheBuffer;
    int i;
    
    // 캐시 테이블의 최대 개수를 넘어서면 실패
    if( iCacheTableIndex > CACHE_MAXCACHETABLEINDEX )
    {
        return FALSE;
    }
    
    // 접근 시간 필드가 최대 값까지 증가하면 전체적으로 접근 시간을 낮춤
    CutDownAccessTime( iCacheTableIndex );
    
    // 최대 개수만큼 검색하여 빈 것을 반환
    pstCacheBuffer = gs_stCacheManager.vvstCacheBuffer[ iCacheTableIndex ];
    for( i = 0 ; i < gs_stCacheManager.vdwMaxCount[ iCacheTableIndex ] ; i++ )
    {
        if( pstCacheBuffer[ i ].dwTag == dwTag )
        {
            // 접근 시간을 갱신
            pstCacheBuffer[ i ].dwAccessTime = 
                gs_stCacheManager.vdwAccessTime[ iCacheTableIndex ]++;
            
            // [비트] pstCacheBuffer에 해당하는 비트를 확인한다
            return &( pstCacheBuffer[ i ] );
        }
    }
    
    return NULL;
}

/**
 *  접근한 시간을 전체적으로 낮춤
 *
 *  기능   : 접근 시간이 32비트 최댓값에 가까워지면 버퍼를 접근 순서로 정렬해 0부터 다시 매긴다
 *  입력   : iCacheTableIndex (int) - 캐시의 종류 (CACHE_CLUSTERLINKTABLEAREA 또는 CACHE_DATAAREA)
 *  반환   : 없음
 *  콜스택 : 상위 호출이 없는 함수에서만 쓰인다 (지금은 실행되지 않는다)
 *  호출하는 곳 : AllocateCacheBuffer(), FindCacheBuffer()
 *  호출하는 함수 : memcpy()
 */
static void CutDownAccessTime( int iCacheTableIndex )
{
    CACHEBUFFER stTemp;
    CACHEBUFFER* pstCacheBuffer;
    BOOL bSorted;
    int i, j;

    // 캐시 테이블의 최대 개수를 넘어서면 실패
    if( iCacheTableIndex > CACHE_MAXCACHETABLEINDEX )
    {
        return ;
    }

    // 접근 시간이 아직 최대치를 넘지 않았다면 접근 시간을 줄일 필요 없음
    if( gs_stCacheManager.vdwAccessTime[ iCacheTableIndex ] < 0xfffffffe )
    {
        return ;
    }

    // 캐시 버퍼를 접근 시간으로 오름차순으로 정렬함
    // 버블 정렬(Bouble Sort) 사용
    pstCacheBuffer = gs_stCacheManager.vvstCacheBuffer[ iCacheTableIndex ];
    for( j = 0 ; j < gs_stCacheManager.vdwMaxCount[ iCacheTableIndex ] - 1 ; j++ )
    {
        // 기본은 정렬된 것으로 저장
        bSorted = TRUE;
        for( i = 0 ; i < gs_stCacheManager.vdwMaxCount[ iCacheTableIndex ] - 1 - j ;
             i++ )
        {
            // 인접한 두 데이터를 비교하여 접근 시간이 큰 것을 우측(i+1)에 위치시킴
            if( pstCacheBuffer[ i ].dwAccessTime > 
                pstCacheBuffer[ i + 1 ].dwAccessTime )
            {
                // 두 데이터를 교환하므로 정렬되지 않은 것으로 표시
                bSorted = FALSE;

                // i번째 캐시와 i+1번째 캐시를 교환
                memcpy( &stTemp, &( pstCacheBuffer[ i ] ), 
                        sizeof( CACHEBUFFER ) );
                memcpy( &( pstCacheBuffer[ i ] ), &( pstCacheBuffer[ i + 1 ] ), 
                        sizeof( CACHEBUFFER ) );
                memcpy( &( pstCacheBuffer[ i + 1 ] ), &stTemp, 
                        sizeof( CACHEBUFFER ) );
            }
        }

        // 다 정렬되었으면 루프를 빠져 나감
        if( bSorted == TRUE )
        {
            break;
        }
    }

    // 오름차순으로 정렬했으므로, 인덱스가 증가할수록 접근 시간 큰(최신) 캐시 버퍼임
    // 접근 시간을 0부터 순차적으로 설정하여 데이터 갱신
    for( i = 0 ; i < gs_stCacheManager.vdwMaxCount[ iCacheTableIndex ] ; i++ )
    {
        pstCacheBuffer[ i ].dwAccessTime = i;
    }

    // 접근 시간을 파일 시스템 캐시 자료구조에 저장하여 다음부터는 변경된 값으로 
    // 접근 시간을 설정하도록 함
    gs_stCacheManager.vdwAccessTime[ iCacheTableIndex ] = i;
}

/**
 *  캐시 버퍼에서 내보낼 것을 찾음
 *
 *  입력   : iCacheTableIndex (int) - 캐시의 종류 (CACHE_CLUSTERLINKTABLEAREA 또는 CACHE_DATAAREA)
 *  반환   : CACHEBUFFER* - 비어 있거나 가장 오래 쓰지 않은 버퍼
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : printf()
 */
CACHEBUFFER* GetVictimInCacheBuffer( int iCacheTableIndex )
{
    DWORD dwOldTime;
    CACHEBUFFER* pstCacheBuffer;
    int iOldIndex;
    int i;

    // 캐시 테이블의 최대 개수를 넘어서면 실패
    if( iCacheTableIndex > CACHE_MAXCACHETABLEINDEX )
    {
        return FALSE;
    }
    
    // 접근 시간을 최대로 해서 접근 시간이 가장 오래된(값이 작은) 캐시 버퍼를 검색
    iOldIndex = -1;
    dwOldTime = 0xFFFFFFFF;

    // 캐시 버퍼에서 사용 중이지 않거나 접근한지 가장 오래된 것을 찾아서 반환
    pstCacheBuffer = gs_stCacheManager.vvstCacheBuffer[ iCacheTableIndex ];
    for( i = 0 ; i < gs_stCacheManager.vdwMaxCount[ iCacheTableIndex ] ; i++ )
    {
        // 빈 캐시 버퍼가 있으면 빈 것을 반환
        if( pstCacheBuffer[ i ].dwTag == CACHE_INVALIDTAG )
        {
            iOldIndex = i;
            break;
        }

        // 접근 시간이 현재 값보다 오래되었으면 저장해둠
        if( pstCacheBuffer[ i ].dwAccessTime < dwOldTime )
        {
            dwOldTime = pstCacheBuffer[ i ].dwAccessTime;
            iOldIndex = i;
        }
    }

    // 캐시 버퍼를 찾지 못하면 문제가 발생한 것임
    if( iOldIndex == -1 )
    {
        printf( "Cache Buffer Find Error\n" );
        
        return NULL;
    }

    // 선택된 캐시 버퍼의 접근 시간을 갱신
    pstCacheBuffer[ iOldIndex ].dwAccessTime = 
        gs_stCacheManager.vdwAccessTime[ iCacheTableIndex ]++;
    
    // [비트] pstCacheBuffer에 해당하는 비트를 확인한다
    return &( pstCacheBuffer[ iOldIndex ] );
}

/**
 *  캐시 버퍼의 내용을 모두 비움
 *
 *  입력   : iCacheTableIndex (int) - 캐시의 종류 (CACHE_CLUSTERLINKTABLEAREA 또는 CACHE_DATAAREA)
 *  반환   : 없음
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
void DiscardAllCacheBuffer( int iCacheTableIndex )
{
    CACHEBUFFER* pstCacheBuffer;
    int i;
    
    // 캐시 버퍼를 모두 빈 것으로 설정
    pstCacheBuffer = gs_stCacheManager.vvstCacheBuffer[ iCacheTableIndex ];
    for( i = 0 ; i < gs_stCacheManager.vdwMaxCount[ iCacheTableIndex ] ; i++ )
    {
        pstCacheBuffer[ i ].dwTag = CACHE_INVALIDTAG;
    }
    
    // 접근 시간을 초기화
    gs_stCacheManager.vdwAccessTime[ iCacheTableIndex ] = 0;
}

/**
 *  캐시 버퍼의 포인터와 최대 개수를 반환
 *
 *  입력   : iCacheTableIndex (int) - 캐시의 종류 (CACHE_CLUSTERLINKTABLEAREA 또는 CACHE_DATAAREA)
 *  출력   : ppstCacheBuffer (CACHEBUFFER**) - 캐시 버퍼 배열의 시작
 *           piMaxCount (int*) - 버퍼의 개수
 *  반환   : BOOL - 종류가 올바르면 TRUE
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
BOOL GetCacheBufferAndCount( int iCacheTableIndex, 
        CACHEBUFFER** ppstCacheBuffer, int* piMaxCount )
{
    // 캐시 테이블의 최대 개수를 넘어서면 실패
    if( iCacheTableIndex > CACHE_MAXCACHETABLEINDEX )
    {
        return FALSE;
    }
    
    // 캐시 버퍼의 포인터와 최댓값을 반환
    *ppstCacheBuffer = gs_stCacheManager.vvstCacheBuffer[ iCacheTableIndex ];
    *piMaxCount = gs_stCacheManager.vdwMaxCount[ iCacheTableIndex ];
    return TRUE;
}
