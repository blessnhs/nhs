/**
 *  파일 : FAT32/fat_list.h
 *
 *  전체 기능 : FAT 라이브러리의 양방향 연결 목록 (열린 파일 칸 관리에 쓴다)
 *
 *  이 파일을 쓰는 곳 : FAT32/fat_filelib.c
 */
#ifndef __FAT_LIST_H__
#define __FAT_LIST_H__

#ifndef FAT_ASSERT
    #define FAT_ASSERT(x)
#endif

#ifndef FAT_INLINE
    #define FAT_INLINE
#endif

//-----------------------------------------------------------------
// Types
//-----------------------------------------------------------------
struct fat_list;

struct fat_node
{
    struct fat_node    *previous;
    struct fat_node    *next;
};

struct fat_list
{
    struct fat_node    *head;
    struct fat_node    *tail;
};

//-----------------------------------------------------------------
// Macros
//-----------------------------------------------------------------
#define fat_list_entry(p, t, m)     p ? ((t *)((char *)(p)-(char*)(&((t *)0)->m))) : 0
#define fat_list_next(l, p)         (p)->next
#define fat_list_prev(l, p)         (p)->previous
#define fat_list_first(l)           (l)->head
#define fat_list_last(l)            (l)->tail
#define fat_list_for_each(l, p)     for ((p) = (l)->head; (p); (p) = (p)->next)

//-----------------------------------------------------------------
// Inline Functions
//-----------------------------------------------------------------

//-----------------------------------------------------------------
// fat_list_init:
//-----------------------------------------------------------------
/**
 *  목록 비우기
 *
 *  입력   : 없음
 *  출력   : list (struct fat_list*) - 목록
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawBackgroundImage() → fl_fopen() → fl_init() → fat_list_init()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → fl_fopen() → fl_init() → fat_list_init()
 *  호출하는 곳 : fl_init()
 */
static FAT_INLINE void fat_list_init(struct fat_list *list)
{
    FAT_ASSERT(list);

    list->head = list->tail = 0;
}
//-----------------------------------------------------------------
// fat_list_remove:
//-----------------------------------------------------------------
/**
 *  원소 빼기
 *
 *  입력   : list (struct fat_list*) - 목록
 *           node (struct fat_node*) - 목록의 원소
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawBackgroundImage() → fl_fclose() → _free_file() → fat_list_remove()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → fl_fclose() → _free_file() → fat_list_remove()
 *  호출하는 곳 : fat_list_pop_head(), _free_file()
 */
static FAT_INLINE void fat_list_remove(struct fat_list *list, struct fat_node *node)
{
    FAT_ASSERT(list);
    FAT_ASSERT(node);

    if(!node->previous)
        list->head = node->next;
    else
        node->previous->next = node->next;

    if(!node->next)
        list->tail = node->previous;
    else
        node->next->previous = node->previous;
}
//-----------------------------------------------------------------
// fat_list_insert_after:
//-----------------------------------------------------------------
/**
 *  원소 뒤에 넣기
 *
 *  입력   : list (struct fat_list*) - 목록
 *           node (struct fat_node*) - 목록의 원소
 *           new_node (struct fat_node*) - 넣을 원소
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → DrawBackgroundImage() → fl_fopen() → fl_init() → fat_list_insert_last() → fat_list_insert_after()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → fl_fopen() → fl_init() → fat_list_insert_last() → fat_list_insert_after()
 *  호출하는 곳 : fat_list_insert_last()
 */
static FAT_INLINE void fat_list_insert_after(struct fat_list *list, struct fat_node *node, struct fat_node *new_node)
{
    FAT_ASSERT(list);
    FAT_ASSERT(node);
    FAT_ASSERT(new_node);

    new_node->previous = node;
    new_node->next = node->next;
    if (!node->next)
        list->tail = new_node;
    else
        node->next->previous = new_node;
    node->next = new_node;
}
//-----------------------------------------------------------------
// fat_list_insert_before:
//-----------------------------------------------------------------
/**
 *  원소 앞에 넣기
 *
 *  입력   : list (struct fat_list*) - 목록
 *           node (struct fat_node*) - 목록의 원소
 *           new_node (struct fat_node*) - 넣을 원소
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → fl_fopen() → fl_init() → fat_list_insert_last() → fat_list_insert_first() → fat_list_insert_before()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → fl_fopen() → fl_init() → fat_list_insert_last() → fat_list_insert_first() → fat_list_insert_before()
 *  호출하는 곳 : fat_list_insert_first()
 */
