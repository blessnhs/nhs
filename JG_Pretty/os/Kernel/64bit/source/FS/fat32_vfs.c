/**
 *  파일 : FS/fat32_vfs.c
 *
 *  전체 기능 : FAT16, FAT32 파일 시스템 읽기/쓰기 (긴 이름 지원)
 *    FAT(파일 할당 표)에는 클러스터마다 "다음 클러스터 번호"가 있어서, 파일은 클러스터의 사슬로 이어진다
 *    폴더는 32바이트 칸의 목록이다. 8.3 짧은 이름 칸 앞에 13글자씩 담은 긴 이름(LFN) 칸이 거꾸로 놓인다
 *    FAT16의 뿌리 폴더는 정해진 자리에 있고, FAT32의 뿌리 폴더는 보통 폴더처럼 클러스터 사슬이다
 *    폴더 섹터와 FAT 섹터 하나를 메모리에 두어 빠르게 한다. 이 캐시는 VFS의 잠금이 보호한다
 *
 *  이 파일을 쓰는 곳 : FS/vfs.c
 */
#include "fat32_vfs.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../DebugLog.h"

#pragma pack(push, 1)
typedef struct
{
    BYTE  jmp[3];
    char  oem[8];
    WORD  bytesPerSector;
    BYTE  sectorsPerCluster;
    WORD  reservedSectors;
    BYTE  numFATs;
    WORD  rootEntryCount;
    WORD  totalSectors16;
    BYTE  media;
    WORD  fatSize16;
    WORD  sectorsPerTrack;
    WORD  numHeads;
    DWORD hiddenSectors;
    DWORD totalSectors32;
    // FAT32 extended BPB (+36)
    DWORD fatSize32;
    WORD  extFlags;
    WORD  fsVersion;
    DWORD rootCluster;
    WORD  fsInfo;
    WORD  backupBootSec;
    BYTE  reserved[12];
    BYTE  driveNum;
    BYTE  reserved1;
    BYTE  bootSig;
    DWORD volumeId;
    char  volumeLabel[11];
    char  fsType[8];
} FAT_BPB;

typedef struct
{
    char  name[11];
    BYTE  attr;
    BYTE  ntRes;
    BYTE  crtTimeTenth;
    WORD  crtTime;
    WORD  crtDate;
    WORD  lstAccDate;
    WORD  fstClusHI;
    WORD  wrtTime;
    WORD  wrtDate;
    WORD  fstClusLO;
    DWORD fileSize;
} FAT_DIR_ENT;

typedef struct
{
    BYTE  ord;
    WORD  name1[5];
    BYTE  attr;          // 0x0F
    BYTE  type;
    BYTE  chksum;
    WORD  name2[6];
    WORD  fstClusLO;
    WORD  name3[2];
} FAT_LFN_ENT;
#pragma pack(pop)

#define FAT_ATTR_READ_ONLY  0x01
#define FAT_ATTR_HIDDEN     0x02
#define FAT_ATTR_SYSTEM     0x04
#define FAT_ATTR_VOLUME_ID  0x08
#define FAT_ATTR_DIRECTORY  0x10
#define FAT_ATTR_ARCHIVE    0x20
#define FAT_ATTR_LFN        0x0F

#define FAT_MAX_DIR_SECTORS 4096   // 65536 slots, the FAT limit for a directory
#define FAT_MAX_LFN_SLOTS   20

/**
 *  영문 소문자를 대문자로
 *
 *  입력   : c (char) - 글자
 *  반환   : char - 대문자
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → FATVFS_DeleteFile() → fat_scan_dir() → fat_stricmp() → fat_toupper()
 *           또는 부트로더 → START → Main() → … → VFS_WriterClose() → FATVFS_WriteCommit() → fat_scan_dir() → fat_stricmp() → fat_toupper()
 *  호출하는 곳 : fat_stricmp()
 */
static char fat_toupper(char c)
{
    if (c >= 'a' && c <= 'z') return (char)(c - 'a' + 'A');
    return c;
}

/**
 *  대소문자 구분 없이 문자열 비교
 *
 *  입력   : a (const char*) - 첫 번째 문자열
 *           b (const char*) - 두 번째 문자열
 *  반환   : int - 같으면 0, a가 앞이면 음수, 뒤면 양수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → FATVFS_DeleteFile() → fat_scan_dir() → fat_stricmp()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → FATVFS_WriteCommit() → fat_scan_dir() → fat_stricmp()
 *  호출하는 곳 : fat_scan_dir()
 *  호출하는 함수 : fat_toupper()
 */
static int fat_stricmp(const char* a, const char* b)
{
    while (*a && *b)
    {
        char ca = fat_toupper(*a++);
        char cb = fat_toupper(*b++);
        if (ca != cb) return (int)(BYTE)ca - (int)(BYTE)cb;
    }
    return (int)(BYTE)fat_toupper(*a) - (int)(BYTE)fat_toupper(*b);
}

/**
 *  짧은 이름의 검사합
 *
 *  기능   : 긴 이름 칸마다 이 값을 적어, 어느 짧은 이름의 것인지 확인한다
 *  입력   : shortName (const char[11]) - 11글자 짧은 이름
 *  반환   : BYTE - 1바이트 검사합
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → FATVFS_CreateDir() → fat_add_entry() → fat_lfn_checksum()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → FATVFS_WriteCommit() → fat_add_entry() → fat_lfn_checksum()
 *  호출하는 곳 : fat_add_entry()
 */
static BYTE fat_lfn_checksum(const char shortName[11])
{
    BYTE sum = 0;
    int i;
    for (i = 0; i < 11; i++)
        // [비트] 합을 오른쪽으로 1비트 돌리고(아래 비트를 맨 위로) 다음 글자를 더한다
        sum = (BYTE)(((sum & 1) ? 0x80 : 0) + (sum >> 1) + (BYTE)shortName[i]);
    return sum;
}

/**
 *  11글자 짧은 이름을 "이름.확장자"로 바꾸기
 *
 *  입력   : sfn (const char[11]) - 8.3 짧은 이름 (11글자, 빈자리는 공백)
 *  출력   : out (char*) - 문자열
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → FATVFS_DeleteFile() → fat_scan_dir() → fat_sfn_to_str()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → FATVFS_WriteCommit() → fat_scan_dir() → fat_sfn_to_str()
 *  호출하는 곳 : fat_scan_dir()
 */
static void fat_sfn_to_str(const char sfn[11], char* out)
{
    int p = 0, i;
    int nameEnd = 8;
    while (nameEnd > 0 && sfn[nameEnd - 1] == ' ') nameEnd--;
    for (i = 0; i < nameEnd; i++)
        out[p++] = sfn[i];
    int extEnd = 3;
    while (extEnd > 0 && sfn[8 + extEnd - 1] == ' ') extEnd--;
    if (extEnd > 0)
    {
        out[p++] = '.';
        for (i = 0; i < extEnd; i++)
            out[p++] = sfn[8 + i];
    }
    out[p] = '\0';
}

/**
 *  UTF-8 이름을 UTF-16으로 바꾸기
 *
 *  기능   : 이름에 쓸 수 없는 글자(? * : < > | ")는 _로 바꾼다
 *  입력   : src (const char*) - UTF-8 문자열
 *           maxChars (int) - dst의 칸 수
 *  출력   : dst (WORD*) - UTF-16 글자들
 *  반환   : int - 글자 수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → FATVFS_CreateDir() → fat_add_entry() → fat_utf8_to_utf16()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → FATVFS_WriteCommit() → fat_add_entry() → fat_utf8_to_utf16()
 *  호출하는 곳 : fat_add_entry()
 */
static int fat_utf8_to_utf16(const char* src, WORD* dst, int maxChars)
{
    int i = 0, out = 0;
    while (src[i] && out < maxChars)
    {
        BYTE c = (BYTE)src[i];
        if (c < 0x80)
        {
            // Sanitize illegal FAT filename chars
            if (c == '?' || c == '*' || c == ':' || c == '<' || c == '>' || c == '|' || c == '"')
                dst[out++] = (WORD)'_';
            else
                dst[out++] = (WORD)c;
            i++;
        }
        // [비트] 위 3비트가 110이면 2바이트 글자다
        else if ((c & 0xE0) == 0xC0 && src[i + 1])
        {
            // [비트] 5비트와 6비트를 이어 붙여 한 글자로 만든다
            dst[out++] = (WORD)(((c & 0x1F) << 6) | ((BYTE)src[i + 1] & 0x3F));
            i += 2;
        }
        // [비트] 위 4비트가 1110이면 3바이트 글자다
        else if ((c & 0xF0) == 0xE0 && src[i + 1] && src[i + 2])
        {
            // [비트] 4비트, 6비트, 6비트를 이어 붙여 한 글자로 만든다
            dst[out++] = (WORD)(((c & 0x0F) << 12) | (((BYTE)src[i + 1] & 0x3F) << 6) | ((BYTE)src[i + 2] & 0x3F));
            i += 3;
        }
        else
        {
            dst[out++] = (WORD)'_';
            i++;
        }
    }
    return out;
}

/**
 *  UTF-16 이름을 UTF-8로 바꾸기
 *
 *  입력   : src (const WORD*) - UTF-16 글자들
 *           len (int) - 글자 수
 *           dstMax (int) - dst의 크기
 *  출력   : dst (char*) - UTF-8 문자열
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → FATVFS_DeleteFile() → fat_scan_dir() → fat_utf16_to_utf8()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → FATVFS_WriteCommit() → fat_scan_dir() → fat_utf16_to_utf8()
 *  호출하는 곳 : fat_scan_dir()
 */
static void fat_utf16_to_utf8(const WORD* src, int len, char* dst, int dstMax)
{
    int i, out = 0;
    for (i = 0; i < len && out < dstMax - 1; i++)
    {
        WORD ch = src[i];
        if (ch == 0x0000 || ch == 0xFFFF) break;
        if (ch < 0x80)
        {
            dst[out++] = (char)ch;
        }
        else if (ch < 0x800)
        {
            if (out + 2 >= dstMax) break;
            // [비트] 2바이트 UTF-8의 첫 바이트: 110xxxxx에 위 5비트를 넣는다
            dst[out++] = (char)(0xC0 | (ch >> 6));
            // [비트] 이어지는 바이트: 10xxxxxx에 아래 6비트를 넣는다
            dst[out++] = (char)(0x80 | (ch & 0x3F));
        }
        else
        {
            if (out + 3 >= dstMax) break;
            // [비트] 3바이트 UTF-8의 첫 바이트: 1110xxxx에 위 4비트를 넣는다
            dst[out++] = (char)(0xE0 | (ch >> 12));
            // [비트] 가운데 6비트
            dst[out++] = (char)(0x80 | ((ch >> 6) & 0x3F));
            // [비트] 아래 6비트
            dst[out++] = (char)(0x80 | (ch & 0x3F));
        }
    }
    dst[out] = '\0';
}

/**
 *  짧은 이름에 쓸 수 있는 글자인가
 *
 *  입력   : c (BYTE) - 글자
 *  반환   : BOOL - 쓸 수 있으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → FATVFS_CreateDir() → fat_add_entry() → fat_make_sfn() → fat_is_valid_sfn_char()
 *           또는 부트로더 → START → Main() → … → VFS_WriterClose() → FATVFS_WriteCommit() → fat_add_entry() → fat_make_sfn() → fat_is_valid_sfn_char()
 *  호출하는 곳 : fat_make_sfn()
 */
static BOOL fat_is_valid_sfn_char(BYTE c)
{
    if (c >= 'A' && c <= 'Z') return TRUE;
    if (c >= '0' && c <= '9') return TRUE;
    if (c == '_' || c == '-' || c == '$' || c == '~' || c == '!' || c == '#' || c == '%' || c == '&' || c == '(' || c == ')')
        return TRUE;
    return FALSE;
}

/**
 *  이름에서 8.3 짧은 이름 만들기
 *
 *  기능   : 그대로 쓸 수 없으면 뒤에 "~"와 이름의 해시 두 글자를 붙인다
 *  입력   : name (const char*) - 이름
 *  출력   : outSfn (char[11]) - 11글자 짧은 이름
 *           outNeedsLFN (BOOL*) - 긴 이름 칸이 필요하면 TRUE
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → FATVFS_CreateDir() → fat_add_entry() → fat_make_sfn()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → FATVFS_WriteCommit() → fat_add_entry() → fat_make_sfn()
 *  호출하는 곳 : fat_add_entry()
 *  호출하는 함수 : memset(), strlen(), fat_is_valid_sfn_char()
 */
static void fat_make_sfn(const char* name, char outSfn[11], BOOL* outNeedsLFN)
{
    static const char hex[] = "0123456789ABCDEF";
    memset(outSfn, ' ', 11);
    *outNeedsLFN = FALSE;

    int len = (int)strlen(name);
    BYTE hash = 0x5A;
    int dot = -1, i;
    for (i = 0; i < len; i++)
    {
        // [비트] 이름 전체로 1바이트 해시를 만든다
        hash = (BYTE)((hash * 33U) ^ (BYTE)name[i]);
        if (name[i] == '.') dot = i;
    }

    int baseLen = (dot >= 0) ? dot : len;
    int extLen  = (dot >= 0) ? (len - dot - 1) : 0;
    if (baseLen > 8 || extLen > 3)
        *outNeedsLFN = TRUE;

    int bi = 0;
    for (i = 0; i < baseLen && bi < 8; i++)
    {
        BYTE c = (BYTE)name[i];
        if (c >= 'a' && c <= 'z') { *outNeedsLFN = TRUE; c = (BYTE)(c - 'a' + 'A'); }
        if (!fat_is_valid_sfn_char(c)) { *outNeedsLFN = TRUE; continue; }
        outSfn[bi++] = (char)c;
    }

    if (bi == 0)
    {
        outSfn[0] = 'F'; outSfn[1] = 'I'; outSfn[2] = 'L'; outSfn[3] = 'E';
        bi = 4;
        *outNeedsLFN = TRUE;
    }

    if (*outNeedsLFN)
    {
        int p = (bi > 5) ? 5 : bi;
        outSfn[p]     = '~';
        // [비트] 해시의 위 4비트를 16진수 한 글자로
        outSfn[p + 1] = hex[(hash >> 4) & 0x0F];
        // [비트] 해시의 아래 4비트를 16진수 한 글자로
        outSfn[p + 2] = hex[hash & 0x0F];
    }

    int ei = 0;
    if (dot >= 0)
    {
        for (i = dot + 1; i < len && ei < 3; i++)
        {
            BYTE c = (BYTE)name[i];
            if (c >= 'a' && c <= 'z') { *outNeedsLFN = TRUE; c = (BYTE)(c - 'a' + 'A'); }
            if (!fat_is_valid_sfn_char(c)) { *outNeedsLFN = TRUE; continue; }
            outSfn[8 + ei++] = (char)c;
        }
    }
}

