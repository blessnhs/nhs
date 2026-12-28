/**
 *  파일 : FS/ext4.c
 *
 *  전체 기능 : Linux ext2/ext3/ext4 파일 시스템 (읽기 전용)
 *    쓰기는 일부러 넣지 않았다. 저널과 검사합을 제대로 지키지 않으면 다음에 Linux가 볼륨을 망가뜨릴 수 있다
 *    파일마다 아이노드(번호가 있는 256바이트쯤의 기록)가 있고, 폴더는 "이름 → 아이노드 번호"의 목록이다
 *    데이터의 위치는 ext4는 익스텐트 트리(연속 구간), ext2/3은 블록 번호 표(최대 3단계)로 적혀 있다
 *
 *  이 파일을 쓰는 곳 : FS/vfs.c
 */
// Linux ext2 / ext3 / ext4 (read only).
// Writing is left out on purpose: the journal and the metadata checksums would have to be kept right,
// or Linux could damage the volume the next time it mounts it.
#include "ext4.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../DebugLog.h"

#define EXT_SUPER_MAGIC         0xEF53
#define EXT_ROOT_INODE          2

#define EXT_COMPAT_JOURNAL      0x0004
#define EXT_INCOMPAT_FILETYPE   0x0002
#define EXT_INCOMPAT_RECOVER    0x0004
#define EXT_INCOMPAT_META_BG    0x0010
#define EXT_INCOMPAT_EXTENTS    0x0040
#define EXT_INCOMPAT_64BIT      0x0080
// FILETYPE, RECOVER, META_BG, EXTENTS, 64BIT, MMP, FLEX_BG, EA_INODE, CSUM_SEED, LARGEDIR, INLINE_DATA,
// ENCRYPT (only the encrypted files cannot be read), CASEFOLD
#define EXT_INCOMPAT_SUPPORTED  0x3E7D6

#define EXT_FLAG_COMPRESSED     0x00000004U
#define EXT_FLAG_ENCRYPTED      0x00000800U
#define EXT_FLAG_EXTENTS        0x00080000U
#define EXT_FLAG_INLINE         0x10000000U

#define EXT_MODE_TYPE           0xF000
#define EXT_MODE_DIR            0x4000
#define EXT_MODE_FILE           0x8000
#define EXT_MODE_LINK           0xA000

typedef struct
{
    DWORD number;
    WORD  mode;
    DWORD flags;
    QWORD size;
    DWORD mtime;            // UTC
    BYTE  block[60];
} EXT_INODE;

// The last metadata block (inode table, directory, extent tree). The VFS lock protects it.
static BYTE*     g_extBuf;              // 64 KB, the largest block size
static BLOCKDEV* g_extBufDev;           // NULL = empty
static QWORD     g_extBufLBA;

/**
 *  버퍼의 16비트 값
 *
 *  입력   : p (const BYTE*) - 버퍼
 *           off (DWORD) - 위치
 *  반환   : WORD - 값
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → EXT_Probe() → ext_w()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → EXT_Probe() → ext_w()
 *  호출하는 곳 : EXT_Probe(), EXT_Mount(), ext_read_inode(), ext_map_extent(), ext_read_inline(), ext_scan_dir()
 */
static WORD  ext_w(const BYTE* p, DWORD off) { return *(const WORD*)(p + off); }
/**
 *  버퍼의 32비트 값
 *
 *  입력   : p (const BYTE*) - 버퍼
 *           off (DWORD) - 위치
 *  반환   : DWORD - 값
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → EXT_Probe() → ext_d()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → EXT_Probe() → ext_d()
 *  호출하는 곳 : EXT_Probe(), EXT_Mount(), ext_raw_inode(), ext_read_inode(), ext_map_extent(), ext_map_indirect(), ext_read_inline(), ext_scan_dir()
 */
static DWORD ext_d(const BYTE* p, DWORD off) { return *(const DWORD*)(p + off); }

/**
 *  블록 읽기
 *
 *  입력   : vol (const EXT_VOLUME*) - ext 볼륨
 *           block (QWORD) - 볼륨 안의 블록 번호
 *           count (DWORD) - 블록 수
 *  출력   : buf (void*) - 읽은 데이터
 *  반환   : BOOL - 성공하면 TRUE. 볼륨 밖이면 FALSE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → EXT_ReadFileAt() → ext_read_data() → ext_read_blocks()
 *           또는 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetFileVersionInfoSizeA() → ver_load() → VFS_ReadFileAt() → EXT_ReadFileAt() → ext_read_data() → ext_read_blocks()
 *  호출하는 곳 : ext_meta_block(), ext_read_data()
 *  호출하는 함수 : BlockDev_Read()
 */
static BOOL ext_read_blocks(const EXT_VOLUME* vol, QWORD block, DWORD count, void* buf)
{
    if (count == 0 || block == 0 || block >= vol->blocksCount || count > vol->blocksCount - block)
        return FALSE;
    DWORD secs = vol->blockSize / 512;
    return BlockDev_Read(vol->dev, vol->partStartLBA + block * secs, count * secs, buf);
}

