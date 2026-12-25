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

static WORD  ext_w(const BYTE* p, DWORD off) { return *(const WORD*)(p + off); }
static DWORD ext_d(const BYTE* p, DWORD off) { return *(const DWORD*)(p + off); }

static BOOL ext_read_blocks(const EXT_VOLUME* vol, QWORD block, DWORD count, void* buf)
{
    if (count == 0 || block == 0 || block >= vol->blocksCount || count > vol->blocksCount - block)
        return FALSE;
    DWORD secs = vol->blockSize / 512;
    return BlockDev_Read(vol->dev, vol->partStartLBA + block * secs, count * secs, buf);
}

// A metadata block. Valid until the next call.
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
BOOL EXT_Probe(BLOCKDEV* dev, QWORD partStartLBA)
{
    BYTE* sb = (BYTE*)AllocateMemory(1024);
    if (!sb) return FALSE;
    BOOL ok = BlockDev_Read(dev, partStartLBA + 2, 2, sb) && ext_w(sb, 56) == EXT_SUPER_MAGIC &&
              ext_d(sb, 24) <= 6 && ext_d(sb, 32) != 0 && ext_d(sb, 40) != 0;
    FreeMemory(sb);
    return ok;
}

BOOL EXT_Mount(EXT_VOLUME* vol, BLOCKDEV* dev, QWORD partStartLBA, QWORD sectorCount)
{
    MemSet(vol, 0, sizeof(*vol));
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
        if (vol->incompat & EXT_INCOMPAT_64BIT)
        {
            vol->descSize = ext_w(sb, 254);
            vol->blocksCount |= (QWORD)ext_d(sb, 336) << 32;
            vol->freeBlocks |= (QWORD)ext_d(sb, 344) << 32;
        }
    }
    int i;
    for (i = 0; i < 16; i++) vol->label[i] = (char)sb[120 + i];
    vol->label[16] = '\0';

    DWORD roCompat = (ext_d(sb, 76) >= 1) ? ext_d(sb, 100) : 0;
    vol->version = ((vol->incompat & (EXT_INCOMPAT_EXTENTS | EXT_INCOMPAT_64BIT | 0x200)) || (roCompat & 0x478)) ? 4
                   : (compat & EXT_COMPAT_JOURNAL) ? 3 : 2;
    vol->needsRecovery = (vol->incompat & EXT_INCOMPAT_RECOVER) != 0;
    if (vol->label[0] == '\0') SPrintf(vol->label, "ext%d", vol->version);
    FreeMemory(sb);

    BOOL ok = vol->inodeSize >= 128 && vol->inodeSize <= vol->blockSize && vol->descSize >= 32 &&
              vol->descSize <= vol->blockSize && vol->blocksPerGroup != 0 && vol->inodesPerGroup != 0 &&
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
static const BYTE* ext_raw_inode(const EXT_VOLUME* vol, DWORD number)
{
    if (number == 0 || number > vol->inodesCount) return NULL;
    DWORD group = (number - 1) / vol->inodesPerGroup;
    DWORD index = (number - 1) % vol->inodesPerGroup;

    // Group descriptor: behind the superblock, or with META_BG in the first group of its meta group
    DWORD perBlock = vol->blockSize / vol->descSize;
    DWORD descBlock = group / perBlock;
    QWORD block = (QWORD)vol->firstDataBlock + 1 + descBlock;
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
    if (vol->descSize >= 64) table |= (QWORD)ext_d(p, 40) << 32;

    QWORD off = (QWORD)index * vol->inodeSize;
    p = ext_meta_block(vol, table + off / vol->blockSize);
    return p ? p + off % vol->blockSize : NULL;
}

static BOOL ext_read_inode(const EXT_VOLUME* vol, DWORD number, EXT_INODE* ino)
{
    const BYTE* p = ext_raw_inode(vol, number);
    if (!p) return FALSE;
    ino->number = number;
    ino->mode = ext_w(p, 0);
    ino->flags = ext_d(p, 32);
    ino->mtime = ext_d(p, 16);
    ino->size = ext_d(p, 4);
    if ((ino->mode & EXT_MODE_TYPE) != EXT_MODE_LINK) ino->size |= (QWORD)ext_d(p, 108) << 32;
    MemCpy(ino->block, p + 40, 60);
    return ino->mode != 0;
}