// Caches for directory sectors and one FAT sector. The VFS lock protects them.
static BLOCKDEV* g_fatDirDev;
static QWORD g_fatDirLBA;
static DWORD g_fatDirCount;             // 0 = empty
static BYTE  g_fatDirBuf[32768];
static BLOCKDEV* g_fatEntDev;           // NULL = empty
static QWORD g_fatEntLBA;
static BYTE  g_fatEntBuf[512];

/**
 *  디스크에 쓰고 겹치는 캐시 버리기
 *
 *  입력   : vol (const FAT_VOLUME*) - FAT 볼륨
 *           lba (QWORD) - 디스크의 섹터 번호
 *           count (DWORD) - 섹터 수
 *           buf (const void*) - 쓸 데이터
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → FATVFS_CreateDir() → fat_dev_write()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterWrite() → FATVFS_WriteChunk() → fat_dev_write()
 *  호출하는 곳 : fat_invalidate_fsinfo(), fat_set_entry(), fat_flush_window(), fat_remove_entry(), fat_move_dir_end(), fat_add_entry(), FATVFS_WriteChunk(), FATVFS_WriteCommit() 외 2곳
 *  호출하는 함수 : BlockDev_Write()
 */
static BOOL fat_dev_write(const FAT_VOLUME* vol, QWORD lba, DWORD count, const void* buf)
{
    if (g_fatDirDev == vol->dev && lba < g_fatDirLBA + g_fatDirCount && g_fatDirLBA < lba + count) g_fatDirCount = 0;
    if (g_fatEntDev == vol->dev && lba <= g_fatEntLBA && g_fatEntLBA < lba + count) g_fatEntDev = NULL;
    return BlockDev_Write(vol->dev, lba, count, buf);
}

/**
 *  폴더 섹터 하나 읽기 (같은 클러스터의 나머지까지 캐시에 둔다)
 *
 *  입력   : vol (const FAT_VOLUME*) - FAT 볼륨
 *           lba (QWORD) - 디스크의 섹터 번호
 *  출력   : sec (BYTE*) - 읽은 섹터
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → FATVFS_DeleteFile() → fat_scan_dir() → fat_read_dir_sector()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → FATVFS_WriteCommit() → fat_scan_dir() → fat_read_dir_sector()
 *  호출하는 곳 : fat_scan_dir(), fat_unique_sfn(), fat_add_entry()
 *  호출하는 함수 : BlockDev_Read(), memcpy()
 */
static BOOL fat_read_dir_sector(const FAT_VOLUME* vol, QWORD lba, BYTE* sec)
{
    if (g_fatDirDev != vol->dev || lba < g_fatDirLBA || lba >= g_fatDirLBA + g_fatDirCount)
    {
        QWORD data = vol->partStartLBA + vol->dataStartLBA;
        DWORD max = sizeof(g_fatDirBuf) / vol->bytesPerSector;
        DWORD count = (lba >= data) ? vol->sectorsPerCluster - (DWORD)((lba - data) % vol->sectorsPerCluster)
                                    : (DWORD)(data - lba);
        if (count > max) count = max;
        g_fatDirCount = 0;
        if (!BlockDev_Read(vol->dev, lba, count, g_fatDirBuf))
            return BlockDev_Read(vol->dev, lba, 1, sec);
        g_fatDirDev = vol->dev;
        g_fatDirLBA = lba;
        g_fatDirCount = count;
    }
    memcpy(sec, g_fatDirBuf + (lba - g_fatDirLBA) * vol->bytesPerSector, vol->bytesPerSector);
    return TRUE;
}

/**
 *  클러스터의 첫 섹터 번호
 *
 *  입력   : vol (const FAT_VOLUME*) - FAT 볼륨
 *           cluster (DWORD) - 클러스터 번호 (2부터)
 *  반환   : QWORD - 디스크의 섹터 번호
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_GetFileSectorMap() → FATVFS_GetFileSectorMap() → fat_cluster_lba()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → FATVFS_ReadFileAt() → fat_cluster_lba()
 *  호출하는 곳 : fat_scan_dir(), FATVFS_ReadFileAt(), fat_dir_next(), fat_add_entry(), FATVFS_WriteChunk(), FATVFS_CreateDir(), FATVFS_GetFileSectorMap(), FATVFS_Rename()
 */
static QWORD fat_cluster_lba(const FAT_VOLUME* vol, DWORD cluster)
{
    return vol->partStartLBA + vol->dataStartLBA + (QWORD)(cluster - 2) * vol->sectorsPerCluster;
}

/**
 *  FAT에서 다음 클러스터 읽기
 *
 *  입력   : vol (const FAT_VOLUME*) - FAT 볼륨
 *           cluster (DWORD) - 클러스터 번호 (2부터)
 *  반환   : DWORD - 다음 클러스터 번호, 잘못된 번호거나 읽지 못하면 끝 표시(0x0FFFFFFF)
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_GetFileSectorMap() → FATVFS_GetFileSectorMap() → fat_get_entry()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → FATVFS_DeleteFile() → fat_scan_dir() → fat_get_entry()
 *  호출하는 곳 : fat_scan_dir(), fat_dir_next(), FATVFS_GetFileSectorMap()
 *  호출하는 함수 : BlockDev_Read()
 */
static DWORD fat_get_entry(const FAT_VOLUME* vol, DWORD cluster)
{
    if (cluster < 2 || cluster >= vol->totalClusters + 2)
        return 0x0FFFFFFFU;

    DWORD byteOff = vol->isFAT32 ? (cluster * 4) : (cluster * 2);
    DWORD secOff = byteOff / vol->bytesPerSector;
    if (secOff >= vol->fatSizeSectors)
        return 0x0FFFFFFFU;
    DWORD inSec = byteOff % vol->bytesPerSector;

    QWORD lba = vol->partStartLBA + vol->fatStartLBA + secOff;
    if (g_fatEntDev != vol->dev || g_fatEntLBA != lba)
    {
        g_fatEntDev = NULL;
        if (!BlockDev_Read(vol->dev, lba, 1, g_fatEntBuf))
            return 0x0FFFFFFFU;
        g_fatEntDev = vol->dev;
        g_fatEntLBA = lba;
    }
    // [비트] FAT32는 32비트 가운데 아래 28비트만 클러스터 번호다
    return vol->isFAT32 ? ((*(DWORD*)(g_fatEntBuf + inSec)) & 0x0FFFFFFFU) : (DWORD)(*(WORD*)(g_fatEntBuf + inSec));
}

/**
 *  FSINFO의 남은 클러스터 수를 "모름"으로 바꾸기
 *
 *  기능   : Windows는 이 값을 믿는데 우리는 고치지 않으므로 처음 쓸 때 한 번 지운다
 *  입력   : vol (FAT_VOLUME*) - FAT 볼륨
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → FATVFS_DeleteFile() → fat_free_chain() → fat_flush_window() → fat_invalidate_fsinfo()
 *           또는 부트로더 → START → Main() → … → VFS_WriterOpen() → FATVFS_WriteBegin() → fat_alloc_chain() → fat_flush_window() → fat_invalidate_fsinfo()
 *  호출하는 곳 : fat_flush_window()
 *  호출하는 함수 : AllocateMemory(), BlockDev_Read(), fat_dev_write(), FreeMemory()
 */
static void fat_invalidate_fsinfo(FAT_VOLUME* vol)
{
    if (!vol->isFAT32 || vol->fsInfoSector == 0 || vol->fsInfoSector >= vol->reservedSectors)
        return;
    BYTE* sec = (BYTE*)AllocateMemory(vol->bytesPerSector);
    if (!sec) return;
    QWORD lba = vol->partStartLBA + vol->fsInfoSector;
    if (BlockDev_Read(vol->dev, lba, 1, sec) &&
        *(DWORD*)sec == 0x41615252U && *(DWORD*)(sec + 484) == 0x61417272U)
    {
        *(DWORD*)(sec + 488) = 0xFFFFFFFFU;
        *(DWORD*)(sec + 492) = 0xFFFFFFFFU;
        fat_dev_write(vol, lba, 1, sec);
    }
    FreeMemory(sec);
    vol->fsInfoSector = 0;
}

/**
 *  FAT에 값 쓰기 (FAT의 모든 복사본에)
 *
 *  입력   : vol (FAT_VOLUME*) - FAT 볼륨
 *           cluster (DWORD) - 클러스터 번호 (2부터)
 *           val (DWORD) - 다음 클러스터 번호, 끝 표시, 또는 0(비어 있음)
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → FATVFS_CreateDir() → fat_add_entry() → fat_set_entry()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → FATVFS_WriteCommit() → fat_add_entry() → fat_set_entry()
 *  호출하는 곳 : fat_add_entry()
 *  호출하는 함수 : AllocateMemory(), BlockDev_Read(), fat_dev_write(), FreeMemory()
 */
static BOOL fat_set_entry(FAT_VOLUME* vol, DWORD cluster, DWORD val)
{
    vol->freeKnown = FALSE;
    vol->seqFirst = 0;
    BYTE* sec = (BYTE*)AllocateMemory(vol->bytesPerSector);
    if (!sec) return FALSE;

    DWORD byteOff = vol->isFAT32 ? (cluster * 4) : (cluster * 2);
    DWORD secOff = byteOff / vol->bytesPerSector;
    DWORD inSec = byteOff % vol->bytesPerSector;

    BOOL ok = TRUE;
    DWORD f;
    for (f = 0; f < vol->numFATs; f++)
    {
        QWORD lba = vol->partStartLBA + vol->fatStartLBA + (QWORD)f * vol->fatSizeSectors + secOff;
        if (!BlockDev_Read(vol->dev, lba, 1, sec))
        {
            ok = FALSE;
            break;
        }
        if (vol->isFAT32)
        {
            DWORD old = *(DWORD*)(sec + inSec);
            // [비트] 위 4비트는 예약된 비트라 그대로 두고 아래 28비트만 바꾼다
            *(DWORD*)(sec + inSec) = (old & 0xF0000000U) | (val & 0x0FFFFFFFU);
        }
        else
        {
            // [비트] FAT16은 16비트를 모두 쓴다
            *(WORD*)(sec + inSec) = (WORD)(val & 0xFFFFU);
        }
        if (!fat_dev_write(vol, lba, 1, sec))
        {
            ok = FALSE;
            break;
        }
    }

    FreeMemory(sec);
    return ok;
}

/**
 *  사슬의 끝 표시인가
 *
 *  입력   : vol (const FAT_VOLUME*) - FAT 볼륨
 *           val (DWORD) - FAT에 적힌 값
 *  반환   : BOOL - 끝이면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_GetFileSectorMap() → FATVFS_GetFileSectorMap() → fat_is_eoc()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → FATVFS_ReadFileAt() → fat_is_eoc()
 *  호출하는 곳 : fat_free_chain(), fat_scan_dir(), FATVFS_ReadFileAt(), fat_dir_next(), FATVFS_UpdateBegin(), FATVFS_GetFileSectorMap()
 */
static BOOL fat_is_eoc(const FAT_VOLUME* vol, DWORD val)
{
    if (vol->isFAT32) return (val >= 0x0FFFFFF8U);
    return (val >= 0xFFF8U);
}

/**
 *  사슬의 끝 표시 값
 *
 *  입력   : vol (const FAT_VOLUME*) - FAT 볼륨
 *  반환   : DWORD - FAT32는 0x0FFFFFFF, FAT16은 0xFFFF
 *  콜스택 : 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterOpen() → FATVFS_WriteBegin() → fat_alloc_chain() → fat_eoc_val()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CloseHandle() → VFS_WriteFile() → VFS_WriterOpen() → FATVFS_WriteBegin() → fat_alloc_chain() → fat_eoc_val()
 *  호출하는 곳 : fat_alloc_chain()
 */
static DWORD fat_eoc_val(const FAT_VOLUME* vol)
{
    return vol->isFAT32 ? 0x0FFFFFFFU : 0xFFFFU;
}

/**
 *  고친 FAT 섹터들을 모든 복사본에 쓰기
 *
 *  입력   : vol (FAT_VOLUME*) - FAT 볼륨
 *           winSec (DWORD) - FAT 안의 시작 섹터
 *           winCount (DWORD) - 섹터 수
 *           winBuf (const BYTE*) - 고친 내용
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → FATVFS_DeleteFile() → fat_free_chain() → fat_flush_window()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterOpen() → FATVFS_WriteBegin() → fat_alloc_chain() → fat_flush_window()
 *  호출하는 곳 : fat_alloc_chain(), fat_free_chain()
 *  호출하는 함수 : fat_invalidate_fsinfo(), fat_dev_write()
 */
static BOOL fat_flush_window(FAT_VOLUME* vol, DWORD winSec, DWORD winCount, const BYTE* winBuf)
{
    vol->freeKnown = FALSE;
    vol->seqFirst = 0;
    fat_invalidate_fsinfo(vol);
    DWORD f;
    for (f = 0; f < vol->numFATs; f++)
    {
        QWORD lba = vol->partStartLBA + vol->fatStartLBA + (QWORD)f * vol->fatSizeSectors + winSec;
        if (!fat_dev_write(vol, lba, winCount, winBuf))
            return FALSE;
    }
    return TRUE;
}

/**
 *  남은 공간
 *
 *  기능   : FAT를 처음부터 끝까지 읽어 빈 클러스터를 세고, FAT가 바뀌기 전까지 그 값을 쓴다
 *  입력   : vol (FAT_VOLUME*) - FAT 볼륨
 *  반환   : QWORD - 바이트 수, 읽지 못하면 ~0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetDiskFreeSpaceA() → VFS_GetSpace() → FATVFS_GetFreeBytes()
 *  호출하는 곳 : VFS_GetSpace()
 *  호출하는 함수 : AllocateMemory(), BlockDev_Read(), FreeMemory()
 */