/**
 *  관리용 블록(아이노드 표, 폴더, 트리) 읽기
 *
 *  기능   : 마지막 블록 하나를 기억해 둔다. 돌려준 내용은 다음에 부를 때까지만 쓸 수 있다
 *  입력   : vol (const EXT_VOLUME*) - ext 볼륨
 *           block (QWORD) - 볼륨 안의 블록 번호
 *  반환   : const BYTE* - 블록 내용, 실패하면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → EXT_ReadFileAt() → ext_read_data() → ext_map_extent() → ext_meta_block()
 *           또는 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetFileVersionInfoSizeA() → ver_load() → VFS_ReadFileAt() → EXT_ReadFileAt() → ext_read_data() → ext_map_extent() → ext_meta_block()
 *  호출하는 곳 : ext_raw_inode(), ext_map_extent(), ext_map_indirect()
 *  호출하는 함수 : ext_read_blocks()
 */
static const BYTE* ext_meta_block(const EXT_VOLUME* vol, QWORD block)
{
    QWORD lba = vol->partStartLBA + block * (vol->blockSize / 512);
    if (g_extBufDev == vol->dev && g_extBufLBA == lba) return g_extBuf;
    g_extBufDev = NULL;
    if (!ext_read_blocks(vol, block, 1, g_extBuf)) return NULL;
    g_extBufDev = vol->dev;
    g_extBufLBA = lba;
    return g_extBuf;
}

// =============================================================================
// Probe & Mount
// =============================================================================
/**
 *  ext 파티션인지 확인
 *
 *  입력   : dev (BLOCKDEV*) - 디스크
 *           partStartLBA (QWORD) - 파티션의 첫 섹터
 *  반환   : BOOL - 슈퍼블록의 표시(0xEF53)가 맞으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → EXT_Probe()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → EXT_Probe()
 *  호출하는 곳 : VFS_RescanAll()
 *  호출하는 함수 : AllocateMemory(), BlockDev_Read(), ext_w(), ext_d(), FreeMemory()
 */
BOOL EXT_Probe(BLOCKDEV* dev, QWORD partStartLBA)
{
    BYTE* sb = (BYTE*)AllocateMemory(1024);
    if (!sb) return FALSE;
    BOOL ok = BlockDev_Read(dev, partStartLBA + 2, 2, sb) && ext_w(sb, 56) == EXT_SUPER_MAGIC &&
              ext_d(sb, 24) <= 6 && ext_d(sb, 32) != 0 && ext_d(sb, 40) != 0;
    FreeMemory(sb);
    return ok;
}

/**
 *  ext 볼륨 열기
 *
 *  기능   : 슈퍼블록(파티션 시작에서 1024바이트)을 읽는다. 모르는 기능을 쓰는 볼륨은 열지 않는다
 *  입력   : dev (BLOCKDEV*) - 디스크
 *           partStartLBA (QWORD) - 파티션의 첫 섹터
 *           sectorCount (QWORD) - 파티션의 섹터 수
 *  출력   : vol (EXT_VOLUME*) - 볼륨
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → EXT_Mount()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → EXT_Mount()
 *  호출하는 곳 : VFS_RescanAll()
 *  호출하는 함수 : memset(), AllocateMemory(), BlockDev_Read(), FreeMemory(), ext_d(), ext_w(), sprintf(), DebugLog_Write()
 */
BOOL EXT_Mount(EXT_VOLUME* vol, BLOCKDEV* dev, QWORD partStartLBA, QWORD sectorCount)
{
    memset(vol, 0, sizeof(*vol));
    if (!g_extBuf) g_extBuf = (BYTE*)AllocateMemory(65536);
    g_extBufDev = NULL;
    BYTE* sb = (BYTE*)AllocateMemory(1024);
    if (!sb || !g_extBuf || !BlockDev_Read(dev, partStartLBA + 2, 2, sb))
    {
        if (sb) FreeMemory(sb);
        return FALSE;
    }

    DWORD compat = 0;
    vol->dev = dev;
    vol->partStartLBA = partStartLBA;
    // [비트] 블록 크기는 1024를 2의 몇 제곱 배로 하는지로 적혀 있다
    vol->blockSize = 1024U << ext_d(sb, 24);
    vol->blocksCount = ext_d(sb, 4);
    vol->freeBlocks = ext_d(sb, 12);
    vol->inodesCount = ext_d(sb, 0);
    vol->firstDataBlock = ext_d(sb, 20);
    vol->blocksPerGroup = ext_d(sb, 32);
    vol->inodesPerGroup = ext_d(sb, 40);
    vol->inodeSize = 128;
    vol->descSize = 32;
    if (ext_d(sb, 76) >= 1)     // revision with feature flags
    {
        compat = ext_d(sb, 92);
        vol->incompat = ext_d(sb, 96);
        vol->inodeSize = ext_w(sb, 88);
        vol->firstMetaBg = ext_d(sb, 260);
        // [비트] 64비트 블록 번호를 쓰는 볼륨이면 위쪽 32비트도 읽는다
        if (vol->incompat & EXT_INCOMPAT_64BIT)
        {
            vol->descSize = ext_w(sb, 254);
            // [비트] 위 32비트를 합친다
            vol->blocksCount |= (QWORD)ext_d(sb, 336) << 32;
            // [비트] 위 32비트를 합친다
            vol->freeBlocks |= (QWORD)ext_d(sb, 344) << 32;
        }
    }
    int i;
    for (i = 0; i < 16; i++) vol->label[i] = (char)sb[120 + i];
    vol->label[16] = '\0';

    DWORD roCompat = (ext_d(sb, 76) >= 1) ? ext_d(sb, 100) : 0;
    // [비트] 익스텐트, 64비트, flex_bg 같은 ext4 기능이 하나라도 있으면 ext4로 본다
    vol->version = ((vol->incompat & (EXT_INCOMPAT_EXTENTS | EXT_INCOMPAT_64BIT | 0x200)) || (roCompat & 0x478)) ? 4
                   // [비트] 저널이 있으면 ext3, 없으면 ext2
                   : (compat & EXT_COMPAT_JOURNAL) ? 3 : 2;
    // [비트] 이 비트가 켜져 있으면 Linux에서 정상적으로 빼지 않은 볼륨이다
    vol->needsRecovery = (vol->incompat & EXT_INCOMPAT_RECOVER) != 0;
    if (vol->label[0] == '\0') sprintf(vol->label, "ext%d", vol->version);
    FreeMemory(sb);

    BOOL ok = vol->inodeSize >= 128 && vol->inodeSize <= vol->blockSize && vol->descSize >= 32 &&
              vol->descSize <= vol->blockSize && vol->blocksPerGroup != 0 && vol->inodesPerGroup != 0 &&
              // [비트] 모르는 기능의 비트가 하나라도 있으면 열지 않는다
              (vol->incompat & ~EXT_INCOMPAT_SUPPORTED) == 0 &&
              vol->blocksCount * (vol->blockSize / 512) <= sectorCount;
    DebugLog_Write("EXT", "MOUNT lba=%lu ver=%d block=%u incompat=%x recover=%d label=%s ok=%d", partStartLBA,
                   vol->version, vol->blockSize, vol->incompat, vol->needsRecovery, vol->label, ok);
    return ok;
}

