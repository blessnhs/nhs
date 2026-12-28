/**
 *  파일 : FS/ntfs.c
 *
 *  전체 기능 : NTFS 파일 시스템 읽기/쓰기
 *    NTFS는 모든 파일을 $MFT라는 표의 레코드(보통 1KB)로 관리한다. 레코드 안에는 이름, 날짜, 데이터 같은 "속성"이 들어 있다
 *    작은 데이터는 속성 안에 직접 들어 있고(상주), 큰 데이터는 디스크의 연속 구간 목록(런, run)으로 가리킨다(비상주)
 *    폴더는 이름순으로 정렬된 B+ 트리다. 작은 것은 $INDEX_ROOT에, 큰 것은 $INDEX_ALLOCATION의 4KB 블록에 있다
 *    새 파일은 클러스터 예약 → 데이터 쓰기 → MFT 레코드와 폴더에 등록 순서로 써서, 도중에 멈춰도 원래 파일이 남는다
 *    $LogFile(저널)은 쓰지 않으며, 압축되었거나 암호화된 파일은 읽지 않는다
 *
 *  이 파일을 쓰는 곳 : FS/vfs.c
 */
#include "ntfs.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../DebugLog.h"

// =============================================================================
// On-disk NTFS structures (packed, little-endian)
// =============================================================================
#pragma pack(push, 1)
typedef struct
{
    BYTE  jump[3];
    char  oem[8];                // "NTFS    "
    WORD  bytesPerSector;        // +0x0B
    BYTE  sectorsPerCluster;     // +0x0D
    WORD  reservedSectors;
    BYTE  zero1[3];
    WORD  unused1;
    BYTE  mediaDescriptor;
    WORD  zero2;
    WORD  sectorsPerTrack;
    WORD  numHeads;
    DWORD hiddenSectors;
    DWORD unused2;
    DWORD unused3;
    QWORD totalSectors;          // +0x28
    QWORD mftCluster;            // +0x30
    QWORD mftMirrCluster;        // +0x38
    signed char clustersPerMftRecord;   // +0x40
    BYTE  unused4[3];
    signed char clustersPerIndexBlock;  // +0x44
    BYTE  unused5[3];
    QWORD volumeSerial;
    DWORD checksum;
} NTFS_BOOT_SECTOR;

typedef struct
{
    char  magic[4];              // "FILE"
    WORD  usaOffset;
    WORD  usaCount;
    QWORD lsn;
    WORD  sequenceNumber;
    WORD  hardLinkCount;
    WORD  firstAttrOffset;
    WORD  flags;                 // 0x01=InUse, 0x02=Directory
    DWORD usedSize;
    DWORD allocSize;
    QWORD baseRecord;
    WORD  nextAttrId;
    WORD  align;
    DWORD mftRecordNumber;
} NTFS_MFT_HEADER;

typedef struct
{
    DWORD type;
    DWORD length;
    BYTE  nonResident;
    BYTE  nameLength;
    WORD  nameOffset;
    WORD  flags;
    WORD  attrId;
    union
    {
        struct
        {
            DWORD valueLength;
            WORD  valueOffset;
            BYTE  indexedFlag;
            BYTE  padding;
        } res;
        struct
        {
            QWORD startVCN;
            QWORD lastVCN;
            WORD  runOffset;
            WORD  compUnit;
            DWORD padding;
            QWORD allocSize;
            QWORD realSize;
            QWORD initSize;
        } nonRes;
    };
} NTFS_ATTR_HEADER;

typedef struct
{
    QWORD createTime;
    QWORD modifyTime;
    QWORD mftChangeTime;
    QWORD accessTime;
    DWORD fileAttrs;
    DWORD maxVersions;
    DWORD versionNum;
    DWORD classId;
    DWORD ownerId;
    DWORD securityId;
    QWORD quotaCharged;
    QWORD usn;
} NTFS_STD_INFO;

typedef struct
{
    QWORD parentRef;             // low 48 bits = MFT #, high 16 bits = seq #
    QWORD createTime;
    QWORD modifyTime;
    QWORD mftChangeTime;
    QWORD accessTime;
    QWORD allocSize;
    QWORD realSize;
    DWORD flags;                 // 0x10000000 = directory
    DWORD reparse;
    BYTE  nameLength;            // in UTF-16 code units
    BYTE  nameNamespace;         // 0=POSIX, 1=Win32, 2=DOS, 3=Win32&DOS
    WORD  name[1];
} NTFS_FILENAME_ATTR;

typedef struct
{
    DWORD attrType;              // 0x30 for $I30
    DWORD collationRule;         // 1 = filename
    DWORD indexBlockSize;
    BYTE  clustersPerIndexBlock;
    BYTE  pad[3];
    // Index Node Header immediately follows
    DWORD entriesOffset;         // relative to start of Node Header (+16)
    DWORD totalSize;             // relative to start of Node Header (+16)
    DWORD allocSize;             // relative to start of Node Header (+16)
    BYTE  flags;                 // 0x01 = has $INDEX_ALLOCATION
    BYTE  pad2[3];
} NTFS_INDEX_ROOT;

typedef struct
{
    char  magic[4];              // "INDX"
    WORD  usaOffset;
    WORD  usaCount;
    QWORD lsn;
    QWORD vcn;
    // Index Node Header immediately follows (+24)
    DWORD entriesOffset;         // relative to +24
    DWORD totalSize;             // relative to +24
    DWORD allocSize;             // relative to +24
    BYTE  flags;
    BYTE  pad[3];
} NTFS_INDX_HEADER;

typedef struct
{
    QWORD mftRef;                // low 48 bits = MFT #, high 16 bits = seq #
    WORD  entryLength;
    WORD  keyLength;
    DWORD flags;                 // 0x01=subnode, 0x02=last entry
    // followed by NTFS_FILENAME_ATTR (keyLength bytes), then optional 8-byte subnode VCN
} NTFS_INDEX_ENTRY;
#pragma pack(pop)

#define NTFS_ATTR_STD_INFO      0x10
#define NTFS_ATTR_LIST          0x20
#define NTFS_ATTR_FILENAME      0x30
#define NTFS_ATTR_VOLUME_NAME   0x60
#define NTFS_ATTR_DATA          0x80
#define NTFS_ATTR_INDEX_ROOT    0x90
#define NTFS_ATTR_INDEX_ALLOC   0xA0
#define NTFS_ATTR_BITMAP        0xB0
#define NTFS_ATTR_REPARSE       0xC0
#define NTFS_ATTR_END           0xFFFFFFFF

#define NTFS_MFT_MFT            0
#define NTFS_MFT_VOLUME         3
#define NTFS_MFT_ROOT           5
#define NTFS_MFT_BITMAP         6
#define NTFS_MFT_UPCASE         10
#define NTFS_MFT_FIRST_USER     24


// =============================================================================
// String helpers (UTF-16LE <-> ASCII, case-insensitive comparison)
// =============================================================================
/**
 *  영문 소문자를 대문자로
 *
 *  입력   : c (char) - 글자
 *  반환   : char - 대문자
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_ListDir() → VFS_ListDir() → NTFS_ListDir() → ntfs_walk_dir() → ntfs_scan_node() → ntfs_stricmp() → ntfs_toupper()
 *           또는 부트로더 → START → Main() → … → ntfs_resolve_path() → ntfs_walk_dir() → ntfs_scan_node() → ntfs_stricmp() → ntfs_toupper()
 *  호출하는 곳 : ntfs_stricmp()
 */
static char ntfs_toupper(char c)
{
    if (c >= 'a' && c <= 'z') return (char)(c - 'a' + 'A');
    return c;
}

// $UpCase of the first volume: the names in a directory are sorted with it. All volumes have the same table.
static WORD* g_ntfsUpcase = NULL;

/**
 *  유니코드 글자를 대문자로 ($UpCase 표 사용)
 *
 *  기능   : 폴더 안의 이름이 이 표로 정렬되어 있어서 같은 표로 비교해야 한다
 *  입력   : w (WORD) - 글자
 *  반환   : WORD - 대문자
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → NTFS_CreateDir() → ntfs_dir_insert_entry() → ntfs_cmp_entries() → ntfs_cmp_utf16_ci() → ntfs_upcase_w()
 *           또는 부트로더 → START → Main() → … → NTFS_WriteCommit() → ntfs_dir_insert_entry() → ntfs_cmp_entries() → ntfs_cmp_utf16_ci() → ntfs_upcase_w()
 *  호출하는 곳 : ntfs_cmp_utf16_ci()
 */
static WORD ntfs_upcase_w(WORD w)
{
    if (w < 0x80) return (w >= 'a' && w <= 'z') ? (WORD)(w - 'a' + 'A') : w;
    return g_ntfsUpcase ? g_ntfsUpcase[w] : w;
}

/**
 *  이름이 그대로 8.3 짧은 이름이 될 수 있는가
 *
 *  입력   : name (const char*) - 이름
 *  반환   : BOOL - 대문자, 숫자, _, -만 쓴 8.3 이름이면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_FileOp() → VFS_Rename() → NTFS_Rename() → ntfs_is_dos_name()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_build_record() → ntfs_is_dos_name()
 *  호출하는 곳 : ntfs_dir_insert_entry(), ntfs_build_record(), NTFS_Rename()
 */
static BOOL ntfs_is_dos_name(const char* name)
{
    int base = 0, ext = -1;
    for (; *name; name++)
    {
        char c = *name;
        if (c == '.')
        {
            if (ext >= 0 || base == 0) return FALSE;
            ext = 0;
        }
        else if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return FALSE;
        else if (ext >= 0) ext++;
        else base++;
    }
    return base > 0 && base <= 8 && ext != 0 && ext <= 3;
}

/**
 *  UTF-16 이름을 UTF-8로 바꾸기
 *
 *  입력   : src (const WORD*) - UTF-16 글자들
 *           len (int) - 글자 수
 *           dstMax (int) - dst의 크기
 *  출력   : dst (char*) - UTF-8 문자열
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → NTFS_Mount() → ntfs_utf16_to_ascii()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → NTFS_Mount() → ntfs_utf16_to_ascii()
 *  호출하는 곳 : NTFS_Mount(), ntfs_scan_node()
 */