QWORD FATVFS_GetFreeBytes(FAT_VOLUME* vol)
{
    if (!vol->freeKnown)
    {
        DWORD perSec = vol->bytesPerSector / (vol->isFAT32 ? 4 : 2);
        DWORD winSecs = 65536 / vol->bytesPerSector, end = vol->totalClusters + 2, cl = 0, count = 0;
        BYTE* buf = (BYTE*)AllocateMemory(65536);
        // [비트] 모든 비트가 1인 값 = 알 수 없음
        if (!buf) return ~0ULL;
        while (cl < end)
        {
            DWORD sec = cl / perSec, secs = (end - cl + perSec - 1) / perSec, i;
            if (secs > winSecs) secs = winSecs;
            if (sec + secs > vol->fatSizeSectors ||
                !BlockDev_Read(vol->dev, vol->partStartLBA + vol->fatStartLBA + sec, secs, buf))
            {
                FreeMemory(buf);
                // [비트] 모든 비트가 1인 값 = 알 수 없음
                return ~0ULL;
            }
            for (i = 0; i < secs * perSec && cl < end; i++, cl++)
            {
                // [비트] FAT32는 아래 28비트만 본다
                DWORD val = vol->isFAT32 ? (((const DWORD*)buf)[i] & 0x0FFFFFFFU) : ((const WORD*)buf)[i];
                if (cl >= 2 && val == 0) count++;
            }
        }
        FreeMemory(buf);
        vol->freeClusters = count;
        vol->freeKnown = TRUE;
    }
    return (QWORD)vol->freeClusters * vol->clusterSize;
}

/**
 *  빈 클러스터를 찾아 사슬로 잇기
 *
 *  기능   : 1) FAT를 32섹터(16KB)씩 읽어 지난번에 멈춘 곳부터 필요한 만큼 모두 찾는다. 모자라면 아무것도 바꾸지 않는다.
 *           2) 찾은 클러스터마다 다음 번호를 적고 마지막에는 끝 표시를 적는다. 역시 32섹터씩 모아 쓴다
 *  입력   : vol (FAT_VOLUME*) - FAT 볼륨
 *           count (DWORD) - 클러스터 수
 *  출력   : outClusters (DWORD*) - 찾은 클러스터 번호들
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterOpen() → FATVFS_WriteBegin() → fat_alloc_chain()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CloseHandle() → VFS_WriteFile() → VFS_WriterOpen() → FATVFS_WriteBegin() → fat_alloc_chain()
 *  호출하는 곳 : fat_alloc_cluster(), FATVFS_WriteBegin()
 *  호출하는 함수 : AllocateMemory(), BlockDev_Read(), FreeMemory(), fat_eoc_val(), fat_flush_window()
 */
static BOOL fat_alloc_chain(FAT_VOLUME* vol, DWORD count, DWORD* outClusters)
{
    if (!vol || count == 0 || !outClusters)
        return FALSE;

    const DWORD kWinMaxSecs = 32; // 16KB FAT window per USB SCSI I/O
    BYTE* winBuf = (BYTE*)AllocateMemory((size_t)kWinMaxSecs * vol->bytesPerSector);
    if (!winBuf)
        return FALSE;

    DWORD entriesPerSec = vol->isFAT32 ? (vol->bytesPerSector / 4) : (vol->bytesPerSector / 2);
    DWORD hint = (vol->nextAllocCluster >= 2 && vol->nextAllocCluster < vol->totalClusters + 2)
                 ? vol->nextAllocCluster : 2;
    DWORD startSec = hint / entriesPerSec;
    if (startSec >= vol->fatSizeSectors)
        startSec = 0;

    // Phase 1: Linearly scan FAT in 32-sector chunks to find `count` free clusters
    DWORD found = 0;
    int pass;
    for (pass = 0; pass < 2 && found < count; pass++)
    {
        DWORD sBegin = (pass == 0) ? startSec : 0;
        DWORD sEnd   = (pass == 0) ? vol->fatSizeSectors : startSec;
        DWORD s = sBegin;
        while (s < sEnd && found < count)
        {
            DWORD chunkSecs = sEnd - s;
            if (chunkSecs > kWinMaxSecs) chunkSecs = kWinMaxSecs;
            QWORD lba = vol->partStartLBA + vol->fatStartLBA + s;
            if (!BlockDev_Read(vol->dev, lba, chunkSecs, winBuf))
            {
                FreeMemory(winBuf);
                return FALSE;
            }
            DWORD secIdx;
            for (secIdx = 0; secIdx < chunkSecs && found < count; secIdx++)
            {
                const BYTE* secPtr = winBuf + (size_t)secIdx * vol->bytesPerSector;
                DWORD baseCl = (s + secIdx) * entriesPerSec;
                DWORD i;
                for (i = 0; i < entriesPerSec && found < count; i++)
                {
                    DWORD cl = baseCl + i;
                    if (cl < 2) continue;
                    if (pass == 0 && cl < hint) continue;
                    if (cl >= vol->totalClusters + 2) break;
                    // [비트] FAT32는 아래 28비트만 본다
                    DWORD val = vol->isFAT32 ? ((*(const DWORD*)(secPtr + i * 4)) & 0x0FFFFFFFU)
                                             : (*(const WORD*)(secPtr + i * 2));
                    if (val == 0)
                        outClusters[found++] = cl;
                }
            }
            s += chunkSecs;
        }
    }

    if (found < count)
    {
        FreeMemory(winBuf);
        return FALSE;
    }

    // Phase 2: Commit the full cluster chain in batched 32-sector FAT windows
    DWORD eoc = fat_eoc_val(vol);
    DWORD curWinSec = 0xFFFFFFFFU;
    DWORD curWinCount = 0;
    BOOL dirty = FALSE;

    DWORD idx;
    for (idx = 0; idx < count; idx++)
    {
        DWORD cl = outClusters[idx];
        DWORD nextVal = (idx + 1 < count) ? outClusters[idx + 1] : eoc;
        DWORD secOff = cl / entriesPerSec;
        DWORD inSecIdx = cl % entriesPerSec;

        if (curWinSec == 0xFFFFFFFFU || secOff < curWinSec || secOff >= curWinSec + curWinCount)
        {
            if (dirty)
            {
                if (!fat_flush_window(vol, curWinSec, curWinCount, winBuf))
                {
                    FreeMemory(winBuf);
                    return FALSE;
                }
                dirty = FALSE;
            }
            curWinSec = secOff;
            curWinCount = vol->fatSizeSectors - curWinSec;
            if (curWinCount > kWinMaxSecs) curWinCount = kWinMaxSecs;
            QWORD lba = vol->partStartLBA + vol->fatStartLBA + curWinSec;
            if (!BlockDev_Read(vol->dev, lba, curWinCount, winBuf))
            {
                FreeMemory(winBuf);
                return FALSE;
            }
        }

        BYTE* secPtr = winBuf + (size_t)(secOff - curWinSec) * vol->bytesPerSector;
        if (vol->isFAT32)
        {
            DWORD old = *(DWORD*)(secPtr + inSecIdx * 4);
            // [비트] 위 4비트는 그대로 두고 아래 28비트만 바꾼다
            *(DWORD*)(secPtr + inSecIdx * 4) = (old & 0xF0000000U) | (nextVal & 0x0FFFFFFFU);
        }
        else
        {
            // [비트] FAT16은 16비트를 모두 쓴다
            *(WORD*)(secPtr + inSecIdx * 2) = (WORD)(nextVal & 0xFFFFU);
        }
        dirty = TRUE;
    }

    if (dirty)
    {
        if (!fat_flush_window(vol, curWinSec, curWinCount, winBuf))
        {
            FreeMemory(winBuf);
            return FALSE;
        }
    }

    vol->nextAllocCluster = outClusters[count - 1] + 1;
    if (vol->nextAllocCluster >= vol->totalClusters + 2)
        vol->nextAllocCluster = 2;

    FreeMemory(winBuf);
    return TRUE;
}

/**
 *  빈 클러스터 하나 얻기
 *
 *  입력   : vol (FAT_VOLUME*) - FAT 볼륨
 *  반환   : DWORD - 클러스터 번호, 없으면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → FATVFS_CreateDir() → fat_alloc_cluster()
 *           또는 32비트 앱 → [gs_vWoW64WideSigs] h32_SHGetFolderPathA() → user_folder() → VFS_CreateDir() → FATVFS_CreateDir() → fat_alloc_cluster()
 *  호출하는 곳 : fat_add_entry(), FATVFS_CreateDir()
 *  호출하는 함수 : fat_alloc_chain()
 */
static DWORD fat_alloc_cluster(FAT_VOLUME* vol)
{
    DWORD cl = 0;
    if (fat_alloc_chain(vol, 1, &cl))
        return cl;
    return 0;
}

/**
 *  클러스터 사슬 돌려주기
 *
 *  입력   : vol (FAT_VOLUME*) - FAT 볼륨
 *           firstCluster (DWORD) - 사슬의 첫 클러스터
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → FATVFS_DeleteFile() → fat_free_chain()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterAbort() → FATVFS_WriteAbort() → fat_free_chain()
 *  호출하는 곳 : FATVFS_DeleteFile(), fat_add_entry(), FATVFS_WriteAbort(), FATVFS_WriteCommit(), FATVFS_CreateDir(), FATVFS_DeleteDir()
 *  호출하는 함수 : AllocateMemory(), fat_is_eoc(), fat_flush_window(), BlockDev_Read(), FreeMemory()
 */
static void fat_free_chain(FAT_VOLUME* vol, DWORD firstCluster)
{
    vol->freeSeq++;
    BYTE* sec = (BYTE*)AllocateMemory(vol->bytesPerSector);
    if (!sec) return;

    DWORD entriesPerSec = vol->isFAT32 ? (vol->bytesPerSector / 4) : (vol->bytesPerSector / 2);
    DWORD cachedSec = 0xFFFFFFFFU;
    BOOL dirty = FALSE;
    DWORD cur = firstCluster;
    DWORD guard = 0;

    while (cur >= 2 && cur < vol->totalClusters + 2 && !fat_is_eoc(vol, cur) && guard < vol->totalClusters)
    {
        if (cur < vol->nextAllocCluster)
            vol->nextAllocCluster = cur;

        DWORD secOff = cur / entriesPerSec;
        DWORD inSecIdx = cur % entriesPerSec;
        if (secOff >= vol->fatSizeSectors)
            break;

        if (secOff != cachedSec)
        {
            if (dirty)
            {
                fat_flush_window(vol, cachedSec, 1, sec);
                dirty = FALSE;
            }
            QWORD lba = vol->partStartLBA + vol->fatStartLBA + secOff;
            if (!BlockDev_Read(vol->dev, lba, 1, sec))
                break;
            cachedSec = secOff;
        }

        DWORD nxt;
        if (vol->isFAT32)
        {
            DWORD old = *(DWORD*)(sec + inSecIdx * 4);
            // [비트] 아래 28비트가 다음 클러스터 번호다
            nxt = old & 0x0FFFFFFFU;
            // [비트] 위 4비트만 남기고 0(비어 있음)으로 만든다
            *(DWORD*)(sec + inSecIdx * 4) = (old & 0xF0000000U);
        }
        else
        {
            nxt = (DWORD)(*(WORD*)(sec + inSecIdx * 2));
            *(WORD*)(sec + inSecIdx * 2) = 0;
        }
        dirty = TRUE;
        cur = nxt;
        guard++;
    }

    if (dirty && cachedSec != 0xFFFFFFFFU)
        fat_flush_window(vol, cachedSec, 1, sec);

    FreeMemory(sec);
}

// =============================================================================
// Probe & Mount
// =============================================================================
/**
 *  FAT 파티션인지 확인
 *
 *  입력   : dev (BLOCKDEV*) - 디스크
 *           partStartLBA (QWORD) - 파티션의 첫 섹터
 *  출력   : outIsFAT32 (BOOL*) - FAT32면 TRUE
 *  반환   : BOOL - FAT16이나 FAT32면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → FATVFS_Probe()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → FATVFS_Probe()
 *  호출하는 곳 : VFS_RescanAll()
 *  호출하는 함수 : AllocateMemory(), BlockDev_Read(), memcmp(), FreeMemory()
 */
BOOL FATVFS_Probe(BLOCKDEV* dev, QWORD partStartLBA, BOOL* outIsFAT32)
{
    BYTE* sec = (BYTE*)AllocateMemory(512);
    if (!sec) return FALSE;
    BOOL ok = FALSE;
    if (BlockDev_Read(dev, partStartLBA, 1, sec) && sec[510] == 0x55 && sec[511] == 0xAA)
    {
        if (memcmp(sec + 3, "NTFS    ", 8) != 0 && memcmp(sec + 3, "EXFAT   ", 8) != 0)
        {
            const FAT_BPB* bpb = (const FAT_BPB*)sec;
            if (bpb->bytesPerSector == 512 && bpb->sectorsPerCluster != 0 &&
                bpb->reservedSectors != 0 && bpb->numFATs >= 1 && bpb->numFATs <= 2)
            {
                DWORD fatSz = (bpb->fatSize16 != 0) ? bpb->fatSize16 : bpb->fatSize32;
                DWORD totSec = (bpb->totalSectors16 != 0) ? bpb->totalSectors16 : bpb->totalSectors32;
                DWORD rootDirSecs = ((bpb->rootEntryCount * 32) + 511) / 512;
                DWORD dataSecs = (totSec > bpb->reservedSectors + bpb->numFATs * fatSz + rootDirSecs)
                                 ? (totSec - (bpb->reservedSectors + bpb->numFATs * fatSz + rootDirSecs)) : 0;
                DWORD clusters = dataSecs / bpb->sectorsPerCluster;
                if (clusters >= 4085) // FAT16 or FAT32
                {
                    ok = TRUE;
                    if (outIsFAT32)
                        *outIsFAT32 = (clusters >= 65525 || bpb->fatSize16 == 0);
                }
            }
        }
    }
    FreeMemory(sec);
    return ok;
}