// =============================================================================
// Inodes and their blocks
// =============================================================================
// The inode as it is on the disk. Valid until the next ext_meta_block().
/**
 *  아이노드의 디스크 내용
 *
 *  기능   : 그룹 설명자에서 아이노드 표의 위치를 찾아 그 블록을 읽는다
 *  입력   : vol (const EXT_VOLUME*) - ext 볼륨
 *           number (DWORD) - 아이노드 번호
 *  반환   : const BYTE* - 아이노드의 시작, 실패하면 NULL. 다음 ext_meta_block()까지만 쓸 수 있다
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → EXT_ReadFileAt() → ext_walk_path() → ext_read_inode() → ext_raw_inode()
 *           또는 부트로더 → START → Main() → … → VFS_Stat() → EXT_Stat() → ext_walk_path() → ext_read_inode() → ext_raw_inode()
 *  호출하는 곳 : ext_read_inode(), ext_read_inline()
 *  호출하는 함수 : ext_meta_block(), ext_d()
 */
static const BYTE* ext_raw_inode(const EXT_VOLUME* vol, DWORD number)
{
    if (number == 0 || number > vol->inodesCount) return NULL;
    DWORD group = (number - 1) / vol->inodesPerGroup;
    DWORD index = (number - 1) % vol->inodesPerGroup;

    // Group descriptor: behind the superblock, or with META_BG in the first group of its meta group
    DWORD perBlock = vol->blockSize / vol->descSize;
    DWORD descBlock = group / perBlock;
    QWORD block = (QWORD)vol->firstDataBlock + 1 + descBlock;
    // [비트] META_BG 볼륨은 그룹 설명자가 앞에 모여 있지 않고 그룹마다 흩어져 있다
    if ((vol->incompat & EXT_INCOMPAT_META_BG) && descBlock >= vol->firstMetaBg)
    {
        DWORD first = descBlock * perBlock;
        block = (QWORD)first * vol->blocksPerGroup + vol->firstDataBlock;
        // The superblock copy in front of it exists in groups 0, 1 and powers of 3, 5, 7 (sparse_super)
        BOOL hasSuper = (first <= 1);
        DWORD base;
        for (base = 3; base <= 7 && !hasSuper; base += 2)
        {
            QWORD p = base;
            while (p < first) p *= base;
            if (p == first) hasSuper = TRUE;
        }
        if (hasSuper) block++;
    }
    const BYTE* p = ext_meta_block(vol, block);
    if (!p) return NULL;
    p += (group % perBlock) * vol->descSize;
    QWORD table = ext_d(p, 8);
    // [비트] 표 위치의 위 32비트
    if (vol->descSize >= 64) table |= (QWORD)ext_d(p, 40) << 32;

    QWORD off = (QWORD)index * vol->inodeSize;
    p = ext_meta_block(vol, table + off / vol->blockSize);
    return p ? p + off % vol->blockSize : NULL;
}

/**
 *  아이노드 읽기
 *
 *  입력   : vol (const EXT_VOLUME*) - ext 볼륨
 *           number (DWORD) - 아이노드 번호
 *  출력   : ino (EXT_INODE*) - 종류, 크기, 시각, 위치 정보
 *  반환   : BOOL - 쓰는 중인 아이노드면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → EXT_ReadFileAt() → ext_walk_path() → ext_read_inode()
 *           또는 부트로더 → START → Main() → … → VFS_GetFileSize() → VFS_Stat() → EXT_Stat() → ext_walk_path() → ext_read_inode()
 *  호출하는 곳 : ext_scan_dir(), ext_walk_path()
 *  호출하는 함수 : ext_raw_inode(), ext_w(), ext_d(), memcpy()
 */