static void ntfs_utf16_to_ascii(const WORD* src, int len, char* dst, int dstMax)
{
    int i, out = 0;
    for (i = 0; i < len && out < dstMax - 1; i++)
    {
        WORD ch = src[i];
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
 *  UTF-8 이름을 UTF-16으로 바꾸기
 *
 *  입력   : src (const char*) - UTF-8 문자열
 *           maxChars (int) - dst의 칸 수
 *  출력   : dst (WORD*) - UTF-16 글자들
 *  반환   : int - 글자 수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_FileOp() → VFS_Rename() → NTFS_Rename() → ntfs_ascii_to_utf16()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_build_record() → ntfs_ascii_to_utf16()
 *  호출하는 곳 : ntfs_find_sorted(), ntfs_dir_insert_entry(), ntfs_build_record(), NTFS_Rename()
 */
static int ntfs_ascii_to_utf16(const char* src, WORD* dst, int maxChars)
{
    int i = 0, out = 0;
    while (src[i] && out < maxChars)
    {
        BYTE c = (BYTE)src[i];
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
            dst[out++] = (WORD)'?';
            i++;
        }
    }
    return out;
}

/**
 *  대소문자 구분 없이 문자열 비교
 *
 *  입력   : a (const char*) - 첫 번째 문자열
 *           b (const char*) - 두 번째 문자열
 *  반환   : int - 같으면 0, a가 앞이면 음수, 뒤면 양수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_ListDir() → VFS_ListDir() → NTFS_ListDir() → ntfs_walk_dir() → ntfs_scan_node() → ntfs_stricmp()
 *           또는 부트로더 → START → Main() → … → NTFS_WriteCommit() → ntfs_resolve_path() → ntfs_walk_dir() → ntfs_scan_node() → ntfs_stricmp()
 *  호출하는 곳 : ntfs_scan_node()
 *  호출하는 함수 : ntfs_toupper()
 */
static int ntfs_stricmp(const char* a, const char* b)
{
    while (*a && *b)
    {
        char ca = ntfs_toupper(*a++);
        char cb = ntfs_toupper(*b++);
        if (ca != cb) return (int)(BYTE)ca - (int)(BYTE)cb;
    }
    return (int)(BYTE)ntfs_toupper(*a) - (int)(BYTE)ntfs_toupper(*b);
}

/**
 *  대소문자 구분 없이 UTF-16 이름 비교 (폴더의 정렬 순서)
 *
 *  입력   : a (const WORD*) - 첫 번째 이름
 *           lenA (int) - 첫 번째 이름의 글자 수
 *           b (const WORD*) - 두 번째 이름
 *           lenB (int) - 두 번째 이름의 글자 수
 *  반환   : int - 같으면 0, a가 앞이면 -1, 뒤면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → NTFS_CreateDir() → ntfs_dir_insert_entry() → ntfs_cmp_entries() → ntfs_cmp_utf16_ci()
 *           또는 부트로더 → START → Main() → … → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_dir_insert_entry() → ntfs_cmp_entries() → ntfs_cmp_utf16_ci()
 *  호출하는 곳 : ntfs_find_sorted(), ntfs_cmp_entries()
 *  호출하는 함수 : ntfs_upcase_w()
 */
static int ntfs_cmp_utf16_ci(const WORD* a, int lenA, const WORD* b, int lenB)
{
    int minLen = (lenA < lenB) ? lenA : lenB;
    int i;
    for (i = 0; i < minLen; i++)
    {
        WORD wa = ntfs_upcase_w(a[i]);
        WORD wb = ntfs_upcase_w(b[i]);
        if (wa != wb)
            return (wa < wb) ? -1 : 1;
    }
    if (lenA != lenB)
        return (lenA < lenB) ? -1 : 1;
    return 0;
}

// =============================================================================
// USA (Update Sequence Array) Fixup
// =============================================================================
/**
 *  읽은 블록의 고침 번호 확인하고 원래 값 되돌리기
 *
 *  기능   : NTFS는 섹터마다 마지막 2바이트를 같은 번호로 바꾸어 쓴다. 번호가 다르면 쓰다가 전원이 꺼진 블록이다
 *  입력   : buf (BYTE*) - 읽은 블록
 *           bufSize (DWORD) - 블록 크기
 *           usaOffset (WORD) - 원래 값 배열의 위치
 *           usaCount (WORD) - 배열의 칸 수 (번호 1칸 + 섹터 수)
 *  출력   : buf (BYTE*) - 읽은 블록
 *  반환   : BOOL - 모든 섹터의 번호가 맞으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → NTFS_Mount() → ntfs_read_mft_record() → ntfs_apply_fixup_read()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → NTFS_ReadFileAt() → ntfs_read_mft_record() → ntfs_apply_fixup_read()
 *  호출하는 곳 : ntfs_read_mft_record(), ntfs_dir_read_block()
 */
static BOOL ntfs_apply_fixup_read(BYTE* buf, DWORD bufSize, WORD usaOffset, WORD usaCount)
{
    if (usaCount < 2 || (DWORD)usaOffset + (DWORD)usaCount * 2 > bufSize)
        return FALSE;
    WORD* usa = (WORD*)(buf + usaOffset);
    WORD usn = usa[0];
    DWORD sectors = usaCount - 1;
    DWORD s;
    for (s = 0; s < sectors; s++)
    {
        DWORD endOff = (s + 1) * 512 - 2;
        if (endOff + 2 > bufSize)
            break;
        WORD* secEnd = (WORD*)(buf + endOff);
        if (*secEnd != usn)
            return FALSE;
        *secEnd = usa[1 + s];
    }
    return TRUE;
}

/**
 *  쓰기 전에 섹터 끝을 새 고침 번호로 바꾸기
 *
 *  입력   : buf (BYTE*) - 쓸 블록
 *           bufSize (DWORD) - 블록 크기
 *           usaOffset (WORD) - 원래 값 배열의 위치
 *           usaCount (WORD) - 배열의 칸 수
 *  출력   : buf (BYTE*) - 쓸 블록
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → NTFS_CreateDir() → ntfs_write_mft_record() → ntfs_apply_fixup_write()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_write_mft_record() → ntfs_apply_fixup_write()
 *  호출하는 곳 : ntfs_write_mft_record(), ntfs_grow_mft(), ntfs_dir_write_block(), ntfs_close_node()
 */
static void ntfs_apply_fixup_write(BYTE* buf, DWORD bufSize, WORD usaOffset, WORD usaCount)
{
    if (usaCount < 2 || (DWORD)usaOffset + (DWORD)usaCount * 2 > bufSize)
        return;
    WORD* usa = (WORD*)(buf + usaOffset);
    WORD usn = usa[0] + 1;
    if (usn == 0 || usn == 0xFFFF)
        usn = 1;
    usa[0] = usn;
    DWORD sectors = usaCount - 1;
    DWORD s;
    for (s = 0; s < sectors; s++)
    {
        DWORD endOff = (s + 1) * 512 - 2;
        if (endOff + 2 > bufSize)
            break;
        WORD* secEnd = (WORD*)(buf + endOff);
        usa[1 + s] = *secEnd;
        *secEnd = usn;
    }
}

// =============================================================================
// Data Runs decoding / encoding & cluster I/O
// =============================================================================
/**
 *  압축해 적은 런 목록 풀기
 *
 *  기능   : 런 하나는 "길이 바이트 수와 위치 바이트 수(1바이트) + 길이 + 앞 런과의 거리(부호 있음)"로 적혀 있다
 *  입력   : runData (const BYTE*) - 디스크에 적힌 런 목록
 *           maxBytes (DWORD) - runData의 바이트 수
 *           maxRuns (int) - runs의 칸 수
 *  출력   : runs (NTFS_RUN*) - 풀어낸 런 목록
 *  반환   : int - 런의 수
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → NTFS_Mount() → ntfs_decode_runs()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → NTFS_Mount() → ntfs_decode_runs()
 *  호출하는 곳 : ntfs_stream_add(), NTFS_Mount()
 */
static int ntfs_decode_runs(const BYTE* runData, DWORD maxBytes, NTFS_RUN* runs, int maxRuns)
{
    DWORD pos = 0;
    int count = 0;
    long long curLCN = 0;

    while (pos < maxBytes && count < maxRuns)
    {
        BYTE hdr = runData[pos++];
        if (hdr == 0)
            break;
        // [비트] 아래 4비트: 길이를 적은 바이트 수
        BYTE lenSize = hdr & 0x0F;
        // [비트] 위 4비트: 위치를 적은 바이트 수. 0이면 내용이 없는 구간(sparse)이다
        BYTE offSize = (hdr >> 4) & 0x0F;
        if (lenSize == 0 || lenSize > 8 || offSize > 8 || pos + lenSize + offSize > maxBytes)
            break;

        QWORD runLen = 0;
        int i;
        for (i = 0; i < lenSize; i++)
            // [비트] 바이트를 낮은 자리부터 이어 붙인다
            runLen |= ((QWORD)runData[pos++]) << (i * 8);

        long long delta = 0;
        if (offSize > 0)
        {
            for (i = 0; i < offSize; i++)
                // [비트] 바이트를 낮은 자리부터 이어 붙인다
                delta |= ((long long)runData[pos++]) << (i * 8);
            // Sign-extend
            // [비트] 맨 위 비트가 1이면 음수다
            if (offSize < 8 && (delta & (1LL << (offSize * 8 - 1))))
                // [비트] 남은 위쪽 비트를 모두 1로 채워 음수로 만든다(부호 확장)
                delta |= (~0ULL << (offSize * 8));
        }

        if (offSize > 0)
        {
            curLCN += delta;
            if (curLCN < 0)
                break;
        }
        runs[count].lcn = (offSize == 0) ? 0 : (QWORD)curLCN;
        runs[count].length = runLen;
        count++;
    }
    return count;
}

/**
 *  런 목록을 디스크에 적는 모양으로 만들기
 *
 *  입력   : runs (const NTFS_RUN*) - 런 목록 (시작 클러스터와 길이)
 *           runCount (int) - 런의 수
 *           maxOut (DWORD) - outBuf의 크기
 *  출력   : outBuf (BYTE*) - 만든 목록
 *  반환   : DWORD - 바이트 수, 자리가 모자라면 0
 *  콜스택 : 부트로더 → START → Main() → … → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_set_job_data() → ntfs_make_nonresident() → ntfs_encode_runs()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CloseHandle() → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_set_job_data() → ntfs_make_nonresident() → ntfs_encode_runs()
 *  호출하는 곳 : ntfs_make_nonresident()
 */
static DWORD ntfs_encode_runs(const NTFS_RUN* runs, int runCount, BYTE* outBuf, DWORD maxOut)
{
    DWORD pos = 0;
    long long prevLCN = 0;
    int r;
    for (r = 0; r < runCount; r++)
    {
        QWORD len = runs[r].length;
        long long delta = (long long)runs[r].lcn - prevLCN;
        prevLCN = (long long)runs[r].lcn;

        // Minimal unsigned byte count for len (with MSB bit 7 = 0 so always positive)
        BYTE lenSize = 1;
        QWORD tmp = len;
        while ((tmp > 0x7FULL) && lenSize < 8)
        {
            // [비트] 한 바이트씩 줄이며 길이에 필요한 바이트 수를 센다
            tmp >>= 8;
            lenSize++;
        }

        // Minimal signed byte count for delta
        BYTE offSize = 1;
        while (offSize < 8)
        {
            // [비트] 이 바이트 수로 나타낼 수 있는 가장 작은 음수
            long long minV = -(1LL << (offSize * 8 - 1));
            // [비트] 이 바이트 수로 나타낼 수 있는 가장 큰 양수
            long long maxV = (1LL << (offSize * 8 - 1)) - 1;
            if (delta >= minV && delta <= maxV)
                break;
            offSize++;
        }

        if (pos + 1 + lenSize + offSize + 1 > maxOut)
            return 0;

        // [비트] 위 4비트에 위치의 바이트 수, 아래 4비트에 길이의 바이트 수를 넣는다
        outBuf[pos++] = (BYTE)((offSize << 4) | lenSize);
        int i;
        for (i = 0; i < lenSize; i++)
            // [비트] 길이를 낮은 바이트부터 적는다
            outBuf[pos++] = (BYTE)((len >> (i * 8)) & 0xFF);
        for (i = 0; i < offSize; i++)
            // [비트] 앞 런과의 거리를 낮은 바이트부터 적는다
            outBuf[pos++] = (BYTE)(((QWORD)delta >> (i * 8)) & 0xFF);
    }
    if (pos < maxOut)
        outBuf[pos++] = 0x00;
    return pos;
}

/**
 *  클러스터 읽기
 *
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           lcn (QWORD) - 디스크의 클러스터 번호
 *           count (DWORD) - 클러스터 수
 *  출력   : buf (void*) - 읽은 데이터
 *  반환   : BOOL - 성공하면 TRUE. 볼륨 밖이면 로그를 남기고 FALSE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetDiskFreeSpaceA() → VFS_GetSpace() → NTFS_GetFreeBytes() → ntfs_read_runs() → ntfs_read_clusters()
 *           또는 부트로더 → START → Main() → … → VFS_RescanAll() → NTFS_Mount() → ntfs_read_mft_record() → ntfs_read_runs() → ntfs_read_clusters()
 *  호출하는 곳 : ntfs_read_runs(), ntfs_write_runs()
 *  호출하는 함수 : DebugLog_Write(), BlockDev_Read()
 */
static BOOL ntfs_read_clusters(NTFS_VOLUME* vol, QWORD lcn, DWORD count, void* buf)
{
    if (!vol || !vol->dev || count == 0 || vol->sectorsPerCluster == 0)
        return FALSE;
    if (lcn >= vol->totalClusters || (QWORD)count > vol->totalClusters - lcn)
    {
        DebugLog_Write("NTFS", "READ_CL_OOB lcn=%lu cnt=%u total=%lu", lcn, count, vol->totalClusters);
        return FALSE;
    }
    QWORD lba = vol->partStartLBA + lcn * vol->sectorsPerCluster;
    return BlockDev_Read(vol->dev, lba, count * vol->sectorsPerCluster, buf);
}

/**
 *  클러스터 쓰기
 *
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           lcn (QWORD) - 디스크의 클러스터 번호
 *           count (DWORD) - 클러스터 수
 *           buf (const void*) - 쓸 데이터
 *  반환   : BOOL - 성공하면 TRUE. 볼륨 밖이면 로그를 남기고 FALSE
 *  콜스택 : 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterWrite() → NTFS_WriteChunk() → ntfs_write_runs() → ntfs_write_clusters()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_WriteFile() → VFS_UpdaterWriteAt() → vfs_updater_chunk() → NTFS_WriteChunk() → ntfs_write_runs() → ntfs_write_clusters()
 *  호출하는 곳 : ntfs_write_runs()
 *  호출하는 함수 : DebugLog_Write(), BlockDev_Write()
 */
static BOOL ntfs_write_clusters(NTFS_VOLUME* vol, QWORD lcn, DWORD count, const void* buf)
{
    if (!vol || !vol->dev || count == 0 || vol->sectorsPerCluster == 0)
        return FALSE;
    if (lcn >= vol->totalClusters || (QWORD)count > vol->totalClusters - lcn)
    {
        DebugLog_Write("NTFS", "WRITE_CL_OOB lcn=%lu cnt=%u total=%lu", lcn, count, vol->totalClusters);
        return FALSE;
    }
    QWORD lba = vol->partStartLBA + lcn * vol->sectorsPerCluster;
    return BlockDev_Write(vol->dev, lba, count * vol->sectorsPerCluster, buf);
}

/**
 *  런 목록이 가리키는 데이터의 일부 읽기
 *
 *  기능   : 클러스터 경계에 맞는 가운데 부분은 한 번에 크게 읽고, 앞뒤 조각만 버퍼를 거친다. 내용이 없는 구간은 0으로 채운다
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           runs (const NTFS_RUN*) - 런 목록 (시작 클러스터와 길이)
 *           runCount (int) - 런의 수
 *           byteOffset (QWORD) - 데이터 안의 시작 위치
 *           byteLen (QWORD) - 읽을 바이트 수
 *  출력   : dst (void*) - 읽은 데이터
 *  반환   : BOOL - 모두 읽었으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetDiskFreeSpaceA() → VFS_GetSpace() → NTFS_GetFreeBytes() → ntfs_read_runs()
 *           또는 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → NTFS_Mount() → ntfs_read_mft_record() → ntfs_read_runs()
 *  호출하는 곳 : ntfs_read_mft_record(), ntfs_stream_read(), ntfs_bmp_set_range(), NTFS_GetFreeBytes(), ntfs_find_free(), ntfs_dir_read_block()
 *  호출하는 함수 : AllocateMemory(), memset(), ntfs_read_clusters(), FreeMemory(), memcpy()
 */
static BOOL ntfs_read_runs(NTFS_VOLUME* vol, const NTFS_RUN* runs, int runCount,
                           QWORD byteOffset, QWORD byteLen, void* dst)
{
    BYTE* out = (BYTE*)dst;
    BYTE* clBuf = (BYTE*)AllocateMemory(vol->clusterSize);
    if (!clBuf)
        return FALSE;

    QWORD curVcnByte = 0;
    QWORD remaining = byteLen;
    QWORD targetOff = byteOffset;
    int r;

    for (r = 0; r < runCount && remaining > 0; r++)
    {
        QWORD runBytes = runs[r].length * vol->clusterSize;
        if (targetOff >= curVcnByte + runBytes)
        {
            curVcnByte += runBytes;
            continue;
        }

        QWORD offInRun = targetOff - curVcnByte;
        QWORD clIdx = offInRun / vol->clusterSize;
        DWORD offInCl = (DWORD)(offInRun % vol->clusterSize);
        DWORD maxBatchCl = 65536U / vol->clusterSize;
        if (maxBatchCl < 1) maxBatchCl = 1;

        while (clIdx < runs[r].length && remaining > 0)
        {
            // Fast path: batch-read contiguous full clusters directly into dst (up to 64KB = 128 sectors)
            if (offInCl == 0 && remaining >= vol->clusterSize)
            {
                QWORD remRunCl = runs[r].length - clIdx;
                QWORD remFullCl = remaining / vol->clusterSize;
                DWORD batchCl = (DWORD)((remRunCl < remFullCl) ? remRunCl : remFullCl);
                if (batchCl > maxBatchCl) batchCl = maxBatchCl;
                QWORD batchBytes = (QWORD)batchCl * vol->clusterSize;

                if (runs[r].lcn == 0)
                {
                    memset(out, 0, (size_t)batchBytes);
                }
                else if (!ntfs_read_clusters(vol, runs[r].lcn + clIdx, batchCl, out))
                {
                    FreeMemory(clBuf);
                    return FALSE;
                }
                out += batchBytes;
                targetOff += batchBytes;
                remaining -= batchBytes;
                clIdx += batchCl;
                continue;
            }

            if (runs[r].lcn == 0)
            {
                memset(clBuf, 0, vol->clusterSize);
            }
            else if (!ntfs_read_clusters(vol, runs[r].lcn + clIdx, 1, clBuf))
            {
                FreeMemory(clBuf);
                return FALSE;
            }
            DWORD avail = vol->clusterSize - offInCl;
            DWORD toCopy = (remaining < avail) ? (DWORD)remaining : avail;
            memcpy(out, clBuf + offInCl, toCopy);
            out += toCopy;
            targetOff += toCopy;
            remaining -= toCopy;
            clIdx++;
            offInCl = 0;
        }
        curVcnByte += runBytes;
    }

    FreeMemory(clBuf);
    return (remaining == 0);
}

/**
 *  런 목록이 가리키는 데이터의 일부 쓰기
 *
 *  기능   : 클러스터 경계에 맞지 않는 앞뒤 조각은 원래 내용을 읽어 합친 뒤 쓴다
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           runs (const NTFS_RUN*) - 런 목록 (시작 클러스터와 길이)
 *           runCount (int) - 런의 수
 *           byteOffset (QWORD) - 데이터 안의 시작 위치
 *           byteLen (QWORD) - 쓸 바이트 수
 *           src (const void*) - 쓸 데이터
 *  반환   : BOOL - 모두 썼으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterWrite() → NTFS_WriteChunk() → ntfs_write_runs()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_WriteFile() → VFS_UpdaterWriteAt() → vfs_updater_chunk() → NTFS_WriteChunk() → ntfs_write_runs()
 *  호출하는 곳 : ntfs_write_mft_record(), ntfs_bmp_set_range(), ntfs_grow_mft_bitmap(), ntfs_grow_mft(), ntfs_mft_bitmap_alloc(), ntfs_mft_bitmap_free(), ntfs_dir_write_block(), ntfs_dir_rebuild() 외 2곳
 *  호출하는 함수 : AllocateMemory(), ntfs_write_clusters(), FreeMemory(), ntfs_read_clusters(), memcpy()
 */
static BOOL ntfs_write_runs(NTFS_VOLUME* vol, const NTFS_RUN* runs, int runCount,
                            QWORD byteOffset, QWORD byteLen, const void* src)
{
    const BYTE* in = (const BYTE*)src;
    BYTE* clBuf = (BYTE*)AllocateMemory(vol->clusterSize);
    if (!clBuf)
        return FALSE;

    QWORD curVcnByte = 0;
    QWORD remaining = byteLen;
    QWORD targetOff = byteOffset;
    int r;

    for (r = 0; r < runCount && remaining > 0; r++)
    {
        QWORD runBytes = runs[r].length * vol->clusterSize;
        if (targetOff >= curVcnByte + runBytes)
        {
            curVcnByte += runBytes;
            continue;
        }

        QWORD offInRun = targetOff - curVcnByte;
        QWORD clIdx = offInRun / vol->clusterSize;
        DWORD offInCl = (DWORD)(offInRun % vol->clusterSize);
        DWORD maxBatchCl = 65536U / vol->clusterSize;
        if (maxBatchCl < 1) maxBatchCl = 1;

        while (clIdx < runs[r].length && remaining > 0)
        {
            // Fast path: batch-write contiguous full clusters (up to 64KB = 128 sectors)
            if (offInCl == 0 && remaining >= vol->clusterSize)
            {
                QWORD remRunCl = runs[r].length - clIdx;
                QWORD remFullCl = remaining / vol->clusterSize;
                DWORD batchCl = (DWORD)((remRunCl < remFullCl) ? remRunCl : remFullCl);
                if (batchCl > maxBatchCl) batchCl = maxBatchCl;
                QWORD batchBytes = (QWORD)batchCl * vol->clusterSize;

                if (!ntfs_write_clusters(vol, runs[r].lcn + clIdx, batchCl, in))
                {
                    FreeMemory(clBuf);
                    return FALSE;
                }
                in += batchBytes;
                targetOff += batchBytes;
                remaining -= batchBytes;
                clIdx += batchCl;
                continue;
            }

            DWORD avail = vol->clusterSize - offInCl;
            DWORD toCopy = (remaining < avail) ? (DWORD)remaining : avail;
            if (offInCl != 0 || toCopy < vol->clusterSize)
            {
                if (!ntfs_read_clusters(vol, runs[r].lcn + clIdx, 1, clBuf))
                {
                    FreeMemory(clBuf);
                    return FALSE;
                }
            }
            memcpy(clBuf + offInCl, in, toCopy);
            if (!ntfs_write_clusters(vol, runs[r].lcn + clIdx, 1, clBuf))
            {
                FreeMemory(clBuf);
                return FALSE;
            }
            in += toCopy;
            targetOff += toCopy;
            remaining -= toCopy;
            clIdx++;
            offInCl = 0;
        }
        curVcnByte += runBytes;
    }

    FreeMemory(clBuf);
    return (remaining == 0);
}

// =============================================================================
// MFT Record I/O & Attribute Lookup
// =============================================================================
/**
 *  MFT 레코드 하나 읽기
 *
 *  기능   : $MFT의 런 목록을 아직 모르면(마운트할 때) 부트 섹터가 알려 준 위치에서 읽는다
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           mftNum (QWORD) - MFT 레코드 번호
 *  출력   : outBuf (BYTE*) - 레코드 (고침 번호를 되돌린 내용)
 *  반환   : BOOL - "FILE" 표시와 고침 번호가 맞으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → NTFS_Mount() → ntfs_read_mft_record()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → NTFS_ReadFileAt() → ntfs_read_mft_record()
 *  호출하는 곳 : ntfs_open_stream(), ntfs_mft_bitmap_alloc(), ntfs_mft_bitmap_free(), NTFS_Mount(), ntfs_get_file_real_size(), ntfs_dir_open(), NTFS_Stat(), NTFS_ReadFileAt() 외 9곳
 *  호출하는 함수 : ntfs_read_runs(), DebugLog_Write(), BlockDev_Read(), memcmp(), ntfs_apply_fixup_read()
 */
static BOOL ntfs_read_mft_record(NTFS_VOLUME* vol, QWORD mftNum, BYTE* outBuf)
{
    QWORD byteOff = mftNum * vol->mftRecordSize;
    if (vol->mftRunCount > 0)
    {
        if (!ntfs_read_runs(vol, vol->mftRuns, vol->mftRunCount, byteOff, vol->mftRecordSize, outBuf))
        {
            DebugLog_Write("NTFS", "MFT_READ_FAIL mft=%lu runs=%d mftSz=%lu", mftNum, vol->mftRunCount, vol->mftSizeBytes);
            return FALSE;
        }
    }
    else
    {
        QWORD lba = vol->partStartLBA + vol->mftCluster * vol->sectorsPerCluster + (byteOff / vol->bytesPerSector);
        DWORD secs = vol->mftRecordSize / vol->bytesPerSector;
        if (!BlockDev_Read(vol->dev, lba, secs, outBuf))
        {
            DebugLog_Write("NTFS", "MFT_RAW_FAIL mft=%lu lba=%lu", mftNum, lba);
            return FALSE;
        }
    }

    NTFS_MFT_HEADER* hdr = (NTFS_MFT_HEADER*)outBuf;
    if (memcmp(hdr->magic, "FILE", 4) != 0)
    {
        DebugLog_Write("NTFS", "MFT_BAD_MAGIC mft=%lu", mftNum);
        return FALSE;
    }
    if (!ntfs_apply_fixup_read(outBuf, vol->mftRecordSize, hdr->usaOffset, hdr->usaCount))
    {
        DebugLog_Write("NTFS", "MFT_FIXUP_FAIL mft=%lu usaOff=%u usaCnt=%u", mftNum, hdr->usaOffset, hdr->usaCount);
        return FALSE;
    }
    return TRUE;
}

/**
 *  MFT 레코드 하나 쓰기
 *
 *  기능   : 앞쪽 4개 레코드는 $MFTMirr(복사본)에도 쓴다
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           mftNum (QWORD) - MFT 레코드 번호
 *           inBuf (const BYTE*) - 레코드. 복사본에 고침 번호를 넣으므로 바뀌지 않는다
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → NTFS_CreateDir() → ntfs_write_mft_record()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_write_mft_record()
 *  호출하는 곳 : ntfs_grow_mft(), ntfs_mft_bitmap_alloc(), ntfs_mft_bitmap_free(), ntfs_dir_rebuild(), ntfs_dir_insert_entry(), ntfs_dir_update_or_remove(), ntfs_release_record(), NTFS_WriteCommit() 외 2곳
 *  호출하는 함수 : AllocateMemory(), memcpy(), ntfs_apply_fixup_write(), ntfs_write_runs(), BlockDev_Write(), FreeMemory()
 */
static BOOL ntfs_write_mft_record(NTFS_VOLUME* vol, QWORD mftNum, const BYTE* inBuf)
{
    BYTE* tmp = (BYTE*)AllocateMemory(vol->mftRecordSize);
    if (!tmp)
        return FALSE;
    memcpy(tmp, inBuf, vol->mftRecordSize);

    NTFS_MFT_HEADER* hdr = (NTFS_MFT_HEADER*)tmp;
    ntfs_apply_fixup_write(tmp, vol->mftRecordSize, hdr->usaOffset, hdr->usaCount);

    QWORD byteOff = mftNum * vol->mftRecordSize;
    BOOL ok;
    if (vol->mftRunCount > 0)
        ok = ntfs_write_runs(vol, vol->mftRuns, vol->mftRunCount, byteOff, vol->mftRecordSize, tmp);
    else
    {
        QWORD lba = vol->partStartLBA + vol->mftCluster * vol->sectorsPerCluster + (byteOff / vol->bytesPerSector);
        ok = BlockDev_Write(vol->dev, lba, vol->mftRecordSize / vol->bytesPerSector, tmp);
    }

    // Mirror records 0..3 into $MFTMirr so ntfs-3g / Windows chkdsk stay 100% consistent
    if (ok && mftNum < 4 && vol->mftMirrCluster != 0)
    {
        QWORD mirrLba = vol->partStartLBA + vol->mftMirrCluster * vol->sectorsPerCluster +
                        (mftNum * vol->mftRecordSize) / vol->bytesPerSector;
        BlockDev_Write(vol->dev, mirrLba, vol->mftRecordSize / vol->bytesPerSector, tmp);
    }

    FreeMemory(tmp);
    return ok;
}

/**
 *  레코드에서 속성 찾기
 *
 *  입력   : rec (BYTE*) - MFT 레코드의 내용
 *           recSize (DWORD) - 레코드 크기
 *           attrType (DWORD) - 속성 종류 (0x30 = 이름, 0x80 = 데이터 등)
 *           unnamedOnly (BOOL) - TRUE면 이름 없는 속성만 (데이터의 본체)
 *  반환   : NTFS_ATTR_HEADER* - 속성, 없으면 NULL
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → NTFS_Mount() → ntfs_find_attr()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → NTFS_ReadFileAt() → ntfs_find_attr()
 *  호출하는 곳 : ntfs_load_attr_list(), ntfs_grow_mft_bitmap(), ntfs_grow_mft(), ntfs_mft_bitmap_alloc(), ntfs_mft_bitmap_free(), NTFS_Mount(), NTFS_Stat(), NTFS_ReadFileAt() 외 5곳
 */
static NTFS_ATTR_HEADER* ntfs_find_attr(BYTE* rec, DWORD recSize, DWORD attrType, BOOL unnamedOnly)
{
    NTFS_MFT_HEADER* hdr = (NTFS_MFT_HEADER*)rec;
    DWORD off = hdr->firstAttrOffset;
    while (off + 8 <= recSize)
    {
        NTFS_ATTR_HEADER* attr = (NTFS_ATTR_HEADER*)(rec + off);
        if (attr->type == NTFS_ATTR_END || attr->length == 0)
            break;
        if (off + attr->length > recSize)
            break;
        if (attr->type == attrType)
        {
            if (!unnamedOnly || attr->nameLength == 0)
                return attr;
        }
        off += attr->length;
    }
    return NULL;
}

// =============================================================================
// Attribute streams. A file with many fragments, or a very large directory, keeps its attributes in
// more than one MFT record. $ATTRIBUTE_LIST in the base record tells where they are.
// =============================================================================
typedef struct
{
    BYTE*     data;        // resident value (a copy), or NULL
    NTFS_RUN* runs;        // non-resident: all runs in VCN order
    int       runCount;
    QWORD     allocSize;
    QWORD     realSize;
    QWORD     initSize;    // the rest reads as zeros
    WORD      flags;       // 0x00FF compressed, 0x4000 encrypted, 0x8000 sparse
} NTFS_STREAM;

/**
 *  열어 둔 속성의 메모리 풀기
 *
 *  입력   : st (NTFS_STREAM*) - 속성
 *  출력   : st (NTFS_STREAM*) - 속성
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → NTFS_Mount() → ntfs_close_stream()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → NTFS_ReadFileAt() → ntfs_close_stream()
 *  호출하는 곳 : ntfs_load_attr_list(), ntfs_open_stream(), ntfs_grow_mft_bitmap(), ntfs_mft_bitmap_alloc(), ntfs_mft_bitmap_free(), NTFS_Mount(), ntfs_get_file_real_size(), ntfs_dir_close() 외 4곳
 *  호출하는 함수 : FreeMemory(), memset()
 */
static void ntfs_close_stream(NTFS_STREAM* st)
{
    if (st->data) FreeMemory(st->data);
    if (st->runs) FreeMemory(st->runs);
    memset(st, 0, sizeof(*st));
}

/**
 *  이름 길이와 시작 위치까지 맞는 속성 찾기
 *
 *  입력   : rec (BYTE*) - MFT 레코드의 내용
 *           recSize (DWORD) - 레코드 크기
 *           attrType (DWORD) - 속성 종류 (0x30 = 이름, 0x80 = 데이터 등)
 *           nameLength (BYTE) - 이름의 글자 수 (0 = 이름 없음, 4 = "$I30")
 *           startVCN (QWORD) - 이 조각이 시작하는 클러스터 순번
 *  반환   : NTFS_ATTR_HEADER* - 속성, 없으면 NULL
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → NTFS_Mount() → ntfs_open_stream() → ntfs_find_attr_vcn()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → NTFS_ReadFileAt() → ntfs_open_stream() → ntfs_find_attr_vcn()
 *  호출하는 곳 : ntfs_open_stream(), ntfs_set_attr(), ntfs_dir_root_attr(), ntfs_dir_rebuild(), ntfs_dir_insert_entry(), ntfs_dir_update_or_remove()
 */
static NTFS_ATTR_HEADER* ntfs_find_attr_vcn(BYTE* rec, DWORD recSize, DWORD attrType, BYTE nameLength, QWORD startVCN)
{
    DWORD off = ((NTFS_MFT_HEADER*)rec)->firstAttrOffset;
    while (off + 24 <= recSize)
    {
        NTFS_ATTR_HEADER* attr = (NTFS_ATTR_HEADER*)(rec + off);
        if (attr->type == NTFS_ATTR_END || attr->length < 24 || off + attr->length > recSize)
            break;
        if (attr->type == attrType && attr->nameLength == nameLength &&
            (attr->nonResident ? attr->nonRes.startVCN : 0) == startVCN)
            return attr;
        off += attr->length;
    }
    return NULL;
}

/**
 *  속성 조각 하나를 열린 속성에 이어 붙이기
 *
 *  입력   : st (NTFS_STREAM*) - 속성
 *           attr (const NTFS_ATTR_HEADER*) - 레코드 안의 속성 조각
 *  출력   : st (NTFS_STREAM*) - 속성
 *  반환   : BOOL - 순서가 맞고 메모리가 충분하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → NTFS_Mount() → ntfs_open_stream() → ntfs_stream_add()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → NTFS_ReadFileAt() → ntfs_open_stream() → ntfs_stream_add()
 *  호출하는 곳 : ntfs_load_attr_list(), ntfs_open_stream(), ntfs_grow_mft_bitmap(), ntfs_release_record(), NTFS_WriteCommit()
 *  호출하는 함수 : AllocateMemory(), memcpy(), FreeMemory(), ntfs_decode_runs()
 */
static BOOL ntfs_stream_add(NTFS_STREAM* st, const NTFS_ATTR_HEADER* attr)
{
    if (!attr->nonResident)
    {
        if ((DWORD)attr->res.valueOffset + attr->res.valueLength > attr->length) return FALSE;
        st->data = (BYTE*)AllocateMemory((QWORD)attr->res.valueLength + 8);
        if (!st->data) return FALSE;
        memcpy(st->data, (const BYTE*)attr + attr->res.valueOffset, attr->res.valueLength);
        st->realSize = st->initSize = st->allocSize = attr->res.valueLength;
        st->flags = attr->flags;
        return TRUE;
    }
    if (attr->nonRes.runOffset >= attr->length) return FALSE;
    if (attr->nonRes.startVCN == 0)
    {
        st->allocSize = attr->nonRes.allocSize;
        st->realSize = attr->nonRes.realSize;
        st->initSize = attr->nonRes.initSize;
        st->flags = attr->flags;
    }
    DWORD bytes = attr->length - attr->nonRes.runOffset;
    int cap = st->runCount + (int)(bytes / 2) + 1;
    NTFS_RUN* runs = (NTFS_RUN*)AllocateMemory((QWORD)cap * sizeof(NTFS_RUN));
    if (!runs) return FALSE;
    if (st->runs)
    {
        memcpy(runs, st->runs, st->runCount * (int)sizeof(NTFS_RUN));
        FreeMemory(st->runs);
    }
    st->runs = runs;
    st->runCount += ntfs_decode_runs((const BYTE*)attr + attr->nonRes.runOffset, bytes,
                                     runs + st->runCount, cap - st->runCount);
    return TRUE;
}

/**
 *  열린 속성에서 읽기
 *
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           st (const NTFS_STREAM*) - 속성
 *           offset (QWORD) - 시작 위치
 *           len (QWORD) - 바이트 수
 *  출력   : out (BYTE*) - 읽은 데이터. 초기화 크기(initSize)를 넘는 부분은 0이다
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → NTFS_Mount() → ntfs_stream_read()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → NTFS_ReadFileAt() → ntfs_stream_read()
 *  호출하는 곳 : ntfs_load_attr_list(), ntfs_mft_bitmap_alloc(), ntfs_mft_bitmap_free(), NTFS_Mount(), ntfs_dir_load_bitmap(), NTFS_ReadFileAt()
 *  호출하는 함수 : memcpy(), memset(), ntfs_read_runs()
 */
static BOOL ntfs_stream_read(NTFS_VOLUME* vol, const NTFS_STREAM* st, QWORD offset, QWORD len, BYTE* out)
{
    if (offset + len > st->realSize) return FALSE;
    if (st->data)
    {
        memcpy(out, st->data + offset, (int)len);
        return TRUE;
    }
    QWORD valid = (offset >= st->initSize) ? 0 : st->initSize - offset;
    if (valid > len) valid = len;
    QWORD z;
    for (z = valid; z < len; )
    {
        QWORD n = len - z;
        if (n > 0x1000000) n = 0x1000000;
        memset(out + z, 0, (int)n);
        z += n;
    }
    return valid == 0 || ntfs_read_runs(vol, st->runs, st->runCount, offset, valid, out);
}

// Entry of $ATTRIBUTE_LIST
#pragma pack(push, 1)
typedef struct
{
    DWORD type;
    WORD  length;
    BYTE  nameLength;
    BYTE  nameOffset;
    QWORD startVCN;
    QWORD mftRef;
    WORD  attrId;
} NTFS_LIST_ENTRY;
#pragma pack(pop)

/**
 *  $ATTRIBUTE_LIST 전체 읽기
 *
 *  기능   : 조각이 많은 파일은 속성이 여러 레코드에 나뉘어 있고, 이 목록이 어디에 있는지 알려 준다
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           rec (BYTE*) - MFT 레코드의 내용
 *  출력   : outList (BYTE**) - 목록 (FreeMemory로 푼다). 없으면 NULL
 *           outLen (DWORD*) - 목록의 바이트 수
 *  반환   : BOOL - 읽기 오류면 FALSE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → NTFS_Mount() → ntfs_open_stream() → ntfs_load_attr_list()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → NTFS_ReadFileAt() → ntfs_open_stream() → ntfs_load_attr_list()
 *  호출하는 곳 : ntfs_open_stream(), ntfs_release_record()
 *  호출하는 함수 : ntfs_find_attr(), memset(), ntfs_stream_add(), AllocateMemory(), ntfs_stream_read(), FreeMemory(), ntfs_close_stream()
 */
static BOOL ntfs_load_attr_list(NTFS_VOLUME* vol, BYTE* rec, BYTE** outList, DWORD* outLen)
{
    *outList = NULL;
    *outLen = 0;
    NTFS_ATTR_HEADER* attr = ntfs_find_attr(rec, vol->mftRecordSize, NTFS_ATTR_LIST, TRUE);
    if (!attr) return TRUE;
    NTFS_STREAM st;
    memset(&st, 0, sizeof(st));
    BOOL ok = ntfs_stream_add(&st, attr) && st.realSize > 0 && st.realSize <= 0x100000;
    if (ok)
    {
        *outList = (BYTE*)AllocateMemory(st.realSize + 8);
        ok = *outList && ntfs_stream_read(vol, &st, 0, st.realSize, *outList);
        if (ok) *outLen = (DWORD)st.realSize;
        else if (*outList) { FreeMemory(*outList); *outList = NULL; }
    }
    ntfs_close_stream(&st);
    return ok;
}

/**
 *  속성 목록의 다음 항목
 *
 *  입력   : list (const BYTE*) - 속성 목록
 *           len (DWORD) - 목록의 바이트 수
 *           pos (DWORD*) - 지금 위치
 *  출력   : pos (DWORD*) - 지금 위치
 *  반환   : const NTFS_LIST_ENTRY* - 항목, 끝이면 NULL
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → NTFS_Mount() → ntfs_open_stream() → ntfs_next_list_entry()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → NTFS_ReadFileAt() → ntfs_open_stream() → ntfs_next_list_entry()
 *  호출하는 곳 : ntfs_open_stream(), ntfs_release_record()
 */
static const NTFS_LIST_ENTRY* ntfs_next_list_entry(const BYTE* list, DWORD len, DWORD* pos)
{
    if (*pos + sizeof(NTFS_LIST_ENTRY) > len) return NULL;
    const NTFS_LIST_ENTRY* e = (const NTFS_LIST_ENTRY*)(list + *pos);
    if (e->length < sizeof(NTFS_LIST_ENTRY)) return NULL;
    *pos += e->length;
    return e;
}

/**
 *  파일의 속성을 모든 조각까지 모아 열기
 *
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           mftNum (QWORD) - MFT 레코드 번호
 *           rec (BYTE*) - MFT 레코드의 내용
 *           attrType (DWORD) - 속성 종류 (0x30 = 이름, 0x80 = 데이터 등)
 *           nameLength (BYTE) - 이름의 글자 수
 *  출력   : st (NTFS_STREAM*) - 연 속성 (ntfs_close_stream으로 닫는다)
 *  반환   : int - 1: 열었음, 0: 그런 속성 없음, -1: 오류
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → NTFS_Mount() → ntfs_open_stream()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → NTFS_ReadFileAt() → ntfs_open_stream()
 *  호출하는 곳 : ntfs_mft_bitmap_alloc(), ntfs_mft_bitmap_free(), NTFS_Mount(), ntfs_get_file_real_size(), ntfs_dir_open(), NTFS_ReadFileAt(), NTFS_UpdateBegin()
 *  호출하는 함수 : memset(), ntfs_load_attr_list(), ntfs_find_attr_vcn(), ntfs_stream_add(), ntfs_close_stream(), AllocateMemory(), ntfs_next_list_entry(), ntfs_read_mft_record(), FreeMemory()
 */
static int ntfs_open_stream(NTFS_VOLUME* vol, QWORD mftNum, BYTE* rec, DWORD attrType, BYTE nameLength, NTFS_STREAM* st)
{
    memset(st, 0, sizeof(*st));
    BYTE* list;
    DWORD listLen;
    if (!ntfs_load_attr_list(vol, rec, &list, &listLen))
        return -1;
    if (!list)
    {
        NTFS_ATTR_HEADER* attr = ntfs_find_attr_vcn(rec, vol->mftRecordSize, attrType, nameLength, 0);
        if (!attr) return 0;
        if (ntfs_stream_add(st, attr)) return 1;
        ntfs_close_stream(st);
        return -1;
    }

    int result = 0;
    BYTE* ext = (BYTE*)AllocateMemory(vol->mftRecordSize);
    QWORD extNum = 0;
    DWORD pos = 0;
    const NTFS_LIST_ENTRY* e;
    if (!ext) result = -1;
    while (result >= 0 && (e = ntfs_next_list_entry(list, listLen, &pos)) != NULL)
    {
        if (e->type != attrType || e->nameLength != nameLength) continue;
        // [비트] 아래 48비트가 레코드 번호, 위 16비트는 순번이다
        QWORD num = e->mftRef & 0x0000FFFFFFFFFFFFULL;
        BYTE* from = rec;
        if (num != mftNum)
        {
            if (num != extNum && !ntfs_read_mft_record(vol, num, ext)) { result = -1; break; }
            extNum = num;
            from = ext;
        }
        NTFS_ATTR_HEADER* attr = ntfs_find_attr_vcn(from, vol->mftRecordSize, attrType, nameLength, e->startVCN);
        result = (attr && ntfs_stream_add(st, attr)) ? 1 : -1;
    }
    if (ext) FreeMemory(ext);
    FreeMemory(list);
    if (result != 1) ntfs_close_stream(st);
    return result;
}

// =============================================================================
// Building attributes and putting them into an MFT record
// =============================================================================
/**
 *  속성의 머리말 채우기
 *
 *  입력   : type (DWORD) - 속성 종류
 *           i30 (BOOL) - TRUE면 속성에 "$I30"(폴더 색인) 이름을 붙인다
 *           nameOffset (DWORD) - 이름의 위치
 *  출력   : out (BYTE*) - 속성
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → NTFS_CreateDir() → ntfs_make_resident() → ntfs_put_attr_head()
 *           또는 32비트 앱 → [gs_vWoW64WideSigs] h32_SHGetFolderPathA() → user_folder() → VFS_CreateDir() → NTFS_CreateDir() → ntfs_make_resident() → ntfs_put_attr_head()
 *  호출하는 곳 : ntfs_make_resident(), ntfs_make_nonresident()
 */
static void ntfs_put_attr_head(BYTE* out, DWORD type, BOOL i30, DWORD nameOffset)
{
    NTFS_ATTR_HEADER* a = (NTFS_ATTR_HEADER*)out;
    a->type = type;
    if (i30)
    {
        WORD* name = (WORD*)(out + nameOffset);
        a->nameLength = 4;
        name[0] = '$'; name[1] = 'I'; name[2] = '3'; name[3] = '0';
    }
    a->nameOffset = (WORD)nameOffset;
}

/**
 *  상주 속성(값이 레코드 안에 있는 속성) 만들기
 *
 *  입력   : outMax (DWORD) - out의 크기
 *           type (DWORD) - 속성 종류
 *           i30 (BOOL) - TRUE면 속성에 "$I30"(폴더 색인) 이름을 붙인다
 *           value (const void*) - 값
 *           valueLen (DWORD) - 값의 바이트 수
 *  출력   : out (BYTE*) - 속성
 *  반환   : DWORD - 속성의 바이트 수, 자리가 모자라면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → NTFS_CreateDir() → ntfs_make_resident()
 *           또는 32비트 앱 → [gs_vWoW64WideSigs] h32_SHGetFolderPathA() → user_folder() → VFS_CreateDir() → NTFS_CreateDir() → ntfs_make_resident()
 *  호출하는 곳 : ntfs_dir_rebuild(), ntfs_build_record(), ntfs_set_job_data(), NTFS_CreateDir(), NTFS_Rename()
 *  호출하는 함수 : memset(), ntfs_put_attr_head(), memcpy()
 */
static DWORD ntfs_make_resident(BYTE* out, DWORD outMax, DWORD type, BOOL i30, const void* value, DWORD valueLen)
{
    DWORD valueOff = i30 ? 32 : 24;
    // [비트] 8의 배수로 올림
    DWORD len = (valueOff + valueLen + 7) & ~7U;
    if (len > outMax) return 0;
    memset(out, 0, len);
    ntfs_put_attr_head(out, type, i30, 24);
    NTFS_ATTR_HEADER* a = (NTFS_ATTR_HEADER*)out;
    a->length = len;
    a->res.valueLength = valueLen;
    a->res.valueOffset = (WORD)valueOff;
    if (valueLen) memcpy(out + valueOff, value, valueLen);
    return len;
}

/**
 *  비상주 속성(런 목록으로 가리키는 속성) 만들기
 *
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           outMax (DWORD) - out의 크기
 *           type (DWORD) - 속성 종류
 *           i30 (BOOL) - TRUE면 속성에 "$I30"(폴더 색인) 이름을 붙인다
 *           runs (const NTFS_RUN*) - 런 목록 (시작 클러스터와 길이)
 *           runCount (int) - 런의 수
 *           realSize (QWORD) - 데이터의 실제 바이트 수
 *  출력   : out (BYTE*) - 속성
 *  반환   : DWORD - 속성의 바이트 수, 자리가 모자라면 0
 *  콜스택 : 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_set_job_data() → ntfs_make_nonresident()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CloseHandle() → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_set_job_data() → ntfs_make_nonresident()
 *  호출하는 곳 : ntfs_grow_mft_bitmap(), ntfs_grow_mft(), ntfs_dir_rebuild(), ntfs_set_job_data()
 *  호출하는 함수 : memset(), ntfs_encode_runs(), ntfs_put_attr_head()
 */
static DWORD ntfs_make_nonresident(NTFS_VOLUME* vol, BYTE* out, DWORD outMax, DWORD type, BOOL i30,
                                   const NTFS_RUN* runs, int runCount, QWORD realSize)
{
    DWORD runOff = i30 ? 72 : 64;
    if (outMax < runOff + 8) return 0;
    memset(out, 0, outMax);
    DWORD runLen = ntfs_encode_runs(runs, runCount, out + runOff, outMax - runOff);
    // [비트] 8의 배수로 올림
    DWORD len = (runOff + runLen + 7) & ~7U;
    if (runLen == 0 || len > outMax) return 0;
    ntfs_put_attr_head(out, type, i30, 64);
    NTFS_ATTR_HEADER* a = (NTFS_ATTR_HEADER*)out;
    QWORD clusters = 0;
    int r;
    for (r = 0; r < runCount; r++) clusters += runs[r].length;
    a->length = len;
    a->nonResident = 1;
    a->nonRes.lastVCN = clusters - 1;
    a->nonRes.runOffset = (WORD)runOff;
    a->nonRes.allocSize = clusters * vol->clusterSize;
    a->nonRes.realSize = realSize;
    a->nonRes.initSize = realSize;
    return len;
}

/**
 *  레코드에서 속성 빼기
 *
 *  기능   : 뒤쪽 속성을 앞으로 당긴다
 *  입력   : rec (BYTE*) - MFT 레코드의 내용
 *           attr (NTFS_ATTR_HEADER*) - 뺄 속성
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_FileOp() → VFS_Rename() → NTFS_Rename() → ntfs_remove_attr()
 *           또는 32비트 앱 → [gs_vWoW64WideSigs] h32_SHGetFolderPathA() → user_folder() → VFS_CreateDir() → NTFS_CreateDir() → ntfs_set_attr() → ntfs_remove_attr()
 *  호출하는 곳 : ntfs_set_attr(), ntfs_dir_rebuild(), NTFS_Rename()
 *  호출하는 함수 : memset()
 */
static void ntfs_remove_attr(BYTE* rec, NTFS_ATTR_HEADER* attr)
{
    NTFS_MFT_HEADER* hdr = (NTFS_MFT_HEADER*)rec;
    DWORD off = (DWORD)((BYTE*)attr - rec), len = attr->length;
    DWORD k;
    for (k = off; k + len < hdr->usedSize; k++) rec[k] = rec[k + len];
    memset(rec + hdr->usedSize - len, 0, len);
    hdr->usedSize -= len;
}

/**
 *  레코드의 속성 바꾸기 (없으면 더하기)
 *
 *  기능   : 속성은 종류 번호 순서로 있어야 하므로 맞는 자리에 끼워 넣는다
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           rec (BYTE*) - MFT 레코드의 내용
 *           attr (const BYTE*) - 새 속성
 *           len (DWORD) - 속성의 바이트 수
 *  반환   : BOOL - 성공하면 TRUE
 *  주의   : 자리가 모자라면 FALSE이고 레코드는 이미 바뀌어 있다. 그래서 복사본에 대고 불러야 한다
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → NTFS_CreateDir() → ntfs_set_attr()
 *           또는 32비트 앱 → [gs_vWoW64WideSigs] h32_SHGetFolderPathA() → user_folder() → VFS_CreateDir() → NTFS_CreateDir() → ntfs_set_attr()
 *  호출하는 곳 : ntfs_grow_mft_bitmap(), ntfs_grow_mft(), ntfs_dir_rebuild(), ntfs_build_record(), ntfs_set_job_data(), NTFS_CreateDir(), NTFS_Rename()
 *  호출하는 함수 : ntfs_find_attr_vcn(), ntfs_remove_attr(), memcpy()
 */
static BOOL ntfs_set_attr(NTFS_VOLUME* vol, BYTE* rec, const BYTE* attr, DWORD len)
{
    NTFS_MFT_HEADER* hdr = (NTFS_MFT_HEADER*)rec;
    const NTFS_ATTR_HEADER* a = (const NTFS_ATTR_HEADER*)attr;
    NTFS_ATTR_HEADER* old = ntfs_find_attr_vcn(rec, vol->mftRecordSize, a->type, a->nameLength, 0);
    WORD id = old ? old->attrId : hdr->nextAttrId++;
    if (old) ntfs_remove_attr(rec, old);
    if (len == 0 || hdr->usedSize + len > vol->mftRecordSize)
        return FALSE;

    // Attributes are sorted by type, and the unnamed one comes before the named ones
    DWORD off = hdr->firstAttrOffset;
    while (off + 8 <= hdr->usedSize)
    {
        const NTFS_ATTR_HEADER* cur = (const NTFS_ATTR_HEADER*)(rec + off);
        if (cur->type == NTFS_ATTR_END || cur->type > a->type || cur->length == 0) break;
        if (cur->type == a->type && a->nameLength == 0) break;
        off += cur->length;
    }
    DWORD k;
    for (k = hdr->usedSize - off; k > 0; k--) rec[off + len + k - 1] = rec[off + k - 1];
    memcpy(rec + off, attr, len);
    ((NTFS_ATTR_HEADER*)(rec + off))->attrId = id;
    hdr->usedSize += len;
    return TRUE;
}

// =============================================================================
// Cluster Bitmap ($Bitmap, MFT #6) & MFT Bitmap ($MFT $BITMAP 0xB0)
// =============================================================================
/**
 *  클러스터 비트맵($Bitmap)에 사용/빈 표시하기
 *
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           startLCN (QWORD) - 첫 클러스터
 *           count (QWORD) - 클러스터 수
 *           used (BOOL) - TRUE면 사용 중으로
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterAbort() → NTFS_WriteAbort() → ntfs_free_runs() → ntfs_bmp_set_range()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CloseHandle() → VFS_WriteFile() → VFS_WriterAbort() → NTFS_WriteAbort() → ntfs_free_runs() → ntfs_bmp_set_range()
 *  호출하는 곳 : ntfs_alloc_clusters(), ntfs_free_runs()
 *  호출하는 함수 : AllocateMemory(), ntfs_read_runs(), FreeMemory(), ntfs_write_runs()
 */
static BOOL ntfs_bmp_set_range(NTFS_VOLUME* vol, QWORD startLCN, QWORD count, BOOL used)
{
    if (vol->bmpRunCount == 0 || count == 0)
        return FALSE;
    QWORD firstByte = startLCN / 8;
    QWORD lastByte  = (startLCN + count - 1) / 8;
    QWORD span = lastByte - firstByte + 1;
    BYTE* tmp = (BYTE*)AllocateMemory((size_t)span);
    if (!tmp)
        return FALSE;

    if (!ntfs_read_runs(vol, vol->bmpRuns, vol->bmpRunCount, firstByte, span, tmp))
    {
        FreeMemory(tmp);
        return FALSE;
    }

    QWORD i, changed = 0;
    for (i = 0; i < count; i++)
    {
        QWORD bitIdx = startLCN + i;
        QWORD byteIdx = (bitIdx / 8) - firstByte;
        // [비트] 바이트 안의 비트 하나. 비트 0이 가장 앞 클러스터다
        BYTE mask = (BYTE)(1U << (bitIdx & 7));
        // [비트] 지금 상태가 바꾸려는 상태와 다르면 센다 (남은 공간 계산용)
        if (used == !(tmp[byteIdx] & mask)) changed++;
        // [비트] 비트를 1로 (사용 중)
        if (used) tmp[byteIdx] |= mask;
        // [비트] 비트를 0으로 (비어 있음)
        else      tmp[byteIdx] &= (BYTE)~mask;
    }

    BOOL ok = ntfs_write_runs(vol, vol->bmpRuns, vol->bmpRunCount, firstByte, span, tmp);
    if (!ok)       vol->freeKnown = FALSE;
    else if (used) vol->freeClusters -= changed;
    else           vol->freeClusters += changed;
    FreeMemory(tmp);
    return ok;
}

/**
 *  남은 공간
 *
 *  기능   : 처음 한 번만 비트맵 전체를 세고, 그 뒤에는 바뀐 만큼 더하고 뺀다
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *  반환   : QWORD - 바이트 수, 비트맵을 읽지 못하면 ~0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetDiskFreeSpaceA() → VFS_GetSpace() → NTFS_GetFreeBytes()
 *  호출하는 곳 : VFS_GetSpace()
 *  호출하는 함수 : AllocateMemory(), ntfs_read_runs(), FreeMemory(), VFS_CountClearBits()
 */
QWORD NTFS_GetFreeBytes(NTFS_VOLUME* vol)
{
    if (!vol->freeKnown)
    {
        QWORD total = vol->totalClusters, lcn = 0, count = 0;
        if (total > vol->bmpSizeBytes * 8) total = vol->bmpSizeBytes * 8;
        // [비트] 모든 비트가 1인 값 = 알 수 없음
        if (vol->bmpRunCount == 0) return ~0ULL;
        BYTE* buf = (BYTE*)AllocateMemory(65536);
        // [비트] 모든 비트가 1인 값 = 알 수 없음
        if (!buf) return ~0ULL;
        while (lcn < total)
        {
            QWORD bits = (total - lcn < 65536 * 8) ? total - lcn : 65536 * 8;
            if (!ntfs_read_runs(vol, vol->bmpRuns, vol->bmpRunCount, lcn / 8, (bits + 7) / 8, buf))
            {
                FreeMemory(buf);
                // [비트] 모든 비트가 1인 값 = 알 수 없음
                return ~0ULL;
            }
            count += VFS_CountClearBits(buf, (DWORD)bits);
            lcn += bits;
        }
        FreeMemory(buf);
        vol->freeClusters = count;
        vol->freeKnown = TRUE;
    }
    return vol->freeClusters * vol->clusterSize;
}

/**
 *  비트맵에서 빈 구간 찾기
 *
 *  기능   : 지난번에 찾은 자리부터 끝까지, 그다음 처음부터 그 자리까지 본다
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           buf (BYTE*) - 비트맵을 읽을 버퍼
 *           bufSize (DWORD) - buf의 크기
 *           needed (QWORD) - 필요한 클러스터 수
 *           minRun (QWORD) - 이보다 짧은 빈 구간은 쓰지 않는다
 *           maxRuns (int) - 구간의 최대 수
 *  출력   : outRuns (NTFS_RUN*) - 찾은 구간들
 *           outRunCount (int*) - 구간의 수
 *  반환   : BOOL - 필요한 만큼 모두 찾았으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → VFS_WriterOpen() → NTFS_WriteBegin() → ntfs_job_alloc() → ntfs_alloc_clusters() → ntfs_find_free()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CloseHandle() → VFS_WriteFile() → VFS_WriterOpen() → NTFS_WriteBegin() → ntfs_job_alloc() → ntfs_alloc_clusters() → ntfs_find_free()
 *  호출하는 곳 : ntfs_alloc_clusters()
 *  호출하는 함수 : ntfs_read_runs()
 */
static BOOL ntfs_find_free(NTFS_VOLUME* vol, BYTE* buf, DWORD bufSize, QWORD needed, QWORD minRun,
                           NTFS_RUN* outRuns, int* outRunCount, int maxRuns)
{
    QWORD total = vol->totalClusters;
    if (total > vol->bmpSizeBytes * 8) total = vol->bmpSizeBytes * 8;
    // [비트] 8의 배수로 내려 바이트 경계부터 본다. 앞의 32개는 시스템 파일이 있어 건너뛴다
    QWORD start = (vol->allocHint >= 32 && vol->allocHint < total) ? (vol->allocHint & ~7ULL) : 32;
    QWORD collected = 0;
    int runCount = 0, pass;
    // From the last allocation to the end, then from the beginning
    for (pass = 0; pass < 2; pass++)
    {
        QWORD lcn = pass ? 32 : start;
        QWORD end = pass ? start : total;
        QWORD winStart = 0, winBits = 0, runStart = 0, runLen = 0;
        while (lcn <= end)
        {
            BOOL freeBit = FALSE;
            if (lcn < end)
            {
                if (lcn - winStart >= winBits)
                {
                    // [비트] 읽을 창의 시작을 바이트 경계에 맞춘다
                    winStart = lcn & ~7ULL;
                    QWORD bytes = (end + 7) / 8 - winStart / 8;
                    if (bytes > bufSize) bytes = bufSize;
                    if (!ntfs_read_runs(vol, vol->bmpRuns, vol->bmpRunCount, winStart / 8, bytes, buf))
                        return FALSE;
                    winBits = bytes * 8;
                }
                QWORD rel = lcn - winStart;
                // [비트] 한 바이트가 모두 1(사용 중)이면 8개를 한꺼번에 건너뛴다
                if ((rel & 7) == 0 && buf[rel / 8] == 0xFF && lcn + 8 <= end && runLen == 0)
                {
                    lcn += 8;
                    continue;
                }
                // [비트] 비트가 0이면 빈 클러스터다
                freeBit = !(buf[rel / 8] & (1U << (rel & 7)));
            }
            if (freeBit)
            {
                if (runLen++ == 0) runStart = lcn;
            }
            if (runLen && (!freeBit || collected + runLen >= needed))
            {
                if (runLen >= minRun || collected + runLen >= needed)
                {
                    if (runCount >= maxRuns) return FALSE;
                    outRuns[runCount].lcn = runStart;
                    outRuns[runCount].length = runLen;
                    runCount++;
                    collected += runLen;
                    if (collected >= needed)
                    {
                        *outRunCount = runCount;
                        return TRUE;
                    }
                }
                runLen = 0;
            }
            lcn++;
        }
    }
    return FALSE;
}

/**
 *  클러스터 예약하기
 *
 *  기능   : 한 덩어리 → 16덩어리 → 더 작은 덩어리 순서로 시도한다. 런이 많으면 MFT 레코드에 다 들어가지 않기 때문이다
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           needed (QWORD) - 필요한 클러스터 수
 *           maxRuns (int) - 구간의 최대 수 (90까지)
 *  출력   : outRuns (NTFS_RUN*) - 예약한 구간들
 *           outRunCount (int*) - 구간의 수
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterOpen() → NTFS_WriteBegin() → ntfs_job_alloc() → ntfs_alloc_clusters()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CloseHandle() → VFS_WriteFile() → VFS_WriterOpen() → NTFS_WriteBegin() → ntfs_job_alloc() → ntfs_alloc_clusters()
 *  호출하는 곳 : ntfs_grow_mft_bitmap(), ntfs_grow_mft(), ntfs_dir_rebuild(), ntfs_job_alloc()
 *  호출하는 함수 : AllocateMemory(), ntfs_find_free(), FreeMemory(), ntfs_bmp_set_range()
 */
static BOOL ntfs_alloc_clusters(NTFS_VOLUME* vol, QWORD needed, NTFS_RUN* outRuns, int* outRunCount, int maxRuns)
{
    if (needed == 0 || vol->bmpRunCount == 0 || needed > vol->totalClusters)
        return FALSE;
    const DWORD bufSize = 65536;
    BYTE* buf = (BYTE*)AllocateMemory(bufSize);
    if (!buf)
        return FALSE;
    if (maxRuns > 90) maxRuns = 90;
    BOOL ok = ntfs_find_free(vol, buf, bufSize, needed, needed, outRuns, outRunCount, 1) ||
              ntfs_find_free(vol, buf, bufSize, needed, (needed + 15) / 16, outRuns, outRunCount, maxRuns) ||
              ntfs_find_free(vol, buf, bufSize, needed, (needed + maxRuns - 1) / maxRuns, outRuns, outRunCount, maxRuns) ||
              ntfs_find_free(vol, buf, bufSize, needed, 1, outRuns, outRunCount, maxRuns);
    FreeMemory(buf);
    if (!ok)
        return FALSE;
    int r;
    for (r = 0; r < *outRunCount; r++)
    {
        if (ntfs_bmp_set_range(vol, outRuns[r].lcn, outRuns[r].length, TRUE)) continue;
        while (--r >= 0) ntfs_bmp_set_range(vol, outRuns[r].lcn, outRuns[r].length, FALSE);
        return FALSE;
    }
    vol->allocHint = outRuns[*outRunCount - 1].lcn + outRuns[*outRunCount - 1].length;
    return TRUE;
}

/**
 *  런 목록의 클러스터 돌려주기
 *
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           runs (const NTFS_RUN*) - 런 목록 (시작 클러스터와 길이)
 *           runCount (int) - 런의 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterAbort() → NTFS_WriteAbort() → ntfs_free_runs()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CloseHandle() → VFS_WriteFile() → VFS_WriterAbort() → NTFS_WriteAbort() → ntfs_free_runs()
 *  호출하는 곳 : ntfs_grow_mft_bitmap(), ntfs_grow_mft(), ntfs_dir_rebuild(), ntfs_release_record(), NTFS_WriteAbort(), NTFS_WriteCommit()
 *  호출하는 함수 : ntfs_bmp_set_range()
 */
static void ntfs_free_runs(NTFS_VOLUME* vol, const NTFS_RUN* runs, int runCount)
{
    int r;
    for (r = 0; r < runCount; r++)
    {
        if (runs[r].lcn > 0 && runs[r].length > 0 && runs[r].lcn + runs[r].length <= vol->totalClusters)
            ntfs_bmp_set_range(vol, runs[r].lcn, runs[r].length, FALSE);
    }
}

/**
 *  MFT 레코드 비트맵 늘리기
 *
 *  기능   : 레코드마다 1비트이고 8바이트 단위로 늘린다
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           mft0 (BYTE*) - $MFT의 레코드. 바꾸기만 하고 디스크에는 쓰지 않는다
 *           records (QWORD) - 필요한 레코드 수
 *  출력   : mft0 (BYTE*) - $MFT의 레코드. 바꾸기만 하고 디스크에는 쓰지 않는다
 *           addRun (NTFS_RUN*) - 새로 예약한 클러스터 (실패하면 부른 쪽이 돌려준다)
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → NTFS_CreateDir() → ntfs_new_record() → ntfs_mft_bitmap_alloc() → ntfs_grow_mft() → ntfs_grow_mft_bitmap()
 *           또는 부트로더 → START → Main() → … → NTFS_WriteCommit() → ntfs_new_record() → ntfs_mft_bitmap_alloc() → ntfs_grow_mft() → ntfs_grow_mft_bitmap()
 *  호출하는 곳 : ntfs_grow_mft()
 *  호출하는 함수 : ntfs_find_attr(), memset(), ntfs_stream_add(), AllocateMemory(), ntfs_alloc_clusters(), memcpy(), FreeMemory(), ntfs_make_nonresident(), ntfs_set_attr(), ntfs_write_runs() 외 2개
 */
static BOOL ntfs_grow_mft_bitmap(NTFS_VOLUME* vol, BYTE* mft0, QWORD records, NTFS_RUN* addRun)
{
    addRun->length = 0;
    NTFS_ATTR_HEADER* bmp = ntfs_find_attr(mft0, vol->mftRecordSize, NTFS_ATTR_BITMAP, TRUE);
    QWORD needed = ((records + 63) / 64) * 8;
    if (!bmp || !bmp->nonResident) return bmp && bmp->res.valueLength >= needed;
    if (bmp->nonRes.realSize >= needed) return TRUE;

    NTFS_STREAM st;
    memset(&st, 0, sizeof(st));
    if (!ntfs_stream_add(&st, bmp)) return FALSE;
    BOOL ok = TRUE;
    QWORD oldReal = st.realSize;
    if (needed > st.allocSize)
    {
        // One more cluster, next to the last one if it is free
        NTFS_RUN* runs = (NTFS_RUN*)AllocateMemory((QWORD)(st.runCount + 1) * sizeof(NTFS_RUN));
        BYTE* attr = (BYTE*)AllocateMemory(vol->mftRecordSize);
        int count = 0;
        ok = runs && attr && ntfs_alloc_clusters(vol, 1, addRun, &count, 1);
        if (ok)
        {
            memcpy(runs, st.runs, st.runCount * (int)sizeof(NTFS_RUN));
            count = st.runCount;
            if (runs[count - 1].lcn + runs[count - 1].length == addRun->lcn) runs[count - 1].length++;
            else runs[count++] = *addRun;
            FreeMemory(st.runs);
            st.runs = runs;
            st.runCount = count;
            runs = NULL;
            DWORD len = ntfs_make_nonresident(vol, attr, vol->mftRecordSize, NTFS_ATTR_BITMAP, FALSE,
                                              st.runs, st.runCount, needed);
            ok = ntfs_set_attr(vol, mft0, attr, len);
        }
        if (runs) FreeMemory(runs);
        if (attr) FreeMemory(attr);
    }
    else
    {
        bmp->nonRes.realSize = needed;
        bmp->nonRes.initSize = needed;
    }
    if (ok)
    {
        BYTE* zeros = (BYTE*)AllocateMemory(needed - oldReal);
        ok = zeros != NULL;
        if (ok)
        {
            memset(zeros, 0, (int)(needed - oldReal));
            ok = ntfs_write_runs(vol, st.runs, st.runCount, oldReal, needed - oldReal, zeros);
            FreeMemory(zeros);
        }
    }
    if (!ok && addRun->length)
    {
        ntfs_free_runs(vol, addRun, 1);
        addRun->length = 0;
    }
    ntfs_close_stream(&st);
    return ok;
}

/**
 *  MFT 레코드 늘리기
 *
 *  기능   : 이미 예약된 공간이 있으면 쓰고, 없으면 64KB를 MFT 바로 뒤에 붙이려고 한다. 새 레코드는 "FILE" 모양으로 초기화한다
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           mft0 (BYTE*) - $MFT의 레코드
 *  출력   : mft0 (BYTE*) - $MFT의 레코드
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → NTFS_CreateDir() → ntfs_new_record() → ntfs_mft_bitmap_alloc() → ntfs_grow_mft()
 *           또는 부트로더 → START → Main() → … → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_new_record() → ntfs_mft_bitmap_alloc() → ntfs_grow_mft()
 *  호출하는 곳 : ntfs_mft_bitmap_alloc()
 *  호출하는 함수 : ntfs_find_attr(), AllocateMemory(), memcpy(), ntfs_alloc_clusters(), memset(), ntfs_apply_fixup_write(), ntfs_write_runs(), ntfs_grow_mft_bitmap(), ntfs_make_nonresident(), ntfs_set_attr() 외 3개
 */
static BOOL ntfs_grow_mft(NTFS_VOLUME* vol, BYTE* mft0)
{
    NTFS_ATTR_HEADER* data = ntfs_find_attr(mft0, vol->mftRecordSize, NTFS_ATTR_DATA, TRUE);
    if (!data || !data->nonResident || vol->mftFragmented)
        return FALSE;

    const DWORD recSize = vol->mftRecordSize;
    QWORD oldSize = data->nonRes.initSize;
    QWORD newSize = data->nonRes.allocSize / recSize * recSize;
    NTFS_RUN addRun, bmpRun;
    addRun.length = bmpRun.length = 0;
    NTFS_RUN* runs = (NTFS_RUN*)AllocateMemory(sizeof(NTFS_RUN) * NTFS_MAX_RUNS);
    BYTE* tmp = (BYTE*)AllocateMemory(recSize);
    int runCount = vol->mftRunCount;
    BOOL ok = runs && tmp;
    if (ok) memcpy(runs, vol->mftRuns, runCount * (int)sizeof(NTFS_RUN));

    if (ok && newSize < oldSize + recSize)
    {
        DWORD clusters = 65536U / vol->clusterSize;
        int count = 0;
        if (clusters < 1) clusters = 1;
        // Prefer the clusters right behind the MFT, so that its run list stays short
        QWORD hint = vol->allocHint;
        vol->allocHint = runs[runCount - 1].lcn + runs[runCount - 1].length;
        ok = ntfs_alloc_clusters(vol, clusters, &addRun, &count, 1);
        vol->allocHint = hint;
        if (!ok) addRun.length = 0;
        if (ok)
        {
            if (runs[runCount - 1].lcn + runs[runCount - 1].length == addRun.lcn) runs[runCount - 1].length += addRun.length;
            else if (runCount < NTFS_MAX_RUNS) runs[runCount++] = addRun;
            else ok = FALSE;
        }
        newSize = (data->nonRes.allocSize + (QWORD)clusters * vol->clusterSize) / recSize * recSize;
    }

    // Unused records are formatted, not only zero
    if (ok)
    {
        QWORD pos;
        for (pos = oldSize; ok && pos + recSize <= newSize; pos += recSize)
        {
            memset(tmp, 0, recSize);
            NTFS_MFT_HEADER* h = (NTFS_MFT_HEADER*)tmp;
            memcpy(h->magic, "FILE", 4);
            h->usaOffset = 0x30;
            h->usaCount = (WORD)(1 + recSize / 512);
            h->sequenceNumber = 1;
            // [비트] 0x30바이트 머리말과 고침 배열 뒤를 8의 배수로 올린 곳에서 속성이 시작한다
            h->firstAttrOffset = (WORD)((0x30 + h->usaCount * 2 + 7) & ~7);
            h->usedSize = h->firstAttrOffset + 8;
            h->allocSize = recSize;
            h->mftRecordNumber = (DWORD)(pos / recSize);
            *(DWORD*)(tmp + h->firstAttrOffset) = NTFS_ATTR_END;
            ntfs_apply_fixup_write(tmp, recSize, h->usaOffset, h->usaCount);
            ok = ntfs_write_runs(vol, runs, runCount, pos, recSize, tmp);
        }
    }

    if (ok) ok = ntfs_grow_mft_bitmap(vol, mft0, newSize / recSize, &bmpRun);
    if (ok)
    {
        DWORD len = ntfs_make_nonresident(vol, tmp, recSize, NTFS_ATTR_DATA, FALSE, runs, runCount, newSize);
        ok = ntfs_set_attr(vol, mft0, tmp, len);
    }
    if (ok)
    {
        data = ntfs_find_attr(mft0, recSize, NTFS_ATTR_DATA, TRUE);
        NTFS_ATTR_HEADER* fnAttr = ntfs_find_attr(mft0, recSize, NTFS_ATTR_FILENAME, TRUE);
        if (fnAttr && !fnAttr->nonResident)
        {
            NTFS_FILENAME_ATTR* fn = (NTFS_FILENAME_ATTR*)((BYTE*)fnAttr + fnAttr->res.valueOffset);
            fn->realSize = newSize;
            fn->allocSize = data->nonRes.allocSize;
        }
        ok = ntfs_write_mft_record(vol, NTFS_MFT_MFT, mft0);
    }
    if (ok)
    {
        memcpy(vol->mftRuns, runs, runCount * (int)sizeof(NTFS_RUN));
        vol->mftRunCount = runCount;
        vol->mftSizeBytes = newSize;
    }
    else
    {
        if (addRun.length) ntfs_free_runs(vol, &addRun, 1);
        if (bmpRun.length) ntfs_free_runs(vol, &bmpRun, 1);
    }
    if (runs) FreeMemory(runs);
    if (tmp) FreeMemory(tmp);
    return ok;
}

/**
 *  빈 MFT 레코드 하나 얻기
 *
 *  기능   : 없으면 $MFT를 늘리고 다시 찾는다
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *  출력   : outMftNum (QWORD*) - 레코드 번호
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → NTFS_CreateDir() → ntfs_new_record() → ntfs_mft_bitmap_alloc()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_new_record() → ntfs_mft_bitmap_alloc()
 *  호출하는 곳 : ntfs_new_record()
 *  호출하는 함수 : AllocateMemory(), ntfs_read_mft_record(), ntfs_open_stream(), ntfs_stream_read(), ntfs_find_attr(), ntfs_write_mft_record(), ntfs_write_runs(), ntfs_close_stream(), ntfs_grow_mft(), FreeMemory()
 */
static BOOL ntfs_mft_bitmap_alloc(NTFS_VOLUME* vol, QWORD* outMftNum)
{
    BYTE* mft0 = (BYTE*)AllocateMemory(vol->mftRecordSize);
    BYTE* bits = (BYTE*)AllocateMemory(4096);
    BOOL ok = FALSE, stop = FALSE;
    int attempt;
    for (attempt = 0; mft0 && bits && attempt < 2 && !ok && !stop; attempt++)
    {
        if (!ntfs_read_mft_record(vol, NTFS_MFT_MFT, mft0)) break;
        NTFS_STREAM st;
        if (ntfs_open_stream(vol, NTFS_MFT_MFT, mft0, NTFS_ATTR_BITMAP, 0, &st) != 1) break;

        QWORD maxRecords = vol->mftSizeBytes / vol->mftRecordSize;
        if (maxRecords > st.realSize * 8) maxRecords = st.realSize * 8;
        QWORD rec = NTFS_MFT_FIRST_USER, winStart = 0, winBytes = 0;
        if (vol->mftHint > rec && vol->mftHint < maxRecords) rec = vol->mftHint;
        QWORD first = rec;
        int pass;
        for (pass = 0; pass < 2 && !ok && !stop; pass++)
        {
            QWORD end = pass ? first : maxRecords;
            if (pass) { rec = NTFS_MFT_FIRST_USER; winBytes = 0; }
            for (; rec < end; rec++)
            {
                if (rec / 8 < winStart || rec / 8 >= winStart + winBytes)
                {
                    winStart = rec / 8;
                    winBytes = st.realSize - winStart;
                    if (winBytes > 4096) winBytes = 4096;
                    if (!ntfs_stream_read(vol, &st, winStart, winBytes, bits)) { stop = TRUE; break; }
                }
                BYTE* b = &bits[rec / 8 - winStart];
                // [비트] 비트가 1이면 이미 쓰는 레코드다
                if (*b & (1U << (rec & 7))) continue;
                // [비트] 비트를 1로 바꾸어 사용 중으로 표시한다
                *b |= (BYTE)(1U << (rec & 7));
                if (st.data)
                {
                    NTFS_ATTR_HEADER* a = ntfs_find_attr(mft0, vol->mftRecordSize, NTFS_ATTR_BITMAP, TRUE);
                    if (a) ((BYTE*)a)[a->res.valueOffset + rec / 8] = *b;
                    ok = a && ntfs_write_mft_record(vol, NTFS_MFT_MFT, mft0);
                }
                else
                    ok = ntfs_write_runs(vol, st.runs, st.runCount, rec / 8, 1, b);
                stop = !ok;
                break;
            }
        }
        ntfs_close_stream(&st);
        if (ok)
        {
            *outMftNum = rec;
            vol->mftHint = rec + 1;
        }
        // All MFT records are in use: grow $MFT and retry once
        else if (!stop && (attempt || !ntfs_grow_mft(vol, mft0))) break;
    }
    if (mft0) FreeMemory(mft0);
    if (bits) FreeMemory(bits);
    return ok;
}

/**
 *  MFT 레코드 돌려주기
 *
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           mftNum (QWORD) - MFT 레코드 번호
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → NTFS_CreateDir() → ntfs_mft_bitmap_free()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_mft_bitmap_free()
 *  호출하는 곳 : ntfs_release_record(), NTFS_WriteCommit(), NTFS_CreateDir()
 *  호출하는 함수 : AllocateMemory(), ntfs_read_mft_record(), ntfs_open_stream(), ntfs_stream_read(), ntfs_find_attr(), ntfs_write_mft_record(), ntfs_write_runs(), ntfs_close_stream(), FreeMemory()
 */
static BOOL ntfs_mft_bitmap_free(NTFS_VOLUME* vol, QWORD mftNum)
{
    BYTE* mft0 = (BYTE*)AllocateMemory(vol->mftRecordSize);
    if (!mft0) return FALSE;
    NTFS_STREAM st;
    BOOL ok = ntfs_read_mft_record(vol, NTFS_MFT_MFT, mft0) &&
              ntfs_open_stream(vol, NTFS_MFT_MFT, mft0, NTFS_ATTR_BITMAP, 0, &st) == 1;
    if (ok)
    {
        BYTE b = 0;
        ok = ntfs_stream_read(vol, &st, mftNum / 8, 1, &b);
        // [비트] 그 레코드의 비트만 0으로 만든다
        b &= (BYTE)~(1U << (mftNum & 7));
        if (ok && st.data)
        {
            NTFS_ATTR_HEADER* a = ntfs_find_attr(mft0, vol->mftRecordSize, NTFS_ATTR_BITMAP, TRUE);
            if (a) ((BYTE*)a)[a->res.valueOffset + mftNum / 8] = b;
            ok = a && ntfs_write_mft_record(vol, NTFS_MFT_MFT, mft0);
        }
        else if (ok)
            ok = ntfs_write_runs(vol, st.runs, st.runCount, mftNum / 8, 1, &b);
        ntfs_close_stream(&st);
        if (ok && mftNum < vol->mftHint) vol->mftHint = mftNum;
    }
    FreeMemory(mft0);
    return ok;
}

// =============================================================================
// Probe & Mount
// =============================================================================
/**
 *  NTFS 파티션인지 확인
 *
 *  입력   : dev (BLOCKDEV*) - 디스크
 *           partStartLBA (QWORD) - 파티션의 첫 섹터
 *  반환   : BOOL - 맞으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → NTFS_Probe()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → NTFS_Probe()
 *  호출하는 곳 : VFS_RescanAll()
 *  호출하는 함수 : AllocateMemory(), BlockDev_Read(), memcmp(), FreeMemory()
 */
BOOL NTFS_Probe(BLOCKDEV* dev, QWORD partStartLBA)
{
    BYTE* sec = (BYTE*)AllocateMemory(512);
    if (!sec) return FALSE;
    BOOL ok = FALSE;
    if (BlockDev_Read(dev, partStartLBA, 1, sec))
    {
        if (memcmp(sec + 3, "NTFS    ", 8) == 0 && sec[510] == 0x55 && sec[511] == 0xAA)
            ok = TRUE;
    }
    FreeMemory(sec);
    return ok;
}

/**
 *  NTFS 볼륨 열기
 *
 *  기능   : 부트 섹터에서 크기를 읽고 $MFT와 $Bitmap의 런 목록, 볼륨 이름, 대문자 표($UpCase)를 메모리에 둔다
 *  입력   : dev (BLOCKDEV*) - 디스크
 *           partStartLBA (QWORD) - 파티션의 첫 섹터
 *           sectorCount (QWORD) - 파티션의 섹터 수
 *  출력   : vol (NTFS_VOLUME*) - 볼륨
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → NTFS_Mount()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → NTFS_Mount()
 *  호출하는 곳 : VFS_RescanAll()
 *  호출하는 함수 : memset(), AllocateMemory(), BlockDev_Read(), FreeMemory(), memcmp(), ntfs_read_mft_record(), ntfs_find_attr(), ntfs_decode_runs(), ntfs_open_stream(), memcpy() 외 5개
 */
BOOL NTFS_Mount(NTFS_VOLUME* vol, BLOCKDEV* dev, QWORD partStartLBA, QWORD sectorCount)
{
    memset(vol, 0, sizeof(NTFS_VOLUME));
    BYTE* sec = (BYTE*)AllocateMemory(512);
    if (!sec) return FALSE;
    if (!BlockDev_Read(dev, partStartLBA, 1, sec))
    {
        FreeMemory(sec);
        return FALSE;
    }

    const NTFS_BOOT_SECTOR* bs = (const NTFS_BOOT_SECTOR*)sec;
    if (memcmp(bs->oem, "NTFS    ", 8) != 0 || bs->bytesPerSector == 0 || bs->sectorsPerCluster == 0)
    {
        FreeMemory(sec);
        return FALSE;
    }

    vol->dev = dev;
    vol->partStartLBA = partStartLBA;
    vol->bytesPerSector = bs->bytesPerSector;
    vol->sectorsPerCluster = bs->sectorsPerCluster;
    vol->clusterSize = vol->bytesPerSector * vol->sectorsPerCluster;
    vol->totalSectors = (bs->totalSectors != 0) ? bs->totalSectors : sectorCount;
    vol->totalClusters = vol->totalSectors / vol->sectorsPerCluster;
    vol->mftCluster = bs->mftCluster;
    vol->mftMirrCluster = bs->mftMirrCluster;

    if (bs->clustersPerMftRecord < 0)
        // [비트] 음수면 크기를 2의 지수로 적은 것이다 (-10 = 1024바이트)
        vol->mftRecordSize = 1U << (-(int)bs->clustersPerMftRecord);
    else
        vol->mftRecordSize = (DWORD)bs->clustersPerMftRecord * vol->clusterSize;

    if (bs->clustersPerIndexBlock < 0)
        // [비트] 음수면 크기를 2의 지수로 적은 것이다 (-12 = 4096바이트)
        vol->indexBlockSize = 1U << (-(int)bs->clustersPerIndexBlock);
    else
        vol->indexBlockSize = (DWORD)bs->clustersPerIndexBlock * vol->clusterSize;

    if (vol->mftRecordSize < 512 || vol->mftRecordSize > 4096)
        vol->mftRecordSize = 1024;
    if (vol->indexBlockSize < 512 || vol->indexBlockSize > 16384)
        vol->indexBlockSize = 4096;

    FreeMemory(sec);

    // 1. Read MFT Record #0 ($MFT) to cache $MFT data runs
    BYTE* rec = (BYTE*)AllocateMemory(vol->mftRecordSize);
    if (!rec) return FALSE;

    if (!ntfs_read_mft_record(vol, NTFS_MFT_MFT, rec))
    {
        FreeMemory(rec);
        return FALSE;
    }

    NTFS_ATTR_HEADER* dataAttr = ntfs_find_attr(rec, vol->mftRecordSize, NTFS_ATTR_DATA, TRUE);
    if (dataAttr && dataAttr->nonResident)
    {
        vol->mftRunCount = ntfs_decode_runs((BYTE*)dataAttr + dataAttr->nonRes.runOffset,
                                            dataAttr->length - dataAttr->nonRes.runOffset,
                                            vol->mftRuns, NTFS_MAX_RUNS);
        vol->mftSizeBytes = (dataAttr->nonRes.initSize < dataAttr->nonRes.realSize)
                            ? dataAttr->nonRes.initSize : dataAttr->nonRes.realSize;
        // $MFT itself in several records: the first runs are enough to read the others
        if (ntfs_find_attr(rec, vol->mftRecordSize, NTFS_ATTR_LIST, TRUE))
        {
            NTFS_STREAM st;
            vol->mftFragmented = TRUE;
            if (ntfs_open_stream(vol, NTFS_MFT_MFT, rec, NTFS_ATTR_DATA, 0, &st) == 1)
            {
                if (st.runCount <= NTFS_MAX_RUNS)
                {
                    memcpy(vol->mftRuns, st.runs, st.runCount * (int)sizeof(NTFS_RUN));
                    vol->mftRunCount = st.runCount;
                }
                ntfs_close_stream(&st);
            }
        }
    }

    // 2. Read MFT Record #6 ($Bitmap) to cache cluster bitmap runs
    if (ntfs_read_mft_record(vol, NTFS_MFT_BITMAP, rec))
    {
        NTFS_ATTR_HEADER* bmpData = ntfs_find_attr(rec, vol->mftRecordSize, NTFS_ATTR_DATA, TRUE);
        if (bmpData && bmpData->nonResident)
        {
            vol->bmpRunCount = ntfs_decode_runs((BYTE*)bmpData + bmpData->nonRes.runOffset,
                                                bmpData->length - bmpData->nonRes.runOffset,
                                                vol->bmpRuns, NTFS_MAX_RUNS);
            vol->bmpSizeBytes = bmpData->nonRes.realSize;
        }
    }

    // 3. Read MFT Record #3 ($Volume) for volume label
    sprintf(vol->label, "NTFS");
    if (ntfs_read_mft_record(vol, NTFS_MFT_VOLUME, rec))
    {
        NTFS_ATTR_HEADER* volName = ntfs_find_attr(rec, vol->mftRecordSize, NTFS_ATTR_VOLUME_NAME, TRUE);
        if (volName && !volName->nonResident && volName->res.valueLength > 0)
        {
            int chars = (int)(volName->res.valueLength / 2);
            ntfs_utf16_to_ascii((const WORD*)((BYTE*)volName + volName->res.valueOffset),
                                chars, vol->label, sizeof(vol->label));
            if (vol->label[0] == '\0')
                sprintf(vol->label, "NTFS");
        }
    }

    if (!g_ntfsUpcase && ntfs_read_mft_record(vol, NTFS_MFT_UPCASE, rec))
    {
        NTFS_STREAM st;
        WORD* table = (WORD*)AllocateMemory(131072);
        if (table && ntfs_open_stream(vol, NTFS_MFT_UPCASE, rec, NTFS_ATTR_DATA, 0, &st) == 1)
        {
            if (st.realSize == 131072 && ntfs_stream_read(vol, &st, 0, 131072, (BYTE*)table))
            {
                g_ntfsUpcase = table;
                table = NULL;
            }
            ntfs_close_stream(&st);
        }
        if (table) FreeMemory(table);
    }

    FreeMemory(rec);
    DebugLog_Write("NTFS", "MOUNT lba=%lu clSz=%u totCl=%lu mftRuns=%d mftSz=%lu label=%s ok=%d",
                   partStartLBA, vol->clusterSize, vol->totalClusters, vol->mftRunCount,
                   vol->mftSizeBytes, vol->label, (vol->mftRunCount > 0) ? 1 : 0);
    return (vol->mftRunCount > 0);
}

// =============================================================================
// Directory Enumeration & Lookup
// =============================================================================
/**
 *  파일의 실제 크기 얻기
 *
 *  기능   : 폴더에 적힌 크기는 틀릴 수 있어서 MFT 레코드의 데이터 속성을 본다
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           mftNum (QWORD) - MFT 레코드 번호
 *           fallbackSize (QWORD) - 읽지 못했을 때 쓸 값
 *  반환   : QWORD - 바이트 수
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_GetFileSize() → VFS_Stat() → NTFS_Stat() → ntfs_get_file_real_size()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_GetFileSize() → VFS_Stat() → NTFS_Stat() → ntfs_get_file_real_size()
 *  호출하는 곳 : ntfs_scan_node(), NTFS_Stat()
 *  호출하는 함수 : AllocateMemory(), ntfs_read_mft_record(), ntfs_open_stream(), ntfs_close_stream(), FreeMemory()
 */
static QWORD ntfs_get_file_real_size(NTFS_VOLUME* vol, QWORD mftNum, QWORD fallbackSize)
{
    BYTE* rec = (BYTE*)AllocateMemory(vol->mftRecordSize);
    if (!rec) return fallbackSize;
    QWORD sz = fallbackSize;
    if (ntfs_read_mft_record(vol, mftNum, rec))
    {
        NTFS_STREAM st;
        if (ntfs_open_stream(vol, mftNum, rec, NTFS_ATTR_DATA, 0, &st) == 1)
        {
            sz = st.realSize;
            ntfs_close_stream(&st);
        }
    }
    FreeMemory(rec);
    return sz;
}

typedef struct
{
    VFS_DIRENTRY* entries;
    int           maxEntries;
    int           count;
    // Or lookup mode:
    const char*   findName;
    BOOL          found;
    QWORD         foundMftNum;
    BOOL          foundIsDir;
} NTFS_ENUM_CTX;

// An open directory index
typedef struct
{
    NTFS_VOLUME* vol;
    QWORD        dirMft;
    BYTE*        rec;          // MFT record of the directory
    NTFS_STREAM  alloc;        // $INDEX_ALLOCATION
    NTFS_STREAM  bitmap;       // $BITMAP: which index blocks are in use
    QWORD        numBlocks;
    DWORD        vcnSize;      // bytes per VCN of an index block
} NTFS_DIR;

/**
 *  폴더 닫기
 *
 *  입력   : d (NTFS_DIR*) - 열어 둔 폴더
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → NTFS_DeleteFile() → ntfs_dir_update_or_remove() → ntfs_dir_close()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_dir_update_or_remove() → ntfs_dir_close()
 *  호출하는 곳 : ntfs_dir_open(), ntfs_walk_dir(), ntfs_dir_insert_entry(), ntfs_dir_update_or_remove(), ntfs_dir_is_empty()
 *  호출하는 함수 : FreeMemory(), ntfs_close_stream()
 */
static void ntfs_dir_close(NTFS_DIR* d)
{
    if (d->rec) FreeMemory(d->rec);
    ntfs_close_stream(&d->alloc);
    ntfs_close_stream(&d->bitmap);
    d->rec = NULL;
}

/**
 *  폴더 레코드에서 $INDEX_ROOT 속성 찾기
 *
 *  입력   : d (NTFS_DIR*) - 열어 둔 폴더
 *  반환   : NTFS_ATTR_HEADER* - 속성, 없거나 깨졌으면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → NTFS_DeleteFile() → ntfs_dir_update_or_remove() → ntfs_dir_root() → ntfs_dir_root_attr()
 *           또는 부트로더 → START → Main() → … → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_dir_update_or_remove() → ntfs_dir_root() → ntfs_dir_root_attr()
 *  호출하는 곳 : ntfs_dir_root()
 *  호출하는 함수 : ntfs_find_attr_vcn()
 */
static NTFS_ATTR_HEADER* ntfs_dir_root_attr(NTFS_DIR* d)
{
    DWORD recSize = d->vol->mftRecordSize;
    NTFS_ATTR_HEADER* a = ntfs_find_attr_vcn(d->rec, recSize, NTFS_ATTR_INDEX_ROOT, 4, 0);
    if (!a || a->nonResident || a->res.valueLength < sizeof(NTFS_INDEX_ROOT) ||
        (DWORD)a->res.valueOffset + a->res.valueLength > a->length)
        return NULL;
    return a;
}

/**
 *  폴더 색인의 뿌리 노드
 *
 *  입력   : d (NTFS_DIR*) - 열어 둔 폴더
 *  반환   : NTFS_INDEX_ROOT* - 뿌리 노드, 깨졌으면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → NTFS_DeleteFile() → ntfs_dir_update_or_remove() → ntfs_dir_root()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_dir_update_or_remove() → ntfs_dir_root()
 *  호출하는 곳 : ntfs_dir_open(), ntfs_find_sorted(), ntfs_walk_dir(), ntfs_dir_rebuild(), ntfs_dir_insert_entry(), ntfs_dir_update_or_remove(), ntfs_dir_is_empty()
 *  호출하는 함수 : ntfs_dir_root_attr()
 */
static NTFS_INDEX_ROOT* ntfs_dir_root(NTFS_DIR* d)
{
    NTFS_ATTR_HEADER* a = ntfs_dir_root_attr(d);
    if (!a) return NULL;
    NTFS_INDEX_ROOT* ir = (NTFS_INDEX_ROOT*)((BYTE*)a + a->res.valueOffset);
    if (ir->entriesOffset < 16 || ir->totalSize > a->res.valueLength - 16 || ir->entriesOffset > ir->totalSize)
        return NULL;
    return ir;
}

/**
 *  폴더 열기
 *
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           dirMft (QWORD) - 폴더의 MFT 레코드 번호
 *  출력   : d (NTFS_DIR*) - 연 폴더
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → NTFS_DeleteFile() → ntfs_dir_update_or_remove() → ntfs_dir_open()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_dir_update_or_remove() → ntfs_dir_open()
 *  호출하는 곳 : ntfs_walk_dir(), ntfs_dir_insert_entry(), ntfs_dir_update_or_remove(), ntfs_dir_is_empty()
 *  호출하는 함수 : memset(), AllocateMemory(), ntfs_read_mft_record(), ntfs_dir_root(), DebugLog_Write(), ntfs_dir_close(), ntfs_open_stream()
 */
static BOOL ntfs_dir_open(NTFS_VOLUME* vol, QWORD dirMft, NTFS_DIR* d)
{
    memset(d, 0, sizeof(*d));
    d->vol = vol;
    d->dirMft = dirMft;
    d->vcnSize = (vol->clusterSize <= vol->indexBlockSize) ? vol->clusterSize : 512;
    d->rec = (BYTE*)AllocateMemory(vol->mftRecordSize);
    NTFS_INDEX_ROOT* ir;
    if (!d->rec || !ntfs_read_mft_record(vol, dirMft, d->rec) || (ir = ntfs_dir_root(d)) == NULL)
    {
        DebugLog_Write("NTFS", "DIR_OPEN_FAIL dirMft=%lu", dirMft);
        ntfs_dir_close(d);
        return FALSE;
    }
    // [비트] 비트 0이 1이면 색인이 $INDEX_ALLOCATION의 블록까지 이어진다
    if (ir->flags & 0x01)
    {
        if (ntfs_open_stream(vol, dirMft, d->rec, NTFS_ATTR_INDEX_ALLOC, 4, &d->alloc) != 1 ||
            ntfs_open_stream(vol, dirMft, d->rec, NTFS_ATTR_BITMAP, 4, &d->bitmap) != 1 || !d->alloc.runs)
        {
            DebugLog_Write("NTFS", "DIR_INDEX_FAIL dirMft=%lu", dirMft);
            ntfs_dir_close(d);
            return FALSE;
        }
        d->numBlocks = d->alloc.realSize / vol->indexBlockSize;
        if (d->numBlocks > d->bitmap.realSize * 8) d->numBlocks = d->bitmap.realSize * 8;
    }
    return TRUE;
}

/**
 *  폴더 색인 블록의 사용 여부 비트맵 읽기
 *
 *  입력   : d (NTFS_DIR*) - 열어 둔 폴더
 *  반환   : BYTE* - 비트맵 (FreeMemory로 푼다), 실패하면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → NTFS_DeleteFile() → ntfs_dir_update_or_remove() → ntfs_dir_load_bitmap()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_dir_update_or_remove() → ntfs_dir_load_bitmap()
 *  호출하는 곳 : ntfs_walk_dir(), ntfs_dir_rebuild(), ntfs_dir_update_or_remove(), ntfs_dir_is_empty()
 *  호출하는 함수 : AllocateMemory(), ntfs_stream_read(), FreeMemory()
 */
static BYTE* ntfs_dir_load_bitmap(NTFS_DIR* d)
{
    QWORD bytes = (d->numBlocks + 7) / 8;
    BYTE* bits = (BYTE*)AllocateMemory(bytes + 8);
    if (bits && bytes && !ntfs_stream_read(d->vol, &d->bitmap, 0, bytes, bits))
    {
        FreeMemory(bits);
        bits = NULL;
    }
    return bits;
}

/**
 *  폴더 색인 블록 하나 읽기
 *
 *  입력   : d (NTFS_DIR*) - 열어 둔 폴더
 *           block (QWORD) - 블록 번호
 *  출력   : blk (BYTE*) - 블록 내용
 *  반환   : BOOL - "INDX" 표시와 크기가 맞으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → NTFS_DeleteFile() → ntfs_dir_update_or_remove() → ntfs_dir_read_block()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_dir_update_or_remove() → ntfs_dir_read_block()
 *  호출하는 곳 : ntfs_find_sorted(), ntfs_walk_dir(), ntfs_dir_rebuild(), ntfs_dir_insert_entry(), ntfs_dir_update_or_remove(), ntfs_dir_is_empty()
 *  호출하는 함수 : ntfs_read_runs(), memcmp(), ntfs_apply_fixup_read()
 */
static BOOL ntfs_dir_read_block(NTFS_DIR* d, QWORD block, BYTE* blk)
{
    DWORD size = d->vol->indexBlockSize;
    if (block >= d->numBlocks || !ntfs_read_runs(d->vol, d->alloc.runs, d->alloc.runCount, block * size, size, blk))
        return FALSE;
    NTFS_INDX_HEADER* ih = (NTFS_INDX_HEADER*)blk;
    return memcmp(ih->magic, "INDX", 4) == 0 &&
           ntfs_apply_fixup_read(blk, size, ih->usaOffset, ih->usaCount) &&
           ih->entriesOffset >= 16 && ih->entriesOffset <= ih->totalSize && ih->totalSize <= size - 24;
}

/**
 *  폴더 색인 블록 하나 쓰기
 *
 *  입력   : d (NTFS_DIR*) - 열어 둔 폴더
 *           block (QWORD) - 블록 번호
 *           blk (BYTE*) - 블록 내용. 고침 번호가 들어가 바뀐다
 *  출력   : blk (BYTE*) - 블록 내용. 고침 번호가 들어가 바뀐다
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → NTFS_DeleteFile() → ntfs_dir_update_or_remove() → ntfs_dir_write_block()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_dir_update_or_remove() → ntfs_dir_write_block()
 *  호출하는 곳 : ntfs_dir_insert_entry(), ntfs_dir_update_or_remove()
 *  호출하는 함수 : ntfs_apply_fixup_write(), ntfs_write_runs()
 */
static BOOL ntfs_dir_write_block(NTFS_DIR* d, QWORD block, BYTE* blk)
{
    DWORD size = d->vol->indexBlockSize;
    NTFS_INDX_HEADER* ih = (NTFS_INDX_HEADER*)blk;
    ntfs_apply_fixup_write(blk, size, ih->usaOffset, ih->usaCount);
    return ntfs_write_runs(d->vol, d->alloc.runs, d->alloc.runCount, block * size, size, blk);
}

/**
 *  노드의 항목 하나 꺼내기
 *
 *  입력   : node (BYTE*) - 색인 노드의 시작
 *           off (DWORD) - 노드 안의 위치
 *           total (DWORD) - 노드에서 쓰는 전체 크기
 *  출력   : bad (BOOL*) - 노드가 깨졌으면 TRUE
 *  반환   : NTFS_INDEX_ENTRY* - 항목, 노드의 끝이면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → NTFS_DeleteFile() → ntfs_dir_update_or_remove() → ntfs_node_entry()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_dir_update_or_remove() → ntfs_node_entry()
 *  호출하는 곳 : ntfs_scan_node(), ntfs_find_sorted(), ntfs_dir_rebuild(), ntfs_dir_insert_entry(), ntfs_dir_update_or_remove(), ntfs_dir_is_empty()
 */
static NTFS_INDEX_ENTRY* ntfs_node_entry(BYTE* node, DWORD off, DWORD total, BOOL* bad)
{
    NTFS_INDEX_ENTRY* e = (NTFS_INDEX_ENTRY*)(node + off);
    if (off + sizeof(NTFS_INDEX_ENTRY) > total || e->entryLength < sizeof(NTFS_INDEX_ENTRY) ||
        // [비트] 항목의 크기는 8의 배수여야 한다
        (e->entryLength & 7) || off + e->entryLength > total)
    {
        *bad = TRUE;
        return NULL;
    }
    // [비트] 비트 1이 1이면 노드의 끝을 나타내는 이름 없는 항목이다
    if (e->flags & 0x02) return NULL;
    const NTFS_FILENAME_ATTR* fn = (const NTFS_FILENAME_ATTR*)(e + 1);
    if (e->keyLength < 68 || sizeof(NTFS_INDEX_ENTRY) + e->keyLength > e->entryLength ||
        66 + (DWORD)fn->nameLength * 2 > e->keyLength)
    {
        *bad = TRUE;
        return NULL;
    }
    return e;
}

/**
 *  노드의 항목을 차례로 보기 (이름 찾기나 목록 만들기)
 *
 *  기능   : 짧은 이름(8.3)만 있는 항목과 시스템 파일은 건너뛴다
 *  입력   : d (NTFS_DIR*) - 열어 둔 폴더
 *           node (BYTE*) - 색인 노드의 시작
 *           off (DWORD) - 노드 안의 위치
 *           total (DWORD) - 노드에서 쓰는 전체 크기
 *           ctx (NTFS_ENUM_CTX*) - 찾는 이름이나 목록을 담을 곳
 *  반환   : BOOL - 노드가 깨지지 않았으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_ListDir() → VFS_ListDir() → NTFS_ListDir() → ntfs_walk_dir() → ntfs_scan_node()
 *           또는 부트로더 → START → Main() → … → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_resolve_path() → ntfs_walk_dir() → ntfs_scan_node()
 *  호출하는 곳 : ntfs_find_sorted(), ntfs_walk_dir()
 *  호출하는 함수 : ntfs_node_entry(), ntfs_utf16_to_ascii(), ntfs_stricmp(), memset(), memcpy(), strlen(), VFS_FromNtTime(), ntfs_get_file_real_size()
 */
static BOOL ntfs_scan_node(NTFS_DIR* d, BYTE* node, DWORD off, DWORD total, NTFS_ENUM_CTX* ctx)
{
    BOOL bad = FALSE;
    NTFS_INDEX_ENTRY* e;
    for (; !ctx->found && (e = ntfs_node_entry(node, off, total, &bad)) != NULL; off += e->entryLength)
    {
        const NTFS_FILENAME_ATTR* fn = (const NTFS_FILENAME_ATTR*)(e + 1);
        // [비트] 아래 48비트가 MFT 레코드 번호다
        QWORD mftNum = e->mftRef & 0x0000FFFFFFFFFFFFULL;
        if (fn->nameNamespace == 2 || fn->nameLength == 0 || mftNum < 16)
            continue;   // 8.3 alias, or a system file
        char name[VFS_MAX_NAME];
        ntfs_utf16_to_ascii(fn->name, fn->nameLength, name, sizeof(name));
        if ((d->dirMft == NTFS_MFT_ROOT && name[0] == '$') || (name[0] == '.' && name[1] == '\0'))
            continue;   // $Recycle.Bin and the like
        // [비트] 이 비트가 1이면 폴더다
        BOOL isDir = ((fn->flags & 0x10000000U) != 0);
        if (ctx->findName)
        {
            if (ntfs_stricmp(name, ctx->findName) == 0)
            {
                ctx->found = TRUE;
                ctx->foundMftNum = mftNum;
                ctx->foundIsDir = isDir;
            }
        }
        else if (ctx->count < ctx->maxEntries)
        {
            VFS_DIRENTRY* out = &ctx->entries[ctx->count++];
            memset(out, 0, sizeof(*out));
            memcpy(out->name, name, strlen(name) + 1);
            out->isDir = isDir;
            out->mtime = VFS_FromNtTime(fn->modifyTime);
            if (!isDir)
                out->size = (fn->realSize > 0 || fn->allocSize == 0) ? fn->realSize
                            : ntfs_get_file_real_size(d->vol, mftNum, fn->realSize);
        }
        else
            return !bad;
    }
    return !bad;
}

/**
 *  정렬 순서를 따라 이름 찾기 (큰 폴더에서 빠르다)
 *
 *  기능   : 이름보다 큰 첫 항목의 아래 노드로 내려가기를 되풀이한다
 *  입력   : d (NTFS_DIR*) - 열어 둔 폴더
 *           ctx (NTFS_ENUM_CTX*) - 찾는 이름이나 목록을 담을 곳
 *  반환   : BOOL - 찾았으면 TRUE. FALSE는 "이 길에 없다"는 뜻일 뿐이라 전체를 다시 살펴야 한다
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_ListDir() → VFS_ListDir() → NTFS_ListDir() → ntfs_walk_dir() → ntfs_find_sorted()
 *           또는 부트로더 → START → Main() → … → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_resolve_path() → ntfs_walk_dir() → ntfs_find_sorted()
 *  호출하는 곳 : ntfs_walk_dir()
 *  호출하는 함수 : ntfs_ascii_to_utf16(), ntfs_dir_root(), ntfs_node_entry(), ntfs_cmp_utf16_ci(), ntfs_scan_node(), memcpy(), AllocateMemory(), ntfs_dir_read_block(), FreeMemory()
 */
static BOOL ntfs_find_sorted(NTFS_DIR* d, NTFS_ENUM_CTX* ctx)
{
    WORD wName[VFS_MAX_NAME];
    int nLen = ntfs_ascii_to_utf16(ctx->findName, wName, VFS_MAX_NAME);
    NTFS_INDEX_ROOT* ir = ntfs_dir_root(d);
    BYTE* node = (BYTE*)ir + 16;
    DWORD off = ir->entriesOffset, total = ir->totalSize;
    BYTE* blk = NULL;
    int depth;
    for (depth = 0; depth < 16 && !ctx->found; depth++)
    {
        BOOL bad = FALSE;
        NTFS_INDEX_ENTRY* e;
        int cmp = -1;
        for (; (e = ntfs_node_entry(node, off, total, &bad)) != NULL; off += e->entryLength)
        {
            const NTFS_FILENAME_ATTR* fn = (const NTFS_FILENAME_ATTR*)(e + 1);
            cmp = ntfs_cmp_utf16_ci(wName, nLen, fn->name, fn->nameLength);
            if (cmp <= 0) break;
        }
        if (bad) break;
        if (e && cmp == 0)
        {
            // Same rules as for the whole directory (system files, 8.3 aliases)
            DWORD len = e->entryLength;
            ntfs_scan_node(d, (BYTE*)e, 0, len, ctx);
            break;
        }
        e = (NTFS_INDEX_ENTRY*)(node + off);
        // [비트] 비트 0이 0이면 아래 노드가 없다
        if (!(e->flags & 0x01)) break;
        QWORD vcn;
        memcpy(&vcn, (BYTE*)e + e->entryLength - 8, 8);
        if (!blk) blk = (BYTE*)AllocateMemory(d->vol->indexBlockSize);
        if (!blk || !ntfs_dir_read_block(d, vcn * d->vcnSize / d->vol->indexBlockSize, blk)) break;
        node = blk + 24;
        off = ((NTFS_INDX_HEADER*)blk)->entriesOffset;
        total = ((NTFS_INDX_HEADER*)blk)->totalSize;
    }
    if (blk) FreeMemory(blk);
    return ctx->found;
}

/**
 *  폴더의 모든 항목 보기
 *
 *  기능   : 이름을 찾을 때는 먼저 정렬 순서로 찾고, 못 찾으면 모든 블록을 본다. 읽지 못한 블록이 있으면 vol->scanError를 켠다
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           dirMft (QWORD) - 폴더의 MFT 레코드 번호
 *           ctx (NTFS_ENUM_CTX*) - 찾는 이름이나 목록을 담을 곳
 *  반환   : BOOL - 폴더를 열었으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_ListDir() → VFS_ListDir() → NTFS_ListDir() → ntfs_walk_dir()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_resolve_path() → ntfs_walk_dir()
 *  호출하는 곳 : ntfs_resolve_path(), NTFS_ListDir()
 *  호출하는 함수 : GetTickCount(), ntfs_dir_open(), ntfs_find_sorted(), ntfs_dir_close(), ntfs_dir_root(), ntfs_scan_node(), ntfs_dir_load_bitmap(), AllocateMemory(), ntfs_dir_read_block(), DebugLog_Write(), FreeMemory()
 */
static BOOL ntfs_walk_dir(NTFS_VOLUME* vol, QWORD dirMft, NTFS_ENUM_CTX* ctx)
{
    QWORD walkStart = GetTickCount();
    NTFS_DIR d;
    if (!ntfs_dir_open(vol, dirMft, &d))
        return FALSE;
    // Names that older versions put into the wrong block, and cut off names, are found by the full scan below
    if (ctx->findName && d.numBlocks > 1 && ntfs_find_sorted(&d, ctx))
    {
        ntfs_dir_close(&d);
        return TRUE;
    }
    NTFS_INDEX_ROOT* ir = ntfs_dir_root(&d);
    BOOL whole = ntfs_scan_node(&d, (BYTE*)ir + 16, ir->entriesOffset, ir->totalSize, ctx);

    if (d.numBlocks > 0 && !ctx->found)
    {
        // Blocks that are not in use still hold old entries, so the bitmap decides
        BYTE* bits = ntfs_dir_load_bitmap(&d);
        BYTE* blk = (BYTE*)AllocateMemory(vol->indexBlockSize);
        QWORD b;
        int errors = 0;
        if (!bits || !blk) whole = FALSE;
        for (b = 0; bits && blk && b < d.numBlocks && !ctx->found && errors < 4; b++)
        {
            if (!ctx->findName && ctx->count >= ctx->maxEntries) break;
            // [비트] 비트가 0이면 쓰지 않는 블록이다
            if (!(bits[b / 8] & (1U << (b & 7)))) continue;
            NTFS_INDX_HEADER* ih = (NTFS_INDX_HEADER*)blk;
            if (!ntfs_dir_read_block(&d, b, blk) ||
                !ntfs_scan_node(&d, blk + 24, ih->entriesOffset, ih->totalSize, ctx))
            {
                DebugLog_Write("NTFS", "WALK_BAD_BLOCK dirMft=%lu blk=%lu/%lu", dirMft, b, d.numBlocks);
                whole = FALSE;
                errors++;
            }
        }
        if (bits) FreeMemory(bits);
        if (blk) FreeMemory(blk);
    }
    if (!whole) vol->scanError = TRUE;

    QWORD walkDt = GetTickCount() - walkStart;
    if (walkDt >= 200)
    {
        DebugLog_Write("NTFS", "WALK_SLOW dirMft=%lu dt=%lums cnt=%d find=%s",
                       dirMft, walkDt, ctx->count, ctx->findName ? ctx->findName : "-");
    }
    ntfs_dir_close(&d);
    return TRUE;
}

/**
 *  경로의 파일이나 폴더 찾기
 *
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *  출력   : outMft (QWORD*) - MFT 레코드 번호
 *           outIsDir (BOOL*) - 폴더면 TRUE
 *  반환   : BOOL - 있으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → NTFS_ReadFileAt() → ntfs_resolve_path()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_resolve_path()
 *  호출하는 곳 : ntfs_split_parent(), NTFS_ListDir(), NTFS_Stat(), NTFS_ReadFileAt(), NTFS_UpdateBegin(), NTFS_WriteCommit(), NTFS_DeleteFile(), NTFS_CreateDir() 외 2곳
 *  호출하는 함수 : memset(), ntfs_walk_dir()
 */
static BOOL ntfs_resolve_path(NTFS_VOLUME* vol, const char* relPath, QWORD* outMft, BOOL* outIsDir)
{
    QWORD curMft = NTFS_MFT_ROOT;
    BOOL curIsDir = TRUE;

    const char* p = relPath;
    while (*p == '/' || *p == '\\') p++;
    if (*p == '\0')
    {
        *outMft = curMft;
        if (outIsDir) *outIsDir = TRUE;
        return TRUE;
    }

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

        NTFS_ENUM_CTX ctx;
        memset(&ctx, 0, sizeof(ctx));
        ctx.findName = comp;
        if (!ntfs_walk_dir(vol, curMft, &ctx) || !ctx.found)
        {
            return FALSE;
        }

        curMft = ctx.foundMftNum;
        curIsDir = ctx.foundIsDir;
        if (*p && !curIsDir)
            return FALSE;
    }

    *outMft = curMft;
    if (outIsDir) *outIsDir = curIsDir;
    return TRUE;
}

