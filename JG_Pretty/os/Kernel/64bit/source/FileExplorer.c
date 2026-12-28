/**
 *  파일 : FileExplorer.c
 *
 *  전체 기능 : 커널에 들어 있는 파일 탐색기 (WinApps의 explorer.exe가 없을 때 쓴다)
 *    왼쪽은 드라이브와 폴더 나무, 오른쪽은 파일 목록이다. 열기, 복사, 이동, 지우기, 새 폴더, 새 파일, USB 안전하게 빼기를 할 수 있다
 *    창 하나의 상태는 모두 FE_STATE에 들어 있다. 무엇이 바뀌면 상태를 고치고 fe_draw()로 전부 다시 그린다
 *
 *  이 파일을 쓰는 곳 : Panel.c
 */
#include "FileExplorer.h"
#include "FileViewer.h"
#include "Window.h"
#include "Font.h"
#include "Keyboard.h"
#include "Mouse.h"
#include "Task.h"
#include "Synchronization.h"
#include "DynamicMemory.h"
#include "Utility.h"
#include "FS/vfs.h"
#include "USB/xhci.h"
#include "WIN32/PELoader.h"
#include "WIN32/Win32API.h"
#include "DebugLog.h"

#define FE_WIN_WIDTH         780
#define FE_WIN_HEIGHT        520

#define FE_COLOR_BG          RGB( 245, 246, 248 )
#define FE_COLOR_WHITE       RGB( 255, 255, 255 )
#define FE_COLOR_BORDER      RGB( 160, 168, 180 )
#define FE_COLOR_HEADER_BG   RGB( 228, 234, 242 )
#define FE_COLOR_TOOLBAR_BG  RGB( 236, 240, 245 )
#define FE_COLOR_BTN_BG      RGB( 218, 226, 238 )
#define FE_COLOR_SELECT_BG   RGB( 0, 120, 215 )
#define FE_COLOR_DRIVE_SEL   RGB( 204, 228, 247 )
#define FE_COLOR_TEXT        RGB( 20, 24, 30 )
#define FE_COLOR_TEXT_DIM    RGB( 90, 98, 110 )
#define FE_COLOR_DIR_TEXT    RGB( 18, 92, 180 )
#define FE_COLOR_TREE_LINE   RGB( 150, 160, 175 )
#define FE_COLOR_FOLDER_ICON RGB( 224, 172, 48 )
#define FE_COLOR_STATUS_BG   RGB( 230, 234, 240 )
#define FE_COLOR_MENU_BG     RGB( 252, 252, 254 )
#define FE_COLOR_MENU_HOVER  RGB( 204, 228, 247 )
#define FE_COLOR_MENU_BORDER RGB( 80, 90, 105 )
#define FE_COLOR_MENU_SHADOW RGB( 175, 180, 190 )
#define FE_COLOR_MENU_SEP    RGB( 215, 220, 228 )
#define FE_COLOR_MENU_DIS    RGB( 155, 162, 172 )
#define FE_COLOR_CUT_TEXT    RGB( 140, 148, 160 )

#define FE_BTN_COUNT         9
#define FE_CTX_ITEM_COUNT    8
#define FE_CTX_WIDTH         186
#define FE_CTX_ITEM_H        22
#define FE_ROW_HEIGHT        20
#define FE_FILE_LIST_BOTTOM  490
#define FE_FILE_LIST_TOP     104
#define FE_MAX_VISIBLE_ROWS  ((FE_FILE_LIST_BOTTOM - FE_FILE_LIST_TOP) / FE_ROW_HEIGHT)
#define FE_FILE_SCROLL_X1    (FE_WIN_WIDTH - 23)
#define FE_FILE_SCROLL_X2    (FE_WIN_WIDTH - 8)

#define FE_TREE_X1           6
#define FE_TREE_X2           224
#define FE_RIGHT_X1          230
#define FE_TREE_MAX_NODES    512
#define FE_TREE_MAX_EXPANDED 128
#define FE_TREE_MAX_DEPTH    5
#define FE_TREE_VISIBLE_ROWS 18
#define FE_TREE_ROW_H        21

typedef struct
{
    int   volIdx;
    int   depth;
    BOOL  isDrive;
    BOOL  hasChildren;
    BOOL  expanded;
    char  path[ VFS_MAX_PATH ]; // always ends with '/' e.g. "C:/" or "C:/docs/"
    char  label[ 64 ];
} FE_TREE_NODE;

typedef struct
{
    QWORD           qwWindowID;
    VFS_VOLUME_INFO volumes[ VFS_MAX_VOLUMES ];
    int             volCount;
    int             curVolIdx;

    char            curPath[ VFS_MAX_PATH ]; // e.g. "C:/" or "C:/folder1/"
    VFS_DIRENTRY*   entries;                 // from VFS_ListDirAll, NULL if none
    int             entryCount;
    int             selectedIdx;
    int             scrollOffset;
    RECT            fileScrollThumb;
    BOOL            fileScrollDragging;
    int             fileScrollDragOffset;

    // Collapsible directory tree state (left pane)
    char            expandedPaths[ FE_TREE_MAX_EXPANDED ][ VFS_MAX_PATH ];
    int             expandedCount;
    FE_TREE_NODE    treeNodes[ FE_TREE_MAX_NODES ];
    int             treeCount;
    int             treeScroll;
    char            treeFocusPath[ VFS_MAX_PATH ];
    RECT            treeRowRects[ FE_TREE_VISIBLE_ROWS ];
    RECT            treeToggleRects[ FE_TREE_VISIBLE_ROWS ];
    RECT            treeUpBtnRect;
    RECT            treeDnBtnRect;

    char            clipPath[ VFS_MAX_PATH ];
    char            clipName[ VFS_MAX_NAME ];
    BOOL            clipIsDir;
    BOOL            clipIsMove;  // FALSE = Copy, TRUE = Move (Cut)
    BOOL            hasClip;

    char            statusMsg[ 2 * VFS_MAX_PATH + 128 ];
    int             newFileCounter;
    int             newDirCounter;

    QWORD           lastClickTick;
    int             lastClickIdx;

    // Right-click context menu state
    BOOL            ctxVisible;
    int             ctxX;
    int             ctxY;
    int             ctxHoverIdx;
    BOOL            ctxHasTarget;     // TRUE if right-clicked on a file or folder (not empty space / drive)
    BOOL            ctxTargetIsDir;
    BOOL            ctxTargetIsTree;
    BOOL            ctxTargetIsDrive;
    char            ctxTargetPath[ VFS_MAX_PATH ]; // full path without trailing slash (or "C:/" for drive)
    char            ctxTargetName[ VFS_MAX_NAME ];
    char            ctxPasteDir[ VFS_MAX_PATH ];   // destination dir for Paste / New Folder / New File
    RECT            ctxRect;
    RECT            ctxItemRects[ FE_CTX_ITEM_COUNT ];

    // Copy / Move Progress Bar overlay state
    BOOL            progVisible;
    BOOL            progIsMove;
    DWORD           vfsGen;
    int             progPercent;
    QWORD           progBytesDone;
    QWORD           progBytesTotal;
    int             progItemsDone;
    int             progItemsTotal;
    char            progSrc[ VFS_MAX_PATH ];
    char            progDst[ VFS_MAX_PATH ];
    char            progItem[ VFS_MAX_PATH ];

    RECT            btnRects[ FE_BTN_COUNT ];
    RECT            rowRects[ FE_MAX_VISIBLE_ROWS ];
} FE_STATE;

static SPINLOCK g_exeLaunchLock;
static struct
{
    BOOL active;
    BOOL finished;
    BOOL success;
    QWORD windowID;
    char path[VFS_MAX_PATH];
    char error[160];
} g_exeLaunch;

static void fe_draw( FE_STATE* st );
static void fe_draw_progress_only( FE_STATE* st );
static void fe_draw_ctx_menu_only( FE_STATE* st );

/**
 *  폴더 경로에 이름을 붙이기 ("C:/a" + "b" → "C:/a/b")
 *
 *  입력   : dirPath (const char*) - 폴더 경로
 *           name (const char*) - 파일 이름
 *           maxLen (int) - 받을 곳의 크기
 *  출력   : outPath (char*) - 합친 경로
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → LaunchProgram() → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_build_child_path()
 *  호출하는 곳 : fe_insert_tree_children(), fe_open_or_view_selected(), fe_copy_selected(), fe_move_selected(), fe_paste_to_dir(), fe_create_new_dir_in(), fe_create_new_file_in(), fe_delete_selected() 외 2곳
 *  호출하는 함수 : strlen(), memcpy()
 */
static void fe_build_child_path( const char* dirPath, const char* name, char* outPath, int maxLen )
{
    int len = ( int ) strlen( dirPath );
    if( len >= maxLen - 2 ) len = maxLen - 2;
    memcpy( outPath, dirPath, len );
    if( len > 0 && outPath[ len - 1 ] != '/' && outPath[ len - 1 ] != '\\' )
        outPath[ len++ ] = '/';
    int nlen = ( int ) strlen( name );
    if( len + nlen >= maxLen ) nlen = maxLen - 1 - len;
    if( nlen > 0 )
        memcpy( outPath + len, name, nlen );
    outPath[ len + nlen ] = '\0';
}

/**
 *  경로의 끝에 /가 없으면 붙이기
 *
 *  입력   : path (char*) - 경로
 *           maxLen (int) - 받을 곳의 크기
 *  출력   : path (char*) - 경로
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → LaunchProgram() → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_ensure_trailing_slash()
 *  호출하는 곳 : fe_insert_tree_children(), fe_open_folder(), fe_get_parent_dir(), fe_paste_to_dir(), fe_delete_path(), FileExplorerTask()
 *  호출하는 함수 : strlen()
 */
static void fe_ensure_trailing_slash( char* path, int maxLen )
{
    int len = ( int ) strlen( path );
    if( len > 0 && path[ len - 1 ] != '/' && path[ len - 1 ] != '\\' && len < maxLen - 1 )
    {
        path[ len ] = '/';
        path[ len + 1 ] = '\0';
    }
}

/**
 *  정렬할 때 a가 b보다 뒤인가 (폴더가 먼저, 그다음 이름 순서)
 *
 *  입력   : a (const VFS_DIRENTRY*) - 첫째 항목
 *           b (const VFS_DIRENTRY*) - 둘째 항목
 *  반환   : BOOL - 뒤면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → FileExplorerTask() → fe_refresh_volumes() → fe_refresh_dir() → fe_sort_entries() → fe_entry_after()
 *  호출하는 곳 : fe_sort_entries()
 *  호출하는 함수 : strcmp()
 */
static BOOL fe_entry_after( const VFS_DIRENTRY* a, const VFS_DIRENTRY* b )
{
    if( ( a->isDir != 0 ) != ( b->isDir != 0 ) )
        return !a->isDir;
    return strcmp( a->name, b->name ) > 0;
}

/**
 *  목록 정렬하기: 폴더 먼저, 그다음 이름 순서 (셸 정렬. 한 폴더에 파일이 수천 개일 수 있다)
 *
 *  입력   : entries (VFS_DIRENTRY*) - 항목들
 *           count (int) - 항목의 수
 *  출력   : entries (VFS_DIRENTRY*) - 항목들
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (콜백) LaunchTask() → FileExplorerTask() → fe_refresh_volumes() → fe_refresh_dir() → fe_sort_entries()
 *  호출하는 곳 : fe_load_tree_children(), fe_refresh_dir()
 *  호출하는 함수 : fe_entry_after()
 */
static void fe_sort_entries( VFS_DIRENTRY* entries, int count )
{
    int gap, i, j;
    for( gap = count / 2; gap > 0; gap /= 2 )
    {
        for( i = gap; i < count; i++ )
        {
            VFS_DIRENTRY tmp = entries[ i ];
            for( j = i; j >= gap && fe_entry_after( &entries[ j - gap ], &tmp ); j -= gap )
                entries[ j ] = entries[ j - gap ];
            entries[ j ] = tmp;
        }
    }
}

// =============================================================================
// Expandable / Collapsible Directory Tree Helpers
// =============================================================================
/**
 *  펼친 폴더 목록에서 찾기
 *
 *  입력   : st (FE_STATE*) - 탐색기 창의 상태
 *           path (const char*) - 경로
 *  반환   : int - 번호, 없으면 -1
 *  콜스택 : 부트로더 → START → Main() → … → (콜백) LaunchTask() → FileExplorerTask() → fe_change_tree_expansion() → fe_set_expanded() → fe_find_expanded()
 *  호출하는 곳 : fe_is_expanded(), fe_set_expanded()
 *  호출하는 함수 : strcmp()
 */
static int fe_find_expanded( FE_STATE* st, const char* path )
{
    int i;
    for( i = 0; i < st->expandedCount; i++ )
    {
        if( strcmp( st->expandedPaths[ i ], path ) == 0 )
            return i;
    }
    return -1;
}

/**
 *  펼쳐 놓은 폴더인가
 *
 *  입력   : st (FE_STATE*) - 탐색기 창의 상태
 *           path (const char*) - 경로
 *  반환   : BOOL - 맞으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → (콜백) LaunchTask() → FileExplorerTask() → fe_refresh_volumes() → fe_rebuild_tree() → fe_is_expanded()
 *  호출하는 곳 : fe_insert_tree_children(), fe_rebuild_tree()
 *  호출하는 함수 : fe_find_expanded()
 */
static BOOL fe_is_expanded( FE_STATE* st, const char* path )
{
    return fe_find_expanded( st, path ) >= 0;
}

/**
 *  폴더를 펼친 것으로 또는 접은 것으로 기억하기
 *
 *  입력   : st (FE_STATE*) - 탐색기 창의 상태
 *           path (const char*) - 경로
 *           expand (BOOL) - TRUE면 펼침
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_change_tree_expansion() → fe_set_expanded()
 *  호출하는 곳 : fe_collapse_tree_node(), fe_change_tree_expansion(), fe_navigate_to_tree_node(), fe_paste_to_dir(), fe_delete_path()
 *  호출하는 함수 : fe_find_expanded(), strlen(), memcpy()
 */
static void fe_set_expanded( FE_STATE* st, const char* path, BOOL expand )
{
    int idx = fe_find_expanded( st, path );
    if( expand )
    {
        if( idx < 0 && st->expandedCount < FE_TREE_MAX_EXPANDED )
        {
            int len = ( int ) strlen( path );
            if( len >= VFS_MAX_PATH ) len = VFS_MAX_PATH - 1;
            memcpy( st->expandedPaths[ st->expandedCount ], path, len );
            st->expandedPaths[ st->expandedCount ][ len ] = '\0';
            st->expandedCount++;
        }
    }
    else
    {
        if( idx >= 0 )
        {
            int j;
            for( j = idx; j < st->expandedCount - 1; j++ )
            {
                memcpy( st->expandedPaths[ j ], st->expandedPaths[ j + 1 ], VFS_MAX_PATH );
            }
            st->expandedCount--;
        }
    }
}