static BOOL ext_read_inode(const EXT_VOLUME* vol, DWORD number, EXT_INODE* ino)
{
    const BYTE* p = ext_raw_inode(vol, number);
    if (!p) return FALSE;
    ino->number = number;
    ino->mode = ext_w(p, 0);
    ino->flags = ext_d(p, 32);
    ino->mtime = ext_d(p, 16);
    ino->size = ext_d(p, 4);
    // [비트] 심볼릭 링크가 아니면 크기의 위 32비트도 합친다
    if ((ino->mode & EXT_MODE_TYPE) != EXT_MODE_LINK) ino->size |= (QWORD)ext_d(p, 108) << 32;
    memcpy(ino->block, p + 40, 60);
    return ino->mode != 0;
}

/**
 *  익스텐트 트리에서 블록 위치 찾기 (ext4)
 *
 *  입력   : vol (const EXT_VOLUME*) - ext 볼륨
 *           ino (const EXT_INODE*) - 아이노드
 *           lblock (QWORD) - 파일 안의 블록 순번
 *  출력   : outBlock (QWORD*) - 볼륨 안의 블록 번호, 비어 있는 구간이면 0
 *           outCount (QWORD*) - 이어진 블록 수
 *  반환   : BOOL - 성공하면 TRUE, 트리가 깨졌으면 FALSE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → EXT_ReadFileAt() → ext_read_data() → ext_map_extent()
 *           또는 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetFileVersionInfoSizeA() → ver_load() → VFS_ReadFileAt() → EXT_ReadFileAt() → ext_read_data() → ext_map_extent()
 *  호출하는 곳 : ext_read_data()
 *  호출하는 함수 : memcpy(), ext_w(), ext_d(), ext_meta_block()
 */
static BOOL ext_map_extent(const EXT_VOLUME* vol, const EXT_INODE* ino, QWORD lblock, QWORD* outBlock, QWORD* outCount)
{
    BYTE root[60];
    memcpy(root, ino->block, 60);
    const BYTE* node = root;
    DWORD room = 60;
    // [비트] 이 노드가 맡은 부분의 끝. 처음에는 가장 큰 값(2^32)
    QWORD limit = 1ULL << 32;       // the first block behind the part of this node
    int level;
    *outBlock = 0;
    for (level = 0; level < 6; level++)
    {
        DWORD entries = ext_w(node, 2), depth = ext_w(node, 6), i;
        if (ext_w(node, 0) != 0xF30A || 12 + entries * 12 > room) return FALSE;
        const BYTE* hit = NULL;
        for (i = 0; i < entries; i++)
        {
            const BYTE* e = node + 12 + i * 12;
            if (ext_d(e, 0) > lblock) { limit = ext_d(e, 0); break; }
            hit = e;
        }
        if (!hit)
        {
            *outCount = limit - lblock;     // a hole in front of the first extent
            return TRUE;
        }
        if (depth == 0)
        {
            DWORD start = ext_d(hit, 0), len = ext_w(hit, 4);
            BOOL unwritten = len > 32768;   // reserved, but never written: zeros
            if (unwritten) len -= 32768;
            if (lblock >= (QWORD)start + len)
            {
                *outCount = limit - lblock; // a hole behind the extent
                return TRUE;
            }
            if (!unwritten)
                // [비트] 위 16비트와 아래 32비트를 합쳐 48비트 블록 번호를 만든다
                *outBlock = (((QWORD)ext_w(hit, 6) << 32) | ext_d(hit, 8)) + (lblock - start);
            *outCount = (QWORD)start + len - lblock;
            return TRUE;
        }
        // [비트] 아래 노드의 블록 번호도 48비트다
        node = ext_meta_block(vol, ((QWORD)ext_w(hit, 8) << 32) | ext_d(hit, 4));
        if (!node || ext_w(node, 6) != depth - 1) return FALSE;
        room = vol->blockSize;
    }
    return FALSE;
}

/**
 *  블록 번호 표에서 위치 찾기 (ext2/3)
 *
 *  기능   : 앞의 12개는 바로 적혀 있고, 그 뒤는 번호가 적힌 블록을 1~3단계 거친다
 *  입력   : vol (const EXT_VOLUME*) - ext 볼륨
 *           ino (const EXT_INODE*) - 아이노드
 *           lblock (QWORD) - 파일 안의 블록 순번
 *  출력   : outBlock (QWORD*) - 볼륨 안의 블록 번호, 비어 있는 구간이면 0
 *           outCount (QWORD*) - 이어진 블록 수
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → EXT_ReadFileAt() → ext_read_data() → ext_map_indirect()
 *           또는 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetFileVersionInfoSizeA() → ver_load() → VFS_ReadFileAt() → EXT_ReadFileAt() → ext_read_data() → ext_map_indirect()
 *  호출하는 곳 : ext_read_data()
 *  호출하는 함수 : ext_d(), ext_meta_block()
 */