/**
 *  경로를 위 폴더와 마지막 이름으로 나누기
 *
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *  출력   : outParentMft (QWORD*) - 위 폴더의 MFT 레코드 번호
 *           outLeafName (char*) - 마지막 이름
 *  반환   : BOOL - 위 폴더가 있으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → NTFS_DeleteFile() → ntfs_split_parent()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_read_parent() → ntfs_split_parent()
 *  호출하는 곳 : ntfs_read_parent(), NTFS_DeleteFile(), NTFS_DeleteDir(), NTFS_Rename()
 *  호출하는 함수 : memcpy(), ntfs_resolve_path()
 */
static BOOL ntfs_split_parent(NTFS_VOLUME* vol, const char* relPath, QWORD* outParentMft, char* outLeafName)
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
    if (len == 0)
        return FALSE;

    int lastSlash = -1, i;
    for (i = 0; i < len; i++)
    {
        if (clean[i] == '/' || clean[i] == '\\')
            lastSlash = i;
    }

    if (lastSlash < 0)
    {
        *outParentMft = NTFS_MFT_ROOT;
        memcpy(outLeafName, clean, len + 1);
        return TRUE;
    }

    clean[lastSlash] = '\0';
    memcpy(outLeafName, clean + lastSlash + 1, len - lastSlash);
    BOOL isDir = FALSE;
    if (!ntfs_resolve_path(vol, clean, outParentMft, &isDir) || !isDir)
        return FALSE;
    return TRUE;
}

