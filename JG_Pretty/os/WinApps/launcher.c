typedef unsigned short     WORD;
typedef unsigned int       DWORD;
typedef unsigned int       UINT;
typedef unsigned long long WPARAM;
typedef long long          LPARAM;
typedef long long          LRESULT;
typedef void* HANDLE; typedef void* HWND; typedef void* HDC;
typedef void* HINSTANCE; typedef void* HICON; typedef void* HCURSOR;
typedef void* HBRUSH; typedef void* HMENU; typedef void* HGDIOBJ;
typedef void* HBITMAP;

#define DLLIMP __declspec(dllimport)
#define RGB_W32(r,g,b) ((DWORD)((r) | ((g) << 8) | ((b) << 16)))
#define WM_CREATE 0x0001
#define WM_DESTROY 0x0002
#define WM_COMMAND 0x0111
#define WS_OVERLAPPEDWINDOW 0x00CF0000U
#define WS_CHILD 0x40000000U
#define WS_VISIBLE 0x10000000U
#define CW_USEDEFAULT ((int)0x80000000)

typedef struct { int left, top, right, bottom; } RECT;
typedef struct { int x, y; } POINT;
typedef struct { HWND hwnd; UINT message; WPARAM wParam; LPARAM lParam; DWORD time; POINT pt; } MSG;
typedef LRESULT (*WNDPROC)(HWND, UINT, WPARAM, LPARAM);
typedef struct {
    UINT style; WNDPROC lpfnWndProc; int cbClsExtra; int cbWndExtra;
    HINSTANCE hInstance; HICON hIcon; HCURSOR hCursor; HBRUSH hbrBackground;
    const char* lpszMenuName; const char* lpszClassName;
} WNDCLASSA;

DLLIMP WORD    RegisterClassA(const WNDCLASSA* wc);
DLLIMP HWND    CreateWindowExA(DWORD ex, const char* cls, const char* name, DWORD style,
                               int x, int y, int w, int h, HWND parent, HMENU menu, HINSTANCE inst, void* param);