static BOOL ext_map_indirect(const EXT_VOLUME* vol, const EXT_INODE* ino, QWORD lblock, QWORD* outBlock, QWORD* outCount)
{
    const QWORD per = vol->blockSize / 4;
    *outCount = 1;
    *outBlock = 0;
    if (lblock < 12)
    {
        *outBlock = ext_d(ino->block, (DWORD)lblock * 4);
        while (lblock + *outCount < 12 && *outBlock &&
               ext_d(ino->block, (DWORD)(lblock + *outCount) * 4) == *outBlock + *outCount) (*outCount)++;
        return TRUE;
    }
    lblock -= 12;
    int level;
    QWORD span = per;               // blocks below the current level
    for (level = 0; level < 3; level++, span *= per)
    {
        if (lblock < span) break;
        lblock -= span;
    }
    if (level == 3) return FALSE;
    QWORD block = ext_d(ino->block, (12 + level) * 4);
    for (;;)
    {
        if (block == 0)
        {
            *outCount = span - lblock % span;
            return TRUE;
        }
        const BYTE* p = ext_meta_block(vol, block);
        if (!p) return FALSE;
        span /= per;
        DWORD i = (DWORD)(lblock / span);
        lblock %= span;
        block = ext_d(p, i * 4);
        if (span == 1)
        {
            *outBlock = block;
            while (block && i + *outCount < per && ext_d(p, (DWORD)(i + *outCount) * 4) == block + *outCount) (*outCount)++;
            return TRUE;
        }
    }
}

/**
 *  아이노드 안에 들어 있는 작은 파일 읽기
 *
 *  기능   : 앞 60바이트는 블록 번호 자리에, 나머지는 확장 속성 "system.data"에 있다
 *  입력   : vol (const EXT_VOLUME*) - ext 볼륨
 *           ino (const EXT_INODE*) - 아이노드
 *           offset (QWORD) - 파일 안의 시작 위치
 *           len (QWORD) - 바이트 수
 *  출력   : out (BYTE*) - 읽은 데이터
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → EXT_ReadFileAt() → ext_read_data() → ext_read_inline()
 *           또는 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetFileVersionInfoSizeA() → ver_load() → VFS_ReadFileAt() → EXT_ReadFileAt() → ext_read_data() → ext_read_inline()
 *  호출하는 곳 : ext_read_data()
 *  호출하는 함수 : memcpy(), ext_raw_inode(), ext_w(), ext_d(), memcmp()
 */
static BOOL ext_read_inline(const EXT_VOLUME* vol, const EXT_INODE* ino, QWORD offset, QWORD len, BYTE* out)
{
    if (offset < 60)
    {
        QWORD n = (len < 60 - offset) ? len : 60 - offset;
        memcpy(out, ino->block + offset, (int)n);
        out += n;
        offset += n;
        len -= n;
    }
    if (len == 0) return TRUE;
    const BYTE* p = ext_raw_inode(vol, ino->number);
    if (!p || vol->inodeSize <= 128) return FALSE;
    DWORD first = 128 + ext_w(p, 128) + 4, e = first;
    if (first + 16 > vol->inodeSize || ext_d(p, first - 4) != 0xEA020000U) return FALSE;
    while (e + 16 <= vol->inodeSize && ext_d(p, e) != 0)
    {
        DWORD nameLen = p[e], value = first + ext_w(p, e + 2), size = ext_d(p, e + 8);
        if (p[e + 1] == 7 && nameLen == 4 && e + 20 <= vol->inodeSize && memcmp(p + e + 16, "data", 4) == 0)
        {
            if (offset - 60 + len > size || size > vol->inodeSize || value + size > vol->inodeSize) return FALSE;
            memcpy(out, p + value + (offset - 60), (int)len);
            return TRUE;
        }
        // [비트] 확장 속성 항목의 크기를 4의 배수로 올린다
        e += (16 + nameLen + 3) & ~3U;
    }
    return FALSE;
}

/**
 *  파일이나 폴더의 내용 읽기
 *
 *  입력   : vol (const EXT_VOLUME*) - ext 볼륨
 *           ino (const EXT_INODE*) - 아이노드
 *           offset (QWORD) - 파일 안의 시작 위치
 *           len (QWORD) - 바이트 수
 *  출력   : out (BYTE*) - 읽은 데이터. 비어 있는 구간은 0
 *  반환   : BOOL - 성공하면 TRUE. 압축, 암호화된 파일은 FALSE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → EXT_ReadFileAt() → ext_read_data()
 *           또는 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetFileVersionInfoSizeA() → ver_load() → VFS_ReadFileAt() → EXT_ReadFileAt() → ext_read_data()
 *  호출하는 곳 : ext_scan_dir(), ext_follow_link(), EXT_ReadFileAt()
 *  호출하는 함수 : ext_read_inline(), ext_map_extent(), ext_map_indirect(), memset(), AllocateMemory(), ext_read_blocks(), memcpy(), FreeMemory()
 */
static BOOL ext_read_data(const EXT_VOLUME* vol, const EXT_INODE* ino, QWORD offset, QWORD len, BYTE* out)
{
    // [비트] 압축되었거나 암호화된 파일은 읽을 수 없다
    if (ino->flags & (EXT_FLAG_COMPRESSED | EXT_FLAG_ENCRYPTED)) return FALSE;
    if (offset + len > ino->size) return FALSE;
    // [비트] 내용이 아이노드 안에 있는 파일
    if (ino->flags & EXT_FLAG_INLINE)
        return ext_read_inline(vol, ino, offset, len, out);
    BYTE* bounce = NULL;
    BOOL ok = TRUE;
    while (len > 0 && ok)
    {
        QWORD block, count;
        QWORD lblock = offset / vol->blockSize;
        DWORD in = (DWORD)(offset % vol->blockSize);
        // [비트] 이 비트에 따라 익스텐트 트리나 블록 번호 표를 쓴다
        ok = (ino->flags & EXT_FLAG_EXTENTS) ? ext_map_extent(vol, ino, lblock, &block, &count)
                                             : ext_map_indirect(vol, ino, lblock, &block, &count);
        if (!ok) break;
        if (count > 65536 / vol->blockSize) count = 65536 / vol->blockSize;
        QWORD chunk = count * vol->blockSize - in;
        if (chunk > len) chunk = len;
        if (block == 0)
            memset(out, 0, (int)chunk);
        else
        {
            DWORD blocks = (DWORD)((in + chunk + vol->blockSize - 1) / vol->blockSize);
            if (!bounce) bounce = (BYTE*)AllocateMemory(65536);
            ok = bounce && ext_read_blocks(vol, block, blocks, bounce);
            if (ok) memcpy(out, bounce + in, (int)chunk);
        }
        out += chunk;
        offset += chunk;
        len -= chunk;
    }
    if (bounce) FreeMemory(bounce);
    return ok;
}