/**
 *  폴더 안의 파일 목록 읽기
 *
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *           maxEntries (int) - entries의 칸 수
 *  출력   : entries (VFS_DIRENTRY*) - 파일 목록
 *  반환   : int - 파일 수, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_ListDir() → VFS_ListDir() → NTFS_ListDir()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] VfsListDirCmd() → VFS_ListDirAll() → VFS_ListDir() → NTFS_ListDir()
 *  호출하는 곳 : VFS_ListDir()
 *  호출하는 함수 : ntfs_resolve_path(), memset(), ntfs_walk_dir()
 */
int NTFS_ListDir(NTFS_VOLUME* vol, const char* relPath, VFS_DIRENTRY* entries, int maxEntries)
{
    QWORD dirMft = NTFS_MFT_ROOT;
    BOOL isDir = TRUE;
    if (!ntfs_resolve_path(vol, relPath, &dirMft, &isDir) || !isDir)
        return -1;

    NTFS_ENUM_CTX ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.entries = entries;
    ctx.maxEntries = maxEntries;
    vol->scanError = FALSE;
    if (!ntfs_walk_dir(vol, dirMft, &ctx))
        return -1;
    return ctx.count;
}

/**
 *  파일이나 폴더 하나의 정보 얻기
 *
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *  출력   : out (VFS_DIRENTRY*) - 종류, 크기, 바뀐 시각
 *  반환   : BOOL - 있으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_GetFileSize() → VFS_Stat() → NTFS_Stat()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_GetFileSize() → VFS_Stat() → NTFS_Stat()
 *  호출하는 곳 : VFS_Stat()
 *  호출하는 함수 : ntfs_resolve_path(), memset(), ntfs_get_file_real_size(), AllocateMemory(), ntfs_read_mft_record(), ntfs_find_attr(), VFS_FromNtTime(), FreeMemory()
 */