/**
 *  FAT 볼륨 열기
 *
 *  기능   : 부트 섹터의 값으로 FAT, 뿌리 폴더, 데이터의 위치를 계산한다. 클러스터 수가 65525개 이상이면 FAT32다
 *  입력   : dev (BLOCKDEV*) - 디스크
 *           partStartLBA (QWORD) - 파티션의 첫 섹터
 *           sectorCount (QWORD) - 파티션의 섹터 수
 *  출력   : vol (FAT_VOLUME*) - 볼륨
 *  반환   : BOOL - 성공하면 TRUE. FAT12(클러스터 4085개 미만)는 FALSE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → FATVFS_Mount()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → FATVFS_Mount()
 *  호출하는 곳 : VFS_RescanAll()
 *  호출하는 함수 : memset(), AllocateMemory(), BlockDev_Read(), FreeMemory(), sprintf()
 */
BOOL FATVFS_Mount(FAT_VOLUME* vol, BLOCKDEV* dev, QWORD partStartLBA, QWORD sectorCount)
{
    memset(vol, 0, sizeof(FAT_VOLUME));
    g_fatDirCount = 0;
    g_fatEntDev = NULL;
    BYTE* sec = (BYTE*)AllocateMemory(512);
    if (!sec) return FALSE;
    if (!BlockDev_Read(dev, partStartLBA, 1, sec))
    {
        FreeMemory(sec);
        return FALSE;
    }

    const FAT_BPB* bpb = (const FAT_BPB*)sec;
    vol->dev = dev;
    vol->partStartLBA = partStartLBA;
    vol->bytesPerSector = bpb->bytesPerSector;
    vol->sectorsPerCluster = bpb->sectorsPerCluster;
    vol->clusterSize = vol->bytesPerSector * vol->sectorsPerCluster;
    vol->reservedSectors = bpb->reservedSectors;
    vol->numFATs = bpb->numFATs;
    vol->rootEntryCount = bpb->rootEntryCount;
    vol->fatSizeSectors = (bpb->fatSize16 != 0) ? bpb->fatSize16 : bpb->fatSize32;
    vol->rootDirSectors = ((vol->rootEntryCount * 32) + (vol->bytesPerSector - 1)) / vol->bytesPerSector;
    vol->fatStartLBA = vol->reservedSectors;
    vol->rootDirStartLBA = vol->fatStartLBA + vol->numFATs * vol->fatSizeSectors;
    vol->dataStartLBA = vol->rootDirStartLBA + vol->rootDirSectors;

    DWORD totSec = (bpb->totalSectors16 != 0) ? bpb->totalSectors16 : bpb->totalSectors32;
    if (totSec == 0) totSec = (DWORD)sectorCount;
    DWORD dataSecs = (totSec > vol->dataStartLBA) ? (totSec - vol->dataStartLBA) : 0;
    vol->totalClusters = dataSecs / vol->sectorsPerCluster;
    vol->isFAT32 = (vol->totalClusters >= 65525 || bpb->fatSize16 == 0);
    vol->rootCluster = vol->isFAT32 ? bpb->rootCluster : 0;
    vol->nextAllocCluster = 2;
    vol->fsInfoSector = vol->isFAT32 ? bpb->fsInfo : 0;

    // Extract volume label
    const char* rawLabel = vol->isFAT32 ? bpb->volumeLabel : (const char*)(sec + 43);
    int k;
    for (k = 0; k < 11; k++)
        vol->label[k] = rawLabel[k];
    vol->label[11] = '\0';
    for (k = 10; k >= 0 && vol->label[k] == ' '; k--)
        vol->label[k] = '\0';
    if (vol->label[0] == '\0')
        sprintf(vol->label, vol->isFAT32 ? "FAT32" : "FAT16");

    FreeMemory(sec);
    return (vol->totalClusters >= 4085);
}

// =============================================================================
// Directory Scan (supports FAT16 fixed root + FAT32 cluster chains + LFN)
// =============================================================================
typedef struct
{
    char  name[VFS_MAX_NAME];
    BOOL  isDir;
    DWORD firstCluster;
    DWORD fileSize;
    QWORD sfnSectorLBA;
    DWORD sfnSlotIdx;
    int   lfnCount;
    DWORD writeTime;
    QWORD lfnSectorLBA[FAT_MAX_LFN_SLOTS];   // the LFN slots can start in an earlier sector
    DWORD lfnSlotIdx[FAT_MAX_LFN_SLOTS];
} FAT_ITEM;

/**
 *  긴 이름 칸 하나의 13글자를 제자리에 넣기
 *
 *  입력   : lfn (const FAT_LFN_ENT*) - 긴 이름 칸
 *           lfnWBuf (WORD*) - 모으는 중인 긴 이름
 *           maxW (int) - lfnWBuf의 칸 수
 *  출력   : lfnWBuf (WORD*) - 모으는 중인 긴 이름
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → FATVFS_DeleteFile() → fat_scan_dir() → fat_extract_lfn_part()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → FATVFS_WriteCommit() → fat_scan_dir() → fat_extract_lfn_part()
 *  호출하는 곳 : fat_scan_dir()
 */
static void fat_extract_lfn_part(const FAT_LFN_ENT* lfn, WORD* lfnWBuf, int maxW)
{
    // [비트] 아래 6비트가 몇 번째 조각인지 나타낸다 (1부터)
    int seq = (lfn->ord & 0x3F) - 1;
    if (seq < 0 || seq * 13 >= maxW - 1)
        return;
    int base = seq * 13;
    WORD chars[13];
    int i;
    for (i = 0; i < 5; i++) chars[i] = lfn->name1[i];
    for (i = 0; i < 6; i++) chars[5 + i] = lfn->name2[i];
    for (i = 0; i < 2; i++) chars[11 + i] = lfn->name3[i];

    for (i = 0; i < 13 && base + i < maxW - 1; i++)
    {
        if (chars[i] == 0x0000 || chars[i] == 0xFFFF)
        {
            lfnWBuf[base + i] = 0x0000;
            break;
        }
        lfnWBuf[base + i] = chars[i];
    }
}

/**
 *  폴더의 항목을 차례로 보기 (이름 찾기나 목록 만들기)
 *
 *  입력   : vol (FAT_VOLUME*) - FAT 볼륨
 *           dirCluster (DWORD) - 폴더의 첫 클러스터 (0 = FAT16의 뿌리 폴더)
 *           findName (const char*) - 찾을 이름. NULL이면 목록을 만든다
 *           maxEntries (int) - outEntries의 칸 수
 *  출력   : foundItem (FAT_ITEM*) - 찾은 항목
 *           outEntries (VFS_DIRENTRY*) - 파일 목록
 *  반환   : int - 찾기: 있으면 1, 없으면 0. 목록: 파일 수. 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → FATVFS_DeleteFile() → fat_scan_dir()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterClose() → FATVFS_WriteCommit() → fat_scan_dir()
 *  호출하는 곳 : fat_resolve_path(), FATVFS_ListDir(), FATVFS_DeleteFile(), FATVFS_WriteCommit(), FATVFS_DeleteDir(), FATVFS_Rename()
 *  호출하는 함수 : AllocateMemory(), memset(), fat_is_eoc(), fat_cluster_lba(), fat_get_entry(), fat_read_dir_sector(), DebugLog_Write(), FreeMemory(), fat_extract_lfn_part(), fat_utf16_to_utf8() 외 5개
 */
static int fat_scan_dir(FAT_VOLUME* vol, DWORD dirCluster,
                        const char* findName, FAT_ITEM* foundItem,
                        VFS_DIRENTRY* outEntries, int maxEntries)
{
    BYTE* sec = (BYTE*)AllocateMemory(vol->bytesPerSector);
    if (!sec) return -1;

    int count = 0;
    WORD lfnWBuf[VFS_MAX_NAME];
    BOOL hasLFN = FALSE;
    int lfnCount = 0;
    QWORD lfnLBA[FAT_MAX_LFN_SLOTS];
    DWORD lfnSlot[FAT_MAX_LFN_SLOTS];
    memset(lfnWBuf, 0, sizeof(lfnWBuf));

    BOOL fixedRoot = (!vol->isFAT32 && dirCluster == 0);
    DWORD curCluster = dirCluster;
    DWORD secInClus = 0;
    DWORD rootSecIdx = 0;
    int guard = 0;

    while (guard < FAT_MAX_DIR_SECTORS)
    {
        QWORD lba;
        if (fixedRoot)
        {
            if (rootSecIdx >= vol->rootDirSectors)
                break;
            lba = vol->partStartLBA + vol->rootDirStartLBA + rootSecIdx;
            rootSecIdx++;
        }
        else
        {
            if (curCluster < 2 || curCluster >= vol->totalClusters + 2 || fat_is_eoc(vol, curCluster))
                break;
            lba = fat_cluster_lba(vol, curCluster) + secInClus;
            secInClus++;
            if (secInClus >= vol->sectorsPerCluster)
            {
                secInClus = 0;
                curCluster = fat_get_entry(vol, curCluster);
            }
        }
        guard++;

        if (!fat_read_dir_sector(vol, lba, sec))
        {
            DebugLog_Write("FAT", "DIR_READ_FAIL dirCl=%u curCl=%u lba=%lu guard=%d",
                           dirCluster, curCluster, lba, guard);
            vol->scanError = TRUE;
            if (guard == 1 && !findName)
            {
                FreeMemory(sec);
                return -1;
            }
            break;
        }

        DWORD slots = vol->bytesPerSector / 32;
        DWORD s;
        for (s = 0; s < slots; s++)
        {
            const FAT_DIR_ENT* ent = (const FAT_DIR_ENT*)(sec + s * 32);
            BYTE firstByte = (BYTE)ent->name[0];

            if (firstByte == 0x00)
            {
                FreeMemory(sec);
                return count;
            }
            if (firstByte == 0xE5)
            {
                hasLFN = FALSE;
                lfnCount = 0;
                memset(lfnWBuf, 0, sizeof(lfnWBuf));
                continue;
            }
            if (ent->attr == FAT_ATTR_LFN)
            {
                const FAT_LFN_ENT* lfn = (const FAT_LFN_ENT*)ent;
                // [비트] 비트 6이 1이면 긴 이름의 마지막 조각이고, 디스크에는 이 칸이 맨 먼저 나온다
                if (lfn->ord & 0x40)
                {
                    memset(lfnWBuf, 0, sizeof(lfnWBuf));
                    lfnCount = 0;
                }
                fat_extract_lfn_part(lfn, lfnWBuf, VFS_MAX_NAME);
                hasLFN = TRUE;
                if (lfnCount < FAT_MAX_LFN_SLOTS)
                {
                    lfnLBA[lfnCount] = lba;
                    lfnSlot[lfnCount] = s;
                    lfnCount++;
                }
                continue;
            }
            // [비트] 볼륨 이름 칸은 파일이 아니므로 건너뛴다
            if (ent->attr & FAT_ATTR_VOLUME_ID)
            {
                hasLFN = FALSE;
                lfnCount = 0;
                continue;
            }

            char nm[VFS_MAX_NAME];
            if (hasLFN && lfnWBuf[0] != 0)
                fat_utf16_to_utf8(lfnWBuf, VFS_MAX_NAME - 1, nm, sizeof(nm));
            else
            {
                // Windows keeps "report.txt" as a short name, with a mark for small letters in each part
                char sfn[11];
                int k;
                for (k = 0; k < 11; k++)
                    // [비트] Windows는 이름(비트 3)이나 확장자(비트 4)가 모두 소문자였으면 이 비트에 적어 둔다
                    sfn[k] = (ent->name[k] >= 'A' && ent->name[k] <= 'Z' && (ent->ntRes & (k < 8 ? 0x08 : 0x10)))
                             ? (char)(ent->name[k] + 32) : ent->name[k];
                fat_sfn_to_str(sfn, nm);
            }

            int curLfnCount = hasLFN ? lfnCount : 0;
            hasLFN = FALSE;
            lfnCount = 0;
            memset(lfnWBuf, 0, sizeof(lfnWBuf));

            if ((nm[0] == '.' && nm[1] == '\0') || (nm[0] == '.' && nm[1] == '.' && nm[2] == '\0'))
                continue;

            // [비트] 첫 클러스터 번호는 위 16비트와 아래 16비트로 나뉘어 있다
            DWORD fClus = ((DWORD)ent->fstClusHI << 16) | ent->fstClusLO;
            // [비트] 폴더 표시 비트
            BOOL isDir = ((ent->attr & FAT_ATTR_DIRECTORY) != 0);

            if (findName)
            {
                if (fat_stricmp(nm, findName) == 0)
                {
                    if (foundItem)
                    {
                        memset(foundItem, 0, sizeof(*foundItem));
                        memcpy(foundItem->name, nm, strlen(nm) + 1);
                        foundItem->isDir = isDir;
                        foundItem->firstCluster = fClus;
                        foundItem->fileSize = ent->fileSize;
                        // [비트] 위 16비트 = 날짜, 아래 16비트 = 시각
                        foundItem->writeTime = (DWORD)ent->wrtDate << 16 | ent->wrtTime;
                        foundItem->sfnSectorLBA = lba;
                        foundItem->sfnSlotIdx = s;
                        foundItem->lfnCount = curLfnCount;
                        memcpy(foundItem->lfnSectorLBA, lfnLBA, curLfnCount * sizeof(lfnLBA[0]));
                        memcpy(foundItem->lfnSlotIdx, lfnSlot, curLfnCount * sizeof(lfnSlot[0]));
                    }
                    FreeMemory(sec);
                    return 1;
                }
            }
            else if (outEntries && count < maxEntries)
            {
                memset(&outEntries[count], 0, sizeof(VFS_DIRENTRY));
                memcpy(outEntries[count].name, nm, strlen(nm) + 1);
                outEntries[count].isDir = isDir;
                outEntries[count].size = isDir ? 0 : ent->fileSize;
                // [비트] 위 16비트 = 날짜, 아래 16비트 = 시각
                outEntries[count].mtime = VFS_FromDosTime((DWORD)ent->wrtDate << 16 | ent->wrtTime);
                count++;
                if (count >= maxEntries)
                {
                    FreeMemory(sec);
                    return count;
                }
            }
        }
    }

    if (guard >= FAT_MAX_DIR_SECTORS)
    {
        DebugLog_Write("FAT", "DIR_GUARD_HIT dirCl=%u curCl=%u cnt=%d", dirCluster, curCluster, count);
    }

    FreeMemory(sec);
    return count;
}