// =============================================================================
// Directories and paths
// =============================================================================
/**
 *  이름 비교
 *
 *  입력   : a (const char*) - 첫 번째 이름
 *           b (const char*) - 두 번째 이름
 *           ignoreCase (BOOL) - TRUE면 대소문자를 구분하지 않는다
 *  반환   : int - 같으면 0, 다르면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_ListDir() → VFS_ListDir() → EXT_ListDir() → ext_scan_dir() → ext_name_cmp()
 *           또는 부트로더 → START → Main() → … → VFS_Stat() → EXT_Stat() → ext_walk_path() → ext_scan_dir() → ext_name_cmp()
 *  호출하는 곳 : ext_scan_dir()
 */
static int ext_name_cmp(const char* a, const char* b, BOOL ignoreCase)
{
    for (;; a++, b++)
    {
        char ca = *a, cb = *b;
        if (ignoreCase && ca >= 'a' && ca <= 'z') ca -= 32;
        if (ignoreCase && cb >= 'a' && cb <= 'z') cb -= 32;
        if (ca != cb) return 1;
        if (!ca) return 0;
    }
}

static BOOL ext_follow_link(EXT_VOLUME* vol, DWORD dir, EXT_INODE* ino, int depth);

/**
 *  폴더에서 이름 찾기 또는 목록 만들기
 *
 *  기능   : Linux는 대소문자를 구분하므로 똑같은 이름을 먼저 찾고, 없으면 대소문자만 다른 것을 쓴다
 *  입력   : vol (EXT_VOLUME*) - ext 볼륨
 *           dir (const EXT_INODE*) - 폴더의 아이노드
 *           findName (const char*) - 찾을 이름. NULL이면 목록을 만든다
 *           maxEntries (int) - entries의 칸 수
 *  출력   : outInode (DWORD*) - 찾은 아이노드 번호
 *           entries (VFS_DIRENTRY*) - 파일 목록
 *  반환   : int - 찾기: 있으면 1, 없으면 0. 목록: 파일 수. 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_ListDir() → VFS_ListDir() → EXT_ListDir() → ext_scan_dir()
 *           또는 부트로더 → START → Main() → … → VFS_GetFileSize() → VFS_Stat() → EXT_Stat() → ext_walk_path() → ext_scan_dir()
 *  호출하는 곳 : ext_walk_path(), EXT_ListDir()
 *  호출하는 함수 : ext_name_cmp(), ext_d(), AllocateMemory(), ext_read_data(), ext_w(), memcpy(), FreeMemory(), memset(), ext_read_inode(), ext_follow_link()
 */