BOOL NTFS_Stat(NTFS_VOLUME* vol, const char* relPath, VFS_DIRENTRY* out)
{
    QWORD mftNum = 0;
    BOOL isDir = FALSE;
    if (!ntfs_resolve_path(vol, relPath, &mftNum, &isDir))
        return FALSE;
    memset(out, 0, sizeof(*out));
    out->isDir = isDir;
    out->size = isDir ? 0 : ntfs_get_file_real_size(vol, mftNum, 0);
    BYTE* rec = (BYTE*)AllocateMemory(vol->mftRecordSize);
    if (rec && ntfs_read_mft_record(vol, mftNum, rec))
    {
        NTFS_ATTR_HEADER* a = ntfs_find_attr(rec, vol->mftRecordSize, NTFS_ATTR_STD_INFO, TRUE);
        if (a) out->mtime = VFS_FromNtTime(((NTFS_STD_INFO*)((BYTE*)a + a->res.valueOffset))->modifyTime);
    }
    if (rec) FreeMemory(rec);
    return TRUE;
}

/**
 *  파일의 중간부터 읽기
 *
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *           offset (QWORD) - 시작 위치
 *           maxLen (QWORD) - 읽을 바이트 수
 *  출력   : buf (void*) - 읽은 데이터
 *           outRead (QWORD*) - 실제로 읽은 바이트 수
 *  반환   : BOOL - 성공하면 TRUE. 압축, 암호화된 파일은 FALSE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → NTFS_ReadFileAt()
 *           또는 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetFileVersionInfoSizeA() → ver_load() → VFS_ReadFileAt() → NTFS_ReadFileAt()
 *  호출하는 곳 : NTFS_ReadFile(), VFS_ReadFileAt(), VFS_UpdaterWriteAt()
 *  호출하는 함수 : ntfs_resolve_path(), AllocateMemory(), ntfs_read_mft_record(), ntfs_open_stream(), ntfs_find_attr(), DebugLog_Write(), ntfs_stream_read(), ntfs_close_stream(), FreeMemory()
 */