/**
 *  경로의 파일이나 폴더 찾기
 *
 *  입력   : vol (FAT_VOLUME*) - FAT 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *  출력   : outItem (FAT_ITEM*) - 찾은 항목
 *  반환   : BOOL - 있으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_GetFileSectorMap() → FATVFS_GetFileSectorMap() → fat_resolve_path()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → FATVFS_ReadFileAt() → fat_resolve_path()
 *  호출하는 곳 : fat_split_parent(), FATVFS_ListDir(), FATVFS_ReadFileAt(), FATVFS_UpdateBegin(), FATVFS_CreateDir(), FATVFS_Stat(), FATVFS_GetFileSectorMap()
 *  호출하는 함수 : memset(), fat_scan_dir()
 */
static BOOL fat_resolve_path(FAT_VOLUME* vol, const char* relPath, FAT_ITEM* outItem)
{
    memset(outItem, 0, sizeof(*outItem));
    outItem->isDir = TRUE;
    outItem->firstCluster = vol->isFAT32 ? vol->rootCluster : 0;

    const char* p = relPath;
    while (*p == '/' || *p == '\\') p++;
    if (*p == '\0')
        return TRUE;

    while (*p)
    {
        char comp[VFS_MAX_NAME];
        int ci = 0;
        while (*p && *p != '/' && *p != '\\' && ci < VFS_MAX_NAME - 1)
            comp[ci++] = *p++;
        comp[ci] = '\0';
        while (*p == '/' || *p == '\\') p++;
        if (comp[0] == '\0' || (comp[0] == '.' && comp[1] == '\0'))
            continue;

        FAT_ITEM next;
        if (fat_scan_dir(vol, outItem->firstCluster, comp, &next, NULL, 0) != 1)
            return FALSE;
        *outItem = next;
        if (*p && !outItem->isDir)
            return FALSE;
    }
    return TRUE;
}

/**
 *  경로를 위 폴더와 마지막 이름으로 나누기
 *
 *  입력   : vol (FAT_VOLUME*) - FAT 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *  출력   : outParentCluster (DWORD*) - 위 폴더의 첫 클러스터
 *           outLeaf (char*) - 마지막 이름
 *  반환   : BOOL - 위 폴더가 있으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → FATVFS_DeleteFile() → fat_split_parent()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterClose() → FATVFS_WriteCommit() → fat_split_parent()
 *  호출하는 곳 : FATVFS_DeleteFile(), FATVFS_WriteCommit(), FATVFS_CreateDir(), FATVFS_DeleteDir(), FATVFS_Rename()
 *  호출하는 함수 : memcpy(), fat_resolve_path()
 */
static BOOL fat_split_parent(FAT_VOLUME* vol, const char* relPath, DWORD* outParentCluster, char* outLeaf)
{
    char clean[VFS_MAX_PATH];
    int len = 0;
    const char* p = relPath;
    while (*p == '/' || *p == '\\') p++;
    while (*p && len < VFS_MAX_PATH - 1)
        clean[len++] = *p++;
    while (len > 0 && (clean[len - 1] == '/' || clean[len - 1] == '\\'))
        len--;
    clean[len] = '\0';
    if (len == 0) return FALSE;

    int lastSlash = -1, i;
    for (i = 0; i < len; i++)
    {
        if (clean[i] == '/' || clean[i] == '\\')
            lastSlash = i;
    }

    if (lastSlash < 0)
    {
        *outParentCluster = vol->isFAT32 ? vol->rootCluster : 0;
        memcpy(outLeaf, clean, len + 1);
        return TRUE;
    }

    clean[lastSlash] = '\0';
    memcpy(outLeaf, clean + lastSlash + 1, len - lastSlash);
    FAT_ITEM parent;
    if (!fat_resolve_path(vol, clean, &parent) || !parent.isDir)
        return FALSE;
    *outParentCluster = parent.firstCluster;
    return TRUE;
}

/**
 *  폴더 안의 파일 목록 읽기
 *
 *  입력   : vol (FAT_VOLUME*) - FAT 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *           maxEntries (int) - entries의 칸 수
 *  출력   : entries (VFS_DIRENTRY*) - 파일 목록
 *  반환   : int - 파일 수, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_ListDir() → VFS_ListDir() → FATVFS_ListDir()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] VfsListDirCmd() → VFS_ListDirAll() → VFS_ListDir() → FATVFS_ListDir()
 *  호출하는 곳 : VFS_ListDir()
 *  호출하는 함수 : fat_resolve_path(), fat_scan_dir()
 */
int FATVFS_ListDir(FAT_VOLUME* vol, const char* relPath, VFS_DIRENTRY* entries, int maxEntries)
{
    FAT_ITEM dir;
    if (!fat_resolve_path(vol, relPath, &dir) || !dir.isDir)
        return -1;
    vol->scanError = FALSE;
    return fat_scan_dir(vol, dir.firstCluster, NULL, NULL, entries, maxEntries);
}

/**
 *  파일의 중간부터 읽기
 *
 *  기능   : 이어진 클러스터는 한 번에 읽는다. 지난번에 읽은 곳을 기억해 두어 이어 읽을 때 사슬을 처음부터 따라가지 않는다
 *  입력   : vol (FAT_VOLUME*) - FAT 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *           offset (QWORD) - 시작 위치
 *           maxLen (QWORD) - 읽을 바이트 수
 *  출력   : buf (void*) - 읽은 데이터
 *           outRead (QWORD*) - 실제로 읽은 바이트 수
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → FATVFS_ReadFileAt()
 *           또는 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetFileVersionInfoSizeA() → ver_load() → VFS_ReadFileAt() → FATVFS_ReadFileAt()
 *  호출하는 곳 : FATVFS_ReadFile(), VFS_ReadFileAt(), VFS_UpdaterWriteAt()
 *  호출하는 함수 : fat_resolve_path(), AllocateMemory(), FreeMemory(), fat_is_eoc(), BlockDev_Read(), fat_cluster_lba(), memcpy()
 */
BOOL FATVFS_ReadFileAt(FAT_VOLUME* vol, const char* relPath, QWORD offset, void* buf, QWORD maxLen, QWORD* outRead)
{
    if (outRead) *outRead = 0;
    FAT_ITEM item;
    if (!fat_resolve_path(vol, relPath, &item) || item.isDir)
        return FALSE;

    if (offset >= item.fileSize)
        return TRUE;

    QWORD avail = item.fileSize - offset;
    QWORD toRead = (avail < maxLen) ? avail : maxLen;
    if (toRead == 0)
        return TRUE;

    DWORD maxRunClusters = 32768U / vol->clusterSize;
    if (maxRunClusters < 1) maxRunClusters = 1;
    BYTE* runBuf = (BYTE*)AllocateMemory((size_t)maxRunClusters * vol->clusterSize);
    BYTE* fatSec = (BYTE*)AllocateMemory(vol->bytesPerSector);
    if (!runBuf || !fatSec)
    {
        if (runBuf) FreeMemory(runBuf);
        if (fatSec) FreeMemory(fatSec);
        return FALSE;
    }

    DWORD entriesPerSec = vol->isFAT32 ? (vol->bytesPerSector / 4) : (vol->bytesPerSector / 2);
    DWORD cachedFatSec = 0xFFFFFFFFU;
    BYTE* out = (BYTE*)buf;
    QWORD remaining = toRead;
    DWORD cur = item.firstCluster;

    // Skip clusters prior to offset
    QWORD skipClusters = offset / vol->clusterSize;
    DWORD offInCl = (DWORD)(offset % vol->clusterSize);
    // Reading on where the last call stopped: no need to follow the chain from the start again
    if (vol->seqFirst >= 2 && vol->seqFirst == item.firstCluster && vol->seqIndex <= skipClusters)
    {
        cur = vol->seqCluster;
        skipClusters -= vol->seqIndex;
    }
    while (skipClusters > 0 && cur >= 2 && cur < vol->totalClusters + 2 && !fat_is_eoc(vol, cur))
    {
        DWORD secOff = cur / entriesPerSec;
        DWORD inSecIdx = cur % entriesPerSec;
        if (secOff >= vol->fatSizeSectors) { cur = 0x0FFFFFFFU; break; }
        if (secOff != cachedFatSec)
        {
            if (!BlockDev_Read(vol->dev, vol->partStartLBA + vol->fatStartLBA + secOff, 1, fatSec))
            {
                FreeMemory(fatSec);
                FreeMemory(runBuf);
                return FALSE;
            }
            cachedFatSec = secOff;
        }
        // [비트] FAT32는 아래 28비트가 다음 클러스터 번호다
        cur = vol->isFAT32 ? ((*(const DWORD*)(fatSec + inSecIdx * 4)) & 0x0FFFFFFFU)
                           : (DWORD)(*(const WORD*)(fatSec + inSecIdx * 2));
        skipClusters--;
    }

    // Handle unaligned partial starting cluster
    if (offInCl > 0 && remaining > 0 && cur >= 2 && cur < vol->totalClusters + 2 && !fat_is_eoc(vol, cur))
    {
        if (!BlockDev_Read(vol->dev, fat_cluster_lba(vol, cur), vol->sectorsPerCluster, runBuf))
        {
            FreeMemory(fatSec);
            FreeMemory(runBuf);
            return FALSE;
        }
        DWORD clAvail = vol->clusterSize - offInCl;
        DWORD chunk = (remaining < clAvail) ? (DWORD)remaining : clAvail;
        memcpy(out, runBuf + offInCl, chunk);
        out += chunk;
        remaining -= chunk;

        DWORD secOff = cur / entriesPerSec;
        DWORD inSecIdx = cur % entriesPerSec;
        if (secOff >= vol->fatSizeSectors)
        {
            cur = 0x0FFFFFFFU;
        }
        else
        {
            if (secOff != cachedFatSec)
            {
                if (!BlockDev_Read(vol->dev, vol->partStartLBA + vol->fatStartLBA + secOff, 1, fatSec))
                {
                    FreeMemory(fatSec);
                    FreeMemory(runBuf);
                    return FALSE;
                }
                cachedFatSec = secOff;
            }
            // [비트] FAT32는 아래 28비트가 다음 클러스터 번호다
            cur = vol->isFAT32 ? ((*(const DWORD*)(fatSec + inSecIdx * 4)) & 0x0FFFFFFFU)
                               : (DWORD)(*(const WORD*)(fatSec + inSecIdx * 2));
        }
    }

    while (remaining > 0 && cur >= 2 && cur < vol->totalClusters + 2 && !fat_is_eoc(vol, cur))
    {
        DWORD runStart = cur;
        DWORD runClusters = 0;
        DWORD maxNeeded = (DWORD)((remaining + vol->clusterSize - 1) / vol->clusterSize);
        if (maxNeeded > maxRunClusters) maxNeeded = maxRunClusters;

        while (runClusters < maxNeeded && cur >= 2 && cur < vol->totalClusters + 2 && !fat_is_eoc(vol, cur))
        {
            if (runClusters > 0 && cur != runStart + runClusters)
                break;
            runClusters++;
            DWORD secOff = cur / entriesPerSec;
            DWORD inSecIdx = cur % entriesPerSec;
            if (secOff >= vol->fatSizeSectors)
            {
                cur = 0x0FFFFFFFU;
                break;
            }
            if (secOff != cachedFatSec)
            {
                if (!BlockDev_Read(vol->dev, vol->partStartLBA + vol->fatStartLBA + secOff, 1, fatSec))
                {
                    FreeMemory(fatSec);
                    FreeMemory(runBuf);
                    return FALSE;
                }
                cachedFatSec = secOff;
            }
            // [비트] FAT32는 아래 28비트가 다음 클러스터 번호다
            cur = vol->isFAT32 ? ((*(const DWORD*)(fatSec + inSecIdx * 4)) & 0x0FFFFFFFU)
                               : (DWORD)(*(const WORD*)(fatSec + inSecIdx * 2));
        }

        if (!BlockDev_Read(vol->dev, fat_cluster_lba(vol, runStart), runClusters * vol->sectorsPerCluster, runBuf))
        {
            FreeMemory(fatSec);
            FreeMemory(runBuf);
            return FALSE;
        }
        QWORD runBytes = (QWORD)runClusters * vol->clusterSize;
        DWORD chunk = (remaining < runBytes) ? (DWORD)remaining : (DWORD)runBytes;
        memcpy(out, runBuf, chunk);
        out += chunk;
        remaining -= chunk;
    }

    FreeMemory(fatSec);
    FreeMemory(runBuf);
    if (outRead) *outRead = toRead - remaining;
    if (remaining == 0 && (offset + toRead) % vol->clusterSize == 0 && cur >= 2 && !fat_is_eoc(vol, cur))
    {
        vol->seqFirst = item.firstCluster;
        vol->seqIndex = (offset + toRead) / vol->clusterSize;
        vol->seqCluster = cur;
    }
    return (remaining == 0);
}

/**
 *  파일을 처음부터 읽기
 *
 *  입력   : vol (FAT_VOLUME*) - FAT 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *           maxLen (QWORD) - buf의 크기
 *  출력   : buf (void*) - 읽은 데이터
 *           outRead (QWORD*) - 실제로 읽은 바이트 수
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : FATVFS_ReadFileAt()
 */
BOOL FATVFS_ReadFile(FAT_VOLUME* vol, const char* relPath, void* buf, QWORD maxLen, QWORD* outRead)
{
    return FATVFS_ReadFileAt(vol, relPath, 0, buf, maxLen, outRead);
}

/**
 *  폴더에서 항목 지우기
 *
 *  기능   : 짧은 이름 칸과 딸린 긴 이름 칸의 첫 바이트를 모두 0xE5(지워짐)로 바꾼다
 *  입력   : vol (FAT_VOLUME*) - FAT 볼륨
 *           item (const FAT_ITEM*) - 폴더에서 찾은 항목
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → FATVFS_DeleteFile() → fat_remove_entry()
 *           또는 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen() → AMD_SI_App_Open() → app_start() → AMD_SI_3D_Flag() → VFS_DeleteFile() → FATVFS_DeleteFile() → fat_remove_entry()
 *  호출하는 곳 : FATVFS_DeleteFile(), FATVFS_DeleteDir(), FATVFS_Rename()
 *  호출하는 함수 : AllocateMemory(), fat_dev_write(), BlockDev_Read(), FreeMemory()
 */