/**
 *  나무의 한 줄 접기: 그 아래의 줄을 모두 뺀다
 *
 *  입력   : st (FE_STATE*) - 탐색기 창의 상태
 *           nodeIdx (int) - 나무에서의 줄 번호
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_change_tree_expansion() → fe_collapse_tree_node()
 *  호출하는 곳 : fe_change_tree_expansion(), fe_navigate_to_tree_node()
 *  호출하는 함수 : fe_set_expanded()
 */
static void fe_collapse_tree_node( FE_STATE* st, int nodeIdx )
{
    FE_TREE_NODE* node = &st->treeNodes[ nodeIdx ];
    fe_set_expanded( st, node->path, FALSE );
    node->expanded = FALSE;

    int next = nodeIdx + 1;
    while( next < st->treeCount && st->treeNodes[ next ].depth > node->depth )
        next++;

    // Descendants occupy one contiguous range in the visible tree.
    int dest = nodeIdx + 1;
    for( ; next < st->treeCount; next++, dest++ )
    {
        if( dest != next )
            st->treeNodes[ dest ] = st->treeNodes[ next ];
    }
    st->treeCount = dest;
    if( st->treeScroll >= st->treeCount )
        st->treeScroll = ( st->treeCount > 0 ) ? ( st->treeCount - 1 ) : 0;
    if( st->treeScroll < 0 )
        st->treeScroll = 0;
}

/**
 *  폴더의 내용 읽기. 읽기 전과 뒤를 로그에 남긴다 (USB에서 멈추면 어디인지 알 수 있게)
 *
 *  입력   : st (FE_STATE*) - 탐색기 창의 상태
 *           path (const char*) - 경로
 *  출력   : entries (VFS_DIRENTRY**) - 항목들. 다 쓰면 FreeMemory()로 돌려준다. 실패하면 NULL
 *  반환   : int - 항목의 수, 실패하면 음수
 *  콜스택 : 부트로더 → START → Main() → … → (콜백) LaunchTask() → FileExplorerTask() → fe_refresh_volumes() → fe_refresh_dir() → fe_list_directory()
 *  호출하는 곳 : fe_load_tree_children(), fe_refresh_dir()
 *  호출하는 함수 : sprintf(), fe_draw(), DebugLog_SetStage(), DebugLog_Write(), DebugLog_Flush(), GetTickCount(), VFS_ListDirAll(), xhci_read_diagnostics(), GetDynamicMemoryInformation()
 */
static int fe_list_directory( FE_STATE* st, const char* path, VFS_DIRENTRY** entries )
{
    sprintf(st->statusMsg, "Reading %s...", path);
    fe_draw(st);

    DebugLog_SetStage("FE:list_begin", path);
    DebugLog_Write("FE", "LIST_BEGIN path='%s' volIdx=%d tree=%d exp=%d",
                   path, st->curVolIdx, st->treeCount, st->expandedCount);
    // Flush BEFORE VFS_ListDirAll so if the PC hangs inside disk/FS I/O, the exact path is already on USB!
    DebugLog_Flush();

    QWORD t0 = GetTickCount();
    int count = 0;
    *entries = VFS_ListDirAll(path, &count);
    if( !*entries )
        count = -1;
    QWORD dt = GetTickCount() - t0;

    DWORD usb[12];
    xhci_read_diagnostics(usb);
    QWORD dStart = 0, dTotal = 0, dMeta = 0, dUsed = 0;
    GetDynamicMemoryInformation(&dStart, &dTotal, &dMeta, &dUsed);

    DebugLog_SetStage("FE:list_end", path);
    DebugLog_Write("FE", "LIST_END path='%s' count=%d dt=%lums usbErr=%u heap=%luKB",
                   path, count, dt, usb[8], dUsed / 1024);
    DebugLog_Flush();

    if( count >= 0 )
        return count;

    sprintf(st->statusMsg, "Failed to read %s (err=%d, USB=%d)", path, count, (int)usb[8]);
    fe_draw(st);
    return count;
}

static void fe_insert_tree_children( FE_STATE* st, int volIdx, const char* parentPath,
                                     int depth, int* insertAt,
                                     const VFS_DIRENTRY* entries, int count );

/**
 *  나무의 한 폴더 아래에 있는 폴더들을 읽어 넣기
 *
 *  입력   : st (FE_STATE*) - 탐색기 창의 상태
 *           volIdx (int) - 드라이브 번호
 *           parentPath (const char*) - 폴더 경로
 *           depth (int) - 나무에서의 깊이 (드라이브 = 0)
 *           insertAt (int*) - 넣을 줄 번호. 넣은 만큼 늘어난다
 *  출력   : insertAt (int*) - 넣을 줄 번호. 넣은 만큼 늘어난다
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_change_tree_expansion() → fe_load_tree_children()
 *  호출하는 곳 : fe_insert_tree_children(), fe_rebuild_tree(), fe_change_tree_expansion()
 *  호출하는 함수 : fe_list_directory(), fe_sort_entries(), fe_insert_tree_children(), FreeMemory()
 */
static BOOL fe_load_tree_children( FE_STATE* st, int volIdx, const char* parentPath,
                                  int depth, int* insertAt )
{
    if( depth > FE_TREE_MAX_DEPTH || st->treeCount >= FE_TREE_MAX_NODES )
        return FALSE;

    VFS_DIRENTRY* entries = NULL;
    int count = fe_list_directory(st, parentPath, &entries);
    if( count >= 0 )
    {
        fe_sort_entries(entries, count);
        fe_insert_tree_children(st, volIdx, parentPath, depth, insertAt, entries, count);
        FreeMemory(entries);
    }
    return count >= 0;
}

/**
 *  읽은 폴더들을 나무에 줄로 넣기 (펼쳐 둔 폴더면 그 아래도 이어서 읽는다)
 *
 *  입력   : st (FE_STATE*) - 탐색기 창의 상태
 *           volIdx (int) - 드라이브 번호
 *           parentPath (const char*) - 폴더 경로
 *           depth (int) - 나무에서의 깊이 (드라이브 = 0)
 *           insertAt (int*) - 넣을 줄 번호
 *           entries (const VFS_DIRENTRY*) - 항목들
 *           count (int) - 항목의 수
 *  출력   : insertAt (int*) - 넣을 줄 번호
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_navigate_to_tree_node() → fe_insert_tree_children()
 *  호출하는 곳 : fe_load_tree_children(), fe_navigate_to_tree_node()
 *  호출하는 함수 : memset(), fe_build_child_path(), fe_ensure_trailing_slash(), strlen(), memcpy(), fe_is_expanded(), fe_load_tree_children()
 */
static void fe_insert_tree_children( FE_STATE* st, int volIdx, const char* parentPath,
                                     int depth, int* insertAt,
                                     const VFS_DIRENTRY* entries, int count )
{
    if( depth > FE_TREE_MAX_DEPTH )
        return;

    for( int i = 0; i < count && st->treeCount < FE_TREE_MAX_NODES; ++i )
    {
        if( !entries[i].isDir )
            continue;

        for( int j = st->treeCount; j > *insertAt; --j )
            st->treeNodes[j] = st->treeNodes[j - 1];

        FE_TREE_NODE* node = &st->treeNodes[(*insertAt)++];
        ++st->treeCount;
        memset(node, 0, sizeof(*node));
        node->volIdx = volIdx;
        node->depth = depth;
        fe_build_child_path(parentPath, entries[i].name, node->path, VFS_MAX_PATH);
        fe_ensure_trailing_slash(node->path, VFS_MAX_PATH);

        int length = (int)strlen(entries[i].name);
        if( length >= (int)sizeof(node->label) )
            length = sizeof(node->label) - 1;
        memcpy(node->label, entries[i].name, length);

        node->hasChildren = depth < FE_TREE_MAX_DEPTH;
        if( node->hasChildren && fe_is_expanded(st, node->path) )
            node->expanded = fe_load_tree_children(st, volIdx, node->path, depth + 1, insertAt);
    }
}

/**
 *  나무 전체를 처음부터 다시 만들기: 드라이브마다 한 줄, 펼친 폴더는 그 아래까지
 *
 *  입력   : st (FE_STATE*) - 탐색기 창의 상태
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_refresh_volumes() → fe_rebuild_tree()
 *  호출하는 곳 : fe_refresh_volumes(), fe_paste_to_dir(), fe_create_new_dir_in(), fe_delete_path()
 *  호출하는 함수 : memset(), sprintf(), fe_is_expanded(), fe_load_tree_children()
 */
static void fe_rebuild_tree( FE_STATE* st )
{
    st->treeCount = 0;

    int i;
    for( i = 0; i < st->volCount && i < VFS_MAX_VOLUMES && st->treeCount < FE_TREE_MAX_NODES; i++ )
    {
        FE_TREE_NODE* node = &st->treeNodes[ st->treeCount ];
        memset( node, 0, sizeof( FE_TREE_NODE ) );
        node->volIdx = i;
        node->depth = 0;
        node->isDrive = TRUE;
        sprintf( node->path, "%c:/", st->volumes[ i ].letter );
        sprintf( node->label, "%c: [%s] %s (%dM)",
                 st->volumes[ i ].letter,
                 st->volumes[ i ].fsTypeName,
                 st->volumes[ i ].busName,
                 ( int ) st->volumes[ i ].sizeMB );
        node->hasChildren = TRUE;
        node->expanded = fe_is_expanded( st, node->path );
        st->treeCount++;

        if( node->expanded )
        {
            int insertAt = st->treeCount;
            node->expanded = fe_load_tree_children(st, i, node->path, 1, &insertAt);
        }
    }

    if( st->treeScroll > 0 && st->treeScroll >= st->treeCount )
        st->treeScroll = ( st->treeCount > 0 ) ? st->treeCount - 1 : 0;
}

/**
 *  나무의 한 줄을 펼치거나 접기
 *
 *  입력   : st (FE_STATE*) - 탐색기 창의 상태
 *           idx (int) - 나무에서의 줄 번호
 *           expand (BOOL) - TRUE면 펼침
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → LaunchProgram() → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_change_tree_expansion()
 *  호출하는 곳 : FileExplorerTask()
 *  호출하는 함수 : sprintf(), fe_load_tree_children(), fe_set_expanded(), fe_collapse_tree_node()
 */
static void fe_change_tree_expansion( FE_STATE* st, int idx, BOOL expand )
{
    FE_TREE_NODE* node = &st->treeNodes[ idx ];
    if( !node->hasChildren || node->expanded == expand )
        return;

    sprintf( st->statusMsg, "%s %s", expand ? "Expanded" : "Collapsed", node->path );
    if( expand )
    {
        int insertAt = idx + 1;
        node->expanded = fe_load_tree_children(st, node->volIdx, node->path,
                                               node->depth + 1, &insertAt);
        if( node->expanded )
        {
            fe_set_expanded(st, node->path, TRUE);
            sprintf(st->statusMsg, "Expanded %s", node->path);
        }
    }
    else
        fe_collapse_tree_node( st, idx );
}

/**
 *  지금 폴더의 목록을 다시 읽기
 *
 *  입력   : st (FE_STATE*) - 탐색기 창의 상태
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_refresh_volumes() → fe_refresh_dir()
 *  호출하는 곳 : fe_refresh_volumes(), fe_navigate_to_tree_node(), fe_go_up(), fe_open_folder(), fe_paste_to_dir(), fe_create_new_dir_in(), fe_create_new_file_in(), fe_delete_path()
 *  호출하는 함수 : FreeMemory(), fe_list_directory(), fe_sort_entries()
 */
static BOOL fe_refresh_dir( FE_STATE* st )
{
    st->entryCount = 0;
    st->selectedIdx = -1;
    st->scrollOffset = 0;
    st->fileScrollDragging = FALSE;
    st->ctxVisible = FALSE;

    if( st->volCount == 0 )
        return FALSE;

    if( st->entries )
        FreeMemory( st->entries );
    int cnt = fe_list_directory( st, st->curPath, &st->entries );
    if( cnt < 0 )
        return FALSE;

    st->entryCount = cnt;
    fe_sort_entries( st->entries, st->entryCount );
    if( st->entryCount > 0 )
        st->selectedIdx = 0;
    return TRUE;
}

/**
 *  드라이브 목록을 다시 읽기
 *
 *  입력   : st (FE_STATE*) - 탐색기 창의 상태
 *           doRescan (BOOL) - TRUE면 디스크를 다시 찾는다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → LaunchProgram() → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_refresh_volumes()
 *  호출하는 곳 : fe_exec_context_item(), FileExplorerTask()
 *  호출하는 함수 : VFS_RescanAll(), VFS_CopyAllVolumes(), sprintf(), fe_refresh_dir(), fe_rebuild_tree()
 */
static void fe_refresh_volumes( FE_STATE* st, BOOL doRescan )
{
    if( doRescan )
        VFS_RescanAll();

    st->volCount = VFS_CopyAllVolumes(st->volumes);

    if( st->volCount == 0 )
    {
        st->curVolIdx = -1;
        sprintf( st->curPath, "/" );
        sprintf( st->statusMsg, "No NTFS/exFAT/FAT/ext drives found. Click Rescan." );
        st->entryCount = 0;
        st->treeCount = 0;
        return;
    }

    if( st->curVolIdx >= st->volCount )
    {
        st->curVolIdx = -1;
        st->entryCount = 0;
        st->selectedIdx = -1;
    }

    if( st->curVolIdx >= 0 )
        fe_refresh_dir( st );
    else
    {
        sprintf( st->curPath, "/" );
        sprintf( st->statusMsg, "Select a drive to browse its files." );
    }
    fe_rebuild_tree( st );
}

/**
 *  나무에서 누른 폴더로 옮겨 가기
 *
 *  입력   : st (FE_STATE*) - 탐색기 창의 상태
 *           nodeIdx (int) - 나무에서의 줄 번호
 *           toggleExpand (BOOL) - TRUE면 펼치기와 접기도 바꾼다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → LaunchProgram() → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_navigate_to_tree_node()
 *  호출하는 곳 : FileExplorerTask()
 *  호출하는 함수 : memcpy(), fe_refresh_dir(), sprintf(), fe_collapse_tree_node(), fe_insert_tree_children(), fe_set_expanded()
 */
static void fe_navigate_to_tree_node( FE_STATE* st, int nodeIdx, BOOL toggleExpand )
{
    if( nodeIdx < 0 || nodeIdx >= st->treeCount )
        return;

    int volIdx = st->treeNodes[ nodeIdx ].volIdx;
    char targetPath[ VFS_MAX_PATH ];
    memcpy( targetPath, st->treeNodes[ nodeIdx ].path, VFS_MAX_PATH );
    BOOL wasExpanded = st->treeNodes[ nodeIdx ].expanded;

    st->curVolIdx = volIdx;
    memcpy( st->curPath, targetPath, VFS_MAX_PATH );
    if( !fe_refresh_dir(st) )
        return;

    if( toggleExpand )
    {
        sprintf( st->statusMsg, "%s %s (%d items)",
                 wasExpanded ? "Collapsed" : "Expanded",
                 targetPath, st->entryCount );
        if( wasExpanded )
            fe_collapse_tree_node( st, nodeIdx );
        else
        {
            FE_TREE_NODE* node = &st->treeNodes[nodeIdx];
            int insertAt = nodeIdx + 1;
            fe_insert_tree_children(st, volIdx, targetPath, node->depth + 1,
                                    &insertAt, st->entries, st->entryCount);
            node->expanded = TRUE;
            fe_set_expanded(st, targetPath, TRUE);
            sprintf(st->statusMsg, "Expanded %s (%d items)", targetPath, st->entryCount);
        }
    }
    else
    {
        sprintf( st->statusMsg, "Opened %s (%d items)", targetPath, st->entryCount );
    }
}