BOOL NTFS_ReadFileAt(NTFS_VOLUME* vol, const char* relPath, QWORD offset, void* buf, QWORD maxLen, QWORD* outRead)
{
    if (outRead) *outRead = 0;
    QWORD mftNum = 0;
    BOOL isDir = FALSE;
    if (!ntfs_resolve_path(vol, relPath, &mftNum, &isDir) || isDir)
        return FALSE;

    BYTE* rec = (BYTE*)AllocateMemory(vol->mftRecordSize);
    if (!rec) return FALSE;
    NTFS_STREAM st;
    BOOL ok = ntfs_read_mft_record(vol, mftNum, rec) &&
              ntfs_open_stream(vol, mftNum, rec, NTFS_ATTR_DATA, 0, &st) == 1;
    if (ok)
    {
        // The bytes on the disk are not the contents of compressed, encrypted or cloud files.
        // Handing them out would make a copy look good although it is not.
        // [비트] 0x00FF = 압축, 0x4000 = 암호화
        if ((st.flags & 0x40FF) || ntfs_find_attr(rec, vol->mftRecordSize, NTFS_ATTR_REPARSE, TRUE))
        {
            DebugLog_Write("NTFS", "READ_UNSUPPORTED rel=%s flags=%x", relPath, st.flags);
            ok = FALSE;
        }
        else if (offset < st.realSize)
        {
            QWORD toRead = st.realSize - offset;
            if (toRead > maxLen) toRead = maxLen;
            ok = toRead == 0 || ntfs_stream_read(vol, &st, offset, toRead, (BYTE*)buf);
            if (ok && outRead) *outRead = toRead;
        }
        ntfs_close_stream(&st);
    }
    FreeMemory(rec);
    return ok;
}

/**
 *  파일을 처음부터 읽기
 *
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *           maxLen (QWORD) - buf의 크기
 *  출력   : buf (void*) - 읽은 데이터
 *           outRead (QWORD*) - 실제로 읽은 바이트 수
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : NTFS_ReadFileAt()
 */
BOOL NTFS_ReadFile(NTFS_VOLUME* vol, const char* relPath, void* buf, QWORD maxLen, QWORD* outRead)
{
    return NTFS_ReadFileAt(vol, relPath, 0, buf, maxLen, outRead);
}

// =============================================================================
// Directory index (B+ tree, sorted by name). Windows looks names up by following the order,
// so an entry in the wrong place cannot be found there.
// =============================================================================
/**
 *  폴더 항목 두 개의 순서 비교
 *
 *  기능   : Windows는 이 순서를 따라 이름을 찾으므로 자리가 틀리면 파일을 찾지 못한다
 *  입력   : a (const NTFS_INDEX_ENTRY*) - 첫 번째 항목
 *           b (const NTFS_INDEX_ENTRY*) - 두 번째 항목
 *  반환   : int - a가 앞이면 음수, 같으면 0, 뒤면 양수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → NTFS_CreateDir() → ntfs_dir_insert_entry() → ntfs_cmp_entries()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_dir_insert_entry() → ntfs_cmp_entries()
 *  호출하는 곳 : ntfs_sort_entries(), ntfs_dir_insert_entry()
 *  호출하는 함수 : ntfs_cmp_utf16_ci()
 */
static int ntfs_cmp_entries(const NTFS_INDEX_ENTRY* a, const NTFS_INDEX_ENTRY* b)
{
    const NTFS_FILENAME_ATTR* fa = (const NTFS_FILENAME_ATTR*)(a + 1);
    const NTFS_FILENAME_ATTR* fb = (const NTFS_FILENAME_ATTR*)(b + 1);
    int r = ntfs_cmp_utf16_ci(fa->name, fa->nameLength, fb->name, fb->nameLength);
    int i;
    for (i = 0; r == 0 && i < fa->nameLength; i++)
        if (fa->name[i] != fb->name[i]) r = (fa->name[i] < fb->name[i]) ? -1 : 1;
    return r;
}

/**
 *  폴더 항목 정렬 (병합 정렬)
 *
 *  입력   : list (NTFS_INDEX_ENTRY**) - 항목들
 *           tmp (NTFS_INDEX_ENTRY**) - 같은 크기의 작업 공간
 *           count (int) - 항목 수
 *  출력   : list (NTFS_INDEX_ENTRY**) - 항목들
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → NTFS_DeleteFile() → ntfs_dir_update_or_remove() → ntfs_dir_rebuild() → ntfs_sort_entries()
 *           또는 부트로더 → START → Main() → … → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_dir_update_or_remove() → ntfs_dir_rebuild() → ntfs_sort_entries()
 *  호출하는 곳 : ntfs_dir_rebuild()
 *  호출하는 함수 : ntfs_cmp_entries(), memcpy()
 */
static void ntfs_sort_entries(NTFS_INDEX_ENTRY** list, NTFS_INDEX_ENTRY** tmp, int count)
{
    int width;
    for (width = 1; width < count; width *= 2)
    {
        int lo;
        for (lo = 0; lo < count; lo += 2 * width)
        {
            int mid = (lo + width < count) ? lo + width : count;
            int hi = (lo + 2 * width < count) ? lo + 2 * width : count;
            int a = lo, b = mid, k = lo;
            while (a < mid || b < hi)
                tmp[k++] = (b >= hi || (a < mid && ntfs_cmp_entries(list[a], list[b]) <= 0)) ? list[a++] : list[b++];
        }
        memcpy(list, tmp, count * (int)sizeof(*list));
    }
}

/**
 *  노드에 항목 하나 적기
 *
 *  입력   : e (const NTFS_INDEX_ENTRY*) - 항목. NULL이면 노드의 끝 항목
 *           hasChild (BOOL) - TRUE면 아래 노드가 있다
 *           child (QWORD) - 아래 노드의 번호
 *  출력   : out (BYTE*) - 적을 곳
 *  반환   : DWORD - 적은 바이트 수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → NTFS_CreateDir() → ntfs_put_entry()
 *           또는 32비트 앱 → [gs_vWoW64WideSigs] h32_SHGetFolderPathA() → user_folder() → VFS_CreateDir() → NTFS_CreateDir() → ntfs_put_entry()
 *  호출하는 곳 : ntfs_dir_rebuild(), NTFS_CreateDir()
 *  호출하는 함수 : memset(), memcpy()
 */
static DWORD ntfs_put_entry(BYTE* out, const NTFS_INDEX_ENTRY* e, BOOL hasChild, QWORD child)
{
    // e == NULL: the last entry of a node
    // [비트] 8의 배수로 올림
    DWORD len = e ? (DWORD)((sizeof(NTFS_INDEX_ENTRY) + e->keyLength + 7) & ~7U) : (DWORD)sizeof(NTFS_INDEX_ENTRY);
    NTFS_INDEX_ENTRY* o = (NTFS_INDEX_ENTRY*)out;
    memset(out, 0, len);
    if (e) memcpy(out, e, sizeof(NTFS_INDEX_ENTRY) + e->keyLength);
    // [비트] 비트 1 = 끝 항목, 비트 0 = 아래 노드가 있음
    o->flags = (e ? 0 : 0x02) | (hasChild ? 0x01 : 0);
    if (hasChild)
    {
        memcpy(out + len, &child, 8);
        len += 8;
    }
    o->entryLength = (WORD)len;
    return len;
}

/**
 *  새 트리의 노드 하나 마무리하기 (머리말과 고침 번호)
 *
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           blk (BYTE*) - 블록
 *           off (DWORD) - 노드 안의 위치
 *           vcn (QWORD) - 블록의 번호
 *           inner (BOOL) - TRUE면 아래 노드가 있는 노드
 *  출력   : blk (BYTE*) - 블록
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → NTFS_DeleteFile() → ntfs_dir_update_or_remove() → ntfs_dir_rebuild() → ntfs_close_node()
 *           또는 부트로더 → START → Main() → … → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_dir_update_or_remove() → ntfs_dir_rebuild() → ntfs_close_node()
 *  호출하는 곳 : ntfs_dir_rebuild()
 *  호출하는 함수 : memcpy(), ntfs_apply_fixup_write()
 */
static void ntfs_close_node(NTFS_VOLUME* vol, BYTE* blk, DWORD off, QWORD vcn, BOOL inner)
{
    NTFS_INDX_HEADER* ih = (NTFS_INDX_HEADER*)blk;
    memcpy(ih->magic, "INDX", 4);
    ih->usaOffset = 0x28;
    ih->usaCount = (WORD)(1 + vol->indexBlockSize / 512);
    ih->vcn = vcn;
    // [비트] 고침 배열 뒤를 8의 배수로 올린 곳에서 항목이 시작한다. 위치는 0x18부터 센다
    ih->entriesOffset = ((0x28 + ih->usaCount * 2 + 7) & ~7U) - 24;
    ih->totalSize = off - 24;
    ih->allocSize = vol->indexBlockSize - 24;
    ih->flags = inner ? 1 : 0;
    ntfs_apply_fixup_write(blk, vol->indexBlockSize, ih->usaOffset, ih->usaCount);
}

/**
 *  폴더의 트리를 정렬된 항목으로 새로 만들기
 *
 *  기능   : 새 클러스터에 모두 쓴 다음 폴더의 MFT 레코드를 한 번 써서 바꾼다. 그래서 도중에 멈춰도 예전 폴더가 남는다
 *  입력   : d (NTFS_DIR*) - 열어 둔 폴더
 *           removeMft (QWORD) - 이 파일의 항목은 뺀다. ~0이면 빼지 않는다
 *           addEntry (NTFS_INDEX_ENTRY*) - 더할 항목. NULL이면 더하지 않는다
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → NTFS_DeleteFile() → ntfs_dir_update_or_remove() → ntfs_dir_rebuild()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_dir_update_or_remove() → ntfs_dir_rebuild()
 *  호출하는 곳 : ntfs_dir_insert_entry(), ntfs_dir_update_or_remove()
 *  호출하는 함수 : ntfs_dir_root(), ntfs_find_attr(), DebugLog_Write(), AllocateMemory(), ntfs_dir_load_bitmap(), ntfs_dir_read_block(), ntfs_node_entry(), ntfs_sort_entries(), memcpy(), ntfs_find_attr_vcn() 외 12개
 */
static BOOL ntfs_dir_rebuild(NTFS_DIR* d, QWORD removeMft, NTFS_INDEX_ENTRY* addEntry)
{
    NTFS_VOLUME* vol = d->vol;
    const DWORD size = vol->indexBlockSize, recSize = vol->mftRecordSize;
    NTFS_INDEX_ROOT* ir = ntfs_dir_root(d);
    if (!ir || size < 4096 || ntfs_find_attr(d->rec, recSize, NTFS_ATTR_LIST, TRUE))
    {
        DebugLog_Write("NTFS", "REBUILD_UNSUPPORTED dirMft=%lu", d->dirMft);
        return FALSE;
    }

    BOOL ok = FALSE;
    BYTE* arena = NULL;             // all old nodes
    BYTE* image = NULL;             // all new blocks
    BYTE* newRec = (BYTE*)AllocateMemory(recSize);
    BYTE* attr = (BYTE*)AllocateMemory(recSize);
    BYTE* bits = ntfs_dir_load_bitmap(d);
    NTFS_INDEX_ENTRY** list = NULL;
    NTFS_INDEX_ENTRY** seps = NULL;
    QWORD* child = NULL;
    NTFS_RUN newRuns[16];
    int newRunCount = 0, count = 0;
    QWORD b, used = 0, totalBytes = 0;
    if (!newRec || !attr || !bits) goto done;

    // 1. Collect all entries
    for (b = 0; b < d->numBlocks; b++)
        // [비트] 쓰는 블록의 수를 센다
        if (bits[b / 8] & (1U << (b & 7))) used++;
    QWORD cap = (used * size + recSize) / 80 + 2;
    arena = (BYTE*)AllocateMemory(used * size + 8);
    list = (NTFS_INDEX_ENTRY**)AllocateMemory(cap * sizeof(*list));
    seps = (NTFS_INDEX_ENTRY**)AllocateMemory(cap * sizeof(*seps));
    child = (QWORD*)AllocateMemory((cap + 1) * sizeof(*child));
    if (!arena || !list || !seps || !child) goto done;
    QWORD n = 0;
    for (b = 0; b <= d->numBlocks; b++)
    {
        BYTE* node;
        DWORD off, total;
        if (b == d->numBlocks)      // the root comes last
        {
            node = (BYTE*)ir + 16;
            off = ir->entriesOffset;
            total = ir->totalSize;
        }
        else
        {
            // [비트] 비트가 0이면 쓰지 않는 블록이다
            if (!(bits[b / 8] & (1U << (b & 7)))) continue;
            BYTE* blk = arena + n++ * size;
            if (!ntfs_dir_read_block(d, b, blk)) goto done;
            node = blk + 24;
            off = ((NTFS_INDX_HEADER*)blk)->entriesOffset;
            total = ((NTFS_INDX_HEADER*)blk)->totalSize;
        }
        BOOL bad = FALSE;
        NTFS_INDEX_ENTRY* e;
        for (; (e = ntfs_node_entry(node, off, total, &bad)) != NULL; off += e->entryLength)
        {
            // [비트] 아래 48비트가 MFT 레코드 번호다. 지울 파일이면 건너뛴다
            if ((e->mftRef & 0x0000FFFFFFFFFFFFULL) == removeMft) continue;
            if ((QWORD)count + 1 >= cap) goto done;
            list[count++] = e;
        }
        if (bad) goto done;
    }
    if (addEntry) list[count++] = addEntry;
    ntfs_sort_entries(list, seps, count);
    int i;
    for (i = 0; i < count; i++)
        // [비트] 항목마다 8의 배수로 올린 크기를 더한다
        totalBytes += (sizeof(NTFS_INDEX_ENTRY) + list[i]->keyLength + 7) & ~7U;

    // 2. Few entries: all of them in $INDEX_ROOT
    memcpy(newRec, d->rec, recSize);
    NTFS_ATTR_HEADER* a;
    if ((a = ntfs_find_attr_vcn(newRec, recSize, NTFS_ATTR_INDEX_ALLOC, 4, 0)) != NULL) ntfs_remove_attr(newRec, a);
    if ((a = ntfs_find_attr_vcn(newRec, recSize, NTFS_ATTR_BITMAP, 4, 0)) != NULL) ntfs_remove_attr(newRec, a);
    if ((a = ntfs_find_attr_vcn(newRec, recSize, NTFS_ATTR_INDEX_ROOT, 4, 0)) != NULL) ntfs_remove_attr(newRec, a);

    BYTE root[4096];
    NTFS_INDEX_ROOT* nr = (NTFS_INDEX_ROOT*)root;
    memset(root, 0, sizeof(*nr));
    nr->attrType = NTFS_ATTR_FILENAME;
    nr->collationRule = 1;
    nr->indexBlockSize = size;
    nr->clustersPerIndexBlock = (BYTE)(size / d->vcnSize);
    nr->entriesOffset = 16;
    DWORD off = sizeof(*nr);
    if (((NTFS_MFT_HEADER*)newRec)->usedSize + 32 + off + totalBytes + 16 <= recSize)
    {
        for (i = 0; i < count; i++) off += ntfs_put_entry(root + off, list[i], FALSE, 0);
        off += ntfs_put_entry(root + off, NULL, FALSE, 0);
    }
    else
    {
        // 3. Fill blocks from the leaves up. Between two blocks one entry moves up to the next level.
        // [비트] 블록에서 첫 항목의 위치 (8의 배수)
        const DWORD first = (0x28 + (1 + size / 512) * 2 + 7) & ~7U;
        const DWORD target = size * 3 / 4;
        QWORD maxBlocks = totalBytes / (size / 2) * 5 / 4 + 16, blocks = 0;
        image = (BYTE*)AllocateMemory(maxBlocks * size);
        if (!image) goto done;
        BOOL inner = FALSE;
        for (;;)
        {
            int sepCount = 0;
            QWORD levelStart = blocks;
            i = 0;
            do
            {
                if (blocks >= maxBlocks) goto done;
                BYTE* blk = image + blocks * size;
                memset(blk, 0, size);
                off = first;
                BOOL split = FALSE;
                DWORD start = off;
                while (i < count)
                {
                    // [비트] 항목 크기를 8의 배수로 올리고, 안쪽 노드면 아래 노드 번호 8바이트를 더한다
                    DWORD len = ((sizeof(NTFS_INDEX_ENTRY) + list[i]->keyLength + 7) & ~7U) + (inner ? 8 : 0);
                    if (off > start && off + len > target && i < count - 1) { split = TRUE; break; }
                    if (off + len + 24 > size) goto done;
                    off += ntfs_put_entry(blk + off, list[i], inner, inner ? child[i] : 0);
                    i++;
                }
                off += ntfs_put_entry(blk + off, NULL, inner, inner ? child[i] : 0);
                ntfs_close_node(vol, blk, off, blocks * size / d->vcnSize, inner);
                blocks++;
                if (split) seps[sepCount++] = list[i++];
            } while (sepCount > 0 && (QWORD)sepCount == blocks - levelStart);
            // The next level: the entries that moved up, each with the block on its left
            for (i = 0; i <= sepCount; i++) child[i] = (levelStart + i) * size / d->vcnSize;
            for (i = 0; i < sepCount; i++) list[i] = seps[i];
            count = sepCount;
            inner = TRUE;
            if (sepCount == 0) break;
        }

        QWORD bytes = blocks * size;
        if (!ntfs_alloc_clusters(vol, (bytes + vol->clusterSize - 1) / vol->clusterSize, newRuns, &newRunCount, 16))
        {
            newRunCount = 0;
            goto done;
        }
        if (!ntfs_write_runs(vol, newRuns, newRunCount, 0, bytes, image)) goto done;

        DWORD len = ntfs_make_nonresident(vol, attr, recSize, NTFS_ATTR_INDEX_ALLOC, TRUE, newRuns, newRunCount, bytes);
        if (!ntfs_set_attr(vol, newRec, attr, len)) goto done;
        DWORD bmpLen = (DWORD)((blocks + 63) / 64) * 8;
        if (bmpLen > recSize) goto done;
        BYTE* bmp = image;          // written already
        memset(bmp, 0, bmpLen);
        // [비트] 새 블록을 모두 사용 중으로 표시한다
        for (b = 0; b < blocks; b++) bmp[b / 8] |= (BYTE)(1U << (b & 7));
        len = ntfs_make_resident(attr, recSize, NTFS_ATTR_BITMAP, TRUE, bmp, bmpLen);
        if (!ntfs_set_attr(vol, newRec, attr, len)) goto done;

        off = sizeof(*nr);
        off += ntfs_put_entry(root + off, NULL, TRUE, child[0]);
        nr->flags = 0x01;
    }

    nr->totalSize = nr->allocSize = off - 16;
    DWORD rootLen = ntfs_make_resident(attr, recSize, NTFS_ATTR_INDEX_ROOT, TRUE, root, off);
    if (!ntfs_set_attr(vol, newRec, attr, rootLen)) goto done;
    ok = ntfs_write_mft_record(vol, d->dirMft, newRec);
    if (ok)
    {
        ntfs_free_runs(vol, d->alloc.runs, d->alloc.runCount);
        memcpy(d->rec, newRec, recSize);
    }

done:
    if (!ok && newRunCount) ntfs_free_runs(vol, newRuns, newRunCount);
    if (!ok) DebugLog_Write("NTFS", "REBUILD_FAIL dirMft=%lu entries=%d", d->dirMft, count);
    if (newRec) FreeMemory(newRec);
    if (attr) FreeMemory(attr);
    if (bits) FreeMemory(bits);
    if (arena) FreeMemory(arena);
    if (image) FreeMemory(image);
    if (list) FreeMemory(list);
    if (seps) FreeMemory(seps);
    if (child) FreeMemory(child);
    return ok;
}

/**
 *  폴더에 이름 넣기
 *
 *  기능   : 맞는 자리의 노드에 여유가 있으면 끼워 넣고, 없으면 트리를 새로 만든다
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           dirMft (QWORD) - 폴더의 MFT 레코드 번호
 *           fileMftRef (QWORD) - 파일의 MFT 레코드 번호와 순번
 *           fileName (const char*) - 이름
 *           realSize (QWORD) - 파일 크기
 *           allocSize (QWORD) - 디스크에서 차지하는 크기
 *           isDir (BOOL) - TRUE면 폴더
 *           like (const NTFS_FILENAME_ATTR*) - 옮기는 항목의 날짜와 속성. 새 파일이면 NULL
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → NTFS_CreateDir() → ntfs_dir_insert_entry()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_dir_insert_entry()
 *  호출하는 곳 : NTFS_WriteCommit(), NTFS_CreateDir(), NTFS_Rename()
 *  호출하는 함수 : memset(), ntfs_ascii_to_utf16(), ntfs_dir_open(), VFS_ToNtTime(), VFS_Now(), ntfs_is_dos_name(), memcpy(), ntfs_dir_root(), ntfs_node_entry(), ntfs_cmp_entries() 외 8개
 */
static BOOL ntfs_dir_insert_entry(NTFS_VOLUME* vol, QWORD dirMft, QWORD fileMftRef,
                                  const char* fileName, QWORD realSize, QWORD allocSize, BOOL isDir,
                                  const NTFS_FILENAME_ATTR* like)
{
    // The new entry
    BYTE newEnt[16 + 66 + VFS_MAX_NAME * 2 + 8];
    memset(newEnt, 0, sizeof(newEnt));
    NTFS_INDEX_ENTRY* ie = (NTFS_INDEX_ENTRY*)newEnt;
    NTFS_FILENAME_ATTR* fn = (NTFS_FILENAME_ATTR*)(newEnt + sizeof(NTFS_INDEX_ENTRY));
    WORD wName[VFS_MAX_NAME];
    int nLen = ntfs_ascii_to_utf16(fileName, wName, VFS_MAX_NAME - 1);
    DWORD keyLen = 66 + (DWORD)nLen * 2;
    // [비트] 8의 배수로 올림
    DWORD entLen = (sizeof(NTFS_INDEX_ENTRY) + keyLen + 7) & ~7U;
    ie->mftRef = fileMftRef;
    ie->entryLength = (WORD)entLen;
    ie->keyLength = (WORD)keyLen;

    NTFS_DIR d;
    if (!ntfs_dir_open(vol, dirMft, &d))
        return FALSE;
    // [비트] 아래 48비트 = 폴더의 레코드 번호, 위 16비트 = 순번
    fn->parentRef = (dirMft & 0x0000FFFFFFFFFFFFULL) | ((QWORD)((NTFS_MFT_HEADER*)d.rec)->sequenceNumber << 48);
    fn->createTime = fn->modifyTime = fn->mftChangeTime = fn->accessTime = VFS_ToNtTime(VFS_Now());
    fn->allocSize = allocSize;
    fn->realSize = realSize;
    fn->flags = isDir ? 0x10000000U : 0x20U;
    if (like)
    {
        fn->createTime = like->createTime; fn->modifyTime = like->modifyTime; fn->accessTime = like->accessTime;
        fn->flags = like->flags; fn->reparse = like->reparse;
    }
    fn->nameLength = (BYTE)nLen;
    fn->nameNamespace = ntfs_is_dos_name(fileName) ? 3 : 1;
    memcpy(fn->name, wName, nLen * 2);

    // Go down to the leaf where the name belongs
    NTFS_INDEX_ROOT* ir = ntfs_dir_root(&d);
    BYTE* blk = NULL;
    BYTE* node = (BYTE*)ir + 16;
    DWORD off = ir->entriesOffset, total = ir->totalSize;
    QWORD block = 0;
    BOOL ok = TRUE;
    int depth;
    for (depth = 0; ok && depth < 16; depth++)
    {
        BOOL bad = FALSE;
        NTFS_INDEX_ENTRY* e;
        while ((e = ntfs_node_entry(node, off, total, &bad)) != NULL && ntfs_cmp_entries(ie, e) > 0)
            off += e->entryLength;
        if (bad) { ok = FALSE; break; }
        e = (NTFS_INDEX_ENTRY*)(node + off);
        // [비트] 비트 0이 0이면 아래 노드가 없는 잎 노드다
        if (!(e->flags & 0x01)) break;
        QWORD vcn;
        memcpy(&vcn, (BYTE*)e + e->entryLength - 8, 8);
        block = vcn * d.vcnSize / vol->indexBlockSize;
        if (!blk) blk = (BYTE*)AllocateMemory(vol->indexBlockSize);
        ok = blk && ntfs_dir_read_block(&d, block, blk);
        if (!ok) break;
        node = blk + 24;
        off = ((NTFS_INDX_HEADER*)blk)->entriesOffset;
        total = ((NTFS_INDX_HEADER*)blk)->totalSize;
    }
    if (depth >= 16) ok = FALSE;

    if (ok)
    {
        NTFS_MFT_HEADER* hdr = (NTFS_MFT_HEADER*)d.rec;
        DWORD k;
        if (blk ? (24 + total + entLen <= vol->indexBlockSize) : (hdr->usedSize + entLen <= vol->mftRecordSize))
        {
            BYTE* base = blk ? node : d.rec;
            DWORD end = blk ? total : hdr->usedSize;
            DWORD at = (DWORD)(node + off - base);
            for (k = end - at; k > 0; k--) base[at + entLen + k - 1] = base[at + k - 1];
            memcpy(base + at, newEnt, entLen);
            if (blk)
            {
                ((NTFS_INDX_HEADER*)blk)->totalSize += entLen;
                ok = ntfs_dir_write_block(&d, block, blk);
            }
            else
            {
                NTFS_ATTR_HEADER* a = ntfs_find_attr_vcn(d.rec, vol->mftRecordSize, NTFS_ATTR_INDEX_ROOT, 4, 0);
                a->length += entLen;
                a->res.valueLength += entLen;
                ir->totalSize += entLen;
                ir->allocSize += entLen;
                hdr->usedSize += entLen;
                ok = ntfs_write_mft_record(vol, dirMft, d.rec);
            }
        }
        else
            // [비트] ~0 = 뺄 파일 없음
            ok = ntfs_dir_rebuild(&d, ~0ULL, ie);
    }
    if (blk) FreeMemory(blk);
    ntfs_dir_close(&d);
    return ok;
}