static BOOL fat_remove_entry(FAT_VOLUME* vol, const FAT_ITEM* item)
{
    BYTE* sec = (BYTE*)AllocateMemory(vol->bytesPerSector);
    if (!sec) return FALSE;
    QWORD loaded = 0;
    BOOL ok = TRUE;
    int k;
    // SFN first: without it the LFN slots are only leftovers
    for (k = -1; k < item->lfnCount && ok; k++)
    {
        QWORD lba  = (k < 0) ? item->sfnSectorLBA : item->lfnSectorLBA[k];
        DWORD slot = (k < 0) ? item->sfnSlotIdx : item->lfnSlotIdx[k];
        if (lba != loaded)
        {
            if (loaded && !fat_dev_write(vol, loaded, 1, sec)) ok = FALSE;
            if (ok && !BlockDev_Read(vol->dev, lba, 1, sec)) ok = FALSE;
            loaded = ok ? lba : 0;
            if (!ok) break;
        }
        sec[slot * 32] = 0xE5;
    }
    if (ok && loaded) ok = fat_dev_write(vol, loaded, 1, sec);
    FreeMemory(sec);
    return ok;
}

/**
 *  파일 지우기
 *
 *  입력   : vol (FAT_VOLUME*) - FAT 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → FATVFS_DeleteFile()
 *           또는 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen() → AMD_SI_App_Open() → app_start() → AMD_SI_3D_Flag() → VFS_DeleteFile() → FATVFS_DeleteFile()
 *  호출하는 곳 : VFS_DeleteFile()
 *  호출하는 함수 : fat_split_parent(), fat_scan_dir(), fat_remove_entry(), fat_free_chain()
 */
BOOL FATVFS_DeleteFile(FAT_VOLUME* vol, const char* relPath)
{
    DWORD parentClus = 0;
    char leaf[VFS_MAX_NAME];
    if (!fat_split_parent(vol, relPath, &parentClus, leaf))
        return FALSE;

    FAT_ITEM item;
    if (fat_scan_dir(vol, parentClus, leaf, &item, NULL, 0) != 1 || item.isDir)
        return FALSE;

    // The entry goes first: a failure in between only leaves unused clusters behind
    if (!fat_remove_entry(vol, &item))
        return FALSE;
    if (item.firstCluster >= 2)
        fat_free_chain(vol, item.firstCluster);
    return TRUE;
}

/**
 *  폴더의 끝 표시를 뒤로 옮기기
 *
 *  기능   : 첫 바이트가 0x00인 칸은 폴더의 끝을 뜻한다. 새 항목을 뒤 섹터에 넣으려면 이 섹터의 남은 칸을 0xE5(지워짐)로 바꾸어야 새 항목이 보인다
 *  입력   : vol (FAT_VOLUME*) - FAT 볼륨
 *           lba (QWORD) - 디스크의 섹터 번호
 *           sec (BYTE*) - 섹터 내용
 *  출력   : sec (BYTE*) - 섹터 내용
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → FATVFS_CreateDir() → fat_add_entry() → fat_move_dir_end()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → FATVFS_WriteCommit() → fat_add_entry() → fat_move_dir_end()
 *  호출하는 곳 : fat_add_entry()
 *  호출하는 함수 : fat_dev_write()
 */
static BOOL fat_move_dir_end(FAT_VOLUME* vol, QWORD lba, BYTE* sec)
{
    BOOL changed = FALSE;
    for (DWORD s = 0; s < vol->bytesPerSector / 32; s++)
    {
        if (sec[s * 32] != 0x00) continue;
        sec[s * 32] = 0xE5;
        changed = TRUE;
    }
    return changed ? fat_dev_write(vol, lba, 1, sec) : TRUE;
}

typedef struct
{
    BOOL  fixedRoot;
    DWORD cluster;
    DWORD lastCluster;
    DWORD secInClus;
    DWORD rootSecIdx;
    int   guard;
} FAT_DIR_ITER;

/**
 *  폴더의 섹터를 차례로 볼 준비
 *
 *  입력   : vol (const FAT_VOLUME*) - FAT 볼륨
 *           dirCluster (DWORD) - 폴더의 첫 클러스터 (0 = FAT16의 뿌리 폴더)
 *  출력   : it (FAT_DIR_ITER*) - 지금 위치
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → FATVFS_CreateDir() → fat_add_entry() → fat_dir_begin()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → FATVFS_WriteCommit() → fat_add_entry() → fat_dir_begin()
 *  호출하는 곳 : fat_unique_sfn(), fat_add_entry()
 *  호출하는 함수 : memset()
 */
static void fat_dir_begin(const FAT_VOLUME* vol, DWORD dirCluster, FAT_DIR_ITER* it)
{
    memset(it, 0, sizeof(*it));
    it->fixedRoot = (!vol->isFAT32 && dirCluster == 0);
    it->cluster = it->lastCluster = dirCluster;
}

/**
 *  폴더의 다음 섹터
 *
 *  입력   : vol (const FAT_VOLUME*) - FAT 볼륨
 *           it (FAT_DIR_ITER*) - 지금 위치
 *  출력   : it (FAT_DIR_ITER*) - 지금 위치
 *  반환   : QWORD - 디스크의 섹터 번호, 끝이면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → FATVFS_CreateDir() → fat_add_entry() → fat_dir_next()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → FATVFS_WriteCommit() → fat_add_entry() → fat_dir_next()
 *  호출하는 곳 : fat_unique_sfn(), fat_add_entry()
 *  호출하는 함수 : fat_is_eoc(), fat_cluster_lba(), fat_get_entry()
 */
static QWORD fat_dir_next(const FAT_VOLUME* vol, FAT_DIR_ITER* it)
{
    if (it->guard >= FAT_MAX_DIR_SECTORS) return 0;
    if (it->fixedRoot)
    {
        if (it->rootSecIdx >= vol->rootDirSectors) return 0;
        it->guard++;
        return vol->partStartLBA + vol->rootDirStartLBA + it->rootSecIdx++;
    }
    if (it->cluster < 2 || it->cluster >= vol->totalClusters + 2 || fat_is_eoc(vol, it->cluster)) return 0;
    it->lastCluster = it->cluster;
    QWORD lba = fat_cluster_lba(vol, it->cluster) + it->secInClus++;
    if (it->secInClus >= vol->sectorsPerCluster)
    {
        it->secInClus = 0;
        it->cluster = fat_get_entry(vol, it->cluster);
    }
    it->guard++;
    return lba;
}

/**
 *  16진수 글자를 값으로
 *
 *  입력   : c (char) - 글자 (0~9, A~F)
 *  반환   : int - 0~15, 아니면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → FATVFS_CreateDir() → fat_add_entry() → fat_unique_sfn() → fat_hex_value()
 *           또는 부트로더 → START → Main() → … → VFS_WriterClose() → FATVFS_WriteCommit() → fat_add_entry() → fat_unique_sfn() → fat_hex_value()
 *  호출하는 곳 : fat_unique_sfn()
 */