static int ext_scan_dir(EXT_VOLUME* vol, const EXT_INODE* dir, const char* findName, DWORD* outInode,
                        VFS_DIRENTRY* entries, int maxEntries)
{
    // Inline directories have two parts. The first one starts with the number of the parent directory.
    // [비트] 폴더 내용이 아이노드 안에 있는가
    BOOL isInline = (dir->flags & EXT_FLAG_INLINE) != 0;
    QWORD pos;
    DWORD step = isInline ? 60 : vol->blockSize;
    if (isInline && findName && ext_name_cmp(findName, "..", FALSE) == 0)
    {
        *outInode = ext_d(dir->block, 0);
        return 1;
    }
    int count = 0;
    DWORD sloppy = 0;       // same name in other letter case
    BYTE* blk = (BYTE*)AllocateMemory(vol->blockSize);
    if (!blk) return -1;
    for (pos = 0; pos < dir->size; pos += step)
    {
        if (isInline && pos > 0) step = vol->blockSize;
        DWORD len = (dir->size - pos < step) ? (DWORD)(dir->size - pos) : step;
        if (!ext_read_data(vol, dir, pos, len, blk))
        {
            vol->scanError = TRUE;
            if (pos == 0 && !findName) count = -1;
            break;
        }
        DWORD off = (isInline && pos == 0) ? 4 : 0;
        while (off + 8 <= len)
        {
            DWORD ino = ext_d(blk, off);
            DWORD recLen = ext_w(blk, off + 4);
            DWORD nameLen = blk[off + 6];
            if (recLen == 0xFFFF || (recLen == 0 && vol->blockSize == 65536)) recLen = 65536;
            // [비트] 항목의 길이는 4의 배수여야 한다
            if (recLen < 8 || (recLen & 3) || off + recLen > len || 8 + nameLen > recLen)
            {
                vol->scanError = TRUE;
                break;
            }
            if (ino != 0 && nameLen != 0)
            {
                char name[VFS_MAX_NAME];
                DWORD n = (nameLen < VFS_MAX_NAME) ? nameLen : VFS_MAX_NAME - 1;
                if (n < nameLen)    // do not cut a UTF-8 character
                    // [비트] 이름을 자를 때 UTF-8 글자 중간(10xxxxxx)이면 글자의 처음까지 물러난다
                    while (n > 0 && (blk[off + 8 + n] & 0xC0) == 0x80) n--;
                memcpy(name, blk + off + 8, (int)n);
                name[n] = '\0';
                BOOL dots = name[0] == '.' && (name[1] == '\0' || (name[1] == '.' && name[2] == '\0'));
                if (findName)
                {
                    if (ext_name_cmp(name, findName, FALSE) == 0)
                    {
                        *outInode = ino;
                        FreeMemory(blk);
                        return 1;
                    }
                    if (!sloppy && ext_name_cmp(name, findName, TRUE) == 0) sloppy = ino;
                }
                else if (!dots)
                {
                    EXT_INODE item;
                    VFS_DIRENTRY* out = &entries[count];
                    memset(out, 0, sizeof(*out));
                    memcpy(out->name, name, (int)n + 1);
                    // Links to nowhere, devices and sockets are left out: there is nothing to read,
                    // and copying the directory would fail because of them
                    WORD type = 0;
                    if (!ext_read_inode(vol, ino, &item)) vol->scanError = TRUE;
                    else
                    {
                        // [비트] 파일 종류는 모드의 위 4비트다
                        out->isLink = (item.mode & EXT_MODE_TYPE) == EXT_MODE_LINK;
                        // [비트] 링크면 가리키는 곳의 종류를 본다
                        if (ext_follow_link(vol, dir->number, &item, 0)) type = item.mode & EXT_MODE_TYPE;
                    }
                    out->isDir = (type == EXT_MODE_DIR);
                    if (type == EXT_MODE_FILE) out->size = item.size;
                    out->mtime = item.mtime ? (QWORD)item.mtime + VFS_UTC_OFFSET : 0;
                    if ((type == EXT_MODE_DIR || type == EXT_MODE_FILE) && ++count >= maxEntries)
                    {
                        FreeMemory(blk);
                        return count;
                    }
                }
            }
            off += recLen;
        }
    }
    FreeMemory(blk);
    if (findName && sloppy)
    {
        *outInode = sloppy;
        return 1;
    }
    return count;
}

/**
 *  폴더에서 시작해 경로 따라가기
 *
 *  입력   : vol (EXT_VOLUME*) - ext 볼륨
 *           start (DWORD) - 시작 폴더의 아이노드 번호 ("/"로 시작하는 경로면 뿌리부터)
 *           path (const char*) - 경로
 *           depth (int) - 따라온 심볼릭 링크의 수 (5까지)
 *  출력   : out (EXT_INODE*) - 찾은 아이노드
 *  반환   : BOOL - 있으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → EXT_ReadFileAt() → ext_walk_path()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_GetFileSize() → VFS_Stat() → EXT_Stat() → ext_walk_path()
 *  호출하는 곳 : ext_follow_link(), EXT_ListDir(), EXT_Stat(), EXT_ReadFileAt()
 *  호출하는 함수 : ext_read_inode(), ext_scan_dir(), ext_follow_link()
 */
static BOOL ext_walk_path(EXT_VOLUME* vol, DWORD start, const char* path, EXT_INODE* out, int depth)
{
    DWORD dir = (*path == '/' || *path == '\\') ? EXT_ROOT_INODE : start;
    if (!ext_read_inode(vol, dir, out)) return FALSE;
    while (*path)
    {
        char comp[VFS_MAX_NAME];
        int n = 0;
        while (*path == '/' || *path == '\\') path++;
        while (*path && *path != '/' && *path != '\\')
        {
            if (n >= VFS_MAX_NAME - 1) return FALSE;
            comp[n++] = *path++;
        }
        comp[n] = '\0';
        if (n == 0 || (n == 1 && comp[0] == '.')) continue;
        // [비트] 중간에 있는 것은 모두 폴더여야 한다
        if ((out->mode & EXT_MODE_TYPE) != EXT_MODE_DIR) return FALSE;
        DWORD parent = out->number, next = 0;
        if (ext_scan_dir(vol, out, comp, &next, NULL, 0) != 1) return FALSE;
        if (!ext_read_inode(vol, next, out) || !ext_follow_link(vol, parent, out, depth)) return FALSE;
    }
    return TRUE;
}

/**
 *  심볼릭 링크를 가리키는 곳으로 바꾸기
 *
 *  기능   : "/"로 시작하는 링크는 이 볼륨의 뿌리에서 시작한다
 *  입력   : vol (EXT_VOLUME*) - ext 볼륨
 *           dir (DWORD) - 링크가 있는 폴더의 아이노드 번호
 *           ino (EXT_INODE*) - 링크. 가리키는 파일의 아이노드로 바뀐다
 *           depth (int) - 따라온 심볼릭 링크의 수 (5까지)
 *  출력   : ino (EXT_INODE*) - 링크. 가리키는 파일의 아이노드로 바뀐다
 *  반환   : BOOL - 성공하면 TRUE (링크가 아니면 그대로 TRUE)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → EXT_ReadFileAt() → ext_walk_path() → ext_follow_link()
 *           또는 부트로더 → START → Main() → … → VFS_GetFileSize() → VFS_Stat() → EXT_Stat() → ext_walk_path() → ext_follow_link()
 *  호출하는 곳 : ext_scan_dir(), ext_walk_path()
 *  호출하는 함수 : AllocateMemory(), memcpy(), ext_read_data(), ext_walk_path(), FreeMemory()
 */