static FAT_INLINE void fat_list_insert_before(struct fat_list *list, struct fat_node *node, struct fat_node *new_node)
{
    FAT_ASSERT(list);
    FAT_ASSERT(node);
    FAT_ASSERT(new_node);

    new_node->previous = node->previous;
    new_node->next = node;
    if (!node->previous)
        list->head = new_node;
    else
        node->previous->next = new_node;
    node->previous = new_node;
}
//-----------------------------------------------------------------
// fat_list_insert_first:
//-----------------------------------------------------------------
/**
 *  맨 앞에 넣기
 *
 *  입력   : list (struct fat_list*) - 목록
 *           node (struct fat_node*) - 목록의 원소
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → DrawBackgroundImage() → fl_fopen() → fl_init() → fat_list_insert_last() → fat_list_insert_first()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → fl_fopen() → fl_init() → fat_list_insert_last() → fat_list_insert_first()
 *  호출하는 곳 : fat_list_insert_last()
 *  호출하는 함수 : fat_list_insert_before()
 */
static FAT_INLINE void fat_list_insert_first(struct fat_list *list, struct fat_node *node)
{
    FAT_ASSERT(list);
    FAT_ASSERT(node);

    if (!list->head)
    {
        list->head = node;
        list->tail = node;
        node->previous = 0;
        node->next = 0;
    }
    else
        fat_list_insert_before(list, list->head, node);
}
//-----------------------------------------------------------------
// fat_list_insert_last:
//-----------------------------------------------------------------
/**
 *  맨 뒤에 넣기
 *
 *  입력   : list (struct fat_list*) - 목록
 *           node (struct fat_node*) - 목록의 원소
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawBackgroundImage() → fl_fopen() → fl_init() → fat_list_insert_last()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → fl_fopen() → fl_init() → fat_list_insert_last()
 *  호출하는 곳 : _allocate_file(), _free_file(), fl_init()
 *  호출하는 함수 : fat_list_insert_first(), fat_list_insert_after()
 */
static FAT_INLINE void fat_list_insert_last(struct fat_list *list, struct fat_node *node)
{
    FAT_ASSERT(list);
    FAT_ASSERT(node);

    if (!list->tail)
        fat_list_insert_first(list, node);
     else
        fat_list_insert_after(list, list->tail, node);
}
//-----------------------------------------------------------------
// fat_list_is_empty:
//-----------------------------------------------------------------
/**
 *  목록이 비었는가
 *
 *  입력   : list (struct fat_list*) - 목록
 *  반환   : int - 비었으면 1
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
static FAT_INLINE int fat_list_is_empty(struct fat_list *list)
{
    FAT_ASSERT(list);

    return !list->head;
}
//-----------------------------------------------------------------
// fat_list_pop_head:
//-----------------------------------------------------------------
/**
 *  맨 앞 원소 꺼내기
 *
 *  입력   : list (struct fat_list*) - 목록
 *  반환   : struct fat_node* - 원소, 비었으면 0
 *  콜스택 : 부트로더 → START → Main() → … → DrawBackgroundImage() → fl_fopen() → _open_file() → _allocate_file() → fat_list_pop_head()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → fl_fopen() → _open_file() → _allocate_file() → fat_list_pop_head()
 *  호출하는 곳 : _allocate_file()
 *  호출하는 함수 : fat_list_remove()
 */
static FAT_INLINE struct fat_node * fat_list_pop_head(struct fat_list *list)
{
    struct fat_node * node;

    FAT_ASSERT(list);

    node = fat_list_first(list);
    if (node)
        fat_list_remove(list, node);

    return node;
}

#endif