static int fat_hex_value(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/**
 *  짧은 이름 뒤에 "~"와 16진수 붙이기
 *
 *  입력   : sfn (char[11]) - 짧은 이름
 *           p (int) - "~"를 넣을 자리
 *           value (DWORD) - 붙일 값
 *           digits (int) - 16진수의 자릿수
 *  출력   : sfn (char[11]) - 짧은 이름
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → FATVFS_CreateDir() → fat_add_entry() → fat_unique_sfn() → fat_put_tail()
 *           또는 부트로더 → START → Main() → … → VFS_WriterClose() → FATVFS_WriteCommit() → fat_add_entry() → fat_unique_sfn() → fat_put_tail()
 *  호출하는 곳 : fat_unique_sfn()
 */
static void fat_put_tail(char sfn[11], int p, DWORD value, int digits)
{
    static const char hex[] = "0123456789ABCDEF";
    int i;
    for (i = p; i < 8; i++) sfn[i] = ' ';
    sfn[p] = '~';
    for (i = 0; i < digits; i++)
        // [비트] 맨 위 자리부터 4비트씩 꺼내 한 글자로 만든다
        sfn[p + 1 + i] = hex[(value >> ((digits - 1 - i) * 4)) & 0x0F];
}

/**
 *  폴더 안에서 겹치지 않는 짧은 이름 정하기
 *
 *  기능   : 같은 짧은 이름이 두 개 있으면 안 되므로 "~XX", 모자라면 "~XXXX"에서 빈 번호를 고른다
 *  입력   : vol (FAT_VOLUME*) - FAT 볼륨
 *           parentClus (DWORD) - 위 폴더의 첫 클러스터 (0 = FAT16의 뿌리 폴더)
 *           sfn (char[11]) - 짧은 이름
 *           needsLFN (BOOL*) - 이름이 바뀌었으면 TRUE로 바뀐다
 *  출력   : sfn (char[11]) - 짧은 이름
 *           needsLFN (BOOL*) - 이름이 바뀌었으면 TRUE로 바뀐다
 *  반환   : BOOL - 정했으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → FATVFS_CreateDir() → fat_add_entry() → fat_unique_sfn()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → FATVFS_WriteCommit() → fat_add_entry() → fat_unique_sfn()
 *  호출하는 곳 : fat_add_entry()
 *  호출하는 함수 : memcpy(), AllocateMemory(), memset(), fat_dir_begin(), fat_dir_next(), fat_read_dir_sector(), memcmp(), fat_hex_value(), fat_put_tail(), FreeMemory()
 */
static BOOL fat_unique_sfn(FAT_VOLUME* vol, DWORD parentClus, char sfn[11], BOOL* needsLFN)
{
    int digits;
    char base[11];
    memcpy(base, sfn, 11);
    int baseLen = 0;
    if (!*needsLFN)
    {
        while (baseLen < 8 && base[baseLen] != ' ') baseLen++;
    }
    else
    {
        while (baseLen < 8 && base[baseLen] != '~') baseLen++;
    }

    BYTE* used = (BYTE*)AllocateMemory(8192);
    BYTE* sec = (BYTE*)AllocateMemory(vol->bytesPerSector);
    BOOL result = FALSE;
    if (used && sec)
    {
        for (digits = 2; digits <= 4 && !result; digits += 2)
        {
            int p = (baseLen > 7 - digits) ? 7 - digits : baseLen;
            BOOL exactTaken = FALSE;
            memset(used, 0, 8192);

            FAT_DIR_ITER it;
            fat_dir_begin(vol, parentClus, &it);
            QWORD lba;
            BOOL end = FALSE, failed = FALSE;
            while (!end && (lba = fat_dir_next(vol, &it)) != 0)
            {
                if (!fat_read_dir_sector(vol, lba, sec)) { failed = TRUE; break; }
                DWORD s;
                for (s = 0; s < vol->bytesPerSector / 32; s++)
                {
                    const FAT_DIR_ENT* ent = (const FAT_DIR_ENT*)(sec + s * 32);
                    if ((BYTE)ent->name[0] == 0x00) { end = TRUE; break; }
                    if ((BYTE)ent->name[0] == 0xE5 || ent->attr == FAT_ATTR_LFN) continue;
                    if (memcmp(ent->name, base, 11) == 0) exactTaken = TRUE;
                    if (memcmp(ent->name, base, p) != 0 || ent->name[p] != '~' ||
                        memcmp(ent->name + 8, base + 8, 3) != 0)
                        continue;
                    DWORD v = 0;
                    int i;
                    for (i = 0; i < digits; i++)
                    {
                        int h = fat_hex_value(ent->name[p + 1 + i]);
                        if (h < 0) break;
                        // [비트] 16진수 한 글자를 4비트로 이어 붙인다
                        v = (v << 4) | (DWORD)h;
                    }
                    if (i < digits || (p + 1 + digits < 8 && ent->name[p + 1 + digits] != ' ')) continue;
                    // [비트] 쓰고 있는 번호의 비트를 1로 한다
                    used[v >> 3] |= (BYTE)(1U << (v & 7));
                }
            }
            if (failed) break;
            if (!exactTaken) { result = TRUE; break; }   // the name from fat_make_sfn is free

            DWORD limit = (digits == 2) ? 0x100 : 0x10000, v;
            for (v = 0; v < limit; v++)
            {
                // [비트] 비트가 1이면 이미 쓰는 번호다
                if (used[v >> 3] & (1U << (v & 7))) continue;
                fat_put_tail(sfn, p, v, digits);
                *needsLFN = TRUE;
                result = TRUE;
                break;
            }
        }
    }
    if (used) FreeMemory(used);
    if (sec) FreeMemory(sec);
    return result;
}

/**
 *  폴더에 항목 넣기 (긴 이름 칸들과 짧은 이름 칸)
 *
 *  기능   : 이어진 빈 칸을 찾고, 없으면 폴더에 클러스터를 하나 더 붙인다
 *  입력   : vol (FAT_VOLUME*) - FAT 볼륨
 *           parentClus (DWORD) - 위 폴더의 첫 클러스터 (0 = FAT16의 뿌리 폴더)
 *           leaf (const char*) - 마지막 이름
 *           attr (BYTE) - 파일 속성
 *           firstClus (DWORD) - 데이터의 첫 클러스터
 *           fileSize (DWORD) - 파일 크기
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → FATVFS_CreateDir() → fat_add_entry()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterClose() → FATVFS_WriteCommit() → fat_add_entry()
 *  호출하는 곳 : FATVFS_WriteCommit(), FATVFS_CreateDir(), FATVFS_Rename()
 *  호출하는 함수 : fat_make_sfn(), fat_unique_sfn(), fat_utf8_to_utf16(), memset(), fat_lfn_checksum(), memcpy(), VFS_ToDosTime(), VFS_Now(), AllocateMemory(), fat_dir_begin() 외 9개
 */
static BOOL fat_add_entry(FAT_VOLUME* vol, DWORD parentClus, const char* leaf, BYTE attr,
                          DWORD firstClus, DWORD fileSize)
{
    char sfn[11];
    BOOL needsLFN = FALSE;
    fat_make_sfn(leaf, sfn, &needsLFN);
    if (!fat_unique_sfn(vol, parentClus, sfn, &needsLFN))
        return FALSE;

    WORD wLeaf[VFS_MAX_NAME];
    int nameLen = fat_utf8_to_utf16(leaf, wLeaf, VFS_MAX_NAME - 1);
    if (nameLen > 255) return FALSE;
    int lfnCount = needsLFN ? ((nameLen + 12) / 13) : 0;
    int totalSlots = lfnCount + 1;
    if ((DWORD)totalSlots * 32 > vol->clusterSize) return FALSE;

    BYTE entBuf[32 * (FAT_MAX_LFN_SLOTS + 1)];
    memset(entBuf, 0, sizeof(entBuf));
    BYTE chk = fat_lfn_checksum(sfn);

    int i;
    for (i = 0; i < lfnCount; i++)
    {
        int seq = lfnCount - i; // descending order: N|0x40, N-1, ..., 1
        FAT_LFN_ENT* lfn = (FAT_LFN_ENT*)(entBuf + i * 32);
        // [비트] 조각 번호. 맨 처음 적는 칸(마지막 조각)에는 비트 6을 켠다
        lfn->ord = (BYTE)(seq | ((i == 0) ? 0x40 : 0));
        lfn->attr = FAT_ATTR_LFN;
        lfn->type = 0;
        lfn->chksum = chk;
        lfn->fstClusLO = 0;

        int base = (seq - 1) * 13;
        WORD w[13];
        int k;
        for (k = 0; k < 13; k++)
        {
            int idx = base + k;
            if (idx < nameLen) w[k] = wLeaf[idx];
            else if (idx == nameLen) w[k] = 0x0000;
            else w[k] = 0xFFFF;
        }
        for (k = 0; k < 5; k++) lfn->name1[k] = w[k];
        for (k = 0; k < 6; k++) lfn->name2[k] = w[5 + k];
        for (k = 0; k < 2; k++) lfn->name3[k] = w[11 + k];
    }

    FAT_DIR_ENT* de = (FAT_DIR_ENT*)(entBuf + lfnCount * 32);
    memcpy(de->name, sfn, 11);
    de->attr = attr;
    // [비트] 첫 클러스터 번호의 위 16비트
    de->fstClusHI = (WORD)(firstClus >> 16);
    // [비트] 첫 클러스터 번호의 아래 16비트
    de->fstClusLO = (WORD)(firstClus & 0xFFFF);
    de->fileSize = fileSize;
    DWORD now = VFS_ToDosTime(VFS_Now());
    // [비트] 위 16비트가 날짜다
    de->crtDate = de->wrtDate = de->lstAccDate = (WORD)(now >> 16);
    de->crtTime = de->wrtTime = (WORD)now;

    // Find totalSlots consecutive free slots in a single sector of the directory
    BYTE* sec = (BYTE*)AllocateMemory(vol->bytesPerSector);
    if (!sec) return FALSE;

    FAT_DIR_ITER it;
    fat_dir_begin(vol, parentClus, &it);
    QWORD lba;
    while ((lba = fat_dir_next(vol, &it)) != 0)
    {
        if (!fat_read_dir_sector(vol, lba, sec))
        {
            FreeMemory(sec);
            return FALSE;
        }

        int runStart = -1, runLen = 0;
        DWORD s;
        for (s = 0; s < vol->bytesPerSector / 32; s++)
        {
            BYTE fb = sec[s * 32];
            if (fb == 0x00 || fb == 0xE5)
            {
                if (runStart < 0) runStart = (int)s;
                runLen++;
                if (runLen >= totalSlots)
                {
                    memcpy(sec + runStart * 32, entBuf, totalSlots * 32);
                    BOOL ok = fat_dev_write(vol, lba, 1, sec);
                    FreeMemory(sec);
                    return ok;
                }
            }
            else
            {
                runStart = -1;
                runLen = 0;
            }
        }
        if (!fat_move_dir_end(vol, lba, sec))
        {
            FreeMemory(sec);
            return FALSE;
        }
    }
    FreeMemory(sec);

    // Grow the directory. The FAT16 root has a fixed size, and other directories are limited to 2 MB.
    if (it.fixedRoot || it.guard >= FAT_MAX_DIR_SECTORS || it.lastCluster < 2)
        return FALSE;
    DWORD newCl = fat_alloc_cluster(vol);
    if (newCl < 2)
        return FALSE;
    BYTE* clBuf = (BYTE*)AllocateMemory(vol->clusterSize);
    BOOL ok = FALSE;
    if (clBuf)
    {
        memset(clBuf, 0, vol->clusterSize);
        memcpy(clBuf, entBuf, totalSlots * 32);
        // Fill the cluster before it becomes part of the directory
        ok = fat_dev_write(vol, fat_cluster_lba(vol, newCl), vol->sectorsPerCluster, clBuf) &&
             fat_set_entry(vol, it.lastCluster, newCl);
        FreeMemory(clBuf);
    }
    if (!ok)
        fat_free_chain(vol, newCl);
    return ok;
}

// =============================================================================
// Writing: reserve clusters, write the data in pieces, then publish the file in its directory.
// An existing file stays untouched until the new data is completely on the disk.
// =============================================================================
/**
 *  파일을 나누어 쓰기 시작 (클러스터 예약)
 *
 *  기능   : FAT의 파일은 4GB보다 1바이트 작은 크기까지만 된다
 *  입력   : vol (FAT_VOLUME*) - FAT 볼륨
 *           len (QWORD) - 파일 크기
 *           job (VFS_WRITE_JOB*) - 쓰는 중인 파일의 상태
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterOpen() → FATVFS_WriteBegin()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CloseHandle() → VFS_WriteFile() → VFS_WriterOpen() → FATVFS_WriteBegin()
 *  호출하는 곳 : FATVFS_WriteFile(), VFS_WriterOpen()
 *  호출하는 함수 : memset(), AllocateMemory(), fat_alloc_chain(), FreeMemory()
 */
BOOL FATVFS_WriteBegin(FAT_VOLUME* vol, QWORD len, VFS_WRITE_JOB* job)
{
    memset(job, 0, sizeof(*job));
    job->len = len;
    if (len > 0xFFFFFFFFULL)
        return FALSE;   // FAT file size limit: 4 GB - 1
    if (len == 0)
        return TRUE;
    DWORD clusters = (DWORD)((len + vol->clusterSize - 1) / vol->clusterSize);
    if (clusters > vol->totalClusters)
        return FALSE;
    job->map = AllocateMemory((QWORD)clusters * sizeof(DWORD));
    if (!job->map)
        return FALSE;
    if (!fat_alloc_chain(vol, clusters, (DWORD*)job->map))
    {
        FreeMemory(job->map);
        job->map = NULL;
        return FALSE;
    }
    job->count = clusters;
    return TRUE;
}

/**
 *  이미 있는 파일의 중간에 쓸 준비
 *
 *  기능   : 클러스터 목록을 만들어 두고, 그 사이에 아무것도 지워지지 않았으면 다시 쓴다
 *  입력   : vol (FAT_VOLUME*) - FAT 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *           job (VFS_WRITE_JOB*) - 쓰는 중인 파일의 상태
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_WriteFile() → VFS_UpdaterWriteAt() → vfs_updater_begin() → FATVFS_UpdateBegin()
 *  호출하는 곳 : vfs_updater_begin()
 *  호출하는 함수 : fat_resolve_path(), FreeMemory(), memset(), AllocateMemory(), fat_is_eoc(), BlockDev_Read()
 */
BOOL FATVFS_UpdateBegin(FAT_VOLUME* vol, const char* relPath, VFS_WRITE_JOB* job)
{
    FAT_ITEM item;
    if (!fat_resolve_path(vol, relPath, &item) || item.isDir || item.fileSize == 0)
        return FALSE;
    if (job->map && job->seq == vol->freeSeq && job->len == item.fileSize && ((DWORD*)job->map)[0] == item.firstCluster)
        return TRUE;
    if (job->map) FreeMemory(job->map);
    memset(job, 0, sizeof(*job));
    DWORD need = (DWORD)(((QWORD)item.fileSize + vol->clusterSize - 1) / vol->clusterSize);
    if (need > vol->totalClusters) return FALSE;
    const DWORD entSize = vol->isFAT32 ? 4 : 2;
    const DWORD window = 16384;
    const DWORD perSec = vol->bytesPerSector / entSize, winSecs = window / vol->bytesPerSector;
    DWORD* list = (DWORD*)AllocateMemory((QWORD)need * sizeof(DWORD));
    BYTE* win = (BYTE*)AllocateMemory(window);
    DWORD cur = item.firstCluster, winFirst = 0, winCount = 0, i;
    BOOL ok = list && win;
    for (i = 0; i < need && ok; i++)
    {
        if (cur < 2 || cur >= vol->totalClusters + 2 || fat_is_eoc(vol, cur)) { ok = FALSE; break; }
        list[i] = cur;
        if (i + 1 == need) break;
        DWORD sec = cur / perSec;
        if (sec >= vol->fatSizeSectors) { ok = FALSE; break; }
        if (sec < winFirst || sec >= winFirst + winCount)
        {
            winFirst = sec;
            winCount = (vol->fatSizeSectors - sec < winSecs) ? vol->fatSizeSectors - sec : winSecs;
            if (!BlockDev_Read(vol->dev, vol->partStartLBA + vol->fatStartLBA + sec, winCount, win)) { ok = FALSE; break; }
        }
        const BYTE* at = win + (QWORD)(sec - winFirst) * vol->bytesPerSector + (cur % perSec) * entSize;
        // [비트] FAT32는 아래 28비트가 다음 클러스터 번호다
        cur = vol->isFAT32 ? (*(const DWORD*)at & 0x0FFFFFFFU) : (DWORD)*(const WORD*)at;
    }
    if (win) FreeMemory(win);
    if (!ok)
    {
        if (list) FreeMemory(list);
        return FALSE;
    }
    job->map = list;
    job->count = need;
    job->len = item.fileSize;
    job->seq = vol->freeSeq;
    return TRUE;
}

/**
 *  파일의 한 조각 쓰기
 *
 *  입력   : vol (FAT_VOLUME*) - FAT 볼륨
 *           job (const VFS_WRITE_JOB*) - 쓰는 중인 파일의 상태
 *           offset (QWORD) - 파일 안의 위치 (512의 배수)
 *           buf (const void*) - 쓸 데이터
 *           len (DWORD) - 바이트 수
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterWrite() → FATVFS_WriteChunk()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_WriteFile() → VFS_UpdaterWriteAt() → vfs_updater_chunk() → FATVFS_WriteChunk()
 *  호출하는 곳 : FATVFS_WriteFile(), VFS_WriterWrite(), vfs_updater_chunk()
 *  호출하는 함수 : AllocateMemory(), memcpy(), memset(), fat_dev_write(), fat_cluster_lba(), FreeMemory()
 */
BOOL FATVFS_WriteChunk(FAT_VOLUME* vol, const VFS_WRITE_JOB* job, QWORD offset, const void* buf, DWORD len)
{
    if (offset % vol->bytesPerSector || offset + len > job->len)
        return FALSE;
    const DWORD* list = (const DWORD*)job->map;
    const BYTE* in = (const BYTE*)buf;
    DWORD bounce = (vol->clusterSize > 32768U) ? vol->clusterSize : 32768U;
    BYTE* runBuf = (BYTE*)AllocateMemory(bounce);
    if (!runBuf) return FALSE;

    BOOL ok = TRUE;
    while (len > 0 && ok)
    {
        DWORD idx = (DWORD)(offset / vol->clusterSize);
        DWORD inCl = (DWORD)(offset % vol->clusterSize);
        DWORD avail = vol->clusterSize - inCl;
        DWORD n = 1;
        while (idx + n < job->count && avail < len && avail + vol->clusterSize <= bounce &&
               list[idx + n] == list[idx] + n)
        {
            avail += vol->clusterSize;
            n++;
        }
        DWORD chunk = (len < avail) ? len : avail;
        DWORD sectors = (chunk + vol->bytesPerSector - 1) / vol->bytesPerSector;
        memcpy(runBuf, in, chunk);
        memset(runBuf + chunk, 0, sectors * vol->bytesPerSector - chunk);
        ok = fat_dev_write(vol, fat_cluster_lba(vol, list[idx]) + inCl / vol->bytesPerSector, sectors, runBuf);
        in += chunk;
        offset += chunk;
        len -= chunk;
    }
    FreeMemory(runBuf);
    return ok;
}

/**
 *  쓰기를 그만두고 예약한 클러스터 돌려주기
 *
 *  입력   : vol (FAT_VOLUME*) - FAT 볼륨
 *           job (VFS_WRITE_JOB*) - 쓰는 중인 파일의 상태
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterAbort() → FATVFS_WriteAbort()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CloseHandle() → VFS_WriteFile() → VFS_WriterAbort() → FATVFS_WriteAbort()
 *  호출하는 곳 : FATVFS_WriteFile(), VFS_WriterAbort()
 *  호출하는 함수 : fat_free_chain(), FreeMemory()
 */
void FATVFS_WriteAbort(FAT_VOLUME* vol, VFS_WRITE_JOB* job)
{
    if (job->map)
    {
        fat_free_chain(vol, ((DWORD*)job->map)[0]);
        FreeMemory(job->map);
    }
    job->map = NULL;
    job->count = 0;
}

/**
 *  다 쓴 파일을 폴더에 등록하기
 *
 *  기능   : 같은 이름의 파일이 있으면 그 칸의 첫 클러스터와 크기를 바꾸고 예전 사슬을 돌려준다
 *  입력   : vol (FAT_VOLUME*) - FAT 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *           job (VFS_WRITE_JOB*) - 쓰는 중인 파일의 상태
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterClose() → FATVFS_WriteCommit()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CloseHandle() → VFS_WriteFile() → VFS_WriterClose() → FATVFS_WriteCommit()
 *  호출하는 곳 : FATVFS_WriteFile(), VFS_WriterClose()
 *  호출하는 함수 : fat_split_parent(), fat_scan_dir(), AllocateMemory(), BlockDev_Read(), VFS_ToDosTime(), VFS_Now(), fat_dev_write(), FreeMemory(), fat_free_chain(), fat_add_entry()
 */
BOOL FATVFS_WriteCommit(FAT_VOLUME* vol, const char* relPath, VFS_WRITE_JOB* job)
{
    DWORD parentClus = 0;
    char leaf[VFS_MAX_NAME];
    if (!fat_split_parent(vol, relPath, &parentClus, leaf))
        return FALSE;
    DWORD firstClus = job->map ? ((DWORD*)job->map)[0] : 0;

    FAT_ITEM existing;
    if (fat_scan_dir(vol, parentClus, leaf, &existing, NULL, 0) == 1)
    {
        if (existing.isDir)
            return FALSE;
        // Point the entry at the new data, then free the old clusters
        BYTE* sec = (BYTE*)AllocateMemory(vol->bytesPerSector);
        if (!sec) return FALSE;
        BOOL ok = FALSE;
        if (BlockDev_Read(vol->dev, existing.sfnSectorLBA, 1, sec))
        {
            FAT_DIR_ENT* de = (FAT_DIR_ENT*)(sec + existing.sfnSlotIdx * 32);
            // [비트] 첫 클러스터 번호의 위 16비트
            de->fstClusHI = (WORD)(firstClus >> 16);
            // [비트] 첫 클러스터 번호의 아래 16비트
            de->fstClusLO = (WORD)(firstClus & 0xFFFF);
            de->fileSize = (DWORD)job->len;
            DWORD now = VFS_ToDosTime(VFS_Now());
            // [비트] 위 16비트가 날짜다
            de->wrtDate = de->lstAccDate = (WORD)(now >> 16);
            de->wrtTime = (WORD)now;
            ok = fat_dev_write(vol, existing.sfnSectorLBA, 1, sec);
        }
        FreeMemory(sec);
        if (!ok) return FALSE;
        if (existing.firstCluster >= 2)
            fat_free_chain(vol, existing.firstCluster);
    }
    else if (!fat_add_entry(vol, parentClus, leaf, FAT_ATTR_ARCHIVE, firstClus, (DWORD)job->len))
        return FALSE;

    if (job->map) FreeMemory(job->map);
    job->map = NULL;
    job->count = 0;
    return TRUE;
}

/**
 *  파일 전체를 한 번에 쓰기
 *
 *  입력   : vol (FAT_VOLUME*) - FAT 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *           buf (const void*) - 파일 내용
 *           len (QWORD) - 바이트 수
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : FATVFS_WriteBegin(), FATVFS_WriteChunk(), FATVFS_WriteCommit(), FATVFS_WriteAbort()
 */
BOOL FATVFS_WriteFile(FAT_VOLUME* vol, const char* relPath, const void* buf, QWORD len)
{
    VFS_WRITE_JOB job;
    if (!FATVFS_WriteBegin(vol, len, &job))
        return FALSE;
    if ((len == 0 || FATVFS_WriteChunk(vol, &job, 0, buf, (DWORD)len)) &&
        FATVFS_WriteCommit(vol, relPath, &job))
        return TRUE;
    FATVFS_WriteAbort(vol, &job);
    return FALSE;
}

/**
 *  폴더 만들기 ("."과 ".." 칸 포함)
 *
 *  입력   : vol (FAT_VOLUME*) - FAT 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *  반환   : BOOL - 만들었거나 이미 있으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → FATVFS_CreateDir()
 *           또는 32비트 앱 → [gs_vWoW64WideSigs] h32_SHGetFolderPathA() → user_folder() → VFS_CreateDir() → FATVFS_CreateDir()
 *  호출하는 곳 : VFS_CreateDir()
 *  호출하는 함수 : fat_resolve_path(), fat_split_parent(), fat_alloc_cluster(), AllocateMemory(), fat_free_chain(), memset(), VFS_ToDosTime(), VFS_Now(), fat_dev_write(), fat_cluster_lba() 외 2개
 */
BOOL FATVFS_CreateDir(FAT_VOLUME* vol, const char* relPath)
{
    FAT_ITEM exist;
    if (fat_resolve_path(vol, relPath, &exist))
        return exist.isDir;

    DWORD parentClus = 0;
    char leaf[VFS_MAX_NAME];
    if (!fat_split_parent(vol, relPath, &parentClus, leaf))
        return FALSE;

    // Allocate 1 cluster for the new directory and initialize '.' and '..'
    DWORD newCl = fat_alloc_cluster(vol);
    if (newCl < 2)
        return FALSE;

    BYTE* clBuf = (BYTE*)AllocateMemory(vol->clusterSize);
    if (!clBuf)
    {
        fat_free_chain(vol, newCl);
        return FALSE;
    }
    memset(clBuf, 0, vol->clusterSize);

    DWORD dotDotCl = (vol->isFAT32 && parentClus == vol->rootCluster) ? 0 : parentClus;
    int i;
    for (i = 0; i < 2; i++)
    {
        FAT_DIR_ENT* de = (FAT_DIR_ENT*)(clBuf + i * 32);
        DWORD cl = i ? dotDotCl : newCl;
        memset(de->name, ' ', 11);
        de->name[0] = '.';
        if (i) de->name[1] = '.';
        de->attr = FAT_ATTR_DIRECTORY;
        // [비트] 첫 클러스터 번호의 위 16비트
        de->fstClusHI = (WORD)(cl >> 16);
        // [비트] 첫 클러스터 번호의 아래 16비트
        de->fstClusLO = (WORD)(cl & 0xFFFF);
        DWORD now = VFS_ToDosTime(VFS_Now());
        // [비트] 위 16비트가 날짜다
        de->crtDate = de->wrtDate = de->lstAccDate = (WORD)(now >> 16);
        de->crtTime = de->wrtTime = (WORD)now;
    }

    BOOL ok = fat_dev_write(vol, fat_cluster_lba(vol, newCl), vol->sectorsPerCluster, clBuf);
    FreeMemory(clBuf);
    if (ok) ok = fat_add_entry(vol, parentClus, leaf, FAT_ATTR_DIRECTORY, newCl, 0);
    if (!ok) fat_free_chain(vol, newCl);
    return ok;
}

/**
 *  빈 폴더 지우기
 *
 *  기능   : 안에 파일이 있으면 지우지 않는다. 지우면 그 파일들의 클러스터가 주인 없이 남기 때문이다
 *  입력   : vol (FAT_VOLUME*) - FAT 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_RemoveDirectoryA() → VFS_DeleteDir() → FATVFS_DeleteDir()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] VfsDeleteFileCmd() → VFS_DeleteRecursive() → vfs_delete_recursive_impl() → VFS_DeleteDir() → FATVFS_DeleteDir()
 *  호출하는 곳 : VFS_DeleteDir()
 *  호출하는 함수 : fat_split_parent(), fat_scan_dir(), fat_remove_entry(), fat_free_chain()
 */
BOOL FATVFS_DeleteDir(FAT_VOLUME* vol, const char* relPath)
{
    DWORD parentClus = 0;
    char leaf[VFS_MAX_NAME];
    if (!fat_split_parent(vol, relPath, &parentClus, leaf))
        return FALSE;

    FAT_ITEM item;
    if (fat_scan_dir(vol, parentClus, leaf, &item, NULL, 0) != 1 || !item.isDir)
        return FALSE;

    if (item.firstCluster >= 2)
    {
        VFS_DIRENTRY one;
        vol->scanError = FALSE;
        if (fat_scan_dir(vol, item.firstCluster, NULL, NULL, &one, 1) != 0 || vol->scanError)
            return FALSE;
    }

    if (!fat_remove_entry(vol, &item))
        return FALSE;
    if (item.firstCluster >= 2)
        fat_free_chain(vol, item.firstCluster);
    return TRUE;
}

/**
 *  파일이나 폴더 하나의 정보 얻기
 *
 *  입력   : vol (FAT_VOLUME*) - FAT 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *  출력   : out (VFS_DIRENTRY*) - 이름, 종류, 크기, 바뀐 시각
 *  반환   : BOOL - 있으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_GetFileSize() → VFS_Stat() → FATVFS_Stat()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_GetFileSize() → VFS_Stat() → FATVFS_Stat()
 *  호출하는 곳 : VFS_Stat()
 *  호출하는 함수 : fat_resolve_path(), memset(), memcpy(), VFS_FromDosTime()
 */
BOOL FATVFS_Stat(FAT_VOLUME* vol, const char* relPath, VFS_DIRENTRY* out)
{
    FAT_ITEM item;
    if (!fat_resolve_path(vol, relPath, &item))
        return FALSE;
    memset(out, 0, sizeof(*out));
    memcpy(out->name, item.name, sizeof(out->name));
    out->isDir = item.isDir;
    out->size = item.isDir ? 0 : item.fileSize;
    out->mtime = VFS_FromDosTime(item.writeTime);
    return TRUE;
}

/**
 *  파일이 놓인 디스크 섹터 번호 얻기
 *
 *  입력   : vol (FAT_VOLUME*) - FAT 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *           maxSectors (int) - outLBAs의 칸 수
 *  출력   : outLBAs (QWORD*) - 섹터 번호들
 *  반환   : int - 섹터 수
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_GetFileSectorMap() → FATVFS_GetFileSectorMap()
 *  호출하는 곳 : VFS_GetFileSectorMap()
 *  호출하는 함수 : fat_resolve_path(), fat_is_eoc(), fat_cluster_lba(), fat_get_entry()
 */
int FATVFS_GetFileSectorMap(FAT_VOLUME* vol, const char* relPath, QWORD* outLBAs, int maxSectors)
{
    if (!vol || !relPath || !outLBAs || maxSectors <= 0)
        return 0;

    FAT_ITEM item;
    if (!fat_resolve_path(vol, relPath, &item) || item.isDir || item.firstCluster < 2)
        return 0;

    int count = 0;
    DWORD cur = item.firstCluster;
    int guard = 0;
    while (cur >= 2 && cur < vol->totalClusters + 2 && !fat_is_eoc(vol, cur) &&
           count < maxSectors && guard < 4096)
    {
        QWORD base = fat_cluster_lba(vol, cur);
        DWORD s;
        for (s = 0; s < vol->sectorsPerCluster && count < maxSectors; s++)
            outLBAs[count++] = base + s;
        cur = fat_get_entry(vol, cur);
        guard++;
    }
    return count;
}

/**
 *  이름을 바꾸거나 다른 폴더로 옮기기
 *
 *  기능   : 새 이름을 먼저 넣고 옛 이름을 뺀다. 도중에 멈추면 이름이 두 개 남을 수는 있어도 파일이 사라지지는 않는다
 *  입력   : vol (FAT_VOLUME*) - FAT 볼륨
 *           oldPath (const char*) - 지금 경로
 *           newPath (const char*) - 새 경로
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_FileOp() → VFS_Rename() → FATVFS_Rename()
 *  호출하는 곳 : VFS_Rename()
 *  호출하는 함수 : fat_split_parent(), fat_scan_dir(), AllocateMemory(), BlockDev_Read(), fat_remove_entry(), fat_add_entry(), fat_dev_write(), fat_cluster_lba(), FreeMemory()
 */
BOOL FATVFS_Rename(FAT_VOLUME* vol, const char* oldPath, const char* newPath)
{
    DWORD oldParent = 0, newParent = 0;
    char oldLeaf[VFS_MAX_NAME], newLeaf[VFS_MAX_NAME];
    FAT_ITEM item, other;
    if (!fat_split_parent(vol, oldPath, &oldParent, oldLeaf) || !fat_split_parent(vol, newPath, &newParent, newLeaf) ||
        fat_scan_dir(vol, oldParent, oldLeaf, &item, NULL, 0) != 1)
        return FALSE;
    BOOL sameName = FALSE;          // only capital and small letters change
    if (fat_scan_dir(vol, newParent, newLeaf, &other, NULL, 0) == 1)
    {
        if (other.sfnSectorLBA != item.sfnSectorLBA || other.sfnSlotIdx != item.sfnSlotIdx) return FALSE;
        sameName = TRUE;
    }

    BYTE* sec = (BYTE*)AllocateMemory(vol->bytesPerSector);
    if (!sec) return FALSE;
    BOOL ok = BlockDev_Read(vol->dev, item.sfnSectorLBA, 1, sec);
    FAT_DIR_ENT old = *(FAT_DIR_ENT*)(sec + item.sfnSlotIdx * 32);
    if (ok && sameName) ok = fat_remove_entry(vol, &item);
    if (ok && !fat_add_entry(vol, newParent, newLeaf, old.attr, item.firstCluster, item.fileSize))
    {
        if (sameName) fat_add_entry(vol, oldParent, oldLeaf, old.attr, item.firstCluster, item.fileSize);
        ok = FALSE;
    }
    // Dates of the old entry
    if (ok && fat_scan_dir(vol, newParent, newLeaf, &other, NULL, 0) == 1 && BlockDev_Read(vol->dev, other.sfnSectorLBA, 1, sec))
    {
        FAT_DIR_ENT* de = (FAT_DIR_ENT*)(sec + other.sfnSlotIdx * 32);
        de->crtDate = old.crtDate; de->crtTime = old.crtTime; de->wrtDate = old.wrtDate; de->wrtTime = old.wrtTime;
        fat_dev_write(vol, other.sfnSectorLBA, 1, sec);
    }
    if (ok && !sameName) ok = fat_remove_entry(vol, &item);
    // ".." of a directory leads to the new parent
    if (ok && item.isDir && oldParent != newParent && item.firstCluster >= 2)
    {
        QWORD lba = fat_cluster_lba(vol, item.firstCluster);
        FAT_DIR_ENT* de = (FAT_DIR_ENT*)(sec + 32);
        if (BlockDev_Read(vol->dev, lba, 1, sec) && de->name[0] == '.' && de->name[1] == '.')
        {
            DWORD cl = (vol->isFAT32 && newParent == vol->rootCluster) ? 0 : newParent;
            // [비트] 첫 클러스터 번호의 위 16비트
            de->fstClusHI = (WORD)(cl >> 16);
            // [비트] 첫 클러스터 번호의 아래 16비트
            de->fstClusLO = (WORD)(cl & 0xFFFF);
            fat_dev_write(vol, lba, 1, sec);
        }
    }
    FreeMemory(sec);
    return ok;
}
