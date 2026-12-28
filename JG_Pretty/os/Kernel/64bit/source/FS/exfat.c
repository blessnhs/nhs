/**
 *  파일 : FS/exfat.c
 *
 *  전체 기능 : exFAT 파일 시스템 읽기/쓰기
 *    빈 클러스터는 비트맵으로 관리한다. 파일의 클러스터가 이어져 있으면 FAT를 쓰지 않고 "NoFatChain" 표시만 한다
 *    폴더에서 파일 하나는 32바이트 칸 묶음이다: 0x85(날짜, 속성), 0xC0(위치, 크기), 0xC1(이름 15글자씩)
 *    이름은 볼륨의 대문자 표로 비교하고 해시도 이 표로 만든다
 *
 *  이 파일을 쓰는 곳 : FS/vfs.c
 */
#include "exfat.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../DebugLog.h"

#pragma pack(push, 1)
typedef struct
{
    BYTE  jumpBoot[3];
    char  fsName[8];                 // "EXFAT   "
    BYTE  mustBeZero[53];
    QWORD partitionOffset;           // +64
    QWORD volumeLength;              // +72
    DWORD fatOffset;                 // +80
    DWORD fatLength;                 // +84
    DWORD clusterHeapOffset;         // +88
    DWORD clusterCount;              // +92
    DWORD rootDirFirstCluster;       // +96
    DWORD volumeSerial;              // +100
    WORD  fsRevision;                // +104
    WORD  volumeFlags;               // +106
    BYTE  bytesPerSectorShift;       // +108
    BYTE  sectorsPerClusterShift;    // +109
    BYTE  numberOfFats;              // +110
    BYTE  driveSelect;               // +111
    BYTE  percentInUse;              // +112
    BYTE  reserved[7];
} EXFAT_BOOT_SECTOR;

typedef struct
{
    BYTE  entryType;                 // 0x81
    BYTE  bitmapFlags;
    BYTE  reserved[18];
    DWORD firstCluster;
    QWORD dataLength;
} EXFAT_BITMAP_ENTRY;

typedef struct
{
    BYTE  entryType;                 // 0x83
    BYTE  charCount;
    WORD  label[11];
    BYTE  reserved[8];
} EXFAT_LABEL_ENTRY;

typedef struct
{
    BYTE  entryType;                 // 0x85
    BYTE  secondaryCount;
    WORD  setChecksum;
    WORD  fileAttributes;            // 0x10 = Dir, 0x20 = Archive
    WORD  reserved1;
    DWORD createTimestamp;
    DWORD modifyTimestamp;
    DWORD accessTimestamp;
    BYTE  create10ms;
    BYTE  modify10ms;
    BYTE  createUtcOff;
    BYTE  modifyUtcOff;
    BYTE  accessUtcOff;
    BYTE  reserved2[7];
} EXFAT_FILE_ENTRY;
// [비트] 비트 7 = 값이 있음, 아래 7비트 = UTC와의 차이(15분 단위)
#define EXFAT_UTC_OFFSET  (0x80 | (VFS_UTC_OFFSET / 900))    // valid bit and quarters of an hour

typedef struct
{
    BYTE  entryType;                 // 0xC0
    BYTE  flags;                     // bit0=AllocPossible(1), bit1=NoFatChain(2)
    BYTE  reserved1;
    BYTE  nameLength;
    WORD  nameHash;
    WORD  reserved2;
    QWORD validDataLength;
    DWORD reserved3;
    DWORD firstCluster;
    QWORD dataLength;
} EXFAT_STREAM_ENTRY;

typedef struct
{
    BYTE  entryType;                 // 0xC1
    BYTE  flags;
    WORD  fileName[15];
} EXFAT_NAME_ENTRY;
#pragma pack(pop)

#define EXFAT_EOC           0xFFFFFFFFU
#define EXFAT_FLAG_ALLOC    0x01
#define EXFAT_FLAG_NOFAT    0x02

/**
 *  영문 소문자를 대문자로
 *
 *  입력   : c (char) - 글자
 *  반환   : char - 대문자
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → EXFAT_DeleteFile() → exfat_scan_dir() → exfat_stricmp() → exfat_toupper()
 *           또는 부트로더 → START → Main() → … → VFS_WriterClose() → EXFAT_WriteCommit() → exfat_scan_dir() → exfat_stricmp() → exfat_toupper()
 *  호출하는 곳 : exfat_stricmp()
 */
static char exfat_toupper(char c)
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
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → EXFAT_DeleteFile() → exfat_scan_dir() → exfat_stricmp()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → EXFAT_WriteCommit() → exfat_scan_dir() → exfat_stricmp()
 *  호출하는 곳 : exfat_scan_dir()
 *  호출하는 함수 : exfat_toupper()
 */
static int exfat_stricmp(const char* a, const char* b)
{
    while (*a && *b)
    {
        char ca = exfat_toupper(*a++);
        char cb = exfat_toupper(*b++);
        if (ca != cb) return (int)(BYTE)ca - (int)(BYTE)cb;
    }
    return (int)(BYTE)exfat_toupper(*a) - (int)(BYTE)exfat_toupper(*b);
}

// Case table of the volume (exFAT compares and hashes names with it). All volumes use the same standard table.
static WORD* g_exfatUpcase = NULL;

/**
 *  유니코드 글자를 대문자로 (볼륨의 대문자 표 사용)
 *
 *  입력   : c (WORD) - 글자
 *  반환   : WORD - 대문자
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → EXFAT_CreateDir() → exfat_add_entry() → exfat_name_hash() → exfat_upcase_w()
 *           또는 부트로더 → START → Main() → … → VFS_WriterClose() → EXFAT_WriteCommit() → exfat_add_entry() → exfat_name_hash() → exfat_upcase_w()
 *  호출하는 곳 : exfat_name_hash()
 */
static WORD exfat_upcase_w(WORD c)
{
    if (c < 0x80) return (c >= 'a' && c <= 'z') ? (WORD)(c - 'a' + 'A') : c;
    return g_exfatUpcase ? g_exfatUpcase[c] : c;
}

/**
 *  UTF-16 이름을 UTF-8로 바꾸기
 *
 *  입력   : src (const WORD*) - UTF-16 글자들
 *           len (int) - 글자 수
 *           dstMax (int) - dst의 크기
 *  출력   : dst (char*) - UTF-8 문자열
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → EXFAT_Mount() → exfat_utf16_to_utf8()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → EXFAT_Mount() → exfat_utf16_to_utf8()
 *  호출하는 곳 : EXFAT_Mount(), exfat_scan_dir()
 */