static BOOL ext_follow_link(EXT_VOLUME* vol, DWORD dir, EXT_INODE* ino, int depth)
{
    // [비트] 링크가 아니면 그대로 둔다
    if ((ino->mode & EXT_MODE_TYPE) != EXT_MODE_LINK) return TRUE;
    if (depth >= 5 || ino->size == 0 || ino->size >= VFS_MAX_PATH) return FALSE;
    char* target = (char*)AllocateMemory(VFS_MAX_PATH);
    if (!target) return FALSE;
    BOOL ok;
    // Short targets are stored in the inode itself
    // [비트] 60바이트보다 짧은 링크는 아이노드 안에 바로 적혀 있다
    if (ino->size < 60 && !(ino->flags & EXT_FLAG_ENCRYPTED))
    {
        memcpy(target, ino->block, (int)ino->size);
        ok = TRUE;
    }
    else
        ok = ext_read_data(vol, ino, 0, ino->size, (BYTE*)target);
    target[ino->size] = '\0';
    if (ok) ok = ext_walk_path(vol, dir, target, ino, depth + 1);
    FreeMemory(target);
    return ok;
}

/**
 *  폴더 안의 파일 목록 읽기
 *
 *  입력   : vol (EXT_VOLUME*) - ext 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *           maxEntries (int) - entries의 칸 수
 *  출력   : entries (VFS_DIRENTRY*) - 파일 목록
 *  반환   : int - 파일 수, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_ListDir() → VFS_ListDir() → EXT_ListDir()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] VfsListDirCmd() → VFS_ListDirAll() → VFS_ListDir() → EXT_ListDir()
 *  호출하는 곳 : VFS_ListDir()
 *  호출하는 함수 : ext_walk_path(), ext_scan_dir()
 */
int EXT_ListDir(EXT_VOLUME* vol, const char* relPath, VFS_DIRENTRY* entries, int maxEntries)
{
    EXT_INODE dir;
    if (maxEntries <= 0 || !ext_walk_path(vol, EXT_ROOT_INODE, relPath, &dir, 0) ||
        // [비트] 폴더인지 확인한다
        (dir.mode & EXT_MODE_TYPE) != EXT_MODE_DIR)
        return -1;
    vol->scanError = FALSE;
    return ext_scan_dir(vol, &dir, NULL, NULL, entries, maxEntries);
}

/**
 *  파일이나 폴더 하나의 정보 얻기
 *
 *  입력   : vol (EXT_VOLUME*) - ext 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *  출력   : out (VFS_DIRENTRY*) - 종류, 크기, 바뀐 시각
 *  반환   : BOOL - 파일이나 폴더면 TRUE (장치 파일 등은 FALSE)
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_GetFileSize() → VFS_Stat() → EXT_Stat()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_GetFileSize() → VFS_Stat() → EXT_Stat()
 *  호출하는 곳 : VFS_Stat()
 *  호출하는 함수 : ext_walk_path(), memset()
 */
BOOL EXT_Stat(EXT_VOLUME* vol, const char* relPath, VFS_DIRENTRY* out)
{
    EXT_INODE ino;
    if (!ext_walk_path(vol, EXT_ROOT_INODE, relPath, &ino, 0)) return FALSE;
    // [비트] 파일 종류는 모드의 위 4비트다
    WORD type = ino.mode & EXT_MODE_TYPE;
    if (type != EXT_MODE_DIR && type != EXT_MODE_FILE) return FALSE;
    memset(out, 0, sizeof(*out));
    out->isDir = (type == EXT_MODE_DIR);
    if (type == EXT_MODE_FILE) out->size = ino.size;
    out->mtime = ino.mtime ? (QWORD)ino.mtime + VFS_UTC_OFFSET : 0;
    return TRUE;
}

/**
 *  파일의 중간부터 읽기
 *
 *  입력   : vol (EXT_VOLUME*) - ext 볼륨
 *           relPath (const char*) - 드라이브 글자를 뺀 경로
 *           offset (QWORD) - 파일 안의 시작 위치
 *           maxLen (QWORD) - 읽을 바이트 수
 *  출력   : buf (void*) - 읽은 데이터
 *           outRead (QWORD*) - 실제로 읽은 바이트 수
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → EXT_ReadFileAt()
 *           또는 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetFileVersionInfoSizeA() → ver_load() → VFS_ReadFileAt() → EXT_ReadFileAt()
 *  호출하는 곳 : VFS_ReadFileAt()
 *  호출하는 함수 : ext_walk_path(), ext_read_data()
 */
BOOL EXT_ReadFileAt(EXT_VOLUME* vol, const char* relPath, QWORD offset, void* buf, QWORD maxLen, QWORD* outRead)
{
    if (outRead) *outRead = 0;
    EXT_INODE ino;
    // [비트] 보통 파일인지 확인한다
    if (!ext_walk_path(vol, EXT_ROOT_INODE, relPath, &ino, 0) || (ino.mode & EXT_MODE_TYPE) != EXT_MODE_FILE)
        return FALSE;
    if (offset >= ino.size) return TRUE;
    QWORD len = ino.size - offset;
    if (len > maxLen) len = maxLen;
    if (len && !ext_read_data(vol, &ino, offset, len, (BYTE*)buf)) return FALSE;
    if (outRead) *outRead = len;
    return TRUE;
}