/**
 *  폴더에서 파일의 항목을 모두 빼거나 크기만 고치기
 *
 *  기능   : 한 파일이 8.3 이름으로 항목을 하나 더 가질 수 있어서 모두 찾는다
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           dirMft (QWORD) - 폴더의 MFT 레코드 번호
 *           fileMft (QWORD) - 파일의 MFT 레코드 번호
 *           doRemove (BOOL) - TRUE면 빼고, FALSE면 크기만 고친다
 *           newRealSize (QWORD) - 새 파일 크기
 *           newAllocSize (QWORD) - 디스크에서 차지하는 새 크기
 *  반환   : BOOL - 하나 이상 고쳤으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → NTFS_DeleteFile() → ntfs_dir_update_or_remove()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_dir_update_or_remove()
 *  호출하는 곳 : NTFS_WriteCommit(), NTFS_DeleteFile(), NTFS_DeleteDir(), NTFS_Rename()
 *  호출하는 함수 : ntfs_dir_open(), ntfs_dir_load_bitmap(), AllocateMemory(), ntfs_dir_root(), ntfs_dir_read_block(), ntfs_node_entry(), VFS_ToNtTime(), VFS_Now(), ntfs_find_attr_vcn(), memset() 외 5개
 */
static BOOL ntfs_dir_update_or_remove(NTFS_VOLUME* vol, QWORD dirMft, QWORD fileMft,
                                      BOOL doRemove, QWORD newRealSize, QWORD newAllocSize)
{
    NTFS_DIR d;
    if (!ntfs_dir_open(vol, dirMft, &d))
        return FALSE;
    BYTE* bits = ntfs_dir_load_bitmap(&d);
    BYTE* blk = (BYTE*)AllocateMemory(vol->indexBlockSize);
    BOOL ok = bits && blk, rebuild = FALSE;
    int hits = 0;
    QWORD b;
    for (b = 0; ok && !rebuild && b <= d.numBlocks; b++)
    {
        BOOL isRoot = (b == 0);
        NTFS_INDEX_ROOT* ir = ntfs_dir_root(&d);
        NTFS_INDX_HEADER* ih = (NTFS_INDX_HEADER*)blk;
        if (!isRoot)
        {
            QWORD i = b - 1;
            // [비트] 비트가 0이면 쓰지 않는 블록이다
            if (!(bits[i / 8] & (1U << (i & 7)))) continue;
            if (!ntfs_dir_read_block(&d, i, blk)) { ok = FALSE; break; }
        }
        BYTE* node = isRoot ? (BYTE*)ir + 16 : blk + 24;
        DWORD off = isRoot ? ir->entriesOffset : ih->entriesOffset;
        BOOL bad = FALSE, dirty = FALSE;
        NTFS_INDEX_ENTRY* e;
        while ((e = ntfs_node_entry(node, off, isRoot ? ir->totalSize : ih->totalSize, &bad)) != NULL)
        {
            // [비트] 아래 48비트가 MFT 레코드 번호다
            if ((e->mftRef & 0x0000FFFFFFFFFFFFULL) != fileMft) { off += e->entryLength; continue; }
            hits++;
            dirty = TRUE;
            if (!doRemove)
            {
                NTFS_FILENAME_ATTR* fn = (NTFS_FILENAME_ATTR*)(e + 1);
                fn->realSize = newRealSize;
                fn->allocSize = newAllocSize;
                fn->modifyTime = fn->mftChangeTime = VFS_ToNtTime(VFS_Now());
                off += e->entryLength;
                continue;
            }
            // An entry between two blocks cannot simply disappear
            // [비트] 아래 노드가 있는 항목은 그냥 뺄 수 없어 트리를 새로 만든다
            if (e->flags & 0x01) { rebuild = TRUE; break; }
            DWORD len = e->entryLength, k;
            if (isRoot)
            {
                NTFS_MFT_HEADER* hdr = (NTFS_MFT_HEADER*)d.rec;
                NTFS_ATTR_HEADER* a = ntfs_find_attr_vcn(d.rec, vol->mftRecordSize, NTFS_ATTR_INDEX_ROOT, 4, 0);
                for (k = (DWORD)((BYTE*)e - d.rec); k + len < hdr->usedSize; k++) d.rec[k] = d.rec[k + len];
                memset(d.rec + hdr->usedSize - len, 0, len);
                hdr->usedSize -= len;
                a->length -= len;
                a->res.valueLength -= len;
                ir->totalSize -= len;
                ir->allocSize -= len;
            }
            else
            {
                for (k = off; k + len < ih->totalSize; k++) node[k] = node[k + len];
                ih->totalSize -= len;
                // An index block without a name is not allowed
                // [비트] 노드가 비게 되면 트리를 새로 만든다
                if (((NTFS_INDEX_ENTRY*)(node + ih->entriesOffset))->flags & 0x02) { rebuild = TRUE; break; }
            }
        }
        if (bad) ok = FALSE;
        if (ok && dirty && !rebuild)
            ok = isRoot ? ntfs_write_mft_record(vol, dirMft, d.rec) : ntfs_dir_write_block(&d, b - 1, blk);
    }
    if (ok && rebuild) ok = ntfs_dir_rebuild(&d, fileMft, NULL);
    if (bits) FreeMemory(bits);
    if (blk) FreeMemory(blk);
    ntfs_dir_close(&d);
    return ok && hits > 0;
}

/**
 *  폴더가 비어 있는가
 *
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           dirMft (QWORD) - 폴더의 MFT 레코드 번호
 *  반환   : BOOL - 비었으면 TRUE. 읽지 못한 블록이 있으면 FALSE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_RemoveDirectoryA() → VFS_DeleteDir() → NTFS_DeleteDir() → ntfs_dir_is_empty()
 *           또는 부트로더 → START → Main() → … → VFS_DeleteRecursive() → vfs_delete_recursive_impl() → VFS_DeleteDir() → NTFS_DeleteDir() → ntfs_dir_is_empty()
 *  호출하는 곳 : NTFS_DeleteDir()
 *  호출하는 함수 : ntfs_dir_open(), ntfs_dir_load_bitmap(), AllocateMemory(), ntfs_dir_root(), ntfs_node_entry(), ntfs_dir_read_block(), FreeMemory(), ntfs_dir_close()
 */
static BOOL ntfs_dir_is_empty(NTFS_VOLUME* vol, QWORD dirMft)
{
    NTFS_DIR d;
    if (!ntfs_dir_open(vol, dirMft, &d))
        return FALSE;
    BYTE* bits = ntfs_dir_load_bitmap(&d);
    BYTE* blk = (BYTE*)AllocateMemory(vol->indexBlockSize);
    BOOL bad = !bits || !blk, empty = TRUE;
    NTFS_INDEX_ROOT* ir = ntfs_dir_root(&d);
    if (ntfs_node_entry((BYTE*)ir + 16, ir->entriesOffset, ir->totalSize, &bad)) empty = FALSE;
    QWORD b;
    for (b = 0; empty && !bad && b < d.numBlocks; b++)
    {
        // [비트] 비트가 0이면 쓰지 않는 블록이다
        if (!(bits[b / 8] & (1U << (b & 7)))) continue;
        NTFS_INDX_HEADER* ih = (NTFS_INDX_HEADER*)blk;
        if (!ntfs_dir_read_block(&d, b, blk)) bad = TRUE;
        else if (ntfs_node_entry(blk + 24, ih->entriesOffset, ih->totalSize, &bad)) empty = FALSE;
    }
    if (bits) FreeMemory(bits);
    if (blk) FreeMemory(blk);
    ntfs_dir_close(&d);
    return empty && !bad;
}

// =============================================================================
// NTFS Write / Create / Delete
// =============================================================================
/**
 *  파일 이름으로 쓸 수 있는가
 *
 *  입력   : name (const char*) - 이름
 *  반환   : BOOL - 금지된 글자(" * : < > ? |)가 없으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → NTFS_CreateDir() → ntfs_name_allowed()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_name_allowed()
 *  호출하는 곳 : NTFS_WriteCommit(), NTFS_CreateDir(), NTFS_Rename()
 */
static BOOL ntfs_name_allowed(const char* name)
{
    if (name[0] == '\0' || (name[0] == '.' && (name[1] == '\0' || (name[1] == '.' && name[2] == '\0')))) return FALSE;
    for (; *name; name++)
        if ((BYTE)*name < 0x20 || *name == '"' || *name == '*' || *name == ':' || *name == '<' ||
            *name == '>' || *name == '?' || *name == '|')
            return FALSE;
    return TRUE;
}

/**
 *  새 파일의 MFT 레코드 만들기 (날짜, 이름 속성)
 *
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           mftNum (QWORD) - MFT 레코드 번호
 *           seqNum (WORD) - 순번. 레코드를 다시 쓸 때마다 1씩 커진다
 *           parentRef (QWORD) - 위 폴더의 레코드 번호와 순번
 *           name (const char*) - 이름
 *           isDir (BOOL) - TRUE면 폴더
 *           realSize (QWORD) - 파일 크기
 *           allocSize (QWORD) - 디스크에서 차지하는 크기
 *  출력   : rec (BYTE*) - 만든 레코드
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → NTFS_CreateDir() → ntfs_build_record()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_build_record()
 *  호출하는 곳 : NTFS_WriteCommit(), NTFS_CreateDir()
 *  호출하는 함수 : memset(), memcpy(), VFS_ToNtTime(), VFS_Now(), ntfs_make_resident(), ntfs_set_attr(), ntfs_ascii_to_utf16(), ntfs_is_dos_name()
 */
static void ntfs_build_record(NTFS_VOLUME* vol, QWORD mftNum, WORD seqNum, QWORD parentRef, const char* name,
                              BOOL isDir, QWORD realSize, QWORD allocSize, BYTE* rec)
{
    memset(rec, 0, vol->mftRecordSize);
    NTFS_MFT_HEADER* hdr = (NTFS_MFT_HEADER*)rec;
    memcpy(hdr->magic, "FILE", 4);
    hdr->usaOffset = 0x30;
    hdr->usaCount = (WORD)(1 + vol->mftRecordSize / 512);
    hdr->sequenceNumber = (seqNum == 0) ? 1 : seqNum;
    hdr->hardLinkCount = 1;
    // [비트] 0x30바이트 머리말과 고침 배열 뒤를 8의 배수로 올린 곳에서 속성이 시작한다
    hdr->firstAttrOffset = (WORD)((0x30 + hdr->usaCount * 2 + 7) & ~7);
    hdr->flags = isDir ? 0x0003 : 0x0001;
    hdr->allocSize = vol->mftRecordSize;
    hdr->mftRecordNumber = (DWORD)mftNum;
    *(WORD*)(rec + hdr->usaOffset) = 1;
    *(DWORD*)(rec + hdr->firstAttrOffset) = NTFS_ATTR_END;
    hdr->usedSize = hdr->firstAttrOffset + 8;

    BYTE value[66 + VFS_MAX_NAME * 2];
    BYTE attr[32 + sizeof(value) + 8];
    NTFS_STD_INFO si;
    memset(&si, 0, sizeof(si));
    si.createTime = si.modifyTime = si.mftChangeTime = si.accessTime = VFS_ToNtTime(VFS_Now());
    si.fileAttrs = isDir ? 0 : 0x20; // ARCHIVE
    DWORD len = ntfs_make_resident(attr, sizeof(attr), NTFS_ATTR_STD_INFO, FALSE, &si, sizeof(si));
    ntfs_set_attr(vol, rec, attr, len);

    NTFS_FILENAME_ATTR* fn = (NTFS_FILENAME_ATTR*)value;
    WORD wName[VFS_MAX_NAME];
    int nLen = ntfs_ascii_to_utf16(name, wName, VFS_MAX_NAME - 1);
    memset(value, 0, sizeof(value));
    fn->parentRef = parentRef;
    fn->createTime = fn->modifyTime = fn->mftChangeTime = fn->accessTime = VFS_ToNtTime(VFS_Now());
    fn->allocSize = allocSize;
    fn->realSize = realSize;
    fn->flags = isDir ? 0x10000000U : 0x20;
    fn->nameLength = (BYTE)nLen;
    fn->nameNamespace = ntfs_is_dos_name(name) ? 3 : 1;
    memcpy(fn->name, wName, nLen * 2);
    len = ntfs_make_resident(attr, sizeof(attr), NTFS_ATTR_FILENAME, FALSE, value, 66 + (DWORD)nLen * 2);
    ((NTFS_ATTR_HEADER*)attr)->res.indexedFlag = 1;
    ntfs_set_attr(vol, rec, attr, len);
}

/**
 *  MFT 레코드와 그 파일이 쓰던 클러스터 모두 돌려주기
 *
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           mftNum (QWORD) - MFT 레코드 번호
 *           rec (BYTE*) - MFT 레코드의 내용
 *           withList (BOOL) - TRUE면 다른 레코드에 있는 조각까지 돌려준다
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → NTFS_DeleteFile() → ntfs_release_record()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit() → NTFS_DeleteFile() → ntfs_release_record()
 *  호출하는 곳 : NTFS_DeleteFile(), NTFS_DeleteDir()
 *  호출하는 함수 : ntfs_load_attr_list(), ntfs_write_mft_record(), FreeMemory(), memset(), ntfs_stream_add(), ntfs_free_runs(), ntfs_close_stream(), ntfs_mft_bitmap_free(), ntfs_next_list_entry(), ntfs_read_mft_record()
 */
static void ntfs_release_record(NTFS_VOLUME* vol, QWORD mftNum, BYTE* rec, BOOL withList)
{
    BYTE* list = NULL;
    DWORD listLen = 0;
    if (withList) ntfs_load_attr_list(vol, rec, &list, &listLen);

    // First the record: its clusters are free only when nothing points to them any more
    NTFS_MFT_HEADER* hdr = (NTFS_MFT_HEADER*)rec;
    hdr->flags = 0;
    if (++hdr->sequenceNumber == 0) hdr->sequenceNumber = 1;
    if (!ntfs_write_mft_record(vol, mftNum, rec))
    {
        if (list) FreeMemory(list);
        return;
    }
    DWORD off = hdr->firstAttrOffset;
    while (off + 24 <= vol->mftRecordSize)
    {
        NTFS_ATTR_HEADER* a = (NTFS_ATTR_HEADER*)(rec + off);
        if (a->type == NTFS_ATTR_END || a->length < 24 || off + a->length > vol->mftRecordSize) break;
        if (a->nonResident)
        {
            NTFS_STREAM st;
            memset(&st, 0, sizeof(st));
            if (ntfs_stream_add(&st, a)) ntfs_free_runs(vol, st.runs, st.runCount);
            ntfs_close_stream(&st);
        }
        off += a->length;
    }
    ntfs_mft_bitmap_free(vol, mftNum);

    if (list)
    {
        DWORD pos = 0;
        const NTFS_LIST_ENTRY* e;
        while ((e = ntfs_next_list_entry(list, listLen, &pos)) != NULL)
        {
            // [비트] 아래 48비트가 MFT 레코드 번호다
            QWORD num = e->mftRef & 0x0000FFFFFFFFFFFFULL;
            if (num == mftNum || num < NTFS_MFT_FIRST_USER || !ntfs_read_mft_record(vol, num, rec)) continue;
            // [비트] 비트 0 = 사용 중. 본체 레코드 번호(아래 48비트)가 이 파일과 같은지도 확인한다
            if ((hdr->flags & 0x01) && (hdr->baseRecord & 0x0000FFFFFFFFFFFFULL) == mftNum)
                ntfs_release_record(vol, num, rec, FALSE);
        }
        FreeMemory(list);
    }
}

/**
 *  파일의 이름 수 (하드 링크, 8.3 이름은 빼고)
 *
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           rec (BYTE*) - MFT 레코드의 내용
 *  반환   : int - 이름의 수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → NTFS_DeleteFile() → ntfs_count_links()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit() → NTFS_DeleteFile() → ntfs_count_links()
 *  호출하는 곳 : NTFS_DeleteFile(), NTFS_Rename()
 */
static int ntfs_count_links(NTFS_VOLUME* vol, BYTE* rec)
{
    NTFS_MFT_HEADER* hdr = (NTFS_MFT_HEADER*)rec;
    DWORD off = hdr->firstAttrOffset;
    int aliases = 0;
    while (off + 24 <= vol->mftRecordSize)
    {
        NTFS_ATTR_HEADER* a = (NTFS_ATTR_HEADER*)(rec + off);
        if (a->type == NTFS_ATTR_END || a->length < 24 || off + a->length > vol->mftRecordSize) break;
        if (a->type == NTFS_ATTR_FILENAME &&
            ((NTFS_FILENAME_ATTR*)((BYTE*)a + a->res.valueOffset))->nameNamespace == 2) aliases++;
        off += a->length;
    }
    return hdr->hardLinkCount - aliases;
}

/**
 *  위 폴더의 레코드 읽기
 *
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *  출력   : parentMft (QWORD*) - 위 폴더의 레코드 번호
 *           parentRef (QWORD*) - 레코드 번호와 순번
 *           leaf (char*) - 마지막 이름
 *           rec (BYTE*) - 위 폴더의 레코드
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → NTFS_CreateDir() → ntfs_read_parent()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_read_parent()
 *  호출하는 곳 : NTFS_WriteCommit(), NTFS_CreateDir(), NTFS_Rename()
 *  호출하는 함수 : ntfs_split_parent(), ntfs_read_mft_record()
 */
static BOOL ntfs_read_parent(NTFS_VOLUME* vol, const char* relPath, QWORD* parentMft, QWORD* parentRef, char* leaf, BYTE* rec)
{
    if (!ntfs_split_parent(vol, relPath, parentMft, leaf) || !ntfs_read_mft_record(vol, *parentMft, rec))
        return FALSE;
    // [비트] 아래 48비트 = 레코드 번호, 위 16비트 = 순번
    *parentRef = (*parentMft & 0x0000FFFFFFFFFFFFULL) | ((QWORD)((NTFS_MFT_HEADER*)rec)->sequenceNumber << 48);
    return TRUE;
}

/**
 *  새 파일에 쓸 MFT 레코드 얻기
 *
 *  기능   : 전에 쓰던 레코드면 순번을 이어서 센다
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           mftNum (QWORD*) - MFT 레코드 번호
 *  출력   : seqNum (WORD*) - 순번
 *           rec (BYTE*) - 레코드의 예전 내용
 *  반환   : BOOL - 성공하면 TRUE. 비트맵과 달리 실제로는 쓰는 중이면 FALSE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → NTFS_CreateDir() → ntfs_new_record()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_new_record()
 *  호출하는 곳 : NTFS_WriteCommit(), NTFS_CreateDir()
 *  호출하는 함수 : ntfs_mft_bitmap_alloc(), ntfs_read_mft_record(), DebugLog_Write()
 */
static BOOL ntfs_new_record(NTFS_VOLUME* vol, QWORD* mftNum, WORD* seqNum, BYTE* rec)
{
    if (!ntfs_mft_bitmap_alloc(vol, mftNum))
        return FALSE;
    *seqNum = 1;
    if (ntfs_read_mft_record(vol, *mftNum, rec))
    {
        NTFS_MFT_HEADER* hdr = (NTFS_MFT_HEADER*)rec;
        // [비트] 비트 0이 1이면 쓰는 중인 레코드다
        if (hdr->flags & 0x01)
        {
            // In use, although the bitmap says it is free: damaged volume, leave it alone
            DebugLog_Write("NTFS", "MFT_IN_USE mft=%lu", *mftNum);
            return FALSE;
        }
        if (hdr->sequenceNumber) *seqNum = hdr->sequenceNumber;
    }
    return TRUE;
}

// Reserve clusters, write the data in pieces, then publish the file in its directory.
// An existing file stays untouched until the new data is completely on the disk.
#define NTFS_RESIDENT_MAX 400

/**
 *  쓸 파일의 클러스터 예약
 *
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           job (VFS_WRITE_JOB*) - 쓰는 중인 파일의 상태
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterOpen() → NTFS_WriteBegin() → ntfs_job_alloc()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CloseHandle() → VFS_WriteFile() → VFS_WriterOpen() → NTFS_WriteBegin() → ntfs_job_alloc()
 *  호출하는 곳 : NTFS_WriteBegin(), ntfs_set_job_data()
 *  호출하는 함수 : AllocateMemory(), ntfs_alloc_clusters(), FreeMemory()
 */
static BOOL ntfs_job_alloc(NTFS_VOLUME* vol, VFS_WRITE_JOB* job)
{
    NTFS_RUN* runs = (NTFS_RUN*)AllocateMemory(sizeof(NTFS_RUN) * NTFS_MAX_RUNS);
    int count = 0;
    if (!runs) return FALSE;
    if (!ntfs_alloc_clusters(vol, (job->len + vol->clusterSize - 1) / vol->clusterSize, runs, &count, NTFS_MAX_RUNS))
    {
        FreeMemory(runs);
        return FALSE;
    }
    job->map = runs;
    job->count = (DWORD)count;
    return TRUE;
}

/**
 *  파일을 나누어 쓰기 시작
 *
 *  기능   : 400바이트까지는 레코드 안에 넣을 것이므로 메모리에만 모은다
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           len (QWORD) - 파일 크기
 *           job (VFS_WRITE_JOB*) - 쓰는 중인 파일의 상태
 *  반환   : BOOL - 성공하면 TRUE, 공간이 모자라면 FALSE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterOpen() → NTFS_WriteBegin()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CloseHandle() → VFS_WriteFile() → VFS_WriterOpen() → NTFS_WriteBegin()
 *  호출하는 곳 : NTFS_WriteFile(), VFS_WriterOpen()
 *  호출하는 함수 : memset(), ntfs_job_alloc(), AllocateMemory()
 */
BOOL NTFS_WriteBegin(NTFS_VOLUME* vol, QWORD len, VFS_WRITE_JOB* job)
{
    memset(job, 0, sizeof(*job));
    job->len = len;
    if (len == 0) return TRUE;
    if (len > NTFS_RESIDENT_MAX) return ntfs_job_alloc(vol, job);
    job->map = AllocateMemory(NTFS_RESIDENT_MAX);   // count stays 0: the data itself
    return job->map != NULL;
}

/**
 *  이미 있는 파일의 중간에 쓸 준비
 *
 *  기능   : 압축되지 않은 보통 파일만 된다. 파일이 바뀌었을 수 있어서 매번 레코드를 다시 읽는다
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *           job (VFS_WRITE_JOB*) - 쓰는 중인 파일의 상태
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_WriteFile() → VFS_UpdaterWriteAt() → vfs_updater_begin() → NTFS_UpdateBegin()
 *  호출하는 곳 : vfs_updater_begin()
 *  호출하는 함수 : FreeMemory(), memset(), ntfs_resolve_path(), AllocateMemory(), ntfs_read_mft_record(), ntfs_open_stream(), ntfs_find_attr(), memcpy(), ntfs_close_stream()
 */
BOOL NTFS_UpdateBegin(NTFS_VOLUME* vol, const char* relPath, VFS_WRITE_JOB* job)
{
    if (job->map) FreeMemory(job->map);
    memset(job, 0, sizeof(*job));
    QWORD mftNum = 0;
    BOOL isDir = FALSE;
    if (!ntfs_resolve_path(vol, relPath, &mftNum, &isDir) || isDir || mftNum < NTFS_MFT_FIRST_USER)
        return FALSE;
    BYTE* rec = (BYTE*)AllocateMemory(vol->mftRecordSize);
    if (!rec) return FALSE;
    NTFS_STREAM st;
    BOOL ok = ntfs_read_mft_record(vol, mftNum, rec) &&
              ntfs_open_stream(vol, mftNum, rec, NTFS_ATTR_DATA, 0, &st) == 1;
    if (ok)
    {
        QWORD clusters = 0;
        int i;
        ok = st.runs && st.runCount > 0 && st.flags == 0 && st.realSize > 0 && st.initSize == st.realSize &&
             !ntfs_find_attr(rec, vol->mftRecordSize, NTFS_ATTR_REPARSE, TRUE);
        for (i = 0; ok && i < st.runCount; i++)
        {
            if (st.runs[i].lcn == 0) ok = FALSE;    // a hole (cluster 0 is the boot sector)
            clusters += st.runs[i].length;
        }
        if (ok && clusters * vol->clusterSize >= st.realSize && (job->map = AllocateMemory((QWORD)st.runCount * sizeof(NTFS_RUN))) != NULL)
        {
            memcpy(job->map, st.runs, st.runCount * (int)sizeof(NTFS_RUN));
            job->count = (DWORD)st.runCount;
            job->len = st.realSize;
        }
        else ok = FALSE;
        ntfs_close_stream(&st);
    }
    FreeMemory(rec);
    return ok;
}