// Where is logical block `lblock`? *outBlock = 0 for a hole. *outCount: blocks that follow in one piece.
static BOOL ext_map_extent(const EXT_VOLUME* vol, const EXT_INODE* ino, QWORD lblock, QWORD* outBlock, QWORD* outCount)
{
    BYTE root[60];
    MemCpy(root, ino->block, 60);
    const BYTE* node = root;
    DWORD room = 60;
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
                *outBlock = (((QWORD)ext_w(hit, 6) << 32) | ext_d(hit, 8)) + (lblock - start);
            *outCount = (QWORD)start + len - lblock;
            return TRUE;
        }
        node = ext_meta_block(vol, ((QWORD)ext_w(hit, 8) << 32) | ext_d(hit, 4));
        if (!node || ext_w(node, 6) != depth - 1) return FALSE;
        room = vol->blockSize;
    }
    return FALSE;
}

// ext2 / ext3: 12 direct blocks, then blocks of block numbers (up to three levels)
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

// Very small files live in the inode: 60 bytes in place of the block numbers, the rest in the
// extended attribute "system.data" behind the inode fields.
static BOOL ext_read_inline(const EXT_VOLUME* vol, const EXT_INODE* ino, QWORD offset, QWORD len, BYTE* out)
{
    if (offset < 60)
    {
        QWORD n = (len < 60 - offset) ? len : 60 - offset;
        MemCpy(out, ino->block + offset, (int)n);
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
        if (p[e + 1] == 7 && nameLen == 4 && e + 20 <= vol->inodeSize && MemCmp(p + e + 16, "data", 4) == 0)
        {
            if (offset - 60 + len > size || size > vol->inodeSize || value + size > vol->inodeSize) return FALSE;
            MemCpy(out, p + value + (offset - 60), (int)len);
            return TRUE;
        }
        e += (16 + nameLen + 3) & ~3U;
    }
    return FALSE;
}