DLLIMP int     ShowWindow(HWND hwnd, int cmd);
DLLIMP int     UpdateWindow(HWND hwnd);
DLLIMP int     GetMessageA(MSG* msg, HWND hwnd, UINT fMin, UINT fMax);
DLLIMP int     TranslateMessage(const MSG* msg);
DLLIMP LRESULT DispatchMessageA(const MSG* msg);
DLLIMP LRESULT DefWindowProcA(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
DLLIMP int     SetWindowTextA(HWND hwnd, const char* txt);
DLLIMP void    PostQuitMessage(int code);
DLLIMP int     wsprintfA(char* out, const char* fmt, ...);
DLLIMP HBRUSH  CreateSolidBrush(DWORD color);
DLLIMP void    ExitProcess(UINT code);


typedef struct {
    DWORD attributes,times[6],sizeHigh,sizeLow,reserved[2];
    char name[260],alternateName[14];
} FindData;

DLLIMP DWORD GetLogicalDrives(void);
DLLIMP HANDLE FindFirstFileA(const char*,FindData*);
DLLIMP int FindNextFileA(HANDLE,FindData*);
DLLIMP int FindClose(HANDLE);
DLLIMP HANDLE CreateFileA(const char*,DWORD,DWORD,void*,DWORD,DWORD,HANDLE);
DLLIMP int ReadFile(HANDLE,void*,DWORD,DWORD*,void*);
DLLIMP int WriteFile(HANDLE,const void*,DWORD,DWORD*,void*);
DLLIMP int CloseHandle(HANDLE);
DLLIMP const char* GetCommandLineA(void);
DLLIMP HINSTANCE ShellExecuteA(HWND,const char*,const char*,const char*,const char*,int);
DLLIMP int GetWindowTextA(HWND,char*,int);
DLLIMP LRESULT SendMessageA(HWND,UINT,WPARAM,LPARAM);
DLLIMP unsigned long long SetTimer(HWND,unsigned long long,UINT,void*);
DLLIMP int KillTimer(HWND,unsigned long long);

#define GENERIC_READ 0x80000000U
#define GENERIC_WRITE 0x40000000U
#define OPEN_EXISTING 3
#define CREATE_ALWAYS 2
#define ATTRIBUTE_DIRECTORY 0x10
#define INVALID_HANDLE ((HANDLE)(long long)-1)
#define WM_TIMER 0x0113
#define LBS_NOTIFY 1
#define LB_ADDSTRING 0x0180
#define LB_RESETCONTENT 0x0184
#define LB_SETCURSEL 0x0186
#define LB_GETCURSEL 0x0188
#include "app_names.h"
#define SEARCH_TIMER 1
#define PATH_CAP 272
#define APP_LIMIT 256
#define FAVORITE_LIMIT 32
#define RECENT_LIMIT 20
#define ROWS 14
#define STATE_CAP ((FAVORITE_LIMIT+RECENT_LIMIT)*(PATH_CAP+3)+16)

enum { ALL=101,FAVORITES,RECENT,RESCAN,PREVIOUS,NEXT,OPEN_APP,TOGGLE_FAVORITE,RESULTS=200 };
typedef struct { char path[PATH_CAP]; } Path;

static HWND search,list,summary,detail;
static Path apps[APP_LIMIT],favorites[FAVORITE_LIMIT],recent[RECENT_LIMIT];
static int matches[APP_LIMIT],appCount,favoriteCount,recentCount,matchCount,page,view=ALL;
static int limited;
static char query[128],state[STATE_CAP],statePath[]="C:/WinApps/launcher/launcher.ini";

static int length(const char* s)
{
    int n=0;
    while(s[n]) ++n;
    return n;
}

static void copy(char* to,const char* from,int capacity)
{
    int i=0;
    while(i<capacity-1 && from[i]) {to[i]=from[i];++i;}
    to[i]=0;
}

static char lower(char c)
{
    return c>='A' && c<='Z' ? (char)(c+('a'-'A')) : c;
}

static int compare(const char* a,const char* b)
{
    while(*a && lower(*a)==lower(*b)) {++a;++b;}
    return (unsigned char)lower(*a)-(unsigned char)lower(*b);
}

static int contains_query(const char* name)
{
    for(;*name;++name)
    {
        int i=0;
        while(query[i] && name[i] && lower(query[i])==lower(name[i])) ++i;
        if(!query[i]) return 1;
    }
    return 0;
}

static int exe_name(const char* name)
{
    int n=length(name);
    if(n<5 || compare(name+n-4,".exe")) return 0;
    for(int i=0;i<n;++i)
        if((unsigned char)name[i]<32 || name[i]=='/' || name[i]=='\\' || name[i]==':') return 0;
    return 1;
}

static const char* exe_basename(const char* path)
{
    const char* p = path;
    const char* last = path;
    while (*p) { if (*p == '/' || *p == '\\') last = p + 1; ++p; }
    return last;
}

static int saved_app(const char* path)
{
    return lower(path[0])>='a' && lower(path[0])<='z' &&
           path[1]==':' && path[2]=='/' &&
           lower(path[3])=='w' && lower(path[4])=='i' && lower(path[5])=='n' &&
           lower(path[6])=='a' && lower(path[7])=='p' && lower(path[8])=='p' &&
           lower(path[9])=='s' && path[10]=='/' && exe_name(exe_basename(path));
}

static int find_path(const Path* paths,int count,const char* path)
{
    for(int i=0;i<count;++i) if(!compare(paths[i].path,path)) return i;
    return -1;
}

static void read_state(void)
{
    HANDLE f=CreateFileA(statePath,GENERIC_READ,1,0,OPEN_EXISTING,0,0);
    if(f==INVALID_HANDLE) return;
    DWORD got=0;
    int ok=ReadFile(f,state,sizeof(state)-1,&got,0);
    CloseHandle(f);
    if(!ok) return;
    state[got]=0;
    char* line=state;
    while(*line)
    {
        char* next=line;
        while(*next && *next!='\n') ++next;
        if(*next) *next++=0;
        int n=length(line);
        if(n && line[n-1]=='\r') line[--n]=0;
        if(n>13 && n<PATH_CAP+2 && line[1]==' ' && saved_app(line+2))
        {
            if(line[0]=='F' && favoriteCount<FAVORITE_LIMIT &&
               find_path(favorites,favoriteCount,line+2)<0)
                copy(favorites[favoriteCount++].path,line+2,PATH_CAP);
            else if(line[0]=='R' && recentCount<RECENT_LIMIT &&
                    find_path(recent,recentCount,line+2)<0)
                copy(recent[recentCount++].path,line+2,PATH_CAP);
        }
        line=next;
    }
}

static int write_state(void)
{
    DWORD used=0;
    for(int kind=0;kind<2;++kind)
    {
        const Path* group=kind ? recent : favorites;
        int count=kind ? recentCount : favoriteCount;
        for(int i=0;i<count;++i)
        {
            state[used++]=kind ? 'R' : 'F';
            state[used++]=' ';
            int n=length(group[i].path);
            for(int j=0;j<n;++j) state[used++]=group[i].path[j];
            state[used++]='\n';
        }
    }
    HANDLE f=CreateFileA(statePath,GENERIC_WRITE,0,0,CREATE_ALWAYS,0x80,0);
    if(f==INVALID_HANDLE) return 0;
    DWORD saved=0;
    int ok=WriteFile(f,state,used,&saved,0) && saved==used;
    return CloseHandle(f) && ok;
}

static int earlier(const Path* a,const Path* b)
{
    int name=compare(exe_basename(a->path),exe_basename(b->path));
    return name ? name<0 : compare(a->path,b->path)<0;
}

static void add_scanned_exe(const char* fullPath)
{
    if(appCount>=APP_LIMIT) {limited=1;return;}
    Path item;
    copy(item.path,fullPath,PATH_CAP);
    if(find_path(apps,appCount,item.path)>=0) return;
    int position=appCount++;
    while(position>0 && earlier(&item,&apps[position-1]))
    {
        apps[position]=apps[position-1];
        --position;
    }
    apps[position]=item;
    if(appCount==APP_LIMIT) limited=1;
}

static void scan_dir_exes(const char* dirPrefix)
{
    char pattern[PATH_CAP];
    int pLen=length(dirPrefix);
    if(pLen+6>=PATH_CAP) return;
    copy(pattern,dirPrefix,PATH_CAP);
    copy(pattern+pLen,"*.exe",6);
    FindData file;
    HANDLE find=FindFirstFileA(pattern,&file);
    if(find==INVALID_HANDLE) return;
    do {
        if(!(file.attributes&ATTRIBUTE_DIRECTORY) && exe_name(file.name))
        {
            char full[PATH_CAP];
            copy(full,dirPrefix,PATH_CAP);
            copy(full+pLen,file.name,PATH_CAP-pLen);
            add_scanned_exe(full);
        }
    } while(FindNextFileA(find,&file) && appCount<APP_LIMIT);
    FindClose(find);
}

static void scan(void)
{
    appCount=0;
    limited=0;
    DWORD drives=GetLogicalDrives();
    for(int i=0;i<26 && appCount<APP_LIMIT;++i)
    {
        if(!(drives & (1U<<i))) continue;
        char rootPrefix[]="C:/WinApps/";
        rootPrefix[0]=(char)('A'+i);
        // 1. Scan per-app folders: X:/WinApps/<app>/*.exe
        char subPattern[]="C:/WinApps/*";
        subPattern[0]=(char)('A'+i);
        FindData sub;
        HANDLE hf=FindFirstFileA(subPattern,&sub);
        if(hf!=INVALID_HANDLE)
        {
            do {
                if((sub.attributes&ATTRIBUTE_DIRECTORY) &&
                   sub.name[0]!='.' && compare(sub.name,"Drivers")!=0)
                {
                    char subPrefix[PATH_CAP];
                    copy(subPrefix,rootPrefix,PATH_CAP);
                    int n=length(subPrefix);
                    copy(subPrefix+n,sub.name,PATH_CAP-n);
                    n=length(subPrefix);
                    if(n+2<PATH_CAP) { subPrefix[n++]='/'; subPrefix[n]=0; scan_dir_exes(subPrefix); }
                }
            } while(FindNextFileA(hf,&sub) && appCount<APP_LIMIT);
            FindClose(hf);
        }
        // 2. Fallback: legacy X:/WinApps/*.exe
        scan_dir_exes(rootPrefix);
    }
}

static int selection(void)
{
    int row=(int)SendMessageA(list,LB_GETCURSEL,0,0);
    int offset=page*ROWS+row;
    return row>=0 && row<ROWS && offset<matchCount ? matches[offset] : -1;
}

static const AppName* app_name(const char* path)
{
    const char* exe=exe_basename(path);
    for(unsigned i=0;i<sizeof(appNames)/sizeof(appNames[0]);++i)
        if(!compare(appNames[i].exe,exe)) return &appNames[i];
    return 0;
}

static int matches_query(const char* path)
{
    const AppName* known=app_name(path);
    if(!query[0]) return !known || !known->hidden;
    return contains_query(exe_basename(path)) || (known && (contains_query(known->name) || contains_query(known->info)));
}

static void show_selection(void)
{
    int index=selection();
    SetWindowTextA(detail,index>=0 ? apps[index].path : "");
}

static void draw_page(int preferred)
{
    SendMessageA(list,LB_RESETCONTENT,0,0);
    int first=page*ROWS,added=0,selected=0;
    for(int i=first;i<matchCount && added<ROWS;++i)
    {
        int index=matches[i];
        const char* path=apps[index].path;
        char label[160],name[53];
        const AppName* known=app_name(path);
        char mark=find_path(favorites,favoriteCount,path)>=0 ? '*' : ' ';
        copy(name,exe_basename(path),sizeof(name));
        if(known) wsprintfA(label,"%c %c:  %s - %s (%s)",mark,path[0],known->name,known->info,name);
        else wsprintfA(label,"%c %c:  %s",mark,path[0],name);
        SendMessageA(list,LB_ADDSTRING,0,(LPARAM)label);
        if(index==preferred) selected=added;
        ++added;
    }
    if(added) SendMessageA(list,LB_SETCURSEL,(WPARAM)selected,0);
    char text[125];
    const char* title=view==FAVORITES ? "즐겨찾기" : view==RECENT ? "최근" : "전체";
    wsprintfA(text,"%s | %d-%d / %d%s",title,added ? first+1 : 0,first+added,matchCount,
              limited ? " | 256개까지만 표시" : "");
    SetWindowTextA(summary,text);
    show_selection();
}

static void refresh(int preferred)
{
    matchCount=0;
    if(view==RECENT)
    {
        for(int i=0;i<recentCount;++i)
        {
            int index=find_path(apps,appCount,recent[i].path);
            if(index>=0 && matches_query(apps[index].path)) matches[matchCount++]=index;
        }
    }
    else
    {
        for(int i=0;i<appCount;++i)
        {
            if(!matches_query(apps[i].path)) continue;
            if(view==FAVORITES && find_path(favorites,favoriteCount,apps[i].path)<0) continue;
            matches[matchCount++]=i;
        }
    }
    if(page*ROWS>=matchCount) page=matchCount ? (matchCount-1)/ROWS : 0;
    for(int i=0;i<matchCount;++i) if(matches[i]==preferred) {page=i/ROWS;break;}
    draw_page(preferred);
}

static void toggle_favorite(void)
{
    int index=selection();
    if(index<0) return;
    const char* path=apps[index].path;
    int found=find_path(favorites,favoriteCount,path);
    if(found>=0)
    {
        for(int i=found+1;i<favoriteCount;++i) favorites[i-1]=favorites[i];
        --favoriteCount;
    }
    else
    {
        if(favoriteCount>=FAVORITE_LIMIT)
        {
            SetWindowTextA(detail,"즐겨찾기가 가득 찼습니다.");
            return;
        }
        copy(favorites[favoriteCount++].path,path,PATH_CAP);
    }
    refresh(index);
    if(!write_state()) SetWindowTextA(detail,"즐겨찾기를 바꿨지만 launcher.ini에 저장하지 못했습니다.");
}

static void open_selected(HWND window)
{
    int index=selection();
    if(index<0) return;
    const char* path=apps[index].path;
    if((long long)ShellExecuteA(window,"open",path,0,0,1)<=32)
    {
        SetWindowTextA(detail,"실행하지 못했습니다. 디스크를 바꿨으면 새로 고침을 누르세요.");
        return;
    }
    int found=find_path(recent,recentCount,path);
    if(found<0)
    {
        if(recentCount<RECENT_LIMIT) ++recentCount;
        found=recentCount-1;
    }
    for(int i=found;i>0;--i) recent[i]=recent[i-1];
    copy(recent[0].path,path,PATH_CAP);
    if(view==RECENT) refresh(index);
    if(!write_state()) SetWindowTextA(detail,"실행했습니다. 최근 목록은 저장하지 못했습니다.");
}

static HWND control(HWND win,const char* cls,const char* text,DWORD extra,int x,int y,int w,int h,int id)
{
    return CreateWindowExA(0,cls,text,WS_CHILD|WS_VISIBLE|extra,x,y,w,h,win,(HMENU)(long long)id,0,0);
}

static LRESULT LauncherProc(HWND window,UINT message,WPARAM wp,LPARAM lp)
{
    if(message==WM_CREATE)
    {
        control(window,"STATIC","앱 찾기",0,10,10,102,23,0);
        search=control(window,"EDIT","",0,116,8,458,25,201);
        control(window,"BUTTON","전체",0,10,42,88,24,ALL);
        control(window,"BUTTON","즐겨찾기",0,105,42,92,24,FAVORITES);
        control(window,"BUTTON","최근",0,204,42,82,24,RECENT);
        control(window,"BUTTON","새로 고침",0,492,42,82,24,RESCAN);
        list=control(window,"LISTBOX","",LBS_NOTIFY,10,74,564,286,RESULTS);
        summary=control(window,"STATIC","",0,10,369,520,23,202);
        detail=control(window,"STATIC","",0,10,393,564,23,203);
        control(window,"BUTTON","이전",0,10,421,90,26,PREVIOUS);
        control(window,"BUTTON","다음",0,107,421,77,26,NEXT);
        control(window,"BUTTON","즐겨찾기 넣기/빼기",0,292,421,173,26,TOGGLE_FAVORITE);
        control(window,"BUTTON","실행",0,473,421,101,26,OPEN_APP);
        scan();
        refresh(-1);
        SetTimer(window,SEARCH_TIMER,200,0);
        return 0;
    }
    if(message==WM_TIMER && wp==SEARCH_TIMER)
    {
        char text[128];
        GetWindowTextA(search,text,sizeof(text));
        if(compare(text,query))
        {
            copy(query,text,sizeof(query));
            page=0;
            refresh(-1);
        }
        return 0;
    }
    if(message==WM_COMMAND)
    {
        int id=(int)(wp&65535);
        if(id==ALL || id==FAVORITES || id==RECENT) {view=id;page=0;refresh(-1);}
        else if(id==RESCAN) {scan();page=0;refresh(-1);}
        else if(id==PREVIOUS && page) {--page;draw_page(-1);}
        else if(id==NEXT && (page+1)*ROWS<matchCount) {++page;draw_page(-1);}
        else if(id==OPEN_APP || (id==RESULTS && (wp>>16)==2)) open_selected(window);
        else if(id==TOGGLE_FAVORITE) toggle_favorite();
        else if(id==RESULTS) show_selection();
        return 0;
    }
    if(message==WM_DESTROY)
    {
        KillTimer(window,SEARCH_TIMER);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(window,message,wp,lp);
}

void WinMainCRTStartup(void)
{
    const char* executable=GetCommandLineA();
    if(executable)
    {
        if(*executable=='"') ++executable;
        char drive=lower(executable[0]);
        if(drive>='a' && drive<='z' && executable[1]==':') statePath[0]=(char)(drive-'a'+'A');
    }
    read_state();
    WNDCLASSA wc={0};
    wc.lpfnWndProc=LauncherProc;
    wc.hbrBackground=CreateSolidBrush(RGB_W32(221,231,242));
    wc.lpszClassName="WinAppsLauncher";
    RegisterClassA(&wc);
    HWND window=CreateWindowExA(0,wc.lpszClassName,"모든 앱",WS_OVERLAPPEDWINDOW|WS_VISIBLE,
                                CW_USEDEFAULT,CW_USEDEFAULT,598,490,0,0,0,0);
    if(!window) ExitProcess(1);
    ShowWindow(window,1);
    UpdateWindow(window);
    MSG msg;
    while(GetMessageA(&msg,0,0,0)>0)
    {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    ExitProcess(0);
}
