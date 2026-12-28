/**
 *  파일 : FAT32/fat_cache.c
 *
 *  전체 기능 : FAT 라이브러리: 파일마다 "몇 번째 클러스터 → 다음 클러스터"를 기억해 두는 캐시
 *    FAT_CLUSTER_CACHE_ENTRIES를 정해 빌드했을 때만 동작한다 (지금은 꺼져 있다)
 *
 *  이 파일을 쓰는 곳 : FAT32/fat_filelib.c
 */
//-----------------------------------------------------------------------------
//-----------------------------------------------------------------------------
//                            FAT16/32 File IO Library
//                                    V2.6
//                              Ultra-Embedded.com
//                            Copyright 2003 - 2012
//
//                         Email: admin@ultra-embedded.com
//
//                                License: GPL
//   If you would like a version with a more permissive license for use in
//   closed source commercial applications please contact me for details.
//-----------------------------------------------------------------------------
//
// This file is part of FAT File IO Library.
//
// FAT File IO Library is free software; you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation; either version 2 of the License, or
// (at your option) any later version.
//
// FAT File IO Library is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with FAT File IO Library; if not, write to the Free Software
// Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
//-----------------------------------------------------------------------------
//-----------------------------------------------------------------------------
#include "fat_cache.h"

// Per file cluster chain caching used to improve performance.
// This does not have to be enabled for architectures with low
// memory space.

//-----------------------------------------------------------------------------
// fatfs_cache_init:
//-----------------------------------------------------------------------------
/**
 *  캐시 비우기
 *
 *  입력   : fs (struct fatfs*) - 볼륨 정보
 *           file (FL_FILE*) - 열린 파일
 *  반환   : int - 1
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawBackgroundImage() → fl_fopen() → _open_file() → fatfs_cache_init()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → fl_fopen() → _open_file() → fatfs_cache_init()
 *  호출하는 곳 : _open_file(), _create_file()
 */
int fatfs_cache_init(struct fatfs *fs, FL_FILE *file)
{
#ifdef FAT_CLUSTER_CACHE_ENTRIES
    int i;

    for (i=0;i<FAT_CLUSTER_CACHE_ENTRIES;i++)
    {
        file->cluster_cache_idx[i] = 0xFFFFFFFF; // Not used
        file->cluster_cache_data[i] = 0;
    }
#endif

    return 1;
}
//-----------------------------------------------------------------------------
// fatfs_cache_get_next_cluster:
//-----------------------------------------------------------------------------
/**
 *  기억해 둔 다음 클러스터 찾기
 *
 *  입력   : fs (struct fatfs*) - 볼륨 정보
 *           file (FL_FILE*) - 열린 파일
 *           clusterIdx (uint32) - 파일 안의 클러스터 순번
 *  출력   : pNextCluster (uint32*) - 다음 클러스터
 *  반환   : int - 있으면 1, 없으면 0
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawBackgroundImage() → fl_fread() → _read_sectors() → fatfs_cache_get_next_cluster()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → fl_fread() → _read_sectors() → fatfs_cache_get_next_cluster()
 *  호출하는 곳 : _read_sectors(), _write_sectors()
 */
int fatfs_cache_get_next_cluster(struct fatfs *fs, FL_FILE *file, uint32 clusterIdx, uint32 *pNextCluster)
{
#ifdef FAT_CLUSTER_CACHE_ENTRIES
    uint32 slot = clusterIdx % FAT_CLUSTER_CACHE_ENTRIES;

    if (file->cluster_cache_idx[slot] == clusterIdx)
    {
        *pNextCluster = file->cluster_cache_data[slot];
        return 1;
    }
#endif

    return 0;
}
//-----------------------------------------------------------------------------
// fatfs_cache_set_next_cluster:
//-----------------------------------------------------------------------------
/**
 *  다음 클러스터 기억하기
 *
 *  입력   : fs (struct fatfs*) - 볼륨 정보
 *           file (FL_FILE*) - 열린 파일
 *           clusterIdx (uint32) - 파일 안의 클러스터 순번
 *           nextCluster (uint32) - 다음 클러스터
 *  반환   : int - 1
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawBackgroundImage() → fl_fread() → _read_sectors() → fatfs_cache_set_next_cluster()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → fl_fread() → _read_sectors() → fatfs_cache_set_next_cluster()
 *  호출하는 곳 : _read_sectors(), _write_sectors()
 */
int fatfs_cache_set_next_cluster(struct fatfs *fs, FL_FILE *file, uint32 clusterIdx, uint32 nextCluster)
{
#ifdef FAT_CLUSTER_CACHE_ENTRIES
    uint32 slot = clusterIdx % FAT_CLUSTER_CACHE_ENTRIES;

    if (file->cluster_cache_idx[slot] == clusterIdx)
        file->cluster_cache_data[slot] = nextCluster;
    else
    {
        file->cluster_cache_idx[slot] = clusterIdx;
        file->cluster_cache_data[slot] = nextCluster;
    }
#endif

    return 1;
}