static void exfat_utf16_to_utf8(const WORD* src, int len, char* dst, int dstMax)
{
    int i, out = 0;
    for (i = 0; i < len; i++)
    {
        WORD ch = src[i];
        if (ch < 0x80)
        {
            if (out + 1 >= dstMax) break;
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
 *  UTF-8 이름을 UTF-16으로 바꾸기
 *
 *  입력   : src (const char*) - UTF-8 문자열
 *           maxChars (int) - dst의 칸 수
 *  출력   : dst (WORD*) - UTF-16 글자들
 *  반환   : int - 글자 수, 쓸 수 없는 글자가 있거나 너무 길면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → EXFAT_CreateDir() → exfat_add_entry() → exfat_utf8_to_utf16()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → EXFAT_WriteCommit() → exfat_add_entry() → exfat_utf8_to_utf16()
 *  호출하는 곳 : exfat_add_entry()
 */
static int exfat_utf8_to_utf16(const char* src, WORD* dst, int maxChars)
{
    int i = 0, out = 0;
    while (src[i])
    {
        BYTE c = (BYTE)src[i];
        if (out >= maxChars) return 0;
        if (c < 0x20 || c == '"' || c == '*' || c == ':' || c == '<' || c == '>' || c == '?' || c == '|')
            return 0;
        if (c < 0x80)
        {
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
 *  이름의 해시 (대문자로 바꾼 글자로 계산)
 *
 *  입력   : name (const WORD*) - 이름
 *           len (int) - 글자 수
 *  반환   : WORD - 16비트 해시
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → EXFAT_CreateDir() → exfat_add_entry() → exfat_name_hash()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → EXFAT_WriteCommit() → exfat_add_entry() → exfat_name_hash()
 *  호출하는 곳 : exfat_add_entry()
 *  호출하는 함수 : exfat_upcase_w()
 */
static WORD exfat_name_hash(const WORD* name, int len)
{
    WORD hash = 0;
    int i;
    for (i = 0; i < len; i++)
    {
        WORD uc = exfat_upcase_w(name[i]);
        // [비트] 오른쪽으로 1비트 돌리고 글자의 아래 바이트를 더한다
        hash = (WORD)(((hash & 1) ? 0x8000 : 0) + (hash >> 1) + (uc & 0xFF));
        // [비트] 오른쪽으로 1비트 돌리고 글자의 위 바이트를 더한다
        hash = (WORD)(((hash & 1) ? 0x8000 : 0) + (hash >> 1) + (uc >> 8));
    }
    return hash;
}

/**
 *  칸 묶음의 검사합
 *
 *  입력   : entries (const BYTE*) - 칸 묶음
 *           totalBytes (DWORD) - 바이트 수
 *  반환   : WORD - 16비트 검사합
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_FileOp() → VFS_Rename() → EXFAT_Rename() → exfat_entry_set_checksum()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → EXFAT_WriteCommit() → exfat_update_stream() → exfat_entry_set_checksum()
 *  호출하는 곳 : exfat_update_stream(), exfat_add_entry(), EXFAT_Rename()
 */
static WORD exfat_entry_set_checksum(const BYTE* entries, DWORD totalBytes)
{
    WORD sum = 0;
    DWORD i;
    for (i = 0; i < totalBytes; i++)
    {
        if (i == 2 || i == 3)
            continue;
        // [비트] 오른쪽으로 1비트 돌리고 다음 바이트를 더한다. 검사합이 들어 있는 2, 3번째 바이트는 뺀다
        sum = (WORD)(((sum & 1) ? 0x8000 : 0) + (sum >> 1) + entries[i]);
    }
    return sum;
}

/**
 *  클러스터의 첫 섹터 번호
 *
 *  입력   : vol (const EXFAT_VOLUME*) - exFAT 볼륨
 *           cluster (DWORD) - 클러스터 번호 (2부터)
 *  반환   : QWORD - 디스크의 섹터 번호
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → EXFAT_ReadFileAt() → exfat_cluster_lba()
 *           또는 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → EXFAT_Mount() → exfat_read_cluster() → exfat_cluster_lba()
 *  호출하는 곳 : exfat_read_cluster(), exfat_write_cluster(), exfat_bmp_set_range(), EXFAT_GetFreeBytes(), exfat_alloc_clusters(), exfat_load_upcase(), EXFAT_ReadFileAt(), EXFAT_WriteChunk()
 */
static QWORD exfat_cluster_lba(const EXFAT_VOLUME* vol, DWORD cluster)
{
    return vol->partStartLBA + vol->clusterHeapOffset + (QWORD)(cluster - 2) * vol->sectorsPerCluster;
}

/**
 *  클러스터 하나 읽기
 *
 *  입력   : vol (const EXFAT_VOLUME*) - exFAT 볼륨
 *           cluster (DWORD) - 클러스터 번호 (2부터)
 *  출력   : buf (void*) - 읽은 데이터
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → EXFAT_Mount() → exfat_read_cluster()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → EXFAT_Mount() → exfat_read_cluster()
 *  호출하는 곳 : EXFAT_Mount(), exfat_scan_dir(), exfat_entry_set_io(), exfat_add_entry()
 *  호출하는 함수 : BlockDev_Read(), exfat_cluster_lba()
 */
static BOOL exfat_read_cluster(const EXFAT_VOLUME* vol, DWORD cluster, void* buf)
{
    if (cluster < 2 || cluster >= vol->clusterCount + 2)
        return FALSE;
    return BlockDev_Read(vol->dev, exfat_cluster_lba(vol, cluster), vol->sectorsPerCluster, buf);
}

/**
 *  클러스터 하나 쓰기
 *
 *  입력   : vol (const EXFAT_VOLUME*) - exFAT 볼륨
 *           cluster (DWORD) - 클러스터 번호 (2부터)
 *           buf (const void*) - 쓸 데이터
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → EXFAT_CreateDir() → exfat_write_cluster()
 *           또는 32비트 앱 → [gs_vWoW64WideSigs] h32_SHGetFolderPathA() → user_folder() → VFS_CreateDir() → EXFAT_CreateDir() → exfat_write_cluster()
 *  호출하는 곳 : exfat_entry_set_io(), exfat_add_entry(), EXFAT_CreateDir()
 *  호출하는 함수 : BlockDev_Write(), exfat_cluster_lba()
 */
static BOOL exfat_write_cluster(const EXFAT_VOLUME* vol, DWORD cluster, const void* buf)
{
    if (cluster < 2 || cluster >= vol->clusterCount + 2)
        return FALSE;
    return BlockDev_Write(vol->dev, exfat_cluster_lba(vol, cluster), vol->sectorsPerCluster, buf);
}

/**
 *  FAT에서 다음 클러스터 읽기
 *
 *  입력   : vol (const EXFAT_VOLUME*) - exFAT 볼륨
 *           cluster (DWORD) - 클러스터 번호 (2부터)
 *  반환   : DWORD - 다음 클러스터 번호, 끝이거나 읽지 못하면 EXFAT_EOC
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → EXFAT_Mount() → exfat_next_cluster() → exfat_fat_get()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → EXFAT_ReadFileAt() → exfat_next_cluster() → exfat_fat_get()
 *  호출하는 곳 : exfat_next_cluster(), exfat_free_chain()
 *  호출하는 함수 : AllocateMemory(), BlockDev_Read(), FreeMemory()
 */
static DWORD exfat_fat_get(const EXFAT_VOLUME* vol, DWORD cluster)
{
    if (cluster < 2 || cluster >= vol->clusterCount + 2)
        return EXFAT_EOC;
    DWORD byteOff = cluster * 4;
    DWORD secOff = byteOff / vol->bytesPerSector;
    DWORD inSec = byteOff % vol->bytesPerSector;
    BYTE* sec = (BYTE*)AllocateMemory(vol->bytesPerSector);
    if (!sec) return EXFAT_EOC;
    DWORD val = EXFAT_EOC;
    if (BlockDev_Read(vol->dev, vol->partStartLBA + vol->fatOffset + secOff, 1, sec))
        val = *(DWORD*)(sec + inSec);
    FreeMemory(sec);
    return val;
}

/**
 *  FAT에 값 쓰기
 *
 *  입력   : vol (EXFAT_VOLUME*) - exFAT 볼륨
 *           cluster (DWORD) - 클러스터 번호 (2부터)
 *           val (DWORD) - 다음 클러스터 번호나 끝 표시
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → EXFAT_CreateDir() → exfat_add_entry() → exfat_grow_dir() → exfat_fat_set()
 *           또는 부트로더 → START → Main() → … → VFS_WriterClose() → EXFAT_WriteCommit() → exfat_add_entry() → exfat_grow_dir() → exfat_fat_set()
 *  호출하는 곳 : exfat_grow_dir()
 *  호출하는 함수 : AllocateMemory(), BlockDev_Read(), BlockDev_Write(), FreeMemory()
 */
static BOOL exfat_fat_set(EXFAT_VOLUME* vol, DWORD cluster, DWORD val)
{
    vol->seqFirst = 0;
    if (cluster < 2 || cluster >= vol->clusterCount + 2)
        return FALSE;
    DWORD byteOff = cluster * 4;
    DWORD secOff = byteOff / vol->bytesPerSector;
    DWORD inSec = byteOff % vol->bytesPerSector;
    BYTE* sec = (BYTE*)AllocateMemory(vol->bytesPerSector);
    if (!sec) return FALSE;
    QWORD lba = vol->partStartLBA + vol->fatOffset + secOff;
    BOOL ok = FALSE;
    if (BlockDev_Read(vol->dev, lba, 1, sec))
    {
        *(DWORD*)(sec + inSec) = val;
        ok = BlockDev_Write(vol->dev, lba, 1, sec);
    }
    FreeMemory(sec);
    return ok;
}

/**
 *  다음 클러스터
 *
 *  입력   : vol (const EXFAT_VOLUME*) - exFAT 볼륨
 *           cur (DWORD) - 지금 클러스터
 *           noFatChain (BOOL) - TRUE면 클러스터가 이어져 있어 FAT를 보지 않는다
 *  반환   : DWORD - 다음 클러스터, 끝이면 EXFAT_EOC
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → EXFAT_Mount() → exfat_next_cluster()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → EXFAT_ReadFileAt() → exfat_next_cluster()
 *  호출하는 곳 : EXFAT_Mount(), exfat_scan_dir(), EXFAT_ReadFileAt(), exfat_entry_set_io(), exfat_add_entry(), EXFAT_UpdateBegin()
 *  호출하는 함수 : exfat_fat_get()
 */
static DWORD exfat_next_cluster(const EXFAT_VOLUME* vol, DWORD cur, BOOL noFatChain)
{
    if (noFatChain)
    {
        if (cur + 1 < vol->clusterCount + 2)
            return cur + 1;
        return EXFAT_EOC;
    }
    DWORD nxt = exfat_fat_get(vol, cur);
    if (nxt < 2 || nxt >= 0xFFFFFFF7U)
        return EXFAT_EOC;
    return nxt;
}

// =============================================================================
// Allocation Bitmap operations
// =============================================================================
#define EXFAT_BMP_WINDOW 16384U

/**
 *  비트맵에 사용/빈 표시하기
 *
 *  입력   : vol (EXFAT_VOLUME*) - exFAT 볼륨
 *           cluster (DWORD) - 클러스터 번호 (2부터)
 *           count (DWORD) - 클러스터 수
 *           used (BOOL) - TRUE면 사용 중으로
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → EXFAT_CreateDir() → exfat_bmp_set_range()
 *           또는 32비트 앱 → [gs_vWoW64WideSigs] h32_SHGetFolderPathA() → user_folder() → VFS_CreateDir() → EXFAT_CreateDir() → exfat_bmp_set_range()
 *  호출하는 곳 : exfat_alloc_clusters(), exfat_free_list(), exfat_free_chain(), exfat_add_entry(), EXFAT_CreateDir()
 *  호출하는 함수 : AllocateMemory(), exfat_cluster_lba(), BlockDev_Read(), BlockDev_Write(), FreeMemory()
 */
static BOOL exfat_bmp_set_range(EXFAT_VOLUME* vol, DWORD cluster, DWORD count, BOOL used)
{
    if (vol->bitmapCluster < 2 || cluster < 2 || count == 0 || cluster - 2 + count > vol->clusterCount)
        return FALSE;
    BYTE* win = (BYTE*)AllocateMemory(EXFAT_BMP_WINDOW);
    if (!win) return FALSE;
    DWORD bitsPerSec = vol->bytesPerSector * 8;
    DWORD winSecs = EXFAT_BMP_WINDOW / vol->bytesPerSector;
    DWORD bit = cluster - 2;
    DWORD changed = 0;
    BOOL ok = TRUE;
    while (count > 0 && ok)
    {
        DWORD sec = bit / bitsPerSec;
        DWORD last = (bit + count - 1) / bitsPerSec;
        DWORD secs = last - sec + 1;
        if (secs > winSecs) secs = winSecs;
        QWORD lba = exfat_cluster_lba(vol, vol->bitmapCluster) + sec;
        if (!BlockDev_Read(vol->dev, lba, secs, win)) { ok = FALSE; break; }
        DWORD end = (sec + secs) * bitsPerSec;
        while (count > 0 && bit < end)
        {
            DWORD rel = bit - sec * bitsPerSec;
            // [비트] 지금 상태가 바꾸려는 상태와 다르면 센다 (남은 공간 계산용)
            if (used == !(win[rel / 8] & (1U << (rel & 7)))) changed++;
            // [비트] 비트를 1로 (사용 중)
            if (used) win[rel / 8] |= (BYTE)(1U << (rel & 7));
            // [비트] 비트를 0으로 (비어 있음)
            else      win[rel / 8] &= (BYTE)~(1U << (rel & 7));
            bit++;
            count--;
        }
        ok = BlockDev_Write(vol->dev, lba, secs, win);
    }
    if (!ok)       vol->freeKnown = FALSE;
    else if (used) vol->freeClusters -= changed;
    else           vol->freeClusters += changed;
    FreeMemory(win);
    return ok;
}

/**
 *  남은 공간
 *
 *  기능   : 처음 한 번만 비트맵 전체를 세고, 그 뒤에는 바뀐 만큼 더하고 뺀다
 *  입력   : vol (EXFAT_VOLUME*) - exFAT 볼륨
 *  반환   : QWORD - 바이트 수, 비트맵을 읽지 못하면 ~0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetDiskFreeSpaceA() → VFS_GetSpace() → EXFAT_GetFreeBytes()
 *  호출하는 곳 : VFS_GetSpace()
 *  호출하는 함수 : AllocateMemory(), BlockDev_Read(), exfat_cluster_lba(), FreeMemory(), VFS_CountClearBits()
 */
QWORD EXFAT_GetFreeBytes(EXFAT_VOLUME* vol)
{
    if (!vol->freeKnown)
    {
        DWORD bit = 0, count = 0;
        // [비트] 모든 비트가 1인 값 = 알 수 없음
        if (vol->bitmapCluster < 2) return ~0ULL;
        BYTE* win = (BYTE*)AllocateMemory(EXFAT_BMP_WINDOW);
        // [비트] 모든 비트가 1인 값 = 알 수 없음
        if (!win) return ~0ULL;
        while (bit < vol->clusterCount)
        {
            DWORD bits = EXFAT_BMP_WINDOW * 8;
            if (bits > vol->clusterCount - bit) bits = vol->clusterCount - bit;
            DWORD secs = ((bits + 7) / 8 + vol->bytesPerSector - 1) / vol->bytesPerSector;
            if (!BlockDev_Read(vol->dev, exfat_cluster_lba(vol, vol->bitmapCluster) + bit / 8 / vol->bytesPerSector, secs, win))
            {
                FreeMemory(win);
                // [비트] 모든 비트가 1인 값 = 알 수 없음
                return ~0ULL;
            }
            count += VFS_CountClearBits(win, bits);
            bit += bits;
        }
        FreeMemory(win);
        vol->freeClusters = count;
        vol->freeKnown = TRUE;
    }
    return (QWORD)vol->freeClusters * vol->clusterSize;
}

/**
 *  빈 클러스터를 찾아 예약하기
 *
 *  기능   : 한 덩어리로 이어진 자리가 있으면 그것을 쓰고, 없으면 흩어진 것을 모은다
 *  입력   : vol (EXFAT_VOLUME*) - exFAT 볼륨
 *           count (DWORD) - 클러스터 수
 *  출력   : list (DWORD*) - 예약한 클러스터 번호들
 *           outContiguous (BOOL*) - 이어져 있으면 TRUE
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterOpen() → EXFAT_WriteBegin() → exfat_alloc_clusters()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CloseHandle() → VFS_WriteFile() → VFS_WriterOpen() → EXFAT_WriteBegin() → exfat_alloc_clusters()
 *  호출하는 곳 : exfat_alloc_cluster(), EXFAT_WriteBegin()
 *  호출하는 함수 : AllocateMemory(), BlockDev_Read(), exfat_cluster_lba(), FreeMemory(), exfat_bmp_set_range()
 */
static BOOL exfat_alloc_clusters(EXFAT_VOLUME* vol, DWORD count, DWORD* list, BOOL* outContiguous)
{
    if (vol->bitmapCluster < 2 || count == 0 || count > vol->clusterCount)
        return FALSE;
    BYTE* win = (BYTE*)AllocateMemory(EXFAT_BMP_WINDOW);
    if (!win) return FALSE;

    DWORD bitsPerWin = EXFAT_BMP_WINDOW * 8;
    DWORD winSecs = EXFAT_BMP_WINDOW / vol->bytesPerSector;
    DWORD found = 0, runStart = 0, runLen = 0;
    BOOL contiguous = FALSE, ok = TRUE;
    DWORD bit;
    // The list takes the first free clusters. If a long enough run shows up, that one is used instead.
    for (bit = 0; bit < vol->clusterCount && !contiguous; bit++)
    {
        DWORD rel = bit % bitsPerWin;
        if (rel == 0)
        {
            DWORD sec = bit / 8 / vol->bytesPerSector;
            DWORD total = ((vol->clusterCount + 7) / 8 + vol->bytesPerSector - 1) / vol->bytesPerSector;
            DWORD secs = (total - sec < winSecs) ? total - sec : winSecs;
            if (!BlockDev_Read(vol->dev, exfat_cluster_lba(vol, vol->bitmapCluster) + sec, secs, win))
            {
                ok = FALSE;
                break;
            }
        }
        // [비트] 한 바이트가 모두 1(사용 중)이면 8개를 한꺼번에 건너뛴다
        if ((rel & 7) == 0 && win[rel / 8] == 0xFF)
        {
            bit += 7;
            runLen = 0;
            continue;
        }
        // [비트] 비트가 1이면 사용 중인 클러스터다
        if (win[rel / 8] & (1U << (rel & 7)))
        {
            runLen = 0;
            continue;
        }
        if (runLen++ == 0) runStart = bit;
        if (found < count) list[found++] = bit + 2;
        if (runLen >= count) contiguous = TRUE;
    }
    FreeMemory(win);
    if (!ok || (!contiguous && found < count))
        return FALSE;

    DWORD i;
    if (contiguous)
        for (i = 0; i < count; i++)
            list[i] = runStart + 2 + i;
    for (i = 0; i < count; )
    {
        DWORD n = 1;
        while (i + n < count && list[i + n] == list[i] + n) n++;
        if (!exfat_bmp_set_range(vol, list[i], n, TRUE))
        {
            // Give back what was marked so far
            DWORD k;
            for (k = 0; k < i; k++) exfat_bmp_set_range(vol, list[k], 1, FALSE);
            return FALSE;
        }
        i += n;
    }
    *outContiguous = contiguous;
    return TRUE;
}

/**
 *  빈 클러스터 하나 얻기
 *
 *  입력   : vol (EXFAT_VOLUME*) - exFAT 볼륨
 *  반환   : DWORD - 클러스터 번호, 없으면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → EXFAT_CreateDir() → exfat_alloc_cluster()
 *           또는 32비트 앱 → [gs_vWoW64WideSigs] h32_SHGetFolderPathA() → user_folder() → VFS_CreateDir() → EXFAT_CreateDir() → exfat_alloc_cluster()
 *  호출하는 곳 : exfat_add_entry(), EXFAT_CreateDir()
 *  호출하는 함수 : exfat_alloc_clusters()
 */
static DWORD exfat_alloc_cluster(EXFAT_VOLUME* vol)
{
    DWORD cl = 0;
    BOOL contiguous;
    return exfat_alloc_clusters(vol, 1, &cl, &contiguous) ? cl : 0;
}

/**
 *  클러스터 목록 돌려주기
 *
 *  입력   : vol (EXFAT_VOLUME*) - exFAT 볼륨
 *           list (const DWORD*) - 클러스터 번호들
 *           count (DWORD) - 클러스터 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterOpen() → EXFAT_WriteBegin() → exfat_free_list()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CloseHandle() → VFS_WriteFile() → VFS_WriterOpen() → EXFAT_WriteBegin() → exfat_free_list()
 *  호출하는 곳 : EXFAT_WriteBegin(), EXFAT_WriteAbort()
 *  호출하는 함수 : exfat_bmp_set_range()
 */
static void exfat_free_list(EXFAT_VOLUME* vol, const DWORD* list, DWORD count)
{
    vol->freeSeq++;
    DWORD i;
    for (i = 0; i < count; )
    {
        DWORD n = 1;
        while (i + n < count && list[i + n] == list[i] + n) n++;
        exfat_bmp_set_range(vol, list[i], n, FALSE);
        i += n;
    }
}

/**
 *  목록의 클러스터를 FAT로 잇기
 *
 *  기능   : 이어지지 않은 파일만 필요하다
 *  입력   : vol (EXFAT_VOLUME*) - exFAT 볼륨
 *           list (const DWORD*) - 클러스터 번호들
 *           count (DWORD) - 클러스터 수
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterOpen() → EXFAT_WriteBegin() → exfat_link_list()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CloseHandle() → VFS_WriteFile() → VFS_WriterOpen() → EXFAT_WriteBegin() → exfat_link_list()
 *  호출하는 곳 : exfat_grow_dir(), EXFAT_WriteBegin()
 *  호출하는 함수 : AllocateMemory(), BlockDev_Write(), BlockDev_Read(), FreeMemory()
 */
static BOOL exfat_link_list(EXFAT_VOLUME* vol, const DWORD* list, DWORD count)
{
    BYTE* sec = (BYTE*)AllocateMemory(vol->bytesPerSector);
    if (!sec) return FALSE;
    DWORD perSec = vol->bytesPerSector / 4;
    DWORD loaded = 0xFFFFFFFFU;
    BOOL ok = TRUE;
    DWORD i;
    vol->seqFirst = 0;
    for (i = 0; i < count && ok; i++)
    {
        DWORD s = list[i] / perSec;
        if (s != loaded)
        {
            if (loaded != 0xFFFFFFFFU)
                ok = BlockDev_Write(vol->dev, vol->partStartLBA + vol->fatOffset + loaded, 1, sec);
            if (ok) ok = BlockDev_Read(vol->dev, vol->partStartLBA + vol->fatOffset + s, 1, sec);
            loaded = s;
            if (!ok) break;
        }
        ((DWORD*)sec)[list[i] % perSec] = (i + 1 < count) ? list[i + 1] : EXFAT_EOC;
    }
    if (ok && loaded != 0xFFFFFFFFU)
        ok = BlockDev_Write(vol->dev, vol->partStartLBA + vol->fatOffset + loaded, 1, sec);
    FreeMemory(sec);
    return ok;
}

/**
 *  파일이 쓰던 클러스터 돌려주기
 *
 *  입력   : vol (EXFAT_VOLUME*) - exFAT 볼륨
 *           firstCluster (DWORD) - 데이터의 첫 클러스터
 *           dataLen (QWORD) - 파일 크기
 *           noFatChain (BOOL) - TRUE면 클러스터가 이어져 있어 FAT를 보지 않는다
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → EXFAT_DeleteFile() → exfat_free_chain()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterClose() → EXFAT_WriteCommit() → exfat_free_chain()
 *  호출하는 곳 : EXFAT_DeleteFile(), EXFAT_WriteCommit(), EXFAT_DeleteDir()
 *  호출하는 함수 : exfat_bmp_set_range(), exfat_fat_get()
 */
static void exfat_free_chain(EXFAT_VOLUME* vol, DWORD firstCluster, QWORD dataLen, BOOL noFatChain)
{
    vol->seqFirst = 0;
    if (firstCluster < 2)
        return;
    DWORD clusters = (dataLen == 0) ? 1 : (DWORD)((dataLen + vol->clusterSize - 1) / vol->clusterSize);
    if (noFatChain)
    {
        exfat_bmp_set_range(vol, firstCluster, clusters, FALSE);
        return;
    }
    DWORD cur = firstCluster;
    DWORD i;
    DWORD runStart = cur, runLen = 0;
    for (i = 0; i < clusters && cur >= 2 && cur < vol->clusterCount + 2; i++)
    {
        if (runLen && cur != runStart + runLen)
        {
            exfat_bmp_set_range(vol, runStart, runLen, FALSE);
            runStart = cur;
            runLen = 0;
        }
        runLen++;
        cur = exfat_fat_get(vol, cur);
    }
    if (runLen) exfat_bmp_set_range(vol, runStart, runLen, FALSE);
}

// =============================================================================
// Probe & Mount
// =============================================================================
/**
 *  exFAT 파티션인지 확인
 *
 *  입력   : dev (BLOCKDEV*) - 디스크
 *           partStartLBA (QWORD) - 파티션의 첫 섹터
 *  반환   : BOOL - 맞으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → EXFAT_Probe()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → EXFAT_Probe()
 *  호출하는 곳 : VFS_RescanAll()
 *  호출하는 함수 : AllocateMemory(), BlockDev_Read(), memcmp(), FreeMemory()
 */
BOOL EXFAT_Probe(BLOCKDEV* dev, QWORD partStartLBA)
{
    BYTE* sec = (BYTE*)AllocateMemory(512);
    if (!sec) return FALSE;
    BOOL ok = FALSE;
    if (BlockDev_Read(dev, partStartLBA, 1, sec))
    {
        if (memcmp(sec + 3, "EXFAT   ", 8) == 0 && sec[510] == 0x55 && sec[511] == 0xAA)
            ok = TRUE;
    }
    FreeMemory(sec);
    return ok;
}

/**
 *  볼륨의 대문자 표 읽기
 *
 *  기능   : 압축되어 있다: 0xFFFF 다음의 숫자 n은 "바뀌지 않는 글자 n개"를 뜻한다
 *  입력   : vol (EXFAT_VOLUME*) - exFAT 볼륨
 *           ue (const EXFAT_BITMAP_ENTRY*) - 뿌리 폴더의 대문자 표 칸 (0x82)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → EXFAT_Mount() → exfat_load_upcase()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → EXFAT_Mount() → exfat_load_upcase()
 *  호출하는 곳 : EXFAT_Mount()
 *  호출하는 함수 : AllocateMemory(), BlockDev_Read(), exfat_cluster_lba(), FreeMemory()
 */
static void exfat_load_upcase(EXFAT_VOLUME* vol, const EXFAT_BITMAP_ENTRY* ue)
{
    DWORD bytes = (DWORD)ue->dataLength;
    if (ue->firstCluster < 2 || bytes < 2 || bytes > 131072 || g_exfatUpcase)
        return;
    DWORD sectors = (bytes + vol->bytesPerSector - 1) / vol->bytesPerSector;
    WORD* packed = (WORD*)AllocateMemory(sectors * vol->bytesPerSector);
    WORD* table = (WORD*)AllocateMemory(65536 * sizeof(WORD));
    if (packed && table && BlockDev_Read(vol->dev, exfat_cluster_lba(vol, ue->firstCluster), sectors, packed))
    {
        DWORD i, c = 0;
        for (i = 0; i < 65536; i++) table[i] = (WORD)i;
        for (i = 0; i < bytes / 2 && c < 65536; i++)
        {
            if (packed[i] == 0xFFFF && i + 1 < bytes / 2) c += packed[++i];
            else table[c++] = packed[i];
        }
        g_exfatUpcase = table;
        table = NULL;
    }
    if (packed) FreeMemory(packed);
    if (table) FreeMemory(table);
}

/**
 *  exFAT 볼륨 열기
 *
 *  기능   : 부트 섹터의 값을 읽고, 뿌리 폴더에서 비트맵(0x81), 대문자 표(0x82), 볼륨 이름(0x83)을 찾는다
 *  입력   : dev (BLOCKDEV*) - 디스크
 *           partStartLBA (QWORD) - 파티션의 첫 섹터
 *           sectorCount (QWORD) - 파티션의 섹터 수
 *  출력   : vol (EXFAT_VOLUME*) - 볼륨
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → EXFAT_Mount()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → EXFAT_Mount()
 *  호출하는 곳 : VFS_RescanAll()
 *  호출하는 함수 : memset(), AllocateMemory(), BlockDev_Read(), FreeMemory(), memcmp(), sprintf(), exfat_read_cluster(), exfat_load_upcase(), exfat_utf16_to_utf8(), exfat_next_cluster()
 */
BOOL EXFAT_Mount(EXFAT_VOLUME* vol, BLOCKDEV* dev, QWORD partStartLBA, QWORD sectorCount)
{
    memset(vol, 0, sizeof(EXFAT_VOLUME));
    BYTE* sec = (BYTE*)AllocateMemory(512);
    if (!sec) return FALSE;
    if (!BlockDev_Read(dev, partStartLBA, 1, sec))
    {
        FreeMemory(sec);
        return FALSE;
    }

    const EXFAT_BOOT_SECTOR* bs = (const EXFAT_BOOT_SECTOR*)sec;
    if (memcmp(bs->fsName, "EXFAT   ", 8) != 0 ||
        bs->bytesPerSectorShift < 9 || bs->bytesPerSectorShift > 12 ||
        bs->sectorsPerClusterShift > 16)
    {
        FreeMemory(sec);
        return FALSE;
    }

    vol->dev = dev;
    vol->partStartLBA = partStartLBA;
    vol->volumeLength = (bs->volumeLength != 0) ? bs->volumeLength : sectorCount;
    // [비트] 부트 섹터에는 2의 지수로 적혀 있다 (9 = 512바이트)
    vol->bytesPerSector = 1U << bs->bytesPerSectorShift;
    // [비트] 부트 섹터에는 2의 지수로 적혀 있다
    vol->sectorsPerCluster = 1U << bs->sectorsPerClusterShift;
    vol->clusterSize = vol->bytesPerSector * vol->sectorsPerCluster;
    vol->fatOffset = bs->fatOffset;
    vol->fatLength = bs->fatLength;
    vol->clusterHeapOffset = bs->clusterHeapOffset;
    vol->clusterCount = bs->clusterCount;
    vol->rootCluster = bs->rootDirFirstCluster;
    sprintf(vol->label, "exFAT");

    FreeMemory(sec);

    // Scan root directory first cluster for Allocation Bitmap (0x81) and Volume Label (0x83)
    BYTE* clBuf = (BYTE*)AllocateMemory(vol->clusterSize);
    if (!clBuf) return FALSE;

    DWORD cur = vol->rootCluster;
    int guard = 0;
    while (cur >= 2 && cur != EXFAT_EOC && guard < 16)
    {
        if (!exfat_read_cluster(vol, cur, clBuf))
            break;
        DWORD off;
        for (off = 0; off < vol->clusterSize; off += 32)
        {
            BYTE et = clBuf[off];
            if (et == 0x00)
                break;
            if (et == 0x81)
            {
                const EXFAT_BITMAP_ENTRY* be = (const EXFAT_BITMAP_ENTRY*)(clBuf + off);
                vol->bitmapCluster = be->firstCluster;
                vol->bitmapLength = be->dataLength;
            }
            else if (et == 0x82)
            {
                exfat_load_upcase(vol, (const EXFAT_BITMAP_ENTRY*)(clBuf + off));
            }
            else if (et == 0x83)
            {
                const EXFAT_LABEL_ENTRY* le = (const EXFAT_LABEL_ENTRY*)(clBuf + off);
                int n = (le->charCount > 11) ? 11 : le->charCount;
                exfat_utf16_to_utf8(le->label, n, vol->label, sizeof(vol->label));
                if (vol->label[0] == '\0')
                    sprintf(vol->label, "exFAT");
            }
        }
        cur = exfat_next_cluster(vol, cur, FALSE);
        guard++;
    }

    FreeMemory(clBuf);
    return (vol->rootCluster >= 2 && vol->clusterCount > 0);
}

// =============================================================================
// Directory Scanning & Entry Lookup
// =============================================================================
typedef struct
{
    char  name[VFS_MAX_NAME];
    BOOL  isDir;
    BOOL  noFatChain;
    DWORD firstCluster;
    QWORD dataLength;
    QWORD validLength;    // the rest of the file reads as zeros
    DWORD dirCluster;     // cluster holding the 0x85 entry
    DWORD entryIndex;     // 32-byte slot index of 0x85 within dirCluster
    BOOL  dirNoFatChain;  // how the clusters of that directory are linked
    BYTE  secondaryCount;
    DWORD modifyTimestamp;
} EXFAT_ITEM;

#define EXFAT_MAX_DIR_BYTES (256ULL * 1024 * 1024)

/**
 *  폴더가 가질 수 있는 클러스터 수
 *
 *  기능   : FAT 사슬이 없는 폴더는 크기로만 끝을 안다. 그다음 클러스터는 다른 파일의 것이다
 *  입력   : vol (const EXFAT_VOLUME*) - exFAT 볼륨
 *           noFatChain (BOOL) - TRUE면 클러스터가 이어져 있어 FAT를 보지 않는다
 *           dataLength (QWORD) - 폴더의 크기
 *  반환   : DWORD - 클러스터 수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → EXFAT_DeleteFile() → exfat_scan_dir() → exfat_dir_limit()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → EXFAT_WriteCommit() → exfat_scan_dir() → exfat_dir_limit()
 *  호출하는 곳 : exfat_scan_dir(), exfat_add_entry()
 */
static DWORD exfat_dir_limit(const EXFAT_VOLUME* vol, BOOL noFatChain, QWORD dataLength)
{
    if (noFatChain)
        return (DWORD)((dataLength + vol->clusterSize - 1) / vol->clusterSize);
    return (DWORD)(EXFAT_MAX_DIR_BYTES / vol->clusterSize);
}

/**
 *  폴더의 항목을 차례로 보기 (이름 찾기나 목록 만들기)
 *
 *  입력   : vol (EXFAT_VOLUME*) - exFAT 볼륨
 *           dir (const EXFAT_ITEM*) - 폴더
 *           findName (const char*) - 찾을 이름. NULL이면 목록을 만든다
 *           maxEntries (int) - outEntries의 칸 수
 *  출력   : foundItem (EXFAT_ITEM*) - 찾은 항목
 *           outEntries (VFS_DIRENTRY*) - 파일 목록
 *  반환   : int - 찾기: 있으면 1, 없으면 0. 목록: 파일 수. 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → EXFAT_DeleteFile() → exfat_scan_dir()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterClose() → EXFAT_WriteCommit() → exfat_scan_dir()
 *  호출하는 곳 : exfat_resolve_path(), EXFAT_ListDir(), EXFAT_DeleteFile(), EXFAT_WriteCommit(), EXFAT_DeleteDir(), EXFAT_Rename()
 *  호출하는 함수 : AllocateMemory(), FreeMemory(), exfat_dir_limit(), exfat_read_cluster(), DebugLog_Write(), memset(), exfat_utf16_to_utf8(), exfat_stricmp(), memcpy(), strlen() 외 2개
 */
static int exfat_scan_dir(EXFAT_VOLUME* vol, const EXFAT_ITEM* dir,
                          const char* findName, EXFAT_ITEM* foundItem,
                          VFS_DIRENTRY* outEntries, int maxEntries)
{
    BYTE* clBuf = (BYTE*)AllocateMemory(vol->clusterSize);
    WORD* wName = (WORD*)AllocateMemory(256 * sizeof(WORD));
    if (!clBuf || !wName)
    {
        if (clBuf) FreeMemory(clBuf);
        if (wName) FreeMemory(wName);
        return -1;
    }

    int count = 0;
    DWORD cur = dir->firstCluster;
    DWORD guard, limit = exfat_dir_limit(vol, dir->noFatChain, dir->dataLength);
    DWORD slotsPerCluster = vol->clusterSize / 32;

    BOOL inSet = FALSE, haveStream = FALSE, done = FALSE;
    EXFAT_ITEM curItem;
    int namePos = 0, nameTargetLen = 0;

    for (guard = 0; !done && guard < limit && cur >= 2 && cur != EXFAT_EOC; guard++)
    {
        if (!exfat_read_cluster(vol, cur, clBuf))
        {
            DebugLog_Write("EXFAT", "DIR_READ_FAIL dirCl=%u curCl=%u noFat=%d guard=%d/%d",
                           dir->firstCluster, cur, dir->noFatChain ? 1 : 0, guard, limit);
            vol->scanError = TRUE;
            if (guard == 0 && !findName) count = -1;
            break;
        }

        DWORD s;
        for (s = 0; s < slotsPerCluster && !done; s++)
        {
            const BYTE* ent = clBuf + s * 32;
            BYTE et = ent[0];

            if (et == 0x00)
            {
                done = TRUE;
            }
            else if (et == 0x85)
            {
                const EXFAT_FILE_ENTRY* fe = (const EXFAT_FILE_ENTRY*)ent;
                memset(&curItem, 0, sizeof(curItem));
                // [비트] 비트 4가 폴더 표시다
                curItem.isDir = ((fe->fileAttributes & 0x10) != 0);
                curItem.modifyTimestamp = fe->modifyTimestamp;
                curItem.dirCluster = cur;
                curItem.entryIndex = s;
                curItem.dirNoFatChain = dir->noFatChain;
                curItem.secondaryCount = fe->secondaryCount;
                namePos = 0;
                nameTargetLen = 0;
                inSet = TRUE;
                haveStream = FALSE;
            }
            else if (inSet && et == 0xC0)
            {
                const EXFAT_STREAM_ENTRY* se = (const EXFAT_STREAM_ENTRY*)ent;
                // [비트] NoFatChain 비트: 클러스터가 이어져 있다
                curItem.noFatChain = ((se->flags & EXFAT_FLAG_NOFAT) != 0);
                curItem.firstCluster = se->firstCluster;
                curItem.dataLength = se->dataLength;
                curItem.validLength = se->validDataLength;
                nameTargetLen = se->nameLength;
                haveStream = TRUE;
            }
            else if (inSet && haveStream && et == 0xC1)
            {
                const EXFAT_NAME_ENTRY* ne = (const EXFAT_NAME_ENTRY*)ent;
                int k;
                for (k = 0; k < 15 && namePos < nameTargetLen; k++)
                    wName[namePos++] = ne->fileName[k];
                if (namePos < nameTargetLen)
                    continue;

                inSet = FALSE;
                exfat_utf16_to_utf8(wName, namePos, curItem.name, sizeof(curItem.name));
                if (findName)
                {
                    if (exfat_stricmp(curItem.name, findName) == 0)
                    {
                        if (foundItem) *foundItem = curItem;
                        count = 1;
                        done = TRUE;
                    }
                }
                else if (outEntries && count < maxEntries)
                {
                    memset(&outEntries[count], 0, sizeof(VFS_DIRENTRY));
                    memcpy(outEntries[count].name, curItem.name, strlen(curItem.name) + 1);
                    outEntries[count].isDir = curItem.isDir;
                    outEntries[count].size = curItem.isDir ? 0 : curItem.dataLength;
                    outEntries[count].mtime = VFS_FromDosTime(curItem.modifyTimestamp);
                    count++;
                    if (count >= maxEntries) done = TRUE;
                }
            }
            else
                inSet = FALSE;
        }

        if (!done) cur = exfat_next_cluster(vol, cur, dir->noFatChain);
    }

    FreeMemory(clBuf);
    FreeMemory(wName);
    return count;
}

/**
 *  경로의 파일이나 폴더 찾기
 *
 *  입력   : vol (EXFAT_VOLUME*) - exFAT 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *  출력   : outItem (EXFAT_ITEM*) - 찾은 항목
 *  반환   : BOOL - 있으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → EXFAT_ReadFileAt() → exfat_resolve_path()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_GetFileSize() → VFS_Stat() → EXFAT_Stat() → exfat_resolve_path()
 *  호출하는 곳 : exfat_split_parent(), EXFAT_ListDir(), EXFAT_Stat(), EXFAT_ReadFileAt(), EXFAT_UpdateBegin(), EXFAT_CreateDir(), EXFAT_Rename()
 *  호출하는 함수 : memset(), exfat_scan_dir()
 */
static BOOL exfat_resolve_path(EXFAT_VOLUME* vol, const char* relPath, EXFAT_ITEM* outItem)
{
    memset(outItem, 0, sizeof(*outItem));
    outItem->isDir = TRUE;
    outItem->firstCluster = vol->rootCluster;
    outItem->noFatChain = FALSE;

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

        EXFAT_ITEM next;
        if (exfat_scan_dir(vol, outItem, comp, &next, NULL, 0) != 1)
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
 *  입력   : vol (EXFAT_VOLUME*) - exFAT 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *  출력   : outParent (EXFAT_ITEM*) - 위 폴더
 *           outLeaf (char*) - 마지막 이름
 *  반환   : BOOL - 위 폴더가 있으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → EXFAT_DeleteFile() → exfat_split_parent()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterClose() → EXFAT_WriteCommit() → exfat_split_parent()
 *  호출하는 곳 : EXFAT_DeleteFile(), EXFAT_WriteCommit(), EXFAT_CreateDir(), EXFAT_DeleteDir(), EXFAT_Rename()
 *  호출하는 함수 : memcpy(), exfat_resolve_path()
 */
static BOOL exfat_split_parent(EXFAT_VOLUME* vol, const char* relPath, EXFAT_ITEM* outParent, char* outLeaf)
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
        memcpy(outLeaf, clean, len + 1);
        return exfat_resolve_path(vol, "", outParent);
    }

    clean[lastSlash] = '\0';
    memcpy(outLeaf, clean + lastSlash + 1, len - lastSlash);
    if (!exfat_resolve_path(vol, clean, outParent) || !outParent->isDir)
        return FALSE;
    return TRUE;
}

/**
 *  폴더 안의 파일 목록 읽기
 *
 *  입력   : vol (EXFAT_VOLUME*) - exFAT 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *           maxEntries (int) - entries의 칸 수
 *  출력   : entries (VFS_DIRENTRY*) - 파일 목록
 *  반환   : int - 파일 수, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_ListDir() → VFS_ListDir() → EXFAT_ListDir()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] VfsListDirCmd() → VFS_ListDirAll() → VFS_ListDir() → EXFAT_ListDir()
 *  호출하는 곳 : VFS_ListDir()
 *  호출하는 함수 : exfat_resolve_path(), exfat_scan_dir()
 */
int EXFAT_ListDir(EXFAT_VOLUME* vol, const char* relPath, VFS_DIRENTRY* entries, int maxEntries)
{
    EXFAT_ITEM dir;
    if (!exfat_resolve_path(vol, relPath, &dir) || !dir.isDir)
        return -1;
    vol->scanError = FALSE;
    return exfat_scan_dir(vol, &dir, NULL, NULL, entries, maxEntries);
}

/**
 *  파일이나 폴더 하나의 정보 얻기
 *
 *  입력   : vol (EXFAT_VOLUME*) - exFAT 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *  출력   : out (VFS_DIRENTRY*) - 이름, 종류, 크기, 바뀐 시각
 *  반환   : BOOL - 있으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_GetFileSize() → VFS_Stat() → EXFAT_Stat()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_GetFileSize() → VFS_Stat() → EXFAT_Stat()
 *  호출하는 곳 : VFS_Stat()
 *  호출하는 함수 : exfat_resolve_path(), memset(), memcpy(), VFS_FromDosTime()
 */
BOOL EXFAT_Stat(EXFAT_VOLUME* vol, const char* relPath, VFS_DIRENTRY* out)
{
    EXFAT_ITEM item;
    if (!exfat_resolve_path(vol, relPath, &item))
        return FALSE;
    memset(out, 0, sizeof(*out));
    memcpy(out->name, item.name, sizeof(out->name));
    out->isDir = item.isDir;
    out->size = item.isDir ? 0 : item.dataLength;
    out->mtime = VFS_FromDosTime(item.modifyTimestamp);
    return TRUE;
}

/**
 *  파일의 중간부터 읽기
 *
 *  기능   : 이어진 클러스터는 한 번에 읽는다. 유효 길이를 넘는 부분은 0으로 채운다
 *  입력   : vol (EXFAT_VOLUME*) - exFAT 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *           offset (QWORD) - 시작 위치
 *           maxLen (QWORD) - 읽을 바이트 수
 *  출력   : buf (void*) - 읽은 데이터
 *           outRead (QWORD*) - 실제로 읽은 바이트 수
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → EXFAT_ReadFileAt()
 *           또는 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetFileVersionInfoSizeA() → ver_load() → VFS_ReadFileAt() → EXFAT_ReadFileAt()
 *  호출하는 곳 : EXFAT_ReadFile(), VFS_ReadFileAt(), VFS_UpdaterWriteAt()
 *  호출하는 함수 : exfat_resolve_path(), memset(), AllocateMemory(), exfat_next_cluster(), BlockDev_Read(), exfat_cluster_lba(), FreeMemory(), memcpy()
 */
BOOL EXFAT_ReadFileAt(EXFAT_VOLUME* vol, const char* relPath, QWORD offset, void* buf, QWORD maxLen, QWORD* outRead)
{
    if (outRead) *outRead = 0;
    EXFAT_ITEM item;
    if (!exfat_resolve_path(vol, relPath, &item) || item.isDir)
        return FALSE;

    if (offset >= item.dataLength)
        return TRUE;

    QWORD avail = item.dataLength - offset;
    QWORD toRead = (avail < maxLen) ? avail : maxLen;
    if (toRead == 0)
        return TRUE;

    BYTE* out = (BYTE*)buf;
    QWORD remaining = toRead;

    // Data behind the valid length was never written
    QWORD valid = (offset >= item.validLength) ? 0 : item.validLength - offset;
    if (valid < remaining)
    {
        QWORD z;
        for (z = valid; z < remaining; )
        {
            QWORD n = remaining - z;
            if (n > 0x1000000) n = 0x1000000;
            memset(out + z, 0, (int)n);
            z += n;
        }
        remaining = valid;
        if (remaining == 0)
        {
            if (outRead) *outRead = toRead;
            return TRUE;
        }
    }

    BYTE* clBuf = (BYTE*)AllocateMemory(vol->clusterSize);
    if (!clBuf) return FALSE;

    DWORD cur = item.firstCluster;
    QWORD index = offset / vol->clusterSize;
    QWORD skipClusters = index;
    DWORD offInCl = (DWORD)(offset % vol->clusterSize);
    if (item.noFatChain)
    {
        cur += (DWORD)skipClusters;
    }
    else
    {
        // Reading on where the last call stopped: no need to follow the chain from the start again
        if (vol->seqFirst >= 2 && vol->seqFirst == item.firstCluster && vol->seqIndex <= skipClusters)
        {
            cur = vol->seqCluster;
            skipClusters -= vol->seqIndex;
        }
        while (skipClusters > 0 && cur >= 2 && cur != EXFAT_EOC)
        {
            cur = exfat_next_cluster(vol, cur, FALSE);
            skipClusters--;
        }
    }

    while (remaining > 0 && cur >= 2 && cur != EXFAT_EOC)
    {
        if (!item.noFatChain)
        {
            vol->seqFirst = item.firstCluster;
            vol->seqIndex = index;
            vol->seqCluster = cur;
        }
        // Read only the sectors that are needed: a cluster can be up to 32 MB
        DWORD clAvail = vol->clusterSize - offInCl;
        DWORD chunk = (remaining < clAvail) ? (DWORD)remaining : clAvail;
        DWORD firstSec = offInCl / vol->bytesPerSector;
        DWORD lastSec = (offInCl + chunk - 1) / vol->bytesPerSector;
        if (cur >= vol->clusterCount + 2 ||
            !BlockDev_Read(vol->dev, exfat_cluster_lba(vol, cur) + firstSec, lastSec - firstSec + 1, clBuf))
        {
            FreeMemory(clBuf);
            return FALSE;
        }
        memcpy(out, clBuf + offInCl % vol->bytesPerSector, chunk);
        out += chunk;
        remaining -= chunk;
        offInCl = 0;
        if (remaining > 0)
        {
            cur = exfat_next_cluster(vol, cur, item.noFatChain);
            index++;
        }
    }

    FreeMemory(clBuf);
    if (remaining) return FALSE;
    if (outRead) *outRead = toRead;
    return TRUE;
}

/**
 *  파일을 처음부터 읽기
 *
 *  입력   : vol (EXFAT_VOLUME*) - exFAT 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *           maxLen (QWORD) - buf의 크기
 *  출력   : buf (void*) - 읽은 데이터
 *           outRead (QWORD*) - 실제로 읽은 바이트 수
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : EXFAT_ReadFileAt()
 */
BOOL EXFAT_ReadFile(EXFAT_VOLUME* vol, const char* relPath, void* buf, QWORD maxLen, QWORD* outRead)
{
    return EXFAT_ReadFileAt(vol, relPath, 0, buf, maxLen, outRead);
}

// =============================================================================
// Entry sets
// =============================================================================
// Read (or write) the whole entry set of an item. set has room for 256 slots.
/**
 *  파일의 칸 묶음 전체를 읽거나 쓰기
 *
 *  입력   : vol (EXFAT_VOLUME*) - exFAT 볼륨
 *           item (const EXFAT_ITEM*) - 폴더에서 찾은 항목
 *           set (BYTE*) - 칸 묶음 (256칸 크기)
 *           write (BOOL) - TRUE면 쓰기
 *  출력   : set (BYTE*) - 칸 묶음 (256칸 크기)
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_FileOp() → VFS_Rename() → EXFAT_Rename() → exfat_entry_set_io()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → EXFAT_WriteCommit() → exfat_update_stream() → exfat_entry_set_io()
 *  호출하는 곳 : exfat_remove_entry(), exfat_update_stream(), EXFAT_Rename()
 *  호출하는 함수 : AllocateMemory(), exfat_read_cluster(), memcpy(), exfat_write_cluster(), exfat_next_cluster(), FreeMemory()
 */
static BOOL exfat_entry_set_io(EXFAT_VOLUME* vol, const EXFAT_ITEM* item, BYTE* set, BOOL write)
{
    BYTE* clBuf = (BYTE*)AllocateMemory(vol->clusterSize);
    if (!clBuf) return FALSE;
    DWORD slotsPerCluster = vol->clusterSize / 32;
    DWORD cur = item->dirCluster, idx = item->entryIndex;
    int total = 1 + item->secondaryCount, done = 0;
    BOOL ok = TRUE;
    while (done < total && ok)
    {
        if (cur < 2 || cur == EXFAT_EOC || !exfat_read_cluster(vol, cur, clBuf)) { ok = FALSE; break; }
        int n = (int)(slotsPerCluster - idx);
        if (n > total - done) n = total - done;
        if (write)
        {
            memcpy(clBuf + idx * 32, set + done * 32, n * 32);
            ok = exfat_write_cluster(vol, cur, clBuf);
        }
        else
            memcpy(set + done * 32, clBuf + idx * 32, n * 32);
        done += n;
        idx = 0;
        if (done < total) cur = exfat_next_cluster(vol, cur, item->dirNoFatChain);
    }
    FreeMemory(clBuf);
    return ok;
}

/**
 *  폴더에서 항목 지우기
 *
 *  입력   : vol (EXFAT_VOLUME*) - exFAT 볼륨
 *           item (const EXFAT_ITEM*) - 폴더에서 찾은 항목
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → EXFAT_DeleteFile() → exfat_remove_entry()
 *           또는 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen() → AMD_SI_App_Open() → app_start() → AMD_SI_3D_Flag() → VFS_DeleteFile() → EXFAT_DeleteFile() → exfat_remove_entry()
 *  호출하는 곳 : EXFAT_DeleteFile(), EXFAT_DeleteDir(), EXFAT_Rename()
 *  호출하는 함수 : AllocateMemory(), exfat_entry_set_io(), FreeMemory()
 */
static BOOL exfat_remove_entry(EXFAT_VOLUME* vol, const EXFAT_ITEM* item)
{
    BYTE* set = (BYTE*)AllocateMemory(256 * 32);
    if (!set) return FALSE;
    BOOL ok = exfat_entry_set_io(vol, item, set, FALSE) && set[0] == 0x85;
    if (ok)
    {
        int i;
        // [비트] 맨 위 비트(사용 중)를 꺼서 지운 칸으로 만든다
        for (i = 0; i <= item->secondaryCount; i++) set[i * 32] &= 0x7F;   // clear InUse
        ok = exfat_entry_set_io(vol, item, set, TRUE);
    }
    FreeMemory(set);
    return ok;
}

/**
 *  이미 있는 항목의 데이터 위치와 크기 바꾸기
 *
 *  입력   : vol (EXFAT_VOLUME*) - exFAT 볼륨
 *           item (const EXFAT_ITEM*) - 폴더에서 찾은 항목
 *           firstCluster (DWORD) - 데이터의 첫 클러스터
 *           len (QWORD) - 바이트 수
 *           noFatChain (BOOL) - TRUE면 클러스터가 이어져 있어 FAT를 보지 않는다
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterClose() → EXFAT_WriteCommit() → exfat_update_stream()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CloseHandle() → VFS_WriteFile() → VFS_WriterClose() → EXFAT_WriteCommit() → exfat_update_stream()
 *  호출하는 곳 : exfat_grow_dir(), EXFAT_WriteCommit()
 *  호출하는 함수 : AllocateMemory(), exfat_entry_set_io(), VFS_ToDosTime(), VFS_Now(), exfat_entry_set_checksum(), FreeMemory()
 */
static BOOL exfat_update_stream(EXFAT_VOLUME* vol, const EXFAT_ITEM* item, DWORD firstCluster, QWORD len, BOOL noFatChain)
{
    BYTE* set = (BYTE*)AllocateMemory(256 * 32);
    if (!set) return FALSE;
    BOOL ok = exfat_entry_set_io(vol, item, set, FALSE) && set[0] == 0x85 && set[32] == 0xC0;
    if (ok)
    {
        EXFAT_STREAM_ENTRY* se = (EXFAT_STREAM_ENTRY*)(set + 32);
        // [비트] 비트 0 = 클러스터가 있음, 비트 1 = FAT를 쓰지 않음(이어져 있음)
        se->flags = EXFAT_FLAG_ALLOC | (noFatChain ? EXFAT_FLAG_NOFAT : 0);
        se->firstCluster = firstCluster;
        se->dataLength = len;
        se->validDataLength = len;
        EXFAT_FILE_ENTRY* fe = (EXFAT_FILE_ENTRY*)set;
        fe->modifyTimestamp = fe->accessTimestamp = VFS_ToDosTime(VFS_Now());
        fe->modify10ms = 0;
        fe->modifyUtcOff = fe->accessUtcOff = EXFAT_UTC_OFFSET;
        fe->setChecksum = exfat_entry_set_checksum(set, (DWORD)(1 + item->secondaryCount) * 32);
        ok = exfat_entry_set_io(vol, item, set, TRUE);
    }
    FreeMemory(set);
    return ok;
}

/**
 *  폴더에 클러스터 하나 붙이기
 *
 *  기능   : 이어진 폴더였으면 이제 FAT로 이어야 하므로 사슬을 새로 적는다
 *  입력   : vol (EXFAT_VOLUME*) - exFAT 볼륨
 *           dir (EXFAT_ITEM*) - 폴더
 *           lastCluster (DWORD) - 지금의 마지막 클러스터
 *           newCluster (DWORD) - 붙일 클러스터
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → EXFAT_CreateDir() → exfat_add_entry() → exfat_grow_dir()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → EXFAT_WriteCommit() → exfat_add_entry() → exfat_grow_dir()
 *  호출하는 곳 : exfat_add_entry()
 *  호출하는 함수 : AllocateMemory(), exfat_link_list(), FreeMemory(), exfat_fat_set(), exfat_update_stream()
 */
static BOOL exfat_grow_dir(EXFAT_VOLUME* vol, EXFAT_ITEM* dir, DWORD lastCluster, DWORD newCluster)
{
    if (dir->noFatChain)
    {
        // Link the clusters in the FAT, because the new one is usually not the next one
        DWORD n = (DWORD)((dir->dataLength + vol->clusterSize - 1) / vol->clusterSize);
        DWORD* list = (DWORD*)AllocateMemory((QWORD)(n + 1) * sizeof(DWORD));
        if (!list) return FALSE;
        DWORD i;
        for (i = 0; i < n; i++) list[i] = dir->firstCluster + i;
        list[n] = newCluster;
        BOOL ok = exfat_link_list(vol, list, n + 1);
        FreeMemory(list);
        if (!ok) return FALSE;
    }
    else if (!exfat_fat_set(vol, newCluster, EXFAT_EOC) || !exfat_fat_set(vol, lastCluster, newCluster))
        return FALSE;

    if (dir->dirCluster < 2)
        return TRUE;    // the root directory has no entry, only a FAT chain
    if (!exfat_update_stream(vol, dir, dir->firstCluster, dir->dataLength + vol->clusterSize, FALSE))
        return FALSE;
    dir->dataLength += vol->clusterSize;
    dir->noFatChain = FALSE;
    return TRUE;
}

/**
 *  폴더에 항목 넣기
 *
 *  기능   : 이어진 빈 칸을 찾고, 없으면 폴더에 클러스터를 하나 더 붙인다
 *  입력   : vol (EXFAT_VOLUME*) - exFAT 볼륨
 *           parent (EXFAT_ITEM*) - 폴더
 *           leaf (const char*) - 마지막 이름
 *           attributes (WORD) - 파일 속성 (0x10 = 폴더, 0x20 = 보통 파일)
 *           firstCluster (DWORD) - 데이터의 첫 클러스터
 *           len (QWORD) - 파일 크기
 *           noFatChain (BOOL) - TRUE면 클러스터가 이어져 있어 FAT를 보지 않는다
 *  출력   : parent (EXFAT_ITEM*) - 폴더
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → EXFAT_CreateDir() → exfat_add_entry()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterClose() → EXFAT_WriteCommit() → exfat_add_entry()
 *  호출하는 곳 : EXFAT_WriteCommit(), EXFAT_CreateDir(), EXFAT_Rename()
 *  호출하는 함수 : exfat_utf8_to_utf16(), memset(), VFS_ToDosTime(), VFS_Now(), exfat_name_hash(), exfat_entry_set_checksum(), AllocateMemory(), exfat_dir_limit(), exfat_read_cluster(), FreeMemory() 외 6개
 */
static BOOL exfat_add_entry(EXFAT_VOLUME* vol, EXFAT_ITEM* parent, const char* leaf, WORD attributes,
                            DWORD firstCluster, QWORD len, BOOL noFatChain)
{
    WORD wName[VFS_MAX_NAME];
    int nameLen = exfat_utf8_to_utf16(leaf, wName, VFS_MAX_NAME);
    if (nameLen <= 0 || nameLen > 255)
        return FALSE;
    int nameEntries = (nameLen + 14) / 15;
    int totalSlots = 2 + nameEntries;
    BYTE setBuf[32 * 19];       // the file, its data and 17 pieces of the name
    memset(setBuf, 0, sizeof(setBuf));

    EXFAT_FILE_ENTRY* fe = (EXFAT_FILE_ENTRY*)(setBuf + 0);
    fe->entryType = 0x85;
    fe->secondaryCount = (BYTE)(1 + nameEntries);
    fe->fileAttributes = attributes;
    DWORD dosTS = VFS_ToDosTime(VFS_Now());
    fe->createTimestamp = dosTS;
    fe->modifyTimestamp = dosTS;
    fe->accessTimestamp = dosTS;
    fe->createUtcOff = fe->modifyUtcOff = fe->accessUtcOff = EXFAT_UTC_OFFSET;

    EXFAT_STREAM_ENTRY* se = (EXFAT_STREAM_ENTRY*)(setBuf + 32);
    se->entryType = 0xC0;
    // [비트] 비트 0 = 클러스터가 있음, 비트 1 = FAT를 쓰지 않음(이어져 있음)
    se->flags = EXFAT_FLAG_ALLOC | (noFatChain ? EXFAT_FLAG_NOFAT : 0);
    se->nameLength = (BYTE)nameLen;
    se->nameHash = exfat_name_hash(wName, nameLen);
    se->validDataLength = len;
    se->firstCluster = firstCluster;
    se->dataLength = len;

    int i;
    for (i = 0; i < nameLen; i++)
        ((EXFAT_NAME_ENTRY*)(setBuf + (2 + i / 15) * 32))->fileName[i % 15] = wName[i];
    for (i = 0; i < nameEntries; i++)
        setBuf[(2 + i) * 32] = 0xC1;
    fe->setChecksum = exfat_entry_set_checksum(setBuf, (DWORD)(totalSlots * 32));

    // Find contiguous free slots (0x00 or not in use) inside a directory cluster
    BYTE* clBuf = (BYTE*)AllocateMemory(vol->clusterSize);
    if (!clBuf) return FALSE;
    DWORD slotsPerCluster = vol->clusterSize / 32;
    DWORD cur = parent->firstCluster;
    DWORD lastCur = cur;
    DWORD guard, limit = exfat_dir_limit(vol, parent->noFatChain, parent->dataLength);
    BOOL ok = TRUE;

    for (guard = 0; guard < limit && cur >= 2 && cur != EXFAT_EOC; guard++)
    {
        lastCur = cur;
        if (!exfat_read_cluster(vol, cur, clBuf))
        {
            FreeMemory(clBuf);
            return FALSE;
        }

        int runStart = -1, runLen = 0;
        BOOL sawEnd = FALSE;
        DWORD s;
        for (s = 0; s < slotsPerCluster; s++)
        {
            BYTE et = clBuf[s * 32];
            if (et == 0x00) sawEnd = TRUE;
            // [비트] 0x00 = 폴더의 끝, 맨 위 비트가 0 = 지운 칸. 둘 다 새로 쓸 수 있다
            if (et == 0x00 || (et & 0x80) == 0)
            {
                if (runStart < 0) runStart = (int)s;
                runLen++;
                if (runLen >= totalSlots)
                {
                    memcpy(clBuf + runStart * 32, setBuf, totalSlots * 32);
                    ok = exfat_write_cluster(vol, cur, clBuf);
                    FreeMemory(clBuf);
                    return ok;
                }
            }
            else
            {
                runStart = -1;
                runLen = 0;
            }
        }
        // 0x00 ends the directory. The entry goes behind this cluster, so these slots become deleted ones.
        if (sawEnd)
        {
            for (s = 0; s < slotsPerCluster; s++)
                if (clBuf[s * 32] == 0x00) clBuf[s * 32] = 0x05;
            if (!exfat_write_cluster(vol, cur, clBuf))
            {
                FreeMemory(clBuf);
                return FALSE;
            }
        }
        cur = exfat_next_cluster(vol, cur, parent->noFatChain);
    }

    // Grow the directory. Fill the cluster before it becomes part of it.
    DWORD newCl = exfat_alloc_cluster(vol);
    ok = FALSE;
    if (newCl >= 2)
    {
        memset(clBuf, 0, vol->clusterSize);
        memcpy(clBuf, setBuf, totalSlots * 32);
        ok = exfat_write_cluster(vol, newCl, clBuf) && exfat_grow_dir(vol, parent, lastCur, newCl);
        if (!ok) exfat_bmp_set_range(vol, newCl, 1, FALSE);
    }
    FreeMemory(clBuf);
    return ok;
}

// =============================================================================
// Write / Create / Delete
// =============================================================================
/**
 *  파일 지우기
 *
 *  입력   : vol (EXFAT_VOLUME*) - exFAT 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → EXFAT_DeleteFile()
 *           또는 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen() → AMD_SI_App_Open() → app_start() → AMD_SI_3D_Flag() → VFS_DeleteFile() → EXFAT_DeleteFile()
 *  호출하는 곳 : VFS_DeleteFile()
 *  호출하는 함수 : exfat_split_parent(), exfat_scan_dir(), exfat_remove_entry(), exfat_free_chain()
 */
BOOL EXFAT_DeleteFile(EXFAT_VOLUME* vol, const char* relPath)
{
    EXFAT_ITEM parent;
    char leaf[VFS_MAX_NAME];
    if (!exfat_split_parent(vol, relPath, &parent, leaf))
        return FALSE;

    EXFAT_ITEM item;
    if (exfat_scan_dir(vol, &parent, leaf, &item, NULL, 0) != 1 || item.isDir)
        return FALSE;

    // The entry goes first: a failure in between only leaves unused clusters behind
    if (!exfat_remove_entry(vol, &item))
        return FALSE;
    exfat_free_chain(vol, item.firstCluster, item.dataLength, item.noFatChain);
    return TRUE;
}

/**
 *  파일을 나누어 쓰기 시작 (클러스터 예약)
 *
 *  입력   : vol (EXFAT_VOLUME*) - exFAT 볼륨
 *           len (QWORD) - 파일 크기
 *           job (VFS_WRITE_JOB*) - 쓰는 중인 파일의 상태
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterOpen() → EXFAT_WriteBegin()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CloseHandle() → VFS_WriteFile() → VFS_WriterOpen() → EXFAT_WriteBegin()
 *  호출하는 곳 : EXFAT_WriteFile(), VFS_WriterOpen()
 *  호출하는 함수 : memset(), AllocateMemory(), exfat_alloc_clusters(), exfat_link_list(), exfat_free_list(), FreeMemory()
 */
BOOL EXFAT_WriteBegin(EXFAT_VOLUME* vol, QWORD len, VFS_WRITE_JOB* job)
{
    memset(job, 0, sizeof(*job));
    job->len = len;
    if (len == 0)
        return TRUE;
    QWORD clusters = (len + vol->clusterSize - 1) / vol->clusterSize;
    if (clusters > vol->clusterCount)
        return FALSE;
    job->map = AllocateMemory(clusters * sizeof(DWORD));
    if (!job->map)
        return FALSE;
    if (exfat_alloc_clusters(vol, (DWORD)clusters, (DWORD*)job->map, &job->contiguous))
    {
        job->count = (DWORD)clusters;
        if (job->contiguous || exfat_link_list(vol, (DWORD*)job->map, job->count))
            return TRUE;
        exfat_free_list(vol, (DWORD*)job->map, job->count);
    }
    FreeMemory(job->map);
    job->map = NULL;
    job->count = 0;
    return FALSE;
}

/**
 *  이미 있는 파일의 중간에 쓸 준비
 *
 *  기능   : 클러스터 목록을 만들어 두고, 그 사이에 아무것도 지워지지 않았으면 다시 쓴다
 *  입력   : vol (EXFAT_VOLUME*) - exFAT 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *           job (VFS_WRITE_JOB*) - 쓰는 중인 파일의 상태
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_WriteFile() → VFS_UpdaterWriteAt() → vfs_updater_begin() → EXFAT_UpdateBegin()
 *  호출하는 곳 : vfs_updater_begin()
 *  호출하는 함수 : exfat_resolve_path(), FreeMemory(), memset(), AllocateMemory(), exfat_next_cluster()
 */
BOOL EXFAT_UpdateBegin(EXFAT_VOLUME* vol, const char* relPath, VFS_WRITE_JOB* job)
{
    EXFAT_ITEM item;
    if (!exfat_resolve_path(vol, relPath, &item) || item.isDir || item.dataLength == 0 ||
        item.validLength != item.dataLength)
        return FALSE;
    if (job->map && job->seq == vol->freeSeq && job->len == item.dataLength && ((DWORD*)job->map)[0] == item.firstCluster)
        return TRUE;
    if (job->map) FreeMemory(job->map);
    memset(job, 0, sizeof(*job));
    QWORD need = (item.dataLength + vol->clusterSize - 1) / vol->clusterSize;
    if (need > vol->clusterCount) return FALSE;
    DWORD* list = (DWORD*)AllocateMemory(need * sizeof(DWORD));
    if (!list) return FALSE;
    DWORD cur = item.firstCluster, i;
    for (i = 0; i < (DWORD)need; i++)
    {
        if (cur < 2 || cur >= vol->clusterCount + 2) { FreeMemory(list); return FALSE; }
        list[i] = cur;
        if (i + 1 < (DWORD)need) cur = exfat_next_cluster(vol, cur, item.noFatChain);
    }
    job->map = list;
    job->count = (DWORD)need;
    job->len = item.dataLength;
    job->seq = vol->freeSeq;
    return TRUE;
}

/**
 *  파일의 한 조각 쓰기
 *
 *  입력   : vol (EXFAT_VOLUME*) - exFAT 볼륨
 *           job (const VFS_WRITE_JOB*) - 쓰는 중인 파일의 상태
 *           offset (QWORD) - 파일 안의 위치 (섹터 크기의 배수)
 *           buf (const void*) - 쓸 데이터
 *           len (QWORD) - 바이트 수
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterWrite() → EXFAT_WriteChunk()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_WriteFile() → VFS_UpdaterWriteAt() → vfs_updater_chunk() → EXFAT_WriteChunk()
 *  호출하는 곳 : EXFAT_WriteFile(), VFS_WriterWrite(), vfs_updater_chunk()
 *  호출하는 함수 : AllocateMemory(), memcpy(), memset(), BlockDev_Write(), exfat_cluster_lba(), FreeMemory()
 */
BOOL EXFAT_WriteChunk(EXFAT_VOLUME* vol, const VFS_WRITE_JOB* job, QWORD offset, const void* buf, QWORD len)
{
    if (offset % vol->bytesPerSector || offset + len > job->len)
        return FALSE;
    const DWORD* list = (const DWORD*)job->map;
    const BYTE* in = (const BYTE*)buf;
    const DWORD bounce = 65536;
    BYTE* tmp = (BYTE*)AllocateMemory(bounce);
    if (!tmp) return FALSE;

    BOOL ok = TRUE;
    while (len > 0 && ok)
    {
        DWORD idx = (DWORD)(offset / vol->clusterSize);
        DWORD inCl = (DWORD)(offset % vol->clusterSize);
        QWORD avail = vol->clusterSize - inCl;
        DWORD n = 1;
        while (avail < bounce && idx + n < job->count && list[idx + n] == list[idx] + n)
        {
            avail += vol->clusterSize;
            n++;
        }
        DWORD chunk = (avail < bounce) ? (DWORD)avail : bounce;
        if (chunk > len) chunk = (DWORD)len;
        DWORD sectors = (chunk + vol->bytesPerSector - 1) / vol->bytesPerSector;
        memcpy(tmp, in, chunk);
        memset(tmp + chunk, 0, sectors * vol->bytesPerSector - chunk);
        ok = BlockDev_Write(vol->dev, exfat_cluster_lba(vol, list[idx]) + inCl / vol->bytesPerSector, sectors, tmp);
        in += chunk;
        offset += chunk;
        len -= chunk;
    }
    FreeMemory(tmp);
    return ok;
}

/**
 *  쓰기를 그만두고 예약한 클러스터 돌려주기
 *
 *  입력   : vol (EXFAT_VOLUME*) - exFAT 볼륨
 *           job (VFS_WRITE_JOB*) - 쓰는 중인 파일의 상태
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterAbort() → EXFAT_WriteAbort()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CloseHandle() → VFS_WriteFile() → VFS_WriterAbort() → EXFAT_WriteAbort()
 *  호출하는 곳 : EXFAT_WriteFile(), VFS_WriterAbort()
 *  호출하는 함수 : exfat_free_list(), FreeMemory()
 */
void EXFAT_WriteAbort(EXFAT_VOLUME* vol, VFS_WRITE_JOB* job)
{
    if (job->map)
    {
        exfat_free_list(vol, (DWORD*)job->map, job->count);
        FreeMemory(job->map);
    }
    job->map = NULL;
    job->count = 0;
}

/**
 *  다 쓴 파일을 폴더에 등록하기
 *
 *  기능   : 같은 이름의 파일이 있으면 위치와 크기를 바꾸고 예전 클러스터를 돌려준다
 *  입력   : vol (EXFAT_VOLUME*) - exFAT 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *           job (VFS_WRITE_JOB*) - 쓰는 중인 파일의 상태
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterClose() → EXFAT_WriteCommit()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CloseHandle() → VFS_WriteFile() → VFS_WriterClose() → EXFAT_WriteCommit()
 *  호출하는 곳 : EXFAT_WriteFile(), VFS_WriterClose()
 *  호출하는 함수 : exfat_split_parent(), exfat_scan_dir(), exfat_update_stream(), exfat_free_chain(), exfat_add_entry(), FreeMemory()
 */
BOOL EXFAT_WriteCommit(EXFAT_VOLUME* vol, const char* relPath, VFS_WRITE_JOB* job)
{
    EXFAT_ITEM parent;
    char leaf[VFS_MAX_NAME];
    if (!exfat_split_parent(vol, relPath, &parent, leaf))
        return FALSE;
    DWORD firstCluster = job->map ? ((DWORD*)job->map)[0] : 0;
    BOOL noFat = job->map && job->contiguous;

    EXFAT_ITEM existing;
    if (exfat_scan_dir(vol, &parent, leaf, &existing, NULL, 0) == 1)
    {
        if (existing.isDir || !exfat_update_stream(vol, &existing, firstCluster, job->len, noFat))
            return FALSE;
        exfat_free_chain(vol, existing.firstCluster, existing.dataLength, existing.noFatChain);
    }
    else if (!exfat_add_entry(vol, &parent, leaf, 0x20, firstCluster, job->len, noFat))
        return FALSE;

    if (job->map) FreeMemory(job->map);
    job->map = NULL;
    job->count = 0;
    return TRUE;
}

/**
 *  파일 전체를 한 번에 쓰기
 *
 *  입력   : vol (EXFAT_VOLUME*) - exFAT 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *           buf (const void*) - 파일 내용
 *           len (QWORD) - 바이트 수
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : EXFAT_WriteBegin(), EXFAT_WriteChunk(), EXFAT_WriteCommit(), EXFAT_WriteAbort()
 */
BOOL EXFAT_WriteFile(EXFAT_VOLUME* vol, const char* relPath, const void* buf, QWORD len)
{
    VFS_WRITE_JOB job;
    if (!EXFAT_WriteBegin(vol, len, &job))
        return FALSE;
    if ((len == 0 || EXFAT_WriteChunk(vol, &job, 0, buf, len)) && EXFAT_WriteCommit(vol, relPath, &job))
        return TRUE;
    EXFAT_WriteAbort(vol, &job);
    return FALSE;
}

/**
 *  폴더 만들기
 *
 *  입력   : vol (EXFAT_VOLUME*) - exFAT 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *  반환   : BOOL - 만들었거나 이미 있으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → EXFAT_CreateDir()
 *           또는 32비트 앱 → [gs_vWoW64WideSigs] h32_SHGetFolderPathA() → user_folder() → VFS_CreateDir() → EXFAT_CreateDir()
 *  호출하는 곳 : VFS_CreateDir()
 *  호출하는 함수 : exfat_resolve_path(), exfat_split_parent(), exfat_alloc_cluster(), AllocateMemory(), memset(), exfat_write_cluster(), FreeMemory(), exfat_add_entry(), exfat_bmp_set_range()
 */
BOOL EXFAT_CreateDir(EXFAT_VOLUME* vol, const char* relPath)
{
    EXFAT_ITEM exist;
    if (exfat_resolve_path(vol, relPath, &exist))
        return exist.isDir;

    EXFAT_ITEM parent;
    char leaf[VFS_MAX_NAME];
    if (!exfat_split_parent(vol, relPath, &parent, leaf))
        return FALSE;

    // One zero-filled cluster
    DWORD newCl = exfat_alloc_cluster(vol);
    if (newCl < 2)
        return FALSE;
    BYTE* clZero = (BYTE*)AllocateMemory(vol->clusterSize);
    BOOL ok = FALSE;
    if (clZero)
    {
        memset(clZero, 0, vol->clusterSize);
        ok = exfat_write_cluster(vol, newCl, clZero);
        FreeMemory(clZero);
    }
    if (ok) ok = exfat_add_entry(vol, &parent, leaf, 0x10, newCl, vol->clusterSize, TRUE);
    if (!ok) exfat_bmp_set_range(vol, newCl, 1, FALSE);
    return ok;
}

/**
 *  빈 폴더 지우기
 *
 *  기능   : 안에 파일이 있으면 지우지 않는다. 지우면 그 파일들의 클러스터가 주인 없이 남기 때문이다
 *  입력   : vol (EXFAT_VOLUME*) - exFAT 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_RemoveDirectoryA() → VFS_DeleteDir() → EXFAT_DeleteDir()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] VfsDeleteFileCmd() → VFS_DeleteRecursive() → vfs_delete_recursive_impl() → VFS_DeleteDir() → EXFAT_DeleteDir()
 *  호출하는 곳 : VFS_DeleteDir()
 *  호출하는 함수 : exfat_split_parent(), exfat_scan_dir(), exfat_remove_entry(), exfat_free_chain()
 */
BOOL EXFAT_DeleteDir(EXFAT_VOLUME* vol, const char* relPath)
{
    EXFAT_ITEM parent;
    char leaf[VFS_MAX_NAME];
    if (!exfat_split_parent(vol, relPath, &parent, leaf))
        return FALSE;

    EXFAT_ITEM item;
    if (exfat_scan_dir(vol, &parent, leaf, &item, NULL, 0) != 1 || !item.isDir)
        return FALSE;

    if (item.firstCluster >= 2)
    {
        VFS_DIRENTRY one;
        vol->scanError = FALSE;
        if (exfat_scan_dir(vol, &item, NULL, NULL, &one, 1) != 0 || vol->scanError)
            return FALSE;
    }

    if (!exfat_remove_entry(vol, &item))
        return FALSE;
    exfat_free_chain(vol, item.firstCluster, item.dataLength, item.noFatChain);
    return TRUE;
}

/**
 *  이름을 바꾸거나 다른 폴더로 옮기기
 *
 *  기능   : 새 이름을 먼저 넣고 옛 이름을 뺀다. 도중에 멈추면 이름이 두 개 남을 수는 있어도 파일이 사라지지는 않는다
 *  입력   : vol (EXFAT_VOLUME*) - exFAT 볼륨
 *           oldPath (const char*) - 지금 경로
 *           newPath (const char*) - 새 경로
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_FileOp() → VFS_Rename() → EXFAT_Rename()
 *  호출하는 곳 : VFS_Rename()
 *  호출하는 함수 : exfat_split_parent(), exfat_scan_dir(), AllocateMemory(), exfat_entry_set_io(), exfat_remove_entry(), exfat_add_entry(), exfat_resolve_path(), exfat_entry_set_checksum(), FreeMemory()
 */
BOOL EXFAT_Rename(EXFAT_VOLUME* vol, const char* oldPath, const char* newPath)
{
    EXFAT_ITEM oldParent, newParent, item, other;
    char oldLeaf[VFS_MAX_NAME], newLeaf[VFS_MAX_NAME];
    if (!exfat_split_parent(vol, oldPath, &oldParent, oldLeaf) || !exfat_split_parent(vol, newPath, &newParent, newLeaf) ||
        exfat_scan_dir(vol, &oldParent, oldLeaf, &item, NULL, 0) != 1)
        return FALSE;
    BOOL sameName = FALSE;          // only capital and small letters change
    if (exfat_scan_dir(vol, &newParent, newLeaf, &other, NULL, 0) == 1)
    {
        if (other.dirCluster != item.dirCluster || other.entryIndex != item.entryIndex) return FALSE;
        sameName = TRUE;
    }

    BYTE* set = (BYTE*)AllocateMemory(256 * 32);
    if (!set) return FALSE;
    BOOL ok = exfat_entry_set_io(vol, &item, set, FALSE) && set[0] == 0x85 && set[32] == 0xC0;
    EXFAT_FILE_ENTRY old = *(EXFAT_FILE_ENTRY*)set;
    EXFAT_STREAM_ENTRY stream = *(EXFAT_STREAM_ENTRY*)(set + 32);
    if (ok && sameName) ok = exfat_remove_entry(vol, &item);
    if (ok && !exfat_add_entry(vol, &newParent, newLeaf, old.fileAttributes, item.firstCluster, item.dataLength, item.noFatChain))
    {
        if (sameName) exfat_add_entry(vol, &oldParent, oldLeaf, old.fileAttributes, item.firstCluster, item.dataLength, item.noFatChain);
        ok = FALSE;
    }
    // The rest of the old entry: dates and how much of the data is valid
    if (ok && exfat_resolve_path(vol, newPath, &other) && exfat_entry_set_io(vol, &other, set, FALSE) && set[0] == 0x85 && set[32] == 0xC0)
    {
        EXFAT_FILE_ENTRY* fe = (EXFAT_FILE_ENTRY*)set;
        EXFAT_STREAM_ENTRY* se = (EXFAT_STREAM_ENTRY*)(set + 32);
        old.secondaryCount = fe->secondaryCount;
        *fe = old;
        se->flags = stream.flags;
        se->validDataLength = stream.validDataLength;
        fe->setChecksum = exfat_entry_set_checksum(set, (DWORD)(1 + other.secondaryCount) * 32);
        exfat_entry_set_io(vol, &other, set, TRUE);
    }
    else ok = FALSE;
    FreeMemory(set);
    // The old directory may have grown by the new entry, so look for the old name again
    if (ok && !sameName)
        ok = exfat_split_parent(vol, oldPath, &oldParent, oldLeaf) &&
             exfat_scan_dir(vol, &oldParent, oldLeaf, &item, NULL, 0) == 1 && exfat_remove_entry(vol, &item);
    return ok;
}