static BOOL ext_read_data(const EXT_VOLUME* vol, const EXT_INODE* ino, QWORD offset, QWORD len, BYTE* out)
{
    if (ino->flags & (EXT_FLAG_COMPRESSED | EXT_FLAG_ENCRYPTED)) return FALSE;
    if (offset + len > ino->size) return FALSE;
    if (ino->flags & EXT_FLAG_INLINE)
        return ext_read_inline(vol, ino, offset, len, out);
    BYTE* bounce = NULL;
    BOOL ok = TRUE;
    while (len > 0 && ok)
    {
        QWORD block, count;
        QWORD lblock = offset / vol->blockSize;
        DWORD in = (DWORD)(offset % vol->blockSize);
        ok = (ino->flags & EXT_FLAG_EXTENTS) ? ext_map_extent(vol, ino, lblock, &block, &count)
                                             : ext_map_indirect(vol, ino, lblock, &block, &count);
        if (!ok) break;
        if (count > 65536 / vol->blockSize) count = 65536 / vol->blockSize;
        QWORD chunk = count * vol->blockSize - in;
        if (chunk > len) chunk = len;
        if (block == 0)
            MemSet(out, 0, (int)chunk);
        else
        {
            DWORD blocks = (DWORD)((in + chunk + vol->blockSize - 1) / vol->blockSize);
            if (!bounce) bounce = (BYTE*)AllocateMemory(65536);
            ok = bounce && ext_read_blocks(vol, block, blocks, bounce);
            if (ok) MemCpy(out, bounce + in, (int)chunk);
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

// Find a name (*outInode), or list the directory. Returns the number of entries, -1 on error.
static int ext_scan_dir(EXT_VOLUME* vol, const EXT_INODE* dir, const char* findName, DWORD* outInode,
                        VFS_DIRENTRY* entries, int maxEntries)
{
    // Inline directories have two parts. The first one starts with the number of the parent directory.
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
                    while (n > 0 && (blk[off + 8 + n] & 0xC0) == 0x80) n--;
                MemCpy(name, blk + off + 8, (int)n);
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
                    MemSet(out, 0, sizeof(*out));
                    MemCpy(out->name, name, (int)n + 1);
                    // Links to nowhere, devices and sockets are left out: there is nothing to read,
                    // and copying the directory would fail because of them
                    WORD type = 0;
                    if (!ext_read_inode(vol, ino, &item)) vol->scanError = TRUE;
                    else
                    {
                        out->isLink = (item.mode & EXT_MODE_TYPE) == EXT_MODE_LINK;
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

// Follow a path, starting in directory `start`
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
        if ((out->mode & EXT_MODE_TYPE) != EXT_MODE_DIR) return FALSE;
        DWORD parent = out->number, next = 0;
        if (ext_scan_dir(vol, out, comp, &next, NULL, 0) != 1) return FALSE;
        if (!ext_read_inode(vol, next, out) || !ext_follow_link(vol, parent, out, depth)) return FALSE;
    }
    return TRUE;
}

// Replace a symbolic link by what it points to. Absolute links start at the root of this volume.
static BOOL ext_follow_link(EXT_VOLUME* vol, DWORD dir, EXT_INODE* ino, int depth)
{
    if ((ino->mode & EXT_MODE_TYPE) != EXT_MODE_LINK) return TRUE;
    if (depth >= 5 || ino->size == 0 || ino->size >= VFS_MAX_PATH) return FALSE;
    char* target = (char*)AllocateMemory(VFS_MAX_PATH);
    if (!target) return FALSE;
    BOOL ok;
    // Short targets are stored in the inode itself
    if (ino->size < 60 && !(ino->flags & EXT_FLAG_ENCRYPTED))
    {
        MemCpy(target, ino->block, (int)ino->size);
        ok = TRUE;
    }
    else
        ok = ext_read_data(vol, ino, 0, ino->size, (BYTE*)target);
    target[ino->size] = '\0';
    if (ok) ok = ext_walk_path(vol, dir, target, ino, depth + 1);
    FreeMemory(target);
    return ok;
}

int EXT_ListDir(EXT_VOLUME* vol, const char* relPath, VFS_DIRENTRY* entries, int maxEntries)
{
    EXT_INODE dir;
    if (maxEntries <= 0 || !ext_walk_path(vol, EXT_ROOT_INODE, relPath, &dir, 0) ||
        (dir.mode & EXT_MODE_TYPE) != EXT_MODE_DIR)
        return -1;
    vol->scanError = FALSE;
    return ext_scan_dir(vol, &dir, NULL, NULL, entries, maxEntries);
}

BOOL EXT_Stat(EXT_VOLUME* vol, const char* relPath, VFS_DIRENTRY* out)
{
    EXT_INODE ino;
    if (!ext_walk_path(vol, EXT_ROOT_INODE, relPath, &ino, 0)) return FALSE;
    WORD type = ino.mode & EXT_MODE_TYPE;
    if (type != EXT_MODE_DIR && type != EXT_MODE_FILE) return FALSE;
    MemSet(out, 0, sizeof(*out));
    out->isDir = (type == EXT_MODE_DIR);
    if (type == EXT_MODE_FILE) out->size = ino.size;
    out->mtime = ino.mtime ? (QWORD)ino.mtime + VFS_UTC_OFFSET : 0;
    return TRUE;
}

BOOL EXT_ReadFileAt(EXT_VOLUME* vol, const char* relPath, QWORD offset, void* buf, QWORD maxLen, QWORD* outRead)
{
    if (outRead) *outRead = 0;
    EXT_INODE ino;
    if (!ext_walk_path(vol, EXT_ROOT_INODE, relPath, &ino, 0) || (ino.mode & EXT_MODE_TYPE) != EXT_MODE_FILE)
        return FALSE;
    if (offset >= ino.size) return TRUE;
    QWORD len = ino.size - offset;
    if (len > maxLen) len = maxLen;
    if (len && !ext_read_data(vol, &ino, offset, len, (BYTE*)buf)) return FALSE;
    if (outRead) *outRead = len;
    return TRUE;
}