/**
 *  위 폴더로 가기 (드라이브의 맨 위면 그대로)
 *
 *  입력   : st (FE_STATE*) - 탐색기 창의 상태
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → LaunchProgram() → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_go_up()
 *  호출하는 곳 : FileExplorerTask()
 *  호출하는 함수 : strlen(), fe_refresh_dir(), sprintf()
 */
static void fe_go_up( FE_STATE* st )
{
    int len = ( int ) strlen( st->curPath );
    if( len <= 3 )
        return;
    if( st->curPath[ len - 1 ] == '/' || st->curPath[ len - 1 ] == '\\' )
        len--;
    while( len > 3 && st->curPath[ len - 1 ] != '/' && st->curPath[ len - 1 ] != '\\' )
        len--;
    st->curPath[ len ] = '\0';
    fe_refresh_dir( st );
    sprintf( st->statusMsg, "Navigated up to %s", st->curPath );
}

/**
 *  동영상 파일인가 (확장자로 구별)
 *
 *  입력   : name (const char*) - 파일 이름
 *  반환   : BOOL - 맞으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_open_or_view_selected() → fe_is_movie()
 *  호출하는 곳 : fe_open_or_view_selected()
 *  호출하는 함수 : strcmp()
 */
static BOOL fe_is_movie(const char* name)
{
    static const char* const kMovieExts[] = { "avi", "mp4", "mkv", "flv", "mov", "m4v" };
    const char* ext = NULL;
    for (const char* p = name; p && *p; p++)
    {
        if (*p == '.') ext = p + 1;
    }
    if (!ext || !*ext) return FALSE;
    char lower[8];
    int i = 0;
    for (; ext[i] && i < (int)sizeof(lower) - 1; i++)
    {
        char c = ext[i];
        lower[i] = (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
    }
    lower[i] = '\0';
    for (i = 0; i < (int)(sizeof(kMovieExts) / sizeof(kMovieExts[0])); i++)
    {
        if (strcmp(lower, kMovieExts[i]) == 0) return TRUE;
    }
    return FALSE;
}

/**
 *  이미지 파일인가 (확장자로 구별)
 *
 *  입력   : name (const char*) - 파일 이름
 *  반환   : BOOL - 맞으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_open_or_view_selected() → fe_is_image()
 *  호출하는 곳 : fe_open_or_view_selected()
 *  호출하는 함수 : strcmp()
 */
static BOOL fe_is_image(const char* name)
{
    const char* extension = NULL;
    for (; *name; ++name)
        if (*name == '.') extension = name + 1;
    if (!extension) return FALSE;
    char lower[5];
    int i = 0;
    for (; extension[i] && i < 4; ++i)
    {
        char c = extension[i];
        lower[i] = (c >= 'A' && c <= 'Z') ? c + ('a' - 'A') : c;
    }
    if (extension[i]) return FALSE;
    lower[i] = 0;
    return strcmp(lower, "jpg") == 0 || strcmp(lower, "jpeg") == 0 ||
           strcmp(lower, "png") == 0 || strcmp(lower, "bmp") == 0;
}

/**
 *  정한 앱으로 파일 열기
 *
 *  입력   : st (FE_STATE*) - 탐색기 창의 상태
 *           path (const char*) - 경로
 *           executable (const char*) - 실행 파일 이름
 *           label (const char*) - 화면에 보일 앱 이름
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_open_or_view_selected() → fe_open_with()
 *  호출하는 곳 : fe_open_or_view_selected()
 *  호출하는 함수 : strlen(), sprintf(), strcmp(), Win32_ResolveAppExePath(), Win32_ExecutePEWithError()
 */
static void fe_open_with(FE_STATE* st, const char* path, const char* executable, const char* label)
{
    char app[128];
    char args[VFS_MAX_PATH + 3];
    if (strlen(path) >= VFS_MAX_PATH)
    {
        sprintf(st->statusMsg, "File path is too long");
        return;
    }
    sprintf(args, strcmp(executable, "videoplayer.exe") == 0 ? "\"%s\"" : "%s", path);
    for (int i = 0; i < st->volCount; i++)
    {
        if (Win32_ResolveAppExePath(st->volumes[i].letter, executable, app, sizeof(app)))
        {
            if (Win32_ExecutePEWithError(app, args, FALSE, st->statusMsg, sizeof(st->statusMsg)))
                sprintf(st->statusMsg, "Opened %s", label);
            return;
        }
    }
    sprintf(st->statusMsg, "%s is missing from WinApps", label);
}

/**
 *  실행 파일을 여는 태스크. 읽는 동안 탐색기 창이 멈추지 않게 따로 돈다
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (콜백) LaunchTask() → FileExplorerTask() → fe_open_or_view_selected() → fe_start_exe() → (태스크) fe_exe_launch_task()
 *  호출하는 곳 : fe_start_exe()(주소를 넘김)
 *  호출하는 함수 : memset(), LockForSpinLock(), memcpy(), UnlockForSpinLock(), DebugLog_SetStage(), DebugLog_Write(), DebugLog_Flush(), Win32_ExecutePEWithError(), ExitTask()
 */
static void fe_exe_launch_task(void)
{
    char localPath[VFS_MAX_PATH];
    char localErr[128];
    memset(localPath, 0, sizeof(localPath));
    memset(localErr, 0, sizeof(localErr));

    LockForSpinLock(&g_exeLaunchLock);
    memcpy(localPath, g_exeLaunch.path, sizeof(localPath));
    localPath[sizeof(localPath) - 1] = '\0';
    UnlockForSpinLock(&g_exeLaunchLock);

    DebugLog_SetStage("FE_EXE_LAUNCH", localPath);
    DebugLog_Write("FE", "EXE_START path=%s", localPath);
    DebugLog_Flush();

    BOOL success = Win32_ExecutePEWithError(localPath, "", FALSE,
                                            localErr, sizeof(localErr));

    DebugLog_Write("FE", "EXE_DONE ok=%d path=%s err=%s",
                   success ? 1 : 0, localPath, success ? "ok" : localErr);
    DebugLog_Flush();

    LockForSpinLock(&g_exeLaunchLock);
    g_exeLaunch.success = success;
    memcpy(g_exeLaunch.error, localErr, sizeof(g_exeLaunch.error));
    g_exeLaunch.error[sizeof(g_exeLaunch.error) - 1] = '\0';
    g_exeLaunch.finished = TRUE;
    if( g_exeLaunch.windowID == WINDOW_INVALIDID )
        g_exeLaunch.active = FALSE;
    UnlockForSpinLock(&g_exeLaunchLock);
    ExitTask();
}

/**
 *  실행 파일 열기 (한 번에 하나만)
 *
 *  입력   : st (FE_STATE*) - 탐색기 창의 상태
 *           path (const char*) - 경로
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_open_or_view_selected() → fe_start_exe()
 *  호출하는 곳 : fe_open_or_view_selected()
 *  호출하는 함수 : LockForSpinLock(), UnlockForSpinLock(), sprintf(), memcpy(), strlen(), CreateTask(), fe_exe_launch_task()(주소를 넘김), DebugLog_Write(), DebugLog_Flush()
 */
static void fe_start_exe( FE_STATE* st, const char* path )
{
    LockForSpinLock(&g_exeLaunchLock);
    if( g_exeLaunch.active )
    {
        UnlockForSpinLock(&g_exeLaunchLock);
        sprintf(st->statusMsg, "Another executable is still being loaded.");
        return;
    }

    g_exeLaunch.active = TRUE;
    g_exeLaunch.finished = FALSE;
    g_exeLaunch.windowID = st->qwWindowID;
    memcpy(g_exeLaunch.path, path, strlen(path) + 1);
    UnlockForSpinLock(&g_exeLaunchLock);

    sprintf(st->statusMsg, "Loading executable %s...", path);
    // [비트] 프로세스로 만들고, 우선순위는 낮게 한다
    TCB* pstLoader = CreateTask(TASK_FLAGS_LOW | TASK_FLAGS_PROCESS, 0, 0,
                                (QWORD)fe_exe_launch_task, TASK_LOADBALANCINGID);
    if( !pstLoader )
    {
        LockForSpinLock(&g_exeLaunchLock);
        g_exeLaunch.active = FALSE;
        UnlockForSpinLock(&g_exeLaunchLock);
        DebugLog_Write("FE", "EXE_TASK_FAIL path=%s", path);
        DebugLog_Flush();
        sprintf(st->statusMsg, "Cannot create the executable loader task.");
    }
    else
    {
        DebugLog_Write("FE", "EXE_QUEUED path=%s task=0x%Q apic=%u",
                       path, pstLoader->stLink.qwID, (DWORD)pstLoader->bAPICID);
    }
}

/**
 *  실행 파일을 여는 일이 끝났는지 보고 결과를 알리기
 *
 *  입력   : st (FE_STATE*) - 탐색기 창의 상태
 *  반환   : BOOL - 아직 여는 중이면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → LaunchProgram() → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_update_exe_launch()
 *  호출하는 곳 : FileExplorerTask()
 *  호출하는 함수 : LockForSpinLock(), UnlockForSpinLock(), sprintf(), fe_draw()
 */
static BOOL fe_update_exe_launch( FE_STATE* st )
{
    LockForSpinLock(&g_exeLaunchLock);
    if( !g_exeLaunch.active || g_exeLaunch.windowID != st->qwWindowID )
    {
        UnlockForSpinLock(&g_exeLaunchLock);
        return FALSE;
    }
    if( !g_exeLaunch.finished )
    {
        UnlockForSpinLock(&g_exeLaunchLock);
        return TRUE;
    }

    sprintf(st->statusMsg, g_exeLaunch.success ? "Launched %s" : "Launch failed: %s",
            g_exeLaunch.success ? g_exeLaunch.path : g_exeLaunch.error);
    g_exeLaunch.active = FALSE;
    UnlockForSpinLock(&g_exeLaunchLock);
    fe_draw(st);
    return FALSE;
}

/**
 *  폴더 열기
 *
 *  입력   : st (FE_STATE*) - 탐색기 창의 상태
 *           path (char*) - 경로
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_exec_context_item() → fe_open_folder()
 *  호출하는 곳 : fe_open_or_view_selected(), fe_exec_context_item()
 *  호출하는 함수 : fe_ensure_trailing_slash(), memcpy(), strlen(), fe_refresh_dir(), sprintf()
 */
static void fe_open_folder( FE_STATE* st, char* path )
{
    fe_ensure_trailing_slash(path, VFS_MAX_PATH);
    memcpy(st->curPath, path, strlen(path) + 1);
    if( fe_refresh_dir(st) )
        sprintf(st->statusMsg, "Opened folder %s (%d items)", st->curPath, st->entryCount);
}

/**
 *  고른 항목 열기
 *
 *  기능   : 폴더는 들어가고, 파일은 확장자에 맞는 앱으로 연다: 동영상, 이미지, 문서(docx, xlsx), PDF, ZIP, 게임(ISO, CSO, PBP), 음악, 실행 파일. 나머지는 파일 보기 창으로
 *  입력   : st (FE_STATE*) - 탐색기 창의 상태
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → LaunchProgram() → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_open_or_view_selected()
 *  호출하는 곳 : fe_exec_context_item(), FileExplorerTask()
 *  호출하는 함수 : fe_build_child_path(), fe_open_folder(), fe_is_movie(), fe_open_with(), fe_is_image(), strlen(), Win32_IsExeFileName(), fe_start_exe(), LaunchFileViewer(), sprintf()
 */
static void fe_open_or_view_selected( FE_STATE* st )
{
    if( st->selectedIdx < 0 || st->selectedIdx >= st->entryCount )
        return;

    VFS_DIRENTRY* ent = &st->entries[ st->selectedIdx ];
    char fullPath[ VFS_MAX_PATH ];
    fe_build_child_path( st->curPath, ent->name, fullPath, sizeof( fullPath ) );

    if( ent->isDir )
    {
        fe_open_folder(st, fullPath);
    }
    else
    {
        if( fe_is_movie( ent->name ) )
        {
            fe_open_with(st, fullPath, "videoplayer.exe", "Video Player");
            return;
        }
        if (fe_is_image(ent->name))
        {
            fe_open_with(st, fullPath, "imageviewer.exe", "Image Viewer");
            return;
        }
        size_t nameLength = strlen(ent->name);
        if (nameLength >= 5 && ent->name[nameLength - 5] == '.' &&
            // [비트] 비트 5(값 32)를 켜면 영어 대문자가 소문자가 된다. 대소문자를 가리지 않고 확장자를 비교한다
            (ent->name[nameLength - 1] | 32) == 'x')
        {
            const char* ext = ent->name + nameLength - 4;
            // [비트] 비트 5(값 32)를 켜면 영어 대문자가 소문자가 된다
            if ((ext[0] | 32) == 'd' && (ext[1] | 32) == 'o' && (ext[2] | 32) == 'c')
            {
                fe_open_with(st, fullPath, "jgdoc.exe", "Document Editor");
                return;
            }
            // [비트] 비트 5(값 32)를 켜면 영어 대문자가 소문자가 된다
            if ((ext[0] | 32) == 'x' && (ext[1] | 32) == 'l' && (ext[2] | 32) == 's')
            {
                fe_open_with(st, fullPath, "jgsheet.exe", "Sheet Editor");
                return;
            }
        }
        if (nameLength >= 4 && ent->name[nameLength - 4] == '.' &&
            // [비트] 비트 5(값 32)를 켜면 영어 대문자가 소문자가 된다
            (ent->name[nameLength - 3] | 32) == 'p' &&
            (ent->name[nameLength - 2] | 32) == 'd' &&
            (ent->name[nameLength - 1] | 32) == 'f')
        {
            fe_open_with(st, fullPath, "pdfviewer.exe", "PDF Viewer");
            return;
        }
        if (nameLength >= 4 && ent->name[nameLength - 4] == '.' &&
            // [비트] 비트 5(값 32)를 켜면 영어 대문자가 소문자가 된다
            (ent->name[nameLength - 3] | 32) == 'z' &&
            (ent->name[nameLength - 2] | 32) == 'i' &&
            (ent->name[nameLength - 1] | 32) == 'p')
        {
            fe_open_with(st, fullPath, "zipmgr.exe", "ZIP Manager");
            return;
        }
        if (nameLength >= 4 && ent->name[nameLength - 4] == '.' &&
            // [비트] 비트 5(값 32)를 켜면 영어 대문자가 소문자가 된다
            (((ent->name[nameLength - 3] | 32) == 'i' && (ent->name[nameLength - 2] | 32) == 's' && (ent->name[nameLength - 1] | 32) == 'o') ||
             ((ent->name[nameLength - 3] | 32) == 'c' && (ent->name[nameLength - 2] | 32) == 's' && (ent->name[nameLength - 1] | 32) == 'o') ||
             ((ent->name[nameLength - 3] | 32) == 'p' && (ent->name[nameLength - 2] | 32) == 'b' && (ent->name[nameLength - 1] | 32) == 'p')))
        {
            fe_open_with(st, fullPath, "ppsspp.exe", "PPSSPP");
            return;
        }
        if (nameLength >= 4 && ent->name[nameLength - 4] == '.' &&
            // [비트] 비트 5(값 32)를 켜면 영어 대문자가 소문자가 된다
            (((ent->name[nameLength - 3] | 32) == 'w' && (ent->name[nameLength - 2] | 32) == 'a' && (ent->name[nameLength - 1] | 32) == 'v') ||
             ((ent->name[nameLength - 3] | 32) == 'a' && (ent->name[nameLength - 2] | 32) == 'a' && (ent->name[nameLength - 1] | 32) == 'c')))
        {
            fe_open_with(st, fullPath, "musicplayer.exe", "Music Player");
            return;
        }
        if( Win32_IsExeFileName( ent->name ) )
        {
            fe_start_exe(st, fullPath);
            return;
        }
        if( LaunchFileViewer( fullPath ) )
            sprintf( st->statusMsg, "Opened File Viewer: %s (%d B)", fullPath, ( int ) ent->size );
        else
            sprintf( st->statusMsg, "Could not open File Viewer: %s", ent->name );
    }
}

/**
 *  경로 끝의 /를 떼기 (드라이브의 맨 위 "C:/"는 그대로)
 *
 *  입력   : path (char*) - 경로
 *  출력   : path (char*) - 경로
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → LaunchProgram() → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_strip_trailing_slash()
 *  호출하는 곳 : fe_extract_basename(), fe_get_parent_dir(), fe_set_clipboard(), fe_delete_path(), FileExplorerTask()
 *  호출하는 함수 : strlen()
 */
static void fe_strip_trailing_slash( char* path )
{
    int len = ( int ) strlen( path );
    while( len > 3 && ( path[ len - 1 ] == '/' || path[ len - 1 ] == '\\' ) )
    {
        path[ --len ] = '\0';
    }
}

/**
 *  경로에서 마지막 이름만 꺼내기
 *
 *  입력   : path (const char*) - 경로
 *           maxLen (int) - 받을 곳의 크기
 *  출력   : outName (char*) - 이름
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → LaunchProgram() → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_extract_basename()
 *  호출하는 곳 : FileExplorerTask()
 *  호출하는 함수 : strlen(), memcpy(), fe_strip_trailing_slash()
 */
static void fe_extract_basename( const char* path, char* outName, int maxLen )
{
    char tmp[ VFS_MAX_PATH ];
    int len = ( int ) strlen( path );
    if( len >= VFS_MAX_PATH ) len = VFS_MAX_PATH - 1;
    memcpy( tmp, path, len );
    tmp[ len ] = '\0';
    fe_strip_trailing_slash( tmp );

    int lastSlash = -1, i;
    for( i = 0; tmp[ i ]; i++ )
    {
        if( tmp[ i ] == '/' || tmp[ i ] == '\\' )
            lastSlash = i;
    }
    const char* base = ( lastSlash >= 0 ) ? ( tmp + lastSlash + 1 ) : tmp;
    int blen = ( int ) strlen( base );
    if( blen >= maxLen ) blen = maxLen - 1;
    if( blen > 0 ) memcpy( outName, base, blen );
    outName[ blen ] = '\0';
}

/**
 *  위 폴더의 경로
 *
 *  입력   : path (const char*) - 경로
 *           maxLen (int) - 받을 곳의 크기
 *  출력   : outParent (char*) - 위 폴더 경로 (끝에 /가 있다)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (콜백) LaunchTask() → FileExplorerTask() → fe_exec_context_item() → fe_paste_to_dir() → fe_get_parent_dir()
 *  호출하는 곳 : fe_paste_to_dir(), fe_delete_path()
 *  호출하는 함수 : strlen(), memcpy(), fe_strip_trailing_slash(), fe_ensure_trailing_slash()
 */
static void fe_get_parent_dir( const char* path, char* outParent, int maxLen )
{
    int len = ( int ) strlen( path );
    if( len >= maxLen ) len = maxLen - 1;
    memcpy( outParent, path, len );
    outParent[ len ] = '\0';
    fe_strip_trailing_slash( outParent );
    len = ( int ) strlen( outParent );
    if( len <= 3 )
    {
        fe_ensure_trailing_slash( outParent, maxLen );
        return;
    }
    while( len > 3 && outParent[ len - 1 ] != '/' && outParent[ len - 1 ] != '\\' )
        len--;
    outParent[ len ] = '\0';
    fe_ensure_trailing_slash( outParent, maxLen );
}

/**
 *  경로가 어떤 폴더 자신이거나 그 안인가 (대소문자를 가리지 않는다)
 *
 *  입력   : prefixNoSlash (const char*) - 폴더 경로
 *           path (const char*) - 경로
 *  반환   : BOOL - 맞으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → (콜백) LaunchTask() → FileExplorerTask() → fe_exec_context_item() → fe_paste_to_dir() → fe_path_has_prefix()
 *  호출하는 곳 : fe_paste_to_dir(), fe_delete_path()
 *  호출하는 함수 : strlen()
 */
static BOOL fe_path_has_prefix( const char* prefixNoSlash, const char* path )
{
    int plen = ( int ) strlen( prefixNoSlash );
    while( plen > 0 && ( prefixNoSlash[ plen - 1 ] == '/' || prefixNoSlash[ plen - 1 ] == '\\' ) )
        plen--;
    if( plen <= 0 ) return FALSE;
    int i;
    for( i = 0; i < plen; i++ )
    {
        if( path[ i ] == '\0' ) return FALSE;
        char a = prefixNoSlash[ i ];
        char b = path[ i ];
        if( a >= 'a' && a <= 'z' ) a -= 32;
        if( b >= 'a' && b <= 'z' ) b -= 32;
        if( a != b ) return FALSE;
    }
    return ( path[ plen ] == '\0' || path[ plen ] == '/' || path[ plen ] == '\\' );
}

/**
 *  복사하거나 옮길 것을 기억하기
 *
 *  입력   : st (FE_STATE*) - 탐색기 창의 상태
 *           fullPath (const char*) - 경로
 *           name (const char*) - 파일 이름
 *           isDir (BOOL) - 폴더면 TRUE
 *           isMove (BOOL) - 이동이면 TRUE, 복사면 FALSE
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_exec_context_item() → fe_set_clipboard()
 *  호출하는 곳 : fe_copy_selected(), fe_move_selected(), fe_exec_context_item()
 *  호출하는 함수 : strlen(), memcpy(), fe_strip_trailing_slash(), sprintf()
 */
static void fe_set_clipboard( FE_STATE* st, const char* fullPath, const char* name, BOOL isDir, BOOL isMove )
{
    int plen = ( int ) strlen( fullPath );
    if( plen >= VFS_MAX_PATH ) plen = VFS_MAX_PATH - 1;
    memcpy( st->clipPath, fullPath, plen );
    st->clipPath[ plen ] = '\0';
    fe_strip_trailing_slash( st->clipPath );

    int nlen = ( int ) strlen( name );
    if( nlen >= VFS_MAX_NAME ) nlen = VFS_MAX_NAME - 1;
    memcpy( st->clipName, name, nlen );
    st->clipName[ nlen ] = '\0';

    st->clipIsDir = isDir;
    st->clipIsMove = isMove;
    st->hasClip = TRUE;
    sprintf( st->statusMsg, "%s %s: %s (Right-click destination -> Paste)",
             isMove ? "Cut (Move)" : "Copied",
             isDir ? "folder" : "file", st->clipPath );
}

/**
 *  고른 항목을 복사할 것으로 기억하기
 *
 *  입력   : st (FE_STATE*) - 탐색기 창의 상태
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → LaunchProgram() → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_copy_selected()
 *  호출하는 곳 : FileExplorerTask()
 *  호출하는 함수 : sprintf(), fe_build_child_path(), fe_set_clipboard()
 */
static void fe_copy_selected( FE_STATE* st )
{
    if( st->selectedIdx < 0 || st->selectedIdx >= st->entryCount )
    {
        sprintf( st->statusMsg, "Select a file or folder to copy." );
        return;
    }
    VFS_DIRENTRY* ent = &st->entries[ st->selectedIdx ];
    char fullPath[ VFS_MAX_PATH ];
    fe_build_child_path( st->curPath, ent->name, fullPath, sizeof( fullPath ) );
    fe_set_clipboard( st, fullPath, ent->name, ent->isDir, FALSE );
}

/**
 *  고른 항목을 옮길 것으로 기억하기
 *
 *  입력   : st (FE_STATE*) - 탐색기 창의 상태
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → LaunchProgram() → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_move_selected()
 *  호출하는 곳 : FileExplorerTask()
 *  호출하는 함수 : sprintf(), fe_build_child_path(), fe_set_clipboard()
 */
static void fe_move_selected( FE_STATE* st )
{
    if( st->selectedIdx < 0 || st->selectedIdx >= st->entryCount )
    {
        sprintf( st->statusMsg, "Select a file or folder to move." );
        return;
    }
    VFS_DIRENTRY* ent = &st->entries[ st->selectedIdx ];
    char fullPath[ VFS_MAX_PATH ];
    fe_build_child_path( st->curPath, ent->name, fullPath, sizeof( fullPath ) );
    fe_set_clipboard( st, fullPath, ent->name, ent->isDir, TRUE );
}

/**
 *  복사하거나 옮기는 동안 진행 상황을 받아 막대를 다시 그리기 (vfs.c가 부른다)
 *
 *  입력   : currentItem (const char*) - 지금 하고 있는 파일
 *           bytesDone (QWORD) - 끝난 바이트 수
 *           bytesTotal (QWORD) - 전체 바이트 수
 *           itemsDone (int) - 끝난 파일 수
 *           itemsTotal (int) - 전체 파일 수
 *           userData (void*) - 탐색기 창의 상태
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (콜백) LaunchTask() → FileExplorerTask() → fe_exec_context_item() → fe_paste_to_dir() → (콜백) fe_progress_cb()
 *  호출하는 곳 : fe_paste_to_dir()(주소를 넘김)
 *  호출하는 함수 : strlen(), memcpy(), fe_draw_progress_only(), Sleep()
 */
static void fe_progress_cb( const char* currentItem,
                            QWORD bytesDone, QWORD bytesTotal,
                            int itemsDone, int itemsTotal,
                            void* userData )
{
    FE_STATE* st = ( FE_STATE* ) userData;
    if( !st )
        return;

    st->progBytesDone = bytesDone;
    st->progBytesTotal = bytesTotal;
    st->progItemsDone = itemsDone;
    st->progItemsTotal = ( itemsTotal > 0 ) ? itemsTotal : 1;

    int pct = 0;
    if( bytesTotal > 0 )
    {
        pct = ( int )( ( bytesDone * 100ULL ) / bytesTotal );
    }
    else if( itemsTotal > 0 )
    {
        pct = ( itemsDone * 100 ) / itemsTotal;
    }
    if( pct < 0 ) pct = 0;
    if( pct > 100 ) pct = 100;
    st->progPercent = pct;

    if( currentItem && currentItem[ 0 ] )
    {
        int len = ( int ) strlen( currentItem );
        if( len >= VFS_MAX_PATH ) len = VFS_MAX_PATH - 1;
        memcpy( st->progItem, currentItem, len );
        st->progItem[ len ] = '\0';
    }

    fe_draw_progress_only( st );
    // Brief visual pacing for small/fast transfers so progress transitions are clearly visible
    if( itemsTotal <= 12 )
        Sleep( 15 );
}

/**
 *  기억해 둔 것을 폴더에 붙여 넣기 (복사 또는 이동). 진행 상황을 보여 준다
 *
 *  입력   : st (FE_STATE*) - 탐색기 창의 상태
 *           targetDir (const char*) - 대상 폴더
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_exec_context_item() → fe_paste_to_dir()
 *  호출하는 곳 : fe_paste_clipboard(), fe_exec_context_item()
 *  호출하는 함수 : sprintf(), strlen(), memcpy(), fe_ensure_trailing_slash(), fe_build_child_path(), strcmp(), fe_draw(), VFS_MoveRecursiveWithProgress(), fe_progress_cb()(주소를 넘김), Sleep() 외 6개
 */
static void fe_paste_to_dir( FE_STATE* st, const char* targetDir )
{
    if( !st->hasClip || st->volCount == 0 )
    {
        sprintf( st->statusMsg, "Clipboard is empty. Right-click a file/folder -> Copy or Move first." );
        return;
    }

    char destDir[ VFS_MAX_PATH ];
    int dlen = ( int ) strlen( targetDir );
    if( dlen >= VFS_MAX_PATH ) dlen = VFS_MAX_PATH - 1;
    memcpy( destDir, targetDir, dlen );
    destDir[ dlen ] = '\0';
    fe_ensure_trailing_slash( destDir, sizeof( destDir ) );

    char dstPath[ VFS_MAX_PATH ];
    fe_build_child_path( destDir, st->clipName, dstPath, sizeof( dstPath ) );

    if( st->clipIsMove )
    {
        if( strcmp( st->clipPath, dstPath ) == 0 )
        {
            sprintf( st->statusMsg, "Move skipped: already in destination folder." );
            return;
        }

        // Show Move Progress Bar dialog
        st->progVisible = TRUE;
        st->progIsMove = TRUE;
        st->progPercent = 0;
        st->progBytesDone = 0;
        st->progBytesTotal = 0;
        st->progItemsDone = 0;
        st->progItemsTotal = 1;
        memcpy( st->progSrc, st->clipPath, VFS_MAX_PATH );
        memcpy( st->progDst, dstPath, VFS_MAX_PATH );
        memcpy( st->progItem, st->clipName, strlen( st->clipName ) + 1 );
        fe_draw( st );

        int files = 0, dirs = 0;
        if( VFS_MoveRecursiveWithProgress( st->clipPath, dstPath, &files, &dirs, fe_progress_cb, st ) )
        {
            st->progPercent = 100;
            st->progItemsDone = st->progItemsTotal;
            st->progBytesDone = st->progBytesTotal;
            sprintf( st->progItem, "Completed!" );
            fe_draw( st );
            Sleep( 350 );
            st->progVisible = FALSE;

            char movedSrc[ VFS_MAX_PATH ];
            memcpy( movedSrc, st->clipPath, VFS_MAX_PATH );
            BOOL movedDir = st->clipIsDir;

            if( movedDir )
            {
                char dirSlash[ VFS_MAX_PATH ];
                memcpy( dirSlash, movedSrc, strlen( movedSrc ) + 1 );
                fe_ensure_trailing_slash( dirSlash, sizeof( dirSlash ) );
                fe_set_expanded( st, dirSlash, FALSE );
                if( fe_path_has_prefix( movedSrc, st->curPath ) )
                {
                    fe_get_parent_dir( movedSrc, st->curPath, sizeof( st->curPath ) );
                }
            }

            st->hasClip = FALSE;
            st->clipIsMove = FALSE;
            fe_refresh_dir( st );
            fe_rebuild_tree( st );
            if( movedDir )
                sprintf( st->statusMsg, "Moved folder (%d dirs, %d files): %s -> %s",
                         dirs, files, movedSrc, dstPath );
            else
                sprintf( st->statusMsg, "Moved file: %s -> %s", movedSrc, dstPath );
        }
        else
        {
            st->progVisible = FALSE;
            sprintf( st->statusMsg, "Move failed (check target/self-move): %s -> %s",
                     st->clipPath, dstPath );
        }
    }
    else
    {
        if( strcmp( st->clipPath, dstPath ) == 0 )
        {
            char copyName[ VFS_MAX_NAME ];
            sprintf( copyName, "copy_%s", st->clipName );
            fe_build_child_path( destDir, copyName, dstPath, sizeof( dstPath ) );
        }

        // Show Copy Progress Bar dialog
        st->progVisible = TRUE;
        st->progIsMove = FALSE;
        st->progPercent = 0;
        st->progBytesDone = 0;
        st->progBytesTotal = 0;
        st->progItemsDone = 0;
        st->progItemsTotal = 1;
        memcpy( st->progSrc, st->clipPath, VFS_MAX_PATH );
        memcpy( st->progDst, dstPath, VFS_MAX_PATH );
        memcpy( st->progItem, st->clipName, strlen( st->clipName ) + 1 );
        fe_draw( st );

        int files = 0, dirs = 0;
        if( VFS_CopyRecursiveWithProgress( st->clipPath, dstPath, &files, &dirs, fe_progress_cb, st ) )
        {
            st->progPercent = 100;
            st->progItemsDone = st->progItemsTotal;
            st->progBytesDone = st->progBytesTotal;
            sprintf( st->progItem, "Completed!" );
            fe_draw( st );
            Sleep( 350 );
            st->progVisible = FALSE;

            fe_refresh_dir( st );
            fe_rebuild_tree( st );
            if( st->clipIsDir )
                sprintf( st->statusMsg, "Copied folder (%d dirs, %d files): %s -> %s",
                         dirs, files, st->clipPath, dstPath );
            else
                sprintf( st->statusMsg, "Copied file: %s -> %s", st->clipPath, dstPath );
        }
        else
        {
            st->progVisible = FALSE;
            sprintf( st->statusMsg, "Copy/Paste failed: %s -> %s", st->clipPath, dstPath );
        }
    }
}

/**
 *  지금 폴더에 붙여 넣기
 *
 *  입력   : st (FE_STATE*) - 탐색기 창의 상태
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → LaunchProgram() → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_paste_clipboard()
 *  호출하는 곳 : FileExplorerTask()
 *  호출하는 함수 : fe_paste_to_dir()
 */
static void fe_paste_clipboard( FE_STATE* st )
{
    fe_paste_to_dir( st, st->curPath );
}

/**
 *  새 폴더 만들기 (folder1, folder2 … 가운데 비어 있는 이름)
 *
 *  입력   : st (FE_STATE*) - 탐색기 창의 상태
 *           targetDir (const char*) - 대상 폴더
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_exec_context_item() → fe_create_new_dir_in()
 *  호출하는 곳 : fe_create_new_dir(), fe_exec_context_item()
 *  호출하는 함수 : sprintf(), fe_build_child_path(), VFS_Stat(), VFS_CreateDir(), fe_refresh_dir(), fe_rebuild_tree()
 */
static void fe_create_new_dir_in( FE_STATE* st, const char* targetDir )
{
    if( st->volCount == 0 || st->curVolIdx < 0 )
        return;

    char dname[ 32 ];
    char fullPath[ VFS_MAX_PATH ];
    VFS_DIRENTRY item;

    int tries;
    for( tries = 0; tries < 1024; tries++ )
    {
        st->newDirCounter++;
        sprintf( dname, "folder%d", st->newDirCounter );
        fe_build_child_path( targetDir, dname, fullPath, sizeof( fullPath ) );
        if( !VFS_Stat( fullPath, &item ) )
            break;
    }

    fe_build_child_path( targetDir, dname, fullPath, sizeof( fullPath ) );
    if( VFS_CreateDir( fullPath ) )
    {
        fe_refresh_dir( st );
        fe_rebuild_tree( st );
        sprintf( st->statusMsg, "Created folder: %s", fullPath );
    }
    else
    {
        sprintf( st->statusMsg, "Create folder failed: %s", fullPath );
    }
}

/**
 *  지금 폴더에 새 폴더 만들기
 *
 *  입력   : st (FE_STATE*) - 탐색기 창의 상태
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → LaunchProgram() → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_create_new_dir()
 *  호출하는 곳 : FileExplorerTask()
 *  호출하는 함수 : fe_create_new_dir_in()
 */
static void fe_create_new_dir( FE_STATE* st )
{
    fe_create_new_dir_in( st, st->curPath );
}

/**
 *  새 글자 파일(note1.txt …) 만들기
 *
 *  입력   : st (FE_STATE*) - 탐색기 창의 상태
 *           targetDir (const char*) - 대상 폴더
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_exec_context_item() → fe_create_new_file_in()
 *  호출하는 곳 : fe_create_new_file(), fe_exec_context_item()
 *  호출하는 함수 : sprintf(), fe_build_child_path(), VFS_WriteFile(), strlen(), fe_refresh_dir()
 */
static void fe_create_new_file_in( FE_STATE* st, const char* targetDir )
{
    if( st->volCount == 0 || st->curVolIdx < 0 )
        return;
    st->newFileCounter++;
    char fname[ 32 ];
    char fullPath[ VFS_MAX_PATH ];
    char content[ VFS_MAX_PATH + 128 ];
    sprintf( fname, "note%d.txt", st->newFileCounter );
    fe_build_child_path( targetDir, fname, fullPath, sizeof( fullPath ) );
    sprintf( content, "Created by JG OS File Explorer\nPath: %s\nVolume: %c: [%s] (%s)\n",
             fullPath,
             st->volumes[ st->curVolIdx ].letter,
             st->volumes[ st->curVolIdx ].fsTypeName,
             st->volumes[ st->curVolIdx ].busName );

    if( VFS_WriteFile( fullPath, content, strlen( content ) ) )
    {
        fe_refresh_dir( st );
        sprintf( st->statusMsg, "Created %s (%d bytes)", fullPath, ( int ) strlen( content ) );
    }
    else
    {
        sprintf( st->statusMsg, "Failed to create %s", fullPath );
    }
}

/**
 *  지금 폴더에 새 글자 파일 만들기
 *
 *  입력   : st (FE_STATE*) - 탐색기 창의 상태
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → LaunchProgram() → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_create_new_file()
 *  호출하는 곳 : FileExplorerTask()
 *  호출하는 함수 : fe_create_new_file_in()
 */
static void fe_create_new_file( FE_STATE* st )
{
    fe_create_new_file_in( st, st->curPath );
}

/**
 *  파일이나 폴더 지우기 (폴더면 안의 것도 모두). 드라이브 자체는 지울 수 없다
 *
 *  입력   : st (FE_STATE*) - 탐색기 창의 상태
 *           targetPath (const char*) - 경로
 *           isDir (BOOL) - 폴더면 TRUE
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_exec_context_item() → fe_delete_path()
 *  호출하는 곳 : fe_delete_selected(), fe_exec_context_item()
 *  호출하는 함수 : strlen(), memcpy(), fe_strip_trailing_slash(), sprintf(), VFS_DeleteRecursive(), fe_path_has_prefix(), fe_ensure_trailing_slash(), fe_set_expanded(), fe_get_parent_dir(), fe_refresh_dir(), fe_rebuild_tree()
 */
static void fe_delete_path( FE_STATE* st, const char* targetPath, BOOL isDir )
{
    char fullPath[ VFS_MAX_PATH ];
    int plen = ( int ) strlen( targetPath );
    if( plen >= VFS_MAX_PATH ) plen = VFS_MAX_PATH - 1;
    memcpy( fullPath, targetPath, plen );
    fullPath[ plen ] = '\0';
    fe_strip_trailing_slash( fullPath );

    if( strlen( fullPath ) <= 3 )
    {
        sprintf( st->statusMsg, "Cannot delete drive root: %s", fullPath );
        return;
    }

    int files = 0, dirs = 0;
    if( VFS_DeleteRecursive( fullPath, &files, &dirs ) )
    {
        // Clear clipboard if deleted item was on clipboard
        if( st->hasClip && fe_path_has_prefix( fullPath, st->clipPath ) )
        {
            st->hasClip = FALSE;
            st->clipIsMove = FALSE;
        }
        if( isDir )
        {
            char dirSlash[ VFS_MAX_PATH ];
            memcpy( dirSlash, fullPath, strlen( fullPath ) + 1 );
            fe_ensure_trailing_slash( dirSlash, sizeof( dirSlash ) );
            fe_set_expanded( st, dirSlash, FALSE );
            if( fe_path_has_prefix( fullPath, st->curPath ) )
            {
                fe_get_parent_dir( fullPath, st->curPath, sizeof( st->curPath ) );
            }
        }
        fe_refresh_dir( st );
        fe_rebuild_tree( st );
        if( isDir )
            sprintf( st->statusMsg, "Deleted folder (%d dirs, %d files): %s", dirs, files, fullPath );
        else
            sprintf( st->statusMsg, "Deleted file: %s", fullPath );
    }
    else
    {
        sprintf( st->statusMsg, "Delete failed: %s", fullPath );
    }
}

/**
 *  고른 항목 지우기
 *
 *  입력   : st (FE_STATE*) - 탐색기 창의 상태
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → LaunchProgram() → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_delete_selected()
 *  호출하는 곳 : FileExplorerTask()
 *  호출하는 함수 : sprintf(), fe_build_child_path(), fe_delete_path()
 */
static void fe_delete_selected( FE_STATE* st )
{
    if( st->selectedIdx < 0 || st->selectedIdx >= st->entryCount )
    {
        sprintf( st->statusMsg, "Select a file or folder to delete." );
        return;
    }
    VFS_DIRENTRY* ent = &st->entries[ st->selectedIdx ];
    char fullPath[ VFS_MAX_PATH ];
    fe_build_child_path( st->curPath, ent->name, fullPath, sizeof( fullPath ) );
    fe_delete_path( st, fullPath, ent->isDir );
}

/**
 *  오른쪽 버튼 메뉴의 항목을 누를 수 있는가
 *
 *  입력   : st (FE_STATE*) - 탐색기 창의 상태
 *           itemIdx (int) - 메뉴 항목 번호 (0 열기, 1 복사, 2 이동, 3 붙여넣기, 4 지우기, 5 새 폴더, 6 새 파일, 7 USB 빼기)
 *  반환   : BOOL - 맞으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → LaunchProgram() → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_ctx_item_enabled()
 *  호출하는 곳 : fe_exec_context_item(), fe_draw_ctx_menu_only(), FileExplorerTask()
 */
static BOOL fe_ctx_item_enabled( FE_STATE* st, int itemIdx )
{
    switch( itemIdx )
    {
        case 0: return st->ctxHasTarget || st->ctxTargetIsDrive; // Open / View
        case 1: return st->ctxHasTarget && !st->ctxTargetIsDrive; // Copy
        case 2: return st->ctxHasTarget && !st->ctxTargetIsDrive; // Move (Cut)
        case 3: return st->hasClip;                               // Paste
        case 4: return st->ctxHasTarget && !st->ctxTargetIsDrive; // Delete
        case 5: return ( st->volCount > 0 );                      // New Folder
        case 6: return ( st->volCount > 0 );                      // New File
        case 7:
            if( st->ctxTargetIsDrive )
                for( int i = 0; i < st->volCount; i++ )
                    if( st->volumes[i].letter == st->ctxTargetPath[0] && st->volumes[i].bus == BLOCKDEV_BUS_USB )
                        return TRUE;
            return FALSE;
        default: return FALSE;
    }
}

/**
 *  오른쪽 버튼 메뉴 열기 (창 밖으로 나가지 않게 자리를 옮긴다)
 *
 *  입력   : st (FE_STATE*) - 탐색기 창의 상태
 *           x (int) - 가로 위치
 *           y (int) - 세로 위치
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → LaunchProgram() → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_open_context_menu()
 *  호출하는 곳 : FileExplorerTask()
 *  호출하는 함수 : SetRectangleData()
 */
static void fe_open_context_menu( FE_STATE* st, int x, int y )
{
    int sepH = 6;
    int menuH = FE_CTX_ITEM_COUNT * FE_CTX_ITEM_H + sepH + 4;
    if( x + FE_CTX_WIDTH > FE_WIN_WIDTH - 8 ) x = FE_WIN_WIDTH - 8 - FE_CTX_WIDTH;
    if( y + menuH > FE_WIN_HEIGHT - 28 )      y = FE_WIN_HEIGHT - 28 - menuH;
    if( x < 8 ) x = 8;
    if( y < 52 ) y = 52;

    st->ctxX = x;
    st->ctxY = y;
    st->ctxHoverIdx = -1;
    st->ctxVisible = TRUE;
    SetRectangleData( x, y, x + FE_CTX_WIDTH, y + menuH, &st->ctxRect );

    int i;
    for( i = 0; i < FE_CTX_ITEM_COUNT; i++ )
    {
        int extraY = ( i >= 5 ) ? sepH : 0;
        int iy1 = y + 2 + i * FE_CTX_ITEM_H + extraY;
        SetRectangleData( x + 2, iy1,
                          x + FE_CTX_WIDTH - 2, iy1 + FE_CTX_ITEM_H - 1,
                          &st->ctxItemRects[ i ] );
    }
}

/**
 *  오른쪽 버튼 메뉴의 항목 실행하기
 *
 *  입력   : st (FE_STATE*) - 탐색기 창의 상태
 *           itemIdx (int) - 메뉴 항목 번호 (0 열기, 1 복사, 2 이동, 3 붙여넣기, 4 지우기, 5 새 폴더, 6 새 파일, 7 USB 빼기)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → LaunchProgram() → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_exec_context_item()
 *  호출하는 곳 : FileExplorerTask()
 *  호출하는 함수 : fe_ctx_item_enabled(), memcpy(), fe_open_folder(), fe_open_or_view_selected(), fe_set_clipboard(), strcmp(), fe_paste_to_dir(), fe_delete_path(), fe_create_new_dir_in(), fe_create_new_file_in() 외 4개
 */
static void fe_exec_context_item( FE_STATE* st, int itemIdx )
{
    if( !fe_ctx_item_enabled( st, itemIdx ) )
        return;

    st->ctxVisible = FALSE;
    switch( itemIdx )
    {
        case 0: // Open / View
            if( st->ctxTargetIsTree )
            {
                char openDir[ VFS_MAX_PATH ];
                memcpy( openDir, st->ctxTargetPath, VFS_MAX_PATH );
                fe_open_folder(st, openDir);
            }
            else
            {
                fe_open_or_view_selected( st );
            }
            break;

        case 1: // Copy
            fe_set_clipboard( st, st->ctxTargetPath, st->ctxTargetName, st->ctxTargetIsDir, FALSE );
            break;

        case 2: // Move (Cut)
            fe_set_clipboard( st, st->ctxTargetPath, st->ctxTargetName, st->ctxTargetIsDir, TRUE );
            break;

        case 3: // Paste
        {
            const char* dstDir = st->ctxPasteDir;
            // If copying a folder and right-clicking that same folder itself, paste copy alongside it in curPath
            if( !st->clipIsMove && st->ctxHasTarget && st->ctxTargetIsDir &&
                !st->ctxTargetIsTree && strcmp( st->clipPath, st->ctxTargetPath ) == 0 )
            {
                dstDir = st->curPath;
            }
            fe_paste_to_dir( st, dstDir );
            break;
        }

        case 4: // Delete
            fe_delete_path( st, st->ctxTargetPath, st->ctxTargetIsDir );
            break;

        case 5: // New Folder
            fe_create_new_dir_in( st, st->ctxPasteDir );
            break;

        case 6: // New File
            fe_create_new_file_in( st, st->ctxPasteDir );
            break;

        case 7:
            if( st->vfsGen == VFS_GetGeneration() && VFS_EjectUSB( st->ctxTargetPath[0] ) )
            {
                fe_refresh_volumes( st, FALSE );
                st->vfsGen = VFS_GetGeneration();
                sprintf( st->statusMsg, "USB drive is safe to unplug" );
            }
            else
                sprintf( st->statusMsg, "USB eject failed: drive unavailable or cache flush failed" );
            break;
    }
}

// =============================================================================
// Rendering
// =============================================================================
/**
 *  글자를 정한 수까지만 쓰기
 *
 *  입력   : wid (QWORD) - 창 번호
 *           x (int) - 가로 위치
 *           y (int) - 세로 위치
 *           fg (COLOR) - 글자색
 *           bg (COLOR) - 바탕색
 *           str (const char*) - 글자
 *           maxChars (int) - 최대 글자 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_draw() → fe_draw_text_clipped()
 *  호출하는 곳 : fe_draw(), fe_draw_ctx_menu_only(), fe_draw_progress_only()
 *  호출하는 함수 : strlen(), memcpy(), DrawText()
 */
static void fe_draw_text_clipped( QWORD wid, int x, int y, COLOR fg, COLOR bg, const char* str, int maxChars )
{
    char buf[ 128 ];
    int len = ( int ) strlen( str );
    if( len > maxChars ) len = maxChars;
    if( len > 127 ) len = 127;
    if( len <= 0 ) return;
    memcpy( buf, str, len );
    buf[ len ] = '\0';
    DrawText( wid, x, y, fg, bg, buf, len );
}

/**
 *  파일 목록을 굴리기
 *
 *  입력   : st (FE_STATE*) - 탐색기 창의 상태
 *           offset (int) - 맨 위에 보일 줄 번호
 *  반환   : BOOL - 바뀌었으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → LaunchProgram() → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_set_file_scroll()
 *  호출하는 곳 : fe_draw(), FileExplorerTask()
 */
static BOOL fe_set_file_scroll( FE_STATE* st, int offset )
{
    int limit = st->entryCount - FE_MAX_VISIBLE_ROWS;
    if( offset > limit )
        offset = limit;
    if( offset < 0 )
        offset = 0;
    if( offset == st->scrollOffset )
        return FALSE;
    st->scrollOffset = offset;
    st->lastClickIdx = -1;
    return TRUE;
}

/**
 *  탐색기 창 전체 그리기: 도구 막대, 나무, 파일 목록, 스크롤 막대, 상태 줄, 메뉴
 *
 *  입력   : st (FE_STATE*) - 탐색기 창의 상태
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → LaunchProgram() → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_draw()
 *  호출하는 곳 : fe_list_directory(), fe_update_exe_launch(), fe_paste_to_dir(), FileExplorerTask()
 *  호출하는 함수 : DrawRect(), SetRectangleData(), DrawButton(), sprintf(), fe_draw_text_clipped(), DrawText(), strcmp(), fe_set_file_scroll(), fe_build_child_path(), Win32_IsExeFileName() 외 4개
 */
static void fe_draw( FE_STATE* st )
{
    QWORD wid = st->qwWindowID;
    int i;

    DrawRect( wid, 1, WINDOW_TITLEBAR_HEIGHT, FE_WIN_WIDTH - 2, FE_WIN_HEIGHT - 2, FE_COLOR_BG, TRUE );

    // 1. Toolbar (y = 24..50)
    DrawRect( wid, 2, 24, FE_WIN_WIDTH - 3, 50, FE_COLOR_TOOLBAR_BG, TRUE );
    DrawRect( wid, 2, 50, FE_WIN_WIDTH - 3, 50, FE_COLOR_BORDER, FALSE );

    static const char* kBtnLabels[ FE_BTN_COUNT ] = {
        "Up", "Rescan", "View", "Copy", "Move", "Paste", "New Dir", "New File", "Delete"
    };
    static const int kBtnWidths[ FE_BTN_COUNT ] = { 42, 66, 54, 54, 54, 60, 74, 78, 64 };
    int bx = 8;
    for( i = 0; i < FE_BTN_COUNT; i++ )
    {
        SetRectangleData( bx, 27, bx + kBtnWidths[ i ], 47, &st->btnRects[ i ] );
        DrawButton( wid, &st->btnRects[ i ], FE_COLOR_BTN_BG, kBtnLabels[ i ], FE_COLOR_TEXT );
        bx += kBtnWidths[ i ] + 6;
    }

    // 2. Address bar (y = 54..76)
    DrawRect( wid, 6, 54, FE_WIN_WIDTH - 7, 76, FE_COLOR_WHITE, TRUE );
    DrawRect( wid, 6, 54, FE_WIN_WIDTH - 7, 76, FE_COLOR_BORDER, FALSE );
    {
        char addrLine[ VFS_MAX_PATH + 128 ];
        if( st->curVolIdx >= 0 && st->curVolIdx < st->volCount )
        {
            sprintf( addrLine, "Path: %s   [%s | %s %s | %d MB]",
                     st->curPath,
                     st->volumes[ st->curVolIdx ].fsTypeName,
                     st->volumes[ st->curVolIdx ].busName,
                     st->volumes[ st->curVolIdx ].devName,
                     ( int ) st->volumes[ st->curVolIdx ].sizeMB );
        }
        else
        {
            sprintf( addrLine, "Path: %s", st->curPath );
        }
        fe_draw_text_clipped( wid, 12, 58, FE_COLOR_TEXT, FE_COLOR_WHITE, addrLine, 92 );
    }

    // 3. Left Sidebar: Expandable / Collapsible Directory Tree (x = 6..224, y = 80..490)
    DrawRect( wid, FE_TREE_X1, 80, FE_TREE_X2, 490, FE_COLOR_WHITE, TRUE );
    DrawRect( wid, FE_TREE_X1, 80, FE_TREE_X2, 490, FE_COLOR_BORDER, FALSE );
    DrawRect( wid, FE_TREE_X1 + 1, 81, FE_TREE_X2 - 1, 101, FE_COLOR_HEADER_BG, TRUE );
    DrawText( wid, FE_TREE_X1 + 6, 84, FE_COLOR_TEXT, FE_COLOR_HEADER_BG, "Drives & Tree", 13 );

    // Tree Up/Down scroll buttons in header
    SetRectangleData( FE_TREE_X2 - 42, 83, FE_TREE_X2 - 24, 99, &st->treeUpBtnRect );
    SetRectangleData( FE_TREE_X2 - 21, 83, FE_TREE_X2 - 3, 99, &st->treeDnBtnRect );
    DrawButton( wid, &st->treeUpBtnRect, FE_COLOR_BTN_BG, "^", FE_COLOR_TEXT );
    DrawButton( wid, &st->treeDnBtnRect, FE_COLOR_BTN_BG, "v", FE_COLOR_TEXT );

    for( i = 0; i < FE_TREE_VISIBLE_ROWS; i++ )
    {
        int ty1 = 104 + i * FE_TREE_ROW_H;
        int ty2 = ty1 + FE_TREE_ROW_H - 1;
        SetRectangleData( FE_TREE_X1 + 2, ty1, FE_TREE_X2 - 2, ty2, &st->treeRowRects[ i ] );
        SetRectangleData( 0, 0, 0, 0, &st->treeToggleRects[ i ] );

        int idx = st->treeScroll + i;
        if( idx >= st->treeCount )
            continue;

        FE_TREE_NODE* node = &st->treeNodes[ idx ];
        BOOL isCurrent = ( strcmp( node->path, st->curPath ) == 0 );
        COLOR bg = isCurrent ? FE_COLOR_DRIVE_SEL : FE_COLOR_WHITE;
        COLOR fg = node->isDrive ? FE_COLOR_TEXT : FE_COLOR_DIR_TEXT;

        DrawRect( wid, FE_TREE_X1 + 2, ty1, FE_TREE_X2 - 2, ty2, bg, TRUE );
        if( isCurrent )
            DrawRect( wid, FE_TREE_X1 + 2, ty1, FE_TREE_X2 - 2, ty2, FE_COLOR_SELECT_BG, FALSE );

        int indent = node->depth * 14;
        int boxX = FE_TREE_X1 + 6 + indent;
        int boxY = ty1 + 5;

        // Tree guide lines for nested directories
        if( node->depth > 0 )
        {
            int lineX = boxX - 8;
            DrawRect( wid, lineX, ty1, lineX, ty1 + 10, FE_COLOR_TREE_LINE, FALSE );
            DrawRect( wid, lineX, ty1 + 10, boxX - 2, ty1 + 10, FE_COLOR_TREE_LINE, FALSE );
        }

        // Draw [+] or [-] toggle box for drives or folders with subdirectories
        if( node->isDrive || node->hasChildren )
        {
            SetRectangleData( boxX - 1, boxY - 1, boxX + 10, boxY + 10, &st->treeToggleRects[ i ] );
            DrawRect( wid, boxX, boxY, boxX + 9, boxY + 9, FE_COLOR_WHITE, TRUE );
            DrawRect( wid, boxX, boxY, boxX + 9, boxY + 9, FE_COLOR_BORDER, FALSE );
            // Horizontal bar of '-' or '+'
            DrawRect( wid, boxX + 2, boxY + 4, boxX + 7, boxY + 5, FE_COLOR_TEXT, TRUE );
            if( !node->expanded )
            {
                // Vertical bar of '+'
                DrawRect( wid, boxX + 4, boxY + 2, boxX + 5, boxY + 7, FE_COLOR_TEXT, TRUE );
            }
        }
        else
        {
            // Small leaf dot for empty/leaf folder
            DrawRect( wid, boxX + 3, boxY + 4, boxX + 5, boxY + 6, FE_COLOR_TREE_LINE, TRUE );
        }

        // Folder mini-icon for subdirectories
        int textX = boxX + 13;
        if( !node->isDrive )
        {
            DrawRect( wid, textX, ty1 + 5, textX + 9, ty1 + 14, FE_COLOR_FOLDER_ICON, TRUE );
            DrawRect( wid, textX, ty1 + 4, textX + 4, ty1 + 5, FE_COLOR_FOLDER_ICON, TRUE );
            DrawRect( wid, textX, ty1 + 5, textX + 9, ty1 + 14, FE_COLOR_BORDER, FALSE );
            textX += 13;
        }

        int availPx = ( FE_TREE_X2 - 4 ) - textX;
        int maxChars = availPx / 8;
        if( maxChars > 0 )
            fe_draw_text_clipped( wid, textX, ty1 + 2, fg, bg, node->label, maxChars );
    }

    // 4. File list
    DrawRect( wid, FE_RIGHT_X1, 80, FE_WIN_WIDTH - 6, FE_FILE_LIST_BOTTOM, FE_COLOR_WHITE, TRUE );
    DrawRect( wid, FE_RIGHT_X1, 80, FE_WIN_WIDTH - 6, FE_FILE_LIST_BOTTOM, FE_COLOR_BORDER, FALSE );
    DrawRect( wid, FE_RIGHT_X1 + 1, 81, FE_WIN_WIDTH - 7, 101, FE_COLOR_HEADER_BG, TRUE );
    DrawText( wid, FE_RIGHT_X1 + 8, 84, FE_COLOR_TEXT, FE_COLOR_HEADER_BG, "Name (Right-click for menu)", 27 );
    DrawText( wid, 575, 84, FE_COLOR_TEXT, FE_COLOR_HEADER_BG, "Type", 4 );
    DrawText( wid, 655, 84, FE_COLOR_TEXT, FE_COLOR_HEADER_BG, "Size", 4 );

    BOOL hasFileScroll = st->entryCount > FE_MAX_VISIBLE_ROWS;
    int fileRowRight = hasFileScroll ? FE_FILE_SCROLL_X1 - 1 : FE_WIN_WIDTH - 8;
    fe_set_file_scroll( st, st->scrollOffset );
    for( i = 0; i < FE_MAX_VISIBLE_ROWS; i++ )
    {
        int ry1 = FE_FILE_LIST_TOP + i * FE_ROW_HEIGHT;
        int ry2 = ry1 + FE_ROW_HEIGHT - 1;
        SetRectangleData( FE_RIGHT_X1 + 2, ry1, fileRowRight, ry2, &st->rowRects[ i ] );

        int idx = st->scrollOffset + i;
        if( idx >= st->entryCount )
            continue;

        BOOL sel = ( idx == st->selectedIdx );
        char itemFull[ VFS_MAX_PATH ];
        fe_build_child_path( st->curPath, st->entries[ idx ].name, itemFull, sizeof( itemFull ) );
        BOOL isCut = ( st->hasClip && st->clipIsMove && strcmp( st->clipPath, itemFull ) == 0 );

        COLOR bg = sel ? FE_COLOR_SELECT_BG : FE_COLOR_WHITE;
        COLOR fg;
        BOOL isExe = (!st->entries[ idx ].isDir && Win32_IsExeFileName( st->entries[ idx ].name ));
        if( sel )
            fg = FE_COLOR_WHITE;
        else if( isCut )
            fg = FE_COLOR_CUT_TEXT;
        else if( st->entries[ idx ].isDir )
            fg = FE_COLOR_DIR_TEXT;
        else if( isExe )
            fg = RGB( 108, 48, 198 );
        else
            fg = FE_COLOR_TEXT;

        DrawRect( wid, FE_RIGHT_X1 + 2, ry1, fileRowRight, ry2, bg, TRUE );
        if( st->entries[ idx ].isDir )
        {
            char dirName[ VFS_MAX_NAME + 12 ];
            if( isCut )
                sprintf( dirName, "[%s] (Move)", st->entries[ idx ].name );
            else
                sprintf( dirName, "[%s]", st->entries[ idx ].name );
            fe_draw_text_clipped( wid, FE_RIGHT_X1 + 8, ry1 + 2, fg, bg, dirName, 40 );
            DrawText( wid, 575, ry1 + 2, fg, bg, "<DIR>", 5 );
        }
        else
        {
            char fileName[ VFS_MAX_NAME + 12 ];
            if( isCut )
                sprintf( fileName, "%s (Move)", st->entries[ idx ].name );
            else
                sprintf( fileName, "%s", st->entries[ idx ].name );
            fe_draw_text_clipped( wid, FE_RIGHT_X1 + 8, ry1 + 2, fg, bg, fileName, 40 );
            if( isExe )
                DrawText( wid, 575, ry1 + 2, fg, bg, "Win64 App", 9 );
            else
                DrawText( wid, 575, ry1 + 2, fg, bg, "File", 4 );
            char szStr[ 24 ];
            sprintf( szStr, "%d B", ( int ) st->entries[ idx ].size );
            fe_draw_text_clipped( wid, 655, ry1 + 2, fg, bg, szStr, 13 );
        }
    }

    if( st->entryCount == 0 )
    {
        const char* message = ( st->curVolIdx < 0 ) ?
                              "Select a drive or folder to view files." :
                              "Folder is empty. Use New Dir or New File to add an item.";
        DrawText( wid, FE_RIGHT_X1 + 14, 120, FE_COLOR_TEXT_DIM, FE_COLOR_WHITE,
                  message, strlen( message ) );
    }

    if( hasFileScroll )
    {
        int trackHeight = FE_FILE_LIST_BOTTOM - FE_FILE_LIST_TOP;
        int thumbHeight = trackHeight * FE_MAX_VISIBLE_ROWS / st->entryCount;
        if( thumbHeight < 18 )
            thumbHeight = 18;
        int thumbTop = FE_FILE_LIST_TOP + ( trackHeight - thumbHeight ) * st->scrollOffset /
                       ( st->entryCount - FE_MAX_VISIBLE_ROWS );
        SetRectangleData( FE_FILE_SCROLL_X1, thumbTop, FE_FILE_SCROLL_X2,
                          thumbTop + thumbHeight - 1, &st->fileScrollThumb );
        DrawRect( wid, FE_FILE_SCROLL_X1, FE_FILE_LIST_TOP, FE_FILE_SCROLL_X2,
                  FE_FILE_LIST_BOTTOM - 1, FE_COLOR_HEADER_BG, TRUE );
        DrawRect( wid, FE_FILE_SCROLL_X1, thumbTop, FE_FILE_SCROLL_X2,
                  thumbTop + thumbHeight - 1, FE_COLOR_BTN_BG, TRUE );
        DrawRect( wid, FE_FILE_SCROLL_X1, thumbTop, FE_FILE_SCROLL_X2,
                  thumbTop + thumbHeight - 1, FE_COLOR_BORDER, FALSE );
    }

    // 6. Status Bar (y = 494..516)
    DrawRect( wid, 2, 494, FE_WIN_WIDTH - 3, FE_WIN_HEIGHT - 3, FE_COLOR_STATUS_BG, TRUE );
    DrawRect( wid, 2, 494, FE_WIN_WIDTH - 3, 494, FE_COLOR_BORDER, FALSE );
    fe_draw_text_clipped( wid, 10, 497, FE_COLOR_TEXT, FE_COLOR_STATUS_BG, st->statusMsg, 94 );

    // 7. Right-click Context Menu overlay
    if( st->ctxVisible )
    {
        fe_draw_ctx_menu_only( st );
    }

    // 8. Copy / Move Progress Bar Dialog overlay (centered inside File Explorer)
    if( st->progVisible )
    {
        fe_draw_progress_only( st );
    }

    UpdateScreenByID( wid );
}

/**
 *  오른쪽 버튼 메뉴만 그리기
 *
 *  입력   : st (FE_STATE*) - 탐색기 창의 상태
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → LaunchProgram() → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_draw_ctx_menu_only()
 *  호출하는 곳 : fe_draw(), FileExplorerTask()
 *  호출하는 함수 : sprintf(), DrawRect(), fe_ctx_item_enabled(), fe_draw_text_clipped(), SetRectangleData(), UpdateScreenByWindowArea()
 */
static void fe_draw_ctx_menu_only( FE_STATE* st )
{
    if( !st->ctxVisible )
        return;

    QWORD wid = st->qwWindowID;
    int i;
    char pasteLabel[ 32 ];
    if( st->hasClip )
    {
        if( st->clipIsMove )
            sprintf( pasteLabel, "Paste (Move Here)" );
        else
            sprintf( pasteLabel, "Paste (Copy Here)" );
    }
    else
    {
        sprintf( pasteLabel, "Paste" );
    }

    const char* kCtxLabels[ FE_CTX_ITEM_COUNT ];
    kCtxLabels[ 0 ] = st->ctxTargetIsDir ? "Open Folder" : "Open / View File";
    kCtxLabels[ 1 ] = "Copy";
    kCtxLabels[ 2 ] = "Move (Cut)";
    kCtxLabels[ 3 ] = pasteLabel;
    kCtxLabels[ 4 ] = "Delete";
    kCtxLabels[ 5 ] = "New Folder";
    kCtxLabels[ 6 ] = "New File";
    kCtxLabels[ 7 ] = "Eject USB device";

    // Subtle drop shadow
    DrawRect( wid, st->ctxRect.iX1 + 3, st->ctxRect.iY1 + 3,
              st->ctxRect.iX2 + 3, st->ctxRect.iY2 + 3, FE_COLOR_MENU_SHADOW, TRUE );
    // Menu background and border
    DrawRect( wid, st->ctxRect.iX1, st->ctxRect.iY1,
              st->ctxRect.iX2, st->ctxRect.iY2, FE_COLOR_MENU_BG, TRUE );
    DrawRect( wid, st->ctxRect.iX1, st->ctxRect.iY1,
              st->ctxRect.iX2, st->ctxRect.iY2, FE_COLOR_MENU_BORDER, FALSE );

    // Horizontal separator between Delete (4) and New Folder (5)
    int sepY = st->ctxItemRects[ 4 ].iY2 + 3;
    DrawRect( wid, st->ctxRect.iX1 + 6, sepY, st->ctxRect.iX2 - 6, sepY, FE_COLOR_MENU_SEP, FALSE );

    for( i = 0; i < FE_CTX_ITEM_COUNT; i++ )
    {
        BOOL enabled = fe_ctx_item_enabled( st, i );
        COLOR bg = ( enabled && i == st->ctxHoverIdx ) ? FE_COLOR_MENU_HOVER : FE_COLOR_MENU_BG;
        COLOR fg = enabled ? FE_COLOR_TEXT : FE_COLOR_MENU_DIS;
        DrawRect( wid, st->ctxItemRects[ i ].iX1, st->ctxItemRects[ i ].iY1,
                  st->ctxItemRects[ i ].iX2, st->ctxItemRects[ i ].iY2, bg, TRUE );
        fe_draw_text_clipped( wid, st->ctxItemRects[ i ].iX1 + 10, st->ctxItemRects[ i ].iY1 + 3,
                              fg, bg, kCtxLabels[ i ], 21 );
    }

    RECT upd;
    SetRectangleData( st->ctxRect.iX1, st->ctxRect.iY1,
                      st->ctxRect.iX2 + 3, st->ctxRect.iY2 + 3, &upd );
    UpdateScreenByWindowArea( wid, &upd );
}

/**
 *  진행 상황 창만 그리기
 *
 *  입력   : st (FE_STATE*) - 탐색기 창의 상태
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask() → fe_draw() → fe_draw_progress_only()
 *  호출하는 곳 : fe_progress_cb(), fe_draw()
 *  호출하는 함수 : DrawRect(), DrawText(), strlen(), sprintf(), fe_draw_text_clipped(), SetRectangleData(), UpdateScreenByWindowArea()
 */
static void fe_draw_progress_only( FE_STATE* st )
{
    if( !st->progVisible )
        return;

    QWORD wid = st->qwWindowID;
    int dlgW = 468;
    int dlgH = 160;
    int dx1 = ( FE_WIN_WIDTH - dlgW ) / 2;
    int dy1 = ( FE_WIN_HEIGHT - dlgH ) / 2;
    int dx2 = dx1 + dlgW;
    int dy2 = dy1 + dlgH;

    COLOR dlgBg     = RGB( 248, 250, 253 );
    COLOR dlgBorder = RGB( 60, 82, 118 );
    COLOR dlgTitle  = st->progIsMove ? RGB( 46, 110, 192 ) : RGB( 24, 134, 88 );

    // Drop shadow
    DrawRect( wid, dx1 + 4, dy1 + 4, dx2 + 4, dy2 + 4, RGB( 140, 148, 162 ), TRUE );
    // Dialog body & border
    DrawRect( wid, dx1, dy1, dx2, dy2, dlgBg, TRUE );
    DrawRect( wid, dx1, dy1, dx2, dy2, dlgBorder, FALSE );

    // Title bar
    DrawRect( wid, dx1 + 1, dy1 + 1, dx2 - 1, dy1 + 25, dlgTitle, TRUE );
    const char* titleTxt = st->progIsMove ? "Moving Files..." : "Copying Files...";
    DrawText( wid, dx1 + 12, dy1 + 5, RGB( 255, 255, 255 ), dlgTitle, titleTxt, strlen( titleTxt ) );

    char pctHdr[ 16 ];
    sprintf( pctHdr, "%d%%", st->progPercent );
    int pctLen = ( int ) strlen( pctHdr );
    DrawText( wid, dx2 - 12 - pctLen * 8, dy1 + 5, RGB( 255, 255, 255 ), dlgTitle, pctHdr, pctLen );

    // Source & Destination paths
    char lineBuf[ VFS_MAX_PATH + 16 ];
    sprintf( lineBuf, "From: %s", st->progSrc );
    fe_draw_text_clipped( wid, dx1 + 14, dy1 + 34, FE_COLOR_TEXT, dlgBg, lineBuf, 54 );

    sprintf( lineBuf, "To:   %s", st->progDst );
    fe_draw_text_clipped( wid, dx1 + 14, dy1 + 54, FE_COLOR_TEXT, dlgBg, lineBuf, 54 );

    sprintf( lineBuf, "Item: %s", st->progItem );
    fe_draw_text_clipped( wid, dx1 + 14, dy1 + 74, FE_COLOR_DIR_TEXT, dlgBg, lineBuf, 54 );

    // Progress Bar Track (y = dy1 + 98 .. dy1 + 124)
    int bx1 = dx1 + 14;
    int by1 = dy1 + 98;
    int bx2 = dx2 - 14;
    int by2 = dy1 + 124;
    int barInnerW = ( bx2 - bx1 ) - 2;

    DrawRect( wid, bx1, by1, bx2, by2, RGB( 222, 228, 236 ), TRUE );
    DrawRect( wid, bx1, by1, bx2, by2, RGB( 142, 154, 172 ), FALSE );

    int fillW = ( barInnerW * st->progPercent ) / 100;
    if( fillW > barInnerW ) fillW = barInnerW;
    if( fillW > 0 )
    {
        COLOR barTop = st->progIsMove ? RGB( 62, 158, 248 ) : RGB( 46, 204, 118 );
        COLOR barBot = st->progIsMove ? RGB( 26, 116, 214 ) : RGB( 24, 162, 86 );
        int midY = ( by1 + by2 ) / 2;
        DrawRect( wid, bx1 + 1, by1 + 1, bx1 + fillW, midY, barTop, TRUE );
        DrawRect( wid, bx1 + 1, midY + 1, bx1 + fillW, by2 - 1, barBot, TRUE );
    }

    // Bottom stats: Items + Bytes
    char statsBuf[ 96 ];
    if( st->progBytesTotal >= 1024 )
    {
        sprintf( statsBuf, "Items: %d / %d    |    %d KB / %d KB   (%d%%)",
                 st->progItemsDone, st->progItemsTotal,
                 ( int )( st->progBytesDone / 1024 ),
                 ( int )( st->progBytesTotal / 1024 ),
                 st->progPercent );
    }
    else
    {
        sprintf( statsBuf, "Items: %d / %d    |    %d B / %d B   (%d%%)",
                 st->progItemsDone, st->progItemsTotal,
                 ( int ) st->progBytesDone,
                 ( int ) st->progBytesTotal,
                 st->progPercent );
    }
    fe_draw_text_clipped( wid, dx1 + 14, dy1 + 134, FE_COLOR_TEXT_DIM, dlgBg, statsBuf, 54 );

    RECT upd;
    SetRectangleData( dx1, dy1, dx2 + 4, dy2 + 4, &upd );
    UpdateScreenByWindowArea( wid, &upd );
}

/**
 *  파일 탐색기 태스크: 창을 만들고, 닫을 때까지 마우스를 처리한다
 *
 *  기능   : USB를 꽂거나 뽑아 드라이브가 바뀌면 목록을 다시 읽는다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → ProcessDesktopWindowEvent() → LaunchProgram() → Panel_LaunchWinApp() → (콜백) LaunchTask() → FileExplorerTask()
 *  호출하는 곳 : LaunchTask()
 *  호출하는 함수 : IsGraphicMode(), printf(), AllocateMemory(), memset(), CreateWindow(), FreeMemory(), sprintf(), fe_draw(), ShowWindow(), DebugLog_Init() 외 36개
 */
void FileExplorerTask( void )
{
    if( IsGraphicMode() == FALSE )
    {
        printf( "File Explorer requires GUI mode.\n" );
        return;
    }

    FE_STATE* st = ( FE_STATE* ) AllocateMemory( sizeof( FE_STATE ) );
    if( !st )
        return;
    memset( st, 0, sizeof( FE_STATE ) );
    st->curVolIdx = -1;
    st->selectedIdx = -1;
    st->lastClickIdx = -1;
    st->ctxHoverIdx = -1;

    st->qwWindowID = CreateWindow( 120, 70, FE_WIN_WIDTH, FE_WIN_HEIGHT,
                                   WINDOW_FLAGS_DEFAULT, "File Explorer (NTFS / FAT32 / exFAT)" );
    if( st->qwWindowID == WINDOW_INVALIDID )
    {
        FreeMemory( st );
        return;
    }

    sprintf(st->statusMsg, "Loading drives...");
    fe_draw(st);
    ShowWindow(st->qwWindowID, TRUE);
    DebugLog_Init();
    st->vfsGen = VFS_GetGeneration();
    fe_refresh_volumes( st, FALSE );
    fe_draw( st );
    DebugLog_Write("FE", "EXPLORER_OPEN vols=%d tree=%d logDrive=%c",
                   st->volCount, st->treeCount, DebugLog_GetDriveLetter());
    DebugLog_Flush();

    QWORD lastPeriodicFlush = GetTickCount();
    EVENT stEvent;
    while( 1 )
    {
        BOOL exeLoading = fe_update_exe_launch(st);
        if( ReceiveEventFromWindowQueue( st->qwWindowID, &stEvent ) == FALSE )
        {
            if( !exeLoading && VFS_GetGeneration() != st->vfsGen )
            {
                st->vfsGen = VFS_GetGeneration();
                DebugLog_Write("FE", "VFS_GEN_CHANGED gen=%u", st->vfsGen);
                fe_refresh_volumes( st, FALSE );
                sprintf( st->statusMsg, "USB / Storage updated: %d volumes mounted", st->volCount );
                fe_draw( st );
                DebugLog_Flush();
            }
            else if( !exeLoading && DebugLog_HasPending() &&
                     GetTickCount() - lastPeriodicFlush >= 2000 )
            {
                lastPeriodicFlush = GetTickCount();
                DebugLog_Flush();
            }
            Sleep( 1 );
            continue;
        }

        if( exeLoading && stEvent.qwType != EVENT_WINDOW_CLOSE )
            continue;

        switch( stEvent.qwType )
        {
        case EVENT_WINDOW_CLOSE:
            LockForSpinLock(&g_exeLaunchLock);
            if( g_exeLaunch.active && g_exeLaunch.windowID == st->qwWindowID )
            {
                g_exeLaunch.windowID = WINDOW_INVALIDID;
                if( g_exeLaunch.finished )
                    g_exeLaunch.active = FALSE;
            }
            UnlockForSpinLock(&g_exeLaunchLock);
            DeleteWindow( st->qwWindowID );
            if( st->entries )
                FreeMemory( st->entries );
            FreeMemory( st );
            return;

        case EVENT_MOUSE_LBUTTONUP:
            st->fileScrollDragging = FALSE;
            break;

        case EVENT_MOUSE_MOVE:
        {
            if( st->fileScrollDragging )
            {
                // [비트] 왼쪽 버튼을 떼었으면 스크롤 막대 끌기를 끝낸다
                if( !( stEvent.stMouseEvent.bButtonStatus & MOUSE_LBUTTONDOWN ) ||
                    st->entryCount <= FE_MAX_VISIBLE_ROWS )
                {
                    st->fileScrollDragging = FALSE;
                    break;
                }

                int thumbHeight = st->fileScrollThumb.iY2 - st->fileScrollThumb.iY1 + 1;
                int travel = FE_FILE_LIST_BOTTOM - FE_FILE_LIST_TOP - thumbHeight;
                if( travel <= 0 )
                    break;
                int pixel = stEvent.stMouseEvent.stPoint.iY - FE_FILE_LIST_TOP - st->fileScrollDragOffset;
                int limit = st->entryCount - FE_MAX_VISIBLE_ROWS;
                if( fe_set_file_scroll( st, ( pixel * limit + travel / 2 ) / travel ) )
                    fe_draw( st );
                break;
            }

            if( st->ctxVisible )
            {
                int mx = stEvent.stMouseEvent.stPoint.iX;
                int my = stEvent.stMouseEvent.stPoint.iY;
                int newHover = -1, i;
                for( i = 0; i < FE_CTX_ITEM_COUNT; i++ )
                {
                    if( IsInRectangle( &st->ctxItemRects[ i ], mx, my ) )
                    {
                        newHover = i;
                        break;
                    }
                }
                if( newHover != st->ctxHoverIdx )
                {
                    st->ctxHoverIdx = newHover;
                    fe_draw_ctx_menu_only( st );
                }
            }
            break;
        }

        case EVENT_MOUSE_RBUTTONDOWN:
        {
            int mx = stEvent.stMouseEvent.stPoint.iX;
            int my = stEvent.stMouseEvent.stPoint.iY;
            int i;
            BOOL matched = FALSE;

            st->ctxHasTarget = FALSE;
            st->ctxTargetIsDir = FALSE;
            st->ctxTargetIsTree = FALSE;
            st->ctxTargetIsDrive = FALSE;
            st->ctxTargetPath[ 0 ] = '\0';
            st->ctxTargetName[ 0 ] = '\0';
            memcpy( st->ctxPasteDir, st->curPath, VFS_MAX_PATH );

            // 1. Check Left Directory Tree nodes (folders & drives)
            for( i = 0; i < FE_TREE_VISIBLE_ROWS; i++ )
            {
                int idx = st->treeScroll + i;
                if( idx >= st->treeCount ) break;
                if( IsInRectangle( &st->treeRowRects[ i ], mx, my ) )
                {
                    FE_TREE_NODE* node = &st->treeNodes[ idx ];
                    st->ctxTargetIsTree = TRUE;
                    st->ctxTargetIsDir = TRUE;
                    st->ctxTargetIsDrive = node->isDrive;
                    st->ctxHasTarget = !node->isDrive;
                    memcpy( st->ctxTargetPath, node->path, VFS_MAX_PATH );
                    if( !node->isDrive )
                        fe_strip_trailing_slash( st->ctxTargetPath );
                    fe_extract_basename( node->path, st->ctxTargetName, sizeof( st->ctxTargetName ) );
                    memcpy( st->ctxPasteDir, node->path, VFS_MAX_PATH );
                    fe_ensure_trailing_slash( st->ctxPasteDir, sizeof( st->ctxPasteDir ) );
                    matched = TRUE;
                    break;
                }
            }

            // 2. Check Right File / Folder list rows
            if( !matched )
            {
                for( i = 0; i < FE_MAX_VISIBLE_ROWS; i++ )
                {
                    int idx = st->scrollOffset + i;
                    if( idx >= st->entryCount ) break;
                    if( IsInRectangle( &st->rowRects[ i ], mx, my ) )
                    {
                        st->selectedIdx = idx;
                        VFS_DIRENTRY* ent = &st->entries[ idx ];
                        st->ctxHasTarget = TRUE;
                        st->ctxTargetIsDir = ent->isDir;
                        st->ctxTargetIsTree = FALSE;
                        st->ctxTargetIsDrive = FALSE;
                        fe_build_child_path( st->curPath, ent->name, st->ctxTargetPath, sizeof( st->ctxTargetPath ) );
                        memcpy( st->ctxTargetName, ent->name, strlen( ent->name ) + 1 );
                        if( ent->isDir )
                        {
                            // Pasting on a folder pastes directly inside that folder
                            memcpy( st->ctxPasteDir, st->ctxTargetPath, VFS_MAX_PATH );
                            fe_ensure_trailing_slash( st->ctxPasteDir, sizeof( st->ctxPasteDir ) );
                        }
                        else
                        {
                            memcpy( st->ctxPasteDir, st->curPath, VFS_MAX_PATH );
                        }
                        matched = TRUE;
                        break;
                    }
                }
            }

            // 3. Only open context menu inside tree pane or file list pane (not toolbar/title)
            if( matched || ( mx >= FE_RIGHT_X1 && mx <= FE_WIN_WIDTH - 6 && my >= 102 && my <= FE_FILE_LIST_BOTTOM ) )
            {
                fe_open_context_menu( st, mx, my );
                fe_draw( st );
            }
            else if( st->ctxVisible )
            {
                st->ctxVisible = FALSE;
                fe_draw( st );
            }
            break;
        }

        case EVENT_MOUSE_LBUTTONDOWN:
        {
            int mx = stEvent.stMouseEvent.stPoint.iX;
            int my = stEvent.stMouseEvent.stPoint.iY;
            BOOL needRedraw = FALSE;
            int i;

            // 1. Context menu handling
            if( st->ctxVisible )
            {
                BOOL clickedItem = FALSE;
                for( i = 0; i < FE_CTX_ITEM_COUNT; i++ )
                {
                    if( IsInRectangle( &st->ctxItemRects[ i ], mx, my ) )
                    {
                        if( fe_ctx_item_enabled( st, i ) )
                            fe_exec_context_item( st, i );
                        else
                            st->ctxVisible = FALSE;
                        clickedItem = TRUE;
                        break;
                    }
                }
                if( !clickedItem )
                    st->ctxVisible = FALSE;
                fe_draw( st );
                break;
            }

            st->fileScrollDragging = FALSE;
            if( st->entryCount > FE_MAX_VISIBLE_ROWS &&
                mx >= FE_FILE_SCROLL_X1 && mx <= FE_FILE_SCROLL_X2 &&
                my >= FE_FILE_LIST_TOP && my < FE_FILE_LIST_BOTTOM )
            {
                if( IsInRectangle( &st->fileScrollThumb, mx, my ) )
                {
                    st->fileScrollDragging = TRUE;
                    st->fileScrollDragOffset = my - st->fileScrollThumb.iY1;
                }
                else
                {
                    int step = my < st->fileScrollThumb.iY1 ? -FE_MAX_VISIBLE_ROWS : FE_MAX_VISIBLE_ROWS;
                    if( fe_set_file_scroll( st, st->scrollOffset + step ) )
                        fe_draw( st );
                }
                break;
            }

            // 2. Toolbar buttons
            for( i = 0; i < FE_BTN_COUNT; i++ )
            {
                if( IsInRectangle( &st->btnRects[ i ], mx, my ) )
                {
                    switch( i )
                    {
                        case 0: fe_go_up( st ); break;
                        case 1:
                            fe_refresh_volumes( st, TRUE );
                            sprintf( st->statusMsg, "Rescanned: %d volumes found", st->volCount );
                            break;
                        case 2: fe_open_or_view_selected( st ); break;
                        case 3: fe_copy_selected( st ); break;
                        case 4: fe_move_selected( st ); break;
                        case 5: fe_paste_clipboard( st ); break;
                        case 6: fe_create_new_dir( st ); break;
                        case 7: fe_create_new_file( st ); break;
                        case 8: fe_delete_selected( st ); break;
                    }
                    needRedraw = TRUE;
                    break;
                }
            }

            // 3. Tree scroll buttons
            if( !needRedraw && IsInRectangle( &st->treeUpBtnRect, mx, my ) )
            {
                if( st->treeScroll > 0 )
                    st->treeScroll--;
                needRedraw = TRUE;
            }
            else if( !needRedraw && IsInRectangle( &st->treeDnBtnRect, mx, my ) )
            {
                if( st->treeScroll + FE_TREE_VISIBLE_ROWS < st->treeCount )
                    st->treeScroll++;
                needRedraw = TRUE;
            }

            // 4. Left Directory Tree clicks (expand/collapse + navigate!)
            if( !needRedraw )
            {
                for( i = 0; i < FE_TREE_VISIBLE_ROWS; i++ )
                {
                    int idx = st->treeScroll + i;
                    if( idx >= st->treeCount ) break;
                    if( IsInRectangle( &st->treeRowRects[ i ], mx, my ) )
                    {
                        FE_TREE_NODE* node = &st->treeNodes[ idx ];
                        BOOL clickedToggle = ( st->treeToggleRects[ i ].iX2 > st->treeToggleRects[ i ].iX1 &&
                                               IsInRectangle( &st->treeToggleRects[ i ], mx, my ) );

                        memcpy( st->treeFocusPath, node->path, VFS_MAX_PATH );
                        DebugLog_Write("FE", "TREE_CLICK idx=%d path='%s' toggle=%d exp=%d",
                                       idx, node->path, clickedToggle ? 1 : 0, node->expanded ? 1 : 0);
                        if( clickedToggle )
                            fe_change_tree_expansion( st, idx, !node->expanded );
                        else
                        {
                            // Clicking C: or folder toggles expand/collapse AND opens in right pane
                            BOOL canToggle = ( node->isDrive || node->hasChildren );
                            fe_navigate_to_tree_node( st, idx, canToggle );
                        }
                        DebugLog_Flush();
                        needRedraw = TRUE;
                        break;
                    }
                }
            }

            // 5. Right file list rows
            if( !needRedraw )
            {
                for( i = 0; i < FE_MAX_VISIBLE_ROWS; i++ )
                {
                    int idx = st->scrollOffset + i;
                    if( idx >= st->entryCount ) break;
                    if( IsInRectangle( &st->rowRects[ i ], mx, my ) )
                    {
                        QWORD now = GetTickCount();
                        if( idx == st->lastClickIdx && ( now - st->lastClickTick ) < 700 )
                        {
                            st->selectedIdx = idx;
                            fe_open_or_view_selected( st );
                            st->lastClickIdx = -1;
                        }
                        else
                        {
                            st->selectedIdx = idx;
                            st->lastClickIdx = idx;
                            st->lastClickTick = now;
                            sprintf( st->statusMsg, "Selected %s: %s (%d B) - Right-click for menu",
                                     st->entries[ idx ].isDir ? "folder" : "file",
                                     st->entries[ idx ].name,
                                     ( int ) st->entries[ idx ].size );
                        }
                        needRedraw = TRUE;
                        break;
                    }
                }
            }

            if( needRedraw )
                fe_draw( st );
            break;
        }

        case EVENT_KEY_DOWN:
        {
            BYTE key = stEvent.stKeyEvent.bASCIICode;
            BOOL needRedraw = TRUE;
            if( st->ctxVisible && key == KEY_ESC )
            {
                st->ctxVisible = FALSE;
                fe_draw( st );
                break;
            }
            st->ctxVisible = FALSE;

            if( key == '+' || key == '-' )
            {
                const char* path = st->treeFocusPath[ 0 ] ? st->treeFocusPath : st->curPath;
                int idx;
                for( idx = 0; idx < st->treeCount; idx++ )
                {
                    if( strcmp( st->treeNodes[ idx ].path, path ) == 0 )
                    {
                        fe_change_tree_expansion( st, idx, key == '+' );
                        break;
                    }
                }
            }
            else if( key == KEY_UP && st->selectedIdx > 0 )
            {
                st->selectedIdx--;
                if( st->selectedIdx < st->scrollOffset )
                    st->scrollOffset = st->selectedIdx;
            }
            else if( key == KEY_DOWN && st->selectedIdx + 1 < st->entryCount )
            {
                st->selectedIdx++;
                if( st->selectedIdx >= st->scrollOffset + FE_MAX_VISIBLE_ROWS )
                    st->scrollOffset = st->selectedIdx - FE_MAX_VISIBLE_ROWS + 1;
            }
            else if( key == KEY_ENTER )
            {
                fe_open_or_view_selected( st );
            }
            else if( key == KEY_BACKSPACE )
            {
                fe_go_up( st );
            }
            else if( key == 'c' || key == 'C' )
            {
                fe_copy_selected( st );
            }
            else if( key == 'x' || key == 'X' )
            {
                fe_move_selected( st );
            }
            else if( key == 'v' || key == 'V' )
            {
                fe_paste_clipboard( st );
            }
            else if( key == 'f' || key == 'F' )
            {
                fe_create_new_dir( st );
            }
            else if( key == 'n' || key == 'N' )
            {
                fe_create_new_file( st );
            }
            else if( key == 'd' || key == 'D' || key == KEY_DEL )
            {
                fe_delete_selected( st );
            }
            else if( key == 'r' || key == 'R' )
            {
                fe_refresh_volumes( st, TRUE );
                sprintf( st->statusMsg, "Rescanned: %d volumes found", st->volCount );
            }
            else
            {
                needRedraw = FALSE;
            }

            if( needRedraw )
                fe_draw( st );
            break;
        }

        default:
            break;
        }
    }
}