/**
 *  파일의 한 조각 쓰기
 *
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           job (const VFS_WRITE_JOB*) - 쓰는 중인 파일의 상태
 *           offset (QWORD) - 파일 안의 위치
 *           buf (const void*) - 쓸 데이터
 *           len (QWORD) - 바이트 수
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterWrite() → NTFS_WriteChunk()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_WriteFile() → VFS_UpdaterWriteAt() → vfs_updater_chunk() → NTFS_WriteChunk()
 *  호출하는 곳 : NTFS_WriteFile(), VFS_WriterWrite(), vfs_updater_chunk()
 *  호출하는 함수 : memcpy(), ntfs_write_runs()
 */
BOOL NTFS_WriteChunk(NTFS_VOLUME* vol, const VFS_WRITE_JOB* job, QWORD offset, const void* buf, QWORD len)
{
    if (offset + len > job->len) return FALSE;
    if (job->count == 0)
    {
        memcpy((BYTE*)job->map + offset, buf, (int)len);
        return TRUE;
    }
    return ntfs_write_runs(vol, (NTFS_RUN*)job->map, (int)job->count, offset, len, buf);
}

/**
 *  쓰기를 그만두고 예약한 클러스터 돌려주기
 *
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           job (VFS_WRITE_JOB*) - 쓰는 중인 파일의 상태
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterAbort() → NTFS_WriteAbort()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CloseHandle() → VFS_WriteFile() → VFS_WriterAbort() → NTFS_WriteAbort()
 *  호출하는 곳 : NTFS_WriteFile(), VFS_WriterAbort()
 *  호출하는 함수 : ntfs_free_runs(), FreeMemory()
 */
void NTFS_WriteAbort(NTFS_VOLUME* vol, VFS_WRITE_JOB* job)
{
    if (job->map)
    {
        if (job->count) ntfs_free_runs(vol, (NTFS_RUN*)job->map, (int)job->count);
        FreeMemory(job->map);
    }
    job->map = NULL;
    job->count = 0;
}

/**
 *  레코드에 새 데이터 속성 넣기
 *
 *  기능   : 작은 데이터가 레코드에 들어가지 않으면 클러스터로 옮긴다
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           job (VFS_WRITE_JOB*) - 쓰는 중인 파일의 상태
 *           rec (BYTE*) - MFT 레코드의 내용
 *  출력   : attr (BYTE*) - 속성을 만들 작업 공간
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_set_job_data()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CloseHandle() → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_set_job_data()
 *  호출하는 곳 : NTFS_WriteCommit()
 *  호출하는 함수 : AllocateMemory(), memcpy(), ntfs_make_resident(), ntfs_set_attr(), ntfs_job_alloc(), ntfs_write_runs(), FreeMemory(), ntfs_make_nonresident()
 */
static BOOL ntfs_set_job_data(NTFS_VOLUME* vol, VFS_WRITE_JOB* job, BYTE* rec, BYTE* attr)
{
    BYTE* save = (BYTE*)AllocateMemory(vol->mftRecordSize);
    if (!save) return FALSE;
    memcpy(save, rec, vol->mftRecordSize);
    BOOL ok = FALSE;
    if (job->count == 0)
    {
        DWORD len = ntfs_make_resident(attr, vol->mftRecordSize, NTFS_ATTR_DATA, FALSE, job->map, (DWORD)job->len);
        ok = ntfs_set_attr(vol, rec, attr, len);
        if (!ok && job->len)
        {
            void* small = job->map;
            memcpy(rec, save, vol->mftRecordSize);
            if (ntfs_job_alloc(vol, job))
            {
                ok = ntfs_write_runs(vol, (NTFS_RUN*)job->map, (int)job->count, 0, job->len, small);
                FreeMemory(small);
                if (ok)
                {
                    len = ntfs_make_nonresident(vol, attr, vol->mftRecordSize, NTFS_ATTR_DATA, FALSE,
                                                (NTFS_RUN*)job->map, (int)job->count, job->len);
                    ok = ntfs_set_attr(vol, rec, attr, len);
                }
            }
        }
    }
    else
    {
        DWORD len = ntfs_make_nonresident(vol, attr, vol->mftRecordSize, NTFS_ATTR_DATA, FALSE,
                                          (NTFS_RUN*)job->map, (int)job->count, job->len);
        ok = ntfs_set_attr(vol, rec, attr, len);
    }
    FreeMemory(save);
    return ok;
}

/**
 *  새 파일이 디스크에서 차지하는 크기
 *
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           job (const VFS_WRITE_JOB*) - 쓰는 중인 파일의 상태
 *  반환   : QWORD - 바이트 수
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_job_alloc_size()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CloseHandle() → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit() → ntfs_job_alloc_size()
 *  호출하는 곳 : NTFS_WriteCommit()
 */
static QWORD ntfs_job_alloc_size(NTFS_VOLUME* vol, const VFS_WRITE_JOB* job)
{
    // [비트] 레코드 안에 있는 데이터는 8의 배수로 올린다
    if (job->count == 0) return (job->len + 7) & ~7ULL;
    return (job->len + vol->clusterSize - 1) / vol->clusterSize * vol->clusterSize;
}

/**
 *  다 쓴 파일을 폴더에 등록하기
 *
 *  기능   : 같은 이름의 파일이 있으면 그 레코드의 데이터 속성만 바꾸고 예전 클러스터를 돌려준다. 없으면 새 레코드를 만들어 폴더에 넣는다
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *           job (VFS_WRITE_JOB*) - 쓰는 중인 파일의 상태
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CloseHandle() → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit()
 *  호출하는 곳 : NTFS_WriteFile(), VFS_WriterClose()
 *  호출하는 함수 : AllocateMemory(), ntfs_read_parent(), ntfs_name_allowed(), ntfs_resolve_path(), ntfs_read_mft_record(), ntfs_find_attr(), memset(), ntfs_stream_add(), ntfs_set_job_data(), VFS_ToNtTime() 외 12개
 */
BOOL NTFS_WriteCommit(NTFS_VOLUME* vol, const char* relPath, VFS_WRITE_JOB* job)
{
    QWORD parentMft, parentRef, targetMft = 0;
    char leaf[VFS_MAX_NAME];
    BYTE* rec = (BYTE*)AllocateMemory(vol->mftRecordSize);
    BYTE* attr = (BYTE*)AllocateMemory(vol->mftRecordSize);
    BOOL isDir = FALSE, ok = FALSE;
    if (!rec || !attr || !ntfs_read_parent(vol, relPath, &parentMft, &parentRef, leaf, rec) || !ntfs_name_allowed(leaf))
        goto done;

    if (ntfs_resolve_path(vol, relPath, &targetMft, &isDir))
    {
        if (isDir || targetMft < NTFS_MFT_FIRST_USER || !ntfs_read_mft_record(vol, targetMft, rec)) goto done;
        NTFS_ATTR_HEADER* old = ntfs_find_attr(rec, vol->mftRecordSize, NTFS_ATTR_DATA, TRUE);
        // [비트] 0x4000 = 암호화된 파일. 이런 파일과 링크(재분석 지점)는 고치지 않는다
        if (ntfs_find_attr(rec, vol->mftRecordSize, NTFS_ATTR_REPARSE, TRUE) || (old && (old->flags & 0x4000)))
            goto done;      // cloud or encrypted file
        if (!ntfs_find_attr(rec, vol->mftRecordSize, NTFS_ATTR_LIST, TRUE))
        {
            // Replace only $DATA. Names, permissions and other streams of the file stay.
            NTFS_STREAM oldData;
            memset(&oldData, 0, sizeof(oldData));
            if (old && !ntfs_stream_add(&oldData, old)) goto done;
            ok = ntfs_set_job_data(vol, job, rec, attr);
            if (ok)
            {
                NTFS_ATTR_HEADER* a = ntfs_find_attr(rec, vol->mftRecordSize, NTFS_ATTR_STD_INFO, TRUE);
                if (a)
                {
                    NTFS_STD_INFO* si = (NTFS_STD_INFO*)((BYTE*)a + a->res.valueOffset);
                    // [비트] sparse(0x200)와 압축(0x800) 표시를 지운다. 새 데이터는 보통 모양이기 때문이다
                    si->fileAttrs &= ~(0x200U | 0x800U);
                    si->modifyTime = si->mftChangeTime = VFS_ToNtTime(VFS_Now());
                }
                ok = ntfs_write_mft_record(vol, targetMft, rec);
            }
            if (ok)
            {
                if (oldData.runs) ntfs_free_runs(vol, oldData.runs, oldData.runCount);
                ntfs_dir_update_or_remove(vol, parentMft, targetMft, FALSE, job->len, ntfs_job_alloc_size(vol, job));
            }
            ntfs_close_stream(&oldData);
            goto done;
        }
        // A file in many pieces: the data is safe on the disk, so replace the file
        if (!NTFS_DeleteFile(vol, relPath)) goto done;
    }

    WORD seqNum;
    if (!ntfs_new_record(vol, &targetMft, &seqNum, rec)) goto done;
    ntfs_build_record(vol, targetMft, seqNum, parentRef, leaf, FALSE, job->len, ntfs_job_alloc_size(vol, job), rec);
    ok = ntfs_set_job_data(vol, job, rec, attr) && ntfs_write_mft_record(vol, targetMft, rec);
    // [비트] 아래 48비트 = 레코드 번호, 위 16비트 = 순번
    if (ok && !ntfs_dir_insert_entry(vol, parentMft, targetMft | ((QWORD)seqNum << 48), leaf,
                                     job->len, ntfs_job_alloc_size(vol, job), FALSE, NULL))
    {
        ((NTFS_MFT_HEADER*)rec)->flags = 0;
        ntfs_write_mft_record(vol, targetMft, rec);
        ok = FALSE;
    }
    if (!ok) ntfs_mft_bitmap_free(vol, targetMft);

done:
    if (rec) FreeMemory(rec);
    if (attr) FreeMemory(attr);
    if (ok)
    {
        if (job->map) FreeMemory(job->map);
        job->map = NULL;
        job->count = 0;
    }
    return ok;
}

/**
 *  파일 전체를 한 번에 쓰기
 *
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *           buf (const void*) - 파일 내용
 *           len (QWORD) - 바이트 수
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : NTFS_WriteBegin(), NTFS_WriteChunk(), NTFS_WriteCommit(), NTFS_WriteAbort()
 */
BOOL NTFS_WriteFile(NTFS_VOLUME* vol, const char* relPath, const void* buf, QWORD len)
{
    VFS_WRITE_JOB job;
    if (!NTFS_WriteBegin(vol, len, &job))
        return FALSE;
    if ((len == 0 || NTFS_WriteChunk(vol, &job, 0, buf, len)) && NTFS_WriteCommit(vol, relPath, &job))
        return TRUE;
    NTFS_WriteAbort(vol, &job);
    return FALSE;
}

/**
 *  파일 지우기
 *
 *  기능   : 폴더에서 이름을 빼고 레코드와 클러스터를 돌려준다. 이름이 여러 개인 파일(하드 링크)은 지우지 않는다
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → NTFS_DeleteFile()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterClose() → NTFS_WriteCommit() → NTFS_DeleteFile()
 *  호출하는 곳 : NTFS_WriteCommit(), VFS_DeleteFile()
 *  호출하는 함수 : ntfs_split_parent(), ntfs_resolve_path(), AllocateMemory(), ntfs_read_mft_record(), ntfs_count_links(), DebugLog_Write(), ntfs_dir_update_or_remove(), ntfs_release_record(), FreeMemory()
 */
BOOL NTFS_DeleteFile(NTFS_VOLUME* vol, const char* relPath)
{
    QWORD parentMft = NTFS_MFT_ROOT, targetMft = 0;
    char leaf[VFS_MAX_NAME];
    BOOL isDir = FALSE;
    if (!ntfs_split_parent(vol, relPath, &parentMft, leaf) ||
        !ntfs_resolve_path(vol, relPath, &targetMft, &isDir) || isDir || targetMft < NTFS_MFT_FIRST_USER)
        return FALSE;

    BYTE* rec = (BYTE*)AllocateMemory(vol->mftRecordSize);
    if (!rec) return FALSE;
    BOOL ok = ntfs_read_mft_record(vol, targetMft, rec);
    if (ok && ntfs_count_links(vol, rec) > 1)
    {
        // Another directory still shows this file
        DebugLog_Write("NTFS", "DELETE_HARDLINK rel=%s links=%d", relPath, ((NTFS_MFT_HEADER*)rec)->hardLinkCount);
        ok = FALSE;
    }
    if (ok) ok = ntfs_dir_update_or_remove(vol, parentMft, targetMft, TRUE, 0, 0);
    if (ok) ntfs_release_record(vol, targetMft, rec, TRUE);
    FreeMemory(rec);
    return ok;
}

/**
 *  폴더 만들기
 *
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *  반환   : BOOL - 만들었거나 이미 있으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → NTFS_CreateDir()
 *           또는 32비트 앱 → [gs_vWoW64WideSigs] h32_SHGetFolderPathA() → user_folder() → VFS_CreateDir() → NTFS_CreateDir()
 *  호출하는 곳 : VFS_CreateDir()
 *  호출하는 함수 : ntfs_resolve_path(), AllocateMemory(), ntfs_read_parent(), ntfs_name_allowed(), ntfs_new_record(), FreeMemory(), memset(), ntfs_put_entry(), ntfs_build_record(), ntfs_make_resident() 외 4개
 */
BOOL NTFS_CreateDir(NTFS_VOLUME* vol, const char* relPath)
{
    QWORD existMft = 0;
    BOOL existIsDir = FALSE;
    if (ntfs_resolve_path(vol, relPath, &existMft, &existIsDir))
        return existIsDir; // Already exists: OK if dir, fail if file

    QWORD parentMft, parentRef, newMft = 0;
    WORD seqNum;
    char leaf[VFS_MAX_NAME];
    BYTE* rec = (BYTE*)AllocateMemory(vol->mftRecordSize);
    if (!rec) return FALSE;
    if (!ntfs_read_parent(vol, relPath, &parentMft, &parentRef, leaf, rec) || !ntfs_name_allowed(leaf) ||
        !ntfs_new_record(vol, &newMft, &seqNum, rec))
    {
        FreeMemory(rec);
        return FALSE;
    }

    // Empty $INDEX_ROOT "$I30"
    BYTE value[sizeof(NTFS_INDEX_ROOT) + sizeof(NTFS_INDEX_ENTRY)];
    BYTE attr[32 + sizeof(value) + 8];
    NTFS_INDEX_ROOT* ir = (NTFS_INDEX_ROOT*)value;
    memset(value, 0, sizeof(value));
    ir->attrType = NTFS_ATTR_FILENAME;
    ir->collationRule = 1;
    ir->indexBlockSize = vol->indexBlockSize;
    ir->clustersPerIndexBlock = (BYTE)(vol->indexBlockSize /
                                       ((vol->clusterSize <= vol->indexBlockSize) ? vol->clusterSize : 512));
    ir->entriesOffset = 16;
    ir->totalSize = ir->allocSize = 16 + ntfs_put_entry(value + sizeof(*ir), NULL, FALSE, 0);

    ntfs_build_record(vol, newMft, seqNum, parentRef, leaf, TRUE, 0, 0, rec);
    DWORD len = ntfs_make_resident(attr, sizeof(attr), NTFS_ATTR_INDEX_ROOT, TRUE, value, sizeof(value));
    BOOL ok = ntfs_set_attr(vol, rec, attr, len) && ntfs_write_mft_record(vol, newMft, rec);
    // [비트] 아래 48비트 = 레코드 번호, 위 16비트 = 순번
    if (ok && !ntfs_dir_insert_entry(vol, parentMft, newMft | ((QWORD)seqNum << 48), leaf, 0, 0, TRUE, NULL))
    {
        ((NTFS_MFT_HEADER*)rec)->flags = 0;
        ntfs_write_mft_record(vol, newMft, rec);
        ok = FALSE;
    }
    if (!ok) ntfs_mft_bitmap_free(vol, newMft);
    FreeMemory(rec);
    return ok;
}

/**
 *  빈 폴더 지우기
 *
 *  기능   : 안에 파일이 있으면 지우지 않는다. 지우면 그 파일들이 이름 없이 남기 때문이다
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_RemoveDirectoryA() → VFS_DeleteDir() → NTFS_DeleteDir()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] VfsDeleteFileCmd() → VFS_DeleteRecursive() → vfs_delete_recursive_impl() → VFS_DeleteDir() → NTFS_DeleteDir()
 *  호출하는 곳 : VFS_DeleteDir()
 *  호출하는 함수 : ntfs_split_parent(), ntfs_resolve_path(), AllocateMemory(), ntfs_read_mft_record(), ntfs_dir_is_empty(), ntfs_dir_update_or_remove(), ntfs_release_record(), FreeMemory()
 */
BOOL NTFS_DeleteDir(NTFS_VOLUME* vol, const char* relPath)
{
    QWORD parentMft = NTFS_MFT_ROOT, targetMft = 0;
    char leaf[VFS_MAX_NAME];
    BOOL isDir = FALSE;
    if (!ntfs_split_parent(vol, relPath, &parentMft, leaf) ||
        !ntfs_resolve_path(vol, relPath, &targetMft, &isDir) || !isDir || targetMft < NTFS_MFT_FIRST_USER)
        return FALSE;

    BYTE* rec = (BYTE*)AllocateMemory(vol->mftRecordSize);
    if (!rec) return FALSE;
    BOOL ok = ntfs_read_mft_record(vol, targetMft, rec) && ntfs_dir_is_empty(vol, targetMft) &&
              ntfs_dir_update_or_remove(vol, parentMft, targetMft, TRUE, 0, 0);
    if (ok) ntfs_release_record(vol, targetMft, rec, TRUE);
    FreeMemory(rec);
    return ok;
}

/**
 *  한 폴더가 다른 폴더의 안쪽인가 (자기 안으로 옮기기를 막는다)
 *
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           dirMft (QWORD) - 확인할 폴더
 *           inner (QWORD) - 바깥쪽인지 볼 폴더
 *  출력   : rec (BYTE*) - 작업 공간 (MFT 레코드 크기)
 *  반환   : BOOL - 안쪽이거나 읽지 못하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_FileOp() → VFS_Rename() → NTFS_Rename() → ntfs_is_below()
 *  호출하는 곳 : NTFS_Rename()
 *  호출하는 함수 : ntfs_read_mft_record(), ntfs_find_attr()
 */
static BOOL ntfs_is_below(NTFS_VOLUME* vol, QWORD dirMft, QWORD inner, BYTE* rec)
{
    int depth;
    for (depth = 0; depth < 64; depth++)
    {
        if (dirMft == inner) return TRUE;
        if (dirMft == NTFS_MFT_ROOT) return FALSE;
        if (!ntfs_read_mft_record(vol, dirMft, rec)) return TRUE;
        NTFS_ATTR_HEADER* a = ntfs_find_attr(rec, vol->mftRecordSize, NTFS_ATTR_FILENAME, TRUE);
        if (!a || a->nonResident) return TRUE;
        // [비트] 아래 48비트가 위 폴더의 레코드 번호다
        dirMft = ((NTFS_FILENAME_ATTR*)((BYTE*)a + a->res.valueOffset))->parentRef & 0x0000FFFFFFFFFFFFULL;
    }
    return TRUE;
}

/**
 *  이름을 바꾸거나 다른 폴더로 옮기기
 *
 *  기능   : 다른 폴더로 옮길 때는 새 폴더에 이름을 먼저 넣고, 레코드의 이름 속성을 바꾼 다음 옛 이름을 뺀다.
 *           같은 폴더 안에서는 옛 이름을 빼고 새 이름을 넣는다. 도중에 실패하면 원래대로 되돌린다
 *  입력   : vol (NTFS_VOLUME*) - NTFS 볼륨
 *           oldPath (const char*) - 지금 경로
 *           newPath (const char*) - 새 경로
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_FileOp() → VFS_Rename() → NTFS_Rename()
 *  호출하는 곳 : VFS_Rename()
 *  호출하는 함수 : AllocateMemory(), ntfs_split_parent(), ntfs_resolve_path(), ntfs_read_parent(), ntfs_name_allowed(), ntfs_is_below(), ntfs_read_mft_record(), ntfs_count_links(), ntfs_find_attr(), memcpy() 외 10개
 */
BOOL NTFS_Rename(NTFS_VOLUME* vol, const char* oldPath, const char* newPath)
{
    QWORD oldParent, newParent, parentRef, target = 0, other = 0, realSize = 0, allocSize = 0;
    char oldLeaf[VFS_MAX_NAME], newLeaf[VFS_MAX_NAME];
    BOOL isDir = FALSE, otherDir, ok = FALSE;
    const DWORD recSize = vol->mftRecordSize;
    BYTE* rec = (BYTE*)AllocateMemory(recSize);
    BYTE* save = (BYTE*)AllocateMemory(recSize);
    if (!rec || !save) goto done;
    if (!ntfs_split_parent(vol, oldPath, &oldParent, oldLeaf) || !ntfs_resolve_path(vol, oldPath, &target, &isDir) ||
        target < NTFS_MFT_FIRST_USER || !ntfs_read_parent(vol, newPath, &newParent, &parentRef, newLeaf, rec) || !ntfs_name_allowed(newLeaf))
        goto done;
    if (ntfs_resolve_path(vol, newPath, &other, &otherDir) && other != target) goto done;
    if (isDir && ntfs_is_below(vol, newParent, target, rec)) goto done;

    // Only plain cases. Everything else is copied by the caller.
    if (!ntfs_read_mft_record(vol, target, rec) || ntfs_count_links(vol, rec) > 1 ||
        ntfs_find_attr(rec, recSize, NTFS_ATTR_LIST, TRUE) || ntfs_find_attr(rec, recSize, NTFS_ATTR_REPARSE, TRUE))
        goto done;
    memcpy(save, rec, recSize);
    NTFS_ATTR_HEADER* a = ntfs_find_attr(save, recSize, NTFS_ATTR_FILENAME, TRUE);
    if (!a || a->nonResident) goto done;
    NTFS_FILENAME_ATTR like = *(NTFS_FILENAME_ATTR*)((BYTE*)a + a->res.valueOffset);
    if ((a = ntfs_find_attr(save, recSize, NTFS_ATTR_STD_INFO, TRUE)) != NULL && !a->nonResident)
    {
        const NTFS_STD_INFO* si = (const NTFS_STD_INFO*)((BYTE*)a + a->res.valueOffset);
        like.createTime = si->createTime; like.modifyTime = si->modifyTime; like.accessTime = si->accessTime;
        // [비트] 짧은 이름 관련 비트는 남기고 파일 속성(읽기 전용, 숨김 등)을 넣는다
        like.flags = (like.flags & 0x30000000U) | (si->fileAttrs & 0x0000FFFFU);
    }
    // [비트] 폴더 표시 비트
    if (isDir) like.flags |= 0x10000000U;
    else if ((a = ntfs_find_attr(save, recSize, NTFS_ATTR_DATA, TRUE)) != NULL)
    {
        realSize = a->nonResident ? a->nonRes.realSize : a->res.valueLength;
        // [비트] 레코드 안에 있는 데이터는 8의 배수로 올린다
        allocSize = a->nonResident ? a->nonRes.allocSize : (realSize + 7) & ~7ULL;
    }

    // The record with its new name
    BYTE value[66 + VFS_MAX_NAME * 2];
    BYTE attr[32 + sizeof(value) + 8];
    NTFS_FILENAME_ATTR* fn = (NTFS_FILENAME_ATTR*)value;
    WORD wName[VFS_MAX_NAME];
    int nLen = ntfs_ascii_to_utf16(newLeaf, wName, VFS_MAX_NAME - 1);
    memset(value, 0, sizeof(value));
    *fn = like;
    fn->parentRef = parentRef;
    fn->allocSize = allocSize;
    fn->realSize = realSize;
    fn->nameLength = (BYTE)nLen;
    fn->nameNamespace = ntfs_is_dos_name(newLeaf) ? 3 : 1;
    memcpy(fn->name, wName, nLen * 2);
    while ((a = ntfs_find_attr(rec, recSize, NTFS_ATTR_FILENAME, TRUE)) != NULL) ntfs_remove_attr(rec, a);
    DWORD len = ntfs_make_resident(attr, sizeof(attr), NTFS_ATTR_FILENAME, FALSE, value, 66 + (DWORD)nLen * 2);
    ((NTFS_ATTR_HEADER*)attr)->res.indexedFlag = 1;
    if (!ntfs_set_attr(vol, rec, attr, len)) goto done;
    NTFS_MFT_HEADER* hdr = (NTFS_MFT_HEADER*)rec;
    hdr->hardLinkCount = 1;
    // [비트] 아래 48비트 = 레코드 번호, 위 16비트 = 순번
    const QWORD ref = target | ((QWORD)hdr->sequenceNumber << 48);

    if (oldParent == newParent)
    {
        // The old entry is found by its number, so it has to go first
        if (!ntfs_dir_update_or_remove(vol, oldParent, target, TRUE, 0, 0)) goto done;
        ok = ntfs_dir_insert_entry(vol, newParent, ref, newLeaf, realSize, allocSize, isDir, &like);
        if (ok && !ntfs_write_mft_record(vol, target, rec))
        {
            ntfs_dir_update_or_remove(vol, newParent, target, TRUE, 0, 0);
            ok = FALSE;
        }
        if (!ok) ntfs_dir_insert_entry(vol, oldParent, ref, oldLeaf, realSize, allocSize, isDir, &like);
    }
    else
    {
        if (!ntfs_dir_insert_entry(vol, newParent, ref, newLeaf, realSize, allocSize, isDir, &like)) goto done;
        ok = ntfs_write_mft_record(vol, target, rec);
        if (ok && !ntfs_dir_update_or_remove(vol, oldParent, target, TRUE, 0, 0))
        {
            ntfs_write_mft_record(vol, target, save);
            ok = FALSE;
        }
        if (!ok) ntfs_dir_update_or_remove(vol, newParent, target, TRUE, 0, 0);
    }

done:
    if (rec) FreeMemory(rec);
    if (save) FreeMemory(save);
    return ok;
}
